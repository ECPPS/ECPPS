#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <format>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <variant>
#include <vector>
#include "CodeGeneration/AbstractNodes.h"
#include "Machine/Encoders/API/VirtualInstructionEncoder.h"
#include "Machine/Machine.h"
#include "RuntimeAssert.h"

namespace ecpps::abi::encoders::x8664
{
     enum struct OperandType : std::uint8_t
     {
          Register,
          Memory,
          Integer,
     };

     struct X8664InstructionName
     {
          explicit X8664InstructionName(void) = delete;

          constexpr static std::size_t Mov = 0;
          constexpr static std::size_t Add = 1;
          constexpr static std::size_t Ret = 2;
          constexpr static std::size_t Sub = 3;
          constexpr static std::size_t Push = 4;
          constexpr static std::size_t Pop = 5;
          constexpr static std::size_t LeftShift = 6;
          constexpr static std::size_t RightShift = 7;
          constexpr static std::size_t Xchg = 8;
          constexpr static std::size_t BinaryOr = 9;
          constexpr static std::size_t BinaryAnd = 10;
          constexpr static std::size_t BinaryXor = 11;
          constexpr static std::size_t BitwiseNot = 12;
          constexpr static std::size_t Neg = 13;
          constexpr static std::size_t SignExtend = 14;
          constexpr static std::size_t ZeroExtend = 15;
          constexpr static std::size_t Call = 16;
          constexpr static std::size_t Lea = 17;
          constexpr static std::size_t Jmp = 18;
          constexpr static std::size_t Label = 19;
          constexpr static std::size_t Cmp = 20;
          constexpr static std::size_t Jcc = 21;
          constexpr static std::size_t Mul = 22;
          constexpr static std::size_t Div = 23;
          constexpr static std::size_t UD2 = 24;
          constexpr static std::size_t FunctionAddress = 25;
          constexpr static std::size_t Setcc = 26;
          constexpr static std::size_t Cmov = 27;
     };

     enum struct EncodingSpillage : std::uint8_t
     {
          None,
          Moderate,
          Aggressive,
     };

     enum struct FramePointer : std::uint8_t
     {
          Keep,
          Omit,
     };

     [[nodiscard]] constexpr ir::abstract::AllocationClass SpillThreshold(const EncodingSpillage optimisation) noexcept
     {
          switch (optimisation)
          {
          case EncodingSpillage::None: return ir::abstract::AllocationClass::Allocation;
          case EncodingSpillage::Moderate: return ir::abstract::AllocationClass::ColdAllocation;
          case EncodingSpillage::Aggressive: return ir::abstract::AllocationClass::Invalid;
          }
          std::unreachable();
     }

