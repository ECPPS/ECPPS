#include "encoder.h"
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <format>
#include <iterator>
#include <new>
#include <optional>
#include <ranges>
#include <span>
#include <tuple>
#include <utility>
#include "CodeGeneration/AbstractNodes.h"
#include "Execution/Context.h"
#include "Execution/Operations.h"
#include "Machine/Encoders/API/Target.h"
#include "Machine/Encoders/Backends/x86_64/Core/Instructions/Common/CommonOperations.h"
#include "Machine/Encoders/Backends/x86_64/Core/Instructions/Common/MemoryOperations.h"
#include "Parsing/Tokeniser.h"
#include "RuntimeAssert.h"
#include "Shared/Diagnostics.h"

[[nodiscard]] static std::string FormatRegister(ecpps::abi::encoders::x8664::RegisterIndex index);

namespace
{
     [[nodiscard]] ecpps::abi::MemberLayoutInput FlatPointerLayout(
          [[maybe_unused]] ecpps::typeSystem::NonowningTypePointer pointerType) noexcept
     {
          return {.size = 8, .alignment = 8};
     }

     [[nodiscard]] const ecpps::ir::SingleAssignRegisterNode* MaterialiseNullPointer(
          const ecpps::typeSystem::NonowningTypePointer type, ecpps::ir::FunctionContext& function,
          ecpps::BumpAllocator& allocator, const ecpps::Location& source,
          std::vector<ecpps::ir::NodePointer>& instructions)
     {
          using namespace ecpps::ir;
          const RegisterPriorityInfo priority{.regClass = RegisterClass::Temporary};
          auto result = SSAPointer{new (allocator) SingleAssignRegisterNode(function.GetNextRegisterIndex(), priority,
                                                                            type->Width(), type->Alignment(), source)};
          const auto* resultPtr = result.get();
          instructions.push_back(NodePointer{new (allocator) SSAImmNode(std::move(result), 0, source)});
          return resultPtr;
     }
} // namespace

ecpps::abi::PointerLayoutQuery ecpps::abi::encoders::x8664::X8664VirtualInstructionEncoder::PointerLayout(void) const
{
     return FlatPointerLayout;
}

ecpps::abi::NullPointerAbi ecpps::abi::encoders::x8664::X8664VirtualInstructionEncoder::NullPointerRepresentation(
     void) const
{
     return {.alignment = 8, .materialise = MaterialiseNullPointer};
}

std::vector<std::string_view> ecpps::abi::encoders::x8664::X8664VirtualInstructionEncoder::PredefinedMacroNames(
     void) const
{
     const std::array layers{this->_target->platform->PlatformMacroNames(), this->_target->platform->AbiMacroNames()};
     const auto macroNames = layers | std::views::join;

     std::vector<std::string_view> result;
     std::ranges::copy(macroNames, std::back_inserter(result));
     return result;
}

extern template std::vector<ecpps::ir::abstract::Instruction> ecpps::abi::encoders::x8664::
     X8664VirtualInstructionEncoder::EncoderImplementation<ecpps::ir::abstract::VirtualInstructionType::Copy>(
          const std::vector<ecpps::ir::abstract::VirtualRegister>& registerArray);
extern template std::vector<ecpps::ir::abstract::Instruction> ecpps::abi::encoders::x8664::
     X8664VirtualInstructionEncoder::EncoderImplementation<ecpps::ir::abstract::VirtualInstructionType::CopyInteger>(
          const std::vector<ecpps::ir::abstract::VirtualRegister>& registerArray);
extern template std::vector<ecpps::ir::abstract::Instruction> ecpps::abi::encoders::x8664::
     X8664VirtualInstructionEncoder::EncoderImplementation<ecpps::ir::abstract::VirtualInstructionType::Add>(
          const std::vector<ecpps::ir::abstract::VirtualRegister>& registerArray);
extern template std::vector<ecpps::ir::abstract::Instruction> ecpps::abi::encoders::x8664::
     X8664VirtualInstructionEncoder::EncoderImplementation<ecpps::ir::abstract::VirtualInstructionType::Return>(
          const std::vector<ecpps::ir::abstract::VirtualRegister>& registerArray);
extern template std::vector<ecpps::ir::abstract::Instruction> ecpps::abi::encoders::x8664::
     X8664VirtualInstructionEncoder::EncoderImplementation<ecpps::ir::abstract::VirtualInstructionType::LeftShift>(
          const std::vector<ecpps::ir::abstract::VirtualRegister>& registerArray);
extern template std::vector<ecpps::ir::abstract::Instruction> ecpps::abi::encoders::x8664::
     X8664VirtualInstructionEncoder::EncoderImplementation<ecpps::ir::abstract::VirtualInstructionType::RightShift>(
          const std::vector<ecpps::ir::abstract::VirtualRegister>& registerArray);
extern template std::vector<ecpps::ir::abstract::Instruction> ecpps::abi::encoders::x8664::
     X8664VirtualInstructionEncoder::EncoderImplementation<ecpps::ir::abstract::VirtualInstructionType::BinaryOr>(
          const std::vector<ecpps::ir::abstract::VirtualRegister>& registerArray);
extern template std::vector<ecpps::ir::abstract::Instruction> ecpps::abi::encoders::x8664::
     X8664VirtualInstructionEncoder::EncoderImplementation<ecpps::ir::abstract::VirtualInstructionType::BinaryAnd>(
          const std::vector<ecpps::ir::abstract::VirtualRegister>& registerArray);
extern template std::vector<ecpps::ir::abstract::Instruction> ecpps::abi::encoders::x8664::
     X8664VirtualInstructionEncoder::EncoderImplementation<ecpps::ir::abstract::VirtualInstructionType::BinaryXor>(
          const std::vector<ecpps::ir::abstract::VirtualRegister>& registerArray);
extern template std::vector<ecpps::ir::abstract::Instruction> ecpps::abi::encoders::x8664::
     X8664VirtualInstructionEncoder::EncoderImplementation<ecpps::ir::abstract::VirtualInstructionType::BitwiseNot>(
          const std::vector<ecpps::ir::abstract::VirtualRegister>& registerArray);
extern template std::vector<ecpps::ir::abstract::Instruction> ecpps::abi::encoders::x8664::
     X8664VirtualInstructionEncoder::EncoderImplementation<
          ecpps::ir::abstract::VirtualInstructionType::ArithmeticNegate>(
          const std::vector<ecpps::ir::abstract::VirtualRegister>& registerArray);
extern template std::vector<ecpps::ir::abstract::Instruction> ecpps::abi::encoders::x8664::
     X8664VirtualInstructionEncoder::EncoderImplementation<ecpps::ir::abstract::VirtualInstructionType::Call>(
          const std::vector<ecpps::ir::abstract::VirtualRegister>& registerArray);
extern template std::vector<ecpps::ir::abstract::Instruction> ecpps::abi::encoders::x8664::
     X8664VirtualInstructionEncoder::EncoderImplementation<ecpps::ir::abstract::VirtualInstructionType::CallWithResult>(
          const std::vector<ecpps::ir::abstract::VirtualRegister>& registerArray);
extern template std::vector<ecpps::ir::abstract::Instruction> ecpps::abi::encoders::x8664::
     X8664VirtualInstructionEncoder::EncoderImplementation<
          ecpps::ir::abstract::VirtualInstructionType::CallWithAggregateResult>(
          const std::vector<ecpps::ir::abstract::VirtualRegister>& registerArray);
extern template std::vector<ecpps::ir::abstract::Instruction> ecpps::abi::encoders::x8664::
     X8664VirtualInstructionEncoder::EncoderImplementation<ecpps::ir::abstract::VirtualInstructionType::CopyParameter>(
          const std::vector<ecpps::ir::abstract::VirtualRegister>& registerArray);
extern template std::vector<ecpps::ir::abstract::Instruction> ecpps::abi::encoders::x8664::
     X8664VirtualInstructionEncoder::EncoderImplementation<ecpps::ir::abstract::VirtualInstructionType::PassArgument>(
          const std::vector<ecpps::ir::abstract::VirtualRegister>& registerArray);
extern template std::vector<ecpps::ir::abstract::Instruction> ecpps::abi::encoders::x8664::
     X8664VirtualInstructionEncoder::EncoderImplementation<
          ecpps::ir::abstract::VirtualInstructionType::ReturnAggregate>(
          const std::vector<ecpps::ir::abstract::VirtualRegister>& registerArray);
extern template std::vector<ecpps::ir::abstract::Instruction> ecpps::abi::encoders::x8664::
     X8664VirtualInstructionEncoder::EncoderImplementation<ecpps::ir::abstract::VirtualInstructionType::ZeroMemory>(
          const std::vector<ecpps::ir::abstract::VirtualRegister>& registerArray);
extern template std::vector<ecpps::ir::abstract::Instruction> ecpps::abi::encoders::x8664::
     X8664VirtualInstructionEncoder::EncoderImplementation<ecpps::ir::abstract::VirtualInstructionType::CopyFromData>(
          const std::vector<ecpps::ir::abstract::VirtualRegister>& registerArray);

extern template std::vector<ecpps::ir::abstract::Instruction> ecpps::abi::encoders::x8664::
     X8664VirtualInstructionEncoder::EncoderImplementation<ecpps::ir::abstract::VirtualInstructionType::SignExtension>(
          const std::vector<ecpps::ir::abstract::VirtualRegister>& registerArray);
extern template std::vector<ecpps::ir::abstract::Instruction> ecpps::abi::encoders::x8664::
     X8664VirtualInstructionEncoder::EncoderImplementation<ecpps::ir::abstract::VirtualInstructionType::ZeroExtension>(
          const std::vector<ecpps::ir::abstract::VirtualRegister>& registerArray);
extern template std::vector<ecpps::ir::abstract::Instruction> ecpps::abi::encoders::x8664::
     X8664VirtualInstructionEncoder::EncoderImplementation<ecpps::ir::abstract::VirtualInstructionType::AddressOf>(
          const std::vector<ecpps::ir::abstract::VirtualRegister>& registerArray);
extern template std::vector<ecpps::ir::abstract::Instruction> ecpps::abi::encoders::x8664::
     X8664VirtualInstructionEncoder::EncoderImplementation<
          ecpps::ir::abstract::VirtualInstructionType::LoadStringAddress>(
          const std::vector<ecpps::ir::abstract::VirtualRegister>& registerArray);
extern template std::vector<ecpps::ir::abstract::Instruction> ecpps::abi::encoders::x8664::
     X8664VirtualInstructionEncoder::EncoderImplementation<
          ecpps::ir::abstract::VirtualInstructionType::LoadFunctionAddress>(
          const std::vector<ecpps::ir::abstract::VirtualRegister>& registerArray);
extern template std::vector<ecpps::ir::abstract::Instruction> ecpps::abi::encoders::x8664::
     X8664VirtualInstructionEncoder::EncoderImplementation<
          ecpps::ir::abstract::VirtualInstructionType::UnconditionalJump>(
          const std::vector<ecpps::ir::abstract::VirtualRegister>& registerArray);
extern template std::vector<ecpps::ir::abstract::Instruction> ecpps::abi::encoders::x8664::
     X8664VirtualInstructionEncoder::EncoderImplementation<ecpps::ir::abstract::VirtualInstructionType::Label>(
          const std::vector<ecpps::ir::abstract::VirtualRegister>&);
extern template std::vector<ecpps::ir::abstract::Instruction> ecpps::abi::encoders::x8664::
     X8664VirtualInstructionEncoder::EncoderImplementation<ecpps::ir::abstract::VirtualInstructionType::CompareAndJump>(
          const std::vector<ecpps::ir::abstract::VirtualRegister>&);
extern template std::vector<ecpps::ir::abstract::Instruction> ecpps::abi::encoders::x8664::
     X8664VirtualInstructionEncoder::EncoderImplementation<ecpps::ir::abstract::VirtualInstructionType::Multiplication>(
          const std::vector<ecpps::ir::abstract::VirtualRegister>&);
extern template std::vector<ecpps::ir::abstract::Instruction> ecpps::abi::encoders::x8664::
     X8664VirtualInstructionEncoder::EncoderImplementation<ecpps::ir::abstract::VirtualInstructionType::Division>(
          const std::vector<ecpps::ir::abstract::VirtualRegister>&);
extern template std::vector<ecpps::ir::abstract::Instruction> ecpps::abi::encoders::x8664::
     X8664VirtualInstructionEncoder::EncoderImplementation<ecpps::ir::abstract::VirtualInstructionType::Indirection>(
          const std::vector<ecpps::ir::abstract::VirtualRegister>&);
extern template std::vector<ecpps::ir::abstract::Instruction> ecpps::abi::encoders::x8664::
     X8664VirtualInstructionEncoder::EncoderImplementation<ecpps::ir::abstract::VirtualInstructionType::IndirectStore>(
          const std::vector<ecpps::ir::abstract::VirtualRegister>&);

extern template ecpps::abi::encoders::x8664::MaterialisationOutcome ecpps::abi::encoders::x8664::
     X8664VirtualInstructionEncoder::MaterialisationImplementation<ecpps::ir::abstract::VirtualInstructionType::Copy>(
          ecpps::ir::abstract::VirtualRegister owner, std::span<const std::byte> data);

extern template ecpps::abi::encoders::x8664::MaterialisationOutcome ecpps::abi::encoders::x8664::
     X8664VirtualInstructionEncoder::MaterialisationImplementation<
          ecpps::ir::abstract::VirtualInstructionType::CopyInteger>(ecpps::ir::abstract::VirtualRegister owner,
                                                                    std::span<const std::byte> data);

extern template ecpps::abi::encoders::x8664::MaterialisationOutcome ecpps::abi::encoders::x8664::
     X8664VirtualInstructionEncoder::MaterialisationImplementation<ecpps::ir::abstract::VirtualInstructionType::Add>(
          ecpps::ir::abstract::VirtualRegister owner, std::span<const std::byte> data);

