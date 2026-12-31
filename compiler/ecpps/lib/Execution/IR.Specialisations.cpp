#include <Execution/IR.h>
#include <algorithm>
#include <format>
#include <optional>
#include <ranges>
#include <Execution/Constexpr.h>
#include <Execution/Diagnostics.h>
#include <Execution/Context.h>
#include <Execution/Expressions.h>
#include "IR.Internal.h"
#include <Execution/IR.Specialisations.h>
#include <Parsing/ASTs/Type.h>

namespace ecpps::ir
{
     bool SpecialisationPatternMatcher::IsParameter(const SpecialisationPattern& pattern)
     {
          return pattern.kind == SpecialisationPattern::Kind::TypeParameter ||
                 pattern.kind == SpecialisationPattern::Kind::ValueParameter;
     }

     bool SpecialisationPatternMatcher::IsValue(const SpecialisationPattern& pattern)
     {
          return pattern.kind == SpecialisationPattern::Kind::Value ||
                 pattern.kind == SpecialisationPattern::Kind::ValueParameter;
     }

     bool SpecialisationPatternMatcher::CanDeduce(const SpecialisationPattern& pattern,
                                                  const SpecialisationPattern& actual, SpecialisationBindings& bindings,
                                                  const bool isArrayBound)
     {
          if (IsParameter(pattern))
          {
               if (IsValue(pattern) != IsValue(actual) || (pattern.isConst && !actual.isConst) ||
                   (pattern.isVolatile && !actual.isVolatile))
                    return false;
               if (IsValue(pattern) && pattern.type != nullptr && actual.type != nullptr && !isArrayBound &&
                   pattern.type != actual.type)
                    return false;
               if (IsValue(pattern) && !pattern.children.empty() && actual.type != nullptr &&
                   !CanDeduce(pattern.children.front(), SpecialisationPatternBuilder::Canonical(actual.type), bindings))
                    return false;
               auto& binding = bindings.at(pattern.indexOrValue);
               auto value = actual;
               if (IsValue(pattern) && pattern.type != nullptr) value.type = pattern.type;
               value.isConst &= !pattern.isConst;
               value.isVolatile &= !pattern.isVolatile;
               if (!binding) binding = value;
               return *binding == value;
          }
          if (pattern.kind == SpecialisationPattern::Kind::Array && actual.kind == SpecialisationPattern::Kind::Array &&
              pattern.children.size() == 1 && !actual.children.empty())
               return CanDeduce(pattern.children.front(), actual.children.front(), bindings);
          if (pattern.kind != actual.kind || pattern.type != actual.type ||
              pattern.indexOrValue != actual.indexOrValue || pattern.isConst != actual.isConst ||
              pattern.isVolatile != actual.isVolatile || pattern.children.size() != actual.children.size())
               return false;
          for (const auto [left, right] : std::views::zip(pattern.children, actual.children))
               if (!CanDeduce(left, right, bindings,
                              pattern.kind == SpecialisationPattern::Kind::Array && IsValue(left)))
                    return false;
          return true;
     }

     bool SpecialisationPatternMatcher::IsMatch(const SpecialisationPatterns& pattern,
                                                const SpecialisationPatterns& actual, SpecialisationBindings& bindings)
     {
          for (const auto [left, right] : std::views::zip(pattern, actual))
               if (!CanDeduce(left, right, bindings)) return false;
          return pattern.size() == actual.size();
     }

     void SpecialisationPatternMatcher::MarkParameters(const SpecialisationPattern& pattern, std::vector<bool>& used)
     {
          if (IsParameter(pattern)) used.at(pattern.indexOrValue) = true;
          for (const auto& child : pattern.children) MarkParameters(child, used);
     }

     bool SpecialisationPatternMatcher::IsUndeduced(const std::vector<bool>& used)
     {
          return std::ranges::find(used, false) != used.end();
     }

     bool SpecialisationPatternMatcher::IsPrimaryPattern(const SpecialisationPatterns& arguments)
     {
          return std::ranges::all_of(arguments,
                                     [](const TemplateSideTable::Pattern& argument)
                                     {
                                          return IsParameter(argument) && !argument.isConst && !argument.isVolatile;
                                     });
     }

     bool SpecialisationCandidatePolicy<FunctionTemplateCandidate>::IsEquivalent(const SpecialisationCandidate& left,
                                                                                 const SpecialisationCandidate& right)
     {
          if (left.arguments != right.arguments) return false;
          if (left.member || right.member) return left.signature == right.signature;
          if (left.id == right.id) return true;

          const auto& leftTemplate = GetTypeContext().Template(left.id).syntax;
          const auto& rightTemplate = GetTypeContext().Template(right.id).syntax;

          return leftTemplate && rightTemplate && detail::FunctionTemplateAccepts(*leftTemplate, *rightTemplate) &&
                 detail::FunctionTemplateAccepts(*rightTemplate, *leftTemplate);
     }

