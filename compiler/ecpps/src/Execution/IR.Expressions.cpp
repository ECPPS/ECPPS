#include "Execution/IR.h"
#include <TypeSystem/TypeBase.h>
#include <cstdint>
#include <format>
#include <memory>
#include <ranges>
#include <string>
#include <utility>
#include <variant>
#include <vector>
#include "Execution/Constexpr.h"
#include "Execution/Context.h"
#include "Execution/Diagnostics.h"
#include "Execution/Expressions.h"
#include "Execution/HighLevel.h"
#include "Execution/NodeBase.h"
#include "Execution/Operations.h"
#include "Parsing/AST.h"
#include "Parsing/ASTs/General.h"
#include "Parsing/ASTs/Type.h"
#include "RuntimeAssert.h"
#include "Shared/BumpAllocator.h"
#include "TypeSystem/ArithmeticTypes.h"
#include "TypeSystem/ClassInfo.h"
#include "TypeSystem/ClassType.h"
#include "TypeSystem/CompoundTypes.h"

#include "Execution/IR.Internal.h"

namespace
{
     [[nodiscard]] ecpps::ir::NamespaceVariable* FindQualifiedNamespaceVariable(ecpps::ir::Context& context,
                                                                                const ecpps::ast::QualifiedIdNode& name)
     {
          const auto& path = name.Path();
          if (path.empty()) return nullptr;

          const bool isGlobalQualified =
               dynamic_cast<const ecpps::ast::GlobalScopeNode*>(path.front().get()) != nullptr;
          const auto qualifierStart = static_cast<std::size_t>(isGlobalQualified);
          ecpps::ir::NamespaceScope* currentNamespace{};
          if (isGlobalQualified) currentNamespace = dynamic_cast<ecpps::ir::NamespaceScope*>(context.globalScope.get());
          else
               for (const auto& scopeContext : context.contextSequence | std::views::reverse)
                    if (auto* namespaceScope = dynamic_cast<ecpps::ir::NamespaceScope*>(&scopeContext->GetScope());
                        namespaceScope != nullptr)
                    {
                         currentNamespace = namespaceScope;
                         break;
                    }

          if (currentNamespace == nullptr || path.size() <= qualifierStart) return nullptr;

          for (const auto& qualifier :
               path | std::views::drop(qualifierStart) | std::views::take(path.size() - qualifierStart - 1uz))
          {
               const auto* identifier = dynamic_cast<const ecpps::ast::IdentifierNode*>(qualifier.get());
               if (identifier == nullptr) return nullptr;
               const auto nested = std::ranges::find_if(currentNamespace->subNamespaces,
                                                        [identifier](const auto& candidate)
                                                        {
                                                             return candidate->Name() == identifier->Value().View();
                                                        });
               if (nested == currentNamespace->subNamespaces.end()) return nullptr;
               currentNamespace = nested->get();
          }

          const auto* identifier = dynamic_cast<const ecpps::ast::IdentifierNode*>(path.back().get());
          if (identifier == nullptr) return nullptr;
          const auto variable = currentNamespace->variables.find(std::string{identifier->Value().View()});
          return variable == currentNamespace->variables.end() ? nullptr : variable->second.get();
     }
} // namespace

bool ecpps::ir::IR::NamespaceVariableHasId::operator()(
     const std::pair<const std::string, std::shared_ptr<NamespaceVariable>>& entry) const noexcept
{
     return entry.second != nullptr && entry.second->id == this->id;
}

ecpps::ir::NamespaceVariable* ecpps::ir::IR::NamespaceVariableFromContext::operator()(
     const ContextPointer& scopeContext) const
{
     runtime_assert(this->ir != nullptr, "IR ctx was null");
     auto* namespaceScope = dynamic_cast<NamespaceScope*>(&scopeContext->GetScope());
     return namespaceScope == nullptr ? nullptr : this->ir->FindNamespaceVariableInScope(*namespaceScope, this->id);
}

bool ecpps::ir::IR::NamespaceVariableWasFound::operator()(NamespaceVariable* variable) const noexcept
{
     return variable != nullptr;
}

ecpps::ir::NamespaceVariable* ecpps::ir::IR::FindNamespaceVariableInScope(NamespaceScope& scope, VariableId id)
{
     const auto variable = std::ranges::find_if(scope.variables, NamespaceVariableHasId{id});
     if (variable != scope.variables.end()) return variable->second.get();

     const auto blockExternVariable = std::ranges::find_if(scope.blockExternVariables, NamespaceVariableHasId{id});
     return blockExternVariable == scope.blockExternVariables.end() ? nullptr : blockExternVariable->second.get();
}

ecpps::ir::NamespaceVariable* ecpps::ir::IR::FindNamespaceVariableById(VariableId id)
{
     const auto namespaceVariables = this->GetContext().contextSequence | std::views::reverse |
                                     std::views::transform(NamespaceVariableFromContext{.ir = this, .id = id});
     const auto variable = std::ranges::find_if(namespaceVariables, NamespaceVariableWasFound{});
     return variable == namespaceVariables.end() ? nullptr : *variable;
}

