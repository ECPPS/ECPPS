#include "IR.h"
#include <RuntimeAssert.h>
#include <TypeSystem/ClassType.h>
#include <TypeSystem/TypeBase.h>
#include <algorithm>
#include <cstdint>
#include <deque>
#include <format>
#include <functional>
#include <iterator>
#include <memory>
#include <optional>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <variant>
#include <vector>
#include "../Parsing/ASTs/General.h"
#include "../Parsing/ASTs/Type.h"
#include "../TypeSystem/ArithmeticTypes.h"
#include "Constexpr.h"
#include "Context.h"
#include "Execution/Diagnostics.h"
#include "Execution/Entities.h"
#include "Expressions.h"
#include "HighLevel.h"
#include "IR.Internal.h"
#include "Machine/Mangling.h"
#include "NodeBase.h"
#include "Operations.h"
#include "Parsing/AST.h"
#include "Parsing/Tokeniser.h"
#include "Procedural.h"
#include "Shared/BumpAllocator.h"
#include "Shared/Diagnostics.h"
#include "Shared/Error.h"

using IRNodePointer = ecpps::ir::NodePointer;
using ASTNodePointer = ecpps::ast::NodePointer;
using ecpps::Expression;

namespace
{
     [[nodiscard]] bool HasAnonymousNamespace(const ecpps::ir::Context& context)
     {
          return std::ranges::any_of(
               context.contextSequence,
               [](const auto& scopeContext)
               {
                    const auto* scope = dynamic_cast<const ecpps::ir::NamespaceScope*>(&scopeContext->GetScope());
                    return scope != nullptr && !scope->Name().has_value() && scope->parentScope != nullptr;
               });
     }

     [[nodiscard]] std::shared_ptr<ecpps::ir::FunctionScope> FindCLanguageFunction(ecpps::ir::NamespaceScope& scope,
                                                                                   const std::string_view name)
     {
          const auto function = std::ranges::find_if(scope.functions,
                                                     [name](const auto& candidate)
                                                     {
                                                          return candidate != nullptr && candidate->Name() == name &&
                                                                 candidate->linkage == ecpps::abi::Linkage::CLinkage;
                                                     });
          if (function != scope.functions.end()) return *function;

          for (const auto& nested : scope.subNamespaces)
               if (auto match = FindCLanguageFunction(*nested, name); match != nullptr) return match;

          return nullptr;
     }

     void RemoveUnreachableInternalFunctions(std::vector<ecpps::ir::NodePointer>& nodes)
     {
          std::unordered_map<const ecpps::ir::FunctionScope*, std::vector<const ecpps::ir::FunctionScope*>> calls{};
          std::vector<const ecpps::ir::FunctionScope*> pending{};
          pending.reserve(nodes.size());
          calls.reserve(nodes.size());
          for (const auto& node : nodes)
          {
               const auto* procedure = dynamic_cast<const ecpps::ir::ProcedureNode*>(node.get());
               if (procedure == nullptr) continue;

               const auto* scope = procedure->Scope();
               if (scope->linkage != ecpps::abi::Linkage::Internal || scope->isDllImportExport ||
                   scope->Name() == "main")
                    pending.push_back(scope);

               for (const auto& bodyNode : procedure->Body())
               {
                    if (const auto* call = dynamic_cast<const ecpps::ir::SSACallNode*>(bodyNode.get());
                        call != nullptr && !call->IsIndirect())
                         calls[scope].push_back(&call->Function());
                    else if (const auto* address =
                                  dynamic_cast<const ecpps::ir::SSAFunctionAddressNode*>(bodyNode.get()))
                         calls[scope].push_back(address->Function().get());
               }
          }

          std::unordered_set<const ecpps::ir::FunctionScope*> reachable{};
          reachable.reserve(nodes.size());
          while (!pending.empty())
          {
               const auto* function = pending.back();
               pending.pop_back();
               if (!reachable.insert(function).second) continue;

               const auto references = calls.find(function);
               if (references != calls.end())
                    pending.insert(pending.end(), references->second.begin(), references->second.end());
          }

          std::erase_if(nodes,
                        [&reachable](const ecpps::ir::NodePointer& node)
                        {
                             const auto* procedure = dynamic_cast<const ecpps::ir::ProcedureNode*>(node.get());
                             return procedure != nullptr && procedure->Linkage() == ecpps::abi::Linkage::Internal &&
                                    !reachable.contains(procedure->Scope());
                        });
     }
} // namespace

[[nodiscard]] static bool CanReachFunctionEnd(const std::vector<IRNodePointer>& body)
{
     std::unordered_map<std::string, std::size_t> labels{};
     for (std::size_t index = 0; index < body.size(); index++)
          if (const auto* label = dynamic_cast<const ecpps::ir::SSALabelNode*>(body[index].get()))
               labels[label->Name()] = index;

     std::vector<bool> visited(body.size() + 1, false);
     std::vector<std::size_t> pending{0};
     while (!pending.empty())
     {
          const auto index = pending.back();
          pending.pop_back();
          if (index == body.size()) return true;
          if (visited[index]) continue;
          visited[index] = true;

          const auto& node = body[index];
          if (node->Kind() == ecpps::ir::NodeKind::Return || node->Kind() == ecpps::ir::NodeKind::Unreachable) continue;

          const auto addLabelTarget = [&pending, &labels](const std::string& name)
          {
               const auto label = labels.find(name);
               if (label != labels.end()) pending.push_back(label->second);
          };
          if (const auto* jump = dynamic_cast<const ecpps::ir::SSAGotoNode*>(node.get()))
          {
               addLabelTarget(jump->Name());
               continue;
          }
          if (const auto* branch = dynamic_cast<const ecpps::ir::SSABranchNode*>(node.get()))
          {
               addLabelTarget(branch->TrueLabel());
               addLabelTarget(branch->FalseLabel());
               continue;
          }
          pending.push_back(index + 1);
     }
     return false;
}

namespace
{
     bool FunctionParameterTypesMatch(ecpps::typeSystem::NonowningTypePointer left,
                                      ecpps::typeSystem::NonowningTypePointer right)
     {
          if (left == right) return true;
          if (left == nullptr || right == nullptr) return false;
          const auto* leftClass = left != nullptr ? left->CastTo<ecpps::typeSystem::ClassType>() : nullptr;
          const auto* rightClass = right != nullptr ? right->CastTo<ecpps::typeSystem::ClassType>() : nullptr;
          if (leftClass != nullptr || rightClass != nullptr)
               return leftClass != nullptr && rightClass != nullptr && leftClass->Info().id == rightClass->Info().id;

          const auto* leftPointer = left->CastTo<ecpps::typeSystem::PointerType>();
          const auto* rightPointer = right->CastTo<ecpps::typeSystem::PointerType>();
          if (leftPointer != nullptr || rightPointer != nullptr)
               return leftPointer != nullptr && rightPointer != nullptr &&
                      leftPointer->BaseType() == rightPointer->BaseType();

          const auto* leftReference = left->CastTo<ecpps::typeSystem::ReferenceType>();
          const auto* rightReference = right->CastTo<ecpps::typeSystem::ReferenceType>();
          if (leftReference != nullptr || rightReference != nullptr)
               return leftReference != nullptr && rightReference != nullptr &&
                      leftReference->GetKind() == rightReference->GetKind() &&
                      leftReference->BaseType() == rightReference->BaseType();

          const auto* leftIntegral = left->CastTo<ecpps::typeSystem::IntegralType>();
          const auto* rightIntegral = right->CastTo<ecpps::typeSystem::IntegralType>();
          if (leftIntegral != nullptr || rightIntegral != nullptr)
          {
               if (leftIntegral == nullptr || rightIntegral == nullptr ||
                   (left->CastTo<ecpps::typeSystem::BooleanType>() != nullptr) !=
                        (right->CastTo<ecpps::typeSystem::BooleanType>() != nullptr))
                    return false;
               auto leftName = left->RawName();
               auto rightName = right->RawName();
               const auto stripTopLevelQualifiers = [](std::string& name)
               {
                    while (name.starts_with("const ") || name.starts_with("volatile "))
                    {
                         if (name.starts_with("const ")) name.erase(0, 6);
                         else
                              name.erase(0, 9);
                    }
               };
               stripTopLevelQualifiers(leftName);
               stripTopLevelQualifiers(rightName);
               return leftName == rightName;
          }

          const auto* leftFunction = left->CastTo<ecpps::typeSystem::FunctionType>();
          const auto* rightFunction = right->CastTo<ecpps::typeSystem::FunctionType>();
          return leftFunction != nullptr && rightFunction != nullptr && leftFunction->CompareTo(rightFunction).SameAs();
     }

     [[nodiscard]] bool IsIntType(ecpps::typeSystem::NonowningTypePointer type) noexcept
     {
          const auto* integral = type != nullptr ? type->CastTo<ecpps::typeSystem::IntegralType>() : nullptr;
          return integral != nullptr && integral->Kind() == ecpps::typeSystem::TypeKind::Int &&
                 integral->Sign() == ecpps::typeSystem::Signedness::Signed;
     }

     [[nodiscard]] bool ValidateFunctionReturnType(ecpps::ir::Context& context,
                                                   ecpps::typeSystem::NonowningTypePointer returnType,
                                                   const bool isMain, const ecpps::Location& source)
     {
          if (returnType->CastTo<ecpps::typeSystem::ArrayType>() != nullptr)
               ecpps::ir::DiagnosticSink::Report<ecpps::diagnostics::TypeError>(
                    context, "A function cannot return an array by value", source);
          else if (returnType->CastTo<ecpps::typeSystem::FunctionType>() != nullptr)
               ecpps::ir::DiagnosticSink::Report<ecpps::diagnostics::TypeError>(
                    context, "A function cannot return a function type", source);
          else if (isMain && !IsIntType(returnType))
               ecpps::ir::DiagnosticSink::Report<ecpps::diagnostics::TypeError>(context, "'main' must return 'int'",
                                                                                source);
          else
               return true;
          return false;
     }

     struct FunctionSignatureMatcher
     {
          std::string_view name;
          std::span<const ecpps::ir::FunctionScope::Parameter> parameters;
          bool isVariadic{};