extern template std::vector<ecpps::ir::abstract::Instruction> ecpps::abi::encoders::x8664::
     X8664VirtualInstructionEncoder::EncoderImplementation<ecpps::ir::abstract::VirtualInstructionType::Sub>(
          const std::vector<ecpps::ir::abstract::VirtualRegister>& registerArray);

extern template ecpps::abi::encoders::x8664::MaterialisationOutcome ecpps::abi::encoders::x8664::
     X8664VirtualInstructionEncoder::MaterialisationImplementation<ecpps::ir::abstract::VirtualInstructionType::Sub>(
          ecpps::ir::abstract::VirtualRegister owner, std::span<const std::byte> data);

extern template ecpps::abi::encoders::x8664::MaterialisationOutcome ecpps::abi::encoders::x8664::
     X8664VirtualInstructionEncoder::MaterialisationImplementation<
          ecpps::ir::abstract::VirtualInstructionType::LeftShift>(ecpps::ir::abstract::VirtualRegister owner,
                                                                  std::span<const std::byte> data);

extern template ecpps::abi::encoders::x8664::MaterialisationOutcome ecpps::abi::encoders::x8664::
     X8664VirtualInstructionEncoder::MaterialisationImplementation<
          ecpps::ir::abstract::VirtualInstructionType::RightShift>(ecpps::ir::abstract::VirtualRegister owner,
                                                                   std::span<const std::byte> data);

extern template ecpps::abi::encoders::x8664::MaterialisationOutcome ecpps::abi::encoders::x8664::
     X8664VirtualInstructionEncoder::MaterialisationImplementation<
          ecpps::ir::abstract::VirtualInstructionType::BinaryOr>(ecpps::ir::abstract::VirtualRegister owner,
                                                                 std::span<const std::byte> data);

extern template ecpps::abi::encoders::x8664::MaterialisationOutcome ecpps::abi::encoders::x8664::
     X8664VirtualInstructionEncoder::MaterialisationImplementation<
          ecpps::ir::abstract::VirtualInstructionType::BinaryAnd>(ecpps::ir::abstract::VirtualRegister owner,
                                                                  std::span<const std::byte> data);

extern template ecpps::abi::encoders::x8664::MaterialisationOutcome ecpps::abi::encoders::x8664::
     X8664VirtualInstructionEncoder::MaterialisationImplementation<
          ecpps::ir::abstract::VirtualInstructionType::BinaryXor>(ecpps::ir::abstract::VirtualRegister owner,
                                                                  std::span<const std::byte> data);

extern template ecpps::abi::encoders::x8664::MaterialisationOutcome ecpps::abi::encoders::x8664::
     X8664VirtualInstructionEncoder::MaterialisationImplementation<
          ecpps::ir::abstract::VirtualInstructionType::BitwiseNot>(ecpps::ir::abstract::VirtualRegister owner,
                                                                   std::span<const std::byte> data);

extern template ecpps::abi::encoders::x8664::MaterialisationOutcome ecpps::abi::encoders::x8664::
     X8664VirtualInstructionEncoder::MaterialisationImplementation<
          ecpps::ir::abstract::VirtualInstructionType::ArithmeticNegate>(ecpps::ir::abstract::VirtualRegister owner,
                                                                         std::span<const std::byte> data);

extern template ecpps::abi::encoders::x8664::MaterialisationOutcome ecpps::abi::encoders::x8664::
     X8664VirtualInstructionEncoder::MaterialisationImplementation<
          ecpps::ir::abstract::VirtualInstructionType::SignExtension>(ecpps::ir::abstract::VirtualRegister owner,
                                                                      std::span<const std::byte> data);

extern template ecpps::abi::encoders::x8664::MaterialisationOutcome ecpps::abi::encoders::x8664::
     X8664VirtualInstructionEncoder::MaterialisationImplementation<
          ecpps::ir::abstract::VirtualInstructionType::ZeroExtension>(ecpps::ir::abstract::VirtualRegister owner,
                                                                      std::span<const std::byte> data);

extern template ecpps::abi::encoders::x8664::MaterialisationOutcome ecpps::abi::encoders::x8664::
     X8664VirtualInstructionEncoder::MaterialisationImplementation<
          ecpps::ir::abstract::VirtualInstructionType::CallWithResult>(ecpps::ir::abstract::VirtualRegister owner,
                                                                       std::span<const std::byte> data);

extern template ecpps::abi::encoders::x8664::MaterialisationOutcome ecpps::abi::encoders::x8664::
     X8664VirtualInstructionEncoder::MaterialisationImplementation<
          ecpps::ir::abstract::VirtualInstructionType::CopyParameter>(ecpps::ir::abstract::VirtualRegister owner,
                                                                      std::span<const std::byte> data);
extern template ecpps::abi::encoders::x8664::MaterialisationOutcome ecpps::abi::encoders::x8664::
     X8664VirtualInstructionEncoder::MaterialisationImplementation<
          ecpps::ir::abstract::VirtualInstructionType::PassArgument>(ecpps::ir::abstract::VirtualRegister owner,
                                                                     std::span<const std::byte> data);

extern template ecpps::abi::encoders::x8664::MaterialisationOutcome ecpps::abi::encoders::x8664::
     X8664VirtualInstructionEncoder::MaterialisationImplementation<
          ecpps::ir::abstract::VirtualInstructionType::AddressOf>(ecpps::ir::abstract::VirtualRegister owner,
                                                                  std::span<const std::byte> data);

extern template ecpps::abi::encoders::x8664::MaterialisationOutcome ecpps::abi::encoders::x8664::
     X8664VirtualInstructionEncoder::MaterialisationImplementation<
          ecpps::ir::abstract::VirtualInstructionType::LoadStringAddress>(ecpps::ir::abstract::VirtualRegister owner,
                                                                          std::span<const std::byte> data);
extern template ecpps::abi::encoders::x8664::MaterialisationOutcome ecpps::abi::encoders::x8664::
     X8664VirtualInstructionEncoder::MaterialisationImplementation<
          ecpps::ir::abstract::VirtualInstructionType::LoadFunctionAddress>(ecpps::ir::abstract::VirtualRegister owner,
                                                                            std::span<const std::byte> data);
extern template ecpps::abi::encoders::x8664::MaterialisationOutcome ecpps::abi::encoders::x8664::
     X8664VirtualInstructionEncoder::MaterialisationImplementation<
          ecpps::ir::abstract::VirtualInstructionType::Multiplication>(ecpps::ir::abstract::VirtualRegister owner,
                                                                       std::span<const std::byte> data);

extern template ecpps::abi::encoders::x8664::MaterialisationOutcome ecpps::abi::encoders::x8664::
     X8664VirtualInstructionEncoder::MaterialisationImplementation<
          ecpps::ir::abstract::VirtualInstructionType::Division>(ecpps::ir::abstract::VirtualRegister owner,
                                                                 std::span<const std::byte> data);
extern template ecpps::abi::encoders::x8664::MaterialisationOutcome ecpps::abi::encoders::x8664::
     X8664VirtualInstructionEncoder::MaterialisationImplementation<
          ecpps::ir::abstract::VirtualInstructionType::Indirection>(ecpps::ir::abstract::VirtualRegister owner,
                                                                    std::span<const std::byte> data);

std::vector<ecpps::ir::abstract::Instruction> ecpps::abi::encoders::x8664::X8664VirtualInstructionEncoder::Encode(
     const std::vector<ir::abstract::VirtualInstruction>& input)
{
     this->_stackSlots.clear();
     this->_savedRegisters.clear();
     this->_remainingUses.clear();
     this->_localsSize = 0;
     this->_outgoingReserve = this->_target->platform->InitialStackReserve();
     this->_stackFrameSize = 0;
     this->_evicted.clear();
     this->_addressTaken.clear();
     this->_useSites.clear();
     this->_lockedRegisters.clear();

     this->_registerAllocator = PhysicalRegisterAllocator{std::function<bool(RegisterIndex)>{
          [this](const RegisterIndex candidate)
          {
               return this->_target->platform->IsCalleeSaved(std::to_underlying(candidate));
          }}};
     this->_registerAllocator.SetReservedPredicate(
          [this](const RegisterIndex reg)
          {
               return this->IsLocked(reg);
          });

     this->_registerAllocator.SetExhaustionHandler(
          [this]
          {
               if (this->EvictOne()) return true;
               throw TracedException(std::format("Out of physical registers and nothing is evictable:\n{}",
                                                 this->DescribeRegisterState()));
          });
     const auto& platform = *this->_target->platform;
     for (const auto& instruction : input)
     {
          if (instruction.type != ir::abstract::VirtualInstructionType::CopyParameter) continue;

          const auto parameterIndex = static_cast<std::size_t>(instruction.operands[2].index);
          if (parameterIndex >= platform.IntegerParameterRegisterCount()) continue;

          this->Lock(static_cast<RegisterIndex>(platform.IntegerParameterRegisterIndex(parameterIndex)));
     }
     for (const std::size_t index : std::views::iota(0uz, input.size()))
          for (const auto& source : ir::abstract::SourceRegistersOf(input[index]))
          {
               this->_remainingUses[source.index]++;
               this->_useSites[source.index].push_back(index);
          }

     std::vector<ecpps::ir::abstract::Instruction> instructions{};

     this->BuildControlFlowGraph(input);
     this->ComputeLiveness(input);

     for (const auto& block : this->_blocks)
     {
          this->BeginBlock(input, block);

          const auto last = block.end - 1;
          const bool endsInTerminator = IsTerminator(input[last].type);
          for (std::size_t index = block.begin; index < block.end; index++)
          {
               if (index == last && endsInTerminator)
                    ecpps::detail::AppendRange(instructions, this->FlushLiveOut(block));
               auto encoded = EncodeSingle(input[index]);
               const auto& source = input[index];
               if (source.memoryEffect)
               {
                    const auto operand = source.memoryEffect->isWrite ? 0uz : 1uz;
                    const auto slot = this->_stackSlots.find(source.operands.at(operand).index);
                    if (slot != this->_stackSlots.end())
                         std::ranges::for_each(
                              encoded,
                              [&](ir::abstract::Instruction& record)
                              {
                                   if (record.opcode != X8664InstructionName::Mov) return;
                                   const auto& move = *std::launder(
                                        reinterpret_cast<const MovInstruction*>(record.description.data()));
                                   const auto* stack = std::get_if<StackOperand>(
                                        source.memoryEffect->isWrite ? &move.destination : &move.source);
                                   if (stack && !stack->isIncomingParameter && stack->offset == slot->second)
                                        record.memoryEffect = source.memoryEffect;
                              });
               }
               ecpps::detail::AppendRange(instructions, encoded | std::views::as_rvalue);
          }
          if (!endsInTerminator) ecpps::detail::AppendRange(instructions, this->FlushLiveOut(block));
     }
     runtime_assert(this->_lockedRegisters.empty(),
                    "Argument registers were locked by PassArgument but no call consumed them");
     return instructions;
}
std::string ecpps::abi::encoders::x8664::X8664VirtualInstructionEncoder::Stringify(
     const ecpps::ir::abstract::Instruction& instruction) const
{
     auto opcode = instruction.opcode;
     switch (opcode)
     {
     case X8664InstructionName::Mov:
     {
          runtime_assert(instruction.description.size() == sizeof(MovInstruction), "invalid MOV");
          const auto* mov = std::launder(reinterpret_cast<const MovInstruction*>(instruction.description.data()));
          return std::format("MOV.{} {}, {}", ToString(mov->width), ToString(mov->destination), ToString(mov->source));
     }
     case X8664InstructionName::Add:
     {
          runtime_assert(instruction.description.size() == sizeof(AddInstruction), "invalid ADD");
          const auto* add = std::launder(reinterpret_cast<const AddInstruction*>(instruction.description.data()));
          return std::format("ADD.{} {}, {}", ToString(add->width), ToString(add->modifiedDestination),
                             ToString(add->source));
     }
     case X8664InstructionName::Sub:
     {
          runtime_assert(instruction.description.size() == sizeof(SubInstruction), "invalid SUB");
          const auto* sub = std::launder(reinterpret_cast<const SubInstruction*>(instruction.description.data()));
          return std::format("SUB.{} {}, {}", ToString(sub->width), ToString(sub->modifiedDestination),
                             ToString(sub->source));
     }
     case X8664InstructionName::LeftShift:
     {
          runtime_assert(instruction.description.size() == sizeof(ShiftInstruction), "invalid LEFT-SHIFT");
          const auto* shift = std::launder(reinterpret_cast<const ShiftInstruction*>(instruction.description.data()));
          return std::format("LEFT-SHIFT.{} {}, {}", ToString(shift->width), ToString(shift->modifiedDestination),
                             ToString(shift->source));
     }
     case X8664InstructionName::RightShift:
     {
          runtime_assert(instruction.description.size() == sizeof(ShiftInstruction), "invalid RIGHT-SHIFT");
          const auto* shift = std::launder(reinterpret_cast<const ShiftInstruction*>(instruction.description.data()));
          return std::format("RIGHT-SHIFT.{} {}, {}", ToString(shift->width), ToString(shift->modifiedDestination),
                             ToString(shift->source));
     }
     case X8664InstructionName::Xchg:
     {
          runtime_assert(instruction.description.size() == sizeof(XchgInstruction), "invalid XCHG");
          const auto* xchg = std::launder(reinterpret_cast<const XchgInstruction*>(instruction.description.data()));
          return std::format("XCHG.{} {}, {}", ToString(xchg->width), ToString(xchg->modifiedDestination),
                             ToString(xchg->modifiedSource));
     }
     case X8664InstructionName::Ret:
     {
          runtime_assert(instruction.description.empty(), "invalid RET");
          return "RET";
     }
     case X8664InstructionName::UD2: runtime_assert(instruction.description.empty(), "invalid UD2"); return "UD2";
     case X8664InstructionName::Pop:
     {
          runtime_assert(instruction.description.size() == sizeof(PopInstruction), "invalid POP");
          const auto* pop = std::launder(reinterpret_cast<const PopInstruction*>(instruction.description.data()));
          return std::format("POP {}", ToString(pop->reg));
     }
     case X8664InstructionName::Push:
     {
          runtime_assert(instruction.description.size() == sizeof(PushInstruction), "invalid PUSH");
          const auto* push = std::launder(reinterpret_cast<const PushInstruction*>(instruction.description.data()));
          return std::format("PUSH {}", ToString(push->reg));
     }
     case X8664InstructionName::BinaryOr:
     {
          runtime_assert(instruction.description.size() == sizeof(BinaryOrInstruction), "invalid BINARY-OR");
          const auto* bitwise =
               std::launder(reinterpret_cast<const BinaryOrInstruction*>(instruction.description.data()));
          return std::format("OR.{} {}, {}", ToString(bitwise->width), ToString(bitwise->modifiedDestination),
                             ToString(bitwise->source));
     }
     case X8664InstructionName::BinaryAnd:
     {
          runtime_assert(instruction.description.size() == sizeof(BinaryAndInstruction), "invalid BINARY-AND");
          const auto* bitwise =
               std::launder(reinterpret_cast<const BinaryAndInstruction*>(instruction.description.data()));
          return std::format("AND.{} {}, {}", ToString(bitwise->width), ToString(bitwise->modifiedDestination),
                             ToString(bitwise->source));
     }
     case X8664InstructionName::BinaryXor:
     {
          runtime_assert(instruction.description.size() == sizeof(BinaryXorInstruction), "invalid BINARY-XOR");
          const auto* bitwise =
               std::launder(reinterpret_cast<const BinaryXorInstruction*>(instruction.description.data()));
          return std::format("XOR.{} {}, {}", ToString(bitwise->width), ToString(bitwise->modifiedDestination),
                             ToString(bitwise->source));
     }
     case X8664InstructionName::BitwiseNot:
     {
          runtime_assert(instruction.description.size() == sizeof(BitwiseNotInstruction), "invalid BINARY-COMPL");
          const auto* bitwise =
               std::launder(reinterpret_cast<const BitwiseNotInstruction*>(instruction.description.data()));
          return std::format("NOT.{} {}", ToString(bitwise->width), ToString(bitwise->modifiedOperand));
     }
     case X8664InstructionName::Neg:
     {
          runtime_assert(instruction.description.size() == sizeof(ArithmeticNegationInstruction),
                         "invalid BINARY-COMPL");
          const auto* neg =
               std::launder(reinterpret_cast<const ArithmeticNegationInstruction*>(instruction.description.data()));
          return std::format("NEG.{} {}", ToString(neg->width), ToString(neg->modifiedOperand));
     }
     case X8664InstructionName::Mul:
     {
          runtime_assert(instruction.description.size() == sizeof(MulInstruction), "invalid MUL");
          const auto* mul = std::launder(reinterpret_cast<const MulInstruction*>(instruction.description.data()));
          return std::format("MUL.{} {}", ToString(mul->width), ToString(mul->source));
     }
     case X8664InstructionName::Div:
     {
          runtime_assert(instruction.description.size() == sizeof(DivInstruction), "invalid DIV");
          const auto* div = std::launder(reinterpret_cast<const DivInstruction*>(instruction.description.data()));
          return std::format("DIV.{} {}", ToString(div->width), ToString(div->source));
     }
     case X8664InstructionName::SignExtend:
     {
          runtime_assert(instruction.description.size() == sizeof(MovExtendInstruction), "invalid MOVSX");
          const auto* movsx =
               std::launder(reinterpret_cast<const MovExtendInstruction*>(instruction.description.data()));
          return std::format("MOVSX.{}<-{} {}, {}", ToString(movsx->destinationWidth), ToString(movsx->sourceWidth),
                             ToString(movsx->destination), ToString(movsx->source));
     }
     case X8664InstructionName::ZeroExtend:
     {
          runtime_assert(instruction.description.size() == sizeof(MovExtendInstruction), "invalid MOVSX");
          const auto* movsx =
               std::launder(reinterpret_cast<const MovExtendInstruction*>(instruction.description.data()));
          return std::format("MOVZX.{}<-{} {}, {}", ToString(movsx->destinationWidth), ToString(movsx->sourceWidth),
                             ToString(movsx->destination), ToString(movsx->source));
     }
     case X8664InstructionName::Call:
     {
          runtime_assert(instruction.description.size() == sizeof(CallInstruction), "invalid CALL");
          const auto* call = std::launder(reinterpret_cast<const CallInstruction*>(instruction.description.data()));
          if (call->isIndirect) return std::format("CALL *{}", ToString(RegisterOperand{call->targetRegister}));
          return std::format("CALL {}", call->scope != nullptr ? call->scope->ToString() : "__invalid_function");
     }
     case X8664InstructionName::FunctionAddress:
     {
          runtime_assert(instruction.description.size() == sizeof(FunctionAddressInstruction),
                         "invalid FUNCTION-ADDRESS");
          const auto* address =
               std::launder(reinterpret_cast<const FunctionAddressInstruction*>(instruction.description.data()));
          return std::format("LEA {}, &{}", ToString(address->destination),
                             address->scope != nullptr ? address->scope->ToString() : "__invalid_function");
     }
     case X8664InstructionName::Lea:
     {
          runtime_assert(instruction.description.size() == sizeof(LeaInstruction), "invalid LEA");
          const auto* lea = std::launder(reinterpret_cast<const LeaInstruction*>(instruction.description.data()));
          return std::format("LEA.{} {}, {}", ToString(lea->width), ToString(lea->destination), ToString(lea->address));
     }
     case X8664InstructionName::Jmp:
     {
          runtime_assert(instruction.description.size() == sizeof(JmpInstruction), "invalid JMP");
          const auto* jmp = std::launder(reinterpret_cast<const JmpInstruction*>(instruction.description.data()));
          return std::format("JMP .L{}", jmp->labelId);
     }
     case X8664InstructionName::Label:
          return std::format(
               ".L{}:",
               std::launder(reinterpret_cast<const LabelInstruction*>(instruction.description.data()))->labelId);
     case X8664InstructionName::Cmp:
     {
          const auto* c = std::launder(reinterpret_cast<const CmpInstruction*>(instruction.description.data()));
          return std::format("CMP.{} {}, {}", ToString(c->width), ToString(c->left), ToString(c->right));
     }
     case X8664InstructionName::Setcc:
     case X8664InstructionName::Cmov:
     {
          const auto& op =
               *std::launder(reinterpret_cast<const ConditionalInstruction*>(instruction.description.data()));
          if (instruction.opcode == X8664InstructionName::Setcc)
               return std::format("SET{} {}", ToString(op.condition), ToString(RegisterOperand{op.destination}));
          return std::format("CMOV{} {}, {}", ToString(op.condition), ToString(RegisterOperand{op.destination}),
                             ToString(RegisterOperand{op.source}));
     }
     case X8664InstructionName::Jcc:
     {
          const auto* j = std::launder(reinterpret_cast<const JccInstruction*>(instruction.description.data()));
          return std::format("J{} .L{}", ToString(j->condition), j->labelId);
     }
     default: return "__unknown";
     }
}