     inline namespace instructionSetData
     {
          enum struct RegisterIndex : std::uint8_t
          {
               Rax,
               Rcx,
               Rdx,
               Rbx,
               Rsp,
               Rbp,
               Rsi,
               Rdi,
               R8,
               R9,
               R10,
               R11,
               R12,
               R13,
               R14,
               R15,
               Rip,
          };

          enum struct Width : std::uint8_t
          {
               W8 = 8,
               W16 = 16,
               W32 = 32,
               W64 = 64,
          };
          [[nodiscard]] constexpr auto operator<(const Width left, const Width right)
          {
               return std::to_underlying(left) < std::to_underlying(right);
          }
          [[nodiscard]] std::string ToString(Width width);
          [[nodiscard]] [[deprecated]] constexpr Width WidthFromSize(const std::size_t size)
          {
               switch (size)
               {
               case 1: return Width::W8;
               case 2: return Width::W16;
               case 4: return Width::W32;
               case 8: return Width::W64;
               default: throw TracedException(std::format("Unsupported register size for integer copy: {}", size));
               }
          }
          [[nodiscard]] constexpr Width MapWidth(const std::size_t size)
          {
               if (size < std::to_underlying(Width::W8)) return Width::W8;
               return static_cast<Width>(size);
          }
          struct RegisterOperand
          {
               RegisterIndex index{};
          };
          struct MemoryOperand
          {
               RegisterIndex relativeTo{};
               std::int32_t offset{};
          };
          struct IntegerOperand
          {
               std::uint64_t value{};
          };
          struct StackOperand
          {
               std::uint32_t offset{};
               bool isIncomingParameter{};
          };
          struct StringAddressOperand
          {
               std::uint32_t tableIndex{};
               std::uint32_t offset{};
          };
          using Operand =
               std::variant<RegisterOperand, MemoryOperand, IntegerOperand, StackOperand, StringAddressOperand>;

          // Width{} is the invalid/unset sentinel; instruction builders assign a valid width before encoding.
          // NOLINTBEGIN(bugprone-invalid-enum-default-initialization)
          struct AddInstruction
          {
               Width width{};
               Operand modifiedDestination{};
               Operand source{};
          };
          struct SubInstruction
          {
               Width width{};
               Operand modifiedDestination{};
               Operand source{};
          };
          struct ShiftInstruction
          {
               Width width{};
               Operand modifiedDestination{};
               Operand source{};
          };
          struct MovInstruction
          {
               Width width{};
               Operand destination{};
               Operand source{};
          };
          struct MovExtendInstruction
          {
               Width destinationWidth{};
               Width sourceWidth{};
               Operand destination{};
               Operand source{};
          };
          struct PushInstruction
          {
               RegisterOperand reg{};
          };
          struct PopInstruction
          {
               RegisterOperand reg{};
          };
          struct XchgInstruction
          {
               Width width{};
               Operand modifiedDestination{};
               Operand modifiedSource{};
          };
          struct BinaryOrInstruction
          {
               Width width{};
               Operand modifiedDestination{};
               Operand source{};
          };
          struct BinaryAndInstruction
          {
               Width width{};
               Operand modifiedDestination{};
               Operand source{};
          };
          struct LeaInstruction
          {
               Width width{};
               RegisterOperand destination{};
               Operand address{};
          };
          struct MulInstruction
          {
               Width width{};
               Operand source{};
          };
          struct DivInstruction
          {
               Width width{};
               Operand source{};
          };
          struct JmpInstruction
          {
               std::size_t labelId{};
          };
          struct LabelInstruction
          {
               std::size_t labelId{};
          };
          struct CmpInstruction
          {
               Width width{};
               Operand left{};
               Operand right{};
          };
          struct ConditionalInstruction
          {
               ir::abstract::ConditionCode condition;
               RegisterIndex destination;
               RegisterIndex source;
               Width width;
          };
          struct JccInstruction
          {
               ir::abstract::ConditionCode condition{};
               std::size_t labelId{};
          };
          [[nodiscard]] std::string ToString(ir::abstract::ConditionCode condition);
          struct BinaryXorInstruction
          {
               Width width{};
               Operand modifiedDestination{};
               Operand source{};
          };
          struct BitwiseNotInstruction
          {
               Width width{};
               Operand modifiedOperand{};
          };
          struct ArithmeticNegationInstruction
          {
               Width width{};
               Operand modifiedOperand{};
          };
          // NOLINTEND(bugprone-invalid-enum-default-initialization)
          struct CallInstruction
          {
               std::size_t indexToTable{};
               const ir::FunctionScope* scope{};
               RegisterIndex targetRegister{};
               bool isIndirect{};
          };
          struct FunctionAddressInstruction
          {
               RegisterOperand destination{};
               const ir::FunctionScope* scope{};
          };

          [[nodiscard]] std::string ToString(const Operand& operand);
          class PhysicalRegisterAllocator
          {
          public:
               struct Cell
               {
                    RegisterIndex reg;
                    std::optional<ir::abstract::VirtualRegister> owner;
               };
               PhysicalRegisterAllocator(void) = default;

               explicit PhysicalRegisterAllocator(const std::function<bool(RegisterIndex)>& isCalleeSaved)
               {
                    std::ranges::stable_partition(this->_pool,
                                                  [&isCalleeSaved](const RegisterIndex candidate)
                                                  {
                                                       return !isCalleeSaved(candidate);
                                                  });
               }

               [[nodiscard]] RegisterIndex Allocate(ir::abstract::VirtualRegister owner)
               {
                    runtime_assert(!this->_colourOf.contains(owner.index),
                                   "Virtual register already holds a physical colour");

                    while (true)
                    {
                         if (this->_preferred.has_value() && std::ranges::contains(_pool, *this->_preferred) &&
                             !this->_occupancy.contains(*this->_preferred) && !this->IsReserved(*this->_preferred))
                              return this->Claim(owner, *this->_preferred);

                         for (const auto candidate : _pool)
                         {
                              if (this->_occupancy.contains(candidate) || this->IsReserved(candidate)) continue;
                              return this->Claim(owner, candidate);
                         }

                         if (!this->_onExhausted || !this->_onExhausted())
                              throw TracedException("Out of physical registers and nothing could be evicted");
                    }
               }

               void SetReservedPredicate(std::function<bool(RegisterIndex)> predicate)
               {
                    this->_reserved = std::move(predicate);
               }

               [[nodiscard]] bool IsReserved(const RegisterIndex reg) const
               {
                    return this->_reserved && this->_reserved(reg);
               }

               void SetExhaustionHandler(std::function<bool(void)> handler)
               {
                    this->_onExhausted = std::move(handler);
               }

               void Prefer(const RegisterIndex reg) noexcept
               {
                    this->_preferred = reg;
               }

               void ClearPreference(void) noexcept
               {
                    this->_preferred = std::nullopt;
               }

               void Free(ir::abstract::VirtualRegister owner) noexcept
               {
                    const auto colourIterator = this->_colourOf.find(owner.index);
                    if (colourIterator == this->_colourOf.end()) return;

                    this->_occupancy.erase(colourIterator->second);
                    this->_colourOf.erase(colourIterator);
               }

               void Reassign(ir::abstract::VirtualRegister from, ir::abstract::VirtualRegister to)
               {
                    const auto colourIterator = this->_colourOf.find(from.index);
                    runtime_assert(colourIterator != this->_colourOf.end(),
                                   "Virtual register does not hold a physical colour");
                    runtime_assert(!this->_colourOf.contains(to.index),
                                   "Virtual register already holds a physical colour");

                    const auto colour = colourIterator->second;
                    this->_colourOf.erase(colourIterator);
                    this->_occupancy.insert_or_assign(colour, to);
                    this->_colourOf.emplace(to.index, colour);
               }

               [[nodiscard]] bool IsFree(RegisterIndex reg) const noexcept
               {
                    return !this->_occupancy.contains(reg);
               }

               [[nodiscard]] std::optional<RegisterIndex> ColourOf(ir::abstract::VirtualRegister owner) const noexcept
               {
                    const auto colourIterator = this->_colourOf.find(owner.index);
                    if (colourIterator == this->_colourOf.end()) return std::nullopt;
                    return colourIterator->second;
               }

               [[nodiscard]] std::vector<Cell> Snapshot(void) const
               {
                    std::vector<Cell> cells{};
                    cells.reserve(_pool.size());

                    for (const auto reg : _pool)
                    {
                         const auto occupancyIterator = this->_occupancy.find(reg);
                         cells.push_back(Cell{
                              .reg = reg,
                              .owner = occupancyIterator == this->_occupancy.end()
                                            ? std::nullopt
                                            : std::optional{occupancyIterator->second},
                         });
                    }

                    return cells;
               }

               [[nodiscard]] std::size_t FreeCount(void) const noexcept
               {
                    return static_cast<std::size_t>(std::ranges::count_if(this->_pool,
                                                                          [this](const RegisterIndex reg)
                                                                          {
                                                                               return !this->_occupancy.contains(reg) &&
                                                                                      !this->IsReserved(reg);
                                                                          }));
               }

          private:
               RegisterIndex Claim(ir::abstract::VirtualRegister owner, RegisterIndex candidate)
               {
                    this->_occupancy.emplace(candidate, owner);
                    this->_colourOf.emplace(owner.index, candidate);
                    return candidate;
               }

               std::array<RegisterIndex, 13> _pool{
                    RegisterIndex::Rax, RegisterIndex::Rcx, RegisterIndex::Rdx, RegisterIndex::Rbx, RegisterIndex::Rsi,
                    RegisterIndex::Rdi, RegisterIndex::R8,  RegisterIndex::R9,  RegisterIndex::R10, RegisterIndex::R11,
                    RegisterIndex::R12, RegisterIndex::R13, RegisterIndex::R14,
               };

               std::unordered_map<RegisterIndex, ir::abstract::VirtualRegister> _occupancy;
               std::unordered_map<std::size_t, RegisterIndex> _colourOf;
               std::optional<RegisterIndex> _preferred{};
               std::function<bool(void)> _onExhausted{};
               std::function<bool(RegisterIndex)> _reserved{};
          };
     } // namespace instructionSetData

