#include "IR.h"
#include <RuntimeAssert.h>
#include <TypeSystem/TypeBase.h>
#include <format>
#include <iterator>
#include <ranges>
#include <string_view>
#include <unordered_map>
#include <variant>
#include <vector>
#include "Constexpr.h"
#include "Diagnostics.h"
#include "Execution/Context.h"
#include "Expressions.h"
#include "IR.Specialisations.h"
#include "NodeBase.h"
#include "Parsing/AST.h"
#include "Parsing/ASTs/Type.h"
#include "Parsing/Tokeniser.h"
#include "Shared/RangeCompat.h"
#include "TypeSystem/ClassType.h"
#include "TypeSystem/CompoundTypes.h"
#include "TypeSystem/TemplateInfo.h"

using IRNodePointer = ecpps::ir::NodePointer;
using ASTNodePointer = ecpps::ast::NodePointer;
using ecpps::Expression;

namespace ecpps::ir
{
     static void AppendTemplateInstantiationArgument(std::string& name, const TemplateSideTable::Argument& argument,
                                                     bool& isFirst)
     {
          if (!isFirst) name += ", ";
          isFirst = false;
          if (argument.first == nullptr)
          {
               name += '?';
               return;
          }
          name += argument.first->Name();
          if (argument.second.has_value()) name += std::format("={}", *argument.second);
     }

     static std::string TemplateInstantiationName(const std::string_view name,
                                                  const std::span<const TemplateSideTable::Argument> arguments)
     {
          std::string result{name};
          result += '<';
          bool isFirst = true;
          for (const auto& argument : arguments)
          {
               if (!argument.isPack)
               {
                    AppendTemplateInstantiationArgument(result, argument, isFirst);
                    continue;
               }
               if (argument.pack.empty())
               {
                    if (!isFirst) result += ", ";
                    isFirst = false;
                    result += "...";
                    continue;
               }
               for (const auto& packedArgument : argument.pack)
                    AppendTemplateInstantiationArgument(result, packedArgument, isFirst);
          }
          result += '>';
          return result;
     }

     static std::string QualifiedTemplateInstantiationName(const std::string_view name,
                                                           const std::deque<ContextPointer>& scopes)
     {
          std::string result{};
          for (const auto& context : scopes)
               if (const auto* nameSpace = dynamic_cast<const NamespaceScope*>(&context->GetScope());
                   nameSpace != nullptr && nameSpace->Name().has_value())
                    result += *nameSpace->Name() + "::";
          result += name;
          return result;
     }

     class TemplateInstantiationScope final
     {
          Context* _context{};
          bool _active{};

     public:
          TemplateInstantiationScope(Context& context, std::string name, const Location source, const bool active)
              : _context(&context), _active(active && source.line != 0)
          {
               if (this->_active)
                    this->_context->templateInstantiationTrace.push_back(
                         TemplateInstantiationFrame{.name = std::move(name), .source = source});
          }

          TemplateInstantiationScope(const TemplateInstantiationScope&) = delete;
          TemplateInstantiationScope& operator=(const TemplateInstantiationScope&) = delete;

          ~TemplateInstantiationScope(void)
          {
               if (this->_active) this->_context->templateInstantiationTrace.pop_back();
          }
     };

     static bool MatchesSpecialisationPattern(const TemplateSideTable::DeclaredSpecialisation& pattern,
                                              const TemplateSideTable::DeclaredSpecialisation& argument)
     {
          SpecialisationBindings bindings(pattern.declaration->Head().parameters.size());
          return SpecialisationPatternMatcher::IsMatch(pattern.arguments, argument.arguments, bindings);
     }

     static const TemplateSideTable::DeclaredSpecialisation* SelectMostSpecialised(
          const std::span<const TemplateSideTable::DeclaredSpecialisation* const> candidates)
     {
          const TemplateSideTable::DeclaredSpecialisation* selected = nullptr;
          for (const auto* candidate : candidates)
          {
               const bool isMostSpecialised = std::ranges::all_of(
                    candidates,
                    [candidate](const auto* other)
                    {
                         return candidate == other || (MatchesSpecialisationPattern(*other, *candidate) &&
                                                       !MatchesSpecialisationPattern(*candidate, *other));
                    });
               if (!isMostSpecialised) continue;
               if (selected != nullptr) return nullptr;
               selected = candidate;
          }
          return selected;
     }

     static bool IsVisibleTemplate(const Context& context, typeSystem::TemplateId id, const Scope* lookupScope)
     {
          const auto& definitions = context.templateTable->definitionScopes;
          const auto definition = definitions.find(id);
          if (definition == definitions.end() || definition->second.empty()) return false;

          const auto* scope = &definition->second.back()->GetScope();
          if (lookupScope) return scope == lookupScope;

          return scope == context.globalScope.get() || std::ranges::any_of(context.contextSequence,
                                                                           [scope](const auto& current)
                                                                           {
                                                                                return &current->GetScope() == scope;
                                                                           });
     }

     static std::string_view TypeTemplateName(const ast::Node* declaration)
     {
          if (const auto* classType = dynamic_cast<const ast::ClassType*>(declaration))
               return classType->Value().View();

          if (const auto* alias = dynamic_cast<const ast::TypeAliasNode*>(declaration))
               if (const auto* name = dynamic_cast<const ast::IdentifierNode*>(alias->AliasName().get()))
                    return name->Value().View();

          return {};
     }