          [[nodiscard]] bool operator()(const std::shared_ptr<ecpps::ir::FunctionScope>& candidate) const
          {
               if (candidate->memberClassInfo != nullptr || candidate->Name() != this->name ||
                   candidate->isVariadic != this->isVariadic || candidate->parameters.size() != this->parameters.size())
                    return false;
               return std::ranges::equal(candidate->parameters, this->parameters, FunctionParameterTypesMatch,
                                         &ecpps::ir::FunctionScope::Parameter::type,
                                         &ecpps::ir::FunctionScope::Parameter::type);
          }
     };

     [[nodiscard]] std::string FunctionName(const ecpps::ast::Node* name)
     {
          if (name == nullptr) return "__unknown_func";
          if (const auto* op = dynamic_cast<const ecpps::ast::OperatorFunctionId*>(name);
              op != nullptr && op->GetOperator() == ecpps::ast::Operator::New)
               return "operator new";
          return name->ToString(0);
     }

     [[nodiscard]] std::optional<std::string> ValidateNonMemberOperatorFunction(
          const ecpps::ast::FunctionSignature& signature,
          const std::vector<ecpps::ir::FunctionScope::Parameter>& parameters,
          ecpps::typeSystem::NonowningTypePointer returnType, bool isGlobal)
     {
          if (dynamic_cast<const ecpps::ast::ConversionFunctionId*>(signature.name.get()) != nullptr)
               return "A conversion function must be a non-static member function";

          const auto* operatorId = dynamic_cast<const ecpps::ast::OperatorFunctionId*>(signature.name.get());
          if (operatorId == nullptr) return std::nullopt;

          using ecpps::ast::Operator;
          const auto operatorValue = operatorId->GetOperator();
          if (operatorValue == Operator::New)
          {
               if (!isGlobal || (signature.storageClassSpecifier & ecpps::ast::StorageClassSpecifier::Static))
                    return "operator new must have external linkage at global scope";

               const auto* pointer = returnType->CastTo<ecpps::typeSystem::PointerType>();
               if (pointer == nullptr || *pointer->BaseType() != ecpps::typeSystem::g_void.get())
                    return "operator new must return void*";

               const auto* sizeType = ecpps::ir::GetTypeContext().Get({
                    .kind = ecpps::ir::TypeKind::Fundamental,
                    .data = ecpps::ir::PlatformIntegerRequest{ecpps::ir::PlatformIntegerKind::Size},
               });

               if (parameters.empty() || *parameters.front().type != sizeType || parameters.front().hasDefaultArgument)
                    return "The first parameter of operator new must be size_t without a default argument";
               return std::nullopt;
          }

          if (operatorValue == Operator::QuestionMark || operatorValue == Operator::FullStop ||
              operatorValue == Operator::PointerToMemberObject || operatorValue == Operator::Ellipsis)
               return std::format("operator{} cannot be overloaded", ecpps::ast::ToString(operatorValue));

          if (operatorValue == Operator::Function || operatorValue == Operator::Subscript ||
              operatorValue == Operator::Arrow || operatorValue == Operator::Assignment)
               return std::format("operator{} must be a member function", ecpps::ast::ToString(operatorValue));

          if (signature.isVariadic || std::ranges::any_of(signature.parameters.parameters,
                                                          [](const ecpps::ast::FunctionParameter& parameter)
                                                          {
                                                               return parameter.defaultInitialiser != nullptr;
                                                          }))
               return "Non-member operator functions cannot be variadic or have default arguments";

          const auto count = parameters.size();
          if (operatorValue == Operator::Increment || operatorValue == Operator::Decrement)
          {
               if (count != 1 && count != 2)
                    return std::format("Non-member operator{} must have one or two parameters",
                                       ecpps::ast::ToString(operatorValue));
               if (count == 2 && !IsIntType(parameters.back().type))
                    return std::format("The postfix operator{} parameter must have type int",
                                       ecpps::ast::ToString(operatorValue));
          }
          else if (operatorValue == Operator::Plus || operatorValue == Operator::Minus ||
                   operatorValue == Operator::Asterisk || operatorValue == Operator::Ampersand)
          {
               if (count != 1 && count != 2)
                    return std::format("Non-member operator{} must have one or two parameters",
                                       ecpps::ast::ToString(operatorValue));
          }
          else if (operatorValue == Operator::Exclamation || operatorValue == Operator::Tilde)
          {
               if (count != 1)
                    return std::format("Non-member operator{} must have exactly 1 parameter",
                                       ecpps::ast::ToString(operatorValue));
          }
          else if (count != 2)
          {
               return std::format("Non-member operator{} must have exactly 2 parameters",
                                  ecpps::ast::ToString(operatorValue));
          }

          if (std::ranges::none_of(parameters,
                                   [](const ecpps::ir::FunctionScope::Parameter& parameter)
                                   {
                                        return ecpps::typeSystem::IsClass(parameter.type);
                                   }))
               return "A non-member operator function must have a class-type parameter";

          return std::nullopt;
     }

     [[nodiscard]] std::optional<std::string> UnsupportedOperator(const ecpps::ast::Node* name)
     {
          const auto* operatorId = dynamic_cast<const ecpps::ast::OperatorFunctionId*>(name);
          if (operatorId == nullptr) return std::nullopt;

          using ecpps::ast::Operator;
          switch (operatorId->GetOperator())
          {
          case Operator::Delete:
          case Operator::Spaceship:
               return std::format("operator {} overloads are not implemented",
                                  ecpps::ast::ToString(operatorId->GetOperator()));
          default: return std::nullopt;
          }
     }

} // namespace

std::vector<IRNodePointer> ecpps::ir::IR::Parse(Context& context, const std::vector<ASTNodePointer>& ast)
{
     IR ir{&context};
     ecpps::ir::detail::InitialiseBuiltinTypes(context);
     ir.GetContext().contextSequence.push_back(std::make_unique<NamespaceContext>(ir.GetContext().globalScope.get()));
     for (const auto& node : ast) ir.ParseNode(node);
     ir.FinaliseNamespaceVariableUses();
     ir.CheckInlineVariableDefinitions();
     auto& instantiated = context.templateTable->built;
     ir._built.insert(ir._built.end(), std::make_move_iterator(instantiated.begin()),
                      std::make_move_iterator(instantiated.end()));
     instantiated.clear();
     RemoveUnreachableInternalFunctions(ir._built);
     ir.GetContext().contextSequence.pop_back();
     return std::move(ir._built);
}

[[nodiscard]] static ecpps::ir::Scope* FindNamespaceScope(ecpps::ir::Scope* initialScope,
                                                          const std::vector<ecpps::ast::NodePointer>& path,
                                                          const std::size_t qualifierStart)
{
     auto* currentScope = initialScope;
     for (const auto& node :
          path | std::views::drop(qualifierStart) | std::views::take(path.size() - 1uz - qualifierStart))
     {
          const auto* qualifier = dynamic_cast<const ecpps::ast::IdentifierNode*>(node.get());
          if (qualifier == nullptr) return nullptr;

          const auto* namespaceScope = dynamic_cast<const ecpps::ir::NamespaceScope*>(currentScope);
          if (namespaceScope == nullptr) return nullptr;

          const std::string name{qualifier->Value().View()};
          ecpps::ir::NamespaceScope* nestedNamespace{};
          for (const auto& candidate : namespaceScope->subNamespaces)
               if (candidate->Name() == name)
               {
                    nestedNamespace = candidate.get();
                    break;
               }

          if (nestedNamespace == nullptr) return nullptr;

          currentScope = nestedNamespace;
     }
     return currentScope;
}

void ecpps::ir::IR::CheckInlineVariableDefinitions(void)
{
     auto* const globalScope = dynamic_cast<NamespaceScope*>(this->GetContext().globalScope.get());
     if (globalScope == nullptr) return;

     std::vector<VariableId> checkedVariables{};
     this->CheckInlineNamespaceScope(checkedVariables, globalScope);
}

bool ecpps::ir::IR::IsInlineVariableDeclaration::operator()(
     const NamespaceVariableDeclaration& declaration) const noexcept
{
     return declaration.flags.isInline;
}

bool ecpps::ir::IR::RequiresVariableDefinition::operator()(const NamespaceVariableUse& use) const noexcept
{
     return use.definitionRequirement == NamespaceVariableDefinitionRequirement::Required;
}

void ecpps::ir::IR::CheckInlineVariableDefinition(const std::string& name, NamespaceVariable& variable,
                                                  std::vector<VariableId>& checkedVariables)
{
#if defined(__clang__) && !defined(_MSVC_STL_UPDATE)
     if (std::ranges::find(checkedVariables, variable.id) != checkedVariables.end()) return;
#endif
     checkedVariables.push_back(variable.id);
     if (variable.definitionSource.has_value() ||
         std::ranges::none_of(variable.declarations, IsInlineVariableDeclaration{}))
          return;

     const auto use = std::ranges::find_if(variable.uses, RequiresVariableDefinition{});
     if (use == variable.uses.end()) return;

     auto diagnostic = diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
          std::format("Inline namespace-scope variable '{}' is odr-used but has no reachable definition in this "
                      "translation unit",
                      name),
          use->source);
     const auto inlineDeclaration = std::ranges::find_if(variable.declarations, IsInlineVariableDeclaration{});
     if (inlineDeclaration != variable.declarations.end())
          diagnostic->SubDiagnostics().push_back(std::make_unique<diagnostics::Information>(
               "note", "inline declaration is here", inlineDeclaration->source));
     DiagnosticSink::Report(this->GetContext(), std::move(diagnostic));
}

void ecpps::ir::IR::CheckInlineVariableEntry(
     std::vector<VariableId>& checkedVariables,
     const std::pair<const std::string, std::shared_ptr<NamespaceVariable>>& entry)
{
     if (entry.second != nullptr) this->CheckInlineVariableDefinition(entry.first, *entry.second, checkedVariables);
}

void ecpps::ir::IR::CheckInlineNamespaceScope(std::vector<VariableId>& checkedVariables, NamespaceScope* scope)
{
     const auto checkEntry = std::bind_front(&IR::CheckInlineVariableEntry, this, std::ref(checkedVariables));
     std::ranges::for_each(scope->variables, checkEntry);
     const auto checkNested = std::bind_front(&IR::CheckInlineNamespaceScope, this, std::ref(checkedVariables));
     std::ranges::for_each(scope->subNamespaces | std::views::transform(&std::unique_ptr<NamespaceScope>::get),
                           checkNested);
}