     bool SpecialisationCandidatePolicy<FunctionTemplateCandidate>::IsMoreSpecialised(
          const SpecialisationCandidate& left, const SpecialisationCandidate& right)
     {
          if (left.member || right.member)
          {
               SpecialisationBindings rightBindings;
               SpecialisationBindings leftBindings;
               return SpecialisationPatternMatcher::IsMatch(right.signature, left.signature, rightBindings) &&
                      !SpecialisationPatternMatcher::IsMatch(left.signature, right.signature, leftBindings);
          }

          const auto& leftTemplate = GetTypeContext().Template(left.id).syntax;
          const auto& rightTemplate = GetTypeContext().Template(right.id).syntax;
          return leftTemplate && rightTemplate && detail::FunctionTemplateAccepts(*rightTemplate, *leftTemplate) &&

                 !detail::FunctionTemplateAccepts(*leftTemplate, *rightTemplate);
     }

     SpecialisationPatternBuilder::SpecialisationPatternBuilder(Context& context, TemplateSideTable& table)
         : _context(&context), _table(&table)
     {
     }

     std::string SpecialisationPatternBuilder::Name(const ast::Node* name)
     {
          if (const auto* id = dynamic_cast<const ast::SimpleTemplateIdNode*>(name))
               return std::string{id->Value().View()};
          return name ? name->ToString(0) : "";
     }

     const ast::NodePointer& SpecialisationPatternBuilder::ParameterName(const ast::TemplateParameter& parameter)
     {
          if (const auto* type = std::get_if<ast::TemplateTypeParameter>(&parameter)) return type->name;
          return std::get<ast::FunctionParameter>(parameter).name;
     }

     SpecialisationPatternBuilder::Pattern SpecialisationPatternBuilder::Canonical(Type type)
     {
          Pattern result{};
          if (const auto* cv = type->CastTo<typeSystem::QualifiedType>())
          {
               result.isConst = cv->IsConst();
               result.isVolatile = cv->IsVolatile();
          }
          if (const auto* array = type->CastTo<typeSystem::ArrayType>())
          {
               result.kind = Kind::Array;
               result.children.push_back(Canonical(array->ElementType()));
               if (array->ElementCount() != 0)
               {
                    const auto* sizeType = GetTypeContext().Get(TypeRequest{
                         .kind = TypeKind::Fundamental,
                         .data = PlatformIntegerRequest{.kind = PlatformIntegerKind::Size},
                    });
                    result.children.push_back(
                         Pattern{.kind = Kind::Value, .type = sizeType, .indexOrValue = array->ElementCount()});
               }
          }
          else if (const auto* ptr = type->CastTo<typeSystem::PointerType>())
          {
               result.kind = Kind::Pointer;
               result.children.push_back(Canonical(ptr->BaseType()));
          }
          else if (const auto* ref = type->CastTo<typeSystem::ReferenceType>())
          {
               result.kind = ref->GetKind() == typeSystem::ReferenceType::Kind::LValue ? Kind::LValue : Kind::RValue;
               result.children.push_back(Canonical(ref->BaseType()));
          }
          else if (result.isConst || result.isVolatile)
          {
               auto request = IR::ResolvedTypeToRequest(type, false, false);
               request.qualifiers = typeSystem::Qualifiers::None;
               result.type = GetTypeContext().Get(request);
          }
          else
               result.type = type;
          return result;
     }

     SpecialisationPatternBuilder::Type SpecialisationPatternBuilder::TryGetType(const Pattern& pattern)
     {
          if (pattern.kind == Kind::Type) return pattern.type;
          if (pattern.kind == Kind::Array && !pattern.children.empty())
          {
               const auto* elementType = TryGetType(pattern.children.front());
               if (elementType == nullptr) return nullptr;
               const auto size = pattern.children.size() > 1 ? pattern.children[1].indexOrValue : 0;
               return GetTypeContext().Get(TypeRequest{
                    .kind = TypeKind::Compound,
                    .data = BoundedArrayRequest{.elementType = elementType, .size = size},
               });
          }
          if (pattern.children.size() != 1) return nullptr;

          const auto* elementType = TryGetType(pattern.children.front());
          if (elementType == nullptr) return nullptr;

          if (pattern.kind == Kind::Pointer)
          {
               const auto qualifiers = pattern.isConst      ? pattern.isVolatile ? typeSystem::Qualifiers::ConstVolatile
                                                                                 : typeSystem::Qualifiers::Const
                                       : pattern.isVolatile ? typeSystem::Qualifiers::Volatile
                                                            : typeSystem::Qualifiers::None;
               return GetTypeContext().Get(TypeRequest{
                    .kind = TypeKind::Compound,
                    .qualifiers = qualifiers,
                    .data = PointerRequest{.elementType = elementType},
               });
          }
          if (pattern.kind == Kind::LValue || pattern.kind == Kind::RValue)
               return GetTypeContext().Get(TypeRequest{
                    .kind = TypeKind::Compound,
                    .data =
                         ReferenceRequest{
                              .elementType = elementType,
                              .kind = pattern.kind == Kind::LValue ? typeSystem::ReferenceType::Kind::LValue
                                                                   : typeSystem::ReferenceType::Kind::RValue,
                         },
               });
          return nullptr;
     }

     std::optional<SpecialisationPatternBuilder::Pattern> SpecialisationPatternBuilder::PatternForArgument(
          const TemplateSideTable::Argument& argument)
     {
          if (!argument.first || argument.isPack) return {};
          if (argument.second)
               return Pattern{.kind = Kind::Value, .type = argument.first, .indexOrValue = *argument.second};
          return Canonical(argument.first);
     }

