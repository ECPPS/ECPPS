#include "IR.h"
#include <RuntimeAssert.h>
#include <TypeSystem/TypeBase.h>
#include <format>
#include <iterator>
#include <ranges>
#include <string_view>
#include <variant>
#include <vector>
#include "Constexpr.h"
#include "Diagnostics.h"
#include "Execution/Context.h"
#include "Expressions.h"
#include "NodeBase.h"
#include "Parsing/AST.h"
#include "Parsing/ASTs/Type.h"
#include "Parsing/Tokeniser.h"
#include "Shared/RangeCompat.h"
#include "TypeSystem/TemplateInfo.h"

using IRNodePointer = ecpps::ir::NodePointer;
using ASTNodePointer = ecpps::ast::NodePointer;
using ecpps::Expression;

void ecpps::ir::IR::ParseTemplateNode(const ast::TemplateNode& node)
{
     const auto& head = node.Head();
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
                                   };
                              },
                              []([[maybe_unused]] const ast::FunctionParameter& typeParam)
                                   -> typeSystem::TemplateParameter
                              {
                                   return typeSystem::TemplateNonTypeParameter{}; // TODO: meow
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
     else if (const auto* classType = dynamic_cast<const ClassType*>(declaration))
          return classType->Value().View();
     else if (const auto* alias = dynamic_cast<const TypeAliasNode*>(declaration))
          name = alias->AliasName().get();
     else if (const auto* variable = dynamic_cast<const VariableDeclarationNode*>(declaration);
              variable != nullptr && variable->Declarators().size() == 1)
          name = variable->Declarators().front().name.get();

     const auto* identifier = dynamic_cast<const IdentifierNode*>(name);
     return identifier != nullptr ? identifier->Value().View() : std::string_view{};
}

bool ecpps::ir::Context::IsTypeArgument(const ecpps::ast::Node& argument)
{
     using namespace ecpps::ast;
     return dynamic_cast<const BasicType*>(&argument) != nullptr ||
            dynamic_cast<const ClassType*>(&argument) != nullptr ||
            dynamic_cast<const PointerType*>(&argument) != nullptr ||
            dynamic_cast<const ReferenceType*>(&argument) != nullptr ||
            dynamic_cast<const QualifiedType*>(&argument) != nullptr ||
            dynamic_cast<const SimpleTemplateIdNode*>(&argument) != nullptr;
}

ecpps::ir::Context::Instantiation ecpps::ir::Context::FindAndInstantiate(const ast::SimpleTemplateIdNode& node,
                                                                         const Scope* lookupScope, bool requireComplete)
{
     bool foundName = false;
     const auto& arguments = node.Arguments();
     for (const auto& info : GetTypeContext().Templates())
     {
          if (info.syntax == nullptr || TemplateName(info.syntax->Declaration().get()) != node.Value().View()) continue;
          const auto definition = templateTable->definitionScopes.find(info.id);
          if (definition == templateTable->definitionScopes.end() || definition->second.empty()) continue;
          const auto* scope = &definition->second.back()->GetScope();
          if (lookupScope != nullptr
                   ? scope != lookupScope
                   : scope != globalScope.get() && !std::ranges::any_of(contextSequence,
                                                                        [scope](const auto& context)
                                                                        {
                                                                             return &context->GetScope() == scope;
                                                                        }))
               continue;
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

     const auto& declarationAst = info.syntax->Declaration();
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

     if (dynamic_cast<const ast::MemberDeclarationNode*>(declarationAst.get()) != nullptr)
          return TryInstantiate(info, bindings, mode);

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
     specialisation.result = declarationIR.ParseTemplateSpecialisation(declarationAst, *scope, requireComplete);
     specialisation.deferredClass =
          !requireComplete && dynamic_cast<const ast::ClassDefNode*>(declarationAst.get()) != nullptr;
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
     InstantiationMode mode)
{
     if (info.syntax == nullptr || info.syntax->Head().parameters.size() != arguments.size()) return {};

     const auto* declaration = dynamic_cast<const ast::MemberDeclarationNode*>(info.syntax->Declaration().get());
     const auto definition = templateTable->definitionScopes.find(info.id);

     if (declaration == nullptr || declaration->Declarators().size() != 1 ||
         definition == templateTable->definitionScopes.end() || definition->second.empty())
          return {};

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
          const auto& parameters = info.syntax->Head().parameters;

          for (const auto [parameter, argument] : std::views::zip(parameters, arguments))
          {
               const auto& [type, value] = argument;

               if (type == nullptr ||
                   value.has_value() == std::holds_alternative<ast::TemplateTypeParameter>(parameter))
                    return {};

               const auto& name = std::visit(
                    [](const auto& parameterSyntax) -> const ast::NodePointer&
                    {
                         return parameterSyntax.name;
                    },
                    parameter);

               if (name == nullptr) continue;

               if (value) scope->templateConstants.try_emplace(name->ToString(0), type, *value);
               else
                    scope->typeAliases.emplace(name->ToString(0), type);
          }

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
                                                                             Scope& scope, bool requireComplete)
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
     ParseNode(declaration);
     if (!scope.functions.empty()) return scope.functions.front();
     return {};
}