void ecpps::ir::IR::FinaliseNamespaceVariableUses(void)
{
     auto* const globalScope = dynamic_cast<NamespaceScope*>(this->GetContext().globalScope.get());
     if (globalScope == nullptr) return;

     const auto finaliseVariable = [](NamespaceVariable& variable)
     {
          const auto* qualifiedType = variable.type->CastTo<typeSystem::QualifiedType>();
          const bool canBeConstantValueRead = qualifiedType != nullptr && qualifiedType->IsConst() &&
                                              !qualifiedType->IsVolatile() &&
                                              variable.type->CastTo<typeSystem::IntegralType>() != nullptr;
          if (!canBeConstantValueRead) return;

          std::ranges::for_each(
               variable.uses,
               [&variable](auto& use)
               {
                    if (use.definitionRequirement != NamespaceVariableDefinitionRequirement::PendingInitialisation)
                         return;

                    const bool hasConstantInitialiser =
                         use.wasInitialisationKnownAtUse && variable.initialisation.has_value() &&
                         variable.initialisation->isValid &&
                         variable.initialisation->classification == NamespaceVariableInitialisationClass::Constant;
                    use.definitionRequirement = hasConstantInitialiser
                                                     ? NamespaceVariableDefinitionRequirement::NotRequired
                                                     : NamespaceVariableDefinitionRequirement::Required;
               });
     };
     const auto visitNamespace = [&finaliseVariable](auto&& self, NamespaceScope& scope) -> void
     {
          std::ranges::for_each(scope.variables | std::views::values,
                                [&finaliseVariable](const auto& variable)
                                {
                                     if (variable != nullptr) finaliseVariable(*variable);
                                });
          std::ranges::for_each(scope.blockExternVariables | std::views::values,
                                [&finaliseVariable](const auto& variable)
                                {
                                     if (variable != nullptr) finaliseVariable(*variable);
                                });
          std::ranges::for_each(scope.subNamespaces,
                                [&self](const auto& nested)
                                {
                                     self(self, *nested);
                                });
     };
     visitNamespace(visitNamespace, *globalScope);
}

void ecpps::ir::IR::ParseNode(const ast::NodePointer& node)
{
     if (auto* const functionDefinitionNode = dynamic_cast<ast::FunctionDefinitionNode*>(node.get());
         functionDefinitionNode != nullptr)
     {
          ParseFunctionDefinition(*functionDefinitionNode);
          return;
     }
     if (auto* const functionDeclarationNode = dynamic_cast<ast::FunctionDeclarationNode*>(node.get());
         functionDeclarationNode != nullptr)
     {
          ParseFunctionDeclaration(*functionDeclarationNode);
          return;
     }

     if (auto* const returnNode = dynamic_cast<ast::ReturnNode*>(node.get()); returnNode != nullptr)
     {
          ParseReturn(*returnNode);
          return;
     }
     if (auto* const variableDeclarationNode = dynamic_cast<ast::VariableDeclarationNode*>(node.get());
         variableDeclarationNode != nullptr)
     {
          ParseVariableDeclaration(*variableDeclarationNode);
          return;
     }

     if (auto* const namespaceNode = dynamic_cast<ast::NamespaceNode*>(node.get()); namespaceNode != nullptr)
     {
          ParseNamespace(*namespaceNode);
          return;
     }

     if (auto* const linkageNode = dynamic_cast<ast::LinkageSpecificationNode*>(node.get()); linkageNode != nullptr)
     {
          ParseLinkageSpecification(*linkageNode);
          return;
     }

     if (auto* const ifNode = dynamic_cast<ast::IfStatementNode*>(node.get()); ifNode != nullptr)
     {
          ParseIfStatement(*ifNode);
          return;
     }

     if (auto* const whileNode = dynamic_cast<ast::WhileStatementNode*>(node.get()); whileNode != nullptr)
     {
          ParseWhileStatement(*whileNode);
          return;
     }
     if (auto* const forNode = dynamic_cast<ast::ForStatementNode*>(node.get()); forNode != nullptr)
     {
          ParseForStatement(*forNode);
          return;
     }
     if (auto* const doWhileNode = dynamic_cast<ast::DoWhileStatementNode*>(node.get()); doWhileNode != nullptr)
     {
          ParseDoWhileStatement(*doWhileNode);
          return;
     }
     if (auto* const breakNode = dynamic_cast<ast::BreakNode*>(node.get()); breakNode != nullptr)
     {
          ParseBreakNode(*breakNode);
          return;
     }
     if (auto* const continueNode = dynamic_cast<ast::ContinueNode*>(node.get()); continueNode != nullptr)
     {
          ParseContinueNode(*continueNode);
          return;
     }

     if (auto* const aliasNode = dynamic_cast<ast::TypeAliasNode*>(node.get()); aliasNode != nullptr)
     {
          const auto* targetType = ParseType(aliasNode->TargetType());
          if (targetType == nullptr)
          {
               DiagnosticSink::Report(this->GetContext(),
                                      diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                                           "Invalid target type in using declaration", aliasNode->Source()));
               return;
          }

          const std::string aliasName = aliasNode->AliasName()->ToString(0);

          auto& currentScope = this->GetContext().contextSequence.back()->GetScope();
          if (auto* namespaceScope = dynamic_cast<NamespaceScope*>(&currentScope);
              namespaceScope != nullptr &&
              CheckNamespaceVariableConflict(*namespaceScope, aliasName, "type alias", aliasNode->Source()))
               return;

          currentScope.typeAliases[aliasName] = targetType;

          return;
     }
     if (auto* const usingNode = dynamic_cast<ast::UsingDeclarationNode*>(node.get()); usingNode != nullptr)
     {
          const auto* targetName = dynamic_cast<const ast::QualifiedIdNode*>(usingNode->TargetName().get());
          if (targetName == nullptr) throw TracedException("Using-declaration target was not qualified");

          const auto& path = targetName->Path();
          const bool isGlobalQualified = dynamic_cast<const ast::GlobalScopeNode*>(path.front().get()) != nullptr;
          const std::size_t qualifierStart = static_cast<std::size_t>(isGlobalQualified);
          const auto* targetIdentifier = dynamic_cast<const ast::IdentifierNode*>(path.back().get());
          runtime_assert(targetIdentifier != nullptr, "Using-declaration target was not an identifier");
          if (targetIdentifier == nullptr) return;

          Scope* targetScope{};
          if (isGlobalQualified)
          {
               targetScope = FindNamespaceScope(this->GetContext().globalScope.get(), path, qualifierStart);
          }
          else
               for (const auto& context : this->GetContext().contextSequence | std::views::reverse)
               {
                    targetScope = FindNamespaceScope(&context->GetScope(), path, qualifierStart);
                    if (targetScope != nullptr) break;
               }

          const std::string name{targetIdentifier->Value().View()};
          auto& currentScope = this->GetContext().contextSequence.back()->GetScope();
          if (targetScope != nullptr)
          {
               if (dynamic_cast<ClassScope*>(&currentScope) != nullptr)
               {
                    DiagnosticSink::Report(
                         this->GetContext(),
                         diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                              "Class using-declarations must name a base-class member", usingNode->Source()));
                    return;
               }

               if (!currentScope.ImportUsingDeclaration(*targetScope, name).empty()) return;
          }

          DiagnosticSink::Report(
               this->GetContext(),
               diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                    std::format("No declaration named '{}' was found by this using-declaration", name),
                    usingNode->Source()));
          return;
     }
     if (auto* const labelNode = dynamic_cast<ast::LabelNode*>(node.get()); labelNode != nullptr)
     {
          ParseLabelNode(*labelNode);
          return;
     }
     if (auto* const gotoNode = dynamic_cast<ast::GotoNode*>(node.get()); gotoNode != nullptr)
     {
          ParseGotoNode(*gotoNode);
          return;
     }
     if (auto* const classNode = dynamic_cast<ast::ClassType*>(node.get()); classNode != nullptr)
     {
          ParseClassNode(*classNode);
          return;
     }
     if (auto* const templateNode = dynamic_cast<ast::TemplateNode*>(node.get()); templateNode != nullptr)
     {
          ParseTemplateNode(*templateNode);
          return;
     }

     const auto previousVariableUseKind = this->_namespaceVariableUseKind;
     const bool directIdentifier = dynamic_cast<const ast::IdentifierNode*>(node.get()) != nullptr ||
                                   dynamic_cast<const ast::QualifiedIdNode*>(node.get()) != nullptr;
     if (previousVariableUseKind != NamespaceVariableUseKind::Unevaluated)
          this->_namespaceVariableUseKind = directIdentifier ? NamespaceVariableUseKind::DiscardedValue
                                                             : NamespaceVariableUseKind::PotentiallyEvaluated;
     auto expression = ParseExpression(node);
     this->_namespaceVariableUseKind = previousVariableUseKind;
     if (expression == nullptr) return;

     auto* function = dynamic_cast<FunctionContext*>(this->GetContext().contextSequence.back().get());
     const auto temporaryDepth = function == nullptr ? 0 : function->temporaryObjects.size();
     LowerExpression(std::move(expression), this->_built); // TODO: warn on nodiscard
     if (function != nullptr)
     {
          EmitTemporaryDestructorsFrom(temporaryDepth);
          function->temporaryObjects.resize(temporaryDepth);
     }
}

void ecpps::ir::IR::ParseFunctionDeclaration(const ast::FunctionDeclarationNode& node)
{
     ParseFunctionDeclaration(node.Signature(), node.Source());
}