[[nodiscard]] ecpps::ir::abstract::VirtualRegisterMap& ecpps::abi::encoders::x8664::X8664VirtualInstructionEncoder::
     GetVRM(void) noexcept
{
     return *this->_target->registerMap;
}
std::vector<ecpps::ir::abstract::Instruction> ecpps::abi::encoders::x8664::X8664VirtualInstructionEncoder::EncodeSingle(
     const ir::abstract::VirtualInstruction& instruction)
{
     std::vector<ecpps::ir::abstract::Instruction> instructions{};

     this->_pendingSpills.clear();
     this->_evictable.clear();
     std::unordered_set<std::size_t> required{};
     for (const auto& source : ir::abstract::SourceRegistersOf(instruction))
          this->CollectDependencies(source, required);

     for (const auto& cell : this->_registerAllocator.Snapshot())
     {
          if (!cell.owner || required.contains(cell.owner->index)) continue;
          if (this->_remainingUses[cell.owner->index] == 0) this->ReleaseRegister(*cell.owner);
          else
               this->_evictable.insert(cell.owner->index);
     }

     const bool hasDestination = instruction.type != ir::abstract::VirtualInstructionType::Return &&
                                 instruction.type != ir::abstract::VirtualInstructionType::ReturnAggregate &&
                                 instruction.type != ir::abstract::VirtualInstructionType::Call &&
                                 instruction.type != ir::abstract::VirtualInstructionType::CallWithAggregateResult &&
                                 instruction.type != ir::abstract::VirtualInstructionType::PassArgument &&
                                 instruction.type != ir::abstract::VirtualInstructionType::CopyParameter &&
                                 !instruction.operands.empty();
     if (hasDestination) this->_evictable.erase(instruction.operands[0].index);

     std::size_t needed = 1;
     for (const auto index : required)
     {
          const ir::abstract::VirtualRegister reg{.index = index};
          if (this->IsSpilled(reg) || this->GetVRM().IsMaterialised(reg)) continue;
          if (this->ImmediateOf(reg).has_value()) continue;
          ++needed;
     }

     while (this->_registerAllocator.FreeCount() < needed)
          if (!this->EvictOne()) break;

     switch (instruction.type)
     {
     case ecpps::ir::abstract::VirtualInstructionType::Copy:
          ecpps::detail::AppendRange(
               instructions, EncoderImplementation<ir::abstract::VirtualInstructionType::Copy>(instruction.operands));
          break;
     case ecpps::ir::abstract::VirtualInstructionType::CopyInteger:
          ecpps::detail::AppendRange(
               instructions,
               EncoderImplementation<ir::abstract::VirtualInstructionType::CopyInteger>(instruction.operands));
          break;
     case ecpps::ir::abstract::VirtualInstructionType::Add:
          ecpps::detail::AppendRange(
               instructions, EncoderImplementation<ir::abstract::VirtualInstructionType::Add>(instruction.operands));
          break;
     case ecpps::ir::abstract::VirtualInstructionType::Sub:
          ecpps::detail::AppendRange(
               instructions, EncoderImplementation<ir::abstract::VirtualInstructionType::Sub>(instruction.operands));
          break;
     case ecpps::ir::abstract::VirtualInstructionType::Return:
          ecpps::detail::AppendRange(
               instructions, EncoderImplementation<ir::abstract::VirtualInstructionType::Return>(instruction.operands));
          break;
     case ecpps::ir::abstract::VirtualInstructionType::Unreachable:
          runtime_assert(instruction.operands.empty(), "invalid unreachable instruction");
          instructions.push_back({.opcode = X8664InstructionName::UD2});
          break;
     case ecpps::ir::abstract::VirtualInstructionType::ReturnAggregate:
          ecpps::detail::AppendRange(
               instructions,
               EncoderImplementation<ir::abstract::VirtualInstructionType::ReturnAggregate>(instruction.operands));
          break;
     case ecpps::ir::abstract::VirtualInstructionType::LeftShift:
          ecpps::detail::AppendRange(
               instructions,
               EncoderImplementation<ir::abstract::VirtualInstructionType::LeftShift>(instruction.operands));
          break;
     case ecpps::ir::abstract::VirtualInstructionType::RightShift:
          ecpps::detail::AppendRange(
               instructions,
               EncoderImplementation<ir::abstract::VirtualInstructionType::RightShift>(instruction.operands));
          break;
     case ecpps::ir::abstract::VirtualInstructionType::BinaryOr:
          ecpps::detail::AppendRange(
               instructions,
               EncoderImplementation<ir::abstract::VirtualInstructionType::BinaryOr>(instruction.operands));
          break;
     case ecpps::ir::abstract::VirtualInstructionType::BinaryAnd:
          ecpps::detail::AppendRange(
               instructions,
               EncoderImplementation<ir::abstract::VirtualInstructionType::BinaryAnd>(instruction.operands));
          break;
     case ecpps::ir::abstract::VirtualInstructionType::BinaryXor:
          ecpps::detail::AppendRange(
               instructions,
               EncoderImplementation<ir::abstract::VirtualInstructionType::BinaryXor>(instruction.operands));
          break;
     case ecpps::ir::abstract::VirtualInstructionType::BitwiseNot:
          ecpps::detail::AppendRange(
               instructions,
               EncoderImplementation<ir::abstract::VirtualInstructionType::BitwiseNot>(instruction.operands));
          break;
     case ecpps::ir::abstract::VirtualInstructionType::SignExtension:
     case ecpps::ir::abstract::VirtualInstructionType::SignExtendAndReinterpret:
          ecpps::detail::AppendRange(
               instructions,
               EncoderImplementation<ir::abstract::VirtualInstructionType::SignExtension>(instruction.operands));
          break;
     case ecpps::ir::abstract::VirtualInstructionType::ZeroExtension:
     case ecpps::ir::abstract::VirtualInstructionType::ZeroExtendAndReinterpret:
          ecpps::detail::AppendRange(
               instructions,
               EncoderImplementation<ir::abstract::VirtualInstructionType::ZeroExtension>(instruction.operands));
          break;
     case ecpps::ir::abstract::VirtualInstructionType::ArithmeticNegate:
          ecpps::detail::AppendRange(
               instructions,
               EncoderImplementation<ir::abstract::VirtualInstructionType::ArithmeticNegate>(instruction.operands));
          break;
     case ecpps::ir::abstract::VirtualInstructionType::Truncate:
          ecpps::detail::AppendRange(
               instructions, EncoderImplementation<ir::abstract::VirtualInstructionType::Copy>(instruction.operands));
          break;
     case ecpps::ir::abstract::VirtualInstructionType::Reinterpret:
          ecpps::detail::AppendRange(
               instructions, EncoderImplementation<ir::abstract::VirtualInstructionType::Copy>(instruction.operands));
          break;
     case ecpps::ir::abstract::VirtualInstructionType::Call:
          ecpps::detail::AppendRange(
               instructions, EncoderImplementation<ir::abstract::VirtualInstructionType::Call>(instruction.operands));
          break;
     case ecpps::ir::abstract::VirtualInstructionType::CallWithResult:
          ecpps::detail::AppendRange(
               instructions,
               EncoderImplementation<ir::abstract::VirtualInstructionType::CallWithResult>(instruction.operands));
          break;
     case ecpps::ir::abstract::VirtualInstructionType::CallWithAggregateResult:
          ecpps::detail::AppendRange(
               instructions, EncoderImplementation<ir::abstract::VirtualInstructionType::CallWithAggregateResult>(
                                  instruction.operands));
          break;
     case ecpps::ir::abstract::VirtualInstructionType::CopyParameter:
          ecpps::detail::AppendRange(
               instructions,
               EncoderImplementation<ir::abstract::VirtualInstructionType::CopyParameter>(instruction.operands));
          break;
     case ecpps::ir::abstract::VirtualInstructionType::PassArgument:
          ecpps::detail::AppendRange(
               instructions,
               EncoderImplementation<ir::abstract::VirtualInstructionType::PassArgument>(instruction.operands));
          break;
     case ecpps::ir::abstract::VirtualInstructionType::AddressOf:
          ecpps::detail::AppendRange(
               instructions,
               EncoderImplementation<ir::abstract::VirtualInstructionType::AddressOf>(instruction.operands));
          break;
     case ecpps::ir::abstract::VirtualInstructionType::LoadStringAddress:
          ecpps::detail::AppendRange(
               instructions,
               EncoderImplementation<ir::abstract::VirtualInstructionType::LoadStringAddress>(instruction.operands));
          break;
     case ecpps::ir::abstract::VirtualInstructionType::LoadFunctionAddress:
          ecpps::detail::AppendRange(
               instructions,
               EncoderImplementation<ir::abstract::VirtualInstructionType::LoadFunctionAddress>(instruction.operands));
          break;
     case ecpps::ir::abstract::VirtualInstructionType::UnconditionalJump:
          ecpps::detail::AppendRange(
               instructions,
               EncoderImplementation<ir::abstract::VirtualInstructionType::UnconditionalJump>(instruction.operands));
          break;
     case ecpps::ir::abstract::VirtualInstructionType::Label:
          ecpps::detail::AppendRange(
               instructions, EncoderImplementation<ir::abstract::VirtualInstructionType::Label>(instruction.operands));
          break;
     case ir::abstract::VirtualInstructionType::CopyTrue:
     case ir::abstract::VirtualInstructionType::CopyFalse:
     {
          const auto literal =
               instruction.type == ir::abstract::VirtualInstructionType::CopyTrue ? _boolean.truth : _boolean.falsity;
          instructions = EncoderImplementation<ir::abstract::VirtualInstructionType::CopyInteger>(
               {instruction.operands[0], ir::abstract::VirtualRegister{literal}});
          break;
     }
     case ir::abstract::VirtualInstructionType::CompareValue:
     case ir::abstract::VirtualInstructionType::Select:
     {
          const auto& operands = instruction.operands;
          const auto destination = operands[0];
          const bool isSelect = instruction.type == ir::abstract::VirtualInstructionType::Select;
          for (const auto source : ir::abstract::SourceRegistersOf(instruction))
               ecpps::detail::AppendRange(instructions, EnsureMaterialisation(source));

          const auto width = MapWidth(GetVRM().GetWidth(destination));
          const bool spilled = IsSpilled(destination);
          ScratchRegister temporary{this->_registerAllocator};
          const auto reg = temporary.Register();
          const auto output = temporary.AsOperand();
          const auto lhs = RegisterOperand{PhysicalRegisterOf(operands[1])};
          ir::abstract::Instruction operation{};
          operation.description.resize(sizeof(ConditionalInstruction));

          if (isSelect)
          {
               const auto moveWidth = width == Width::W8 ? Width::W32 : width;
               instructions.push_back(BuildMov(moveWidth, output, RegisterOperand{PhysicalRegisterOf(operands[3])}));
               instructions.push_back(
                    BuildCmp(MapWidth(GetVRM().GetWidth(operands[1])), lhs, IntegerOperand{_boolean.falsity}));
               operation.opcode = X8664InstructionName::Cmov;
               new (operation.description.data()) ConditionalInstruction{
                    .condition = ir::abstract::ConditionCode::NotEqual,
                    .destination = reg,
                    .source = PhysicalRegisterOf(operands[2]),
                    .width = moveWidth,
               };
          }
          else
          {
               instructions.push_back(BuildCmp(MapWidth(GetVRM().GetWidth(operands[1])), lhs,
                                               RegisterOperand{PhysicalRegisterOf(operands[2])}));
               operation.opcode = X8664InstructionName::Setcc;
               new (operation.description.data()) ConditionalInstruction{
                    .condition = static_cast<ir::abstract::ConditionCode>(operands[3].index),
                    .destination = reg,
                    .source = {},
                    .width = Width::W8,
               };
          }
          instructions.push_back(std::move(operation));
          if (!isSelect && width != Width::W8) instructions.push_back(BuildMovzx(width, Width::W8, output, output));
          if (!isSelect && (this->_boolean.falsity != 0 || this->_boolean.truth != 1))
          {
               instructions.push_back(BuildArithmeticNegatation(width, output));
               instructions.push_back(BuildBinaryAnd(
                    width, output, IntegerOperand{static_cast<std::uint64_t>(_boolean.truth ^ _boolean.falsity)}));
               instructions.push_back(BuildBinaryXor(width, output, IntegerOperand{_boolean.falsity}));
          }
          for (const auto source : ir::abstract::SourceRegistersOf(instruction)) DereferenceAndMaybeFree(source);
          if (spilled)
          {
               instructions.push_back(BuildMov(width, EnsureStackSlot(destination), output));
               RecordStackDefinition(destination);
          }
          else
          {
               Redefine(destination, {});
               temporary.Commit(destination);
               SetMaterialisedRegister(destination, reg);
          }
          break;
     }
     case ecpps::ir::abstract::VirtualInstructionType::CompareAndJump:
          ecpps::detail::AppendRange(
               instructions,
               EncoderImplementation<ir::abstract::VirtualInstructionType::CompareAndJump>(instruction.operands));
          break;
     case ecpps::ir::abstract::VirtualInstructionType::Multiplication:
          ecpps::detail::AppendRange(
               instructions,
               EncoderImplementation<ir::abstract::VirtualInstructionType::Multiplication>(instruction.operands));
          break;
     case ecpps::ir::abstract::VirtualInstructionType::ZeroMemory:
          ecpps::detail::AppendRange(
               instructions,
               EncoderImplementation<ir::abstract::VirtualInstructionType::ZeroMemory>(instruction.operands));
          break;
     case ecpps::ir::abstract::VirtualInstructionType::CopyFromData:
          ecpps::detail::AppendRange(
               instructions,
               EncoderImplementation<ir::abstract::VirtualInstructionType::CopyFromData>(instruction.operands));
          break;
     case ecpps::ir::abstract::VirtualInstructionType::Division:
          ecpps::detail::AppendRange(
               instructions,
               EncoderImplementation<ir::abstract::VirtualInstructionType::Division>(instruction.operands));
          break;
     case ecpps::ir::abstract::VirtualInstructionType::Indirection:
          ecpps::detail::AppendRange(
               instructions,
               EncoderImplementation<ir::abstract::VirtualInstructionType::Indirection>(instruction.operands));
          break;
     case ecpps::ir::abstract::VirtualInstructionType::IndirectStore:
          ecpps::detail::AppendRange(
               instructions,
               EncoderImplementation<ir::abstract::VirtualInstructionType::IndirectStore>(instruction.operands));
          break;

     default: throw TracedException("Unknown instruction");
     }

     using Type = ir::abstract::VirtualInstructionType;
     if (instruction.type == Type::IndirectStore || instruction.type == Type::Call ||
         instruction.type == Type::CallWithResult || instruction.type == Type::CallWithAggregateResult)
     {
          for (const auto index : this->_addressTaken)
          {
               const ir::abstract::VirtualRegister reg{index};
               if (this->GetVRM().IsMaterialised(reg)) this->RecordStackDefinition(reg);
          }
     }

     instructions.insert(instructions.begin(), this->_pendingSpills.begin(), this->_pendingSpills.end());
     this->_pendingSpills.clear();
     return instructions;
}