ecpps::Expression ecpps::ir::IR::ParseStringLiteral(const ast::StringLiteralNode& expression) const
{
     const auto length = expression.Value().length();
     const auto* elementType = GetTypeContext().Get(TypeRequest{
          .kind = TypeKind::Fundamental,
          .qualifiers = typeSystem::Qualifiers::Const,
          .data = StandardSignedIntegerRequest{.isCharWithoutSign = true},
     });
     std::vector<std::uint32_t> values{};
     values.reserve(length + 1);
     for (const auto character : expression.Value()) values.emplace_back(character);
     values.emplace_back(0u);

     TypeRequest arrayRequest{};
     arrayRequest.kind = TypeKind::Compound;
     arrayRequest.data = BoundedArrayRequest{.elementType = elementType, .size = length + 1};

     const auto* arrayType = GetTypeContext().Get(arrayRequest);

     auto node = std::unique_ptr<IntegerArrayNode, IRDeleter>(new (*this->GetContext().nodeAllocator) IntegerArrayNode(
          std::move(values), elementType->CastTo<typeSystem::IntegralType>(), expression.Source()));
     return std::make_unique<PRValue>(arrayType, std::move(node), true);
}

ecpps::Expression ecpps::ir::IR::ParseSizeofExpression(const ast::SizeOfNode& expression)
{
     if (expression.CanBeTypeId())
     {
          auto typeRequest = TypeASTToRequest(expression.Value());
          if (typeRequest.kind != TypeKind::Error)
          {
               const auto* type = GetTypeContext().Get(typeRequest);
               if (type == nullptr)
               {
                    DiagnosticSink::Report(
                         this->GetContext(),
                         diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                              std::format("Unknown type `{}` in sizeof expression", expression.Value()->ToString(0)),
                              expression.Value()->Source()));
                    return nullptr;
               }

               const auto size = RequireComplete(type, expression.Source(), "a sizeof expression") ? type->Size() : 1;

               TypeRequest sizeTypeRequest{};
               sizeTypeRequest.kind = TypeKind::Fundamental;
               sizeTypeRequest.data = PlatformIntegerRequest{.kind = PlatformIntegerKind::Size};
               const auto* sizeType = GetTypeContext().Get(sizeTypeRequest);
               auto node = std::unique_ptr<IntegralNode, IRDeleter>(new (*this->GetContext().nodeAllocator)
                                                                         IntegralNode(size, expression.Source()));
               return std::make_unique<PRValue>(sizeType, std::move(node), true);
          }
     }
     Expression operand{};
     const auto previousUseKind = std::exchange(this->_namespaceVariableUseKind, NamespaceVariableUseKind::Unevaluated);
     if (auto* basicTypeNode = dynamic_cast<ast::BasicType*>(expression.Value().get()); basicTypeNode != nullptr)
     {
          const auto& identifierName = basicTypeNode->ToString(0);
          ast::IdentifierNode identifierNode{basicTypeNode->Value().Pool().Intern(identifierName),
                                             basicTypeNode->Source()};
          operand = ParseIdExpression(identifierNode);
     }
     else
     {
          operand = ParseExpression(expression.Value());
     }
     this->_namespaceVariableUseKind = previousUseKind;

     if (operand == nullptr) return nullptr;

     const auto& operandType = operand->Type();
     if (operandType == nullptr)
     {
          DiagnosticSink::Report(
               this->GetContext(),
               diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                    "Cannot determine the type of the operand in a sizeof expression", expression.Value()->Source()));
          return nullptr;
     }
     const auto size =
          RequireComplete(operandType, expression.Source(), "a sizeof expression") ? operandType->Size() : 1;
     TypeRequest sizeTypeRequest{};
     sizeTypeRequest.kind = TypeKind::Fundamental;
     sizeTypeRequest.data = PlatformIntegerRequest{.kind = PlatformIntegerKind::Size};
     const auto* sizeType = GetTypeContext().Get(sizeTypeRequest);
     auto node = std::unique_ptr<IntegralNode, IRDeleter>{new (*this->GetContext().nodeAllocator)
                                                               IntegralNode(size, expression.Value()->Source())};
     return std::make_unique<PRValue>(sizeType, std::move(node), true);
}

ecpps::Expression ecpps::ir::IR::ParseAlignofExpression(const ast::AlignOfNode& expression)
{
     if (expression.CanBeTypeId())
     {
          auto typeRequest = TypeASTToRequest(expression.Value());
          if (typeRequest.kind != TypeKind::Error)
          {
               const auto* type = GetTypeContext().Get(typeRequest);
               if (type == nullptr)
               {
                    DiagnosticSink::Report(
                         this->GetContext(),
                         diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                              std::format("Unknown type `{}` in alignof expression", expression.Value()->ToString(0)),
                              expression.Value()->Source()));
                    return nullptr;
               }
               if (!RequireComplete(type, expression.Source(), "an alignof expression")) return nullptr;
               const auto size = type->Alignment();

               TypeRequest sizeTypeRequest{};
               sizeTypeRequest.kind = TypeKind::Fundamental;
               sizeTypeRequest.data = PlatformIntegerRequest{.kind = PlatformIntegerKind::Size};
               const auto* sizeType = GetTypeContext().Get(sizeTypeRequest);
               auto node = std::unique_ptr<IntegralNode, IRDeleter>(new (*this->GetContext().nodeAllocator)
                                                                         IntegralNode(size, expression.Source()));
               return std::make_unique<PRValue>(sizeType, std::move(node), true);
          }
     }
     Expression operand{};
     const auto previousUseKind = std::exchange(this->_namespaceVariableUseKind, NamespaceVariableUseKind::Unevaluated);
     if (auto* basicTypeNode = dynamic_cast<ast::BasicType*>(expression.Value().get()); basicTypeNode != nullptr)
     {
          const auto& identifierName = basicTypeNode->ToString(0);
          ast::IdentifierNode identifierNode{basicTypeNode->Value().Pool().Intern(identifierName),
                                             basicTypeNode->Source()};
          operand = ParseIdExpression(identifierNode);
     }
     else
     {
          operand = ParseExpression(expression.Value());
     }
     this->_namespaceVariableUseKind = previousUseKind;

     if (operand == nullptr) return nullptr;

     const auto& operandType = operand->Type();
     if (operandType == nullptr)
     {
          DiagnosticSink::Report(
               this->GetContext(),
               diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                    "Cannot determine the type of the operand in an alignof expression", expression.Value()->Source()));
          return nullptr;
     }
     const auto size = operandType->Alignment();
     TypeRequest sizeTypeRequest{};
     sizeTypeRequest.kind = TypeKind::Fundamental;
     sizeTypeRequest.data = PlatformIntegerRequest{.kind = PlatformIntegerKind::Size};
     const auto* sizeType = GetTypeContext().Get(sizeTypeRequest);
     auto node = std::unique_ptr<IntegralNode, IRDeleter>{new (*this->GetContext().nodeAllocator)
                                                               IntegralNode(size, expression.Value()->Source())};
     return std::make_unique<PRValue>(sizeType, std::move(node), true);
}

