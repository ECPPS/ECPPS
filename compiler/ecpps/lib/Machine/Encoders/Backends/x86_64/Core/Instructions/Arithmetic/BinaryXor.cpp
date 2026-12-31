#include <CodeGeneration/AbstractNodes.h>
#include <Shared/RangeCompat.h>
#include <ecpps/utilitieslib/RuntimeAssert.h>
#include <cstddef>
#include <format>
#include <new>
#include <optional>
#include <span>
#include <tuple>
#include <utility>
#include "Backends/x86_64/Core/Instructions/Common/CommonOperations.h"
#include "Backends/x86_64/Core/encoder.h"

template <>
std::vector<ecpps::ir::abstract::Instruction> ecpps::abi::encoders::x8664::X8664VirtualInstructionEncoder::
     EncoderImplementation<ecpps::ir::abstract::VirtualInstructionType::BinaryXor>(
          const std::vector<ecpps::ir::abstract::VirtualRegister>& registerArray)
{
     std::vector<ecpps::ir::abstract::Instruction> built{};

     runtime_assert(registerArray.size() == 3,
                    std::format("Invalid register array! Specified: {}, expected: [destination, left, right]",
                                registerArray.size()));

     const auto& destination = registerArray[0];
     const auto& left = registerArray[1];
     const auto& right = registerArray[2];

     runtime_assert(!this->IsLargeObject(left) && !this->IsLargeObject(right) && !this->IsLargeObject(destination),
                    "Xor operands must fit in registers");

     if (!this->ImmediateOf(left).has_value()) ecpps::detail::AppendRange(built, EnsureMaterialisation(left));
     if (!this->ImmediateOf(right).has_value()) ecpps::detail::AppendRange(built, EnsureMaterialisation(right));

     ir::abstract::State newState{};
     newState.type = ir::abstract::StateType::Allocation;

     newState.data.resize(sizeof(values::BinaryXorRegisters));
     values::BinaryXorRegisters& orValue = *new (newState.data.data()) values::BinaryXorRegisters{};
     orValue.parameters = std::make_tuple(left, right);
     this->Redefine(destination, newState);

     if (this->IsMutable(left) || this->IsMutable(right) || this->IsMutable(destination))
          ecpps::detail::AppendRange(built, EnsureMaterialisation(destination));

     return built;
}

template <>
ecpps::abi::encoders::x8664::MaterialisationOutcome ecpps::abi::encoders::x8664::X8664VirtualInstructionEncoder::
     MaterialisationImplementation<ecpps::ir::abstract::VirtualInstructionType::BinaryXor>(
          const ecpps::ir::abstract::VirtualRegister owner, const std::span<const std::byte> data)
{
     const values::BinaryXorRegisters& orValue =
          *std::launder(reinterpret_cast<const values::BinaryXorRegisters*>(data.data()));
     auto accumulator = std::get<0>(orValue.parameters);
     auto other = std::get<1>(orValue.parameters);

     const Width width = MapWidth(this->GetVRM().GetWidth(owner));

     if (this->ImmediateOf(accumulator).has_value() && !this->ImmediateOf(other).has_value())
          std::swap(accumulator, other);

     const auto accumulatorImmediate = this->ImmediateOf(accumulator);
     const auto otherImmediate = this->ImmediateOf(other);

     Operand source{};
     if (otherImmediate.has_value()) source = IntegerOperand{*otherImmediate};
     else
          source = RegisterOperand{this->PhysicalRegisterOf(other)};

     std::vector<ecpps::ir::abstract::Instruction> built{};
     RegisterIndex destinationRegister{};

     if (accumulatorImmediate.has_value())
     {
          std::ignore = this->ConsumeUse(accumulator);
          destinationRegister = this->_registerAllocator.Allocate(owner);
          built.push_back(BuildMov(width, RegisterOperand{destinationRegister}, IntegerOperand{*accumulatorImmediate}));
     }
     else
     {
          const RegisterIndex accumulatorRegister = this->PhysicalRegisterOf(accumulator);
          const auto accumulatorRemainingUses = this->ConsumeUse(accumulator);

          if (accumulatorRemainingUses == 0 && !this->IsMutable(accumulator))
          {
               this->TransferRegister(accumulator, owner);
               destinationRegister = accumulatorRegister;
          }
          else
          {
               destinationRegister = this->_registerAllocator.Allocate(owner);
               built.push_back(
                    BuildMov(width, RegisterOperand{destinationRegister}, RegisterOperand{accumulatorRegister}));
               if (accumulatorRemainingUses == 0) this->ReleaseRegister(accumulator);
          }
     }

     built.push_back(BuildBinaryXor(width, RegisterOperand{destinationRegister}, source));
     this->DereferenceAndMaybeFree(other);

     return {.instructions = std::move(built), .assignedRegister = destinationRegister};
}