bool ecpps::abi::encoders::x8664::X8664VirtualInstructionEncoder::IsMutable(
     const ecpps::ir::abstract::VirtualRegister reg)
{
     return this->GetVRM().GetAllocationClass(reg) >= ir::abstract::AllocationClass::Allocation;
}

bool ecpps::abi::encoders::x8664::X8664VirtualInstructionEncoder::IsSpilled(
     const ecpps::ir::abstract::VirtualRegister reg)
{
     if (this->IsLargeObject(reg) || this->_evicted.contains(reg.index) || this->_addressTaken.contains(reg.index))
          return true;

     const auto threshold = this->_hasControlFlow ? std::min(SpillThreshold(this->_optimisation),
                                                             ir::abstract::AllocationClass::Allocation)
                                                  : SpillThreshold(this->_optimisation);
     return this->GetVRM().GetAllocationClass(reg) >= threshold;
}

std::optional<std::uint64_t> ecpps::abi::encoders::x8664::X8664VirtualInstructionEncoder::ImmediateOf(
     const ecpps::ir::abstract::VirtualRegister reg)
{
     if (this->IsSpilled(reg) || this->GetVRM().IsMaterialised(reg)) return std::nullopt;

     const auto& value = this->GetVRM().GetValue(reg);
     if (value.type != ir::abstract::StateType::Allocation) return std::nullopt;

     const auto& valueBase = *std::launder(reinterpret_cast<const AssignedValueBase*>(value.data.data()));
     if (valueBase.type != AssignedValueType::CopyInteger) return std::nullopt;

     const auto& copyValue = *std::launder(reinterpret_cast<const values::CopyIntegerToRegister*>(value.data.data()));
     const auto literal = std::get<0>(copyValue.parameters);
     if (this->GetVRM().GetWidth(reg) == 64 && !std::in_range<std::int32_t>(static_cast<std::int64_t>(literal)))
          return std::nullopt;
     return literal;
}
std::vector<ecpps::ir::abstract::Instruction> ecpps::abi::encoders::x8664::X8664VirtualInstructionEncoder::
     ClearRegister(RegisterIndex reg, ir::abstract::VirtualRegister keep)
{
     std::vector<ir::abstract::Instruction> out{};
     for (const auto& cell : this->_registerAllocator.Snapshot())
          if (cell.reg == reg && cell.owner && cell.owner->index != keep.index &&
              this->_remainingUses[cell.owner->index] != 0)
               ecpps::detail::AppendRange(out, this->Evict(*cell.owner));
     return out;
}

ecpps::abi::encoders::x8664::StackOperand ecpps::abi::encoders::x8664::X8664VirtualInstructionEncoder::EnsureStackSlot(
     const ecpps::ir::abstract::VirtualRegister reg)
{
     if (const auto iterator = this->_stackSlots.find(reg.index); iterator != this->_stackSlots.end())
          return StackOperand{.offset = iterator->second};

     const auto size = std::max<std::size_t>(this->GetVRM().GetSize(reg), 1);
     const auto alignment = std::max<std::size_t>(this->GetVRM().GetAlignment(reg), 1);

     const auto offset = (this->_localsSize + alignment - 1) / alignment * alignment;
     this->_localsSize = offset + size;

     const auto slot = static_cast<std::uint32_t>(offset);
     this->_stackSlots.emplace(reg.index, slot);
     return StackOperand{.offset = slot};
}

ecpps::abi::encoders::x8664::RegisterIndex ecpps::abi::encoders::x8664::X8664VirtualInstructionEncoder::
     PhysicalRegisterOf(const ecpps::ir::abstract::VirtualRegister reg)
{
     runtime_assert(this->GetVRM().IsMaterialised(reg), "Register must be materialised");
     const auto& optional = this->GetVRM().GetMaterialisation(reg);
     runtime_assert(optional.has_value() && optional->type == ir::abstract::StateType::Allocation,
                    "Register must be materialised");

     if (!optional.has_value()) throw TracedException("invalid ");

     runtime_assert(optional->data.size() == sizeof(materialisations::PhysicalRegister),
                    "Invalid registers internal state");

     [[maybe_unused]] const auto& base =
          *std::launder(reinterpret_cast<const MaterialisationBase*>(optional->data.data()));
     runtime_assert(base.type == materialisations::PhysicalRegister::ConstType,
                    "Register must have been assigned a physical register");

     const auto& physical =
          *std::launder(reinterpret_cast<const materialisations::PhysicalRegister*>(optional->data.data()));
     return std::get<0>(physical.parameters);
}

std::size_t ecpps::abi::encoders::x8664::X8664VirtualInstructionEncoder::ConsumeUse(
     const ecpps::ir::abstract::VirtualRegister reg)
{
     const auto iterator = this->_remainingUses.find(reg.index);
     runtime_assert(iterator != this->_remainingUses.end() && iterator->second != 0,
                    "Virtual register consumed more often than it is used");
     return --iterator->second;
}
bool ecpps::abi::encoders::x8664::X8664VirtualInstructionEncoder::IsLocked(const RegisterIndex reg) const noexcept
{
     return this->_lockedRegisters.contains(reg);
}

void ecpps::abi::encoders::x8664::X8664VirtualInstructionEncoder::Lock(const RegisterIndex reg)
{
     this->_lockedRegisters.insert(reg);
}

void ecpps::abi::encoders::x8664::X8664VirtualInstructionEncoder::Unlock(const RegisterIndex reg)
{
     this->_lockedRegisters.erase(reg);
}

void ecpps::abi::encoders::x8664::X8664VirtualInstructionEncoder::ReleaseRegister(
     const ecpps::ir::abstract::VirtualRegister reg)
{
     this->_evicted.erase(reg.index);
     if (!this->GetVRM().IsMaterialised(reg)) return;

     this->_registerAllocator.Free(reg);
     this->GetVRM().ClearMaterialisation(reg);
}

void ecpps::abi::encoders::x8664::X8664VirtualInstructionEncoder::DereferenceAndMaybeFree(
     const ecpps::ir::abstract::VirtualRegister reg)
{
     if (this->ConsumeUse(reg) != 0) return;

     this->ReleaseRegister(reg);
}

