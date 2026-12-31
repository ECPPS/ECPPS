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
     EncoderImplementation<ecpps::ir::abstract::VirtualInstructionType::BitwiseNot>(
          const std::vector<ecpps::ir::abstract::VirtualRegister>& registerArray)
{
     std::vector<ecpps::ir::abstract::Instruction> built{};

     runtime_assert(
          registerArray.size() == 2,
          std::format("Invalid register array! Specified: {}, expected: [destination, operand]", registerArray.size()));

     const auto& destination = registerArray[0];
     const auto& operand = registerArray[1];

     runtime_assert(!this->IsLargeObject(operand) && !this->IsLargeObject(destination),
                    "Binary complement operands must fit in registers");

     if (!this->ImmediateOf(operand).has_value()) ecpps::detail::AppendRange(built, EnsureMaterialisation(operand));

     ir::abstract::State newState{};
     newState.type = ir::abstract::StateType::Allocation;

     newState.data.resize(sizeof(values::BitwiseNotRegisters));
     values::BitwiseNotRegisters& complementValue = *new (newState.data.data()) values::BitwiseNotRegisters{};
     complementValue.parameters = std::make_tuple(operand);
     this->Redefine(destination, newState);

     if (this->IsMutable(operand) || this->IsMutable(destination))
          ecpps::detail::AppendRange(built, EnsureMaterialisation(destination));

     return built;
}

template <>
ecpps::abi::encoders::x8664::MaterialisationOutcome ecpps::abi::encoders::x8664::X8664VirtualInstructionEncoder::
     MaterialisationImplementation<ecpps::ir::abstract::VirtualInstructionType::BitwiseNot>(
          const ecpps::ir::abstract::VirtualRegister owner, const std::span<const std::byte> data)
{
     const values::BitwiseNotRegisters& complementValue =
          *std::launder(reinterpret_cast<const values::BitwiseNotRegisters*>(data.data()));
     const auto operand = std::get<0>(complementValue.parameters);

     const Width width = MapWidth(this->GetVRM().GetWidth(owner));
     const auto operandImmediate = this->ImmediateOf(operand);

     std::vector<ecpps::ir::abstract::Instruction> built{};
     RegisterIndex destinationRegister{};

     if (operandImmediate.has_value())
     {
          std::ignore = this->ConsumeUse(operand);
          destinationRegister = this->_registerAllocator.Allocate(owner);
          built.push_back(BuildMov(width, RegisterOperand{destinationRegister}, IntegerOperand{*operandImmediate}));
     }
     else
     {
          const RegisterIndex operandRegister = this->PhysicalRegisterOf(operand);
          const auto operandRemainingUses = this->ConsumeUse(operand);

          if (operandRemainingUses == 0 && !this->IsMutable(operand))
          {
               this->TransferRegister(operand, owner);
               destinationRegister = operandRegister;
          }
          else
          {
               destinationRegister = this->_registerAllocator.Allocate(owner);
               built.push_back(BuildMov(width, RegisterOperand{destinationRegister}, RegisterOperand{operandRegister}));
               if (operandRemainingUses == 0) this->ReleaseRegister(operand);
          }
     }

     built.push_back(BuildBitwiseNot(width, RegisterOperand{destinationRegister}));

     return {.instructions = std::move(built), .assignedRegister = destinationRegister};
}
