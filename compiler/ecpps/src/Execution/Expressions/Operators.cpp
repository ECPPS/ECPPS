#include <RuntimeAssert.h>
#include <TypeSystem/TypeBase.h>
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <format>
#include <limits>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <tuple>
#include <utility>
#include <variant>
#include <vector>
#include "Execution/ClassInheritance.h"
#include "Execution/Constexpr.h"
#include "Execution/Context.h"
#include "Execution/Diagnostics.h"
#include "Execution/Expressions.h"
#include "Execution/HighLevel.h"
#include "Execution/IR.h"
#include "Execution/NodeBase.h"
#include "Execution/Operations.h"
#include "Execution/OverloadDiagnostics.h"
#include "Parsing/AST.h"
#include "Parsing/ASTs/General.h"
#include "Shared/BumpAllocator.h"
#include "Shared/Diagnostics.h"
#include "Shared/Error.h"
#include "TypeSystem/ArithmeticTypes.h"
#include "TypeSystem/ClassInfo.h"
#include "TypeSystem/ClassType.h"
#include "TypeSystem/CompoundTypes.h"

#include "Execution/IR.Internal.h"

ecpps::Expression ecpps::ir::IR::ParseAdditiveExpression(ecpps::Expression left, ast::Operator operator_,
                                                         ecpps::Expression right, const Location& source) const
{
     runtime_assert(operator_ == ast::Operator::Plus || operator_ == ast::Operator::Minus, "Invalid additive operator");

     const auto* leftIntegral = left->Type()->CastTo<typeSystem::IntegralType>();
     const auto* rightIntegral = right->Type()->CastTo<typeSystem::IntegralType>();

     const auto* leftPointer = left->Type()->CastTo<typeSystem::PointerType>();
     const auto* rightPointer = right->Type()->CastTo<typeSystem::PointerType>();

     if ((leftPointer != nullptr && rightIntegral != nullptr) || (leftIntegral != nullptr && rightPointer != nullptr))
     {
          const bool isPlus = operator_ == ast::Operator::Plus;
          if (leftIntegral != nullptr)
          {
               if (!isPlus)
               {
                    DiagnosticSink::Report(
                         this->GetContext(),
                         diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                              std::format("Cannot subtract a pointer of type `{}` from an integer of type `{}`",
                                          rightPointer->RawName(), leftIntegral->RawName()),
                              source));
                    return nullptr;
               }

               std::swap(left, right);
               std::swap(leftIntegral, rightIntegral);
               std::swap(leftPointer, rightPointer);
          }

          const auto* pointee = leftPointer->BaseType();
          if (const auto* classType = pointee->CastTo<typeSystem::ClassType>(); classType && !classType->IsComplete())
               this->GetContext().CompleteTemplateClass(classType->Info().id);
          if (!pointee->IsComplete() || pointee->Size() == 0)
          {
               DiagnosticSink::Report(
                    this->GetContext(),
                    diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                         "Cannot perform pointer arithmetic on a pointer to a void or incomplete type", source));
               return nullptr;
          }
          const auto elementSize = pointee->Size();

          if (elementSize == 0)
          {
               DiagnosticSink::Report(
                    this->GetContext(),
                    diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                         "Cannot perform pointer arithmetic on a pointer to a void or incomplete type", source));
               return nullptr;
          }

          TypeRequest ptrDiffRequest{};
          ptrDiffRequest.kind = TypeKind::Fundamental;
          ptrDiffRequest.data = PlatformIntegerRequest{.kind = PlatformIntegerKind::PtrDiff};
          const auto* ptrDiffType = GetTypeContext().Get(ptrDiffRequest)->CastTo<typeSystem::IntegralType>();
          runtime_assert(ptrDiffType != nullptr, "ptrdiff_t must be an integral type");

          auto offset = std::move(right);
          const auto constant = offset->Value()->TryConstantEvaluate(EvaluationContext{.currentDepth = 0});
          const auto* offsetIntegral = offset->Type()->CastTo<typeSystem::IntegralType>();
          if (constant.has_value() && std::holds_alternative<std::uint64_t>(constant->variant))
          {
               const auto widened =
                    detail::ConvertConstant(std::get<std::uint64_t>(constant->variant), offsetIntegral, ptrDiffType);
               offset = std::make_unique<PRValue>(
                    ptrDiffType,
                    std::unique_ptr<IntegralNode, IRDeleter>{new (*this->GetContext().nodeAllocator)
                                                                  IntegralNode(widened * elementSize, source)},
                    true); // folded scale
          }
          else
          {
               if (offset->Type() != ptrDiffType)
               {
                    const auto innerSource = offset->Value()->Source();
                    const auto wasConstexpr = offset->IsConstantExpression();

                    offset = std::make_unique<PRValue>(ptrDiffType,
                                                       std::unique_ptr<high::ConvertNode, IRDeleter>{
                                                            new (*this->GetContext().nodeAllocator) high::ConvertNode(
                                                                 std::move(offset), ptrDiffType, innerSource)},
                                                       wasConstexpr);
               }

               if (elementSize != 1)
               {
                    auto scale = std::make_unique<PRValue>(
                         ptrDiffType,
                         std::unique_ptr<IntegralNode, IRDeleter>{new (*this->GetContext().nodeAllocator)
                                                                       IntegralNode(elementSize, source)},
                         true);
                    const auto wasConstexpr = offset->IsConstantExpression();
                    offset = std::make_unique<PRValue>(
                         ptrDiffType,
                         std::unique_ptr<high::MultiplicationNode, IRDeleter>{
                              new (*this->GetContext().nodeAllocator)
                                   high::MultiplicationNode(std::move(offset), std::move(scale), source)},
                         wasConstexpr);
               }
          }

          if (!isPlus)
          {
               return std::make_unique<PRValue>(leftPointer,
                                                std::unique_ptr<high::SubtractionNode, IRDeleter>{
                                                     new (*this->GetContext().nodeAllocator) high::SubtractionNode(
                                                          std::move(left), std::move(offset), source)},
                                                false);
          }

          return std::make_unique<PRValue>(leftPointer,
                                           std::unique_ptr<high::AdditionNode, IRDeleter>{
                                                new (*this->GetContext().nodeAllocator)
                                                     high::AdditionNode(std::move(left), std::move(offset), source)},
                                           false);
     }

     if (leftPointer != nullptr && rightPointer != nullptr)
     {
          if (operator_ != ast::Operator::Minus)
          {
               DiagnosticSink::Report(
                    this->GetContext(),
                    diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build("Cannot add two pointers", source));
               return nullptr;
          }

          if (leftPointer->BaseType() != rightPointer->BaseType())
          {
               DiagnosticSink::Report(this->GetContext(),
                                      diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                                           "Cannot subtract pointers to different types (" + left->Type()->Name() +
                                                " and " + right->Type()->Name() + ")",
                                           source));
               return nullptr;
          }

          const auto elementSize = leftPointer->BaseType()->Size();
          if (elementSize == 0)
          {
               DiagnosticSink::Report(this->GetContext(),
                                      diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                                           "Cannot subtract pointers to a void or incomplete type", source));
               return nullptr;
          }

          TypeRequest typeRequest{};
          typeRequest.kind = TypeKind::Fundamental;
          typeRequest.data = PlatformIntegerRequest{.kind = PlatformIntegerKind::PtrDiff};
          const auto* resultType = GetTypeContext().Get(typeRequest);

          Expression difference =
               std::make_unique<PRValue>(resultType,
                                         std::unique_ptr<high::SubtractionNode, IRDeleter>{
                                              new (*this->GetContext().nodeAllocator)
                                                   high::SubtractionNode(std::move(left), std::move(right), source)},
                                         false);
          if (elementSize == 1) return difference;

          auto divisor =
               std::make_unique<PRValue>(resultType,
                                         std::unique_ptr<IntegralNode, IRDeleter>{new (
                                              *this->GetContext().nodeAllocator) IntegralNode(elementSize, source)},
                                         true);
          return std::make_unique<PRValue>(
               resultType,
               std::unique_ptr<high::DivideNode, IRDeleter>{new (*this->GetContext().nodeAllocator) high::DivideNode(
                    std::move(difference), std::move(divisor), source)},
               false);
     }

     if (leftIntegral == nullptr || rightIntegral == nullptr)
     {
          // TODO: Classes
          DiagnosticSink::Report(this->GetContext(), diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                                                          "Cannot perform an additive-expression on " +
                                                               left->Type()->Name() + " and " + right->Type()->Name(),
                                                          left->Value()->Source()));

          return nullptr;
     }
     auto operands = UsualArithmeticConversions(std::move(left), std::move(right));
     if (!operands) return nullptr;

     if (operator_ == ast::Operator::Plus)
          return std::make_unique<PRValue>(operands->type,
                                           std::unique_ptr<high::AdditionNode, IRDeleter>{
                                                new (*this->GetContext().nodeAllocator) high::AdditionNode(
                                                     std::move(operands->left), std::move(operands->right), source)},
                                           false);

     return std::make_unique<PRValue>(operands->type,
                                      std::unique_ptr<high::SubtractionNode, IRDeleter>{
                                           new (*this->GetContext().nodeAllocator) high::SubtractionNode(
                                                std::move(operands->left), std::move(operands->right), source)},
                                      false);
}