     template <typename ResolveType> struct TemplateDeclarationCheck
     {
          Context* context{};
          ResolveType resolveType{};
          std::vector<std::string> localTypes{};
          bool isValid = true;

          void CheckTemplateId(const ast::SimpleTemplateIdNode& id)
          {
               const auto name = id.Value().View();
               if (std::ranges::contains(localTypes, name)) return;
               const auto& templates = GetTypeContext().Templates();
               const auto found =
                    std::ranges::find_if(templates,
                                         [&](const auto& info)
                                         {
                                              return info.syntax &&
                                                     TypeTemplateName(info.syntax->Declaration().get()) == name &&
                                                     IsVisibleTemplate(*context, info.id, nullptr);
                                         });

               if (found == templates.end())
               {
                    DiagnosticSink::Report<diagnostics::TypeError>(
                         *context, std::format("Unknown type name '{}'", name), id.Source());
                    isValid = false;
                    return;
               }

               for (const auto& [parameter, argument] : std::views::zip(found->parameters, id.Arguments()))
                    if (std::holds_alternative<typeSystem::TemplateTypeParameter>(parameter)) CheckType(argument);
          }

          void CheckType(const ast::NodePointer& type)
          {
               if (const auto* basic = dynamic_cast<const ast::BasicType*>(type.get()))
               {
                    if (std::ranges::contains(localTypes, basic->Value().View())) return;
                    if (!resolveType(type)) isValid = false;
               }
               else if (const auto* pointer = dynamic_cast<const ast::PointerType*>(type.get()))
                    CheckType(pointer->BaseType());
               else if (const auto* reference = dynamic_cast<const ast::ReferenceType*>(type.get()))
                    CheckType(reference->BaseType());
               else if (const auto* array = dynamic_cast<const ast::ArrayType*>(type.get()))
                    CheckType(array->elementType);
               else if (const auto* id = dynamic_cast<const ast::SimpleTemplateIdNode*>(type.get()))
               {
                    CheckTemplateId(*id);
               }
               else if (const auto* qualified = dynamic_cast<const ast::QualifiedType*>(type.get()))
               {
                    for (const auto& section : qualified->Sections())
                    {
                         if (const auto* name = dynamic_cast<const ast::BasicType*>(section.node.get());
                             name && std::ranges::contains(localTypes, name->Value().View()))
                              return;
                         if (dynamic_cast<const ast::SimpleTemplateIdNode*>(section.node.get()))
                         {
                              if (&section == &qualified->Sections()[0]) CheckType(section.node);
                              return;
                         }
                    }
                    if (dynamic_cast<const ast::SimpleTemplateIdNode*>(qualified->UnqualifiedType().get())) return;
                    if (!resolveType(type)) isValid = false;
               }
               else if (const auto* classType = dynamic_cast<const ast::ClassType*>(type.get()))
               {
                    localTypes.emplace_back(classType->Value().View());
                    const auto depth = localTypes.size();
                    if (const auto* definition = dynamic_cast<const ast::ClassDefNode*>(classType))
                    {
                         for (const auto& base : definition->Bases()) CheckType(base.node);
                         for (const auto& member : definition->MemberSpecifiers()) CheckDeclaration(member);
                    }
                    localTypes.resize(depth);
               }
          }

          void CheckSignature(const ast::FunctionSignature& signature)
          {
               CheckType(signature.type);
               for (const auto& parameter : signature.parameters.parameters) CheckType(parameter.type);
          }

          void CheckBody(const auto& body)
          {
               const auto depth = localTypes.size();
               for (const auto& statement : body) CheckDeclaration(statement);
               localTypes.resize(depth);
          }

          void CheckDeclaration(const ast::NodePointer& declaration)
          {
               if (const auto* prototype = dynamic_cast<const ast::FunctionDeclarationNode*>(declaration.get()))
                    CheckSignature(prototype->Signature());
               else if (const auto* definition = dynamic_cast<const ast::FunctionDefinitionNode*>(declaration.get()))
               {
                    CheckSignature(definition->Signature());
                    CheckBody(definition->Body());
               }
               else if (const auto* variable = dynamic_cast<const ast::VariableDeclarationNode*>(declaration.get()))
                    CheckType(variable->Type());
               else if (const auto* alias = dynamic_cast<const ast::TypeAliasNode*>(declaration.get()))
               {
                    CheckType(alias->TargetType());
                    localTypes.push_back(alias->AliasName()->ToString(0));
               }
               else if (const auto* member = dynamic_cast<const ast::MemberDeclarationNode*>(declaration.get()))
               {
                    CheckType(member->Specifiers().definingTypeSpecifier);
                    for (const auto& declarator : member->Declarators())
                    {
                         if (member->Specifiers().isTypedef && declarator.declaredIdExpression)
                              localTypes.push_back(declarator.declaredIdExpression->ToString(0));
                         CheckBody(declarator.body);
                         for (const auto& suffix : declarator.suffixes)
                              if (const auto* function = std::get_if<ast::ParametersAndQualifiers>(&suffix))
                                   for (const auto& parameter : function->parameters) CheckType(parameter.type);
                    }
               }
               else if (const auto* branch = dynamic_cast<const ast::IfStatementNode*>(declaration.get()))
               {
                    CheckBody(branch->Body());
                    CheckBody(branch->ElseBody());
               }
               else if (const auto* loop = dynamic_cast<const ast::WhileStatementNode*>(declaration.get()))
                    CheckBody(loop->Body());
               else if (const auto* doWhile = dynamic_cast<const ast::DoWhileStatementNode*>(declaration.get()))
                    CheckBody(doWhile->Body());
               else if (const auto* forLoop = dynamic_cast<const ast::ForStatementNode*>(declaration.get()))
               {
                    CheckDeclaration(forLoop->InitStatement());
                    CheckBody(forLoop->Body());
               }
               else if (const auto* nested = dynamic_cast<const ast::TemplateNode*>(declaration.get()))
               {
                    CheckTemplate(*nested);
                    if (const auto name = TypeTemplateName(nested->Declaration().get()); !name.empty())
                         localTypes.emplace_back(name);
               }
               else if (dynamic_cast<const ast::ClassType*>(declaration.get()))
                    CheckType(declaration);
          }

          void CheckTemplate(const ast::TemplateNode& syntax)
          {
               const auto depth = localTypes.size();
               for (const auto& parameter : syntax.Head().parameters)
               {
                    if (const auto* type = std::get_if<ast::TemplateTypeParameter>(&parameter))
                    {
                         CheckType(type->defaultValue);
                         if (type->name) localTypes.push_back(type->name->ToString(0));
                    }
                    else
                         CheckType(std::get<ast::FunctionParameter>(parameter).type);
               }
               CheckDeclaration(syntax.Declaration());
               localTypes.resize(depth);
          }
     };
} // namespace ecpps::ir

void ecpps::ir::IR::ParseTemplateNode(const ast::TemplateNode& node)
{
     TemplateDeclarationCheck check{
          .context = &GetContext(),
          .resolveType =
               [this](const ast::NodePointer& type)
          {
               return ParseType(type) != nullptr;
          },
     };
     check.CheckTemplate(node);

     if (node.IsExplicitSpecialisation() || dynamic_cast<const ast::PartialSpecialisationNode*>(&node) ||
         dynamic_cast<const ast::TemplateNode*>(node.Declaration().get()))
     {
          RegisterSpecialisation(node);
          return;
     }
     const auto& head = node.Head();
     if (const auto* deletedDefinition = dynamic_cast<const ast::FunctionDefinitionNode*>(node.Declaration().get());
         deletedDefinition != nullptr && deletedDefinition->BodyKind() == ast::FunctionBodyKind::Deleted)
     {
          const auto& signature = deletedDefinition->Signature();
          for (const auto& previous : GetTypeContext().Templates())
          {
               if (previous.syntax == nullptr) continue;

               const auto previousDefinition = this->GetContext().templateTable->definitionScopes.find(previous.id);
               if (previousDefinition == this->GetContext().templateTable->definitionScopes.end() ||
                   previousDefinition->second.empty() ||
                   &previousDefinition->second.back()->GetScope() !=
                        &this->GetContext().contextSequence.back()->GetScope())
                    continue;

               const auto* previousDefinitionNode =
                    dynamic_cast<const ast::FunctionDefinitionNode*>(previous.syntax->Declaration().get());
               const auto* previousDeclarationNode =
                    dynamic_cast<const ast::FunctionDeclarationNode*>(previous.syntax->Declaration().get());
               const ast::FunctionSignature* previousSignature =
                    previousDefinitionNode != nullptr    ? &previousDefinitionNode->Signature()
                    : previousDeclarationNode != nullptr ? &previousDeclarationNode->Signature()
                                                         : nullptr;
               if (previousSignature != nullptr && signature.ToString() == previousSignature->ToString())
               {
                    DiagnosticSink::Report(
                         this->GetContext(),
                         diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                              "A deleted definition of a function shall be the first declaration of the function",
                              node.Source()));
                    return;
               }
          }
     }
     std::vector<typeSystem::TemplateParameter> parameters =
          head.parameters |
          std::views::transform(
               [](const ast::TemplateParameter& param)
               {
                    return std::visit(
                         OverloadedVisitor{
                              [](const ast::TemplateTypeParameter& typeParam) -> typeSystem::TemplateParameter
                              {
                                   return typeSystem::TemplateTypeParameter{
                                        .name = typeParam.name == nullptr ? "" : typeParam.name->ToString(0),
                                        .isVariadic = typeParam.isVariadic,
                                   };
                              },
                              [](const ast::FunctionParameter& typeParam) -> typeSystem::TemplateParameter
                              {
                                   return typeSystem::TemplateNonTypeParameter{
                                        .isVariadic = typeParam.isParameterPack,
                                   }; // TODO: meow
                              },
                         },
                         param);
               }) |
          detail::ToVector;
     typeSystem::TemplateInfo info{.source = node.Source(), .parameters = std::move(parameters)};
     if (const auto& owner = this->GetContext().astOwner; owner != nullptr)
          info.syntax = std::shared_ptr<const ast::TemplateNode>{owner, &node};
     const auto id = GetTypeContext().DeclareTemplate(std::move(info));
     this->GetContext().templateTable->definitionScopes.emplace(id, this->GetContext().contextSequence);
}

