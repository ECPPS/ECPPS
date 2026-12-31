#pragma once
#include <ecpps/TypeSystem/Entities.h>
#include <ecpps/utilitieslib/RuntimeAssert.h>
#include <ecpps/utilitieslib/SBOVector.h>
#include <bitset>
#include <cstdint>
#include <format>
#include <initializer_list>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace ecpps::typeSystem
{
     constexpr std::size_t CharWidth = 8; // implementation-defined property

     enum struct TypeKind : std::uint_fast8_t
     {
          Char,
          Short,
          Int,
          Long,
          LongLong,
     };

     enum struct TypeTraitEnum : std::uint_fast8_t
     {
          ImplicitLifetime,
          Arithmetic,
          Integral,
          FloatingPoint,
          Literal,
          TriviallyCopyable,
          Character,
          Incomplete,
          Boolean,
          Pointer,
          Scalar,
          Reference,
          Object,
          Array,
          Class,
          Union,

          Count,
     };

     struct ConversionSequence
     {
          enum struct ConversionKind : std::uint_fast8_t
          {
               LvalueToRValue = 16,
               ArrayToPointer = 15,
               FunctionToPointer = 14,
               Materialisation = 13,
               QualifierConversion = 12,
               IntegralPromotion = 11,
               FloatingPointPromotion = 10,
               IntegralConversion = 9,
               FloatingPointConversion = 8,
               FloatingIntegralConversion = 7,
               PointerConversion = 6,
               MemberFunctionConversion = 5,
               FunctionPointerConversion = 4,
               BooleanConversion = 3,
               UserDefined = 2,
               Ellipsis = 1, // Variadic function (worst match)
          };

          explicit ConversionSequence(const std::optional<SBOVector<ConversionKind>>& sequence,
                                      std::optional<std::string> rejectionReason = std::nullopt)
              : _isValid(sequence.has_value()),
                _sequence(this->_isValid ? sequence.value() : SBOVector<ConversionKind>{}),
                _rejectionReason(std::move(rejectionReason))
          {
          }
          [[nodiscard]] bool IsValid(void) const noexcept
          {
               return this->_isValid;
          }
          [[nodiscard]] const SBOVector<ConversionKind>& Sequence(void) const noexcept
          {
               return this->_sequence;
          }
          [[nodiscard]] bool SameAs(void) const noexcept
          {
               return this->_isValid && this->_sequence.Size() == 0;
          }

     private:
          bool _isValid;
          SBOVector<ConversionKind> _sequence{};
          std::optional<std::string> _rejectionReason{};
     };

     struct TypeTraits
     {
          constexpr explicit TypeTraits(void) = default;
          constexpr TypeTraits(std::initializer_list<TypeTraitEnum> traits)
          {
               for (const auto trait : traits) Set(trait);
          }
          [[nodiscard]] constexpr bool Has(TypeTraitEnum trait) const noexcept
          {
               return this->_traits.test(static_cast<std::size_t>(trait));
          }
          void Set(const TypeTraitEnum trait)
          {
               this->_traits.set(static_cast<std::size_t>(trait));
          }
          void Remove(const TypeTraitEnum trait)
          {
               this->_traits.reset(static_cast<std::size_t>(trait));
          }

     private:
          std::bitset<static_cast<std::size_t>(TypeTraitEnum::Count)> _traits{};
     };

     struct TypePointerHash;
     struct TypePointerEqual;

     /// <summary>
     /// Base type construct
     /// N4950/6.8.1 [basic.types.general]
     /// Note 1 : 6.8 and the subclauses thereof impose requirements on implementations regarding the representation of
     /// types. There are two kinds of types : fundamental types and compound types. Types describe objects(6.7.2),
     /// references(9.3.4.3), or functions(9.3.4.6).- end note]
     /// </summary>
     class TypeBase : ir::Entity
     {
     public:
          explicit TypeBase(std::string name) : ir::Entity(ir::EntityKind::Type, std::move(name))
          {
          }
          [[nodiscard]] const std::string& Name(void) const noexcept
          {
               runtime_assert(this->ir::Entity::Name().has_value(), "Nameless types don't exist");
               return this->ir::Entity::Name().value();
          }
          [[nodiscard]] virtual std::string RawName(void) const = 0;

          [[nodiscard]] virtual TypeTraits Traits(void) const noexcept = 0;
          [[nodiscard]] virtual bool IsComplete(void) const noexcept
          {
               return true;
          }

          /// <summary>
          /// Returns size in bytes. For references, returns the size of the object
          /// </summary>
          [[nodiscard]] virtual std::size_t Size(void) const noexcept = 0;
          /// <summary>
          /// Returns width in bits. For non-integral types, this is Size() * bits-in-byte
          /// </summary>
          [[nodiscard]] virtual std::size_t Width(void) const noexcept
          {
               return Size() * CharWidth;
          }
          /// <summary>
          /// Returns alignment in bytes. For references, returns the alignment of the object
          /// </summary>
          [[nodiscard]] virtual std::size_t Alignment(void) const noexcept = 0;

          [[nodiscard]] virtual ConversionSequence CompareTo(const TypeBase* other) const = 0;
          /// <summary>
          /// Get the common type between 2 types. Returns nullptr if no common type is found.
          /// </summary>
          /// <param name="other"></param>
          /// <returns></returns>
          [[nodiscard]] virtual const TypeBase* CommonWith(const TypeBase* other) const = 0;
          [[nodiscard]] virtual bool operator==(const TypeBase* other) const noexcept;

          template <typename T>
               requires std::is_base_of_v<TypeBase, T>
          [[nodiscard]] const T* CastTo(void) const noexcept
          {
               return dynamic_cast<const T*>(this);
          }
          template <typename T>
               requires std::is_base_of_v<TypeBase, T>
          [[nodiscard]] T* CastTo(void) noexcept
          {
               return dynamic_cast<T*>(this);
          }

          [[nodiscard]] std::string ToString(void) const override
          {
               return std::format("'{}' aka '{}'", this->Name(), this->RawName());
          }

     private:
          friend struct TypePointerHash;
          friend struct TypePointerEqual;
     };

     struct TypeId
     {
          std::uint32_t value{};
          auto operator<=>(const TypeId&) const = default;
     };
     using OwningTypePointer = std::unique_ptr<TypeBase>;
     using NonowningTypePointer = const TypeBase*;

#define TraitCheckerFunction(traitName)                                                                                \
     [[nodiscard]] constexpr bool Is##traitName(const ::ecpps::typeSystem::NonowningTypePointer type)                  \
     {                                                                                                                 \
          return type->Traits().Has(TypeTraitEnum::traitName);                                                         \
     }

     TraitCheckerFunction(ImplicitLifetime);
     TraitCheckerFunction(Arithmetic);
     TraitCheckerFunction(Integral);
     TraitCheckerFunction(FloatingPoint);
     TraitCheckerFunction(Literal);
     TraitCheckerFunction(TriviallyCopyable);
     TraitCheckerFunction(Character);
     TraitCheckerFunction(Incomplete);
     TraitCheckerFunction(Boolean);
     TraitCheckerFunction(Pointer);
     TraitCheckerFunction(Reference);
     TraitCheckerFunction(Scalar);
     TraitCheckerFunction(Array);
     TraitCheckerFunction(Object);

#undef TraitCheckerFunction

     enum struct TypeRelationship : std::uint8_t
     {
          Similar,
          ReferenceRelated,
          ReferenceCompatible,
     };

     template <TypeRelationship Relationship> struct TypeRelationshipChecker
     {
          [[nodiscard]] static bool operator()(NonowningTypePointer left, NonowningTypePointer right) noexcept;
     };

     template <>
     bool TypeRelationshipChecker<TypeRelationship::Similar>::operator()(NonowningTypePointer left,
                                                                         NonowningTypePointer right) noexcept;
     template <>
     bool TypeRelationshipChecker<TypeRelationship::ReferenceRelated>::operator()(NonowningTypePointer left,
                                                                                  NonowningTypePointer right) noexcept;
     template <>
     bool TypeRelationshipChecker<TypeRelationship::ReferenceCompatible>::operator()(
          NonowningTypePointer left, NonowningTypePointer right) noexcept;

     inline constexpr TypeRelationshipChecker<TypeRelationship::Similar> IsSimilar{};
     inline constexpr TypeRelationshipChecker<TypeRelationship::ReferenceRelated> IsReferenceRelated{};
     inline constexpr TypeRelationshipChecker<TypeRelationship::ReferenceCompatible> IsReferenceCompatible{};

     struct TypePointerHash
     {
          using is_transparent = void;

          std::size_t operator()(const OwningTypePointer& ptr) const noexcept
          {
               return std::hash<std::string>{}(ptr->RawName());
          }

          std::size_t operator()(const NonowningTypePointer& ptr) const noexcept
          {
               return std::hash<std::string>{}(ptr->RawName());
          }
          std::size_t operator()(const std::string& str) const noexcept
          {
               return std::hash<std::string>{}(str);
          }
     };
     struct TypePointerEqual
     {
          using is_transparent = void;

          bool operator()(const OwningTypePointer& lhs, const OwningTypePointer& rhs) const noexcept
          {
               if (lhs == rhs) return true;
               if (!lhs || !rhs) return false;

               return lhs->RawName() == rhs->RawName();
          }

          bool operator()(const NonowningTypePointer& lhs, const NonowningTypePointer& rhs) const noexcept
          {
               if (lhs == rhs) return true;
               if (!lhs || !rhs) return false;

               return lhs->RawName() == rhs->RawName();
          }

          bool operator()(const OwningTypePointer& lhs, const std::string& rhs) const noexcept
          {
               return lhs && lhs->RawName() == rhs;
          }

          bool operator()(const NonowningTypePointer& lhs, const std::string& rhs) const noexcept
          {
               return lhs && lhs->RawName() == rhs;
          }

          bool operator()(const std::string& lhs, const OwningTypePointer& rhs) const noexcept
          {
               return rhs && lhs == rhs->RawName();
          }
     };

     enum struct Qualifiers : std::uint_fast8_t
     {
          None = 0,
          Const = 1u << 0u,
          Volatile = 1u << 1u,
          ConstVolatile = Const | Volatile,
     };

     struct QualificationDecomposition
     {
          std::vector<NonowningTypePointer> pointerAndArrayTypes{};
          std::vector<Qualifiers> qualifiers{};
          NonowningTypePointer unqualifiedType{};
     };

     [[nodiscard]] std::vector<QualificationDecomposition> QualificationDecompositions(NonowningTypePointer type);

     class QualifiedType : public TypeBase
     {
     public:
          explicit QualifiedType(std::string name, const Qualifiers qualifiers)
              : TypeBase(std::move(name)), _qualifiers(qualifiers)
          {
          }

          [[nodiscard]] Qualifiers qualifiers(void) const noexcept // NOLINT(readability-identifier-naming)
          {
               return this->_qualifiers;
          }
          [[nodiscard]] Qualifiers qualifiers( // NOLINT(readability-identifier-naming)
               const Qualifiers newQualifiers) noexcept
          {
               return std::exchange(this->_qualifiers, newQualifiers);
          }

          [[nodiscard]] constexpr bool IsConst(void) const noexcept
          {
               return (std::to_underlying(this->_qualifiers) & std::to_underlying(Qualifiers::Const)) != 0;
          }
          [[nodiscard]] constexpr bool IsVolatile(void) const noexcept
          {
               return (std::to_underlying(this->_qualifiers) & std::to_underlying(Qualifiers::Volatile)) != 0;
          }

     private:
          Qualifiers _qualifiers;
     };

     class VoidType final : public QualifiedType
     {
     public:
          explicit VoidType(std::string name, const Qualifiers qualifiers) : QualifiedType(std::move(name), qualifiers)
          {
          }
          [[nodiscard]] std::string RawName(void) const noexcept override
          {
               std::string built{};
               if (this->IsConst()) built += "const ";
               if (this->IsVolatile()) built += "volatile ";
               return built + "void";
          }

          [[nodiscard]] TypeTraits Traits(void) const noexcept override
          {
               return TypeTraits{TypeTraitEnum::Incomplete};
          }

          [[nodiscard]] std::size_t Size(void) const noexcept override
          {
               return 0;
          }
          [[nodiscard]] std::size_t Alignment(void) const noexcept override
          {
               return 0;
          }

          [[nodiscard]] ConversionSequence CompareTo(NonowningTypePointer other) const override
          {
               return typeid(*other) == typeid(VoidType) // NOLINT
                           ? ConversionSequence{SBOVector<ConversionSequence::ConversionKind>{}}
                           : ConversionSequence{std::nullopt};
          }

          [[nodiscard]] NonowningTypePointer CommonWith(NonowningTypePointer other) const override;
          [[nodiscard]] bool operator==(NonowningTypePointer other) const noexcept final;
     };
} // namespace ecpps::typeSystem
