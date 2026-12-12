#include "TypeBase.h"
#include <memory>
#include "ArithmeticTypes.h"
#include "ClassType.h"
#include "CompoundTypes.h"

bool ecpps::typeSystem::IsReferenceRelated(const NonowningTypePointer left, const NonowningTypePointer right) noexcept
{
     if (left == nullptr || right == nullptr) return false;
     if (left == right) return true;

     const auto* leftIntegral = left->CastTo<IntegralType>();
     const auto* rightIntegral = right->CastTo<IntegralType>();
     if (leftIntegral != nullptr || rightIntegral != nullptr)
          return leftIntegral != nullptr && rightIntegral != nullptr && leftIntegral->Sign() == rightIntegral->Sign() &&
                 leftIntegral->Kind() == rightIntegral->Kind() && IsBoolean(left) == IsBoolean(right);

     const auto* leftClass = left->CastTo<ClassType>();
     const auto* rightClass = right->CastTo<ClassType>();
     if (leftClass != nullptr || rightClass != nullptr)
          return leftClass != nullptr && rightClass != nullptr && leftClass->Info().id == rightClass->Info().id;

     // TODO: Base classes

     const auto* leftPointer = left->CastTo<PointerType>();
     const auto* rightPointer = right->CastTo<PointerType>();
     if (leftPointer != nullptr || rightPointer != nullptr)
          return leftPointer != nullptr && rightPointer != nullptr &&
                 IsReferenceRelated(leftPointer->BaseType(), rightPointer->BaseType());

     const auto* leftArray = left->CastTo<ArrayType>();
     const auto* rightArray = right->CastTo<ArrayType>();

     return leftArray != nullptr && rightArray != nullptr && leftArray->ElementCount() == rightArray->ElementCount() &&
            IsReferenceRelated(leftArray->ElementType(), rightArray->ElementType());
}

ecpps::typeSystem::NonowningTypePointer ecpps::typeSystem::VoidType::CommonWith(
     typeSystem::NonowningTypePointer other) const
{
     {
          return IsIncomplete(other) ? ecpps::typeSystem::g_void.get() : nullptr;
     }
}

bool ecpps::typeSystem::VoidType::operator==(const typeSystem::NonowningTypePointer other) const noexcept
{
     return other->RawName() == "void";
}

bool ecpps::typeSystem::TypeBase::operator==(const typeSystem::NonowningTypePointer other) const noexcept
{
     return this->RawName() == other->RawName();
}