std::string_view ecpps::ir::Context::TemplateName(const ecpps::ast::Node* declaration)
{
     using namespace ecpps::ast;
     const Node* name = nullptr;
     if (const auto* prototype = dynamic_cast<const FunctionDeclarationNode*>(declaration))
          name = prototype->Signature().name.get();
     else if (const auto* definition = dynamic_cast<const FunctionDefinitionNode*>(declaration))
          name = definition->Signature().name.get();
     else if (const auto* member = dynamic_cast<const MemberDeclarationNode*>(declaration))
     {
          if (member->Declarators().empty()) return TemplateName(member->Specifiers().definingTypeSpecifier.get());
          if (member->Declarators().size() == 1) name = member->Declarators().front().declaredIdExpression.get();
     }
     else if (const auto* variable = dynamic_cast<const VariableDeclarationNode*>(declaration);
              variable != nullptr && variable->Declarators().size() == 1)
          name = variable->Declarators().front().name.get();
     else
          return TypeTemplateName(declaration);

     const auto* identifier = dynamic_cast<const IdentifierNode*>(name);
     return identifier != nullptr ? identifier->Value().View() : std::string_view{};
}

bool ecpps::ir::Context::IsTypeArgument(const ecpps::ast::Node& argument)
{
     using namespace ecpps::ast;
     return dynamic_cast<const BasicType*>(&argument) != nullptr ||
            dynamic_cast<const ClassType*>(&argument) != nullptr ||
            dynamic_cast<const PointerType*>(&argument) != nullptr ||
            dynamic_cast<const ArrayType*>(&argument) != nullptr ||
            dynamic_cast<const ReferenceType*>(&argument) != nullptr ||
            dynamic_cast<const QualifiedType*>(&argument) != nullptr ||
            dynamic_cast<const SimpleTemplateIdNode*>(&argument) != nullptr;
}

