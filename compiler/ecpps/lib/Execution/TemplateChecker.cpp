#include <Diagnostics/Diagnostics.h>
#include <Execution/Context.h>
#include <Execution/Diagnostics.h>
#include <Execution/IR.h>
#include <Execution/TemplateChecker.h>
#include <Parsing/ASTs/General.h>
#include <Parsing/ASTs/Type.h>
#include <TypeSystem/ArithmeticTypes.h>
#include <ecpps/utilitieslib/Trace.h>
#include <algorithm>
#include <format>
#include <ranges>
#include "IR.Internal.h"

namespace ecpps::ir
{
     bool IsVisibleTemplate(const Context& context, typeSystem::TemplateId id, const Scope* lookupScope)
     {
          const auto& definitions = context.templateTable->definitionScopes;
          const auto definition = definitions.find(id);
          if (definition == definitions.end() || definition->second.empty()) return false;

          const auto* scope = &definition->second.back()->GetScope();
          if (lookupScope != nullptr) return scope == lookupScope;

          return scope == context.globalScope.get() || std::ranges::any_of(context.contextSequence,
                                                                           [scope](const auto& current)
                                                                           {
                                                                                return &current->GetScope() == scope;
                                                                           });
     }

     std::string_view TypeTemplateName(const ast::Node* declaration)
     {
          if (const auto* classType = dynamic_cast<const ast::ClassType*>(declaration); classType != nullptr)
               return classType->Value().View();

          if (const auto* alias = dynamic_cast<const ast::TypeAliasNode*>(declaration); alias != nullptr)
               if (const auto* name = dynamic_cast<const ast::IdentifierNode*>(alias->AliasName().get());
                   name != nullptr)
                    return name->Value().View();

          return {};
     }
     void TemplateChecker::Check(Context& context, const ast::TemplateNode& syntax)
     {
          IR ir{&context};
          TemplateChecker checker{&ir};
          std::vector<const ast::Node*> pending{syntax.Declaration().get()};
          while (!pending.empty())
          {
               const auto* declaration = pending.back();
               pending.pop_back();
               if (const auto* templated = dynamic_cast<const ast::TemplateNode*>(declaration))
               {
                    pending.push_back(templated->Declaration().get());
                    continue;
               }
               if (const auto* classDefinition = dynamic_cast<const ast::ClassDefNode*>(declaration))
               {
                    for (const auto& member : classDefinition->MemberSpecifiers()) pending.push_back(member.get());
                    continue;
               }
               if (const auto* member = dynamic_cast<const ast::MemberDeclarationNode*>(declaration))
               {
                    for (const auto& declarator : member->Declarators())
                         if (declarator.declaredIdExpression != nullptr)
                              checker._bindings.push_back(
                                   {.name = declarator.declaredIdExpression->ToString(0), .type = &checker._unknown});
                    continue;
               }
               if (const auto* alias = dynamic_cast<const ast::TypeAliasNode*>(declaration))
                    checker._bindings.push_back(
                         {.name = alias->AliasName()->ToString(0), .type = &checker._unknown, .typeName = true});
               else if (const auto* nested = dynamic_cast<const ast::ClassType*>(declaration);
                        nested != nullptr && !nested->Value().empty())
                    checker._bindings.push_back(
                         {.name = std::string{nested->Value().View()}, .type = &checker._unknown, .typeName = true});
          }
          if (const auto* classType = dynamic_cast<const ClassContext*>(context.contextSequence.back().get());
              classType != nullptr)
               std::ranges::transform(GetTypeContext().Class(classType->classId).fields,
                                      std::back_inserter(checker._bindings),
                                      [](const auto& field)
                                      {
                                           return Binding{.name = field.name, .type = field.type};
                                      });

          checker.CheckTemplate(syntax);
     }