void ecpps::ir::IR::ParseFunctionDeclaration(const ast::FunctionSignature& signature, const Location& source)
{
     if (const auto error = UnsupportedOperator(signature.name.get()); error.has_value())
     {
          DiagnosticSink::Report(this->GetContext(),
                                 diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(*error, source));
          return;
     }
     const auto& astParams = signature.parameters.parameters;
     auto functionLanguageLinkage = this->_languageLinkage.value_or(typeSystem::LanguageLinkage::Cpp);
     if (signature.externOptional.has_value())
     {
          const auto languageLinkage = LanguageLinkageAdapter::FromSpelling(signature.externOptional->View());
          if (!languageLinkage.has_value())
          {
               DiagnosticSink::Report(this->GetContext(),
                                      diagnostics::DiagnosticsBuilder<diagnostics::SyntaxError>{}.Build(
                                           "Invalid language linkage specification", source));
               return;
          }
          functionLanguageLinkage = *languageLinkage;
     }
     const auto isNoexcept = EvaluateNoexceptSpecifier(signature.noexceptSpecifier);
     if (!isNoexcept.has_value()) return;
     auto parsedParameters = ParseFunctionParameters(astParams, functionLanguageLinkage, signature.isVariadic);
     if (!parsedParameters.has_value()) return;
     if (!signature.externOptional.has_value() && signature.name != nullptr)
     {
          const auto name = FunctionName(signature.name.get());
          const auto& declarations = this->GetContext().contextSequence.back()->GetScope().functions;
          const bool hasCLinkageDeclaration =
               std::ranges::any_of(declarations,
                                   [&name](const auto& function)
                                   {
                                        return function->Name() == name && function->linkage == abi::Linkage::CLinkage;
                                   });
          if (hasCLinkageDeclaration)
          {
               Context trialContext = this->GetContext();
               Diagnostics trialDiagnostics{};
               trialContext.diagnostics = std::ref(trialDiagnostics);
               IR trialIR{&trialContext};
               auto cParameters =
                    trialIR.ParseFunctionParameters(astParams, typeSystem::LanguageLinkage::C, signature.isVariadic);
               if (cParameters.has_value())
               {
                    const auto cDeclaration =
                         std::ranges::find_if(declarations,
                                              [&name, &cParameters, &signature](const auto& function)
                                              {
                                                   return function->linkage == abi::Linkage::CLinkage &&
                                                          FunctionSignatureMatcher{
                                                               .name = name,
                                                               .parameters = *cParameters,
                                                               .isVariadic = signature.isVariadic,
                                                          }(function);
                                              });
                    if (cDeclaration != declarations.end())
                    {
                         parsedParameters = std::move(cParameters);
                         functionLanguageLinkage = typeSystem::LanguageLinkage::C;
                    }
               }
          }
     }
     auto parameters = std::move(*parsedParameters);

     const auto* returnType = this->ParseType(signature.type);
     if (returnType == nullptr || std::ranges::any_of(parameters,
                                                      [](const FunctionScope::Parameter& parameter)
                                                      {
                                                           return parameter.type == nullptr;
                                                      }))
          return; // TODO: Fallback to int, and maybe eventually guess the type?

     const auto namespacePath = NamespacePathFromContext();
     const std::string name = FunctionName(signature.name.get());
     if (auto* namespaceScope = dynamic_cast<NamespaceScope*>(&this->GetContext().contextSequence.back()->GetScope());
         namespaceScope != nullptr && CheckNamespaceVariableConflict(*namespaceScope, name, "function", source))
          return;
     if (!ValidateFunctionReturnType(this->GetContext(), returnType, namespacePath.empty() && name == "main", source))
          return;

     if (const auto error = ValidateNonMemberOperatorFunction(signature, parameters, returnType, namespacePath.empty());
         error.has_value())
     {
          DiagnosticSink::Report(this->GetContext(),
                                 diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(*error, source));
          return;
     }

     abi::Linkage linkage = abi::Linkage::External;
     const bool hasInternalLinkage = (signature.storageClassSpecifier & ast::StorageClassSpecifier::Static) ||
                                     HasAnonymousNamespace(this->GetContext());
     if (hasInternalLinkage) linkage = abi::Linkage::Internal;
     else if (functionLanguageLinkage == typeSystem::LanguageLinkage::C)
          linkage = abi::Linkage::CLinkage;

     bool isDllImportExport{};
     std::string dllImportName{};

     for (const auto& attribute : signature.attributes)
     {
          if (attribute->Name() == "dllexport" || attribute->Name() == "dllimport")
          {
               isDllImportExport = true;
               if (attribute->Name() == "dllimport" && attribute->Arguments().Size() > 0)
               {
                    const auto& firstArg = *attribute->Arguments().begin();
                    if (std::holds_alternative<ecpps::StringLiteral>(firstArg.value))
                    {
                         dllImportName = std::get<ecpps::StringLiteral>(firstArg.value).value.View();
                    }
               }
          }
     }
     std::shared_ptr<FunctionScope> functionScope{
          MakeFunctionScope()
               .Name(name)
               .ReturnType(returnType)
               .CallingConvention(signature.callingConvention)
               .Linkage(linkage)
               .IsDllImportExport(isDllImportExport)
               .DllImportName(dllImportName)
               .IsExtern(signature.isExtern)
               .IsFriend(signature.isFriend)
               .IsInline(signature.isInline)
               .IsStatic(false) // TODO: static
               .ConstexprSpecifier(signature.constexprSpecifier == ast::ConstantExpressionSpecifier::Constexpr
                                        ? ecpps::ir::ConstexprType::Constexpr
                                        : ecpps::ir::ConstexprType::None)
               .Parameters(parameters)
               .Source(source)
               .NamespacePath(namespacePath)
               .Build()};
     functionScope->parameters = parameters;
     functionScope->isVariadic = signature.isVariadic;
     functionScope->isNoexcept = *isNoexcept;
     functionScope->languageLinkage = functionLanguageLinkage;
     functionScope->returnsByPointer = typeSystem::IsClass(returnType);
     auto& functions = this->GetContext().contextSequence.back()->GetScope().functions;
     if (linkage == abi::Linkage::CLinkage)
     {
          auto* const currentNamespace =
               dynamic_cast<NamespaceScope*>(&this->GetContext().contextSequence.back()->GetScope());
          auto* const globalNamespace = dynamic_cast<NamespaceScope*>(this->GetContext().globalScope.get());
          if (currentNamespace != nullptr && globalNamespace != nullptr)
               if (auto cFunction = FindCLanguageFunction(*globalNamespace, name);
                   cFunction != nullptr && !std::ranges::contains(functions, cFunction))
               {
                    if (!FunctionSignatureMatcher{
                             .name = name,
                             .parameters = parameters,
                             .isVariadic = signature.isVariadic,
                        }(cFunction))
                    {
                         DiagnosticSink::Report(
                              this->GetContext(),
                              diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                                   "Conflicting declarations of a function with C language linkage", source));
                         return;
                    }
                    functions.push_back(cFunction);
               }
     }
     const auto existing = std::ranges::find_if(
          functions,
          FunctionSignatureMatcher{.name = name, .parameters = parameters, .isVariadic = signature.isVariadic});
     if (existing == functions.end())
     {
          if (linkage == abi::Linkage::CLinkage &&
              std::ranges::any_of(functions,
                                  [&name](const auto& function)
                                  {
                                       return function->Name() == name && function->linkage == abi::Linkage::CLinkage;
                                  }))
          {
               DiagnosticSink::Report(this->GetContext(),
                                      diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                                           "Conflicting declarations of a function with C language linkage", source));
               return;
          }
          functions.push_back(std::move(functionScope));
     }
     else
     {
          if (!signature.externOptional.has_value())
          {
               linkage = (*existing)->linkage;
               functionScope->linkage = linkage;
               functionScope->languageLinkage = (*existing)->languageLinkage;
          }
          if ((*existing)->returnType != returnType)
          {
               DiagnosticSink::Report(this->GetContext(),
                                      diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                                           "Function declaration has a different return type from its previous "
                                           "declaration",
                                           source));
               return;
          }
          if ((*existing)->isNoexcept != *isNoexcept)
          {
               DiagnosticSink::Report(this->GetContext(),
                                      diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                                           "Function redeclaration has a different exception specification", source));
               return;
          }
          if ((*existing)->linkage != linkage)
          {
               DiagnosticSink::Report(this->GetContext(),
                                      diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                                           "Function redeclaration has different language linkage", source));
               return;
          }
     }
}