std::optional<std::vector<ecpps::ir::TemplateSideTable::Argument>> ecpps::ir::IR::DeduceFunctionTemplateArguments(
     const typeSystem::TemplateInfo& info, const std::span<const ast::FunctionParameter> parameters,
     const std::span<const Expression> arguments)
{
     if (info.syntax == nullptr) return std::nullopt;

     const auto& templateParameters = info.syntax->Head().parameters;
     std::unordered_map<std::string, std::size_t> typeParameterIndices{};
     std::unordered_map<std::string, std::size_t> valueParameterIndices{};
     for (std::size_t index = 0; index < templateParameters.size(); index++)
     {
          const auto& parameter = templateParameters[index];
          const auto& name = std::visit(
               [](const auto& syntax) -> const ast::NodePointer&
               {
                    return syntax.name;
               },
               parameter);
          if (name == nullptr) continue;
          const auto spelling = name->ToString(0);
          if (std::holds_alternative<ast::TemplateTypeParameter>(parameter))
               typeParameterIndices.emplace(spelling, index);
          else
               valueParameterIndices.emplace(spelling, index);
     }

     std::vector<std::optional<TemplateSideTable::Argument>> deduced(templateParameters.size());
     const auto isVariadicTemplateParameter = [&](const std::size_t index)
     {
          return std::visit(
               OverloadedVisitor{
                    [](const ast::TemplateTypeParameter& parameter)
                    {
                         return parameter.isVariadic;
                    },
                    [](const ast::FunctionParameter& parameter)
                    {
                         return parameter.isParameterPack;
                    },
               },
               templateParameters[index]);
     };
     const auto bindType = [&](const std::size_t index, typeSystem::NonowningTypePointer type,
                               const std::optional<std::size_t> packElementIndex = std::nullopt)
     {
          if (type == nullptr) return false;
          const TemplateSideTable::Argument argument{.first = type, .second = std::nullopt};
          if (isVariadicTemplateParameter(index))
          {
               if (!packElementIndex.has_value()) return false;
               if (!deduced[index].has_value()) deduced[index] = TemplateSideTable::Argument{.isPack = true};
               auto& pack = deduced[index]->pack;
               if (*packElementIndex == pack.size()) pack.push_back(argument);
               else if (*packElementIndex >= pack.size() ||
                        !typeSystem::TypePointerEqual{}(pack[*packElementIndex].first, type))
                    return false;
               return true;
          }
          if (!deduced[index].has_value())
          {
               deduced[index] = argument;
               return true;
          }
          return !deduced[index]->second.has_value() &&
                 typeSystem::TypePointerEqual{}(deduced[index]->first, argument.first);
     };
     const auto bindValue = [&](const std::size_t index, const TemplateSideTable::Argument& argument,
                                const std::optional<std::size_t> packElementIndex = std::nullopt)
     {
          if (argument.first == nullptr || !argument.second.has_value()) return false;
          if (isVariadicTemplateParameter(index))
          {
               if (!packElementIndex.has_value()) return false;
               if (!deduced[index].has_value()) deduced[index] = TemplateSideTable::Argument{.isPack = true};
               auto& pack = deduced[index]->pack;
               if (*packElementIndex == pack.size()) pack.push_back(argument);
               else if (*packElementIndex >= pack.size() || pack[*packElementIndex] != argument)
                    return false;
               return true;
          }
          if (!deduced[index].has_value())
          {
               deduced[index] = argument;
               return true;
          }
          return deduced[index]->second == argument.second &&
                 typeSystem::TypePointerEqual{}(deduced[index]->first, argument.first);
     };
     const auto containsDeducedParameter = [&](const auto& self, const ast::Node& pattern) -> bool
     {
          if (const auto* basic = dynamic_cast<const ast::BasicType*>(&pattern))
               return typeParameterIndices.contains(std::string{basic->Value().View()});
          if (const auto* classType = dynamic_cast<const ast::ClassType*>(&pattern))
               return typeParameterIndices.contains(std::string{classType->Value().View()});
          if (const auto* identifier = dynamic_cast<const ast::IdentifierNode*>(&pattern))
               return valueParameterIndices.contains(std::string{identifier->Value().View()});
          if (dynamic_cast<const ast::QualifiedType*>(&pattern) != nullptr) return false;
          if (const auto* pointer = dynamic_cast<const ast::PointerType*>(&pattern))
               return self(self, *pointer->BaseType());
          if (const auto* reference = dynamic_cast<const ast::ReferenceType*>(&pattern))
               return self(self, *reference->BaseType());
          if (const auto* templateId = dynamic_cast<const ast::SimpleTemplateIdNode*>(&pattern))
               return std::ranges::any_of(templateId->Arguments(),
                                          [&](const auto& argument)
                                          {
                                               return argument != nullptr && self(self, *argument);
                                          });
          return false;
     };
     const auto isTypeArgument = [](const ast::Node& argument)
     {
          return dynamic_cast<const ast::BasicType*>(&argument) != nullptr ||
                 dynamic_cast<const ast::ClassType*>(&argument) != nullptr ||
                 dynamic_cast<const ast::PointerType*>(&argument) != nullptr ||
                 dynamic_cast<const ast::ReferenceType*>(&argument) != nullptr ||
                 dynamic_cast<const ast::QualifiedType*>(&argument) != nullptr ||
                 dynamic_cast<const ast::SimpleTemplateIdNode*>(&argument) != nullptr;
     };
     const auto markDeducedPack = [&](const auto& self, const ast::Node& pattern) -> void
     {
          const auto mark =
               [&](const std::unordered_map<std::string, std::size_t>& indices, const std::string_view name)
          {
               const auto found = indices.find(std::string{name});
               if (found != indices.end() && isVariadicTemplateParameter(found->second) &&
                   !deduced[found->second].has_value())
                    deduced[found->second] = TemplateSideTable::Argument{.isPack = true};
          };
          if (const auto* basic = dynamic_cast<const ast::BasicType*>(&pattern))
               mark(typeParameterIndices, basic->Value().View());
          else if (const auto* classType = dynamic_cast<const ast::ClassType*>(&pattern))
               mark(typeParameterIndices, classType->Value().View());
          else if (const auto* identifier = dynamic_cast<const ast::IdentifierNode*>(&pattern))
               mark(valueParameterIndices, identifier->Value().View());
          else if (const auto* pointer = dynamic_cast<const ast::PointerType*>(&pattern))
               self(self, *pointer->BaseType());
          else if (const auto* reference = dynamic_cast<const ast::ReferenceType*>(&pattern))
               self(self, *reference->BaseType());
          else if (const auto* templateId = dynamic_cast<const ast::SimpleTemplateIdNode*>(&pattern))
               for (const auto& argument : templateId->Arguments())
                    if (argument != nullptr) self(self, *argument);
     };
     const auto adjustCv = [&](typeSystem::NonowningTypePointer type, const bool patternConst,
                               const bool patternVolatile, const bool discardAll)
     {
          const auto* qualified = type != nullptr ? type->CastTo<typeSystem::QualifiedType>() : nullptr;
          if (qualified == nullptr) return type;
          const bool isConst = !discardAll && qualified->IsConst() && !patternConst;
          const bool isVolatile = !discardAll && qualified->IsVolatile() && !patternVolatile;
          auto request = ResolvedTypeToRequest(type, false, false);
          request.qualifiers =
               isConst ? (isVolatile ? typeSystem::Qualifiers::ConstVolatile : typeSystem::Qualifiers::Const)
                       : (isVolatile ? typeSystem::Qualifiers::Volatile : typeSystem::Qualifiers::None);
          return GetTypeContext().Get(request);
     };
     const auto findClassSpecialisation =
          [&](const typeSystem::ClassType& classType) -> const TemplateSideTable::Specialisation*
     {
          const auto& specialisations = this->GetContext().templateTable->specialisations;
          const auto found = std::ranges::find_if(
               specialisations,
               [&](const auto& specialisation)
               {
                    const auto* type = std::get_if<typeSystem::NonowningTypePointer>(&specialisation.result);
                    const auto* instance =
                         type != nullptr ? (*type)->template CastTo<typeSystem::ClassType>() : nullptr;
                    return instance != nullptr && instance->Info().id == classType.Info().id;
               });
          return found == specialisations.end() ? nullptr : &*found;
     };

     const auto matchType = [&](const auto& self, const ast::Node& pattern, typeSystem::NonowningTypePointer actual,
                                const bool topLevel, const std::size_t argumentIndex,
                                const std::optional<std::size_t> packElementIndex) -> bool
     {
          if (!containsDeducedParameter(containsDeducedParameter, pattern)) return true;
          if (actual == nullptr) return false;

          if (const auto* reference = dynamic_cast<const ast::ReferenceType*>(&pattern))
          {
               if (reference->GetKind() == ast::ReferenceType::Kind::RValue && argumentIndex < arguments.size() &&
                   arguments[argumentIndex]->IsLValue())
               {
                    const auto* parameter = dynamic_cast<const ast::BasicType*>(reference->BaseType().get());
                    if (parameter != nullptr && !parameter->IsConst() && !parameter->IsVolatile() &&
                        typeParameterIndices.contains(std::string{parameter->Value().View()}))
                    {
                         actual = GetTypeContext().Get(TypeRequest{
                              .kind = TypeKind::Compound,
                              .data =
                                   ReferenceRequest{
                                        .elementType = actual,
                                        .kind = typeSystem::ReferenceType::Kind::LValue,
                                   },
                         });
                    }
               }
               return self(self, *reference->BaseType(), actual, false, argumentIndex, packElementIndex);
          }
          if (const auto* basic = dynamic_cast<const ast::BasicType*>(&pattern))
          {
               const auto found = typeParameterIndices.find(std::string{basic->Value().View()});
               if (found == typeParameterIndices.end()) return true;
               const auto* adjusted = adjustCv(actual, topLevel ? false : basic->IsConst(),
                                               topLevel ? false : basic->IsVolatile(), topLevel);
               return bindType(found->second, adjusted, packElementIndex);
          }
          if (const auto* classPattern = dynamic_cast<const ast::ClassType*>(&pattern))
          {
               const auto found = typeParameterIndices.find(std::string{classPattern->Value().View()});
               if (found == typeParameterIndices.end()) return true;
               const auto* adjusted = adjustCv(actual, topLevel ? false : classPattern->IsConst(),
                                               topLevel ? false : classPattern->IsVolatile(), topLevel);
               return bindType(found->second, adjusted, packElementIndex);
          }
          if (const auto* pointer = dynamic_cast<const ast::PointerType*>(&pattern))
          {
               const auto* actualPointer = actual->CastTo<typeSystem::PointerType>();
               return actualPointer != nullptr && self(self, *pointer->BaseType(), actualPointer->BaseType(), false,
                                                       argumentIndex, packElementIndex);
          }
          if (const auto* templateId = dynamic_cast<const ast::SimpleTemplateIdNode*>(&pattern))
          {
               const auto* actualClass = actual->CastTo<typeSystem::ClassType>();
               if (actualClass == nullptr) return false;
               const auto* actualSpecialisation = findClassSpecialisation(*actualClass);
               if (actualSpecialisation == nullptr) return false;
               const auto templateInfo = std::ranges::find_if(
                    GetTypeContext().Templates(),
                    [&](const auto& candidate)
                    {
                         if (candidate.id != actualSpecialisation->templateId || candidate.syntax == nullptr)
                              return false;
                         const auto* classDeclaration =
                              dynamic_cast<const ast::ClassType*>(candidate.syntax->Declaration().get());
                         return classDeclaration != nullptr && classDeclaration->Value() == templateId->Value();
                    });
               if (templateInfo == GetTypeContext().Templates().end() ||
                   templateId->Arguments().size() != actualSpecialisation->arguments.size())
                    return false;
               for (const auto index : std::views::iota(0uz, templateId->Arguments().size()))
               {
                    const auto& argumentPattern = templateId->Arguments()[index];
                    const auto& argument = actualSpecialisation->arguments[index];
                    if (argumentPattern == nullptr) return false;
                    if (const auto* identifier = dynamic_cast<const ast::IdentifierNode*>(argumentPattern.get()))
                    {
                         const auto found = valueParameterIndices.find(std::string{identifier->Value().View()});
                         if (found != valueParameterIndices.end() &&
                             !bindValue(found->second, argument,
                                        isVariadicTemplateParameter(found->second) ? std::optional<std::size_t>{index}
                                                                                   : packElementIndex))
                              return false;
                    }
                    else if (isTypeArgument(*argumentPattern) &&
                             (!argument.second.has_value() &&
                              !self(self, *argumentPattern, argument.first, false, argumentIndex,
                                    packElementIndex.has_value() ? packElementIndex
                                                                 : std::optional<std::size_t>{index})))
                         return false;
               }
               return true;
          }
          return true;
     };

     std::size_t argumentIndex{};
     for (const auto parameterIndex : std::views::iota(0uz, parameters.size()))
     {
          const auto& parameter = parameters[parameterIndex];
          if (parameter.type == nullptr) return std::nullopt;
          if (parameter.isParameterPack)
          {
               if (parameterIndex + 1 != parameters.size()) return std::nullopt;
               markDeducedPack(markDeducedPack, *parameter.type);
               const auto packStart = argumentIndex;
               while (argumentIndex < arguments.size())
               {
                    if (arguments[argumentIndex] == nullptr) return std::nullopt;
                    const auto* actual = arguments[argumentIndex]->Type();
                    const bool parameterIsReference =
                         dynamic_cast<const ast::ReferenceType*>(parameter.type.get()) != nullptr;
                    if (!parameterIsReference)
                    {
                         if (const auto* array = actual->CastTo<typeSystem::ArrayType>())
                              actual = GetTypeContext().Get(TypeRequest{
                                   .kind = TypeKind::Compound,
                                   .data = PointerRequest{.elementType = array->ElementType()},
                              });
                         actual = adjustCv(actual, false, false, true);
                    }
                    const auto packIndex = argumentIndex - packStart;
                    if (!matchType(matchType, *parameter.type, actual, !parameterIsReference, argumentIndex, packIndex))
                         return std::nullopt;
                    ++argumentIndex;
               }
               continue;
          }

          if (argumentIndex >= arguments.size())
          {
               if (parameter.defaultInitialiser != nullptr) continue;
               return std::nullopt;
          }
          if (arguments[argumentIndex] == nullptr) return std::nullopt;
          const auto* actual = arguments[argumentIndex]->Type();
          const bool parameterIsReference = dynamic_cast<const ast::ReferenceType*>(parameter.type.get()) != nullptr;
          if (!parameterIsReference)
          {
               if (const auto* array = actual->CastTo<typeSystem::ArrayType>())
                    actual = GetTypeContext().Get(TypeRequest{
                         .kind = TypeKind::Compound,
                         .data = PointerRequest{.elementType = array->ElementType()},
                    });
               actual = adjustCv(actual, false, false, true);
          }
          if (!matchType(matchType, *parameter.type, actual, !parameterIsReference, argumentIndex, std::nullopt))
               return std::nullopt;
          ++argumentIndex;
     }
     if (argumentIndex != arguments.size()) return std::nullopt;

     std::vector<TemplateSideTable::Argument> result{};
     result.reserve(deduced.size());
     for (const auto& argument : deduced)
     {
          if (!argument.has_value()) return std::nullopt;
          result.push_back(*argument);
     }
     return result;
}

