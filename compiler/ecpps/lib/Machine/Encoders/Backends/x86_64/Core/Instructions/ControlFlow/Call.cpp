#include <format>
#include <ranges>
#include <utility>
#include "Backends/x86_64/Core/encoder.h"
#include <CodeGeneration/AbstractNodes.h>
#include <Machine/Encoders/API/Target.h>
#include <ecpps/utilitieslib/RuntimeAssert.h>
#include <Shared/RangeCompat.h>

std::vector<ecpps::ir::abstract::Instruction> ecpps::abi::encoders::x8664::X8664VirtualInstructionEncoder::
     PrepareForCall(void)
{
     std::vector<ir::abstract::Instruction> built{};
     const auto& platform = *this->_target->platform;

     for (const auto& cell : this->_registerAllocator.Snapshot())
     {
          if (!cell.owner.has_value()) continue;
          if (platform.IsCalleeSaved(std::to_underlying(cell.reg))) continue;

          const auto uses = this->_remainingUses.find(cell.owner->index);
          if (uses == this->_remainingUses.end() || uses->second == 0)
          {
               this->_registerAllocator.Free(*cell.owner);
               this->GetVRM().ClearMaterialisation(*cell.owner);
               continue;
          }
          ecpps::detail::AppendRange(built, this->Evict(*cell.owner));
     }
     return built;
}

void ecpps::abi::encoders::x8664::X8664VirtualInstructionEncoder::ReleaseArgumentRegisters(void)
{
     const auto& platform = *this->_target->platform;
     for (const auto i : std::views::iota(0uz, platform.IntegerParameterRegisterCount()))
          this->Unlock(static_cast<RegisterIndex>(platform.IntegerParameterRegisterIndex(i)));
}

void ecpps::abi::encoders::x8664::X8664VirtualInstructionEncoder::EmitIndirectCall(
     std::vector<ir::abstract::Instruction>& built, const std::size_t functionIndex,
     const ir::abstract::VirtualRegister target)
{
     ecpps::detail::AppendRange(built, this->EnsureMaterialisation(target));
     const auto reg = this->PhysicalRegisterOf(target);
     if (this->ConsumeUse(target) == 0) this->ReleaseRegister(target);
     else if (!this->_target->platform->IsCalleeSaved(std::to_underlying(reg)))
          ecpps::detail::AppendRange(built, this->Evict(target));
     built.push_back(BuildCallIndirect(functionIndex, reg));
}

template <>
std::vector<ecpps::ir::abstract::Instruction> ecpps::abi::encoders::x8664::X8664VirtualInstructionEncoder::
     EncoderImplementation<ecpps::ir::abstract::VirtualInstructionType::Call>(
          const std::vector<ecpps::ir::abstract::VirtualRegister>& registerArray)
{
     runtime_assert(registerArray.size() == 1 || registerArray.size() == 2,
                    std::format("Invalid register array! Specified: {}, expected: [index] or [index, target]",
                                registerArray.size()));

     auto built = this->PrepareForCall();
     if (registerArray.size() == 1) built.push_back(BuildCall(registerArray[0].index));
     else
          this->EmitIndirectCall(built, registerArray[0].index, registerArray[1]);
     this->ReleaseArgumentRegisters();
     return built;
}