     struct MaterialisationOutcome
     {
          std::vector<ir::abstract::Instruction> instructions;
          RegisterIndex assignedRegister{};
     };
     struct BasicBlock
     {
          std::size_t begin{};
          std::size_t end{};
          std::vector<std::size_t> successors{};
          std::unordered_set<std::size_t> use{};
          std::unordered_set<std::size_t> def{};
          std::unordered_set<std::size_t> liveIn{};
          std::unordered_set<std::size_t> liveOut{};
     };

     struct MemoryLocation
     {
          Operand base{};
          bool disposable{false};

          [[nodiscard]] Operand At(const std::int64_t offset) const
          {
               if (const auto* s = std::get_if<StackOperand>(&this->base))
                    return StackOperand{
                         .offset = static_cast<std::uint32_t>(static_cast<std::int64_t>(s->offset) + offset),
                    };
               if (const auto* m = std::get_if<MemoryOperand>(&this->base))
                    return MemoryOperand{
                         .relativeTo = m->relativeTo,
                         .offset = static_cast<std::int32_t>(m->offset + offset),
                    };
               if (const auto* str = std::get_if<StringAddressOperand>(&this->base))
                    return StringAddressOperand{
                         .tableIndex = str->tableIndex,
                         .offset = static_cast<std::uint32_t>(static_cast<std::int64_t>(str->offset) + offset),
                    };
               throw TracedException("Memory location must be a stack, memory or string address operand");
          }
     };