     bool IsDependent(typeSystem::NonowningTypePointer type)
     {
          const auto* checkpoint = type;
          std::size_t distance = 0;
          std::size_t interval = 1;

          while (type != nullptr)
          {
               if (const auto* pointer = type->CastTo<typeSystem::PointerType>(); pointer != nullptr)
                    type = pointer->BaseType();
               else if (const auto* reference = type->CastTo<typeSystem::ReferenceType>(); reference != nullptr)
                    type = reference->BaseType();
               else
                    return type->CastTo<typeSystem::UnresolvedType>() != nullptr;
               if (!trace::Settings().stalls) continue;
               if (type == checkpoint) IssueICE("cyclic pointer or reference in template dependency check");
               if (++distance == interval)
               {
                    checkpoint = type;
                    interval *= 2;
                    distance = 0;
               }
          }
          return false;
     }

     TemplateChecker::Type TemplateChecker::Lookup(const std::string_view name, const bool typeName) const
     {
          for (const auto& binding : this->_bindings | std::views::reverse)
               if (binding.typeName == typeName && binding.name == name) return binding.type;

          return nullptr;
     }

     TemplateChecker::Type TemplateChecker::Unresolved(std::string name)
     {
          return this->_dependentTypes.emplace_back(std::make_unique<typeSystem::UnresolvedType>(std::move(name)))
               .get();
     }

     TemplateChecker::Type TemplateChecker::Pointer(Type base, const typeSystem::Qualifiers qualifiers)
     {
          if (base == nullptr) return nullptr;

          if (!IsDependent(base))
               return GetTypeContext().Get({
                    .kind = TypeKind::Compound,
                    .qualifiers = qualifiers,
                    .data = PointerRequest{.elementType = base},
               });

          return this->_dependentTypes
               .emplace_back(std::make_unique<typeSystem::PointerType>(base, base->Name() + "*", qualifiers))
               .get();
     }

     TemplateChecker::Type TemplateChecker::Reference(Type base, bool lvalue)
     {
          if (base == nullptr) return nullptr;
          using Kind = typeSystem::ReferenceType::Kind;
          if (const auto* inner = base->CastTo<typeSystem::ReferenceType>(); inner != nullptr)
          {
               lvalue = lvalue || inner->GetKind() == Kind::LValue;
               base = inner->BaseType();
          }
          const auto kind = lvalue ? Kind::LValue : Kind::RValue;

          if (!IsDependent(base))
               return GetTypeContext().Get(
                    {.kind = TypeKind::Compound, .data = ReferenceRequest{.elementType = base, .kind = kind}});

          return this->_dependentTypes
               .emplace_back(
                    std::make_unique<typeSystem::ReferenceType>(base, kind, base->Name() + (lvalue ? "&" : "&&")))
               .get();
     }

     void TemplateChecker::CheckTemplateId(const ast::SimpleTemplateIdNode& id)
     {
          const auto name = id.Value().View();
          if (Lookup(name, true) != nullptr) return;
          auto* context = &this->_ir->GetContext();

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
               DiagnosticSink::Report<diagnostics::TypeError>(*context, std::format("Unknown type name '{}'", name),
                                                              id.Source());
               return;
          }