ecpps::Expression ecpps::ir::IR::ParseMultiplicativeExpression(ecpps::Expression left, ast::Operator operator_,
                                                               ecpps::Expression right, const Location& source) const
{
     runtime_assert(operator_ == ast::Operator::Asterisk || operator_ == ast::Operator::Solidus ||
                         operator_ == ast::Operator::Percent,
                    "Operator was not multiplicative in a multiplicative-expression");

     switch (operator_)
     {
     case ast::Operator::Asterisk:
          return ParseIntegralBinary<high::MultiplicationNode>(std::move(left), std::move(right), source);
     case ast::Operator::Solidus:
          return ParseIntegralBinary<high::DivideNode>(std::move(left), std::move(right), source);
     default: return ParseIntegralBinary<high::ModuloNode>(std::move(left), std::move(right), source);
     }
}

ecpps::Expression ecpps::ir::IR::ParseShiftExpression(ecpps::Expression left, ast::Operator operator_,
                                                      ecpps::Expression right, const Location& source)
{
     runtime_assert(operator_ == ast::Operator::LeftShift || operator_ == ast::Operator::RightShift,
                    "Invalid operator for a shift-expression");

     const auto* leftIntegral = left->Type()->CastTo<typeSystem::IntegralType>();
     const auto* rightIntegral = right->Type()->CastTo<typeSystem::IntegralType>();

     if (leftIntegral == nullptr || rightIntegral == nullptr)
     {
          // TODO: Classes
          DiagnosticSink::Report(this->GetContext(), diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                                                          "Cannot perform bitwise-shift on " + left->Type()->Name() +
                                                               " and " + right->Type()->Name(),
                                                          left->Value()->Source()));

          return nullptr;
     }
     leftIntegral = typeSystem::PromoteInteger(leftIntegral);
     rightIntegral = typeSystem::PromoteInteger(rightIntegral);

     const auto* commonType = leftIntegral->CommonWith(rightIntegral);
     if (commonType == nullptr)
     {
          DiagnosticSink::Report(this->GetContext(), diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                                                          "Cannot find a common integral type between " +
                                                               left->Type()->Name() + " and " + left->Type()->Name(),
                                                          left->Value()->Source()));
          return nullptr;
     }

     if (left->Type() != commonType)
     {
          const auto innerSource = left->Value()->Source();
          const auto wasConstexpr = left->IsConstantExpression();

          left = std::make_unique<PRValue>(commonType,
                                           std::unique_ptr<high::ConvertNode, IRDeleter>{
                                                new (*this->GetContext().nodeAllocator)
                                                     high::ConvertNode(std::move(left), commonType, innerSource)},
                                           wasConstexpr);
     }

     if (right->Type() != commonType)
     {
          const auto innerSource = right->Value()->Source();
          const auto wasConstexpr = right->IsConstantExpression();

          right = std::make_unique<PRValue>(commonType,
                                            std::unique_ptr<high::ConvertNode, IRDeleter>{
                                                 new (*this->GetContext().nodeAllocator)
                                                      high::ConvertNode(std::move(right), commonType, innerSource)},
                                            wasConstexpr);
     }

     if (operator_ == ast::Operator::LeftShift)
          return std::make_unique<PRValue>(commonType,
                                           std::unique_ptr<high::LeftShiftNode, IRDeleter>{
                                                new (*this->GetContext().nodeAllocator)
                                                     high::LeftShiftNode(std::move(left), std::move(right), source)},
                                           false);

     return std::make_unique<PRValue>(commonType,
                                      std::unique_ptr<high::RightShiftNode, IRDeleter>{
                                           new (*this->GetContext().nodeAllocator)
                                                high::RightShiftNode(std::move(left), std::move(right), source)},
                                      false);
}

ecpps::Expression ecpps::ir::IR::ParseDereferenceExpression(ecpps::Expression operand, const Location& source) const
{
     runtime_assert(operand != nullptr, "Operand was null");
     if (operand->Type() == nullptr) return nullptr;

     if (operand->Type()->CastTo<typeSystem::FunctionType>() != nullptr)
     {
          const auto* functionPointerType = this->PointerTo(operand->Type());
          operand = ConvertTo(std::move(operand), functionPointerType);
          if (operand == nullptr) return nullptr;
     }

     if (IsArray(operand->Type()))
     {
          const auto* arrayType = operand->Type()->CastTo<typeSystem::ArrayType>();
          runtime_assert(arrayType != nullptr, "Expected an array type");

          TypeRequest pointerRequest{};
          pointerRequest.kind = TypeKind::Compound;
          pointerRequest.data = PointerRequest{.elementType = arrayType->ElementType()};

          const auto* variableType = GetTypeContext().Get(pointerRequest);
          operand = ConvertTo(std::move(operand), variableType);

          if (operand == nullptr) return nullptr;
     }
     const auto* pointerType = operand->Type()->CastTo<typeSystem::PointerType>();

     if (pointerType == nullptr)
     {
          // TODO: Classes
          DiagnosticSink::Report(
               this->GetContext(),
               diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                    "Cannot perform this unary operation on " + operand->Type()->Name(), operand->Value()->Source()));

          return nullptr;
     }

     return std::make_unique<LValue>(
          pointerType->BaseType(),
          std::unique_ptr<high::DereferenceNode, IRDeleter>{new (*this->GetContext().nodeAllocator)
                                                                 high::DereferenceNode(std::move(operand), source)},
          false);
}