ecpps::ir::Context::Instantiation ecpps::ir::Context::FindAndInstantiate(const ast::SimpleTemplateIdNode& node,
                                                                         const Scope* lookupScope, bool requireComplete)
{
     bool foundName = false;
     const auto& arguments = node.Arguments();
     for (const auto& info : GetTypeContext().Templates())
     {
          if (info.syntax == nullptr || TemplateName(info.syntax->Declaration().get()) != node.Value().View()) continue;
          if (!IsVisibleTemplate(*this, info.id, lookupScope)) continue;
          foundName = true;

          // TODO: default values
          if (arguments.size() != info.parameters.size()) continue;

          if (std::ranges::equal(arguments, info.parameters,
                                 [](const ast::NodePointer& argument, const typeSystem::TemplateParameter& parameter)
                                 {
                                      return argument != nullptr &&
                                             IsTypeArgument(*argument) ==
                                                  std::holds_alternative<typeSystem::TemplateTypeParameter>(parameter);
                                 }))
               return TryInstantiate(node, info, requireComplete);
     }
     DiagnosticSink::Report<diagnostics::TypeError>(
          *this,
          foundName ? std::format("Template arguments do not match the parameters of '{}'", node.Value().View())
                    : std::format("Template '{}' not found", node.Value().View()),
          node.Source());
     return {};
}

static ecpps::ir::Context::Instantiation ResultCopy(const ecpps::ir::Context::Instantiation& result)
{
     return std::visit(
          [](const auto& value) -> ecpps::ir::Context::Instantiation
          {
               if constexpr (std::is_same_v<std::decay_t<decltype(value)>, ecpps::ir::Variable>)
                    return ecpps::ir::Variable{
                         value.Name().value(),    value.type, value.storageDuration, value.declarationSource,
                         value.isExplicitlyConst,
                    };
               else
                    return value;
          },
          result);
};