     struct X8664VirtualInstructionEncoder final : api::VirtualInstructionEncoder
     {
          struct BooleanEncoding
          {
               std::uint8_t falsity;
               std::uint8_t truth;
          };
          explicit X8664VirtualInstructionEncoder(api::Target& target,
                                                  const EncodingSpillage optimisation = EncodingSpillage::Aggressive,
                                                  const FramePointer framePointer = FramePointer::Keep,
                                                  BooleanEncoding encoding = {.falsity = 0, .truth = 1})
              : VirtualInstructionEncoder(ISA::x86_64, target), _boolean(encoding), _optimisation(optimisation),
                _framePointer(framePointer)
          {
          }

          [[nodiscard]] MemberLayoutInput BooleanLayout(void) const noexcept final
          {
               return {.size = 1, .alignment = 1};
          }
          [[nodiscard]] std::size_t BooleanValueWidth(void) const noexcept final
          {
               return 1;
          }
          void AppendBoolean(std::vector<char8_t>& bytes, bool value) const final
          {
               bytes.push_back(static_cast<char8_t>(value ? _boolean.truth : _boolean.falsity));
          }
          [[nodiscard]] PointerLayoutQuery PointerLayout(void) const final;
          [[nodiscard]] NullPointerAbi NullPointerRepresentation(void) const final;