ecpps::Expression ecpps::ir::IR::ParseAddressOfExpression(ecpps::Expression operand, const Location& source) const
{
     runtime_assert(operand != nullptr, "Operand was null");

     if (auto* dereference = dynamic_cast<high::DereferenceNode*>(operand->Value().get()); dereference != nullptr)
          return std::move(*dereference).Operand();

     if (!operand->IsGLValue())
     {
          DiagnosticSink::Report(this->GetContext(),
                                 diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                                      "A glvalue is required for the address-of operator", operand->Value()->Source()));

          return nullptr;
     }

     TypeRequest pointerRequest{};
     pointerRequest.kind = TypeKind::Compound;
     pointerRequest.data = PointerRequest{.elementType = operand->Type()};
     const auto* pointerType = GetTypeContext().Get(pointerRequest);

     return std::make_unique<PRValue>(
          pointerType,
          std::unique_ptr<high::AddressOfNode, IRDeleter>{new (*this->GetContext().nodeAllocator)
                                                               high::AddressOfNode(std::move(operand), source)},
          false);
}

ecpps::Expression ecpps::ir::IR::ParseSubscriptExpression(ecpps::Expression left, ecpps::Expression right,
                                                          const Location& source) const
{
     runtime_assert(left != nullptr && right != nullptr, "Operands were null");

     const auto* leftPointer = left->Type()->CastTo<typeSystem::PointerType>();
     const auto* rightPointer = right->Type()->CastTo<typeSystem::PointerType>();
     const auto* leftIntegral = left->Type()->CastTo<typeSystem::IntegralType>();
     const auto* rightIntegral = right->Type()->CastTo<typeSystem::IntegralType>();
     const bool leftIsArray = IsArray(left->Type());
     const bool rightIsArray = IsArray(right->Type());

     if (((leftPointer == nullptr && !leftIsArray) || rightIntegral == nullptr) &&
         ((rightPointer == nullptr && !rightIsArray) || leftIntegral == nullptr))
     {
          DiagnosticSink::Report(this->GetContext(), diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                                                          std::format("Cannot subscript types `{}` and `{}`",
                                                                      left->Type()->Name(), right->Type()->Name()),
                                                          source));
          return nullptr;
     }

     if (leftIsArray)
     {
          const auto* arrayType = left->Type()->CastTo<typeSystem::ArrayType>();
          runtime_assert(arrayType != nullptr, "Expected an array type");

          TypeRequest pointerRequest{};
          pointerRequest.kind = TypeKind::Compound;
          pointerRequest.data = PointerRequest{.elementType = arrayType->ElementType()};
          const auto* pointerType = GetTypeContext().Get(pointerRequest);

          left = ConvertTo(std::move(left), pointerType);
          if (left == nullptr) return nullptr;
     }

     if (rightIsArray)
     {
          const auto* arrayType = right->Type()->CastTo<typeSystem::ArrayType>();
          runtime_assert(arrayType != nullptr, "Expected an array type");

          TypeRequest pointerRequest{};
          pointerRequest.kind = TypeKind::Compound;
          pointerRequest.data = PointerRequest{.elementType = arrayType->ElementType()};
          const auto* pointerType = GetTypeContext().Get(pointerRequest);

          right = ConvertTo(std::move(right), pointerType);
          if (right == nullptr) return nullptr;
     }

     bool arrayOperandIsLValue = false;
     if (leftIsArray && left->IsLValue()) arrayOperandIsLValue = true;
     else if (rightIsArray && right->IsLValue())
          arrayOperandIsLValue = true;

     auto additionResult = ParseAdditiveExpression(std::move(left), ast::Operator::Plus, std::move(right), source);
     if (additionResult == nullptr) return nullptr;

     auto dereferenceResult = ParseDereferenceExpression(std::move(additionResult), source);
     if (dereferenceResult == nullptr) return nullptr;

     if (!arrayOperandIsLValue && !dereferenceResult->IsLValue())
     {
          return std::make_unique<XValue>(dereferenceResult->Type(), std::move(*dereferenceResult).Value(),
                                          dereferenceResult->IsConstantExpression());
     }
     return std::make_unique<LValue>(dereferenceResult->Type(), std::move(*dereferenceResult).Value(),
                                     dereferenceResult->IsConstantExpression());
}

ecpps::Expression ecpps::ir::IR::ParseBinaryOrExpression(ecpps::Expression left, ecpps::Expression right,
                                                         const Location& source) const
{
     return ParseIntegralBinary<high::BinaryOrNode>(std::move(left), std::move(right), source);
}

template <class Node>
ecpps::Expression ecpps::ir::IR::ParseBitwiseExpression(ecpps::Expression left, ecpps::Expression right,
                                                        const Location& source, std::string_view operation) const
{
     const auto* leftIntegral = left->Type()->CastTo<typeSystem::IntegralType>();
     const auto* rightIntegral = right->Type()->CastTo<typeSystem::IntegralType>();

     if (leftIntegral == nullptr || rightIntegral == nullptr)
     {
          // TODO: Classes
          DiagnosticSink::Report(this->GetContext(), diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                                                          std::format("Cannot perform bitwise-{} on ", operation) +
                                                               left->Type()->Name() + " and " + right->Type()->Name(),
                                                          left->Value()->Source()));

          return nullptr;
     }
     leftIntegral = typeSystem::PromoteInteger(leftIntegral);
     rightIntegral = typeSystem::PromoteInteger(rightIntegral);

     const auto* commonType = leftIntegral->CommonWith(rightIntegral);
     if (commonType == nullptr)
     {
          DiagnosticSink::Report(this->GetContext(), diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                                                          "Cannot find a common integral type between " +
                                                               left->Type()->Name() + " and " + left->Type()->Name(),
                                                          left->Value()->Source()));
          return nullptr;
     }

     if (left->Type() != commonType)
     {
          const auto innerSource = left->Value()->Source();
          const auto wasConstexpr = left->IsConstantExpression();

          left = std::make_unique<PRValue>(commonType,
                                           std::unique_ptr<high::ConvertNode, IRDeleter>{
                                                new (*this->GetContext().nodeAllocator)
                                                     high::ConvertNode(std::move(left), commonType, innerSource)},
                                           wasConstexpr);
     }

     if (right->Type() != commonType)
     {
          const auto innerSource = right->Value()->Source();
          const auto wasConstexpr = right->IsConstantExpression();

          right = std::make_unique<PRValue>(commonType,
                                            std::unique_ptr<high::ConvertNode, IRDeleter>{
                                                 new (*this->GetContext().nodeAllocator)
                                                      high::ConvertNode(std::move(right), commonType, innerSource)},
                                            wasConstexpr);
     }

     return std::make_unique<PRValue>(
          commonType,
          std::unique_ptr<Node, IRDeleter>{
               new (*this->GetContext().nodeAllocator) Node(std::move(left), std::move(right), source),
          },
          false);
}