ecpps::Expression ecpps::ir::IR::ParseCastExpression(const ast::CastNode& expression)
{
     if (expression.Type() == nullptr) return nullptr;
     const auto* target = ParseType(expression.Type());
     if (target == nullptr) return nullptr;
     auto operand = ParseExpression(expression.Operand());
     if (operand == nullptr) return nullptr;

     const auto& source = expression.Source();
     std::string_view name;
     CastAttempt attempt = std::unexpected(CastFailure::Invalid);
     switch (expression.Category())
     {
     case ast::CastNode::CastType::StaticCast:
          name = "static_cast";
          attempt = TryStaticCast(operand, target, source);
          break;
     case ast::CastNode::CastType::DynamicCast:
          name = "dynamic_cast";
          attempt = TryDynamicCast(operand, target, source);
          break;
     case ast::CastNode::CastType::ConstCast:
          name = "const_cast";
          attempt = TryConstCast(operand, target, source);
          break;
     case ast::CastNode::CastType::ReinterpretCast:
          name = "reinterpret_cast";
          attempt = TryReinterpretCast(operand, target, source);
          break;
     }
     if (attempt) return std::move(*attempt);
     if (attempt.error() == CastFailure::CastsAwayQualifiers)
     {
          const auto* sourceType = operand->Type()->CastTo<typeSystem::QualifiedType>();
          const auto* targetReference = target->CastTo<typeSystem::ReferenceType>();
          const auto* targetType = targetReference->BaseType()->CastTo<typeSystem::QualifiedType>();
          std::string removedQualifiers{};
          if (sourceType->IsConst() && (targetType == nullptr || !targetType->IsConst())) removedQualifiers = "const";
          if (sourceType->IsVolatile() && (targetType == nullptr || !targetType->IsVolatile()))
               removedQualifiers += removedQualifiers.empty() ? "volatile" : " and volatile";
          const auto* valueCategory = operand->IsLValue() ? "lvalue" : operand->IsXValue() ? "xvalue" : "prvalue";
          const auto* referenceCategory =
               targetReference->GetKind() == typeSystem::ReferenceType::Kind::LValue ? "lvalue" : "rvalue";
          auto diagnostic = diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
               std::format("{} from '{}' to '{}' cannot bind source {} to target {} reference: this would discard {} "
                           "qualification",
                           name, operand->Type()->Name(), target->Name(), valueCategory, referenceCategory,
                           removedQualifiers),
               source);
          diagnostic->SubDiagnostics().push_back(std::make_unique<diagnostics::Information>(
               "cast-expression", std::format("{} to a {} reference", expression.ToString(0), referenceCategory),
               source));
          DiagnosticSink::Report(this->GetContext(), std::move(diagnostic));
          return nullptr;
     }

     DiagnosticSink::Report<diagnostics::TypeError>(
          this->GetContext(),
          std::format("{} from '{}' to '{}' is {}", name, operand->Type()->Name(), target->Name(),
                      attempt.error() == CastFailure::Unsupported ? "not supported" : "invalid"),
          source);
     return nullptr;
}

ecpps::Expression ecpps::ir::IR::ParseNullptrLiteral(const ast::NullptrNode& expression)
{
     TypeRequest nullptrRequest{
          .kind = TypeKind::Fundamental,
          .data = NullptrRequest{},
     };
     const auto* nullptrType = GetTypeContext().Get(nullptrRequest);
     return std::make_unique<PRValue>(nullptrType,
                                      std::unique_ptr<high::NullptrNode, IRDeleter>{new (
                                           *this->GetContext().nodeAllocator) high::NullptrNode(expression.Source())},
                                      true);
}