ecpps::ir::Context::Instantiation ecpps::ir::Context::TryInstantiate(const ast::SimpleTemplateIdNode& node,
                                                                     const typeSystem::TemplateInfo& info,
                                                                     bool requireComplete, InstantiationMode mode)
{
     if (info.syntax == nullptr || info.syntax->Declaration() == nullptr) return {};

     const auto* memberClass = dynamic_cast<const ast::MemberDeclarationNode*>(info.syntax->Declaration().get());
     const auto& declarationAst = memberClass && memberClass->Declarators().empty()
                                       ? memberClass->Specifiers().definingTypeSpecifier
                                       : info.syntax->Declaration();
     const auto& parameters = info.syntax->Head().parameters;
     const auto& arguments = node.Arguments();
     const auto definition = templateTable->definitionScopes.find(info.id);

     if (definition == templateTable->definitionScopes.end() || definition->second.empty() ||
         parameters.size() != arguments.size())
          return {};

     IR argumentIR{this};
     Context instantiationContext = *this;
     instantiationContext.contextSequence = definition->second;
     IR declarationIR{&instantiationContext};

     auto scope = std::make_shared<NamespaceScope>(
          std::format("__ecpps_template_{}_{}", std::to_underlying(info.id), templateTable->specialisations.size()));

     scope->parentScope = &definition->second.back()->GetScope();
     instantiationContext.contextSequence.push_back(std::make_shared<NamespaceContext>(scope.get()));

     std::vector<TemplateSideTable::Argument> bindings{};
     bindings.reserve(arguments.size());

     for (const auto index : std::views::iota(0uz, arguments.size()))
     {
          if (const auto* parameter = std::get_if<ast::TemplateTypeParameter>(&parameters[index]))
          {
               const auto* type = GetTypeContext().Get(argumentIR.TypeASTToRequest(arguments[index], false));
               if (type == nullptr) return {};
               bindings.emplace_back(type, std::nullopt);
               if (parameter->name != nullptr) scope->typeAliases.emplace(parameter->name->ToString(0), type);
               continue;
          }

          const auto& parameter = std::get<ast::FunctionParameter>(parameters[index]);
          const auto* type = declarationIR.ParseType(parameter.type);
          if (type == nullptr) return {};
          auto expression = argumentIR.ParseExpression(arguments[index]);
          if (expression == nullptr) return {};
          if (expression->IsConstantExpression() && !argumentIR.IsNarrowingConversion(expression, type))
          {
               auto converted = argumentIR.ConvertTo(std::move(expression), type);
               if (converted == nullptr) return {};
               const auto evaluated = converted->Value()->TryConstantEvaluate(EvaluationContext{});
               const auto* value = evaluated ? std::get_if<std::uint64_t>(&evaluated->variant) : nullptr;
               if (value != nullptr)
               {
                    bindings.emplace_back(type, *value);
                    if (parameter.name != nullptr)
                         scope->templateConstants.try_emplace(parameter.name->ToString(0), type, *value);
                    continue;
               }
          }
          DiagnosticSink::Report<diagnostics::TypeError>(
               *this, "Expected an integral converted constant expression for template argument",
               arguments[index]->Source());
          return {};
     }

     std::vector<SpecialisationPattern> argumentPatterns;
     argumentPatterns.reserve(bindings.size());
     for (const auto& argument : bindings)
     {
          auto pattern = SpecialisationPatternBuilder::PatternForArgument(argument);
          if (!pattern)
          {
               argumentPatterns.clear();
               break;
          }
          argumentPatterns.push_back(std::move(*pattern));
     }

     const auto* primaryClass = dynamic_cast<const ast::ClassType*>(declarationAst.get());
     const TemplateSideTable::DeclaredSpecialisation* declaredSpecialisation = nullptr;

     std::vector<const TemplateSideTable::DeclaredSpecialisation*> matchingPartialSpecialisations;
     if (primaryClass != nullptr)
          for (const auto& candidate : templateTable->declaredSpecialisations)
          {
               if (candidate.primary != info.id || candidate.member != nullptr || candidate.declaration == nullptr)
                    continue;
               if (candidate.declaration->IsExplicitSpecialisation())
               {
                    if (candidate.arguments == argumentPatterns)
                    {
                         declaredSpecialisation = &candidate;
                         break;
                    }
                    continue;
               }
               if (dynamic_cast<const ast::PartialSpecialisationNode*>(candidate.declaration.get()) == nullptr)
                    continue;
               SpecialisationBindings deduction(candidate.declaration->Head().parameters.size());
               if (SpecialisationPatternMatcher::IsMatch(candidate.arguments, argumentPatterns, deduction))
                    matchingPartialSpecialisations.push_back(&candidate);
          }

     if (declaredSpecialisation == nullptr)
          declaredSpecialisation = SelectMostSpecialised(matchingPartialSpecialisations);

     const bool hasDeclaredSpecialisation = declaredSpecialisation != nullptr;
     const ast::TemplateNode* selectedSpecialisation = nullptr;
     if (hasDeclaredSpecialisation)
     {
          selectedSpecialisation = declaredSpecialisation->definition != nullptr
                                        ? declaredSpecialisation->definition.get()
                                        : declaredSpecialisation->declaration.get();
          scope->typeAliases.clear();
          scope->typeAliasPacks.clear();
          scope->templateConstants.clear();
          scope->templateConstantPacks.clear();

          if (!declaredSpecialisation->scopes.empty())
          {
               scope->parentScope = &declaredSpecialisation->scopes.back()->GetScope();
               instantiationContext.contextSequence = declaredSpecialisation->scopes;
               instantiationContext.contextSequence.push_back(std::make_shared<NamespaceContext>(scope.get()));
          }
          if (const auto* partial = dynamic_cast<const ast::PartialSpecialisationNode*>(selectedSpecialisation);
              partial != nullptr)
          {
               SpecialisationPatternBuilder patternBuilder{*this, *templateTable};
               if (!patternBuilder.TryBindParameters(*partial, declaredSpecialisation->arguments, argumentPatterns,
                                                     *scope))
               {
                    DiagnosticSink::Report<diagnostics::TypeError>(
                         *this, "Unable to bind partial class template specialisation parameters", node.Source());
                    return {};
               }
          }
     }

     const bool isMemberTemplate = dynamic_cast<const ast::MemberDeclarationNode*>(declarationAst.get()) != nullptr;
     const auto qualifiedName =
          QualifiedTemplateInstantiationName(TemplateName(info.syntax->Declaration().get()), definition->second);
     const TemplateInstantiationScope instantiationScope{*this, TemplateInstantiationName(qualifiedName, bindings),
                                                         node.Source(),
                                                         mode == InstantiationMode::Definition && !isMemberTemplate};

     if (isMemberTemplate) return TryInstantiate(info, bindings, mode, node.Source());

     const auto cached = std::ranges::find_if(templateTable->specialisations,
                                              [&](const auto& entry)
                                              {
                                                   return entry.templateId == info.id && entry.arguments == bindings;
                                              });
     if (cached != templateTable->specialisations.end())
     {
          const auto& specialisation = *cached;
          if (specialisation.inProgress)
               DiagnosticSink::Report<diagnostics::TypeError>(*this, "Recursive template instantiation", node.Source());
          if (requireComplete)
               if (const auto* type = std::get_if<typeSystem::NonowningTypePointer>(&specialisation.result))
                    if (const auto* classType = (*type)->CastTo<typeSystem::ClassType>();
                        classType != nullptr && !classType->IsComplete())
                         CompleteTemplateClass(classType->Info().id);
          return ResultCopy(specialisation.result);
     }

     auto& specialisation = templateTable->specialisations.emplace_back(info.id, std::move(bindings), scope);
     const auto diagnosticsBefore = DiagnosticSink::Count(*this);
     const auto& selectedSyntax =
          selectedSpecialisation != nullptr ? selectedSpecialisation->Declaration() : declarationAst;
     const auto* selectedMemberClass = dynamic_cast<const ast::MemberDeclarationNode*>(selectedSyntax.get());
     const auto& selectedDeclaration = selectedMemberClass != nullptr && selectedMemberClass->Declarators().empty()
                                            ? selectedMemberClass->Specifiers().definingTypeSpecifier
                                            : selectedSyntax;
     specialisation.result = declarationIR.ParseTemplateSpecialisation(selectedDeclaration, *scope, requireComplete);
     specialisation.deferredClass =
          !requireComplete && dynamic_cast<const ast::ClassDefNode*>(selectedDeclaration.get()) != nullptr;
     specialisation.inProgress = false;

     if (std::ranges::any_of(DiagnosticSink::List(*this) | std::views::drop(diagnosticsBefore),
                             [](const auto& diagnostic)
                             {
                                  return diagnostic->Level() == diagnostics::DiagnosticsLevel::Error;
                             }))
     {
          specialisation.result = {};
     }

     if (!std::holds_alternative<std::monostate>(specialisation.result))
     {
          auto& built = templateTable->built;
          built.insert(built.end(), std::make_move_iterator(declarationIR._built.begin()),
                       std::make_move_iterator(declarationIR._built.end()));
     }

     return ResultCopy(specialisation.result);
}