ecpps::Expression ecpps::ir::IR::ParseBinaryAndExpression(ecpps::Expression left, ecpps::Expression right,
                                                          const Location& source) const
{
     return ParseBitwiseExpression<high::BinaryAndNode>(std::move(left), std::move(right), source, "and");
}

ecpps::Expression ecpps::ir::IR::ParseBinaryXorExpression(ecpps::Expression left, ecpps::Expression right,
                                                          const Location& source) const
{
     return ParseBitwiseExpression<high::BinaryXorNode>(std::move(left), std::move(right), source, "xor");
}

ecpps::Expression ecpps::ir::IR::ParsePreIncrementExpression(ecpps::Expression operand, const Location& source) const
{
     runtime_assert(operand != nullptr, "Operand was null");
     bool isIndirect = detail::IsIndirectLValue(operand);
     const auto* pointerType = isIndirect ? operand->Type()->CastTo<typeSystem::PointerType>() : nullptr;

     const auto* operandType = pointerType != nullptr ? pointerType->BaseType() : operand->Type();

     if (IsScalar(operandType))
     {
          const auto* qualifiedType = operandType->CastTo<typeSystem::QualifiedType>();
          if (!operand->IsLValue() || (qualifiedType != nullptr && qualifiedType->IsConst()))
          {
               DiagnosticSink::Report(this->GetContext(),
                                      diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                                           "A modifiable lvalue is required for the builtin pre-increment operator",
                                           operand->Value()->Source()));
               return nullptr;
          }

          return std::make_unique<LValue>(
               operandType,
               std::unique_ptr<high::AdditionAssignNode, IRDeleter>{
                    new (*this->GetContext().nodeAllocator) high::AdditionAssignNode(
                         std::move(operand),
                         std::make_unique<PRValue>(operandType,
                                                   std::unique_ptr<IntegralNode, IRDeleter>{new (
                                                        *this->GetContext().nodeAllocator) IntegralNode(1, source)},
                                                   true),
                         source)},
               false);
     }

     throw TracedException("Not implemented");
}

ecpps::Expression ecpps::ir::IR::ParsePostIncrementExpression(ecpps::Expression operand, const Location& source) const
{
     runtime_assert(operand != nullptr, "Operand was null");
     bool isIndirect = detail::IsIndirectLValue(operand);
     const auto* pointerType = isIndirect ? operand->Type()->CastTo<typeSystem::PointerType>() : nullptr;

     const auto* operandType = pointerType != nullptr ? pointerType->BaseType() : operand->Type();
     if (IsScalar(operandType))
     {
          const auto* qualifiedType = operandType->CastTo<typeSystem::QualifiedType>();
          if (!operand->IsLValue() || (qualifiedType != nullptr && qualifiedType->IsConst()))
          {
               DiagnosticSink::Report(this->GetContext(),
                                      diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                                           "A modifiable lvalue is required for the builtin post-increment operator",
                                           operand->Value()->Source()));
               return nullptr;
          }

          return std::make_unique<PRValue>(operandType,
                                           std::unique_ptr<high::PostIncrementNode, IRDeleter>{
                                                new (*this->GetContext().nodeAllocator)
                                                     high::PostIncrementNode(std::move(operand), 1, source)},
                                           false);
     }

     throw TracedException("Not implemented");
}

ecpps::Expression ecpps::ir::IR::ParsePreDecrementExpression(ecpps::Expression operand, const Location& source) const
{
     runtime_assert(operand != nullptr, "Operand was null");
     bool isIndirect = detail::IsIndirectLValue(operand);
     const auto* pointerType = isIndirect ? operand->Type()->CastTo<typeSystem::PointerType>() : nullptr;

     const auto* operandType = pointerType != nullptr ? pointerType->BaseType() : operand->Type();
     if (IsScalar(operandType))
     {
          const auto* qualifiedType = operandType->CastTo<typeSystem::QualifiedType>();
          if (!operand->IsLValue() || (qualifiedType != nullptr && qualifiedType->IsConst()))
          {
               DiagnosticSink::Report(this->GetContext(),
                                      diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                                           "A modifiable lvalue is required for the builtin pre-decrement operator",
                                           operand->Value()->Source()));
               return nullptr;
          }

          return std::make_unique<LValue>(
               operandType,
               std::unique_ptr<high::SubtractionAssignNode, IRDeleter>{
                    new (*this->GetContext().nodeAllocator) high::SubtractionAssignNode(
                         std::move(operand),
                         std::make_unique<PRValue>(operandType,
                                                   std::unique_ptr<IntegralNode, IRDeleter>{new (
                                                        *this->GetContext().nodeAllocator) IntegralNode(1, source)},
                                                   true),
                         source)},
               false);
     }

     throw TracedException("Not implemented");
}

ecpps::Expression ecpps::ir::IR::ParsePostDecrementExpression(ecpps::Expression operand, const Location& source) const
{
     runtime_assert(operand != nullptr, "Operand was null");
     bool isIndirect = detail::IsIndirectLValue(operand);
     const auto* pointerType = isIndirect ? operand->Type()->CastTo<typeSystem::PointerType>() : nullptr;

     const auto* operandType = pointerType != nullptr ? pointerType->BaseType() : operand->Type();
     if (IsScalar(operandType))
     {
          const auto* qualifiedType = operandType->CastTo<typeSystem::QualifiedType>();
          if (!operand->IsLValue() || (qualifiedType != nullptr && qualifiedType->IsConst()))
          {
               DiagnosticSink::Report(this->GetContext(),
                                      diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                                           "A modifiable lvalue is required for the builtin post-decrement operator",
                                           operand->Value()->Source()));
               return nullptr;
          }

          return std::make_unique<PRValue>(operandType,
                                           std::unique_ptr<high::PostDecrementNode, IRDeleter>{
                                                new (*this->GetContext().nodeAllocator)
                                                     high::PostDecrementNode(std::move(operand), 1, source)},
                                           false);
     }

     throw TracedException("Not implemented");
}

ecpps::Expression ecpps::ir::IR::ParseBitwiseNotExpression(ecpps::Expression operand, const Location& source) const
{
     runtime_assert(operand != nullptr, "Operand was null");

     const auto& operandType = operand->Type();
     if (IsIntegral(operandType))
     {
          const auto* integralType = operandType->CastTo<typeSystem::IntegralType>();

          runtime_assert(integralType != nullptr, "Integral is required here");
          integralType = typeSystem::PromoteInteger(integralType);

          if (operandType != integralType)
          {
               const auto innerSource = operand->Value()->Source();
               const auto wasConstexpr = operand->IsConstantExpression();

               operand = std::make_unique<PRValue>(integralType,
                                                   std::unique_ptr<high::ConvertNode, IRDeleter>{
                                                        new (*this->GetContext().nodeAllocator) high::ConvertNode(
                                                             std::move(operand), integralType, innerSource)},
                                                   wasConstexpr);
          }

          return std::make_unique<PRValue>(
               operandType,
               std::unique_ptr<high::BitwiseNotNode, IRDeleter>{new (*this->GetContext().nodeAllocator)
                                                                     high::BitwiseNotNode(std::move(operand), source)},
               false);
     }

     throw TracedException("Not implemented");
}