     bool SpecialisationPatternBuilder::TryBindParameters(const ast::TemplateNode& specialisation,
                                                          const SpecialisationPatterns& specialisationArguments,
                                                          const SpecialisationPatterns& actualArguments,
                                                          NamespaceScope& scope) const
     {
          const auto& parameters = specialisation.Head().parameters;
          SpecialisationBindings bindings(parameters.size());
          if (!SpecialisationPatternMatcher::IsMatch(specialisationArguments, actualArguments, bindings)) return false;

          for (const auto index : std::views::iota(0uz, parameters.size()))
          {
               if (!bindings[index]) return false;
               const auto& parameter = parameters[index];
               const auto& name = ParameterName(parameter);
               if (name == nullptr) continue;
               const auto spelling = name->ToString(0);
               if (const auto* type = std::get_if<ast::TemplateTypeParameter>(&parameter))
               {
                    if (type->isVariadic) return false;
                    const auto* value = TryGetType(*bindings[index]);
                    if (value == nullptr) return false;
                    scope.typeAliases.emplace(spelling, value);
                    continue;
               }

               const auto& value = std::get<ast::FunctionParameter>(parameter);
               if (value.isParameterPack || bindings[index]->kind != Kind::Value || !bindings[index]->type)
                    return false;
               scope.templateConstants.try_emplace(spelling, bindings[index]->type, bindings[index]->indexOrValue);
          }
          return true;
     }

     const typeSystem::TemplateInfo* SpecialisationPatternBuilder::FindClassTemplate(const Scope* scope,
                                                                                     const std::string_view name,
                                                                                     const bool requireBody) const
     {
          const typeSystem::TemplateInfo* result = nullptr;
          for (const auto& [id, contexts] : this->_table->definitionScopes)
          {
               if (contexts.empty() || &contexts.back()->GetScope() != scope) continue;
               const auto& info = GetTypeContext().Template(id);

               if (info.syntax == nullptr) continue;
               const ast::Node* declaration = info.syntax->Declaration().get();
               if (const auto* member = dynamic_cast<const ast::MemberDeclarationNode*>(declaration))
                    declaration = member->Specifiers().definingTypeSpecifier.get();

               const auto* classType = dynamic_cast<const ast::ClassType*>(declaration);

               if (classType == nullptr || Name(classType->DeclaredId().get()) != name) continue;

               if (requireBody && !dynamic_cast<const ast::ClassDefNode*>(classType)) continue;
               if (result == nullptr || id < result->id) result = &info;
          }
          return result;
     }