ecpps::ir::IR::CastAttempt ecpps::ir::IR::TryStaticCast(ecpps::Expression& operand,
                                                        typeSystem::NonowningTypePointer target,
                                                        const Location& source) const
{
     if (operand == nullptr || target == nullptr) return std::unexpected(CastFailure::Invalid);

     if (IsReference(target))
     {
          const auto* toReference = target->CastTo<typeSystem::ReferenceType>();
          const auto* referencee = toReference->BaseType();
          const auto* targetQualified = referencee->CastTo<typeSystem::QualifiedType>();
          const auto* sourceQualified = operand->Type()->CastTo<typeSystem::QualifiedType>();
          const bool castsAwayQualifiers = (sourceQualified != nullptr && sourceQualified->IsConst() &&
                                            (targetQualified == nullptr || !targetQualified->IsConst())) ||
                                           (sourceQualified != nullptr && sourceQualified->IsVolatile() &&
                                            (targetQualified == nullptr || !targetQualified->IsVolatile()));

          const bool isReferenceRelated = typeSystem::IsReferenceRelated(referencee, operand->Type());
          if (isReferenceRelated && castsAwayQualifiers) return std::unexpected(CastFailure::CastsAwayQualifiers);
          if (isReferenceRelated)
          {
               if (!typeSystem::IsReferenceCompatible(referencee, operand->Type()))
                    return std::unexpected(CastFailure::Invalid);
               const auto wasConstexpr = operand->IsConstantExpression();
               if (toReference->GetKind() == typeSystem::ReferenceType::Kind::LValue && operand->IsLValue())
                    return std::make_unique<LValue>(referencee, std::move(*operand).Value(), wasConstexpr);
               if (toReference->GetKind() == typeSystem::ReferenceType::Kind::RValue)
                    return std::make_unique<XValue>(referencee, std::move(*operand).Value(), wasConstexpr);
               return std::unexpected(CastFailure::Invalid);
          }
     }

     const auto* toPointer = target->CastTo<typeSystem::PointerType>();
     const auto* fromPointer = operand->Type()->CastTo<typeSystem::PointerType>();

     if (toPointer != nullptr && fromPointer != nullptr)
     {
          const auto* to = toPointer->BaseType();
          const auto* from = fromPointer->BaseType();
          if ((to->CastTo<typeSystem::VoidType>() != nullptr && IsObject(from)) ||
              (from->CastTo<typeSystem::VoidType>() != nullptr && IsObject(to)))
          {
               while (const auto* array = from->CastTo<typeSystem::ArrayType>()) from = array->ElementType();
               while (const auto* array = to->CastTo<typeSystem::ArrayType>()) to = array->ElementType();
               const auto* fromQualified = from->CastTo<typeSystem::QualifiedType>();
               const auto* toQualified = to->CastTo<typeSystem::QualifiedType>();
               if (fromQualified != nullptr &&
                   ((fromQualified->IsConst() && (toQualified == nullptr || !toQualified->IsConst())) ||
                    (fromQualified->IsVolatile() && (toQualified == nullptr || !toQualified->IsVolatile()))))
                    return std::unexpected(CastFailure::Invalid);
          }
          else if (!toPointer->CompareTo(fromPointer).IsValid())
               return std::unexpected(CastFailure::Invalid);

          const auto wasConstexpr = operand->IsConstantExpression();
          return std::make_unique<PRValue>(target,
                                           std::unique_ptr<high::PointerConversionNode, IRDeleter>(
                                                new (*this->GetContext().nodeAllocator)
                                                     high::PointerConversionNode(std::move(operand), target, source)),
                                           wasConstexpr);
     }
     if (IsBoolean(target)) return ConvertTo(std::move(operand), target, true);
     const auto* integer = target->CastTo<typeSystem::IntegralType>();
     if (integer == nullptr || operand->Type()->CastTo<typeSystem::IntegralType>() == nullptr)
          return std::unexpected(CastFailure::Unsupported);
     if (integer->IsConst() || integer->IsVolatile())
     {
          auto request = ResolvedTypeToRequest(integer, false, false);
          request.qualifiers = typeSystem::Qualifiers::None;
          integer = GetTypeContext().Get(request)->CastTo<typeSystem::IntegralType>();
     }
     return ConvertIntegral(std::move(operand), integer);
}

ecpps::ir::IR::CastAttempt ecpps::ir::IR::TryDynamicCast([[maybe_unused]] ecpps::Expression& operand,
                                                         [[maybe_unused]] typeSystem::NonowningTypePointer target,
                                                         [[maybe_unused]] const Location& source) const
{
     return std::unexpected(CastFailure::Unsupported);
}

ecpps::ir::IR::CastAttempt ecpps::ir::IR::TryConstCast(ecpps::Expression& operand,
                                                       typeSystem::NonowningTypePointer target,
                                                       const Location& source) const
{
     if (operand == nullptr || target == nullptr) return std::unexpected(CastFailure::Invalid);

     const auto* from = operand->Type();
     const auto wasConstexpr = operand->IsConstantExpression();
     if (const auto* reference = target->CastTo<typeSystem::ReferenceType>())
     {
          const auto* to = reference->BaseType();
          if ((!IsObject(to) && !IsArray(to)) || !typeSystem::IsSimilar(from, to))
               return std::unexpected(CastFailure::Invalid);
          if (reference->GetKind() == typeSystem::ReferenceType::Kind::LValue)
          {
               if (!operand->IsLValue()) return std::unexpected(CastFailure::Invalid);
               return std::make_unique<LValue>(to, std::move(*operand).Value(), wasConstexpr);
          }
          if (!operand->IsGLValue() && !IsClass(from)) return std::unexpected(CastFailure::Invalid);
          return std::make_unique<XValue>(to, std::move(*operand).Value(), wasConstexpr);
     }

     const auto* pointer = target->CastTo<typeSystem::PointerType>();
     if (pointer == nullptr)
     {
          if (!typeSystem::IsSimilar(from, target)) return std::unexpected(CastFailure::Invalid);
          if (operand->IsGLValue())
               operand = std::make_unique<PRValue>(from, std::move(*operand).Value(), wasConstexpr);
          return std::make_unique<PRValue>(target, std::move(*operand).Value(), wasConstexpr);
     }
     if (pointer->BaseType()->CastTo<typeSystem::FunctionType>() != nullptr)
          return std::unexpected(CastFailure::Invalid);

     if (const auto* array = from->CastTo<typeSystem::ArrayType>()) from = this->PointerTo(array->ElementType());

     const bool isNullptr = from->CastTo<typeSystem::NullptrType>() != nullptr;
     if (!isNullptr && !typeSystem::IsSimilar(from, target)) return std::unexpected(CastFailure::Invalid);

     if (IsArray(operand->Type())) operand = this->ConvertTo(std::move(operand), from);

     return std::make_unique<PRValue>(target,
                                      std::unique_ptr<high::PointerConversionNode, IRDeleter>(
                                           new (*this->GetContext().nodeAllocator)
                                                high::PointerConversionNode(std::move(operand), target, source)),
                                      wasConstexpr);
}