ecpps::Expression ecpps::ir::IR::ParseArithmeticNegationExpression(ecpps::Expression operand,
                                                                   const Location& source) const
{
     runtime_assert(operand != nullptr, "Operand was null");

     const auto& operandType = operand->Type();
     if (IsIntegral(operandType))
     {
          const auto* integralType = operandType->CastTo<typeSystem::IntegralType>();

          runtime_assert(integralType != nullptr, "Integral is required here");
          integralType = typeSystem::PromoteInteger(integralType);

          if (operandType != integralType)
          {
               const auto innerSource = operand->Value()->Source();
               const auto wasConstexpr = operand->IsConstantExpression();

               operand = std::make_unique<PRValue>(integralType,
                                                   std::unique_ptr<high::ConvertNode, IRDeleter>{
                                                        new (*this->GetContext().nodeAllocator) high::ConvertNode(
                                                             std::move(operand), integralType, innerSource)},
                                                   wasConstexpr);
          }

          const bool isConstantExpression = operand->IsConstantExpression();
          if (isConstantExpression)
          {
               const auto constant = operand->Value()->TryConstantEvaluate(EvaluationContext{.currentDepth = 0});
               if (constant.has_value() && std::holds_alternative<std::uint64_t>(constant->variant))
               {
                    const auto width = integralType->Width();
                    auto value = std::uint64_t{} - std::get<std::uint64_t>(constant->variant);
                    if (width < std::numeric_limits<std::uint64_t>::digits) value &= (std::uint64_t{1} << width) - 1;
                    return std::make_unique<PRValue>(
                         integralType,
                         std::unique_ptr<IntegralNode, IRDeleter>{new (*this->GetContext().nodeAllocator)
                                                                       IntegralNode(value, source)},
                         true);
               }
          }

          return std::make_unique<PRValue>(operandType,
                                           std::unique_ptr<high::ArithmeticNegationNode, IRDeleter>{
                                                new (*this->GetContext().nodeAllocator)
                                                     high::ArithmeticNegationNode(std::move(operand), source)},
                                           isConstantExpression);
     }

     throw TracedException("Not implemented");
}

ecpps::Expression ecpps::ir::IR::ParseAssignmentExpression(ecpps::Expression left, ecpps::Expression right,
                                                           const Location& source)
{
     if (left == nullptr || right == nullptr) return nullptr;

     if (const auto* classType = left->Type()->CastTo<typeSystem::ClassType>())
     {
          const auto* rightClass = right->Type()->CastTo<typeSystem::ClassType>();
          if (!left->IsLValue() || classType->IsConst())
          {
               DiagnosticSink::Report(this->GetContext(),
                                      diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                                           "Class assignment requires a modifiable lvalue", source));
               return nullptr;
          }
          if (rightClass == nullptr || rightClass->Info().id != classType->Info().id)
          {
               DiagnosticSink::Report(this->GetContext(),
                                      diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                                           "Class assignment requires an operand of the same class type", source));
               return nullptr;
          }
          const auto* type = left->Type();
          return std::make_unique<LValue>(type,
                                          std::unique_ptr<high::AssignNode, IRDeleter>{
                                               new (*this->GetContext().nodeAllocator)
                                                    high::AssignNode(std::move(left), std::move(right), source)},
                                          false);
     }

     const auto* leftQualifiedType = left->Type()->CastTo<typeSystem::QualifiedType>();

     if (leftQualifiedType == nullptr)
     {
          // TODO: Classes, floating point etc
          DiagnosticSink::Report(this->GetContext(), diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                                                          "Cannot perform assignment on " + left->Type()->Name() +
                                                               " and " + right->Type()->Name(),
                                                          left->Value()->Source()));

          return nullptr;
     }
     if (!left->IsLValue())
     {
          DiagnosticSink::Report(this->GetContext(),
                                 diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                                      "Cannot perform assignment on an rvalue", left->Value()->Source()));
          return nullptr;
     }
     if (leftQualifiedType->IsConst())
     {
          DiagnosticSink::Report(
               this->GetContext(),
               diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                    "Assignment expressions require modifiable lvalues. Cannot perform this binary operation on " +
                         left->Type()->Name() + " and " + right->Type()->Name(),
                    left->Value()->Source()));
     }

     if (right->Type() != left->Type())
     {
          right = ConvertTo(std::move(right), left->Type());
          if (right == nullptr) return nullptr;
     }

     const auto* resultType = left->Type();

     return std::make_unique<LValue>(resultType,
                                     std::unique_ptr<high::AssignNode, IRDeleter>{
                                          new (*this->GetContext().nodeAllocator)
                                               high::AssignNode(std::move(left), std::move(right), source)},
                                     false);
}

ecpps::Expression ecpps::ir::IR::ParseCompoundAssignmentExpression(ecpps::Expression left, ecpps::Expression right,
                                                                   const ast::Operator operator_,
                                                                   const Location& source) const
{
     if (RejectClassByValue(left->Type(), source, "a compound assignment operand")) return nullptr;

     const auto* leftQualifiedType = left->Type()->CastTo<typeSystem::QualifiedType>();
     if (leftQualifiedType == nullptr)
     {
          DiagnosticSink::Report(
               this->GetContext(),
               diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                    "Cannot perform compound assignment on " + left->Type()->Name(), left->Value()->Source()));
          return nullptr;
     }

     if (!left->IsLValue())
     {
          DiagnosticSink::Report(this->GetContext(), diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                                                          "A modifiable lvalue is required for compound assignment",
                                                          left->Value()->Source()));
          return nullptr;
     }
     if (leftQualifiedType->IsConst())
     {
          DiagnosticSink::Report(this->GetContext(),
                                 diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                                      "Assignment expressions require modifiable lvalues", left->Value()->Source()));
          return nullptr;
     }

     if (right->Type() != left->Type())
     {
          right = ConvertTo(std::move(right), left->Type());
          if (right == nullptr) return nullptr;
     }

     const auto* resultType = left->Type();
     switch (operator_)
     {
     case ast::Operator::PlusAssign:
     case ast::Operator::MinusAssign:
     case ast::Operator::MultiplyAssign:
     case ast::Operator::DivideAssign:
     case ast::Operator::ModuloAssign:
     case ast::Operator::XorAssign:
     case ast::Operator::AndAssign:
     case ast::Operator::OrAssign:
     case ast::Operator::LeftShiftAssign:
     case ast::Operator::RightShiftAssign:
          return std::make_unique<LValue>(resultType,
                                          std::unique_ptr<high::CompoundAssignmentNode, IRDeleter>{
                                               new (*this->GetContext().nodeAllocator) high::CompoundAssignmentNode(
                                                    std::move(left), std::move(right), operator_, source)},
                                          false);
     default:
          DiagnosticSink::Report(
               this->GetContext(),
               diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                    "Compound assignment operator '" + ast::ToString(operator_) + "' is not supported yet", source));
          return nullptr;
     }
}