     std::optional<SpecialisationPatternBuilder::Pattern> SpecialisationPatternBuilder::PatternFor(
          const ast::NodePointer& syntax, const Parameters& parameters, IR& ir, const Type expectedValue) const
     {
          if (syntax == nullptr) return {};

          const auto* basic = dynamic_cast<const ast::BasicType*>(syntax.get());
          if (basic != nullptr || dynamic_cast<const ast::IdentifierNode*>(syntax.get()))
          {
               const auto spelling = basic ? std::string{basic->Value().View()} : syntax->ToString(0);
               for (const auto i : std::views::iota(0uz, parameters.size()))
               {
                    const auto& name = ParameterName(parameters[i]);
                    if (!name || name->ToString(0) != spelling) continue;
                    const auto kind = std::holds_alternative<ast::TemplateTypeParameter>(parameters[i])
                                           ? Kind::TypeParameter
                                           : Kind::ValueParameter;
                    if (kind == Kind::ValueParameter)
                    {
                         const auto& valueParameter = std::get<ast::FunctionParameter>(parameters[i]);
                         if (valueParameter.isParameterPack || valueParameter.type == nullptr) return {};
                         auto declaredType = PatternFor(valueParameter.type, parameters, ir);
                         if (!declaredType) return {};
                         if (declaredType->kind == Kind::TypeParameter)
                              return Pattern{.kind = kind, .indexOrValue = i, .children = {*declaredType}};
                         const auto* type = ir.ParseType(valueParameter.type);
                         if (type == nullptr || type->CastTo<typeSystem::IntegralType>() == nullptr) return {};
                         return Pattern{.kind = kind, .type = type, .indexOrValue = i};
                    }
                    return Pattern{
                         .kind = kind,
                         .indexOrValue = i,
                         .isConst = basic && basic->IsConst(),
                         .isVolatile = basic && basic->IsVolatile(),
                    };
               }
          }
          if (expectedValue)
          {
               if (!dynamic_cast<const ast::IntegerLiteralNode*>(syntax.get()) &&
                   !dynamic_cast<const ast::BooleanLiteralNode*>(syntax.get()) &&
                   !dynamic_cast<const ast::CharacterLiteralNode*>(syntax.get()) && !parameters.empty())
                    return {};

               if (basic || dynamic_cast<const ast::PointerType*>(syntax.get()) ||
                   dynamic_cast<const ast::ReferenceType*>(syntax.get()))
                    return {};

               auto expression = ir.ParseExpression(syntax);
               if (expression == nullptr || !expression->IsConstantExpression() ||
                   ir.IsNarrowingConversion(expression, expectedValue))
                    return {};

               auto converted = ir.ConvertTo(std::move(expression), expectedValue);
               if (converted == nullptr) return {};

               const auto evaluated = converted->Value()->TryConstantEvaluate(EvaluationContext{});
               const auto* value = evaluated ? std::get_if<std::uint64_t>(&evaluated->variant) : nullptr;
               if (value == nullptr) return {};

               return Pattern{.kind = Kind::Value, .type = expectedValue, .indexOrValue = *value};
          }
          if (const auto* array = dynamic_cast<const ast::ArrayType*>(syntax.get()))
          {
               auto element = PatternFor(array->elementType, parameters, ir);
               if (!element || SpecialisationPatternMatcher::IsValue(*element)) return {};
               Pattern result{.kind = Kind::Array, .children = {*element}};
               if (array->size)
               {
                    const auto* sizeType = GetTypeContext().Get(TypeRequest{
                         .kind = TypeKind::Fundamental,
                         .data = PlatformIntegerRequest{.kind = PlatformIntegerKind::Size},
                    });
                    auto bound = PatternFor(array->size, parameters, ir, sizeType);
                    if (!bound || !SpecialisationPatternMatcher::IsValue(*bound)) return {};
                    result.children.push_back(std::move(*bound));
               }
               return result;
          }
          if (const auto* ptr = dynamic_cast<const ast::PointerType*>(syntax.get()))
          {
               auto child = PatternFor(ptr->BaseType(), parameters, ir);
               if (!child || SpecialisationPatternMatcher::IsValue(*child)) return {};
               return Pattern{
                    .kind = Kind::Pointer,
                    .isConst = ptr->IsConst(),
                    .isVolatile = ptr->IsVolatile(),
                    .children = {*child},
               };
          }
          if (const auto* ref = dynamic_cast<const ast::ReferenceType*>(syntax.get()))
          {
               auto child = PatternFor(ref->BaseType(), parameters, ir);
               if (!child || SpecialisationPatternMatcher::IsValue(*child)) return {};
               return Pattern{
                    .kind = ref->GetKind() == ast::ReferenceType::Kind::LValue ? Kind::LValue : Kind::RValue,
                    .children = {*child},
               };
          }
          if (const auto* id = dynamic_cast<const ast::SimpleTemplateIdNode*>(syntax.get()))
          {
               for (const auto& context : ir.GetContext().contextSequence | std::views::reverse)
               {
                    const auto* info = this->FindClassTemplate(&context->GetScope(), id->Value().View(), false);
                    if (info == nullptr) continue;
                    auto children = this->Arguments(*info, *id, parameters, ir, false);
                    if (!children) return {};
                    return Pattern{
                         .kind = Kind::Template,
                         .indexOrValue = std::to_underlying(info->id),
                         .isConst = id->isConst,
                         .isVolatile = id->isVolatile,
                         .children = std::move(*children),
                    };
               }
               return {};
          }
          if (!basic && !dynamic_cast<const ast::QualifiedType*>(syntax.get()) &&
              !dynamic_cast<const ast::ClassType*>(syntax.get()))
               return {};

          auto request = ir.TypeASTToRequest(syntax, false);
          if (request.kind == TypeKind::Error) return {};

          const auto* type = GetTypeContext().Get(request);
          if (type == nullptr) return {};

          return Canonical(type);
     }

     std::optional<SpecialisationPatternBuilder::Patterns> SpecialisationPatternBuilder::Arguments(
          const typeSystem::TemplateInfo& primary, const ast::SimpleTemplateIdNode& id, const Parameters& parameters,
          IR& ir, const bool allowTrailing) const
     {
          const auto& params = primary.syntax->Head().parameters;
          if (id.Arguments().size() > params.size() || (!allowTrailing && id.Arguments().size() != params.size()))
               return {};

          Context definition = *this->_context;
          definition.contextSequence = this->_table->definitionScopes.at(primary.id);
          NamespaceScope local;
          local.parentScope = &definition.contextSequence.back()->GetScope();
          definition.contextSequence.push_back(std::make_shared<NamespaceContext>(&local));
          IR primaryIR{&definition};

          Patterns result;
          for (const auto [param, arg] : std::views::zip(params, id.Arguments()))
          {
               const auto* value = std::get_if<ast::FunctionParameter>(&param);
               Type expected{};
               if (value)
               {
                    if (!value->type || value->isParameterPack) return {};
                    expected = primaryIR.ParseType(value->type);
                    if (!expected || !expected->CastTo<typeSystem::IntegralType>()) return {};
               }
               else if (std::get<ast::TemplateTypeParameter>(param).isVariadic)
                    return {};
               auto pattern = this->PatternFor(arg, parameters, ir, expected);
               if (!pattern || SpecialisationPatternMatcher::IsValue(*pattern) != (value != nullptr)) return {};
               const auto& name = ParameterName(param);
               if (value == nullptr && name && parameters.empty() && pattern->kind != Kind::Template)
               {
                    const auto* type = GetTypeContext().Get(ir.TypeASTToRequest(arg, false));
                    if (type == nullptr) return {};
                    local.typeAliases.emplace(name->ToString(0), type);
               }
               result.push_back(std::move(*pattern));
          }
          return result;
     }