ecpps::ir::IR::CastAttempt ecpps::ir::IR::TryReinterpretCast([[maybe_unused]] ecpps::Expression& operand,
                                                             [[maybe_unused]] typeSystem::NonowningTypePointer target,
                                                             [[maybe_unused]] const Location& source) const
{
     return std::unexpected(CastFailure::Unsupported);
}

ecpps::Expression ecpps::ir::IR::ParseThisExpression(const Location& source)
{
     if (!this->_objectInitialisationStack.empty())
     {
          const auto* objectType = this->_objectInitialisationStack.back().type;
          return std::make_unique<PRValue>(this->PointerTo(objectType),
                                           std::unique_ptr<high::ThisExpressionNode, IRDeleter>{new (
                                                *this->GetContext().nodeAllocator) high::ThisExpressionNode(source)},
                                           false);
     }

     for (const auto& context : this->GetContext().contextSequence | std::views::reverse)
     {
          const auto* function = dynamic_cast<const FunctionContext*>(context.get());
          if (function == nullptr || function->thisType == nullptr) continue;
          return std::make_unique<PRValue>(function->thisType,
                                           std::unique_ptr<high::ThisExpressionNode, IRDeleter>{new (
                                                *this->GetContext().nodeAllocator) high::ThisExpressionNode(source)},
                                           false);
     }

     DiagnosticSink::Report(
          this->GetContext(),
          diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
               "'this' is only available in a non-static member function or member initialiser", source));
     return nullptr;
}

void ecpps::ir::IR::RecordNamespaceVariableUse(NamespaceVariable& variable, const Location& source)
{
     const bool isReference = variable.type->CastTo<typeSystem::ReferenceType>() != nullptr;
     auto requirement = NamespaceVariableDefinitionRequirement::PendingInitialisation;
     switch (this->_namespaceVariableUseKind)
     {
     case NamespaceVariableUseKind::Address:
     case NamespaceVariableUseKind::ReferenceBinding:
          if (!isReference) requirement = NamespaceVariableDefinitionRequirement::Required;
          break;
     case NamespaceVariableUseKind::DiscardedValue:
          if (!isReference) requirement = NamespaceVariableDefinitionRequirement::NotRequired;
          break;
     case NamespaceVariableUseKind::Unevaluated:
          requirement = NamespaceVariableDefinitionRequirement::NotRequired;
          break;
     case NamespaceVariableUseKind::PotentiallyEvaluated:
          if (!isReference)
          {
               const auto* qualifiedType = variable.type->CastTo<typeSystem::QualifiedType>();
               const bool canBeConstantValueRead = qualifiedType != nullptr && qualifiedType->IsConst() &&
                                                   !qualifiedType->IsVolatile() &&
                                                   variable.type->CastTo<typeSystem::IntegralType>() != nullptr;
               if (!canBeConstantValueRead) requirement = NamespaceVariableDefinitionRequirement::Required;
          }
          break;
     }
     variable.uses.push_back(
          {.source = source, .kind = this->_namespaceVariableUseKind, .definitionRequirement = requirement});
}