ecpps::Expression ecpps::ir::IR::ParseUnaryExpression(const ast::UnaryOperatorNode& node)
{
     const auto operator_ = node.Value();
     const auto previousVariableUseKind = this->_namespaceVariableUseKind;
     const bool directIdentifier = dynamic_cast<const ast::IdentifierNode*>(node.Operand().get()) != nullptr ||
                                   dynamic_cast<const ast::QualifiedIdNode*>(node.Operand().get()) != nullptr;
     if (operator_ == ast::Operator::Ampersand && directIdentifier &&
         previousVariableUseKind != NamespaceVariableUseKind::Unevaluated)
          this->_namespaceVariableUseKind = NamespaceVariableUseKind::Address;
     auto operand = ParseExpression(node.Operand());
     this->_namespaceVariableUseKind = previousVariableUseKind;
     if (operand == nullptr) return nullptr;

     bool hasMemberOperator = typeSystem::IsClass(operand->Type());
     if (hasMemberOperator && (operator_ == ast::Operator::Ampersand || operator_ == ast::Operator::Exclamation))
     {
          const auto* classType = operand->Type()->CastTo<typeSystem::ClassType>();
          const auto classRecord = classType != nullptr
                                        ? this->GetContext().classTable->classes.find(classType->Info().id)
                                        : this->GetContext().classTable->classes.end();
          hasMemberOperator =
               classRecord != this->GetContext().classTable->classes.end() && classRecord->second.scope != nullptr &&
               std::ranges::any_of(classRecord->second.scope->functions,
                                   [operator_](const auto& function)
                                   {
                                        return function->Name() ==
                                               (operator_ == ast::Operator::Ampersand ? "operator&" : "operator!");
                                   });
     }
     if (hasMemberOperator)
     {
          std::vector<Expression> arguments{};
          if ((operator_ == ast::Operator::Increment || operator_ == ast::Operator::Decrement) &&
              node.UnaryType() == ast::UnaryOperatorType::Postfix)
               arguments.push_back(std::make_unique<PRValue>(
                    typeSystem::g_int.get(),
                    std::unique_ptr<IntegralNode, IRDeleter>{new (*this->GetContext().nodeAllocator)
                                                                  IntegralNode(0, node.Source())},
                    true));
          return ParseMemberOperatorCall("operator" + ast::ToString(operator_), std::move(operand),
                                         std::move(arguments), node.Source());
     }

     if (IsBoolean(operand->Type()) && (operator_ == ast::Operator::Increment || operator_ == ast::Operator::Decrement))
     {
          DiagnosticSink::Report(
               this->GetContext(),
               diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                    "Increment and decrement require a non-boolean arithmetic or pointer operand", node.Source()));
          return nullptr;
     }
     switch (operator_)
     {
     case ast::Operator::Plus:
          if (const auto* integral = operand->Type()->CastTo<typeSystem::IntegralType>(); integral != nullptr)
          {
               const auto* promoted = typeSystem::PromoteInteger(integral);
               if (operand->Type() == promoted) return operand;
               return ConvertTo(std::move(operand), promoted);
          }
          DiagnosticSink::Report(this->GetContext(),
                                 diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                                      "The built-in unary + operator requires an integral operand", node.Source()));
          return nullptr;
     case ast::Operator::Minus: return this->ParseArithmeticNegationExpression(std::move(operand), node.Source());
     case ast::Operator::Asterisk: return this->ParseDereferenceExpression(std::move(operand), node.Source());
     case ast::Operator::Ampersand: return this->ParseAddressOfExpression(std::move(operand), node.Source());
     case ast::Operator::Tilde: return this->ParseBitwiseNotExpression(std::move(operand), node.Source());
     case ast::Operator::Exclamation:
     {
          const auto* boolType =
               GetTypeContext().Get(TypeRequest{.kind = TypeKind::Fundamental, .data = BooleanRequest{}});
          auto nonZero = ConvertTo(std::move(operand), boolType, true);
          if (!nonZero) return nullptr;
          auto falseValue =
               std::make_unique<PRValue>(boolType,
                                         std::unique_ptr<IntegralNode, IRDeleter>{
                                              new (*this->GetContext().nodeAllocator) IntegralNode(0, node.Source())},
                                         true);
          return std::make_unique<PRValue>(
               boolType,
               std::unique_ptr<high::CompareNode, IRDeleter>{new (*this->GetContext().nodeAllocator) high::CompareNode(
                    std::move(nonZero), std::move(falseValue), ComparisonPredicate::Equal, node.Source())},
               false);
     }
     case ast::Operator::Increment:
          return node.UnaryType() == ast::UnaryOperatorType::Prefix
                      ? this->ParsePreIncrementExpression(std::move(operand), node.Source())
                      : this->ParsePostIncrementExpression(std::move(operand), node.Source());
     case ast::Operator::Decrement:
          return node.UnaryType() == ast::UnaryOperatorType::Prefix
                      ? this->ParsePreDecrementExpression(std::move(operand), node.Source())
                      : this->ParsePostDecrementExpression(std::move(operand), node.Source());
     default: throw TracedException(std::logic_error("Invalid unary operator"));
     }
}