     std::optional<SpecialisationPatternBuilder::Patterns> SpecialisationPatternBuilder::Signature(
          const ast::NodePointer* type, const std::span<const ast::FunctionParameter> parameters,
          const ast::Declarator* declarator, const Parameters& templateParameters, IR& ir) const
     {
          Patterns result;
          if (type && *type)
          {
               auto pattern = this->PatternFor(*type, templateParameters, ir);
               if (!pattern) return {};
               if (declarator)
               {
                    for (const auto& op : declarator->ptrOperators)
                    {
                         using Op = ast::PtrOperator::Kind;
                         if (op.kind == Op::PointerToMember) return {};
                         const auto kind = op.kind == Op::Pointer           ? Kind::Pointer
                                           : op.kind == Op::LValueReference ? Kind::LValue
                                                                            : Kind::RValue;
                         pattern = Pattern{
                              .kind = kind,
                              .isConst = op.isConst,
                              .isVolatile = op.isVolatile,
                              .children = {*pattern},
                         };
                    }
               }
               result.push_back(std::move(*pattern));
          }
          else
               result.push_back(
                    Canonical(GetTypeContext().Get(TypeRequest{.kind = TypeKind::Fundamental, .data = VoidRequest{}})));
          for (const auto& parameter : parameters)
          {
               if (parameter.isParameterPack) return {};
               auto pattern = this->PatternFor(parameter.type, templateParameters, ir);
               if (!pattern) return {};
               pattern->isConst = false;
               pattern->isVolatile = false;
               result.push_back(std::move(*pattern));
          }
          return result;
     }

     class SpecialisationRegistration
     {
          using Pattern = SpecialisationPattern;
          using Kind = Pattern::Kind;
          using Patterns = std::vector<Pattern>;
          using Parameters = std::vector<ast::TemplateParameter>;
          using Bindings = SpecialisationBindings;
          using Candidate = SpecialisationCandidate;
          using Type = typeSystem::NonowningTypePointer;

          IR* _ir{};
          Context* _context{};
          const ast::TemplateNode* _node{};
          TemplateSideTable* _table{};
          SpecialisationPatternBuilder _patterns;
          const ast::TemplateNode* _inner{};
          const Scope* _scope{};
          const TemplateSideTable::Specialisation* _owner{};
          std::size_t _heads{1};

          struct NamespaceName
          {
               template <typename T> decltype(auto) operator()(const T& scope) const
               {
                    return scope->Name();
               }
          };

          enum struct EntityForm : std::uint8_t
          {
               Class,
               Function,
               Variable,
          };

          struct Declaration
          {
               EntityForm form{};
               const ast::Node* name{};
               const ast::NodePointer* type{};
               std::span<const ast::FunctionParameter> parameters{};
               bool definition{};
               bool isFriend{};
               ast::StorageClassSpecifier storage{};
               bool variadic{};
               bool isConst{};
               bool isVolatile{};
               ast::RefQualifier ref{};
               const ast::NoexceptSpecifier* exception{};
               const ast::Declarator* declarator{};

               explicit Declaration(const ast::Node* node)
               {
                    const ast::FunctionSignature* signature = nullptr;
                    if (const auto* body = dynamic_cast<const ast::FunctionDefinitionNode*>(node))
                    {
                         definition = true;
                         signature = &body->Signature();
                    }
                    else if (const auto* prototype = dynamic_cast<const ast::FunctionDeclarationNode*>(node))
                         signature = &prototype->Signature();
                    if (signature)
                    {
                         form = EntityForm::Function;
                         name = signature->name.get();
                         type = &signature->type;
                         parameters = signature->parameters.parameters;
                         isFriend = signature->isFriend;
                         storage = signature->isExtern ? ast::StorageClassSpecifier::Extern
                                                       : signature->storageClassSpecifier;
                         variadic = signature->isVariadic;
                         isConst = signature->isConst;
                         isVolatile = signature->isVolatile;
                         ref = signature->refQualifier;
                         exception = &signature->noexceptSpecifier;
                         return;
                    }
                    if (const auto* member = dynamic_cast<const ast::MemberDeclarationNode*>(node))
                    {
                         const auto& spec = member->Specifiers();
                         type = &spec.definingTypeSpecifier;
                         isFriend = spec.isFriend;
                         storage = spec.storageSpecifier;
                         if (member->Declarators().size() == 1)
                         {
                              const auto& item = member->Declarators().front();
                              declarator = &item;
                              name = item.declaredIdExpression.get();
                              if (!item.IsFunction())
                              {
                                   form = EntityForm::Variable;
                                   definition = item.initialiser != nullptr;
                                   return;
                              }
                              if (item.suffixes.empty()) return;
                              const auto& suffix = std::get<ast::ParametersAndQualifiers>(item.suffixes.front());
                              form = EntityForm::Function;
                              parameters = suffix.parameters;
                              variadic = suffix.isVariadic;
                              isConst = suffix.isConst;
                              isVolatile = suffix.isVolatile;
                              ref = suffix.refQualifier;
                              exception = &suffix.noexceptSpecifier;
                              definition = item.functionBody != ast::FunctionBodyKind::None;
                              return;
                         }
                         node = type->get();
                    }
                    if (const auto* classType = dynamic_cast<const ast::ClassType*>(node))
                    {
                         name = classType->DeclaredId().get();
                         definition = dynamic_cast<const ast::ClassDefNode*>(node) != nullptr;
                    }
                    else if (const auto* var = dynamic_cast<const ast::VariableDeclarationNode*>(node);
                             var && var->Declarators().size() == 1)
                    {
                         form = EntityForm::Variable;
                         name = var->Declarators().front().name.get();
                         type = &var->Type();
                         isFriend = var->GetFlags().isFriend;
                         storage = var->GetFlags().storageClassSpecifier;
                         definition = var->Declarators().front().initialiser != nullptr;
                    }
               }
          };