          std::ranges::for_each(std::views::zip(found->parameters, id.Arguments()),
                                [this](const auto& entry)
                                {
                                     if (std::holds_alternative<typeSystem::TemplateTypeParameter>(std::get<0>(entry)))
                                          CheckType(std::get<1>(entry));
                                });
     }

     TemplateChecker::Type TemplateChecker::CheckType(const ast::NodePointer& type)
     {
          if (type == nullptr) return nullptr;

          if (const auto* basic = dynamic_cast<const ast::BasicType*>(type.get()); basic != nullptr)
          {
               if (const auto* local = Lookup(basic->Value().View(), true); local != nullptr) return local;
               return this->_ir->ParseType(type);
          }

          if (const auto* pointer = dynamic_cast<const ast::PointerType*>(type.get()); pointer != nullptr)
               return Pointer(CheckType(pointer->BaseType()),
                              detail::QualifiersFrom(pointer->IsConst(), pointer->IsVolatile()));

          if (const auto* reference = dynamic_cast<const ast::ReferenceType*>(type.get()); reference != nullptr)
          {
               return Reference(CheckType(reference->BaseType()),
                                reference->GetKind() == ast::ReferenceType::Kind::LValue);
          }

          if (const auto* array = dynamic_cast<const ast::ArrayType*>(type.get()); array != nullptr)
          {
               CheckType(array->elementType);
               CheckExpression(array->size);
               return &this->_unknown;
          }

          if (const auto* id = dynamic_cast<const ast::SimpleTemplateIdNode*>(type.get()); id != nullptr)
          {
               CheckTemplateId(*id);
               return &this->_unknown;
          }

          if (const auto* qualified = dynamic_cast<const ast::QualifiedType*>(type.get()); qualified != nullptr)
          {
               for (const auto& section : qualified->Sections())
               {
                    if (const auto* name = dynamic_cast<const ast::BasicType*>(section.node.get());
                        name != nullptr && Lookup(name->Value().View(), true) != nullptr)
                         return &this->_unknown;
                    if (dynamic_cast<const ast::SimpleTemplateIdNode*>(section.node.get()) != nullptr)
                    {
                         if (&section == &qualified->Sections()[0]) CheckType(section.node);
                         return &this->_unknown;
                    }
               }

               if (dynamic_cast<const ast::SimpleTemplateIdNode*>(qualified->UnqualifiedType().get()) != nullptr)
                    return &this->_unknown;

               return this->_ir->ParseType(type);
          }
          if (const auto* classType = dynamic_cast<const ast::ClassType*>(type.get()); classType != nullptr)
          {
               const std::string name{classType->Value().View()};
               const auto* result = Unresolved(name);
               this->_bindings.push_back({
                    .name = name,
                    .type = result,
                    .typeName = true,
               });
               const auto depth = this->_bindings.size();
               if (const auto* definition = dynamic_cast<const ast::ClassDefNode*>(classType); definition != nullptr)
               {
                    std::ranges::for_each(definition->Bases(),
                                          [this](const auto& base)
                                          {
                                               CheckType(base.node);
                                          });
                    std::ranges::for_each(definition->MemberSpecifiers(),
                                          [this](const auto& member)
                                          {
                                               CheckDeclaration(member);
                                          });
               }
               this->_bindings.resize(depth);
               return result;
          }
          return &this->_unknown;
     }

     void TemplateChecker::CheckBody(const auto& body)
     {
          const auto depth = this->_bindings.size();
          std::ranges::for_each(body,
                                [this](const auto& statement)
                                {
                                     CheckDeclaration(statement);
                                });

          this->_bindings.resize(depth);
     }

     void TemplateChecker::CheckParameters(const std::vector<ast::FunctionParameter>& parameters)
     {
          std::ranges::for_each(parameters,
                                [this](const auto& parameter)
                                {
                                     const auto* type = CheckType(parameter.type);
                                     if (parameter.name != nullptr)
                                          this->_bindings.push_back(
                                               {.name = parameter.name->ToString(0), .type = type});
                                     CheckExpression(parameter.defaultInitialiser, type);
                                });
     }

     void TemplateChecker::CheckInitialisers(const std::vector<ast::MemberInitialiser>& initialisers)
     {
          std::ranges::for_each(initialisers,
                                [this](const auto& item)
                                {
                                     if (item.arguments != nullptr)
                                          std::ranges::for_each(item.arguments->Initialisers(),
                                                                [this](const auto& argument)
                                                                {
                                                                     CheckExpression(argument);
                                                                });
                                });
     }

     void TemplateChecker::CheckFunction(const ast::FunctionSignature& signature,
                                         const ast::FunctionDefinitionNode* definition)
     {
          const auto depth = this->_bindings.size();
          const auto* previous = std::exchange(this->_returnType, CheckType(signature.type));

          if (signature.name != nullptr)
               this->_bindings.push_back({.name = signature.name->ToString(0), .type = &this->_unknown});

          CheckParameters(signature.parameters.parameters);
          CheckCondition(signature.noexceptSpecifier.condition);

          if (definition != nullptr)
          {
               CheckInitialisers(definition->MemberInitialisers());
               CheckBody(definition->Body());
          }

          this->_returnType = previous;
          this->_bindings.resize(depth);
     }

     void TemplateChecker::CheckMember(const ast::MemberDeclarationNode& member)
     {
          if (const auto& explicitSpecifier = member.Specifiers().functionSpecifier.explicitSpecifier)
               CheckCondition(*explicitSpecifier);
          const auto* type = CheckType(member.Specifiers().definingTypeSpecifier);
          std::ranges::for_each(member.Declarators(),
                                [this, type, &member](const auto& declarator)
                                {
                                     const auto* declared = type;
                                     for (const auto& op : declarator.ptrOperators)
                                     {
                                          using Kind = ast::PtrOperator::Kind;
                                          if (op.kind == Kind::Pointer)
                                               declared = Pointer(declared,
                                                                  detail::QualifiersFrom(op.isConst, op.isVolatile));
                                          else if (op.kind == Kind::PointerToMember)
                                               declared = &this->_unknown;
                                          else
                                               declared = Reference(declared, op.kind == Kind::LValueReference);
                                     }
                                     if (declarator.nested || declarator.Kind() == ast::DeclaratorKind::Array)
                                          declared = &this->_unknown;
                                     if (declarator.declaredIdExpression != nullptr &&
                                         declarator.Kind() != ast::DeclaratorKind::Function)
                                          this->_bindings.push_back({
                                               .name = declarator.declaredIdExpression->ToString(0),
                                               .type = declared,
                                               .typeName = member.Specifiers().isTypedef,
                                          });
                                     const auto depth = this->_bindings.size();
                                     const auto* previous = std::exchange(this->_returnType, declared);
                                     for (const auto& suffix : declarator.suffixes)
                                     {
                                          if (const auto* function = std::get_if<ast::ParametersAndQualifiers>(&suffix);
                                              function != nullptr)
                                          {
                                               CheckParameters(function->parameters);
                                               CheckCondition(function->noexceptSpecifier.condition);
                                               if (function->trailingReturnType)
                                                    this->_returnType = CheckType(function->trailingReturnType);
                                          }
                                          else
                                               CheckExpression(std::get<ast::ArrayBound>(suffix).size);
                                     }
                                     CheckExpression(declarator.bitFieldWidth);
                                     CheckExpression(declarator.initialiser, declared);
                                     CheckInitialisers(declarator.memberInitialisers);
                                     CheckBody(declarator.body);
                                     this->_returnType = previous;
                                     this->_bindings.resize(depth);
                                });
     }

     void TemplateChecker::CheckDeclaration(const ast::NodePointer& declaration)
     {
          if (declaration == nullptr) return;
          if (const auto* prototype = dynamic_cast<const ast::FunctionDeclarationNode*>(declaration.get());
              prototype != nullptr)
               CheckFunction(prototype->Signature(), nullptr);
          else if (const auto* definition = dynamic_cast<const ast::FunctionDefinitionNode*>(declaration.get());
                   definition != nullptr)
               CheckFunction(definition->Signature(), definition);
          else if (const auto* variable = dynamic_cast<const ast::VariableDeclarationNode*>(declaration.get());
                   variable != nullptr)
          {
               const auto* type = CheckType(variable->Type());
               std::ranges::for_each(variable->Declarators(),
                                     [this, type, variable](const auto& declarator)
                                     {
                                          for (const auto& bound : declarator.arrayLevels) CheckExpression(bound);
                                          const auto* declared =
                                               declarator.arrayLevels.empty() ? type : &this->_unknown;
                                          if (declarator.name != nullptr)
                                               this->_bindings.push_back({
                                                    .name = declarator.name->ToString(0),
                                                    .type = declared,
                                                    .typeName = variable->GetFlags().isTypedef,
                                               });
                                          CheckExpression(declarator.initialiser, declared);
                                     });
          }
          else if (const auto* alias = dynamic_cast<const ast::TypeAliasNode*>(declaration.get()); alias != nullptr)
          {
               const auto* type = CheckType(alias->TargetType());
               this->_bindings.push_back({
                    .name = alias->AliasName()->ToString(0),
                    .type = type,
                    .typeName = true,
               });
          }
          else if (const auto* member = dynamic_cast<const ast::MemberDeclarationNode*>(declaration.get());
                   member != nullptr)
               CheckMember(*member);
          else if (const auto* branch = dynamic_cast<const ast::IfStatementNode*>(declaration.get()); branch != nullptr)
          {
               CheckCondition(branch->Condition());
               CheckBody(branch->Body());
               CheckBody(branch->ElseBody());
          }
          else if (const auto* loop = dynamic_cast<const ast::WhileStatementNode*>(declaration.get()); loop != nullptr)
          {
               CheckCondition(loop->Condition());
               CheckBody(loop->Body());
          }
          else if (const auto* doWhile = dynamic_cast<const ast::DoWhileStatementNode*>(declaration.get());
                   doWhile != nullptr)
          {
               CheckBody(doWhile->Body());
               CheckCondition(doWhile->Condition());
          }
          else if (const auto* forLoop = dynamic_cast<const ast::ForStatementNode*>(declaration.get());
                   forLoop != nullptr)
          {
               const auto depth = this->_bindings.size();
               CheckDeclaration(forLoop->InitStatement());
               CheckCondition(forLoop->Condition());
               CheckExpression(forLoop->Expression());
               CheckBody(forLoop->Body());
               this->_bindings.resize(depth);
          }
          else if (const auto* nested = dynamic_cast<const ast::TemplateNode*>(declaration.get()); nested != nullptr)
          {
               CheckTemplate(*nested);
               if (const auto name = TypeTemplateName(nested->Declaration().get()); !name.empty())
                    this->_bindings.push_back({
                         .name = std::string{name},
                         .type = &this->_unknown,
                         .typeName = true,
                    });
          }
          else if (dynamic_cast<const ast::ClassType*>(declaration.get()) != nullptr)
               CheckType(declaration);
          else if (const auto* result = dynamic_cast<const ast::ReturnNode*>(declaration.get()); result != nullptr)
          {
               if (result->Value() == nullptr && this->_returnType != nullptr && !IsDependent(this->_returnType) &&
                   !this->_returnType->CastTo<typeSystem::VoidType>())
                    DiagnosticSink::Report<diagnostics::TypeError>(
                         this->_ir->GetContext(), "A non-void function must return a value", result->Source());
               CheckExpression(result->Value(), this->_returnType);
          }
          else if (const auto* assertion = dynamic_cast<const ast::StaticAssertNode*>(declaration.get());
                   assertion != nullptr)
          {
               CheckCondition(assertion->Condition());
               CheckExpression(assertion->Message());
          }
          else if (dynamic_cast<const ast::AccessSpecifierNode*>(declaration.get()) == nullptr &&
                   dynamic_cast<const ast::BreakNode*>(declaration.get()) == nullptr &&
                   dynamic_cast<const ast::ContinueNode*>(declaration.get()) == nullptr &&
                   dynamic_cast<const ast::LabelNode*>(declaration.get()) == nullptr &&
                   dynamic_cast<const ast::GotoNode*>(declaration.get()) == nullptr &&
                   dynamic_cast<const ast::UsingDeclarationNode*>(declaration.get()) == nullptr)
               CheckExpression(declaration);
     }

     void TemplateChecker::CheckTemplate(const ast::TemplateNode& syntax)
     {
          const auto depth = this->_bindings.size();
          std::ranges::for_each(
               syntax.Head().parameters,
               [this](const auto& parameter)
               {
                    if (const auto* type = std::get_if<ast::TemplateTypeParameter>(&parameter); type != nullptr)
                    {
                         CheckType(type->defaultValue);
                         if (type->name)
                         {
                              const auto name = type->name->ToString(0);
                              this->_bindings.push_back({
                                   .name = name,
                                   .type = Unresolved(name),
                                   .typeName = true,
                              });
                         }
                    }
                    else
                    {
                         const auto& value = std::get<ast::FunctionParameter>(parameter);
                         const auto* declared = CheckType(value.type);
                         CheckExpression(value.defaultInitialiser, declared);
                         if (value.name) this->_bindings.push_back({.name = value.name->ToString(0), .type = declared});
                    }
               });

          CheckDeclaration(syntax.Declaration());
          this->_bindings.resize(depth);
     }
} // namespace ecpps::ir