          [[nodiscard]] std::vector<ir::abstract::Instruction> Encode(
               const std::vector<ir::abstract::VirtualInstruction>& input) final;
          [[nodiscard]] std::string Stringify(const ir::abstract::Instruction& instruction) const final;
          [[nodiscard]] std::vector<std::string_view> PredefinedMacroNames(void) const final;

          void Finalise(std::vector<ir::abstract::Instruction>& instructions) final;
          [[nodiscard]] std::vector<RoutineOptimisationPass> RoutineOptimisationPasses(
               const OptimisationFeatureSets& features) final;
          [[nodiscard]] std::vector<EncodedInstructionOptimisationPass> EncodedInstructionOptimisationPasses(
               const OptimisationFeatureSets& features) final;

          [[nodiscard]] std::size_t StackFrameSize(void) const noexcept
          {
               return this->_stackFrameSize;
          }
          void ApplyOptimisations(OptimisationFeatureSets optimisations) final
          {
               if (optimisations.IsEnabled(Optimisation::AggressiveEncoderOptimisations))
                    this->_optimisation = EncodingSpillage::Aggressive;
               else if (optimisations.IsEnabled(Optimisation::EncoderOptimisations))
                    this->_optimisation = EncodingSpillage::Moderate;
               else
                    this->_optimisation = EncodingSpillage::None;

               this->_framePointer =
                    optimisations.IsEnabled(Optimisation::OmitCallingFrame) ? FramePointer::Omit : FramePointer::Keep;
          }

     private:
          void RecordCalleeSavedWrite(std::uint32_t& written, const Operand& operand) const;
          [[nodiscard]] std::size_t BlockForLabel(const std::unordered_map<std::size_t, std::size_t>& labels,
                                                  std::size_t label) const;
          [[nodiscard]] std::size_t NextUse(ir::abstract::VirtualRegister reg) const;
          [[nodiscard]] std::vector<ir::abstract::Instruction> Evict(ir::abstract::VirtualRegister victim);
          void SetMaterialisedRegister(ir::abstract::VirtualRegister reg, RegisterIndex physical);
          [[nodiscard]] bool EvictOne(void);
          void CollectDependencies(ir::abstract::VirtualRegister reg, std::unordered_set<std::size_t>& required);
          [[nodiscard]] std::string DescribeRegisterState(void) const;

          std::vector<ir::abstract::Instruction> EncodeSingle(const ir::abstract::VirtualInstruction& /*instruction*/);
          [[nodiscard]] ir::abstract::VirtualRegisterMap& GetVRM(void) noexcept;

          std::vector<ecpps::ir::abstract::Instruction> EnsureMaterialisation(
               ir::abstract::VirtualRegister virtualRegister);

          void DereferenceAndMaybeFree(ir::abstract::VirtualRegister reg);
          [[nodiscard]] std::size_t ConsumeUse(ir::abstract::VirtualRegister reg);
          void Lock(ecpps::abi::encoders::x8664::RegisterIndex reg);
          void Unlock(ecpps::abi::encoders::x8664::RegisterIndex reg);
          [[nodiscard]] bool IsLocked(RegisterIndex reg) const noexcept;
          void ReleaseRegister(ir::abstract::VirtualRegister reg);
          void TransferRegister(ir::abstract::VirtualRegister from, ir::abstract::VirtualRegister to);

          void RecordStackDefinition(ir::abstract::VirtualRegister reg);
          void Redefine(ir::abstract::VirtualRegister reg, ir::abstract::State value);

          [[nodiscard]] StackOperand PassParameterViaStack(std::size_t stackIndex);
          [[nodiscard]] bool IsMutable(ir::abstract::VirtualRegister reg);
          [[nodiscard]] bool IsSpilled(ir::abstract::VirtualRegister reg);
          [[nodiscard]] StackOperand EnsureStackSlot(ir::abstract::VirtualRegister reg);
          [[nodiscard]] RegisterIndex PhysicalRegisterOf(ir::abstract::VirtualRegister reg);
          [[nodiscard]] std::optional<std::uint64_t> ImmediateOf(ir::abstract::VirtualRegister reg);
          [[nodiscard]] std::vector<ir::abstract::Instruction> ClearRegister(RegisterIndex reg,
                                                                             ir::abstract::VirtualRegister keep);