ecpps::Expression ecpps::ir::IR::ParseIdExpression(const ast::IdentifierNode& expression)
{
     const std::string name{expression.Value().View()};

     if (name == "this") return this->ParseThisExpression(expression.Source());

     const auto lookupLocal = [&] -> Expression
     {
          bool isInnermostContext = true;
          for (const auto& context : this->GetContext().contextSequence | std::views::reverse)
          {
               if (!isInnermostContext && !this->_objectInitialisationStack.empty() &&
                   this->_objectInitialisationStack.back().allowLocalLookup)
                    break;
               isInnermostContext = false;
               const auto* functionScope = dynamic_cast<const FunctionScope*>(&context->GetScope());
               if (functionScope == nullptr) continue;
               for (const auto& local : functionScope->Locals() | std::views::reverse)
               {
                    if (!std::holds_alternative<Variable>(local.local)) continue;
                    const auto& variable = std::get<Variable>(local.local);
                    if (variable.Name().value_or("__unknown_local") != name) continue;
                    if (const auto* referenceType = variable.type->CastTo<typeSystem::ReferenceType>())
                    {
                         auto referenceStorage = std::make_unique<LValue>(
                              PointerTo(referenceType->BaseType()),
                              std::unique_ptr<ReferenceNode, IRDeleter>{
                                   new (*this->GetContext().nodeAllocator) ReferenceNode(
                                        variable.Name().value_or("__unknown_local"), expression.Source())},
                              false);
                         return std::make_unique<LValue>(
                              referenceType->BaseType(),
                              std::unique_ptr<high::DereferenceNode, IRDeleter>{
                                   new (*this->GetContext().nodeAllocator)
                                        high::DereferenceNode(std::move(referenceStorage), expression.Source())},
                              false);
                    }
                    return std::make_unique<LValue>(
                         variable.type,
                         std::unique_ptr<ReferenceNode, IRDeleter>{
                              new (*this->GetContext().nodeAllocator)
                                   ReferenceNode(variable.Name().value_or("__unknown_local"), expression.Source())},
                         false);
               }
          }
          return nullptr;
     };

     if (!this->_objectInitialisationStack.empty() && this->_objectInitialisationStack.back().allowLocalLookup)
          if (auto local = lookupLocal(); local != nullptr) return local;

     if (!this->_objectInitialisationStack.empty())
     {
          const auto& active = this->_objectInitialisationStack.back();
          const auto* classType = active.type->CastTo<typeSystem::ClassType>();
          if (classType != nullptr)
               for (const auto& field : classType->Info().fields)
                    if (!field.name.empty() && field.name == name)
                    {
                         auto objectPointer = std::make_unique<PRValue>(
                              this->PointerTo(active.type),
                              std::unique_ptr<high::ThisExpressionNode, IRDeleter>{new (
                                   *this->GetContext().nodeAllocator) high::ThisExpressionNode(expression.Source())},
                              false);
                         return this->BuildMemberAccess(std::move(objectPointer), classType->Info(), field,
                                                        expression.Source());
                    }
     }
     for (const auto& context : this->GetContext().contextSequence | std::views::reverse)
     {
          const auto* function = dynamic_cast<const FunctionContext*>(context.get());
          if (function == nullptr) continue;
          const auto* functionScope = dynamic_cast<const FunctionScope*>(&context->GetScope());
          const auto* parentClassScope =
               functionScope != nullptr ? dynamic_cast<const ClassScope*>(functionScope->parentScope) : nullptr;
          if (function->thisType == nullptr &&
              (functionScope == nullptr || functionScope->isStatic ||
               (functionScope->memberClassInfo == nullptr && parentClassScope == nullptr)))
               continue;

          const auto* thisPointer =
               function->thisType != nullptr ? function->thisType->CastTo<typeSystem::PointerType>() : nullptr;
          const auto* classType =
               thisPointer != nullptr ? thisPointer->BaseType()->CastTo<typeSystem::ClassType>() : nullptr;
          const auto* parentClassInfo =
               parentClassScope != nullptr ? &GetTypeContext().Class(parentClassScope->id) : nullptr;
          const std::array<const typeSystem::ClassInfo*, 3> classInfos{
               functionScope != nullptr ? functionScope->memberClassInfo : nullptr,
               classType != nullptr ? &classType->Info() : nullptr,
               parentClassInfo,
          };
          for (const auto* classInfo : classInfos)
          {
               if (classInfo == nullptr) continue;
               for (const auto& field : classInfo->fields)
                    if (!field.name.empty() && field.name == name)
                    {
                         const auto* thisType =
                              function->thisType != nullptr
                                   ? function->thisType
                                   : PointerTo(GetTypeContext().Get(TypeRequest{
                                          .kind = TypeKind::Compound,
                                          .qualifiers =
                                               functionScope != nullptr && functionScope->memberClassInfo != nullptr
                                                    ? detail::QualifiersFrom(
                                                           functionScope->memberFunctionInfo.isConst,
                                                           functionScope->memberFunctionInfo.isVolatile)
                                                    : typeSystem::Qualifiers{},
                                          .data = ClassRequest{.id = classInfo->id},
                                     }));
                         auto objectPointer = std::make_unique<PRValue>(
                              thisType,
                              std::unique_ptr<high::ThisExpressionNode, IRDeleter>{new (
                                   *this->GetContext().nodeAllocator) high::ThisExpressionNode(expression.Source())},
                              false);
                         return this->BuildMemberAccess(std::move(objectPointer), *classInfo, field,
                                                        expression.Source());
                    }
          }
     }

     for (const auto& context : this->GetContext().contextSequence | std::views::reverse)
     {
          const auto* classContext = dynamic_cast<const ClassContext*>(context.get());
          if (classContext == nullptr) continue;
          const auto& classInfo = GetTypeContext().Class(classContext->classId);
          for (const auto& field : classInfo.fields)
               if (!field.name.empty() && field.name == name)
               {
                    const auto* objectType = GetTypeContext().Get(TypeRequest{
                         .kind = TypeKind::Compound,
                         .data = ClassRequest{.id = classInfo.id},
                    });
                    auto objectPointer = std::make_unique<PRValue>(
                         PointerTo(objectType),
                         std::unique_ptr<high::ThisExpressionNode, IRDeleter>{
                              new (*this->GetContext().nodeAllocator) high::ThisExpressionNode(expression.Source())},
                         false);
                    return this->BuildMemberAccess(std::move(objectPointer), classInfo, field, expression.Source());
               }
     }

     if (this->_objectInitialisationStack.empty())
          if (auto local = lookupLocal(); local != nullptr) return local;

     for (const auto& context : this->GetContext().contextSequence | std::views::reverse)
     {
          const auto& constants = context->GetScope().templateConstants;
          if (const auto it = constants.find(name); it != constants.end())
          {
               const auto& [type, value] = it->second;
               return std::make_unique<PRValue>(
                    type,
                    std::unique_ptr<IntegralNode, IRDeleter>{new (*this->GetContext().nodeAllocator)
                                                                  IntegralNode(value, expression.Source())},
                    true);
          }
     }

     for (const auto& context : this->GetContext().contextSequence | std::views::reverse)
          if (const auto* functionScope = dynamic_cast<const FunctionScope*>(&context->GetScope());
              functionScope != nullptr)
          {
               const auto declaration = std::ranges::find_if(functionScope->blockExternDeclarations,
                                                             [&name](const auto& candidate)
                                                             {
                                                                  return candidate.name == name;
                                                             });
               if (declaration == functionScope->blockExternDeclarations.end()) continue;
               auto* variable = this->FindNamespaceVariableById(declaration->variableId);
               if (variable != nullptr) RecordNamespaceVariableUse(*variable, expression.Source());
               if (this->_namespaceVariableUseKind == NamespaceVariableUseKind::Unevaluated &&
                   declaration->type != nullptr)
               {
                    const auto* variableType = declaration->type;
                    if (const auto* referenceType = variableType->CastTo<typeSystem::ReferenceType>();
                        referenceType != nullptr)
                         variableType = referenceType->BaseType();
                    return std::make_unique<LValue>(variableType, nullptr, false);
               }
               DiagnosticSink::Report(
                    this->GetContext(),
                    diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                         "Namespace-scope variable references are not supported yet", expression.Source()));
               return nullptr;
          }

     for (const auto& context : this->GetContext().contextSequence | std::views::reverse)
          if (const auto* namespaceScope = dynamic_cast<const NamespaceScope*>(&context->GetScope());
              namespaceScope != nullptr && namespaceScope->variables.contains(name))
          {
               auto* variable = namespaceScope->variables.at(name).get();
               RecordNamespaceVariableUse(*variable, expression.Source());
               if (this->_namespaceVariableUseKind == NamespaceVariableUseKind::Unevaluated)
               {
                    const auto* variableType = variable->type;
                    if (const auto* referenceType = variableType->CastTo<typeSystem::ReferenceType>();
                        referenceType != nullptr)
                         variableType = referenceType->BaseType();
                    return std::make_unique<LValue>(variableType, nullptr, false);
               }
               DiagnosticSink::Report(
                    this->GetContext(),
                    diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                         "Namespace-scope variable references are not supported yet", expression.Source()));
               return nullptr;
          }

     if (auto function = ParseFunctionAddress(expression); function != nullptr) return function;

     std::string errorMessage = "Unresolved identifier " + name;

     auto mainError = std::make_unique<diagnostics::UnresolvedSymbolError>(name, errorMessage, expression.Source());

     auto similarNames = detail::CollectSimilarIdentifierNames(name, this->GetContext().contextSequence);
     if (!similarNames.empty())
     {
          auto didYouMeanNote =
               std::make_unique<diagnostics::Information>("note", "Did you mean:", expression.Source());

          for (const auto& [similarName, distance] : similarNames)
          {
               didYouMeanNote->SubDiagnostics().push_back(
                    std::make_unique<diagnostics::Information>("", "    " + similarName, expression.Source()));
          }

          mainError->SubDiagnostics().push_back(std::move(didYouMeanNote));
     }

     DiagnosticSink::Report(this->GetContext(), std::move(mainError));

     return nullptr;
}