          static void AddCandidate(std::vector<Candidate>& candidates, Candidate candidate, EntityForm form)
          {
               if (form == EntityForm::Function)
                    AddSpecialisationCandidate<FunctionTemplateCandidate>(candidates, std::move(candidate));
               else if (form == EntityForm::Class)
                    AddSpecialisationCandidate<ClassTemplateCandidate>(candidates, std::move(candidate));
               else
                    AddSpecialisationCandidate<VariableTemplateCandidate>(candidates, std::move(candidate));
          }

          [[nodiscard]] static const Candidate* FindBestCandidate(const std::vector<Candidate>& candidates,
                                                                  EntityForm form)
          {
               if (form == EntityForm::Function)
                    return FindMostSpecialisedCandidate<FunctionTemplateCandidate>(candidates);
               if (form == EntityForm::Class) return FindMostSpecialisedCandidate<ClassTemplateCandidate>(candidates);
               return FindMostSpecialisedCandidate<VariableTemplateCandidate>(candidates);
          }

          static const ast::Node* Terminal(const ast::Node* name)
          {
               if (const auto* path = dynamic_cast<const ast::QualifiedIdNode*>(name)) return path->Path().back().get();
               return name;
          }

          [[nodiscard]] bool ReportFailure(const std::string& message) const
          {
               DiagnosticSink::Report<diagnostics::TypeError>(*this->_context, message, this->_node->Source());
               return false;
          }

          bool CanResolveOwner(const ast::Node* name)
          {
               const auto* path = dynamic_cast<const ast::QualifiedIdNode*>(name);
               if (path == nullptr) return true;

               for (const auto& part : path->Path())
               {
                    if (part.get() == Terminal(name)) break;
                    if (dynamic_cast<const ast::GlobalScopeNode*>(part.get()))
                    {
                         this->_scope = this->_context->globalScope.get();
                         continue;
                    }
                    if (const auto* id = dynamic_cast<const ast::SimpleTemplateIdNode*>(part.get()))
                    {
                         if (this->_heads == 0) return false;

                         const auto request = this->_ir->TemplateTypeToRequest(*id, this->_scope, true);
                         if (request.kind == TypeKind::Error) return false;

                         const auto* type = GetTypeContext().Get(request);
                         const auto* classType = type ? type->CastTo<typeSystem::ClassType>() : nullptr;
                         if (classType == nullptr) return false;

                         auto found = this->_context->classTable->classes.find(classType->Info().id);
                         if (found == this->_context->classTable->classes.end() || !found->second.scope) return false;

                         this->_scope = found->second.scope;
                         this->_owner = nullptr;
                         for (const auto& item : this->_table->specialisations)
                         {
                              const auto* cached = std::get_if<Type>(&item.result);
                              if (cached && *cached == type && item.scope.get() == this->_scope->parentScope)
                              {
                                   this->_owner = &item;
                                   break;
                              }
                         }
                         if (!this->_owner) return false;
                         this->_heads--;
                         continue;
                    }

                    const auto qualifier = SpecialisationPatternBuilder::Name(part.get());
                    if (const auto it = this->_scope->classes.find(qualifier); it != this->_scope->classes.end())
                    {
                         const auto record = this->_context->classTable->classes.find(it->second);
                         if (record == this->_context->classTable->classes.end() || !record->second.scope) return false;

                         this->_scope = record->second.scope;
                         continue;
                    }
                    const auto* ns = dynamic_cast<const NamespaceScope*>(this->_scope);
                    if (!ns) return false;

                    const auto nested = std::ranges::find(ns->subNamespaces, qualifier, NamespaceName{});
                    if (nested == ns->subNamespaces.end()) return false;

                    this->_scope = nested->get();
               }
               return true;
          }

          bool IsFunctionMatch(Candidate& candidate, const Declaration& primary, const Declaration& decl,
                               const Parameters& params, IR& primaryIR) const
          {
               if (primary.parameters.size() != decl.parameters.size() || primary.variadic != decl.variadic ||
                   primary.isConst != decl.isConst || primary.isVolatile != decl.isVolatile || primary.ref != decl.ref)
                    return false;
               if (primary.exception && decl.exception)
               {
                    const auto expected = primaryIR.EvaluateNoexceptSpecifier(*primary.exception);
                    if (!expected || expected != this->_ir->EvaluateNoexceptSpecifier(*decl.exception)) return false;
               }
               auto pattern =
                    this->_patterns.Signature(primary.type, primary.parameters, primary.declarator, params, primaryIR);
               auto actual = this->_patterns.Signature(decl.type, decl.parameters, decl.declarator,
                                                       this->_inner->Head().parameters, *this->_ir);
               if (!pattern || !actual) return false;
               if (!this->_inner->IsExplicitSpecialisation())
               {
                    if (*pattern != *actual) return false;
                    if (candidate.member) candidate.signature = std::move(*pattern);
                    return true;
               }
               Bindings bindings(params.size());
               for (std::size_t i = 0; i < candidate.arguments.size(); i++) bindings[i] = candidate.arguments[i];
               for (auto [parameter, argument] : std::views::zip(*pattern, *actual) | std::views::drop(1))
               {
                    if (parameter.kind != Kind::RValue || argument.kind != Kind::LValue) continue;
                    const auto& target = parameter.children.front();
                    if (target.kind == Kind::TypeParameter && !target.isConst && !target.isVolatile)
                         argument = Pattern{.kind = Kind::RValue, .children = {argument}};
               }
               if (!SpecialisationPatternMatcher::IsMatch(*pattern, *actual, bindings)) return false;
               candidate.arguments.clear();
               for (const auto& binding : bindings)
               {
                    if (!binding) return false;
                    candidate.arguments.push_back(*binding);
               }
               if (candidate.member) candidate.signature = std::move(*pattern);
               return true;
          }