void ecpps::abi::encoders::x8664::X8664VirtualInstructionEncoder::TransferRegister(
     const ecpps::ir::abstract::VirtualRegister from, const ecpps::ir::abstract::VirtualRegister to)
{
     runtime_assert(!this->_evicted.contains(from.index), "Cannot transfer an evicted register");

     this->_registerAllocator.Reassign(from, to);
     this->GetVRM().ClearMaterialisation(from);
}
ecpps::ir::abstract::Instruction ecpps::abi::encoders::x8664::X8664VirtualInstructionEncoder::BuildMov(
     Width width, Operand destination, Operand source)
{
     ir::abstract::Instruction instruction{};
     instruction.opcode = X8664InstructionName::Mov;
     instruction.description.resize(sizeof(MovInstruction));

     new (instruction.description.data()) MovInstruction{.width = width, .destination = destination, .source = source};

     return instruction;
}
ecpps::ir::abstract::Instruction ecpps::abi::encoders::x8664::X8664VirtualInstructionEncoder::BuildMovsx(
     Width destinationWidth, Width sourceWidth, Operand destination, Operand source)
{
     ir::abstract::Instruction instruction{};
     instruction.opcode = X8664InstructionName::SignExtend;
     instruction.description.resize(sizeof(MovExtendInstruction));

     new (instruction.description.data()) MovExtendInstruction{
          .destinationWidth = destinationWidth,
          .sourceWidth = sourceWidth,
          .destination = destination,
          .source = source,
     };

     return instruction;
}
ecpps::ir::abstract::Instruction ecpps::abi::encoders::x8664::X8664VirtualInstructionEncoder::BuildMovzx(
     Width destinationWidth, Width sourceWidth, Operand destination, Operand source)
{
     ir::abstract::Instruction instruction{};
     instruction.opcode = X8664InstructionName::ZeroExtend;
     instruction.description.resize(sizeof(MovExtendInstruction));

     new (instruction.description.data()) MovExtendInstruction{
          .destinationWidth = destinationWidth,
          .sourceWidth = sourceWidth,
          .destination = destination,
          .source = source,
     };

     return instruction;
}
ecpps::ir::abstract::Instruction ecpps::abi::encoders::x8664::X8664VirtualInstructionEncoder::BuildCall(
     std::size_t functionIndex)
{
     ir::abstract::Instruction instruction{};
     instruction.opcode = X8664InstructionName::Call;
     instruction.description.resize(sizeof(CallInstruction));

     const ir::FunctionScope* scope = functionIndex < this->Scopes().size() ? this->Scopes()[functionIndex] : nullptr;
     new (instruction.description.data()) CallInstruction{.indexToTable = functionIndex, .scope = scope};

     return instruction;
}
ecpps::ir::abstract::Instruction ecpps::abi::encoders::x8664::X8664VirtualInstructionEncoder::BuildCallIndirect(
     const std::size_t functionIndex, const RegisterIndex targetRegister)
{
     auto instruction = BuildCall(functionIndex);
     auto* call = std::launder(reinterpret_cast<CallInstruction*>(instruction.description.data()));
     call->targetRegister = targetRegister;
     call->isIndirect = true;
     return instruction;
}
ecpps::ir::abstract::Instruction ecpps::abi::encoders::x8664::X8664VirtualInstructionEncoder::BuildFunctionAddress(
     const RegisterIndex destination, const std::size_t functionIndex)
{
     ir::abstract::Instruction instruction{};
     instruction.opcode = X8664InstructionName::FunctionAddress;
     instruction.description.resize(sizeof(FunctionAddressInstruction));
     const auto* scope = functionIndex < this->Scopes().size() ? this->Scopes()[functionIndex] : nullptr;
     new (instruction.description.data())
          FunctionAddressInstruction{.destination = RegisterOperand{destination}, .scope = scope};
     return instruction;
}
ecpps::ir::abstract::Instruction ecpps::abi::encoders::x8664::X8664VirtualInstructionEncoder::BuildMul(Width width,
                                                                                                       Operand source)
{
     ir::abstract::Instruction instruction{};
     instruction.opcode = X8664InstructionName::Mul;
     instruction.description.resize(sizeof(MulInstruction));

     new (instruction.description.data()) MulInstruction{.width = width, .source = source};

     return instruction;
}
ecpps::ir::abstract::Instruction ecpps::abi::encoders::x8664::X8664VirtualInstructionEncoder::BuildDiv(Width width,
                                                                                                       Operand source)
{
     ir::abstract::Instruction instruction{};
     instruction.opcode = X8664InstructionName::Div;
     instruction.description.resize(sizeof(DivInstruction));

     new (instruction.description.data()) DivInstruction{.width = width, .source = source};

     return instruction;
}
ecpps::ir::abstract::Instruction ecpps::abi::encoders::x8664::X8664VirtualInstructionEncoder::BuildLea(
     Width width, RegisterOperand destination, Operand address)
{
     ir::abstract::Instruction instruction{};
     instruction.opcode = X8664InstructionName::Lea;
     instruction.description.resize(sizeof(LeaInstruction));

     new (instruction.description.data())
          LeaInstruction{.width = width, .destination = destination, .address = address};

     return instruction;
}
ecpps::ir::abstract::Instruction ecpps::abi::encoders::x8664::X8664VirtualInstructionEncoder::BuildJmp(
     std::size_t labelId)
{
     ir::abstract::Instruction instruction{};
     instruction.opcode = X8664InstructionName::Jmp;
     instruction.description.resize(sizeof(JmpInstruction));

     new (instruction.description.data()) JmpInstruction{.labelId = labelId};

     return instruction;
}
ecpps::ir::abstract::Instruction ecpps::abi::encoders::x8664::X8664VirtualInstructionEncoder::BuildLabel(
     std::size_t labelId)
{
     ir::abstract::Instruction instruction{};
     instruction.opcode = X8664InstructionName::Label;
     instruction.description.resize(sizeof(LabelInstruction));

     new (instruction.description.data()) LabelInstruction{.labelId = labelId};

     return instruction;
}
ecpps::ir::abstract::Instruction ecpps::abi::encoders::x8664::X8664VirtualInstructionEncoder::BuildCmp(Width width,
                                                                                                       Operand left,
                                                                                                       Operand right)
{
     ir::abstract::Instruction instruction{};
     instruction.opcode = X8664InstructionName::Cmp;
     instruction.description.resize(sizeof(CmpInstruction));

     new (instruction.description.data()) CmpInstruction{.width = width, .left = left, .right = right};

     return instruction;
}
ecpps::ir::abstract::Instruction ecpps::abi::encoders::x8664::X8664VirtualInstructionEncoder::BuildJcc(
     ir::abstract::ConditionCode condition, std::size_t labelId)
{

     ir::abstract::Instruction instruction{};
     instruction.opcode = X8664InstructionName::Jcc;
     instruction.description.resize(sizeof(JccInstruction));

     new (instruction.description.data()) JccInstruction{.condition = condition, .labelId = labelId};

     return instruction;
}

ecpps::ir::abstract::Instruction ecpps::abi::encoders::x8664::X8664VirtualInstructionEncoder::BuildAdd(
     Width width, Operand modifiedDestination, Operand source)
{
     ir::abstract::Instruction instruction{};
     instruction.opcode = X8664InstructionName::Add;
     instruction.description.resize(sizeof(AddInstruction));

     new (instruction.description.data())
          AddInstruction{.width = width, .modifiedDestination = modifiedDestination, .source = source};

     return instruction;
}

ecpps::ir::abstract::Instruction ecpps::abi::encoders::x8664::X8664VirtualInstructionEncoder::BuildSub(
     Width width, Operand modifiedDestination, Operand source)
{
     ir::abstract::Instruction instruction{};
     instruction.opcode = X8664InstructionName::Sub;
     instruction.description.resize(sizeof(SubInstruction));

     new (instruction.description.data())
          SubInstruction{.width = width, .modifiedDestination = modifiedDestination, .source = source};

     return instruction;
}
ecpps::ir::abstract::Instruction ecpps::abi::encoders::x8664::X8664VirtualInstructionEncoder::BuildLeftShift(
     Width width, Operand modifiedDestination, Operand source)
{
     ir::abstract::Instruction instruction{};
     instruction.opcode = X8664InstructionName::LeftShift;
     instruction.description.resize(sizeof(ShiftInstruction));

     new (instruction.description.data())
          ShiftInstruction{.width = width, .modifiedDestination = modifiedDestination, .source = source};

     return instruction;
}
ecpps::ir::abstract::Instruction ecpps::abi::encoders::x8664::X8664VirtualInstructionEncoder::BuildRightShift(
     Width width, Operand modifiedDestination, Operand source)
{
     ir::abstract::Instruction instruction{};
     instruction.opcode = X8664InstructionName::RightShift;
     instruction.description.resize(sizeof(ShiftInstruction));

     new (instruction.description.data())
          ShiftInstruction{.width = width, .modifiedDestination = modifiedDestination, .source = source};

     return instruction;
}

ecpps::ir::abstract::Instruction ecpps::abi::encoders::x8664::X8664VirtualInstructionEncoder::BuildPush(
     RegisterOperand reg)
{
     ir::abstract::Instruction instruction{};
     instruction.opcode = X8664InstructionName::Push;
     instruction.description.resize(sizeof(PushInstruction));
     new (instruction.description.data()) PushInstruction{.reg = reg};
     return instruction;
}
ecpps::ir::abstract::Instruction ecpps::abi::encoders::x8664::X8664VirtualInstructionEncoder::BuildPop(
     RegisterOperand reg)
{
     ir::abstract::Instruction instruction{};
     instruction.opcode = X8664InstructionName::Pop;
     instruction.description.resize(sizeof(PopInstruction));
     new (instruction.description.data()) PopInstruction{.reg = reg};
     return instruction;
}

ecpps::ir::abstract::Instruction ecpps::abi::encoders::x8664::X8664VirtualInstructionEncoder::BuildXchg(
     Width width, RegisterOperand modifiedDestination, RegisterOperand modifiedSource)
{
     ir::abstract::Instruction instruction{};
     instruction.opcode = X8664InstructionName::Xchg;
     instruction.description.resize(sizeof(XchgInstruction));
     new (instruction.description.data())
          XchgInstruction{.width = width, .modifiedDestination = modifiedDestination, .modifiedSource = modifiedSource};
     return instruction;
}
ecpps::ir::abstract::Instruction ecpps::abi::encoders::x8664::X8664VirtualInstructionEncoder::BuildBinaryOr(
     Width width, Operand modifiedDestination, Operand source)
{
     ir::abstract::Instruction instruction{};
     instruction.opcode = X8664InstructionName::BinaryOr;
     instruction.description.resize(sizeof(BinaryOrInstruction));
     new (instruction.description.data())
          BinaryOrInstruction{.width = width, .modifiedDestination = modifiedDestination, .source = source};
     return instruction;
}
ecpps::ir::abstract::Instruction ecpps::abi::encoders::x8664::X8664VirtualInstructionEncoder::BuildBinaryAnd(
     Width width, Operand modifiedDestination, Operand source)
{
     ir::abstract::Instruction instruction{};
     instruction.opcode = X8664InstructionName::BinaryAnd;
     instruction.description.resize(sizeof(BinaryAndInstruction));
     new (instruction.description.data())
          BinaryAndInstruction{.width = width, .modifiedDestination = modifiedDestination, .source = source};
     return instruction;
}
ecpps::ir::abstract::Instruction ecpps::abi::encoders::x8664::X8664VirtualInstructionEncoder::BuildBinaryXor(
     Width width, Operand modifiedDestination, Operand source)
{
     ir::abstract::Instruction instruction{};
     instruction.opcode = X8664InstructionName::BinaryXor;
     instruction.description.resize(sizeof(BinaryXorInstruction));
     new (instruction.description.data())
          BinaryXorInstruction{.width = width, .modifiedDestination = modifiedDestination, .source = source};
     return instruction;
}
ecpps::ir::abstract::Instruction ecpps::abi::encoders::x8664::X8664VirtualInstructionEncoder::BuildBitwiseNot(
     Width width, Operand modifiedOperand)
{
     ir::abstract::Instruction instruction{};
     instruction.opcode = X8664InstructionName::BitwiseNot;
     instruction.description.resize(sizeof(BitwiseNotInstruction));
     new (instruction.description.data()) BitwiseNotInstruction{.width = width, .modifiedOperand = modifiedOperand};
     return instruction;
}
ecpps::ir::abstract::Instruction ecpps::abi::encoders::x8664::X8664VirtualInstructionEncoder::BuildArithmeticNegatation(
     Width width, Operand modifiedOperand)
{
     ir::abstract::Instruction instruction{};
     instruction.opcode = X8664InstructionName::Neg;
     instruction.description.resize(sizeof(ArithmeticNegationInstruction));
     new (instruction.description.data())
          ArithmeticNegationInstruction{.width = width, .modifiedOperand = modifiedOperand};
     return instruction;
}