std::optional<std::vector<ecpps::ir::FunctionScope::Parameter>> ecpps::ir::IR::ParseFunctionParameters(
     const std::span<const ast::FunctionParameter> parameters, const typeSystem::LanguageLinkage languageLinkage,
     const bool isVariadic)
{
     std::vector<FunctionScope::Parameter> result{};
     std::vector<Location> parameterSources{};
     result.reserve(parameters.size());
     parameterSources.reserve(parameters.size());

     const auto defaultArgument = [this](const ast::FunctionParameter& parameter)
     {
          const auto& owner = this->GetContext().astOwner;
          return parameter.defaultInitialiser != nullptr && owner != nullptr
                      ? std::shared_ptr<const ast::NodePointer>{owner, std::addressof(parameter.defaultInitialiser)}
                      : std::shared_ptr<const ast::NodePointer>{};
     };

     const auto collectPackNames = [&](const auto& self, const ast::Node& type, std::vector<std::string>& names) -> void
     {
          const auto addName = [&](const InternedString value)
          {
               const auto name = std::string{value.View()};
               const bool packExists =
                    std::ranges::any_of(this->GetContext().contextSequence | std::views::reverse,
                                        [&](const ContextPointer& context)
                                        {
                                             return context->GetScope().typeAliasPacks.contains(name);
                                        });
               if (packExists && std::ranges::find(names, name) == names.end()) names.push_back(name);
          };

          if (const auto* basic = dynamic_cast<const ast::BasicType*>(&type)) addName(basic->Value());
          else if (const auto* classType = dynamic_cast<const ast::ClassType*>(&type))
               addName(classType->Value());
          else if (const auto* pointer = dynamic_cast<const ast::PointerType*>(&type))
               self(self, *pointer->BaseType(), names);
          else if (const auto* reference = dynamic_cast<const ast::ReferenceType*>(&type))
               self(self, *reference->BaseType(), names);
          else if (const auto* templateId = dynamic_cast<const ast::SimpleTemplateIdNode*>(&type))
          {
               for (const auto& argument : templateId->Arguments())
                    if (argument != nullptr) self(self, *argument, names);
          }
          else if (const auto* qualified = dynamic_cast<const ast::QualifiedType*>(&type))
          {
               for (const auto& section : qualified->Sections())
                    if (section.node != nullptr) self(self, *section.node, names);
               if (qualified->UnqualifiedType() != nullptr) self(self, *qualified->UnqualifiedType(), names);
          }
     };

     for (const auto& parameter : parameters)
     {
          if (parameter.type == nullptr) return std::nullopt;
          std::vector<std::string> packNames{};
          collectPackNames(collectPackNames, *parameter.type, packNames);
          if (!parameter.isParameterPack)
          {
               if (!packNames.empty()) return std::nullopt;
               const auto* baseType = ParseType(parameter.type);
               const auto resolved =
                    parameter.syntax != nullptr && baseType != nullptr
                         ? ResolveDeclaratorType(*parameter.syntax, baseType,
                                                 parameter.name != nullptr ? parameter.name->ToString(0)
                                                                           : "<parameter>",
                                                 true, std::nullopt, languageLinkage)
                         : DeclaratorTypeResult{.type = baseType, .failed = baseType == nullptr};
               const auto* type = resolved.failed ? nullptr : resolved.type;
               if (!resolved.failed && resolved.unboundedArray) type = PointerTo(type);
               if (const auto* array = type == nullptr ? nullptr : type->CastTo<typeSystem::ArrayType>())
                    type = PointerTo(array->ElementType());
               if (type != nullptr && type->CastTo<typeSystem::FunctionType>() != nullptr) type = PointerTo(type);
               if (type == nullptr) return std::nullopt;
               if (const auto* function = type->CastTo<typeSystem::FunctionType>();
                   function != nullptr && (function->IsConst() || function->IsVolatile() ||
                                           function->RefQualifier() != typeSystem::FunctionRefQualifier::None))
               {
                    DiagnosticSink::Report(this->GetContext(),
                                           diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                                                "A cv- or ref-qualified function type cannot be used as a parameter",
                                                parameter.type->Source()));
                    return std::nullopt;
               }
               result.emplace_back(parameter.name != nullptr ? parameter.name->ToString(0) : "", type, false,
                                   parameter.defaultInitialiser != nullptr, defaultArgument(parameter));
               parameterSources.push_back(parameter.type->Source());
               continue;
          }

          if (packNames.empty()) return std::nullopt;
          std::optional<std::size_t> packSize{};
          std::vector<const std::vector<typeSystem::NonowningTypePointer>*> packs{};
          for (const auto& name : packNames)
          {
               const std::vector<typeSystem::NonowningTypePointer>* pack{};
               for (const auto& context : this->GetContext().contextSequence | std::views::reverse)
                    if (const auto found = context->GetScope().typeAliasPacks.find(name);
                        found != context->GetScope().typeAliasPacks.end())
                    {
                         pack = &found->second;
                         break;
                    }
               if (pack == nullptr || (packSize.has_value() && *packSize != pack->size())) return std::nullopt;
               packSize = pack->size();
               packs.push_back(pack);
          }

          for (const auto elementIndex : std::views::iota(0uz, packSize.value_or(0)))
          {
               auto elementScope = std::make_shared<NamespaceScope>("__ecpps_pack_element");
               elementScope->parentScope = &this->GetContext().contextSequence.back()->GetScope();
               for (const auto packIndex : std::views::iota(0uz, packNames.size()))
                    elementScope->typeAliases.emplace(packNames[packIndex], (*packs[packIndex])[elementIndex]);

               Context elementContext = this->GetContext();
               elementContext.contextSequence.push_back(std::make_shared<NamespaceContext>(elementScope.get()));
               IR elementIR{&elementContext};
               const auto* baseType = elementIR.ParseType(parameter.type);
               const auto resolved =
                    parameter.syntax != nullptr && baseType != nullptr
                         ? elementIR.ResolveDeclaratorType(*parameter.syntax, baseType,
                                                           parameter.name != nullptr ? parameter.name->ToString(0)
                                                                                     : "<parameter>",
                                                           true, std::nullopt, languageLinkage)
                         : DeclaratorTypeResult{.type = baseType, .failed = baseType == nullptr};
               const auto* type = resolved.failed ? nullptr : resolved.type;
               if (!resolved.failed && resolved.unboundedArray) type = elementIR.PointerTo(type);
               if (const auto* array = type == nullptr ? nullptr : type->CastTo<typeSystem::ArrayType>())
                    type = elementIR.PointerTo(array->ElementType());
               if (type != nullptr && type->CastTo<typeSystem::FunctionType>() != nullptr)
                    type = elementIR.PointerTo(type);
               if (type == nullptr) return std::nullopt;
               result.emplace_back(parameter.name != nullptr ? parameter.name->ToString(0) : "", type, false,
                                   parameter.defaultInitialiser != nullptr, defaultArgument(parameter));
               parameterSources.push_back(parameter.type->Source());
          }
     }
     if (result.size() == 1 && result.front().type->CastTo<typeSystem::VoidType>() != nullptr &&
         result.front().name.empty() && !isVariadic)
     {
          result.clear();
          return result;
     }
     const auto invalidVoidParameter =
          std::ranges::find_if(result,
                               [](const FunctionScope::Parameter& parameter)
                               {
                                    return parameter.type->CastTo<typeSystem::VoidType>() != nullptr;
                               });
     if (invalidVoidParameter != result.end())
     {
          const auto index = static_cast<std::size_t>(std::distance(result.begin(), invalidVoidParameter));
          DiagnosticSink::Report(this->GetContext(),
                                 diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                                      "A void parameter must be the sole unnamed parameter", parameterSources[index]));
          return std::nullopt;
     }
     return result;
}

bool ecpps::ir::IR::ParseConstructorDefinition(const ast::FunctionDefinitionNode& node)
{
     const auto* qualifiedName = dynamic_cast<const ast::QualifiedIdNode*>(node.Signature().name.get());
     if (qualifiedName == nullptr || qualifiedName->Path().size() < 2) return false;

     const auto& path = qualifiedName->Path();
     const auto* constructorName = dynamic_cast<const ast::IdentifierNode*>(path.back().get());
     const auto* className = dynamic_cast<const ast::IdentifierNode*>(path[path.size() - 2].get());
     if (constructorName == nullptr || className == nullptr || constructorName->Value() != className->Value())
          return false;

     std::vector<std::string> qualifiers{};
     const bool isGlobalQualified = dynamic_cast<const ast::GlobalScopeNode*>(path.front().get()) != nullptr;
     for (std::size_t index = static_cast<std::size_t>(isGlobalQualified); index + 1 < path.size(); index++)
     {
          const auto* part = dynamic_cast<const ast::IdentifierNode*>(path[index].get());
          if (part == nullptr) return false;
          qualifiers.emplace_back(part->Value().View());
     }

     struct ResolvedClass
     {
          typeSystem::ClassId id;
          ClassScope* scope;
     };
     const auto resolveFrom = [&](Scope* initialScope) -> std::optional<ResolvedClass>
     {
          Scope* currentScope = initialScope;
          for (std::size_t index = 0; index < qualifiers.size(); index++)
          {
               const auto& qualifier = qualifiers[index];
               if (const auto classIt = currentScope->classes.find(qualifier); classIt != currentScope->classes.end())
               {
                    const auto classRecord = this->GetContext().classTable->classes.find(classIt->second);
                    if (classRecord == this->GetContext().classTable->classes.end() ||
                        classRecord->second.scope == nullptr)
                         return std::nullopt;
                    if (index + 1 == qualifiers.size())
                         return ResolvedClass{.id = classIt->second, .scope = classRecord->second.scope};
                    currentScope = classRecord->second.scope;
                    continue;
               }

               const auto* namespaceScope = dynamic_cast<const NamespaceScope*>(currentScope);
               if (namespaceScope == nullptr) return std::nullopt;
               const auto namespaceIt =
                    std::ranges::find_if(namespaceScope->subNamespaces,
                                         [&qualifier](const std::unique_ptr<NamespaceScope>& candidate)
                                         {
                                              return candidate->Name() == qualifier;
                                         });
               if (namespaceIt == namespaceScope->subNamespaces.end()) return std::nullopt;
               currentScope = namespaceIt->get();
          }
          return std::nullopt;
     };

     std::optional<ResolvedClass> resolvedClass{};
     if (isGlobalQualified) resolvedClass = resolveFrom(this->GetContext().globalScope.get());
     else
          for (const auto& context : this->GetContext().contextSequence | std::views::reverse)
          {
               resolvedClass = resolveFrom(&context->GetScope());
               if (resolvedClass.has_value()) break;
          }
     if (!resolvedClass.has_value()) return false;

     Context definitionContext = this->GetContext();
     definitionContext.contextSequence.push_back(
          std::make_shared<ClassContext>(resolvedClass->scope, resolvedClass->id));
     IR definitionIr{this->_context};
     definitionIr.GetContext() = std::move(definitionContext);

     std::vector<FunctionScope::Parameter> parameters{};
     parameters.reserve(node.Signature().parameters.parameters.size());
     for (const auto& parameter : node.Signature().parameters.parameters)
     {
          if (parameter.defaultInitialiser != nullptr)
          {
               DiagnosticSink::Report(this->GetContext(),
                                      diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                                           "Default constructor arguments are not supported yet",
                                           parameter.defaultInitialiser->Source()));
               return true;
          }
          const auto* parameterType = definitionIr.ParseType(parameter.type);
          if (parameterType == nullptr) return true;
          parameters.push_back({
               .name = parameter.name == nullptr ? "" : parameter.name->ToString(0),
               .type = parameterType,
               .isVariadic = false,
          });
     }
     if (parameters.size() == 1 && *parameters.front().type == typeSystem::g_void.get()) parameters.clear();

     auto classRecord = this->GetContext().classTable->classes.find(resolvedClass->id);
     if (classRecord == this->GetContext().classTable->classes.end()) return true;
     auto constructor = std::ranges::find_if(classRecord->second.constructors,
                                             [&parameters](const ClassConstructor& candidate)
                                             {
                                                  if (candidate.parameters.size() != parameters.size()) return false;
                                                  for (std::size_t index = 0; index < parameters.size(); index++)
                                                       if (candidate.parameters[index].type != parameters[index].type)
                                                            return false;
                                                  return true;
                                             });
     if (constructor == classRecord->second.constructors.end())
     {
          DiagnosticSink::Report(this->GetContext(),
                                 diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                                      std::format("No matching constructor declaration for '{}'",
                                                  GetTypeContext().Class(resolvedClass->id).DisplayName()),
                                      node.Source()));
          return true;
     }
     if (node.BodyKind() == ast::FunctionBodyKind::Defaulted && !constructor->parameters.empty())
     {
          DiagnosticSink::Report(this->GetContext(), diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                                                          "Only default constructors can be defaulted", node.Source()));
          return true;
     }
     if (constructor->bodyKind != ast::FunctionBodyKind::None || constructor->function->isMemberFunctionDefined)
     {
          DiagnosticSink::Report(this->GetContext(), diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                                                          "Constructor is defined more than once", node.Source()));
          return true;
     }

     constructor->bodyKind = node.BodyKind();
     constructor->function->isMemberFunctionDefined = true;
     constructor->function->isInline = constructor->function->isInline || node.Signature().isInline;
     constructor->function->source = constructorName->Source();
     for (std::size_t index = 0; index < parameters.size(); index++)
          constructor->function->parameters[index].name = std::move(parameters[index].name);

     definitionIr.EmitConstructorBody(constructor->function, resolvedClass->id, node.Source(),
                                      std::span<const ast::NodePointer>{node.Body().begin(), node.Body().end()});
     this->_built.insert(this->_built.end(), std::make_move_iterator(definitionIr._built.begin()),
                         std::make_move_iterator(definitionIr._built.end()));
     return true;
}