ecpps::Expression ecpps::ir::IR::ParseExpression(const ast::NodePointer& expression)
{
     if (expression == nullptr) return nullptr;

     if (const auto* boolean = dynamic_cast<const ast::BooleanLiteralNode*>(expression.get()))
     {
          const auto* type = GetTypeContext().Get(TypeRequest{.kind = TypeKind::Fundamental, .data = BooleanRequest{}});
          return std::make_unique<PRValue>(
               type,
               std::unique_ptr<IntegralNode, IRDeleter>{new (*this->GetContext().nodeAllocator)
                                                             IntegralNode(boolean->Value(), boolean->Source())},
               true);
     }

     if (auto* const integerLiteral = dynamic_cast<ast::IntegerLiteralNode*>(expression.get());
         integerLiteral != nullptr)
          return std::make_unique<PRValue>(typeSystem::g_int.get(),
                                           std::unique_ptr<ir::IntegralNode, IRDeleter>{
                                                new (*this->GetContext().nodeAllocator)
                                                     ir::IntegralNode(integerLiteral->Value(), expression->Source())},
                                           true);

     if (auto* const characterLiteral = dynamic_cast<ast::CharacterLiteralNode*>(expression.get());
         characterLiteral != nullptr)
          return std::make_unique<PRValue>(
               typeSystem::g_char.get(),
               std::unique_ptr<ir::IntegralNode, IRDeleter>{new (*this->GetContext().nodeAllocator) ir::IntegralNode(
                    static_cast<std::uint64_t>(characterLiteral->Value()), expression->Source())},
               true);
     if (auto* const binaryExpression = dynamic_cast<ast::BinaryOperatorNode*>(expression.get());
         binaryExpression != nullptr)
          return this->ParseBinaryExpression(*binaryExpression);
     if (auto* const subscriptExpression = dynamic_cast<ast::SubscriptOperatorNode*>(expression.get());
         subscriptExpression != nullptr)
          return this->ParseSubscriptOperatorExpression(*subscriptExpression);
     if (auto* const unaryExpression = dynamic_cast<ast::UnaryOperatorNode*>(expression.get());
         unaryExpression != nullptr)
          return this->ParseUnaryExpression(*unaryExpression);
     if (auto* const functionCall = dynamic_cast<ast::CallOperatorNode*>(expression.get()); functionCall != nullptr)
          return this->ParseCallExpression(*functionCall);
     if (dynamic_cast<ast::ThisNode*>(expression.get()) != nullptr)
          return this->ParseThisExpression(expression->Source());
     if (auto* const identifier = dynamic_cast<ast::IdentifierNode*>(expression.get()); identifier != nullptr)
          return this->ParseIdExpression(*identifier);
     if (auto* const templateId = dynamic_cast<ast::SimpleTemplateIdNode*>(expression.get()); templateId != nullptr)
          return this->ParseFunctionAddress(*templateId);
     if (auto* const qualifiedId = dynamic_cast<ast::QualifiedIdNode*>(expression.get()); qualifiedId != nullptr)
     {
          if (auto* variable = FindQualifiedNamespaceVariable(this->GetContext(), *qualifiedId); variable != nullptr)
          {
               RecordNamespaceVariableUse(*variable, expression->Source());
               if (this->_namespaceVariableUseKind == NamespaceVariableUseKind::Unevaluated)
               {
                    const auto* variableType = variable->type;
                    if (const auto* referenceType = variableType->CastTo<typeSystem::ReferenceType>();
                        referenceType != nullptr)
                         variableType = referenceType->BaseType();
                    return std::make_unique<LValue>(variableType, nullptr, false);
               }
               DiagnosticSink::Report(
                    this->GetContext(),
                    diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                         "Namespace-scope variable references are not supported yet", expression->Source()));
               return nullptr;
          }
          if (auto function = this->ParseFunctionAddress(*qualifiedId); function != nullptr) return function;
     }
     if (auto* const stringLiteral = dynamic_cast<ast::StringLiteralNode*>(expression.get()); stringLiteral != nullptr)
          return this->ParseStringLiteral(*stringLiteral);
     if (auto* const sizeofNode = dynamic_cast<ast::SizeOfNode*>(expression.get()); sizeofNode != nullptr)
          return this->ParseSizeofExpression(*sizeofNode);
     if (auto* const alignofNode = dynamic_cast<ast::AlignOfNode*>(expression.get()); alignofNode != nullptr)
          return this->ParseAlignofExpression(*alignofNode);
     if (auto* const castNode = dynamic_cast<ast::CastNode*>(expression.get()); castNode != nullptr)
          return this->ParseCastExpression(*castNode);
     if (auto* const nullptrNode = dynamic_cast<ast::NullptrNode*>(expression.get()); nullptrNode != nullptr)
          return this->ParseNullptrLiteral(*nullptrNode);
     if (auto* const newNode = dynamic_cast<ast::NewExpressionNode*>(expression.get()); newNode != nullptr)
          return this->ParseNewExpression(*newNode);
     if (auto* const deleteNode = dynamic_cast<ast::DeleteExpressionNode*>(expression.get()); deleteNode != nullptr)
          return this->ParseDeleteExpression(*deleteNode);

     DiagnosticSink::Report(this->GetContext(),
                            diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                                 expression->ToString(0) + " cannot appear in this context.", expression->Source()));

     return nullptr;
}

