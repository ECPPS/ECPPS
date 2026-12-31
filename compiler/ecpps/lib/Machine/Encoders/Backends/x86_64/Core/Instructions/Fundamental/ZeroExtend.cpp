#include <CodeGeneration/AbstractNodes.h>
#include <Shared/RangeCompat.h>
#include <ecpps/utilitieslib/RuntimeAssert.h>
#include <cstddef>
#include <format>
#include <new>
#include <optional>
#include <span>
#include <tuple>
#include "Backends/x86_64/Core/Instructions/Common/CommonOperations.h"
#include "Backends/x86_64/Core/encoder.h"

template <>
std::vector<ecpps::ir::abstract::Instruction> ecpps::abi::encoders::x8664::X8664VirtualInstructionEncoder::
     EncoderImplementation<ecpps::ir::abstract::VirtualInstructionType::ZeroExtension>(
          const std::vector<ecpps::ir::abstract::VirtualRegister>& registerArray)
{
     std::vector<ecpps::ir::abstract::Instruction> built{};

     runtime_assert(
          registerArray.size() == 2,
          std::format("Invalid register array! Specified: {}, expected: [destination, source]", registerArray.size()));

     const auto& destination = registerArray[0];
     const auto& source = registerArray[1];

     if (!this->ImmediateOf(source).has_value() && !this->IsSpilled(source))
          ecpps::detail::AppendRange(built, EnsureMaterialisation(source));

     ir::abstract::State newState{};
     newState.type = ir::abstract::StateType::Allocation;

     newState.data.resize(sizeof(values::ZeroExtendToRegister));
     values::ZeroExtendToRegister& copyValue = *new (newState.data.data()) values::ZeroExtendToRegister{};
     copyValue.parameters = std::make_tuple(destination, source);
     this->Redefine(destination, newState);

     if (this->IsMutable(destination) || this->IsMutable(source))
          ecpps::detail::AppendRange(built, EnsureMaterialisation(destination));

     return built;
}

template <>
ecpps::abi::encoders::x8664::MaterialisationOutcome ecpps::abi::encoders::x8664::X8664VirtualInstructionEncoder::
     MaterialisationImplementation<ecpps::ir::abstract::VirtualInstructionType::ZeroExtension>(
          const ecpps::ir::abstract::VirtualRegister owner, const std::span<const std::byte> data)
{
     const values::ZeroExtendToRegister& copyValue =
          *std::launder(reinterpret_cast<const values::ZeroExtendToRegister*>(data.data()));
     const auto virtualSource = std::get<1>(copyValue.parameters);

     const Width sourceWidth = MapWidth(this->GetVRM().GetWidth(virtualSource));
     const Width destinationWidth = MapWidth(this->GetVRM().GetWidth(owner));

     if (const auto immediate = this->ImmediateOf(virtualSource))
     {
          const auto bits = std::to_underlying(sourceWidth);
          const auto extended = bits == 64 ? *immediate : *immediate & ((std::uint64_t{1} << bits) - 1);
          const auto reg = this->_registerAllocator.Allocate(owner);
          this->DereferenceAndMaybeFree(virtualSource);
          return {
               .instructions = {BuildMov(destinationWidth, RegisterOperand{reg}, IntegerOperand{extended})},
               .assignedRegister = reg,
          };
     }

     if (this->IsSpilled(virtualSource))
     {
          const auto slot = this->EnsureStackSlot(virtualSource);
          const RegisterIndex destinationRegister = this->_registerAllocator.Allocate(owner);
          const auto remainingUses = this->ConsumeUse(virtualSource);
          if (remainingUses == 0) this->ReleaseRegister(virtualSource);

          return {
               .instructions = {BuildMovzx(destinationWidth, sourceWidth, RegisterOperand{destinationRegister}, slot)},
               .assignedRegister = destinationRegister,
          };
     }

     const RegisterIndex sourceRegister = this->PhysicalRegisterOf(virtualSource);
     const auto remainingUses = this->ConsumeUse(virtualSource);

     RegisterIndex destinationRegister{};

     if (remainingUses == 0 && !this->IsMutable(virtualSource))
     {
          this->TransferRegister(virtualSource, owner);
          destinationRegister = sourceRegister;
     }
     else
     {
          destinationRegister = this->_registerAllocator.Allocate(owner);
          if (remainingUses == 0) this->ReleaseRegister(virtualSource);
     }

     return {
          .instructions =
               {
                    BuildMovzx(destinationWidth, sourceWidth, RegisterOperand{destinationRegister},
                               RegisterOperand{sourceRegister}),
               },
          .assignedRegister = destinationRegister,
     };
}