          [[nodiscard]] static ir::abstract::Instruction BuildMov(Width width, Operand destination, Operand source);
          [[nodiscard]] static ir::abstract::Instruction BuildAdd(Width width, Operand modifiedDestination,
                                                                  Operand source);
          [[nodiscard]] static ir::abstract::Instruction BuildSub(Width width, Operand modifiedDestination,
                                                                  Operand source);
          [[nodiscard]] static ir::abstract::Instruction BuildPush(RegisterOperand reg);
          [[nodiscard]] static ir::abstract::Instruction BuildPop(RegisterOperand reg);
          [[nodiscard]] static ir::abstract::Instruction BuildLeftShift(Width width, Operand modifiedDestination,
                                                                        Operand source);
          [[nodiscard]] static ir::abstract::Instruction BuildRightShift(Width width, Operand modifiedDestination,
                                                                         Operand source);
          [[nodiscard]] static ir::abstract::Instruction BuildXchg(Width width, RegisterOperand modifiedDestination,
                                                                   RegisterOperand source);
          [[nodiscard]] static ir::abstract::Instruction BuildBinaryOr(Width width, Operand modifiedDestination,
                                                                       Operand source);
          [[nodiscard]] static ir::abstract::Instruction BuildBinaryAnd(Width width, Operand modifiedDestination,
                                                                        Operand source);
          [[nodiscard]] static ir::abstract::Instruction BuildBinaryXor(Width width, Operand modifiedDestination,
                                                                        Operand source);
          [[nodiscard]] static ir::abstract::Instruction BuildBitwiseNot(Width width, Operand modifiedOperand);
          [[nodiscard]] static ir::abstract::Instruction BuildArithmeticNegatation(Width width,
                                                                                   Operand modifiedOperand);
          [[nodiscard]] static ir::abstract::Instruction BuildMovsx(Width destinationWidth, Width sourceWidth,
                                                                    Operand destination, Operand source);
          [[nodiscard]] static ir::abstract::Instruction BuildMovzx(Width destinationWidth, Width sourceWidth,
                                                                    Operand destination, Operand source);
          [[nodiscard]] ir::abstract::Instruction BuildCall(std::size_t functionIndex);
          [[nodiscard]] ir::abstract::Instruction BuildCallIndirect(std::size_t functionIndex,
                                                                    RegisterIndex targetRegister);
          [[nodiscard]] ir::abstract::Instruction BuildFunctionAddress(RegisterIndex destination,
                                                                       std::size_t functionIndex);
          [[nodiscard]] ir::abstract::Instruction BuildMul(Width width, Operand source);
          [[nodiscard]] ir::abstract::Instruction BuildDiv(Width width, Operand source);
          [[nodiscard]] static ir::abstract::Instruction BuildLea(Width width, RegisterOperand destination,
                                                                  Operand address);
          [[nodiscard]] static bool IsTerminator(ir::abstract::VirtualInstructionType type) noexcept;
          void BuildControlFlowGraph(const std::vector<ir::abstract::VirtualInstruction>& input);
          void ComputeLiveness(const std::vector<ir::abstract::VirtualInstruction>& input);
          void BeginBlock(const std::vector<ir::abstract::VirtualInstruction>& input, const BasicBlock& block);
          [[nodiscard]] std::vector<ir::abstract::Instruction> FlushLiveOut(const BasicBlock& block);
          [[nodiscard]] bool IsRematerialisable(ir::abstract::VirtualRegister reg);