ecpps::Expression ecpps::ir::IR::ParseExpression(const ast::NodePointer& expression,
                                                 typeSystem::NonowningTypePointer targetType)
{
     if (expression == nullptr) return nullptr;
     const auto diagnosticsBefore = DiagnosticSink::List(this->GetContext()).size();
     if (const auto* identifier = dynamic_cast<const ast::IdentifierNode*>(expression.get()))
     {
          if (auto function = ParseFunctionAddress(*identifier, targetType); function != nullptr) return function;
          if (DiagnosticSink::List(this->GetContext()).size() != diagnosticsBefore) return nullptr;
     }
     if (const auto* unary = dynamic_cast<const ast::UnaryOperatorNode*>(expression.get());
         unary != nullptr && unary->Value() == ast::Operator::Asterisk)
     {
          auto operand = ParseExpression(unary->Operand(), targetType);
          if (operand == nullptr) return nullptr;
          return ParseDereferenceExpression(std::move(operand), unary->Source());
     }
     if (const auto* unary = dynamic_cast<const ast::UnaryOperatorNode*>(expression.get());
         unary != nullptr && unary->Value() == ast::Operator::Ampersand)
     {
          Expression function{};
          if (const auto* identifier = dynamic_cast<const ast::IdentifierNode*>(unary->Operand().get()))
               function = ParseFunctionAddress(*identifier, targetType);
          else if (const auto* templateId = dynamic_cast<const ast::SimpleTemplateIdNode*>(unary->Operand().get()))
               function = ParseFunctionAddress(*templateId);
          else if (const auto* qualifiedId = dynamic_cast<const ast::QualifiedIdNode*>(unary->Operand().get()))
               function = ParseFunctionAddress(*qualifiedId);
          if (function != nullptr) return ParseAddressOfExpression(std::move(function), unary->Source());
          if (DiagnosticSink::List(this->GetContext()).size() != diagnosticsBefore) return nullptr;
     }
     return ParseExpression(expression);
}