ecpps::ir::Context::Instantiation ecpps::ir::Context::TryInstantiate(
     const typeSystem::TemplateInfo& info, std::span<const TemplateSideTable::Argument> arguments,
     InstantiationMode mode, const Location source)
{
     if (info.syntax == nullptr || info.syntax->Head().parameters.size() != arguments.size()) return {};

     const auto* declaration = dynamic_cast<const ast::MemberDeclarationNode*>(info.syntax->Declaration().get());
     const auto definition = templateTable->definitionScopes.find(info.id);
     if (definition == templateTable->definitionScopes.end() || definition->second.empty()) return {};
     const auto qualifiedName =
          QualifiedTemplateInstantiationName(TemplateName(info.syntax->Declaration().get()), definition->second);
     const TemplateInstantiationScope instantiationScope{*this, TemplateInstantiationName(qualifiedName, arguments),
                                                         source, mode == InstantiationMode::Definition};

     const auto bindArguments = [&](NamespaceScope& scope)
     {
          for (const auto [parameter, argument] : std::views::zip(info.syntax->Head().parameters, arguments))
          {
               const bool isTypeParameter = std::holds_alternative<ast::TemplateTypeParameter>(parameter);
               const bool isVariadic = std::visit(
                    OverloadedVisitor{
                         [](const ast::TemplateTypeParameter& typeParameter)
                         {
                              return typeParameter.isVariadic;
                         },
                         [](const ast::FunctionParameter& valueParameter)
                         {
                              return valueParameter.isParameterPack;
                         },
                    },
                    parameter);
               if (argument.isPack != isVariadic) return false;

               const auto& name = std::visit(
                    [](const auto& parameterSyntax) -> const ast::NodePointer&
                    {
                         return parameterSyntax.name;
                    },
                    parameter);
               if (name == nullptr) continue;
               const auto nameString = name->ToString(0);

               if (argument.isPack)
               {
                    if (isTypeParameter)
                    {
                         std::vector<typeSystem::NonowningTypePointer> pack{};
                         pack.reserve(argument.pack.size());
                         for (const auto& element : argument.pack)
                         {
                              if (element.first == nullptr || element.second.has_value() || element.isPack)
                                   return false;
                              pack.push_back(element.first);
                         }
                         scope.typeAliasPacks.emplace(nameString, std::move(pack));
                    }
                    else
                    {
                         std::vector<std::pair<typeSystem::NonowningTypePointer, std::uint64_t>> pack{};
                         pack.reserve(argument.pack.size());
                         for (const auto& element : argument.pack)
                         {
                              if (element.first == nullptr || !element.second.has_value() || element.isPack)
                                   return false;
                              pack.emplace_back(element.first, *element.second);
                         }
                         scope.templateConstantPacks.emplace(nameString, std::move(pack));
                    }
                    continue;
               }

               if (argument.first == nullptr || argument.second.has_value() == isTypeParameter) return false;
               if (argument.second.has_value())
                    scope.templateConstants.try_emplace(nameString, argument.first, *argument.second);
               else
                    scope.typeAliases.emplace(nameString, argument.first);
          }
          return true;
     };

     if (declaration == nullptr)
     {
          const auto* functionDefinition =
               dynamic_cast<const ast::FunctionDefinitionNode*>(info.syntax->Declaration().get());
          const auto* functionDeclaration =
               dynamic_cast<const ast::FunctionDeclarationNode*>(info.syntax->Declaration().get());
          if (functionDefinition == nullptr && functionDeclaration == nullptr) return {};

          const auto cached = std::ranges::find_if(templateTable->specialisations,
                                                   [&](const auto& entry)
                                                   {
                                                        return entry.templateId == info.id &&
                                                               std::ranges::equal(entry.arguments, arguments);
                                                   });
          auto* specialisation = cached != templateTable->specialisations.end() ? &*cached : nullptr;
          if (specialisation == nullptr)
          {
               auto scope = std::make_shared<NamespaceScope>(std::format(
                    "__ecpps_template_{}_{}", std::to_underlying(info.id), templateTable->specialisations.size()));
               scope->parentScope = &definition->second.back()->GetScope();
               if (!bindArguments(*scope)) return {};

               specialisation = &templateTable->specialisations.emplace_back(
                    info.id, std::vector<TemplateSideTable::Argument>{arguments.begin(), arguments.end()}, scope);
               Diagnostics probeDiagnostics;
               Context probe = *this;
               probe.diagnostics =
                    std::ref(mode == InstantiationMode::DeclarationOnly ? probeDiagnostics : this->diagnostics.get());
               probe.contextSequence = definition->second;
               probe.contextSequence.push_back(std::make_shared<NamespaceContext>(scope.get()));
               IR declarationIR{&probe};
               specialisation->result = declarationIR.ParseTemplateSpecialisation(
                    info.syntax->Declaration(), *scope, true, mode == InstantiationMode::DeclarationOnly);
               specialisation->inProgress = false;
               if (std::ranges::any_of(probeDiagnostics.diagnosticsList,
                                       [](const auto& diagnostic)
                                       {
                                            return diagnostic->Level() == diagnostics::DiagnosticsLevel::Error;
                                       }))
                    specialisation->result = {};
               if (const auto* function = std::get_if<std::shared_ptr<FunctionScope>>(&specialisation->result);
                   function != nullptr && *function != nullptr)
                    (*function)->templateId = info.id;
               if (mode == InstantiationMode::Definition &&
                   !std::holds_alternative<std::monostate>(specialisation->result))
               {
                    auto& built = templateTable->built;
                    built.insert(built.end(), std::make_move_iterator(declarationIR._built.begin()),
                                 std::make_move_iterator(declarationIR._built.end()));
               }
          }

          if (specialisation->inProgress) return {};
          if (mode == InstantiationMode::Definition && functionDefinition != nullptr)
               if (const auto* function = std::get_if<std::shared_ptr<FunctionScope>>(&specialisation->result);
                   function != nullptr && *function != nullptr && !(*function)->isMemberFunctionDefined)
               {
                    Context instantiation = *this;
                    instantiation.contextSequence = definition->second;
                    instantiation.contextSequence.push_back(
                         std::make_shared<NamespaceContext>(specialisation->scope.get()));
                    IR definitionIR{&instantiation};
                    definitionIR.ParseNode(info.syntax->Declaration());
                    auto& built = templateTable->built;
                    built.insert(built.end(), std::make_move_iterator(definitionIR._built.begin()),
                                 std::make_move_iterator(definitionIR._built.end()));
               }
          return ResultCopy(specialisation->result);
     }

     if (declaration->Declarators().size() != 1) return {};

     const auto& definitionContexts = definition->second;
     const auto* owner = dynamic_cast<const ClassContext*>(definitionContexts.back().get());
     if (owner == nullptr) return {};

     auto& ownerScope = definitionContexts.back()->GetScope<ClassScope>();
     const auto& member = declaration->Declarators().front();
     const ast::Declarator* declarator = &member;
     while (declarator->nested != nullptr) declarator = declarator->nested.get();
     if (declarator->declaredIdExpression == nullptr) return {};

     const auto access = ownerScope.memberAccess.find(declarator->declaredIdExpression->ToString(0));
     if (access == ownerScope.memberAccess.end()) return {};

     const auto cached = std::ranges::find_if(templateTable->specialisations,
                                              [&](const auto& entry)
                                              {
                                                   return entry.templateId == info.id &&
                                                          std::ranges::equal(entry.arguments, arguments);
                                              });

     auto* specialisation = cached != templateTable->specialisations.end() ? &*cached : nullptr;
     if (specialisation == nullptr)
     {
          auto scope = std::make_shared<NamespaceScope>(std::format(
               "__ecpps_template_{}_{}", std::to_underlying(info.id), templateTable->specialisations.size()));
          scope->parentScope = &ownerScope;
          if (!bindArguments(*scope)) return {};

          specialisation = &templateTable->specialisations.emplace_back(
               info.id, std::vector<TemplateSideTable::Argument>{arguments.begin(), arguments.end()}, scope);

          Diagnostics probeDiagnostics;
          Context probe = *this;
          probe.diagnostics = std::ref(probeDiagnostics);
          probe.contextSequence = definitionContexts;
          probe.contextSequence.push_back(std::make_shared<NamespaceContext>(scope.get()));

          ClassScope candidateScope;
          candidateScope.id = owner->classId;
          candidateScope.parentScope = &ownerScope;
          probe.contextSequence.push_back(std::make_shared<ClassContext>(&candidateScope, owner->classId));

          IR ir{&probe};
          std::vector<typeSystem::ClassField> fields;
          std::vector<IR::DeferredMemberInitialiser> initialisers;
          std::vector<IR::DeferredFunctionBody> bodies;
          ClassConstructor constructor;

          ir.ParseMemberDeclaration(*declaration, owner->classId, access->second, fields, initialisers, bodies,
                                    &constructor);
          specialisation->inProgress = false;

          if (std::ranges::any_of(probeDiagnostics.diagnosticsList,
                                  [](const auto& diagnostic)
                                  {
                                       return diagnostic->Level() == diagnostics::DiagnosticsLevel::Error;
                                  }))
               return {};
          auto function = constructor.function;

          if (function == nullptr && !candidateScope.functions.empty()) function = candidateScope.functions.front();

          if (function == nullptr) return {};

          function->parentScope = &ownerScope;
          function->templateId = info.id;
          function->isMemberFunctionDefined = false;
          specialisation->result = std::move(function);
     }

     if (specialisation->inProgress) return {};

     const auto* result = std::get_if<std::shared_ptr<FunctionScope>>(&specialisation->result);
     if (result == nullptr) return {};

     auto function = *result;
     if (mode == InstantiationMode::Definition && !function->isMemberFunctionDefined &&
         member.functionBody == ast::FunctionBodyKind::Block)
     {
          function->isMemberFunctionDefined = true;
          Context instantiation = *this;
          instantiation.contextSequence = definitionContexts;
          instantiation.contextSequence.push_back(std::make_shared<NamespaceContext>(specialisation->scope.get()));
          IR ir{&instantiation};
          if (function->Name() == GetTypeContext().Class(owner->classId).name)
               ir.EmitConstructorBody(function, owner->classId, member.location,
                                      std::span<const ast::NodePointer>{member.body});
          else
               ir.EmitMemberFunctionBody(member, function, owner->classId);
          auto& built = templateTable->built;
          built.insert(built.end(), std::make_move_iterator(ir._built.begin()),
                       std::make_move_iterator(ir._built.end()));
     }
     return function;
}