          [[nodiscard]] static ir::abstract::Instruction BuildJmp(std::size_t labelId);
          [[nodiscard]] static ir::abstract::Instruction BuildLabel(std::size_t labelId);
          [[nodiscard]] static ir::abstract::Instruction BuildCmp(Width width, Operand left, Operand right);
          [[nodiscard]] static ir::abstract::Instruction BuildJcc(ir::abstract::ConditionCode condition,
                                                                  std::size_t labelId);

          BooleanEncoding _boolean;

          template <ir::abstract::VirtualInstructionType TType>
          std::vector<ir::abstract::Instruction> EncoderImplementation(
               const std::vector<ir::abstract::VirtualRegister>& registerArray);

          template <ir::abstract::VirtualInstructionType TType>
          MaterialisationOutcome MaterialisationImplementation(ir::abstract::VirtualRegister owner,
                                                               std::span<const std::byte> data);

          [[nodiscard]] bool OmitsFramePointer(void) const noexcept
          {
               return this->_framePointer == FramePointer::Omit;
          }
          [[nodiscard]] std::vector<ir::abstract::Instruction> PrepareForCall(void);
          void EmitIndirectCall(std::vector<ir::abstract::Instruction>& built, std::size_t functionIndex,
                                ir::abstract::VirtualRegister target);
          void ReleaseArgumentRegisters(void);

          [[nodiscard]] bool IsClobberable(const RegisterIndex reg)
          {
               if (this->_registerAllocator.IsFree(reg)) return true;
               for (const auto& cell : this->_registerAllocator.Snapshot())
                    if (cell.reg == reg && cell.owner.has_value())
                         return this->_remainingUses[cell.owner->index] == 0; // dead: nobody will read it again
               return false;
          }

          [[nodiscard]] Operand ResolveStackOperand(const Operand& operand) const;
          void ResolveStackOperands(std::vector<ir::abstract::Instruction>& instructions) const;

          [[nodiscard]] std::vector<RegisterIndex> CollectCalleeSavedWrites(
               const std::vector<ir::abstract::Instruction>& instructions) const;
          [[nodiscard]] std::size_t SavedRegistersSize(void) const noexcept
          {
               return this->_savedRegisters.size() * sizeof(std::uint64_t);
          }

          [[nodiscard]] std::size_t StackParameterSlot(std::size_t parameterIndex,
                                                       std::size_t numberOfParameters) const;

          void InsertPrologue(std::vector<ir::abstract::Instruction>& instructions);
          void InsertEpilogue(std::vector<ir::abstract::Instruction>& instructions);

          [[nodiscard]] bool IsLargeObject(ir::abstract::VirtualRegister reg);
          void EmitMemoryCopy(std::vector<ir::abstract::Instruction>& out, const MemoryLocation& destination,
                              const MemoryLocation& source, std::size_t size);
          void EmitMemoryZero(std::vector<ir::abstract::Instruction>& out, const MemoryLocation& destination,
                              std::size_t size);
          void EmitMemoryBlock(std::vector<ir::abstract::Instruction>& out, const MemoryLocation& destination,
                               const MemoryLocation* source, std::size_t size);

          EncodingSpillage _optimisation;
          FramePointer _framePointer;
          PhysicalRegisterAllocator _registerAllocator{};
          std::unordered_map<std::size_t, std::uint32_t> _stackSlots{};
          std::unordered_map<std::size_t, std::size_t> _remainingUses{};
          std::size_t _localsSize{};
          std::size_t _outgoingReserve{};
          std::size_t _stackFrameSize{};
          std::unordered_set<std::size_t> _evicted{};
          std::unordered_set<std::size_t> _addressTaken{};
          std::unordered_map<std::size_t, std::vector<std::size_t>> _useSites{};
          std::vector<ir::abstract::Instruction> _pendingSpills{};
          std::unordered_set<std::size_t> _evictable{};
          std::vector<RegisterIndex> _savedRegisters{};
          std::unordered_set<RegisterIndex> _lockedRegisters;
          std::vector<BasicBlock> _blocks{};
          bool _hasControlFlow{};
     };
} // namespace ecpps::abi::encoders::x8664
