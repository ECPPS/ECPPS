#include <Diagnostics/Diagnostics.h>
#include <TypeSystem/ArithmeticTypes.h>
#include <TypeSystem/ClassType.h>
#include <TypeSystem/CompoundTypes.h>
#include <TypeSystem/TypeBase.h>
#include <algorithm>
#include <memory>
#include <ranges>

std::vector<ecpps::typeSystem::QualificationDecomposition> ecpps::typeSystem::QualificationDecompositions(
     NonowningTypePointer type)
{
     std::vector<QualificationDecomposition> decompositions{};
     if (type == nullptr) return decompositions;

     QualificationDecomposition decomposition{};
     const auto* current = type;
     const auto* qualified = current->CastTo<QualifiedType>();
     decomposition.qualifiers.push_back(qualified != nullptr ? qualified->qualifiers() : Qualifiers::None);
     decomposition.unqualifiedType = current;
     decompositions.push_back(decomposition);

     while (true)
     {
          if (const auto* pointer = current->CastTo<PointerType>())
          {
               decomposition.pointerAndArrayTypes.push_back(current);
               current = pointer->BaseType();
               qualified = current->CastTo<QualifiedType>();
               decomposition.qualifiers.push_back(qualified != nullptr ? qualified->qualifiers() : Qualifiers::None);
          }
          else if (const auto* array = current->CastTo<ArrayType>())
          {
               decomposition.pointerAndArrayTypes.push_back(current);
               current = array->ElementType();
               qualified = current->CastTo<QualifiedType>();
               const auto qualifiers = qualified != nullptr ? qualified->qualifiers() : Qualifiers::None;
               decomposition.qualifiers.back() = qualifiers;
               decomposition.qualifiers.push_back(qualifiers);
          }
          else
               break;

          if (trace::Settings().stalls && std::ranges::contains(decomposition.pointerAndArrayTypes, current))
               IssueICE("cyclic pointer or array type in qualification decomposition");
          decomposition.unqualifiedType = current;
          decompositions.push_back(decomposition);
     }
     return decompositions;
}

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
     NonowningTypePointer left, NonowningTypePointer right) noexcept
{
     const auto targetDecompositions = QualificationDecompositions(left);
     const auto sourceDecompositions = QualificationDecompositions(right);
     if (targetDecompositions.empty() || targetDecompositions.size() != sourceDecompositions.size()) return false;

     const auto& target = targetDecompositions.back();
     const auto& source = sourceDecompositions.back();
     if (target.pointerAndArrayTypes.size() != source.pointerAndArrayTypes.size() ||
         !IsSimilar(target.unqualifiedType, source.unqualifiedType))
          return false;

     const bool sameDecomposition =
          std::ranges::all_of(std::views::zip(target.pointerAndArrayTypes, source.pointerAndArrayTypes),
                              [](const auto& component)
                              {
                                   const NonowningTypePointer targetType = std::get<0>(component);
                                   const NonowningTypePointer sourceType = std::get<1>(component);
                                   const auto* targetPointer = targetType->CastTo<PointerType>();
                                   const auto* sourcePointer = sourceType->CastTo<PointerType>();
                                   if ((targetPointer == nullptr) != (sourcePointer == nullptr)) return false;
                                   if (targetPointer != nullptr) return true;
                                   return targetType->CastTo<ArrayType>()->ElementCount() ==
                                          sourceType->CastTo<ArrayType>()->ElementCount();
                              });
     if (!sameDecomposition) return false;

     return std::ranges::all_of(std::views::iota(0uz, target.qualifiers.size()),
                                [&target, &source](const std::size_t index)
                                {
                                     const auto sourceQualifiers = std::to_underlying(source.qualifiers[index]);
                                     const auto targetQualifiers = std::to_underlying(target.qualifiers[index]);
                                     if ((sourceQualifiers & targetQualifiers) != sourceQualifiers) return false;
                                     if (index == 0 || sourceQualifiers == targetQualifiers) return true;
                                     return std::ranges::all_of(
                                          std::views::iota(0uz, index),
                                          [&target](const std::size_t inner)
                                          {
                                               return (std::to_underlying(target.qualifiers[inner]) &
                                                       std::to_underlying(Qualifiers::Const)) != 0;
                                          });
                                });
}

ecpps::typeSystem::NonowningTypePointer ecpps::typeSystem::VoidType::CommonWith(
     typeSystem::NonowningTypePointer other) const
{
     return IsIncomplete(other) ? ecpps::typeSystem::g_void.get() : nullptr;
}

bool ecpps::typeSystem::VoidType::operator==(const typeSystem::NonowningTypePointer other) const noexcept
{
     return other->RawName() == "void";
}

bool ecpps::typeSystem::TypeBase::operator==(const typeSystem::NonowningTypePointer other) const noexcept
{
     return this->RawName() == other->RawName();
}