          [[nodiscard]] bool IsSpecialisationLate(const Candidate& candidate) const
          {
               if (candidate.member) return false;
               for (const auto& cached : this->_table->specialisations)
               {
                    if (cached.templateId != candidate.id || cached.inProgress || cached.deferredClass ||
                        std::holds_alternative<std::monostate>(cached.result))
                         continue;
                    if (const auto* function = std::get_if<std::shared_ptr<FunctionScope>>(&cached.result);
                        function && (!*function || !(*function)->isMemberFunctionDefined))
                         continue;
                    Patterns actual;
                    for (const auto& arg : cached.arguments)
                    {
                         auto pattern = SpecialisationPatternBuilder::PatternForArgument(arg);
                         if (!pattern) break;
                         actual.push_back(std::move(*pattern));
                    }
                    Bindings bindings(this->_inner->Head().parameters.size());
                    if (actual.size() == cached.arguments.size() &&
                        SpecialisationPatternMatcher::IsMatch(candidate.arguments, actual, bindings))
                         return true;
               }
               return false;
          }

          bool TryRecord(const Candidate& candidate, bool definition)
          {
               auto& records = this->_table->declaredSpecialisations;
               auto previous = records.begin();
               while (previous != records.end() &&
                      (previous->primary != candidate.id || previous->member != candidate.member ||
                       previous->arguments != candidate.arguments))
                    previous++;
               auto syntax = std::shared_ptr<const ast::TemplateNode>{this->_context->astOwner, this->_node};
               if (previous != records.end())
               {
                    if (definition && previous->definition)
                    {
                         return ReportFailure("Redefinition of template specialisation");
                    }
                    if (definition)
                    {
                         previous->definition = std::move(syntax);
                         previous->scopes = this->_context->contextSequence;
                    }
                    return true;
               }
               if (this->IsSpecialisationLate(candidate))
                    return this->ReportFailure("Specialisation after instantiation");
               records.push_back({
                    .primary = candidate.id,
                    .member = candidate.member,
                    .arguments = candidate.arguments,
                    .declaration = syntax,
                    .definition = definition ? syntax : nullptr,
                    .scopes = this->_context->contextSequence,
               });
               return true;
          }

     public:
          SpecialisationRegistration(IR& ir, const ast::TemplateNode& node)
              : _ir(&ir), _context(&ir.GetContext()), _node(&node), _table(&*ir.GetContext().templateTable),
                _patterns(ir.GetContext(), *ir.GetContext().templateTable), _inner(&node),
                _scope(&ir.GetContext().contextSequence.back()->GetScope())
          {
          }