void ecpps::ir::IR::ParseFunctionDefinition(const ast::FunctionDefinitionNode& node)
{
     if (ParseConstructorDefinition(node)) return;

     if (const auto error = UnsupportedOperator(node.Signature().name.get()); error.has_value())
     {
          DiagnosticSink::Report(this->GetContext(), diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                                                          *error, node.Source()));
          return;
     }

     if (dynamic_cast<const ast::ConversionFunctionId*>(node.Signature().name.get()) != nullptr)
     {
          DiagnosticSink::Report(this->GetContext(),
                                 diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                                      "A conversion function must be a non-static member function", node.Source()));
          return;
     }

     const bool isDeletedDefinition = node.BodyKind() == ast::FunctionBodyKind::Deleted;

     auto functionLanguageLinkage = this->_languageLinkage.value_or(typeSystem::LanguageLinkage::Cpp);
     if (node.Signature().externOptional.has_value())
     {
          const auto languageLinkage = LanguageLinkageAdapter::FromSpelling(node.Signature().externOptional->View());
          if (!languageLinkage.has_value())
          {
               DiagnosticSink::Report(this->GetContext(),
                                      diagnostics::DiagnosticsBuilder<diagnostics::SyntaxError>{}.Build(
                                           "Invalid language linkage specification", node.Source()));
               return;
          }
          functionLanguageLinkage = *languageLinkage;
     }
     const auto isNoexcept = EvaluateNoexceptSpecifier(node.Signature().noexceptSpecifier);
     if (!isNoexcept.has_value()) return;
     auto parsedParameters = ParseFunctionParameters(node.Signature().parameters.parameters, functionLanguageLinkage,
                                                     node.Signature().isVariadic);
     if (!parsedParameters.has_value()) return;
     if (!node.Signature().externOptional.has_value() && node.Signature().name != nullptr)
     {
          const auto name = FunctionName(node.Signature().name.get());
          const auto& declarations = this->GetContext().contextSequence.back()->GetScope().functions;
          const bool hasCLinkageDeclaration =
               std::ranges::any_of(declarations,
                                   [&name](const auto& function)
                                   {
                                        return function->Name() == name && function->linkage == abi::Linkage::CLinkage;
                                   });
          if (hasCLinkageDeclaration)
          {
               Context trialContext = this->GetContext();
               Diagnostics trialDiagnostics{};
               trialContext.diagnostics = std::ref(trialDiagnostics);
               IR trialIR{&trialContext};
               auto cParameters =
                    trialIR.ParseFunctionParameters(node.Signature().parameters.parameters,
                                                    typeSystem::LanguageLinkage::C, node.Signature().isVariadic);
               if (cParameters.has_value())
               {
                    const auto cDeclaration =
                         std::ranges::find_if(declarations,
                                              [&name, &cParameters, &node](const auto& function)
                                              {
                                                   return function->linkage == abi::Linkage::CLinkage &&
                                                          FunctionSignatureMatcher{
                                                               .name = name,
                                                               .parameters = *cParameters,
                                                               .isVariadic = node.Signature().isVariadic,
                                                          }(function);
                                              });
                    if (cDeclaration != declarations.end())
                    {
                         parsedParameters = std::move(cParameters);
                         functionLanguageLinkage = typeSystem::LanguageLinkage::C;
                    }
               }
          }
     }
     auto parameters = std::move(*parsedParameters);

     for (const auto& param : parameters)
     {
          if (!RequireComplete(param.type, node.Source(), "a function parameter")) return;
     }

     IR ir{this->_context};
     const auto* returnType = this->ParseType(node.Signature().type);
     if (returnType == nullptr || std::ranges::any_of(parameters,
                                                      [](const FunctionScope::Parameter& parameter)
                                                      {
                                                           return parameter.type == nullptr;
                                                      }))
          return; // TODO: Fallback to int, and maybe eventually guess the type?

     const auto namespacePath = NamespacePathFromContext();
     const std::string name = FunctionName(node.Signature().name.get());
     const bool isMain = namespacePath.empty() && name == "main";
     if (!ValidateFunctionReturnType(this->GetContext(), returnType, isMain, node.Source())) return;

     if (const auto error =
              ValidateNonMemberOperatorFunction(node.Signature(), parameters, returnType, namespacePath.empty());
         error.has_value())
     {
          DiagnosticSink::Report(this->GetContext(), diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                                                          *error, node.Source()));
          return;
     }
     abi::Linkage linkage = abi::Linkage::External;
     const bool hasInternalLinkage = (node.Signature().storageClassSpecifier & ast::StorageClassSpecifier::Static) ||
                                     HasAnonymousNamespace(this->GetContext());
     if (hasInternalLinkage) linkage = abi::Linkage::Internal;
     else if (functionLanguageLinkage == typeSystem::LanguageLinkage::C)
          linkage = abi::Linkage::CLinkage;

     if ((returnType != nullptr && !typeSystem::g_void->CommonWith(returnType)) &&
         (!RequireComplete(returnType, node.Source(), "a function return type")))

          return;

     // TODO: Error on conflicting linkage specification

     bool isDllImportExport{};
     std::string dllImportName{};

     for (const auto& attribute : node.Signature().attributes)
     {
          if (attribute->Name() == "dllexport" || attribute->Name() == "dllimport")
          {
               isDllImportExport = true;
               if (attribute->Name() == "dllimport" && attribute->Arguments().Size() > 0)
               {
                    const auto& firstArg = *attribute->Arguments().begin();
                    if (std::holds_alternative<ecpps::StringLiteral>(firstArg.value))
                    {
                         dllImportName = std::get<ecpps::StringLiteral>(firstArg.value).value.View();
                    }
               }
          }
     }

     std::shared_ptr<FunctionScope> functionScope{
          MakeFunctionScope()
               .Name(name)
               .ReturnType(returnType)
               .CallingConvention(node.Signature().callingConvention)
               .Linkage(linkage)
               .IsDllImportExport(isDllImportExport)
               .DllImportName(dllImportName)
               .IsExtern(node.Signature().isExtern)
               .IsFriend(node.Signature().isFriend)
               .IsInline(node.Signature().isInline || isDeletedDefinition)
               .IsStatic(false) // TODO: node.Signature().isStatic
               .ConstexprSpecifier(node.Signature().constexprSpecifier == ast::ConstantExpressionSpecifier::Constexpr
                                        ? ecpps::ir::ConstexprType::Constexpr
                                        : ecpps::ir::ConstexprType::None)
               .Parameters(parameters)
               .Source(node.Source())
               .NamespacePath(namespacePath)
               .Build()};
     functionScope->parameters = parameters;
     functionScope->isVariadic = node.Signature().isVariadic;
     functionScope->isNoexcept = *isNoexcept;
     functionScope->languageLinkage = functionLanguageLinkage;
     functionScope->returnsByPointer = typeSystem::IsClass(returnType);
     functionScope->linkage = linkage;
     functionScope->isMemberFunctionDefined = true;
     functionScope->isDeleted = isDeletedDefinition;
     auto& functions = this->GetContext().contextSequence.back()->GetScope().functions;
     if (linkage == abi::Linkage::CLinkage)
     {
          auto* const currentNamespace =
               dynamic_cast<NamespaceScope*>(&this->GetContext().contextSequence.back()->GetScope());
          auto* const globalNamespace = dynamic_cast<NamespaceScope*>(this->GetContext().globalScope.get());
          if (currentNamespace != nullptr && globalNamespace != nullptr)
               if (auto cFunction = FindCLanguageFunction(*globalNamespace, name);
                   cFunction != nullptr && !std::ranges::contains(functions, cFunction))
               {
                    if (!FunctionSignatureMatcher{
                             .name = name,
                             .parameters = parameters,
                             .isVariadic = node.Signature().isVariadic,
                        }(cFunction))
                    {
                         DiagnosticSink::Report(
                              this->GetContext(),
                              diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                                   "Conflicting declarations of a function with C language linkage", node.Source()));
                         return;
                    }
                    functions.push_back(cFunction);
               }
     }
     const auto matchingDeclaration = std::ranges::find_if(
          functions,
          FunctionSignatureMatcher{.name = name, .parameters = parameters, .isVariadic = node.Signature().isVariadic});
     const bool isTemplateInstantiationDeclaration =
          matchingDeclaration != functions.end() && (*matchingDeclaration)->templateId != typeSystem::InvalidTemplateId;
     if (isDeletedDefinition && matchingDeclaration != functions.end() && !isTemplateInstantiationDeclaration)
     {
          DiagnosticSink::Report(
               this->GetContext(),
               diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                    "A deleted definition of a function shall be the first declaration of the function",
                    node.Source()));
          return;
     }
     if (matchingDeclaration != functions.end() && (*matchingDeclaration)->isDeleted)
     {
          DiagnosticSink::Report(this->GetContext(), diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                                                          "A deleted function cannot be redefined", node.Source()));
          return;
     }
     if (matchingDeclaration == functions.end() && linkage == abi::Linkage::CLinkage &&
         std::ranges::any_of(functions,
                             [&name](const auto& function)
                             {
                                  return function->Name() == name && function->linkage == abi::Linkage::CLinkage;
                             }))
     {
          DiagnosticSink::Report(this->GetContext(),
                                 diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                                      "Conflicting declarations of a function with C language linkage", node.Source()));
          return;
     }
     if (matchingDeclaration != functions.end())
     {
          if (!node.Signature().externOptional.has_value())
          {
               linkage = (*matchingDeclaration)->linkage;
               functionScope->linkage = linkage;
               functionScope->languageLinkage = (*matchingDeclaration)->languageLinkage;
          }
          if ((*matchingDeclaration)->returnType != returnType)
          {
               DiagnosticSink::Report(
                    this->GetContext(),
                    diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                         "Function definition has a different return type from its declaration", node.Source()));
               return;
          }
          if ((*matchingDeclaration)->isNoexcept != *isNoexcept)
          {
               DiagnosticSink::Report(this->GetContext(),
                                      diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                                           "Function definition has a different exception specification from its "
                                           "declaration",
                                           node.Source()));
               return;
          }
          if ((*matchingDeclaration)->linkage != linkage)
          {
               DiagnosticSink::Report(this->GetContext(),
                                      diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                                           "Function definition has different language linkage from its "
                                           "declaration",
                                           node.Source()));
               return;
          }
          if ((*matchingDeclaration)->isMemberFunctionDefined)
          {
               DiagnosticSink::Report(this->GetContext(),
                                      diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                                           "Function is defined more than once", node.Source()));
               return;
          }
          functionScope = *matchingDeclaration;
          functionScope->parameters = parameters;
          functionScope->isVariadic = node.Signature().isVariadic;
          functionScope->source = node.Source();
          functionScope->returnsByPointer = typeSystem::IsClass(returnType);
          functionScope->callingConvention = node.Signature().callingConvention;
          functionScope->linkage = linkage;
          functionScope->isMemberFunctionDefined = true;
          functionScope->isInline = node.Signature().isInline || isDeletedDefinition;
          functionScope->isDeleted = isDeletedDefinition;
          functionScope->isExtern = node.Signature().isExtern;
          functionScope->isFriend = node.Signature().isFriend;
          functionScope->isDllImportExport = isDllImportExport;
          functionScope->dllImportName = dllImportName;
     }
     else
     {
          functions.push_back(functionScope);
     }
     if (isDeletedDefinition) return;
     auto functionContext =
          std::make_shared<FunctionContext>(functionScope.get(), node.Signature().callingConvention, returnType, name,
                                            parameters |
                                                 std::views::transform(
                                                      [](const FunctionScope::Parameter& parameter) -> decltype(auto)
                                                      {
                                                           return parameter.type;
                                                      }) |
                                                 ecpps::detail::ToVector);

     ir.GetContext() = this->GetContext();
     auto* vFunctionScope = functionScope.get();

     ir.GetContext().contextSequence.push_back(std::move(functionContext));
     std::uint64_t paramIndex{};
     std::shared_ptr<std::vector<FunctionScope::LocalEntity>> locals =
          std::make_shared<std::vector<FunctionScope::LocalEntity>>();
     locals->reserve(parameters.size());
     vFunctionScope->SetLocals(locals);

     auto& allocator = *this->GetContext().nodeAllocator;

     if (vFunctionScope->returnsByPointer)
     {
          auto* funcCtx = dynamic_cast<FunctionContext*>(ir.GetContext().contextSequence.back().get());
          runtime_assert(funcCtx != nullptr, "Expected function context during return buffer emission");
          RegisterPriorityInfo info{.regClass = RegisterClass::LocalVariable};
          auto buffer = std::unique_ptr<SingleAssignRegisterNode, IRDeleter>{new (allocator) SingleAssignRegisterNode(
               funcCtx->GetNextRegisterIndex(), info, abi::ABI::Current().PointerSize() * typeSystem::CharWidth,
               abi::ABI::Current().PointerSize(), node.Source())};
          auto* bufferPointer = buffer.get();
          funcCtx->returnBuffer = bufferPointer;
          ir._built.push_back(std::unique_ptr<AllocationNode, IRDeleter>{
               new (allocator) AllocationNode(std::move(buffer), node.Source())});
          ir._built.push_back(std::unique_ptr<ParameterNode, IRDeleter>{
               new (allocator) ParameterNode(vFunctionScope, paramIndex++, bufferPointer, node.Source())});
     }

     for (const auto& param : parameters)
     {
          Variable paramVariable{param.name, param.type, StorageDuration::Automatic, node.Source()};
          FunctionScope::LocalEntity localEntity{std::move(paramVariable)};
          locals->push_back(std::move(localEntity));

          RegisterPriorityInfo paramInfo{.regClass = RegisterClass::LocalVariable};
          auto* funcCtx = dynamic_cast<FunctionContext*>(ir.GetContext().contextSequence.back().get());
          runtime_assert(funcCtx != nullptr, "Expected function context during parameter emission");

          const auto* classType = param.type->CastTo<typeSystem::ClassType>();
          const auto width =
               classType != nullptr ? abi::ABI::Current().PointerSize() * typeSystem::CharWidth : param.type->Width();
          const auto alignment = classType != nullptr ? abi::ABI::Current().PointerSize() : param.type->Alignment();
          const auto storageSize = classType != nullptr ? abi::ABI::Current().PointerSize() : param.type->Size();
          auto allocReg = std::unique_ptr<SingleAssignRegisterNode, IRDeleter>{new (allocator) SingleAssignRegisterNode(
               funcCtx->GetNextRegisterIndex(), paramInfo, width, alignment, node.Source(), storageSize)};
          auto* allocRegPtr = allocReg.get();

          funcCtx->RegisterParamAllocReg(param.name, allocRegPtr);

          ir._built.push_back(std::unique_ptr<AllocationNode, IRDeleter>{
               new (allocator) AllocationNode(std::move(allocReg), node.Source())});

          ir._built.push_back(std::unique_ptr<ParameterNode, IRDeleter>{
               new (allocator) ParameterNode(vFunctionScope, paramIndex++, allocRegPtr, node.Source())});
          ir.RegisterByValueParameterForDestruction(param.type, allocRegPtr, node.Source());
     }

     const bool isTemplateInstantiation = !ir.GetContext().templateInstantiationTrace.empty();
     bool hasTemplateInstantiationError{};
     std::ranges::for_each(
          node.Body(),
          [&ir, isTemplateInstantiation, &hasTemplateInstantiationError](const auto& statement)
          {
               if (isTemplateInstantiation && hasTemplateInstantiationError &&
                   dynamic_cast<const ast::ReturnNode*>(statement.get()) != nullptr)
                    return;

               const auto diagnosticsBefore = DiagnosticSink::Count(ir.GetContext());
               ir.ParseNode(statement);
               hasTemplateInstantiationError =
                    hasTemplateInstantiationError ||
                    (isTemplateInstantiation &&
                     std::ranges::any_of(DiagnosticSink::List(ir.GetContext()) | std::views::drop(diagnosticsBefore),
                                         [](const auto& diagnostic)
                                         {
                                              return diagnostic->Level() == diagnostics::DiagnosticsLevel::Error;
                                         }));
          });
     if (hasTemplateInstantiationError)
     {
          ir.GetContext().contextSequence.pop_back();
          return;
     }

     const bool canReachEnd = CanReachFunctionEnd(ir._built);
     const bool endsWithReturn = !ir._built.empty() && ir._built.back()->Kind() == NodeKind::Return;
     const bool isVoidReturnType = returnType != nullptr && typeSystem::g_void->CommonWith(returnType);
     if (canReachEnd && isVoidReturnType && !endsWithReturn)
     {
          ir.EmitTemporaryDestructorsFrom(0);
          ir.EmitDestructorsFrom(0);
          ir._built.push_back(
               std::unique_ptr<SSAReturnNode, IRDeleter>{new (allocator) SSAReturnNode(nullptr, node.Source())});
     }

     if (canReachEnd && isMain && !endsWithReturn)
     {
          ir.EmitTemporaryDestructorsFrom(0);
          ir.EmitDestructorsFrom(0);
          auto zeroReg = std::unique_ptr<SingleAssignRegisterNode, IRDeleter>{new (allocator) SingleAssignRegisterNode(
               dynamic_cast<FunctionContext*>(ir.GetContext().contextSequence.back().get())->GetNextRegisterIndex(),
               RegisterPriorityInfo{.regClass = RegisterClass::Temporary}, returnType->Width(), returnType->Alignment(),
               node.Source())};
          auto* zeroPtr = zeroReg.get();
          ir._built.push_back(std::unique_ptr<SSAImmNode, IRDeleter>{
               new (allocator) SSAImmNode(std::move(zeroReg), 0, node.Source())});
          ir._built.push_back(
               std::unique_ptr<SSAReturnNode, IRDeleter>{new (allocator) SSAReturnNode(zeroPtr, node.Source())});
     }
     else if (canReachEnd && !isVoidReturnType)
     {
          DiagnosticSink::Report(
               this->GetContext(),
               std::make_unique<diagnostics::Warning>("warning",
                                                      std::format("control may reach the end of non-void function '{}' "
                                                                  "without returning a value",
                                                                  name),
                                                      node.Source()));
          ir._built.push_back(
               std::unique_ptr<SSAUnreachableNode, IRDeleter>{new (allocator) SSAUnreachableNode(node.Source())});
     }

     this->_built.push_back(std::unique_ptr<ecpps::ir::ProcedureNode, IRDeleter>{
          new (*this->GetContext().nodeAllocator)
               ecpps::ir::ProcedureNode(vFunctionScope, std::move(locals), std::move(ir._built), node.Source())});

     this->GetContext().contextSequence.pop_back();
}