ecpps::Expression ecpps::ir::IR::ParseDataMemberAccess(const ast::BinaryOperatorNode& node, ecpps::Expression left)
{
     const auto operator_ = node.Value();
     const auto* memberName = dynamic_cast<const ast::IdentifierNode*>(node.Right().get());
     if (memberName == nullptr)
     {
          DiagnosticSink::Report(this->GetContext(),
                                 diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                                      "Expected a data member name after the member access operator", node.Source()));
          return nullptr;
     }

     std::vector<std::tuple<typeSystem::ClassId, bool, bool, bool, bool>> visitedArrowReceivers{};
     while (operator_ == ast::Operator::Arrow && typeSystem::IsClass(left->Type()))
     {
          const auto* receiverClass = left->Type()->CastTo<typeSystem::ClassType>();
          const auto receiverState = std::tuple{receiverClass->Info().id, receiverClass->IsConst(),
                                                receiverClass->IsVolatile(), left->IsLValue(), left->IsXValue()};
          if (std::ranges::find(visitedArrowReceivers, receiverState) != visitedArrowReceivers.end())
          {
               DiagnosticSink::Report(this->GetContext(),
                                      diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                                           "Recursive operator-> did not produce a pointer to a class", node.Source()));
               return nullptr;
          }
          visitedArrowReceivers.push_back(receiverState);
          left = ParseMemberOperatorCall("operator->", std::move(left), {}, node.Source());
          if (left == nullptr) return nullptr;
     }

     typeSystem::NonowningTypePointer objectType = left->Type();
     Expression objectPointer{};
     if (operator_ == ast::Operator::Arrow)
     {
          const auto* pointerType = objectType->CastTo<typeSystem::PointerType>();
          if (pointerType == nullptr)
          {
               DiagnosticSink::Report(this->GetContext(),
                                      diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                                           "The '->' operator requires a pointer to a class type", node.Source()));
               return nullptr;
          }
          objectType = pointerType->BaseType();
          objectPointer = std::move(left);
     }
     else
     {
          if (!typeSystem::IsClass(objectType) || !left->IsLValue())
          {
               DiagnosticSink::Report(this->GetContext(),
                                      diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                                           "The '.' operator requires a class lvalue", node.Source()));
               return nullptr;
          }
          objectPointer = ParseAddressOfExpression(std::move(left), node.Source());
     }

     const auto* classType = objectType->CastTo<typeSystem::ClassType>();
     if (classType == nullptr)
     {
          DiagnosticSink::Report(this->GetContext(), diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                                                          "Member access requires a class type", node.Source()));
          return nullptr;
     }
     if (!RequireComplete(classType, node.Source(), "member access")) return nullptr;
     for (const auto& field : classType->Info().fields)
          if (!field.name.empty() && field.name == memberName->Value())
               return this->BuildMemberAccess(std::move(objectPointer), classType->Info(), field, node.Source());

     std::optional<typeSystem::ClassField> inheritedField{};
     typeSystem::ClassId declaringClass = typeSystem::InvalidClassId;
     typeSystem::Access declaringAccess = typeSystem::Access::Public;
     std::size_t inheritedMatchCount{};

     detail::ForEachInheritedField(
          classType->Info(),
          [](const typeSystem::ClassId baseId) -> const typeSystem::ClassInfo&
          {
               return GetTypeContext().Class(baseId);
          },
          [&](const typeSystem::ClassField& field)
          {
               return field.name == memberName->Value();
          },
          [&](const typeSystem::ClassInfo& owner, const typeSystem::ClassField& field, const std::size_t offset,
              const typeSystem::Access inheritedAccess)
          {
               inheritedMatchCount++;
               if (inheritedMatchCount != 1) return;
               declaringClass = owner.id;
               declaringAccess = field.access;
               inheritedField = field;
               inheritedField->offset = offset;
               inheritedField->access = inheritedAccess;
          });

     if (inheritedMatchCount == 1 && inheritedField.has_value())
     {
          if (!this->CanAccess(declaringClass, declaringAccess) ||
              !this->CanAccess(classType->Info().id, inheritedField->access))
          {
               DiagnosticSink::Report(
                    this->GetContext(),
                    diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                         std::format("Member '{}' is not accessible", inheritedField->name), node.Source()));
               return nullptr;
          }
          return this->BuildMemberAccess(std::move(objectPointer), classType->Info(), *inheritedField, node.Source());
     }
     if (inheritedMatchCount > 1)
     {
          DiagnosticSink::Report(
               this->GetContext(),
               diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                    std::format("Inherited member '{}' is ambiguous", memberName->Value()), memberName->Source()));
          return nullptr;
     }

     DiagnosticSink::Report(this->GetContext(), diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                                                     std::format("Class '{}' has no data member named '{}'",
                                                                 classType->Info().DisplayName(), memberName->Value()),
                                                     memberName->Source()));
     return nullptr;
}

