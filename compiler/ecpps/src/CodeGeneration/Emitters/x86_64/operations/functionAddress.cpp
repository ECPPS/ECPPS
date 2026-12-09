#include <cstddef>
#include <utility>
#include <vector>
#include "../x86_64.h"
#include "CodeGeneration/Emitters/x86_64/Opcodes.h"
#include "Machine/Encoders/Backends/x86_64/Core/encoder.h"
#include "RuntimeAssert.h"

using namespace ecpps::abi::encoders::x8664;
using namespace ecpps::codegen::x86_64;

std::vector<std::byte> ecpps::codegen::emitters::X8664Emitter::EmitFunctionAddress(
     const ir::abstract::DynamicBytecode& description)
{
     runtime_assert(description.size() == sizeof(FunctionAddressInstruction), "Invalid function address instruction");
     const auto& address = *std::launder(reinterpret_cast<const FunctionAddressInstruction*>(description.data()));
     runtime_assert(address.scope != nullptr, "Function address references an invalid function");
     this->_functionAddressPatches.push_back({
          .instructionOffset = this->_currentInstructionBase,
          .function = address.scope,
     });
     return GenerateLea(Width::W64, std::to_underlying(address.destination.index), MemBase(Rip));
}