void ecpps::ir::IR::EmitFunctionScopeDestruction(FunctionContext& function, const Location& source)
{
     EmitTemporaryDestructorsFrom(0);
     EmitDestructorsFrom(0);
     const auto& functionScope = function.GetScope<FunctionScope>();
     if (!functionScope.Name().has_value() || !functionScope.Name()->starts_with("~") ||
         functionScope.memberClassInfo == nullptr || function.thisType == nullptr)
          return;

     Expression thisExpression =
          std::make_unique<PRValue>(function.thisType,
                                    std::unique_ptr<high::ThisExpressionNode, IRDeleter>{
                                         new (*this->GetContext().nodeAllocator) high::ThisExpressionNode(source)},
                                    false);
     const auto* objectAddress = LowerExpressionLoaded(std::move(thisExpression), this->_built);
     if (objectAddress != nullptr) DestroyClassMembersAtAddress(*functionScope.memberClassInfo, objectAddress);
}

void ecpps::ir::IR::ParseReturn(const ast::ReturnNode& node)
{
     auto* const function = dynamic_cast<FunctionContext*>(this->GetContext().contextSequence.back().get());

     runtime_assert(function != nullptr, "Function was null when parsing the function");

     if (function == nullptr) return; // release

     auto& allocator = *this->GetContext().nodeAllocator;
     if (node.Value() == nullptr)
     {
          if (!typeSystem::g_void->CommonWith(function->returnType)) // NOLINT(clang-analyzer-core.NullDereference)
          {
               DiagnosticSink::Report(this->GetContext(),
                                      diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                                           "Cannot convert from void to type " + function->returnType->Name() +
                                                " (aka " + function->returnType->RawName() + ")",
                                           node.Source()));
          }
          EmitFunctionScopeDestruction(*function, node.Source());
          this->_built.push_back(
               std::unique_ptr<SSAReturnNode, IRDeleter>{new (allocator) SSAReturnNode(nullptr, node.Source())});
          return;
     }

     const auto previousVariableUseKind = this->_namespaceVariableUseKind;
     const bool directIdentifier = dynamic_cast<const ast::IdentifierNode*>(node.Value().get()) != nullptr ||
                                   dynamic_cast<const ast::QualifiedIdNode*>(node.Value().get()) != nullptr;

     if (function->returnType->CastTo<typeSystem::ReferenceType>() != nullptr && directIdentifier &&
         previousVariableUseKind != NamespaceVariableUseKind::Unevaluated)
          this->_namespaceVariableUseKind = NamespaceVariableUseKind::ReferenceBinding;

     auto returnExpression = ParseExpression(node.Value(), function->returnType);
     this->_namespaceVariableUseKind = previousVariableUseKind;
     if (returnExpression == nullptr) return;

     auto optionalConstexpr = returnExpression->Value()->TryConstantEvaluate(EvaluationContext{.currentDepth = 0});
     if (optionalConstexpr.has_value())
     {
          auto& value = *optionalConstexpr;
          returnExpression = ConstantEvaluationResultToExpression(value, returnExpression->Type(), allocator);
     }
     if (function == nullptr) return;

     if (function->returnType->CastTo<typeSystem::ReferenceType>() != nullptr)
     {
          if (!ConstructorArgumentCost(function->returnType, returnExpression).has_value())
          {
               DiagnosticSink::Report(this->GetContext(),
                                      diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                                           std::format("Cannot return '{}' as '{}'", returnExpression->Type()->Name(),
                                                       function->returnType->Name()),
                                           node.Source()));
               return;
          }
          const auto* resultReg =
               BindReferenceExpression(function->returnType, std::move(returnExpression), node.Source(), true);
          EmitFunctionScopeDestruction(*function, node.Source());
          this->_built.push_back(
               std::unique_ptr<SSAReturnNode, IRDeleter>{new (allocator) SSAReturnNode(resultReg, node.Source())});
          return;
     }

     if (typeSystem::IsClass(function->returnType))
     {
          if (function->returnBuffer == nullptr)
          {
               DiagnosticSink::Report(this->GetContext(),
                                      diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                                           "Class return requires a caller-provided result buffer", node.Source()));
               return;
          }

          if (const auto* identifier = dynamic_cast<const ast::IdentifierNode*>(node.Value().get());
              identifier != nullptr)
          {
               bool moveEligible = false;
               const auto identifierName = identifier->Value().View();
               for (const auto& local : function->GetScope<FunctionScope>().Locals() | std::views::reverse)
               {
                    const auto* variable = std::get_if<Variable>(&local.local);
                    if (variable == nullptr || variable->Name().value_or("") != identifierName) continue;
                    const auto* reference = variable->type->CastTo<typeSystem::ReferenceType>();
                    const bool isClassObject = reference == nullptr
                                                    ? typeSystem::IsClass(variable->type)
                                                    : reference->GetKind() == typeSystem::ReferenceType::Kind::RValue &&
                                                           typeSystem::IsClass(reference->BaseType());
                    moveEligible = variable->storageDuration == StorageDuration::Automatic && isClassObject;
                    break;
               }

               if (moveEligible)
               {
                    const auto* expressionType = returnExpression->Type();
                    const bool isConstantExpression = returnExpression->IsConstantExpression();
                    auto value = std::move(*returnExpression).Value();
                    returnExpression = std::make_unique<XValue>(expressionType, std::move(value), isConstantExpression);
               }
          }

          RegisterPriorityInfo info{.regClass = RegisterClass::AddressTemporary};
          auto resultAddress =
               std::unique_ptr<SingleAssignRegisterNode, IRDeleter>{new (allocator) SingleAssignRegisterNode(
                    function->GetNextRegisterIndex(), info, abi::ABI::Current().PointerSize() * typeSystem::CharWidth,
                    abi::ABI::Current().PointerSize(), node.Source())};
          auto* resultAddressPointer = resultAddress.get();
          this->_built.push_back(std::unique_ptr<SSALoadNode, IRDeleter>{
               new (allocator) SSALoadNode(std::move(resultAddress), function->returnBuffer,
                                           detail::AccessFor(PointerTo(function->returnType)), node.Source())});
          InitialiseClassFromExpression(function->returnType, resultAddressPointer, std::move(returnExpression),
                                        node.Source(), false);
          EmitFunctionScopeDestruction(*function, node.Source());
          this->_built.push_back(
               std::unique_ptr<SSAReturnNode, IRDeleter>{new (allocator) SSAReturnNode(nullptr, node.Source())});
          return;
     }

     auto converted = ConvertTo(std::move(returnExpression), function->returnType);
     if (converted == nullptr) return;

     const auto* resultReg = LowerExpressionLoaded(std::move(converted), this->_built);
     EmitFunctionScopeDestruction(*function, node.Source());
     this->_built.push_back(
          std::unique_ptr<SSAReturnNode, IRDeleter>{new (allocator) SSAReturnNode(resultReg, node.Source())});
}