[[nodiscard]] static std::vector<ecpps::ir::abstract::VirtualRegister> SourcesOf(
     const ecpps::ir::abstract::State& value)
{
     using namespace ecpps::abi::encoders::x8664;

     std::vector<ecpps::ir::abstract::VirtualRegister> sources{};
     if (value.type != ecpps::ir::abstract::StateType::Allocation) return sources;

     const auto& base = *std::launder(reinterpret_cast<const AssignedValueBase*>(value.data.data()));
     switch (base.type)
     {
     case AssignedValueType::Copy:
     {
          const auto& copy = *std::launder(reinterpret_cast<const values::CopyRegisterToRegister*>(value.data.data()));
          sources.push_back(std::get<1>(copy.parameters));
          break;
     }
     case AssignedValueType::Add:
     {
          const auto& add = *std::launder(reinterpret_cast<const values::AddRegisters*>(value.data.data()));
          sources.push_back(std::get<0>(add.parameters));
          sources.push_back(std::get<1>(add.parameters));
          break;
     }
     case AssignedValueType::Sub:
     {
          const auto& sub = *std::launder(reinterpret_cast<const values::SubRegisters*>(value.data.data()));
          sources.push_back(std::get<0>(sub.parameters));
          sources.push_back(std::get<1>(sub.parameters));
          break;
     }
     case AssignedValueType::LeftShift:
     {
          const auto& shift = *std::launder(reinterpret_cast<const values::LeftShiftRegisters*>(value.data.data()));
          sources.push_back(std::get<0>(shift.parameters));
          sources.push_back(std::get<1>(shift.parameters));
          break;
     }
     case AssignedValueType::RightShift:
     {
          const auto& shift = *std::launder(reinterpret_cast<const values::RightShiftRegisters*>(value.data.data()));
          sources.push_back(std::get<0>(shift.parameters));
          sources.push_back(std::get<1>(shift.parameters));
          break;
     }
     case AssignedValueType::BinaryOr:
     {
          const auto& binOr = *std::launder(reinterpret_cast<const values::BinaryOrRegisters*>(value.data.data()));
          sources.push_back(std::get<0>(binOr.parameters));
          sources.push_back(std::get<1>(binOr.parameters));
          break;
     }
     case AssignedValueType::BinaryAnd:
     {
          const auto& binAnd = *std::launder(reinterpret_cast<const values::BinaryAndRegisters*>(value.data.data()));
          sources.push_back(std::get<0>(binAnd.parameters));
          sources.push_back(std::get<1>(binAnd.parameters));
          break;
     }
     case AssignedValueType::BinaryXor:
     {
          const auto& binXor = *std::launder(reinterpret_cast<const values::BinaryXorRegisters*>(value.data.data()));
          sources.push_back(std::get<0>(binXor.parameters));
          sources.push_back(std::get<1>(binXor.parameters));
          break;
     }
     case AssignedValueType::BitwiseNot:
     {
          const auto& bitwiseNot =
               *std::launder(reinterpret_cast<const values::BitwiseNotRegisters*>(value.data.data()));
          sources.push_back(std::get<0>(bitwiseNot.parameters));
          break;
     }
     case AssignedValueType::Multiplication:
     {
          const auto& mul = *std::launder(reinterpret_cast<const values::MultiplicationRegisters*>(value.data.data()));
          sources.push_back(std::get<0>(mul.parameters));
          sources.push_back(std::get<1>(mul.parameters));
          break;
     }
     case AssignedValueType::Division:
     {
          const auto& mul = *std::launder(reinterpret_cast<const values::MultiplicationRegisters*>(value.data.data()));
          sources.push_back(std::get<0>(mul.parameters));
          sources.push_back(std::get<1>(mul.parameters));
          break;
     }
     case AssignedValueType::Neg:
     {
          const auto& neg =
               *std::launder(reinterpret_cast<const values::ArithmeticNegationRegisters*>(value.data.data()));
          sources.push_back(std::get<0>(neg.parameters));
          break;
     }
     case AssignedValueType::Movsx:
     {
          const auto& movsx = *std::launder(reinterpret_cast<const values::SignExtendToRegister*>(value.data.data()));
          sources.push_back(std::get<1>(movsx.parameters));
          break;
     }
     case AssignedValueType::Movzx:
     {
          const auto& movzx = *std::launder(reinterpret_cast<const values::ZeroExtendToRegister*>(value.data.data()));
          sources.push_back(std::get<1>(movzx.parameters));
          break;
     }
     case AssignedValueType::AddressOf:
     {
          const auto& addressOf =
               *std::launder(reinterpret_cast<const values::AddressOfAllocation*>(value.data.data()));
          sources.push_back(std::get<0>(addressOf.parameters));
          break;
     }
     case AssignedValueType::Indirect:
     {
          const auto& indirect = *std::launder(reinterpret_cast<const values::IndirectToRegister*>(value.data.data()));
          sources.push_back(std::get<1>(indirect.parameters));
          break;
     }
     case AssignedValueType::CallIndirect:
     {
          const auto& call = *std::launder(reinterpret_cast<const values::IndirectCallResult*>(value.data.data()));
          sources.push_back(std::get<1>(call.parameters));
          break;
     }
     case AssignedValueType::FunctionAddress:
     case AssignedValueType::Call:
     case AssignedValueType::CopyParameter:
     case AssignedValueType::PassArgument:
     case AssignedValueType::LoadStringAddress:
     case AssignedValueType::CopyInteger: break;
     }
     return sources;
}

std::vector<ecpps::ir::abstract::Instruction> ecpps::abi::encoders::x8664::X8664VirtualInstructionEncoder::
     EnsureMaterialisation(ecpps::ir::abstract::VirtualRegister virtualRegister)
{
     const bool spilled = this->IsSpilled(virtualRegister);

     if (this->IsLargeObject(virtualRegister)) return {};
     if (this->_evicted.contains(virtualRegister.index))
     {
          const auto slot = this->EnsureStackSlot(virtualRegister);
          const auto width = MapWidth(this->GetVRM().GetWidth(virtualRegister));
          const auto physical = this->_registerAllocator.Allocate(virtualRegister);

          this->_evicted.erase(virtualRegister.index);
          this->SetMaterialisedRegister(virtualRegister, physical);
          return {BuildMov(width, RegisterOperand{physical}, slot)};
     }

     if (spilled && this->GetVRM().GetValue(virtualRegister).type != ir::abstract::StateType::Allocation)
     {
          std::ignore = this->EnsureStackSlot(virtualRegister);
          return {};
     }

     if (this->GetVRM().IsMaterialised(virtualRegister)) return {};
     std::vector<ir::abstract::Instruction> reloads{};
     const auto& pendingValue = this->GetVRM().GetValue(virtualRegister);
     const bool isCopyOfSpilled =
          pendingValue.type == ir::abstract::StateType::Allocation &&
          std::launder(reinterpret_cast<const AssignedValueBase*>(pendingValue.data.data()))->type ==
               AssignedValueType::Copy;
     for (const auto source : SourcesOf(pendingValue))
     {
          if (!this->_evicted.contains(source.index)) continue;
          if (isCopyOfSpilled && this->IsSpilled(source)) continue;
          ecpps::detail::AppendRange(reloads, this->EnsureMaterialisation(source));
     }

     const auto& value = this->GetVRM().GetValue(virtualRegister);
     if (value.type == ir::abstract::StateType::Unknown)
     {
          ir::abstract::State materialisedState{};
          const auto assigned = this->_registerAllocator.Allocate(virtualRegister);
          materialisedState.type = ir::abstract::StateType::Allocation;
          materialisedState.data.resize(sizeof(materialisations::PhysicalRegister));
          materialisations::PhysicalRegister& physical =
               *new (materialisedState.data.data()) materialisations::PhysicalRegister{};
          physical.parameters = std::make_tuple(assigned);
          this->GetVRM().Materialise(virtualRegister, materialisedState);
          this->SetMaterialisedRegister(virtualRegister, assigned);

          return {};
     }

     runtime_assert(value.type != ir::abstract::StateType::Impossible,
                    "Cannot materialise a register with impossible state");

     const auto& valueBase = *std::launder(reinterpret_cast<const AssignedValueBase*>(value.data.data()));

     MaterialisationOutcome outcome;
     switch (valueBase.type)
     {
     case ecpps::abi::encoders::x8664::AssignedValueType::Copy:
          outcome = MaterialisationImplementation<ir::abstract::VirtualInstructionType::Copy>(
               virtualRegister, std::span<const std::byte>{value.data});
          break;
     case ecpps::abi::encoders::x8664::AssignedValueType::CopyInteger:
          outcome = MaterialisationImplementation<ir::abstract::VirtualInstructionType::CopyInteger>(
               virtualRegister, std::span<const std::byte>{value.data});
          break;
     case ecpps::abi::encoders::x8664::AssignedValueType::Add:
          outcome = MaterialisationImplementation<ir::abstract::VirtualInstructionType::Add>(
               virtualRegister, std::span<const std::byte>{value.data});
          break;
     case ecpps::abi::encoders::x8664::AssignedValueType::Sub:
          outcome = MaterialisationImplementation<ir::abstract::VirtualInstructionType::Sub>(
               virtualRegister, std::span<const std::byte>{value.data});
          break;
     case ecpps::abi::encoders::x8664::AssignedValueType::LeftShift:
          outcome = MaterialisationImplementation<ir::abstract::VirtualInstructionType::LeftShift>(
               virtualRegister, std::span<const std::byte>{value.data});
          break;
     case ecpps::abi::encoders::x8664::AssignedValueType::RightShift:
          outcome = MaterialisationImplementation<ir::abstract::VirtualInstructionType::RightShift>(
               virtualRegister, std::span<const std::byte>{value.data});
          break;
     case ecpps::abi::encoders::x8664::AssignedValueType::BinaryOr:
          outcome = MaterialisationImplementation<ir::abstract::VirtualInstructionType::BinaryOr>(
               virtualRegister, std::span<const std::byte>{value.data});
          break;
     case ecpps::abi::encoders::x8664::AssignedValueType::BinaryAnd:
          outcome = MaterialisationImplementation<ir::abstract::VirtualInstructionType::BinaryAnd>(
               virtualRegister, std::span<const std::byte>{value.data});
          break;
     case ecpps::abi::encoders::x8664::AssignedValueType::BinaryXor:
          outcome = MaterialisationImplementation<ir::abstract::VirtualInstructionType::BinaryXor>(
               virtualRegister, std::span<const std::byte>{value.data});
          break;
     case ecpps::abi::encoders::x8664::AssignedValueType::BitwiseNot:
          outcome = MaterialisationImplementation<ir::abstract::VirtualInstructionType::BitwiseNot>(
               virtualRegister, std::span<const std::byte>{value.data});
          break;
     case ecpps::abi::encoders::x8664::AssignedValueType::Neg:
          outcome = MaterialisationImplementation<ir::abstract::VirtualInstructionType::ArithmeticNegate>(
               virtualRegister, std::span<const std::byte>{value.data});
          break;
     case ecpps::abi::encoders::x8664::AssignedValueType::Movsx:
          outcome = MaterialisationImplementation<ir::abstract::VirtualInstructionType::SignExtension>(
               virtualRegister, std::span<const std::byte>{value.data});
          break;
     case ecpps::abi::encoders::x8664::AssignedValueType::Movzx:
          outcome = MaterialisationImplementation<ir::abstract::VirtualInstructionType::ZeroExtension>(
               virtualRegister, std::span<const std::byte>{value.data});
          break;
     case ecpps::abi::encoders::x8664::AssignedValueType::Call:
     case ecpps::abi::encoders::x8664::AssignedValueType::CallIndirect:
          outcome = MaterialisationImplementation<ir::abstract::VirtualInstructionType::CallWithResult>(
               virtualRegister, std::span<const std::byte>{value.data});
          break;
     case ecpps::abi::encoders::x8664::AssignedValueType::PassArgument:
          outcome = MaterialisationImplementation<ir::abstract::VirtualInstructionType::PassArgument>(
               virtualRegister, std::span<const std::byte>{value.data});
          break;
     case ecpps::abi::encoders::x8664::AssignedValueType::CopyParameter:
          outcome = MaterialisationImplementation<ir::abstract::VirtualInstructionType::CopyParameter>(
               virtualRegister, std::span<const std::byte>{value.data});
          break;
     case ecpps::abi::encoders::x8664::AssignedValueType::AddressOf:
          outcome = MaterialisationImplementation<ir::abstract::VirtualInstructionType::AddressOf>(
               virtualRegister, std::span<const std::byte>{value.data});
          break;
     case ecpps::abi::encoders::x8664::AssignedValueType::LoadStringAddress:
          outcome = MaterialisationImplementation<ir::abstract::VirtualInstructionType::LoadStringAddress>(
               virtualRegister, std::span<const std::byte>{value.data});
          break;
     case ecpps::abi::encoders::x8664::AssignedValueType::FunctionAddress:
          outcome = MaterialisationImplementation<ir::abstract::VirtualInstructionType::LoadFunctionAddress>(
               virtualRegister, std::span<const std::byte>{value.data});
          break;
     case ecpps::abi::encoders::x8664::AssignedValueType::Multiplication:
          outcome = MaterialisationImplementation<ir::abstract::VirtualInstructionType::Multiplication>(
               virtualRegister, std::span<const std::byte>{value.data});
          break;
     case ecpps::abi::encoders::x8664::AssignedValueType::Division:
          outcome = MaterialisationImplementation<ir::abstract::VirtualInstructionType::Division>(
               virtualRegister, std::span<const std::byte>{value.data});
          break;
     case ecpps::abi::encoders::x8664::AssignedValueType::Indirect:
          outcome = MaterialisationImplementation<ir::abstract::VirtualInstructionType::Indirection>(
               virtualRegister, std::span<const std::byte>{value.data});
          break;
     default: throw TracedException(std::format("Invalid opcode: {}", std::to_underlying(valueBase.type)));
     }

     ir::abstract::State materialisedState{};
     materialisedState.type = ir::abstract::StateType::Allocation;
     materialisedState.data.resize(sizeof(materialisations::PhysicalRegister));
     materialisations::PhysicalRegister& physical =
          *new (materialisedState.data.data()) materialisations::PhysicalRegister{};
     physical.parameters = std::make_tuple(outcome.assignedRegister);
     this->GetVRM().Materialise(virtualRegister, materialisedState);
     this->SetMaterialisedRegister(virtualRegister, outcome.assignedRegister);

     outcome.instructions.insert(outcome.instructions.begin(), reloads.begin(), reloads.end());

     if (spilled)
     {
          const auto slot = this->EnsureStackSlot(virtualRegister);
          const auto width = MapWidth(this->GetVRM().GetWidth(virtualRegister));

          outcome.instructions.push_back(BuildMov(width, slot, RegisterOperand{outcome.assignedRegister}));
          this->RecordStackDefinition(virtualRegister);
     }

     return std::move(outcome.instructions);
}