          bool TryRegister()
          {
               while (const auto* next = dynamic_cast<const ast::TemplateNode*>(this->_inner->Declaration().get()))
               {
                    if (!this->_inner->IsExplicitSpecialisation())
                    {
                         return ReportFailure("Unsupported dependent enclosing template head");
                    }
                    this->_heads++;
                    this->_inner = next;
               }
               const Declaration decl(this->_inner->Declaration().get());
               if (!decl.name) return ReportFailure("Invalid template specialisation declaration");
               if (decl.isFriend) return ReportFailure("A specialisation cannot be a friend declaration");
               if (this->_inner->IsExplicitSpecialisation() && decl.storage != ast::StorageClassSpecifier::None &&
                   decl.storage != ast::StorageClassSpecifier::ThreadLocal)
                    return ReportFailure("Invalid storage class on explicit specialisation");
               for (const auto& param : decl.parameters)
                    if (param.defaultInitialiser)
                         return ReportFailure("Default function argument on explicit specialisation");
               if (!this->CanResolveOwner(decl.name)) return ReportFailure("Invalid scope for template specialisation");
               const auto& current = this->_context->contextSequence.back()->GetScope();
               const auto* enclosing = this->_scope;
               while (enclosing && enclosing != &current) enclosing = enclosing->parentScope;
               if (enclosing == nullptr) return ReportFailure("Invalid scope for template specialisation");
               const auto* terminal = Terminal(decl.name);
               const auto* id = dynamic_cast<const ast::SimpleTemplateIdNode*>(terminal);
               const auto name = SpecialisationPatternBuilder::Name(terminal);
               std::vector<Candidate> candidates;
               if (this->_owner && !this->_heads)
               {
                    const auto& info = GetTypeContext().Template(this->_owner->templateId);
                    const auto* nested =
                         dynamic_cast<const ast::MemberDeclarationNode*>(info.syntax->Declaration().get());
                    const auto* body = dynamic_cast<const ast::ClassDefNode*>(
                         nested ? nested->Specifiers().definingTypeSpecifier.get() : info.syntax->Declaration().get());
                    if (body == nullptr || id) return ReportFailure("Invalid member specialisation head");
                    Context definition = *this->_context;
                    definition.contextSequence = this->_table->definitionScopes.at(info.id);
                    definition.contextSequence.push_back(std::make_shared<NamespaceContext>(this->_owner->scope.get()));
                    IR primaryIR{&definition};
                    for (const auto& member : body->MemberSpecifiers())
                    {
                         const Declaration primary(member.get());
                         if (primary.form != decl.form || SpecialisationPatternBuilder::Name(primary.name) != name)
                              continue;

                         Candidate candidate{.id = info.id, .member = member.get()};
                         if (primary.form == EntityForm::Function &&
                             !this->IsFunctionMatch(candidate, primary, decl, {}, primaryIR))
                              continue;

                         if (primary.form == EntityForm::Variable &&
                             !(primary.storage & ast::StorageClassSpecifier::Static))
                              continue;
                         for (const auto& arg : this->_owner->arguments)
                         {
                              auto pattern = SpecialisationPatternBuilder::PatternForArgument(arg);
                              if (!pattern) return ReportFailure("Unsupported enclosing template argument");
                              candidate.arguments.push_back(std::move(*pattern));
                         }
                         AddCandidate(candidates, std::move(candidate), decl.form);
                    }
               }
               else
               {
                    if (this->_heads != 1) return ReportFailure("Invalid number of template heads for specialisation");

                    std::vector<typeSystem::TemplateId> visible;
                    for (const auto& [primaryId, scopes] : this->_table->definitionScopes)
                         if (!scopes.empty() && &scopes.back()->GetScope() == this->_scope)
                              visible.push_back(primaryId);

                    std::ranges::sort(visible);
                    for (const auto primaryId : visible)
                    {
                         const auto& scopes = this->_table->definitionScopes.at(primaryId);
                         const auto& info = GetTypeContext().Template(primaryId);
                         if (!info.syntax) continue;
                         const Declaration primary(info.syntax->Declaration().get());
                         if (primary.form != decl.form || SpecialisationPatternBuilder::Name(primary.name) != name)
                              continue;
                         Candidate candidate{.id = primaryId};
                         if (id)
                         {
                              auto arguments = this->_patterns.Arguments(info, *id, this->_inner->Head().parameters,
                                                                         *this->_ir, decl.form == EntityForm::Function);
                              if (!arguments) continue;
                              candidate.arguments = std::move(*arguments);
                         }
                         else if (this->_owner && !this->_inner->IsExplicitSpecialisation())
                         {
                              const auto& params = this->_inner->Head().parameters;
                              const auto& original = info.syntax->Head().parameters;
                              if (params.size() != original.size()) continue;
                              for (const auto [left, right] : std::views::zip(params, original))
                              {
                                   if (left.index() != right.index()) break;
                                   const auto kind = std::holds_alternative<ast::TemplateTypeParameter>(left)
                                                          ? Kind::TypeParameter
                                                          : Kind::ValueParameter;
                                   candidate.arguments.push_back(
                                        {.kind = kind, .indexOrValue = candidate.arguments.size()});
                              }
                              if (candidate.arguments.size() != params.size()) continue;
                         }
                         else if (decl.form != EntityForm::Function)
                              continue;
                         if (decl.form == EntityForm::Function)
                         {
                              Context definition = *this->_context;
                              definition.contextSequence = scopes;
                              IR primaryIR{&definition};
                              if (!this->IsFunctionMatch(candidate, primary, decl, info.syntax->Head().parameters,
                                                         primaryIR))
                                   continue;
                         }
                         AddCandidate(candidates, std::move(candidate), decl.form);
                    }
               }
               if (candidates.empty())
                    return ReportFailure(std::format("No matching primary template for specialisation of '{}'", name));

               const auto* best = FindBestCandidate(candidates, decl.form);
               if (best == nullptr) return ReportFailure(std::format("Ambiguous specialisation of '{}'", name));

               if (dynamic_cast<const ast::PartialSpecialisationNode*>(this->_inner))
               {
                    const auto& params = this->_inner->Head().parameters;
                    std::vector<bool> used(params.size());
                    for (const auto& argument : best->arguments)
                         SpecialisationPatternMatcher::MarkParameters(argument, used);
                    if (SpecialisationPatternMatcher::IsUndeduced(used))
                         return ReportFailure("Non-deducible parameter in partial specialisation");
                    if (params.size() == best->arguments.size() &&
                        SpecialisationPatternMatcher::IsPrimaryPattern(best->arguments))
                         return ReportFailure(
                              "Partial specialisation must be more specialised than the primary template");
               }
               const bool definition = decl.definition || (decl.form == EntityForm::Variable && !this->_owner &&
                                                           !dynamic_cast<const ClassScope*>(this->_scope));
               return this->TryRecord(*best, definition);
          }
     };

     void IR::RegisterSpecialisation(const ast::TemplateNode& node)
     {
          if (!SpecialisationRegistration{*this, node}.TryRegister()) return;
     }
} // namespace ecpps::ir
