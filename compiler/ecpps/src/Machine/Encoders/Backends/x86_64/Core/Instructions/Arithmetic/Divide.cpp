#include <cstddef>
#include <format>
#include <new>
#include <optional>
#include <span>
#include <tuple>
#include <utility>
#include "../../encoder.h"
#include "CodeGeneration/AbstractNodes.h"
#include "Machine/Encoders/Backends/x86_64/Core/Instructions/Common/CommonOperations.h"
#include "Machine/Encoders/Backends/x86_64/Core/Instructions/Common/MemoryOperations.h"
#include "RuntimeAssert.h"
#include "Shared/RangeCompat.h"

template <>
std::vector<ecpps::ir::abstract::Instruction> ecpps::abi::encoders::x8664::X8664VirtualInstructionEncoder::
     EncoderImplementation<ecpps::ir::abstract::VirtualInstructionType::Division>(
          const std::vector<ecpps::ir::abstract::VirtualRegister>& registerArray)
{
     using namespace ecpps;
     using namespace ecpps::abi::encoders::x8664;

     runtime_assert(registerArray.size() == 3,
                    std::format("Invalid register array! Specified: {}, expected: [destination, left, right]",
                                registerArray.size()));

     const auto& destination = registerArray[0];
     const auto& left = registerArray[1];
     const auto& right = registerArray[2];

     std::vector<ir::abstract::Instruction> built{};

     if (!this->ImmediateOf(right).has_value()) ecpps::detail::AppendRange(built, this->EnsureMaterialisation(right));

     if (!this->ImmediateOf(left).has_value()) ecpps::detail::AppendRange(built, this->EnsureMaterialisation(left));

     ir::abstract::State newState{};
     newState.type = ir::abstract::StateType::Allocation;
     newState.data.resize(sizeof(values::DivisionRegisters));

     auto& multiplication = *new (newState.data.data()) values::DivisionRegisters{};

     multiplication.parameters = std::make_tuple(left, right);

     this->Redefine(destination, newState);

     if (this->IsMutable(left) || this->IsMutable(right) || this->IsMutable(destination))
     {
          ecpps::detail::AppendRange(built, this->EnsureMaterialisation(destination));
     }

     return built;
}

template <>
ecpps::abi::encoders::x8664::MaterialisationOutcome ecpps::abi::encoders::x8664::X8664VirtualInstructionEncoder::
     MaterialisationImplementation<ecpps::ir::abstract::VirtualInstructionType::Division>(
          const ecpps::ir::abstract::VirtualRegister owner, const std::span<const std::byte> data)
{
     using namespace ecpps;
     using namespace ecpps::abi::encoders::x8664;

     const auto& value = *std::launder(reinterpret_cast<const values::DivisionRegisters*>(data.data()));

     const auto left = std::get<0>(value.parameters);
     const auto right = std::get<1>(value.parameters);

     constexpr auto rax = RegisterIndex::Rax;
     constexpr auto rdx = RegisterIndex::Rdx;

     const Width width = MapWidth(this->GetVRM().GetWidth(owner));

     const auto leftImmediate = this->ImmediateOf(left);
     const auto rightImmediate = this->ImmediateOf(right);

     std::vector<ir::abstract::Instruction> built{};

     if (!leftImmediate.has_value() && this->IsSpilled(left))
          ecpps::detail::AppendRange(built, this->EnsureMaterialisation(left));
     if (!rightImmediate.has_value() && this->IsSpilled(right))
          ecpps::detail::AppendRange(built, this->EnsureMaterialisation(right));

     RegisterIndex sourceRegister{};
     std::optional<ScratchRegister> divisorScratch{};

     if (rightImmediate.has_value())
     {
          {
               ScopedRegisterLocks lock{this->_lockedRegisters};
               lock.Acquire(rax, rdx);
               divisorScratch.emplace(this->_registerAllocator);
          }
          sourceRegister = divisorScratch->Register();
          built.push_back(BuildMov(width, RegisterOperand{sourceRegister}, IntegerOperand{*rightImmediate}));
     }
     else
     {
          sourceRegister = this->PhysicalRegisterOf(right);
     }

     if (sourceRegister == rax || sourceRegister == rdx)
     {
          const RegisterIndex originalRegister = sourceRegister;
          {
               ScopedRegisterLocks lock{this->_lockedRegisters};
               lock.Acquire(rax, rdx);
               divisorScratch.emplace(this->_registerAllocator);
          }
          sourceRegister = divisorScratch->Register();
          built.push_back(BuildMov(width, RegisterOperand{sourceRegister}, RegisterOperand{originalRegister}));
     }

     RegisterIndex leftRegister{};

     if (leftImmediate.has_value())
     {
          leftRegister = rax;
     }
     else
     {
          leftRegister = this->PhysicalRegisterOf(left);
     }

     std::optional<ScratchRegister> leftScratch{};
     if (leftRegister == rdx)
     {
          {
               ScopedRegisterLocks lock{this->_lockedRegisters};
               lock.Acquire(rax, rdx);
               leftScratch.emplace(this->_registerAllocator);
          }
          const RegisterIndex temporary = leftScratch->Register();
          built.push_back(BuildMov(width, RegisterOperand{temporary}, RegisterOperand{leftRegister}));

          leftRegister = temporary;
     }

     if (!this->IsClobberable(rax)) ecpps::detail::AppendRange(built, this->ClearRegister(rax, owner));
     if (!this->IsClobberable(rdx)) ecpps::detail::AppendRange(built, this->ClearRegister(rdx, owner));

     this->_registerAllocator.Prefer(rax);
     const RegisterIndex destinationRegister = this->_registerAllocator.Allocate(owner);
     this->_registerAllocator.ClearPreference();
     runtime_assert(destinationRegister == rax, "Division result must be allocated to RAX");

     if (leftImmediate.has_value())
     {
          built.push_back(BuildMov(width, RegisterOperand{rax}, IntegerOperand{*leftImmediate}));
     }
     else if (leftRegister != rax)
     {
          built.push_back(BuildMov(width, RegisterOperand{rax}, RegisterOperand{leftRegister}));
     }

     built.push_back(BuildBinaryXor(width, RegisterOperand{rdx}, RegisterOperand{rdx}));
     built.push_back(BuildDiv(width, RegisterOperand{sourceRegister}));

     const auto leftRemainingUses = this->ConsumeUse(left);

     if (!leftImmediate.has_value() && leftRemainingUses == 0 && !this->IsMutable(left) && leftRegister != rax)
     {
          this->ReleaseRegister(left);
     }

     this->DereferenceAndMaybeFree(right);

     return {.instructions = std::move(built), .assignedRegister = destinationRegister};
}