[[nodiscard]] static std::string FormatRegister(ecpps::abi::encoders::x8664::RegisterIndex index)
{
     std::string formattedRegister{};
     switch (index)
     {
     case ecpps::abi::encoders::x8664::RegisterIndex::Rax: formattedRegister = "rax"; break;
     case ecpps::abi::encoders::x8664::RegisterIndex::Rbx: formattedRegister = "rbx"; break;
     case ecpps::abi::encoders::x8664::RegisterIndex::Rcx: formattedRegister = "rcx"; break;
     case ecpps::abi::encoders::x8664::RegisterIndex::Rdx: formattedRegister = "rdx"; break;
     case ecpps::abi::encoders::x8664::RegisterIndex::Rsp: formattedRegister = "rsp"; break;
     case ecpps::abi::encoders::x8664::RegisterIndex::Rbp: formattedRegister = "rbp"; break;
     case ecpps::abi::encoders::x8664::RegisterIndex::Rsi: formattedRegister = "rsi"; break;
     case ecpps::abi::encoders::x8664::RegisterIndex::Rdi: formattedRegister = "rdi"; break;
     case ecpps::abi::encoders::x8664::RegisterIndex::R8: formattedRegister = "r8"; break;
     case ecpps::abi::encoders::x8664::RegisterIndex::R9: formattedRegister = "r9"; break;
     case ecpps::abi::encoders::x8664::RegisterIndex::R10: formattedRegister = "r10"; break;
     case ecpps::abi::encoders::x8664::RegisterIndex::R11: formattedRegister = "r11"; break;
     case ecpps::abi::encoders::x8664::RegisterIndex::R12: formattedRegister = "r12"; break;
     case ecpps::abi::encoders::x8664::RegisterIndex::R13: formattedRegister = "r13"; break;
     case ecpps::abi::encoders::x8664::RegisterIndex::R14: formattedRegister = "r14"; break;
     case ecpps::abi::encoders::x8664::RegisterIndex::R15: formattedRegister = "r15"; break;
     case ecpps::abi::encoders::x8664::RegisterIndex::Rip: formattedRegister = "rip"; break;
     }
     return formattedRegister;
}
[[nodiscard]] std::string ecpps::abi::encoders::x8664::ToString(ir::abstract::ConditionCode condition)
{
     switch (condition)
     {
     case ir::abstract::ConditionCode::Above: return "A";
     case ir::abstract::ConditionCode::AboveEqual: return "AE";
     case ir::abstract::ConditionCode::Below: return "B";
     case ir::abstract::ConditionCode::BelowEqual: return "BE";
     case ir::abstract::ConditionCode::Greater: return "G";
     case ir::abstract::ConditionCode::GreaterEqual: return "GE";
     case ir::abstract::ConditionCode::Less: return "L";
     case ir::abstract::ConditionCode::LessEqual: return "LE";
     case ir::abstract::ConditionCode::Equal: return "E";
     case ir::abstract::ConditionCode::NotEqual: return "NE";
     default: return "__unknown_jmp";
     }
}

[[nodiscard]] std::string ecpps::abi::encoders::x8664::ToString(const Operand& operand)
{
     return std::visit(
          OverloadedVisitor{
               [](const RegisterOperand& reg)
               {
                    return FormatRegister(reg.index);
               },
               [](const MemoryOperand& mem)
               {
                    const auto base = FormatRegister(mem.relativeTo);
                    if (mem.offset < 0) return std::format("[{} - {}]", base, -static_cast<std::int64_t>(mem.offset));
                    return std::format("[{} + {}]", base, mem.offset);
               },
               [](const IntegerOperand& integer)
               {
                    return std::format("{}", integer.value);
               },
               [](const StringAddressOperand& string)
               {
                    return std::format("[rip + string#{} + {}]", string.tableIndex, string.offset);
               },
               [](const StackOperand& stack)
               {
                    return std::format("[locals + {}]", stack.offset);
               },
          },
          operand);
}
void ecpps::abi::encoders::x8664::X8664VirtualInstructionEncoder::RecordStackDefinition(
     const ir::abstract::VirtualRegister reg)
{
     runtime_assert(this->_stackSlots.contains(reg.index), "Missing stack definition");
     this->Redefine(reg, {});
     if (!this->IsLargeObject(reg)) this->_evicted.insert(reg.index);
}

// Keep this by-value sink to move temporary states into the register map.
void ecpps::abi::encoders::x8664::X8664VirtualInstructionEncoder::Redefine(
     ecpps::ir::abstract::VirtualRegister reg,
     ecpps::ir::abstract::State value) // NOLINT(performance-unnecessary-value-param)
{
     this->_evicted.erase(reg.index);
     if (this->GetVRM().IsMaterialised(reg))
     {
          this->_registerAllocator.Free(reg);
          this->GetVRM().ClearMaterialisation(reg);
     }

     this->GetVRM().UpdateValue(reg, std::move(value));
}

ecpps::abi::encoders::x8664::Operand ecpps::abi::encoders::x8664::X8664VirtualInstructionEncoder::ResolveStackOperand(
     const Operand& operand) const
{
     const auto* stack = std::get_if<StackOperand>(&operand);
     if (stack == nullptr) return operand;

     if (stack->isIncomingParameter)
     {
          const auto incomingBaseOffset =
               this->OmitsFramePointer() ? this->_stackFrameSize + this->SavedRegistersSize() + sizeof(std::uint64_t)
                                         : 2 * sizeof(std::uint64_t);
          const auto offset = incomingBaseOffset + this->_target->platform->InitialStackReserve() + stack->offset;
          const auto base = this->OmitsFramePointer() ? RegisterIndex::Rsp : RegisterIndex::Rbp;
          return MemoryOperand{.relativeTo = base, .offset = static_cast<std::int32_t>(offset)};
     }

     const auto aboveRsp = this->_outgoingReserve + stack->offset;
     runtime_assert(aboveRsp < this->_stackFrameSize, "Stack slot lies outside of the stack frame");

     if (this->OmitsFramePointer())
          return MemoryOperand{.relativeTo = RegisterIndex::Rsp, .offset = static_cast<std::int32_t>(aboveRsp)};

     return MemoryOperand{
          .relativeTo = RegisterIndex::Rbp,
          .offset = static_cast<std::int32_t>(aboveRsp) -
                    static_cast<std::int32_t>(this->_stackFrameSize + this->SavedRegistersSize()),
     };
}

void ecpps::abi::encoders::x8664::X8664VirtualInstructionEncoder::ResolveStackOperands(
     std::vector<ir::abstract::Instruction>& instructions) const
{
     for (auto& instruction : instructions)
     {
          switch (instruction.opcode)
          {
          case X8664InstructionName::Mov:
          {
               auto* mov = std::launder(reinterpret_cast<MovInstruction*>(instruction.description.data()));
               mov->destination = this->ResolveStackOperand(mov->destination);
               mov->source = this->ResolveStackOperand(mov->source);
               break;
          }
          case X8664InstructionName::Lea:
          {
               auto* lea = std::launder(reinterpret_cast<LeaInstruction*>(instruction.description.data()));
               lea->address = this->ResolveStackOperand(lea->address);
               break;
          }
          case X8664InstructionName::Add:
          {
               auto* add = std::launder(reinterpret_cast<AddInstruction*>(instruction.description.data()));
               add->modifiedDestination = this->ResolveStackOperand(add->modifiedDestination);
               add->source = this->ResolveStackOperand(add->source);
               break;
          }
          case X8664InstructionName::Sub:
          {
               auto* sub = std::launder(reinterpret_cast<SubInstruction*>(instruction.description.data()));
               sub->modifiedDestination = this->ResolveStackOperand(sub->modifiedDestination);
               sub->source = this->ResolveStackOperand(sub->source);
               break;
          }
          case X8664InstructionName::SignExtend:
          case X8664InstructionName::ZeroExtend:
          {
               auto* extend = std::launder(reinterpret_cast<MovExtendInstruction*>(instruction.description.data()));
               extend->source = ResolveStackOperand(extend->source);
               extend->destination = ResolveStackOperand(extend->destination);
               break;
          }
          case X8664InstructionName::Cmp:
          {
               auto* c = std::launder(reinterpret_cast<CmpInstruction*>(instruction.description.data()));
               c->left = ResolveStackOperand(c->left);
               c->right = ResolveStackOperand(c->right);
               break;
          }
          default: break;
          }
     }
}

void ecpps::abi::encoders::x8664::X8664VirtualInstructionEncoder::Finalise(
     std::vector<ir::abstract::Instruction>& instructions)
{
     this->_savedRegisters = this->CollectCalleeSavedWrites(instructions);

     const std::size_t rawSize = this->_outgoingReserve + this->_localsSize;
     this->_stackFrameSize = rawSize;

     const bool hasCall =
          std::ranges::contains(instructions, X8664InstructionName::Call, &ir::abstract::Instruction::opcode);
     if (rawSize != 0 || !this->_savedRegisters.empty() || hasCall)
     {
          const std::size_t alignment = this->_target->platform->StackAlignment();
          if (alignment != 0)
          {
               constexpr std::size_t slotSize = sizeof(std::uint64_t);
               const std::size_t alreadyPushed =
                    slotSize + (this->OmitsFramePointer() ? 0 : slotSize) + this->SavedRegistersSize();
               this->_stackFrameSize =
                    ((rawSize + alreadyPushed + alignment - 1) / alignment * alignment) - alreadyPushed;
          }
     }

     this->ResolveStackOperands(instructions);

     if (this->_stackFrameSize == 0 && this->_savedRegisters.empty() && !hasCall) return;

     this->InsertPrologue(instructions);
     this->InsertEpilogue(instructions);
}

void ecpps::abi::encoders::x8664::X8664VirtualInstructionEncoder::RecordCalleeSavedWrite(std::uint32_t& written,
                                                                                         const Operand& operand) const
{
     const auto* registerOperand = std::get_if<RegisterOperand>(&operand);
     if (registerOperand == nullptr) return;

     const auto index = registerOperand->index;
     if (index == RegisterIndex::Rsp || index == RegisterIndex::Rbp) return;
     if (!this->_target->platform->IsCalleeSaved(std::to_underlying(index))) return;

     written |= 1U << std::to_underlying(index);
}

std::vector<ecpps::abi::encoders::x8664::RegisterIndex> ecpps::abi::encoders::x8664::X8664VirtualInstructionEncoder::
     CollectCalleeSavedWrites(const std::vector<ir::abstract::Instruction>& instructions) const
{
     std::uint32_t written{};

     for (const auto& instruction : instructions)
     {
          switch (instruction.opcode)
          {
          case X8664InstructionName::Mov:
          {
               const auto* mov = std::launder(reinterpret_cast<const MovInstruction*>(instruction.description.data()));
               this->RecordCalleeSavedWrite(written, mov->destination);
               break;
          }
          case X8664InstructionName::Add:
          {
               const auto* add = std::launder(reinterpret_cast<const AddInstruction*>(instruction.description.data()));
               this->RecordCalleeSavedWrite(written, add->modifiedDestination);
               break;
          }
          case X8664InstructionName::Lea:
          {
               const auto* lea = std::launder(reinterpret_cast<const LeaInstruction*>(instruction.description.data()));
               this->RecordCalleeSavedWrite(written, lea->destination);
               break;
          }
          case X8664InstructionName::Sub:
          {
               const auto* sub = std::launder(reinterpret_cast<const SubInstruction*>(instruction.description.data()));
               this->RecordCalleeSavedWrite(written, sub->modifiedDestination);
               break;
          }
          case X8664InstructionName::BinaryAnd:
          {
               const auto* value =
                    std::launder(reinterpret_cast<const BinaryAndInstruction*>(instruction.description.data()));
               this->RecordCalleeSavedWrite(written, value->modifiedDestination);
               break;
          }
          case X8664InstructionName::BinaryOr:
          {
               const auto* value =
                    std::launder(reinterpret_cast<const BinaryOrInstruction*>(instruction.description.data()));
               this->RecordCalleeSavedWrite(written, value->modifiedDestination);
               break;
          }
          case X8664InstructionName::BinaryXor:
          {
               const auto* value =
                    std::launder(reinterpret_cast<const BinaryXorInstruction*>(instruction.description.data()));
               this->RecordCalleeSavedWrite(written, value->modifiedDestination);
               break;
          }
          case X8664InstructionName::LeftShift:
          case X8664InstructionName::RightShift:
          {
               const auto* value =
                    std::launder(reinterpret_cast<const ShiftInstruction*>(instruction.description.data()));
               this->RecordCalleeSavedWrite(written, value->modifiedDestination);
               break;
          }
          case X8664InstructionName::Neg:
          {
               const auto* value = std::launder(
                    reinterpret_cast<const ArithmeticNegationInstruction*>(instruction.description.data()));
               this->RecordCalleeSavedWrite(written, value->modifiedOperand);
               break;
          }
          case X8664InstructionName::BitwiseNot:
          {
               const auto* value =
                    std::launder(reinterpret_cast<const BitwiseNotInstruction*>(instruction.description.data()));
               this->RecordCalleeSavedWrite(written, value->modifiedOperand);
               break;
          }
          case X8664InstructionName::SignExtend:
          case X8664InstructionName::ZeroExtend:
          {
               const auto* value =
                    std::launder(reinterpret_cast<const MovExtendInstruction*>(instruction.description.data()));
               this->RecordCalleeSavedWrite(written, value->destination);
               break;
          }
          case X8664InstructionName::FunctionAddress:
          {
               const auto* value =
                    std::launder(reinterpret_cast<const FunctionAddressInstruction*>(instruction.description.data()));
               this->RecordCalleeSavedWrite(written, value->destination);
               break;
          }
          case X8664InstructionName::Cmov:
          case X8664InstructionName::Setcc:
          {
               const auto* value =
                    std::launder(reinterpret_cast<const ConditionalInstruction*>(instruction.description.data()));
               this->RecordCalleeSavedWrite(written, RegisterOperand{value->destination});
               break;
          }
          case X8664InstructionName::Xchg:
          {
               const auto* value =
                    std::launder(reinterpret_cast<const XchgInstruction*>(instruction.description.data()));
               this->RecordCalleeSavedWrite(written, value->modifiedDestination);
               this->RecordCalleeSavedWrite(written, value->modifiedSource);
               break;
          }
          default: break;
          }
     }

     std::vector<RegisterIndex> registers{};
     for (const auto index : std::views::iota(0U, 16U))
          if (((written >> index) & 1U) != 0) registers.push_back(static_cast<RegisterIndex>(index));

     return registers;
}