ecpps::Expression ecpps::ir::IR::ParseBinaryExpression(const ast::BinaryOperatorNode& node)
{
     const auto operator_ = node.Value();
     auto left = ParseExpression(node.Left());
     if (left == nullptr) return nullptr;

     if (operator_ == ast::Operator::FullStop || operator_ == ast::Operator::Arrow)
          return ParseDataMemberAccess(node, std::move(left));

     const auto* assignmentPointerType =
          operator_ == ast::Operator::Assignment ? left->Type()->CastTo<typeSystem::PointerType>() : nullptr;
     auto right = ParseExpression(node.Right(), assignmentPointerType != nullptr ? left->Type() : nullptr);
     if (left == nullptr || right == nullptr) return nullptr;

     if ((operator_ == ast::Operator::Plus || operator_ == ast::Operator::Minus) &&
         (typeSystem::IsClass(left->Type()) || typeSystem::IsClass(right->Type())))
     {
          std::optional<detail::CompareByPriority::Candidate> bestMember{};
          bool memberAmbiguous = false;
          if (const auto* leftClass = left->Type()->CastTo<typeSystem::ClassType>())
          {
               const auto classRecord = this->GetContext().classTable->classes.find(leftClass->Info().id);
               if (classRecord != this->GetContext().classTable->classes.end() && classRecord->second.scope != nullptr)
               {
                    std::vector<Expression> arguments{};
                    arguments.push_back(
                         detail::MakeExpressionProbe(right, right->Type(), *this->GetContext().nodeAllocator));
                    for (const auto& candidate : classRecord->second.scope->functions)
                    {
                         if (candidate->Name() != "operator" + ast::ToString(operator_) ||
                             candidate->memberClassInfo == nullptr || candidate->isStatic)
                              continue;
                         const auto& member = candidate->memberFunctionInfo;
                         if ((leftClass->IsConst() && !member.isConst) ||
                             (leftClass->IsVolatile() && !member.isVolatile) ||
                             (member.refQualifier == abi::MemberRefQualifier::LValue && !left->IsLValue()) ||
                             (member.refQualifier == abi::MemberRefQualifier::RValue && left->IsLValue()))
                              continue;
                         const auto score = MatchFunction(candidate, arguments);
                         if (score == MatchingScore::NotMatching) continue;
                         std::size_t objectQualificationPenalty{};
                         if (!leftClass->IsConst() && member.isConst) objectQualificationPenalty++;
                         if (!leftClass->IsVolatile() && member.isVolatile) objectQualificationPenalty++;
                         if (!bestMember.has_value() || score > bestMember->argumentScore ||
                             (score == bestMember->argumentScore &&
                              objectQualificationPenalty < bestMember->objectQualificationPenalty))
                         {
                              bestMember = detail::CompareByPriority::Candidate{
                                   .argumentScore = score,
                                   .objectQualificationPenalty = objectQualificationPenalty,
                                   .function = candidate,
                              };
                              memberAmbiguous = false;
                         }
                         else if (score == bestMember->argumentScore &&
                                  objectQualificationPenalty == bestMember->objectQualificationPenalty)
                         {
                              memberAmbiguous = true;
                         }
                    }
               }
          }

          const auto builtin = detail::SelectBuiltinArithmeticType(this->GetContext(), left, right);
          const auto memberCost = bestMember.has_value()
                                       ? std::optional<std::size_t>{std::numeric_limits<std::size_t>::max() -
                                                                    std::to_underlying(bestMember->argumentScore)}
                                       : std::nullopt;
          if (memberCost.has_value() && (!builtin.has_value() || *memberCost < builtin->cost))
          {
               if (memberAmbiguous)
               {
                    DiagnosticSink::Report(this->GetContext(),
                                           overloadDiagnostics::AmbiguousOverload(
                                                left->Type()->CastTo<typeSystem::ClassType>()->Info().DisplayName() +
                                                     "::operator" + ast::ToString(operator_),
                                                node.Source()));
                    return nullptr;
               }
               std::vector<Expression> arguments{};
               arguments.push_back(std::move(right));
               return ParseMemberOperatorCall("operator" + ast::ToString(operator_), std::move(left),
                                              std::move(arguments), node.Source());
          }
          if (builtin.has_value() && (!memberCost.has_value() || builtin->cost < *memberCost))
          {
               if (builtin->ambiguous)
               {
                    DiagnosticSink::Report(this->GetContext(),
                                           diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                                                "The built-in arithmetic operator has ambiguous user-defined "
                                                "conversions",
                                                node.Source()));
                    return nullptr;
               }
               auto operands = UsualArithmeticConversions(std::move(left), std::move(right));
               if (!operands.has_value()) return nullptr;
               if (operator_ == ast::Operator::Plus)
                    return std::make_unique<PRValue>(
                         operands->type,
                         std::unique_ptr<high::AdditionNode, IRDeleter>{
                              new (*this->GetContext().nodeAllocator) high::AdditionNode(
                                   std::move(operands->left), std::move(operands->right), node.Source())},
                         false);
               return std::make_unique<PRValue>(
                    operands->type,
                    std::unique_ptr<high::SubtractionNode, IRDeleter>{
                         new (*this->GetContext().nodeAllocator) high::SubtractionNode(
                              std::move(operands->left), std::move(operands->right), node.Source())},
                    false);
          }
          if (builtin.has_value() && memberCost.has_value() && builtin->cost == *memberCost)
          {
               DiagnosticSink::Report(
                    this->GetContext(),
                    diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                         "The overloaded and built-in arithmetic operators are ambiguous", node.Source()));
               return nullptr;
          }
     }

     if (typeSystem::IsClass(left->Type()))
     {
          if (operator_ == ast::Operator::Assignment)
          {
               const auto* classType = left->Type()->CastTo<typeSystem::ClassType>();
               const auto classRecord = this->GetContext().classTable->classes.find(classType->Info().id);
               if (classRecord != this->GetContext().classTable->classes.end() && classRecord->second.scope != nullptr)
               {
                    std::vector<Expression> arguments{};
                    arguments.push_back(std::move(right));
                    const bool hasViableMemberOverload = std::ranges::any_of(
                         classRecord->second.scope->functions,
                         [&](const std::shared_ptr<FunctionScope>& candidate)
                         {
                              if (candidate->Name() != "operator=" || candidate->memberClassInfo == nullptr ||
                                  candidate->isStatic ||
                                  MatchFunction(candidate, arguments) == MatchingScore::NotMatching)
                                   return false;
                              if ((classType->IsConst() && !candidate->memberFunctionInfo.isConst) ||
                                  (classType->IsVolatile() && !candidate->memberFunctionInfo.isVolatile) ||
                                  (candidate->memberFunctionInfo.refQualifier == abi::MemberRefQualifier::LValue &&
                                   !left->IsLValue()) ||
                                  (candidate->memberFunctionInfo.refQualifier == abi::MemberRefQualifier::RValue &&
                                   left->IsLValue()))
                                   return false;
                              return true;
                         });
                    if (hasViableMemberOverload)
                         return ParseMemberOperatorCall("operator=", std::move(left), std::move(arguments),
                                                        node.Source());
                    right = std::move(arguments.front());
               }
          }
          else
          {
               std::vector<Expression> arguments{};
               arguments.push_back(std::move(right));
               return ParseMemberOperatorCall("operator" + ast::ToString(operator_), std::move(left),
                                              std::move(arguments), node.Source());
          }
     }

     switch (operator_)
     {
     case ast::Operator::Plus:
     case ast::Operator::Minus:
          return this->ParseAdditiveExpression(std::move(left), operator_, std::move(right), node.Source());
     case ast::Operator::Asterisk:
     case ast::Operator::Percent:
     case ast::Operator::Solidus:
          return this->ParseMultiplicativeExpression(std::move(left), operator_, std::move(right), node.Source());
     case ast::Operator::LeftShift:
     case ast::Operator::RightShift:
          return ecpps::ir::IR::ParseShiftExpression(std::move(left), operator_, std::move(right), node.Source());
     case ast::Operator::Subscript:
          return this->ParseSubscriptExpression(std::move(left), std::move(right), node.Source());
     case ast::Operator::VerticalLine:
          return this->ParseBinaryOrExpression(std::move(left), std::move(right), node.Source());
     case ast::Operator::Ampersand:
          return this->ParseBinaryAndExpression(std::move(left), std::move(right), node.Source());
     case ast::Operator::CircumflexAccent:
          return this->ParseBinaryXorExpression(std::move(left), std::move(right), node.Source());
     case ast::Operator::Assignment:
          return this->ParseAssignmentExpression(std::move(left), std::move(right), node.Source());
     case ast::Operator::PlusAssign:
     case ast::Operator::MinusAssign:
     case ast::Operator::MultiplyAssign:
     case ast::Operator::DivideAssign:
     case ast::Operator::ModuloAssign:
     case ast::Operator::XorAssign:
     case ast::Operator::AndAssign:
     case ast::Operator::OrAssign:
     case ast::Operator::LeftShiftAssign:
     case ast::Operator::RightShiftAssign:
          return this->ParseCompoundAssignmentExpression(std::move(left), std::move(right), operator_, node.Source());
     case ast::Operator::EqualsSign:
     case ast::Operator::NotEqual:
     case ast::Operator::Less:
     case ast::Operator::LessEqual:
     case ast::Operator::Greater:
     case ast::Operator::GreaterEqual:
          return this->ParseRelationalExpression(std::move(left), operator_, std::move(right), node.Source());
     case ast::Operator::Comma:
     {
          [[maybe_unused]] const auto* discardedValue = LowerExpression(std::move(left), this->_built);
          return right;
     }
     default: throw TracedException(std::logic_error(std::format("Invalid binary operator {}", ToString(operator_))));
     }
}

ecpps::Expression ecpps::ir::IR::ParseSubscriptOperatorExpression(const ast::SubscriptOperatorNode& node)
{
     auto object = ParseExpression(node.Object());
     if (object == nullptr) return nullptr;

     std::vector<Expression> arguments{};
     arguments.reserve(node.Arguments().Size());
     for (const auto& argument : node.Arguments()) arguments.push_back(ParseExpression(argument));
     if (std::ranges::any_of(arguments,
                             [](const Expression& argument)
                             {
                                  return argument == nullptr;
                             }))
          return nullptr;

     if (typeSystem::IsClass(object->Type()))
          return ParseMemberOperatorCall("operator[]", std::move(object), std::move(arguments), node.Source());

     if (arguments.size() != 1)
     {
          DiagnosticSink::Report(this->GetContext(), diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                                                          "The built-in subscript operator requires exactly one "
                                                          "argument",
                                                          node.Source()));
          return nullptr;
     }
     return ParseSubscriptExpression(std::move(object), std::move(arguments.front()), node.Source());
}
