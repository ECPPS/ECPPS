#include <format>
#include <new>
#include <span>
#include <tuple>
#include <vector>
#include "Backends/x86_64/Core/encoder.h"
#include <CodeGeneration/AbstractNodes.h>
#include "Backends/x86_64/Core/Instructions/Common/CommonOperations.h"
#include <ecpps/utilitieslib/RuntimeAssert.h>
#include <Shared/RangeCompat.h>

template <>
std::vector<ecpps::ir::abstract::Instruction> ecpps::abi::encoders::x8664::X8664VirtualInstructionEncoder::
     EncoderImplementation<ecpps::ir::abstract::VirtualInstructionType::LoadFunctionAddress>(
          const std::vector<ecpps::ir::abstract::VirtualRegister>& registerArray)
{
     runtime_assert(registerArray.size() == 2,
                    std::format("Invalid register array! Specified: {}, expected: [destination, function]",
                                registerArray.size()));
     const auto& destination = registerArray[0];
     ir::abstract::State newState{};
     newState.type = ir::abstract::StateType::Allocation;
     newState.data.resize(sizeof(values::FunctionAddress));
     values::FunctionAddress& functionAddress = *new (newState.data.data()) values::FunctionAddress{};
     functionAddress.parameters = std::make_tuple(registerArray[1].index);
     this->Redefine(destination, newState);

     return this->IsMutable(destination) ? this->EnsureMaterialisation(destination)
                                         : std::vector<ir::abstract::Instruction>{};
}

template <>
ecpps::abi::encoders::x8664::MaterialisationOutcome ecpps::abi::encoders::x8664::X8664VirtualInstructionEncoder::
     MaterialisationImplementation<ecpps::ir::abstract::VirtualInstructionType::LoadFunctionAddress>(
          const ecpps::ir::abstract::VirtualRegister owner, const std::span<const std::byte> data)
{
     const auto& functionAddress = *std::launder(reinterpret_cast<const values::FunctionAddress*>(data.data()));
     const auto functionIndex = std::get<0>(functionAddress.parameters);
     const auto destination = this->_registerAllocator.Allocate(owner);
     return {
          .instructions = {BuildFunctionAddress(destination, functionIndex)},
          .assignedRegister = destination,
     };
}