void ecpps::abi::encoders::x8664::X8664VirtualInstructionEncoder::InsertPrologue(
     std::vector<ir::abstract::Instruction>& instructions)
{
     std::vector<ir::abstract::Instruction> prologue{};

     if (!this->OmitsFramePointer())
     {
          prologue.push_back(BuildPush(RegisterOperand{RegisterIndex::Rbp}));
          prologue.push_back(
               BuildMov(Width::W64, RegisterOperand{RegisterIndex::Rbp}, RegisterOperand{RegisterIndex::Rsp}));
     }

     for (const auto saved : this->_savedRegisters) prologue.push_back(BuildPush(RegisterOperand{saved}));

     if (this->_stackFrameSize != 0)
          prologue.push_back(
               BuildSub(Width::W64, RegisterOperand{RegisterIndex::Rsp}, IntegerOperand{this->_stackFrameSize}));

     instructions.insert(instructions.begin(), prologue.begin(), prologue.end());
}

void ecpps::abi::encoders::x8664::X8664VirtualInstructionEncoder::InsertEpilogue(
     std::vector<ir::abstract::Instruction>& instructions)
{
     std::vector<ir::abstract::Instruction> epilogue{};

     if (this->_stackFrameSize != 0)
          epilogue.push_back(
               BuildAdd(Width::W64, RegisterOperand{RegisterIndex::Rsp}, IntegerOperand{this->_stackFrameSize}));

     for (const auto saved : this->_savedRegisters | std::views::reverse)
          epilogue.push_back(BuildPop(RegisterOperand{saved}));

     if (!this->OmitsFramePointer()) epilogue.push_back(BuildPop(RegisterOperand{RegisterIndex::Rbp}));

     for (std::size_t index = instructions.size(); index-- > 0;)
     {
          if (instructions[index].opcode != X8664InstructionName::Ret) continue;

          instructions.insert(instructions.begin() + static_cast<std::ptrdiff_t>(index), epilogue.begin(),
                              epilogue.end());
     }
}

[[nodiscard]] std::string ecpps::abi::encoders::x8664::ToString(const Width width)
{
     switch (width)
     {
     case Width::W8: return "8";
     case Width::W16: return "16";
     case Width::W32: return "32";
     case Width::W64: return "64";
     }

     std::unreachable();
}
std::size_t ecpps::abi::encoders::x8664::X8664VirtualInstructionEncoder::NextUse(
     const ecpps::ir::abstract::VirtualRegister reg) const
{
     constexpr auto never = std::numeric_limits<std::size_t>::max();

     const auto sites = this->_useSites.find(reg.index);
     const auto remaining = this->_remainingUses.find(reg.index);
     if (sites == this->_useSites.end() || remaining == this->_remainingUses.end() || remaining->second == 0)
          return never;

     return sites->second[sites->second.size() - remaining->second];
}

bool ecpps::abi::encoders::x8664::X8664VirtualInstructionEncoder::EvictOne(void)
{
     std::optional<ir::abstract::VirtualRegister> victim{};
     std::size_t furthest = 0;

     for (const auto& cell : this->_registerAllocator.Snapshot())
     {
          if (!cell.owner.has_value() || !this->_evictable.contains(cell.owner->index)) continue;
          if (this->IsLocked(cell.reg)) continue;

          const auto distance = this->NextUse(*cell.owner);
          if (victim.has_value() && distance <= furthest) continue;

          victim = cell.owner;
          furthest = distance;
     }

     if (!victim.has_value()) return false;

     this->_evictable.erase(victim->index);
     ecpps::detail::AppendRange(this->_pendingSpills, this->Evict(*victim));
     return true;
}

void ecpps::abi::encoders::x8664::X8664VirtualInstructionEncoder::CollectDependencies(
     const ecpps::ir::abstract::VirtualRegister reg, std::unordered_set<std::size_t>& required)
{
     if (!required.insert(reg.index).second) return;
     if (this->IsSpilled(reg) || this->GetVRM().IsMaterialised(reg) || this->_evicted.contains(reg.index)) return;

     for (const auto source : SourcesOf(this->GetVRM().GetValue(reg))) this->CollectDependencies(source, required);
}

std::string ecpps::abi::encoders::x8664::X8664VirtualInstructionEncoder::DescribeRegisterState(void) const
{
     std::string text{};
     for (const auto& cell : this->_registerAllocator.Snapshot())
     {
          if (!cell.owner.has_value())
          {
               text += std::format("  {} free\n", FormatRegister(cell.reg));
               continue;
          }

          const auto uses = this->_remainingUses.find(cell.owner->index);
          text += std::format("  {} <- v{} (remaining uses: {}, evictable: {})\n", FormatRegister(cell.reg),
                              cell.owner->index, uses == this->_remainingUses.end() ? 0 : uses->second,
                              this->_evictable.contains(cell.owner->index));
     }
     return text;
}

std::vector<ecpps::ir::abstract::Instruction> ecpps::abi::encoders::x8664::X8664VirtualInstructionEncoder::Evict(
     const ecpps::ir::abstract::VirtualRegister victim)
{
     const auto physical = this->PhysicalRegisterOf(victim);
     const bool dead = this->NextUse(victim) == std::numeric_limits<std::size_t>::max();

     this->_registerAllocator.Free(victim);
     this->GetVRM().ClearMaterialisation(victim);
     if (dead) return {};

     const auto slot = this->EnsureStackSlot(victim);
     const auto width = MapWidth(this->GetVRM().GetWidth(victim));
     this->_evicted.insert(victim.index);

     return {BuildMov(width, slot, RegisterOperand{physical})};
}

void ecpps::abi::encoders::x8664::X8664VirtualInstructionEncoder::SetMaterialisedRegister(
     const ecpps::ir::abstract::VirtualRegister reg, const RegisterIndex physicalRegister)
{
     ir::abstract::State state{};
     state.type = ir::abstract::StateType::Allocation;
     state.data.resize(sizeof(materialisations::PhysicalRegister));
     auto& physical = *new (state.data.data()) materialisations::PhysicalRegister{};
     physical.parameters = std::make_tuple(physicalRegister);
     this->GetVRM().Materialise(reg, std::move(state));
}
std::size_t ecpps::abi::encoders::x8664::X8664VirtualInstructionEncoder::StackParameterSlot(
     const std::size_t parameterIndex, const std::size_t numberOfParameters) const
{
     const auto& platform = *this->_target->platform;
     if (platform.StackParameterOrder() == api::StackParameterOrdering::Forward)
          return parameterIndex - platform.IntegerParameterRegisterCount();
     return numberOfParameters - 1 - parameterIndex;
}

bool ecpps::abi::encoders::x8664::X8664VirtualInstructionEncoder::IsTerminator(
     const ir::abstract::VirtualInstructionType type) noexcept
{
     using Type = ir::abstract::VirtualInstructionType;
     return type == Type::Return || type == Type::ReturnAggregate || type == Type::UnconditionalJump ||
            type == Type::CompareAndJump || type == Type::Unreachable;
}

std::size_t ecpps::abi::encoders::x8664::X8664VirtualInstructionEncoder::BlockForLabel(
     const std::unordered_map<std::size_t, std::size_t>& labels, const std::size_t label) const
{
     const auto found = labels.find(label);
     runtime_assert(found != labels.end(), "Jump to a label that was never placed");
     return found->second;
}

void ecpps::abi::encoders::x8664::X8664VirtualInstructionEncoder::BuildControlFlowGraph(
     const std::vector<ir::abstract::VirtualInstruction>& input)
{
     using Type = ir::abstract::VirtualInstructionType;
     this->_blocks.clear();
     const auto count = input.size();

     std::vector<bool> leader(count + 1, false);
     if (count != 0) leader[0] = true;
     this->_hasControlFlow = false;
     for (std::size_t i = 0; i < count; i++)
     {
          if (input[i].type == Type::Label) leader[i] = true;
          if (IsTerminator(input[i].type)) leader[i + 1] = true;
          if (input[i].type != Type::Return && (input[i].type == Type::Label || IsTerminator(input[i].type)))
               this->_hasControlFlow = true;
     }

     std::unordered_map<std::size_t, std::size_t> blockOfLabel{};
     for (std::size_t begin = 0; begin < count;)
     {
          auto end = begin + 1;
          while (end < count && !leader[end]) end++;
          if (input[begin].type == Type::Label) blockOfLabel[input[begin].operands[0].index] = this->_blocks.size();
          this->_blocks.push_back(BasicBlock{.begin = begin, .end = end});
          begin = end;
     }

     for (std::size_t b = 0; b < this->_blocks.size(); b++)
     {
          auto& block = this->_blocks[b];
          const auto& last = input[block.end - 1];
          const bool hasNext = b + 1 < this->_blocks.size();
          switch (last.type)
          {
          case Type::Return:
          case Type::ReturnAggregate:
          case Type::Unreachable: break;
          case Type::UnconditionalJump:
               block.successors.push_back(this->BlockForLabel(blockOfLabel, last.operands[0].index));
               break;
          case Type::CompareAndJump:
               block.successors.push_back(this->BlockForLabel(blockOfLabel, last.operands[3].index));
               if (hasNext) block.successors.push_back(b + 1);
               break;
          default:
               if (hasNext) block.successors.push_back(b + 1);
               break;
          }
     }
}

void ecpps::abi::encoders::x8664::X8664VirtualInstructionEncoder::ComputeLiveness(
     const std::vector<ir::abstract::VirtualInstruction>& input)
{
     for (auto& block : this->_blocks)
     {
          for (std::size_t i = block.begin; i < block.end; i++)
          {
               for (const auto& source : ir::abstract::SourceRegistersOf(input[i]))
                    if (!block.def.contains(source.index)) block.use.insert(source.index);
               if (const auto destination = ir::abstract::DestinationOperandIndex(input[i]))
                    block.def.insert(input[i].operands[*destination].index);
          }
     }
     for (bool changed = true; changed;)
     {
          changed = false;
          for (std::size_t b = this->_blocks.size(); b-- > 0;)
          {
               auto& block = this->_blocks[b];
               for (const auto successor : block.successors)
                    for (const auto v : this->_blocks[successor].liveIn) changed |= block.liveOut.insert(v).second;
               for (const auto v : block.liveOut)
                    if (!block.def.contains(v)) changed |= block.liveIn.insert(v).second;
               for (const auto v : block.use) changed |= block.liveIn.insert(v).second;
          }
     }
}

bool ecpps::abi::encoders::x8664::X8664VirtualInstructionEncoder::IsRematerialisable(
     const ir::abstract::VirtualRegister reg)
{
     if (this->IsMutable(reg) || this->_addressTaken.contains(reg.index)) return false;
     const auto& value = this->GetVRM().GetValue(reg);
     if (value.type != ir::abstract::StateType::Allocation) return false;
     return std::launder(reinterpret_cast<const AssignedValueBase*>(value.data.data()))->type ==
            AssignedValueType::CopyInteger;
}

void ecpps::abi::encoders::x8664::X8664VirtualInstructionEncoder::BeginBlock(
     const std::vector<ir::abstract::VirtualInstruction>& input, const BasicBlock& block)
{
     for (const auto& cell : this->_registerAllocator.Snapshot())
          if (cell.owner.has_value()) this->ReleaseRegister(*cell.owner);
     this->_pendingSpills.clear();
     this->_evictable.clear();

     this->_remainingUses.clear();
     this->_useSites.clear();
     for (std::size_t i = block.begin; i < block.end; i++)
          for (const auto& source : ir::abstract::SourceRegistersOf(input[i]))
          {
               this->_remainingUses[source.index]++;
               this->_useSites[source.index].push_back(i);
          }
     for (const auto v : block.liveOut)
     {
          this->_remainingUses[v]++;
          this->_useSites[v].push_back(block.end);
     }

     if (block.begin == 0) return;
     for (const auto v : block.liveIn)
     {
          const ir::abstract::VirtualRegister reg{.index = v};
          this->_evicted.erase(v);
          if (this->IsLargeObject(reg) || this->IsRematerialisable(reg)) continue;
          std::ignore = this->EnsureStackSlot(reg);
          this->_evicted.insert(v);
     }
}

std::vector<ecpps::ir::abstract::Instruction> ecpps::abi::encoders::x8664::X8664VirtualInstructionEncoder::FlushLiveOut(
     const BasicBlock& block)
{
     std::vector<ir::abstract::Instruction> out{};
     std::vector<std::size_t> live(block.liveOut.begin(), block.liveOut.end());
     std::ranges::sort(live);

     for (const auto v : live)
     {
          const ir::abstract::VirtualRegister reg{.index = v};
          if (this->IsRematerialisable(reg) || this->_evicted.contains(v) || this->_addressTaken.contains(v)) continue;

          this->_pendingSpills.clear();
          this->_evictable.clear();
          std::unordered_set<std::size_t> required{};
          this->CollectDependencies(reg, required);
          for (const auto& cell : this->_registerAllocator.Snapshot())
               if (cell.owner.has_value() && !required.contains(cell.owner->index))
                    this->_evictable.insert(cell.owner->index);

          auto code = this->EnsureMaterialisation(reg);
          ecpps::detail::AppendRange(out, std::move(this->_pendingSpills));
          this->_pendingSpills.clear();
          ecpps::detail::AppendRange(out, std::move(code));

          if (this->_evicted.contains(v) || !this->GetVRM().IsMaterialised(reg)) continue;
          out.push_back(BuildMov(MapWidth(this->GetVRM().GetWidth(reg)), this->EnsureStackSlot(reg),
                                 RegisterOperand{this->PhysicalRegisterOf(reg)}));
     }
     return out;
}
bool ecpps::abi::encoders::x8664::X8664VirtualInstructionEncoder::IsLargeObject(const ir::abstract::VirtualRegister reg)
{
     return this->GetVRM().GetWidth(reg) > 64;
}
