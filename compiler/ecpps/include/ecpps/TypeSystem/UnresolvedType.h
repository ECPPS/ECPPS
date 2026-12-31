#pragma once
#include <utility>
#include <ecpps/TypeSystem/TypeBase.h>

namespace ecpps::typeSystem
{
     class UnresolvedType final : public TypeBase
     {
     public:
          explicit UnresolvedType(std::string name) : TypeBase(std::move(name))
          {
          }

          [[nodiscard]] std::string RawName(void) const override
          {
               return Name();
          }
          [[nodiscard]] TypeTraits Traits(void) const noexcept override
          {
               return TypeTraits{TypeTraitEnum::Incomplete};
          }
          [[nodiscard]] bool IsComplete(void) const noexcept override
          {
               return false;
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
               if (this == other) return ConversionSequence{SBOVector<ConversionSequence::ConversionKind>{}};
               return ConversionSequence{std::nullopt};
          }
          [[nodiscard]] NonowningTypePointer CommonWith(NonowningTypePointer other) const override
          {
               return this == other ? this : nullptr;
          }
          [[nodiscard]] bool operator==(NonowningTypePointer other) const noexcept override
          {
               return this == other;
          }
     };

} // namespace ecpps::typeSystem
