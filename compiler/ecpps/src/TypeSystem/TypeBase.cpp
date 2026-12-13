#include "TypeBase.h"
#include <memory>
#include "ArithmeticTypes.h"
#include "ClassType.h"
#include "CompoundTypes.h"

template <>
bool ecpps::typeSystem::TypeRelationshipChecker<ecpps::typeSystem::TypeRelationship::Similar>::operator()(
     const NonowningTypePointer left, const NonowningTypePointer right) noexcept
{
     if (left == nullptr || right == nullptr) return false;
     if (left == right) return true;

     if (left->CastTo<VoidType>() != nullptr) return right->CastTo<VoidType>() != nullptr;
     if (left->CastTo<NullptrType>() != nullptr) return right->CastTo<NullptrType>() != nullptr;
     if (const auto* character = left->CastTo<CharacterType>())
     {
          const auto* other = right->CastTo<CharacterType>();
          return other != nullptr && character->IsPlainChar() == other->IsPlainChar() &&
                 character->Sign() == other->Sign();
     }
     if (right->CastTo<CharacterType>() != nullptr) return false;

     const auto* leftIntegral = left->CastTo<IntegralType>();
     const auto* rightIntegral = right->CastTo<IntegralType>();
     if (leftIntegral != nullptr || rightIntegral != nullptr)
          return leftIntegral != nullptr && rightIntegral != nullptr && leftIntegral->Sign() == rightIntegral->Sign() &&
                 leftIntegral->Kind() == rightIntegral->Kind() && IsBoolean(left) == IsBoolean(right);

     const auto* leftClass = left->CastTo<ClassType>();
     const auto* rightClass = right->CastTo<ClassType>();
     if (leftClass != nullptr || rightClass != nullptr)
          return leftClass != nullptr && rightClass != nullptr && leftClass->Info().id == rightClass->Info().id;

     const auto* leftPointer = left->CastTo<PointerType>();
     const auto* rightPointer = right->CastTo<PointerType>();
     if (leftPointer != nullptr || rightPointer != nullptr)
          return leftPointer != nullptr && rightPointer != nullptr &&
                 IsSimilar(leftPointer->BaseType(), rightPointer->BaseType());

     const auto* leftArray = left->CastTo<ArrayType>();
     const auto* rightArray = right->CastTo<ArrayType>();

     return leftArray != nullptr && rightArray != nullptr && leftArray->ElementCount() == rightArray->ElementCount() &&
            IsSimilar(leftArray->ElementType(), rightArray->ElementType());
}

template <>
bool ecpps::typeSystem::TypeRelationshipChecker<ecpps::typeSystem::TypeRelationship::ReferenceRelated>::operator()(
     const NonowningTypePointer left, const NonowningTypePointer right) noexcept
{
     // TODO: Base classes
     return IsSimilar(left, right);
}

template <>
bool ecpps::typeSystem::TypeRelationshipChecker<ecpps::typeSystem::TypeRelationship::ReferenceCompatible>::operator()(
     NonowningTypePointer from, NonowningTypePointer to) noexcept
{
     if (!IsSimilar(from, to)) return false;

     bool isConstPath = true;
     while (to != from)
     {
          if (const auto* array = to->CastTo<ArrayType>())
          {
               to = array->ElementType();
               from = from->CastTo<ArrayType>()->ElementType();
               continue;
          }

          const auto* target = to->CastTo<QualifiedType>();
          const auto* source = from->CastTo<QualifiedType>();

          if (target == nullptr || source == nullptr) return false;

          if (target->qualifiers() != source->qualifiers())
          {
               if (!isConstPath || (source->IsConst() && !target->IsConst()) ||
                   (source->IsVolatile() && !target->IsVolatile()))
                    return false;
          }
          const auto* pointer = to->CastTo<PointerType>();
          if (pointer == nullptr) break;

          isConstPath = isConstPath && target->IsConst();
          to = pointer->BaseType();
          from = from->CastTo<PointerType>()->BaseType();
     }
     return true;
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