void ecpps::ir::Context::CompleteTemplateClass(typeSystem::ClassId id)
{
     const auto match =
          std::ranges::find_if(templateTable->specialisations,
                               [id](const auto& entry)
                               {
                                    if (!entry.deferredClass) return false;
                                    const auto* type = std::get_if<typeSystem::NonowningTypePointer>(&entry.result);
                                    const auto* classType =
                                         type != nullptr ? (*type)->template CastTo<typeSystem::ClassType>() : nullptr;
                                    return classType != nullptr && classType->Info().id == id;
                               });
     if (match == templateTable->specialisations.end()) return;

     match->deferredClass = false;
     Context definition = *this;
     definition.contextSequence = templateTable->definitionScopes.at(match->templateId);
     definition.contextSequence.push_back(std::make_shared<NamespaceContext>(match->scope.get()));
     IR ir{&definition};
     ir.ParseNode(GetTypeContext().Template(match->templateId).syntax->Declaration());
     auto& built = templateTable->built;
     built.insert(built.end(), std::make_move_iterator(ir._built.begin()), std::make_move_iterator(ir._built.end()));
}

ecpps::ir::Context::Instantiation ecpps::ir::IR::ParseTemplateSpecialisation(const ast::NodePointer& declaration,
                                                                             Scope& scope, bool requireComplete,
                                                                             bool declarationOnly)
{
     if (const auto* variable = dynamic_cast<const ast::VariableDeclarationNode*>(declaration.get()))
     {
          const auto* type = ParseType(variable->Type());
          if (type == nullptr || variable->Declarators().size() != 1) return {};
          const auto& declarator = variable->Declarators().front();
          if (!declarator.arrayLevels.empty())
          {
               DiagnosticSink::Report<diagnostics::TypeError>(
                    this->GetContext(), "Array variable template instantiation is not supported", variable->Source());
               return {};
          }
          if (declarator.initialiser != nullptr)
          {
               auto initialiser = ParseExpression(declarator.initialiser);
               if (initialiser == nullptr || ConvertTo(std::move(initialiser), type) == nullptr) return {};
          }
          return Variable{declarator.name->ToString(0), type, StorageDuration::Static, variable->Source(),
                          variable->GetFlags().constexprSpecifier == ast::ConstantExpressionSpecifier::Constexpr};
     }

     if (const auto* classType = dynamic_cast<const ast::ClassType*>(declaration.get()))
     {
          if (requireComplete) ParseClassNode(*classType);
          else
               DeclareClassInScope(scope, *classType);
          const auto found = scope.classes.find(std::string(classType->Value().View()));
          if (found != scope.classes.end())
               return GetTypeContext().Get(
                    TypeRequest{.kind = TypeKind::Compound, .data = ClassRequest{.id = found->second}});
     }
     if (const auto* alias = dynamic_cast<const ast::TypeAliasNode*>(declaration.get()))
     {
          const auto* type = GetTypeContext().Get(TypeASTToRequest(alias->TargetType(), requireComplete));
          if (type != nullptr) return type;
          return {};
     }
     if (declarationOnly)
          if (const auto* function = dynamic_cast<const ast::FunctionDefinitionNode*>(declaration.get()))
          {
               ParseFunctionDeclaration(function->Signature(), function->Source());
               const auto& functions = scope.functions;
               if (!functions.empty())
               {
                    functions.back()->isDeleted = function->BodyKind() == ast::FunctionBodyKind::Deleted;
                    return functions.back();
               }
               return {};
          }
     ParseNode(declaration);
     if (!scope.functions.empty()) return scope.functions.front();
     return {};
}