std::vector<std::string> ecpps::ir::IR::NamespacePathFromContext(void) const
{
     std::vector<std::string> path{};
     for (const auto& context : this->GetContext().contextSequence)
     {
          if (auto* const namespaceContext = dynamic_cast<NamespaceContext*>(context.get());
              namespaceContext != nullptr)
          {
               auto* vScope = &namespaceContext->GetScope();

               auto* vNamespaceScope = dynamic_cast<NamespaceScope*>(vScope);
               runtime_assert(vNamespaceScope != nullptr, "Expected a namespace scope in a namespace context");
               if (vNamespaceScope->Name().has_value() || vNamespaceScope->parentScope != nullptr)
                    path.push_back(vNamespaceScope->Name().value_or("<anonymous namespace>"));
          }
     }
     return path;
}

void ecpps::ir::IR::ParseNamespace(const ast::NamespaceNode& node)
{
     std::string namespaceName;
     if (node.Name() != nullptr)
     {
          namespaceName = node.Name()->ToString(0);
     }

     auto& parentScope = this->GetContext().contextSequence.back()->GetScope();
     auto* parentNamespace = dynamic_cast<NamespaceScope*>(&parentScope);
     runtime_assert(parentNamespace != nullptr, "Parent scope for namespace was not a namespace");
     if (parentNamespace != nullptr && !namespaceName.empty() &&
         CheckNamespaceVariableConflict(*parentNamespace, namespaceName, "namespace", node.Source()))
          return;

     NamespaceScope* namespacePointer{};
     if (namespaceName.empty())
     {
          auto namespaceUnique = std::make_unique<NamespaceScope>();
          namespacePointer = namespaceUnique.get();
          namespacePointer->parentScope = parentNamespace;
          parentNamespace->subNamespaces.push_back(std::move(namespaceUnique));
     }
     else
     {
          for (const auto& existingNs : parentNamespace->subNamespaces)
          {
               if (existingNs->Name() == namespaceName)
               {
                    namespacePointer = existingNs.get();
                    break;
               }
          }
          if (namespacePointer == nullptr)
          {
               auto namespaceUnique = std::make_unique<NamespaceScope>(namespaceName);
               namespacePointer = namespaceUnique.get();
               namespacePointer->parentScope = parentNamespace;
               parentNamespace->subNamespaces.push_back(std::move(namespaceUnique));
          }
     }

     this->GetContext().contextSequence.push_back(std::make_unique<NamespaceContext>(namespacePointer));

     for (const auto& decl : node.Declarations())
     {
          if (decl != nullptr) ParseNode(decl);
     }
     this->GetContext().contextSequence.pop_back();
}

void ecpps::ir::IR::ParseLinkageSpecification(const ast::LinkageSpecificationNode& node)
{
     const auto languageLinkage = LanguageLinkageAdapter::FromSpelling(node.Language().View());
     if (!languageLinkage.has_value())
     {
          DiagnosticSink::Report(this->GetContext(), diagnostics::DiagnosticsBuilder<diagnostics::SyntaxError>{}.Build(
                                                          "Invalid language linkage specification", node.Source()));
          return;
     }

     if (this->GetContext().contextSequence.empty() ||
         dynamic_cast<NamespaceScope*>(&this->GetContext().contextSequence.back()->GetScope()) == nullptr)
     {
          DiagnosticSink::Report(this->GetContext(),
                                 diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                                      "A linkage specification must appear at namespace scope", node.Source()));
          return;
     }

     const auto previousLanguageLinkage = std::exchange(this->_languageLinkage, *languageLinkage);
     for (const auto& declaration : node.Declarations())
          if (declaration != nullptr) ParseNode(declaration);
     this->_languageLinkage = previousLanguageLinkage;
}
