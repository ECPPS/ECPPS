#include "Optimiser/passes/deadCode.h"
#include <algorithm>
#include <cstddef>
#include <iterator>
#include <ranges>
#include <type_traits>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>
#include "CodeGeneration/AbstractNodes.h"
#include "Execution/Operations.h"
#include "Execution/Procedural.h"

namespace
{
     template <typename... TOperations> struct OperationSet
     {
     };

     using PureOperations =
          OperationSet<ecpps::ir::SSACompareNode, ecpps::ir::SSAAddNode, ecpps::ir::SSASubNode, ecpps::ir::SSAMulNode,
                       ecpps::ir::SSADivNode, ecpps::ir::SSAModNode, ecpps::ir::SSALeftShiftNode,
                       ecpps::ir::SSARightShiftNode, ecpps::ir::SSABinOrNode, ecpps::ir::SSABinAndNode,
                       ecpps::ir::SSABinXorNode, ecpps::ir::SSABitwiseNotNode, ecpps::ir::SSAArithmeticNegationNode,
                       ecpps::ir::SSAImmNode, ecpps::ir::SSAConvertNode, ecpps::ir::SSAPointerConvertNode,
                       ecpps::ir::SSAPointerConvertFromDecayNode, ecpps::ir::SSAAddressOfNode>;

     using ecpps::ir::abstract::VirtualInstruction;
     using ecpps::ir::abstract::VirtualInstructionType;
     using ecpps::ir::abstract::VirtualRegister;

     [[nodiscard]] bool IsPureVirtualProducer(const VirtualInstructionType type) noexcept
     {
          using enum VirtualInstructionType;
          switch (type)
          {
          case Copy:
          case CopyTrue:
          case CopyFalse:
          case CompareValue:
          case Select:
          case CopyInteger:
          case Add:
          case Sub:
          case LeftShift:
          case RightShift:
          case BinaryOr:
          case BinaryAnd:
          case BinaryXor:
          case BitwiseNot:
          case ArithmeticNegate:
          case Multiplication:
          case Reinterpret:
          case ZeroExtension:
          case SignExtension:
          case SignExtendAndReinterpret:
          case ZeroExtendAndReinterpret:
          case Truncate:
          case CopyParameter:
          case AddressOf:
          case LoadStringAddress: return true;
          default: return false;
          }
     }

     [[nodiscard]] bool IsImmutable(const VirtualRegister reg, const ecpps::ir::abstract::VirtualRegisterMap& registers)
     {
          return registers.GetAllocationClass(reg) < ecpps::ir::abstract::AllocationClass::Allocation;
     }

     [[nodiscard]] bool IsElidableAccess(const ecpps::ir::MemoryAccess& access) noexcept
     {
          return !access.isVolatile && !access.atomicOrdering && !access.isAggregate && access.addressSpace == 0;
     }

     [[nodiscard]] std::unordered_map<std::size_t, std::size_t> CountVirtualUses(
          const std::vector<VirtualInstruction>& instructions)
     {
          std::unordered_map<std::size_t, std::size_t> useCounts{};
          for (const auto& instruction : instructions)
               ecpps::ir::abstract::ForEachSourceOperand(instruction,
                                                         [&useCounts](const VirtualRegister& source)
                                                         {
                                                              useCounts[source.index]++;
                                                         });
          return useCounts;
     }

     struct VirtualBlock
     {
          std::size_t begin{};
          std::size_t end{};
          std::vector<std::size_t> successors{};
          bool hasUnknownSuccessor{};
     };

     void AddLabelSuccessor(VirtualBlock& block, const std::unordered_map<std::size_t, std::size_t>& labels,
                            const std::size_t label)
     {
          const auto found = labels.find(label);
          if (found == labels.end()) block.hasUnknownSuccessor = true;
          else
               block.successors.push_back(found->second);
     }

     [[nodiscard]] bool CanRemoveInstruction(const VirtualInstruction& instruction,
                                             const std::unordered_map<std::size_t, std::size_t>& definitionCounts,
                                             const ecpps::ir::abstract::VirtualRegisterMap& registers)
     {
          const auto destination = DestinationOperandIndex(instruction);
          if (!destination) return false;
          const VirtualRegister result = instruction.operands[*destination];
          if (instruction.memoryEffect.has_value())
          {
               if (!IsElidableAccess(instruction.memoryEffect->access) || instruction.memoryEffect->isWrite)
                    return false;
               return definitionCounts.at(result.index) == 1 &&
                      (instruction.type == VirtualInstructionType::Copy ||
                       instruction.type == VirtualInstructionType::Indirection);
          }
          return IsPureVirtualProducer(instruction.type) && definitionCounts.at(result.index) == 1 &&
                 IsImmutable(result, registers);
     }

     [[nodiscard]] std::vector<VirtualBlock> BuildVirtualBlocks(const std::vector<VirtualInstruction>& instructions)
     {
          using Type = VirtualInstructionType;
          if (instructions.empty()) return {};

          std::vector<bool> leader(instructions.size() + 1);
          leader[0] = true;
          std::ranges::for_each(std::views::iota(0uz, instructions.size()),
                                [&](const std::size_t index)
                                {
                                     const auto type = instructions[index].type;
                                     if (type == Type::Label) leader[index] = true;
                                     if (type == Type::Return || type == Type::ReturnAggregate ||
                                         type == Type::UnconditionalJump || type == Type::CompareAndJump ||
                                         type == Type::Unreachable)
                                          leader[index + 1] = true;
                                });

          std::vector<std::size_t> starts{};
          std::ranges::copy(std::views::iota(0uz, instructions.size()) | std::views::filter(
                                                                              [&leader](const std::size_t index)
                                                                              {
                                                                                   return leader[index];
                                                                              }),
                            std::back_inserter(starts));
          starts.push_back(instructions.size());

          std::vector<VirtualBlock> blocks{};
          std::ranges::for_each(std::views::iota(0uz, starts.size() - 1),
                                [&](const std::size_t index)
                                {
                                     blocks.push_back({.begin = starts[index], .end = starts[index + 1]});
                                });

          std::unordered_map<std::size_t, std::size_t> labels{};
          std::ranges::for_each(std::views::iota(0uz, blocks.size()),
                                [&](const std::size_t block)
                                {
                                     const auto& first = instructions[blocks[block].begin];
                                     if (first.type == Type::Label && !first.operands.empty())
                                          labels.insert_or_assign(first.operands[0].index, block);
                                });

          std::ranges::for_each(std::views::iota(0uz, blocks.size()),
                                [&](const std::size_t blockIndex)
                                {
                                     auto& block = blocks[blockIndex];
                                     const auto& last = instructions[block.end - 1];
                                     const bool hasNext = blockIndex + 1 < blocks.size();
                                     switch (last.type)
                                     {
                                     case Type::Return:
                                     case Type::ReturnAggregate:
                                     case Type::Unreachable: break;
                                     case Type::UnconditionalJump:
                                          if (last.operands.empty()) block.hasUnknownSuccessor = true;
                                          else
                                               AddLabelSuccessor(block, labels, last.operands[0].index);
                                          break;
                                     case Type::CompareAndJump:
                                          if (last.operands.size() < 4) block.hasUnknownSuccessor = true;
                                          else
                                               AddLabelSuccessor(block, labels, last.operands[3].index);
                                          if (hasNext) block.successors.push_back(blockIndex + 1);
                                          break;
                                     default:
                                          if (hasNext) block.successors.push_back(blockIndex + 1);
                                          break;
                                     }
                                });
          return blocks;
     }

     using LiveLocations = std::unordered_set<std::size_t>;

     [[nodiscard]] bool IsDirectStore(const VirtualInstruction& instruction) noexcept
     {
          using Type = VirtualInstructionType;
          return instruction.memoryEffect.has_value() && instruction.memoryEffect->isWrite &&
                 (instruction.type == Type::Copy || instruction.type == Type::CopyInteger ||
                  instruction.type == Type::CopyTrue || instruction.type == Type::CopyFalse) &&
                 !instruction.operands.empty();
     }

     [[nodiscard]] bool IsDirectLoad(const VirtualInstruction& instruction) noexcept
     {
          return instruction.memoryEffect.has_value() && !instruction.memoryEffect->isWrite &&
                 instruction.type == VirtualInstructionType::Copy && instruction.operands.size() >= 2;
     }

     void MakeAllLive(LiveLocations& live, const std::vector<std::size_t>& locations)
     {
          live.insert(locations.begin(), locations.end());
     }

     void TransferDeadStoreInstruction(const std::vector<VirtualInstruction>& instructions, const std::size_t index,
                                       const std::vector<std::size_t>& locations, const std::vector<bool>& fullStores,
                                       const std::unordered_set<std::size_t>& trackedLocations, LiveLocations& live)
     {
          const auto& instruction = instructions[index];
          if (IsDirectStore(instruction))
          {
               const auto location = instruction.operands[0].index;
               if (fullStores[index] && IsElidableAccess(instruction.memoryEffect->access))
               {
                    live.erase(location);
                    return;
               }
               MakeAllLive(live, locations);
               return;
          }

          if (IsDirectLoad(instruction))
          {
               const auto location = instruction.operands[1].index;
               if (trackedLocations.contains(location) && IsElidableAccess(instruction.memoryEffect->access))
                    live.insert(location);
               else
                    MakeAllLive(live, locations);
               return;
          }

          const auto type = instruction.type;
          const bool unknownMemoryOperation =
               type == VirtualInstructionType::Indirection || type == VirtualInstructionType::IndirectStore ||
               type == VirtualInstructionType::ZeroMemory || type == VirtualInstructionType::CopyFromData ||
               type == VirtualInstructionType::Call || type == VirtualInstructionType::CallWithResult ||
               type == VirtualInstructionType::CallWithAggregateResult;
          if (instruction.memoryEffect.has_value() || unknownMemoryOperation) MakeAllLive(live, locations);
     }

     void TransferDeadStoreBlock(const std::vector<VirtualInstruction>& instructions, const VirtualBlock& block,
                                 const std::vector<std::size_t>& locations, const std::vector<bool>& fullStores,
                                 const std::unordered_set<std::size_t>& trackedLocations, LiveLocations& live)
     {
          std::ranges::for_each(std::views::iota(block.begin, block.end) | std::views::reverse,
                                [&](const std::size_t index)
                                {
                                     TransferDeadStoreInstruction(instructions, index, locations, fullStores,
                                                                  trackedLocations, live);
                                });
     }

     [[nodiscard]] bool EliminateDeadStores(std::vector<VirtualInstruction>& instructions,
                                            const ecpps::ir::abstract::VirtualRegisterMap& registers)
     {
          using namespace ecpps::ir::abstract;
          if (instructions.empty()) return false;

          std::unordered_set<std::size_t> escaped{};
          std::ranges::for_each(instructions,
                                [&](const VirtualInstruction& instruction)
                                {
                                     if (IsDirectLoad(instruction)) return;
                                     ForEachSourceOperand(instruction,
                                                          [&](const VirtualRegister reg)
                                                          {
                                                               escaped.insert(reg.index);
                                                          });
                                });

          std::vector<bool> fullStores(instructions.size());
          std::unordered_set<std::size_t> trackedLocations{};
          std::ranges::for_each(
               std::views::iota(0uz, instructions.size()),
               [&](const std::size_t index)
               {
                    const auto& instruction = instructions[index];
                    if (!IsDirectStore(instruction) || !IsElidableAccess(instruction.memoryEffect->access)) return;

                    const auto location = instruction.operands[0];
                    if (registers.GetAllocationClass(location) < AllocationClass::Allocation ||
                        registers.GetAllocationClass(location) == AllocationClass::Invalid ||
                        escaped.contains(location.index))
                         return;

                    const auto objectSize = registers.GetSize(location);
                    if (objectSize == 0 || objectSize != (registers.GetWidth(location) + 7) / 8) return;
                    if (instruction.type == VirtualInstructionType::Copy &&
                        (instruction.operands.size() < 2 || registers.GetSize(instruction.operands[1]) != objectSize))
                         return;
                    fullStores[index] = true;
                    trackedLocations.insert(location.index);
               });
          if (trackedLocations.empty()) return false;

          std::vector<std::size_t> locations{};
          locations.reserve(trackedLocations.size());
          std::ranges::copy(trackedLocations, std::back_inserter(locations));

          const auto blocks = BuildVirtualBlocks(instructions);
          std::vector<LiveLocations> liveIn(blocks.size());
          std::vector<LiveLocations> liveOut(blocks.size());
          bool changed = true;
          std::ranges::for_each(std::views::iota(0uz) | std::views::take_while(
                                                             [&](const std::size_t)
                                                             {
                                                                  return changed;
                                                             }),
                                [&](const std::size_t)
                                {
                                     changed = false;
                                     std::ranges::for_each(
                                          std::views::iota(0uz, blocks.size()) | std::views::reverse,
                                          [&](const std::size_t blockIndex)
                                          {
                                               LiveLocations out{};
                                               if (blocks[blockIndex].hasUnknownSuccessor) MakeAllLive(out, locations);
                                               std::ranges::for_each(blocks[blockIndex].successors,
                                                                     [&](const std::size_t successor)
                                                                     {
                                                                          out.insert(liveIn[successor].begin(),
                                                                                     liveIn[successor].end());
                                                                     });

                                               auto in = out;
                                               TransferDeadStoreBlock(instructions, blocks[blockIndex], locations,
                                                                      fullStores, trackedLocations, in);
                                               if (out != liveOut[blockIndex] || in != liveIn[blockIndex])
                                               {
                                                    liveOut[blockIndex] = std::move(out);
                                                    liveIn[blockIndex] = std::move(in);
                                                    changed = true;
                                               }
                                          });
                                });

          std::vector<bool> removed(instructions.size());
          bool anyRemoved{};
          std::ranges::for_each(
               std::views::iota(0uz, blocks.size()),
               [&](const std::size_t blockIndex)
               {
                    auto live = liveOut[blockIndex];
                    if (blocks[blockIndex].hasUnknownSuccessor) MakeAllLive(live, locations);
                    std::ranges::for_each(
                         std::views::iota(blocks[blockIndex].begin, blocks[blockIndex].end) | std::views::reverse,
                         [&](const std::size_t index)
                         {
                              const auto& instruction = instructions[index];
                              if (IsDirectStore(instruction))
                              {
                                   const auto location = instruction.operands[0].index;
                                   if (fullStores[index] && IsElidableAccess(instruction.memoryEffect->access))
                                   {
                                        if (!live.contains(location))
                                        {
                                             removed[index] = true;
                                             anyRemoved = true;
                                        }
                                        live.erase(location);
                                        return;
                                   }
                              }
                              TransferDeadStoreInstruction(instructions, index, locations, fullStores, trackedLocations,
                                                           live);
                         });
               });

          if (!anyRemoved) return false;
          std::vector<VirtualInstruction> live{};
          live.reserve(instructions.size());
          std::ranges::for_each(std::views::iota(0uz, instructions.size()) | std::views::filter(
                                                                                  [&removed](const std::size_t index)
                                                                                  {
                                                                                       return !removed[index];
                                                                                  }),
                                [&instructions, &live](const std::size_t index)
                                {
                                     live.push_back(std::move(instructions[index]));
                                });
          instructions = std::move(live);
          return true;
     }

     [[nodiscard]] bool IsUnused(const ecpps::ir::SingleAssignRegisterNode& result) noexcept
     {
          return result.UseCount() == 0;
     }

     [[nodiscard]] bool IsRemovableRead(const ecpps::ir::SingleAssignRegisterNode& result,
                                        const ecpps::ir::MemoryAccess& access) noexcept
     {
          return IsUnused(result) && !access.isVolatile && !access.atomicOrdering && access.addressSpace == 0;
     }

     template <typename... TOperations>
     [[nodiscard]] bool HasUnusedResult(const ecpps::ir::NodeBase& node,
                                        [[maybe_unused]] OperationSet<TOperations...> operationSet) noexcept
     {
          return (
               [&]
               {
                    const auto* operation = dynamic_cast<const TOperations*>(&node);
                    return operation != nullptr && IsUnused(operation->Result());
               }() ||
               ...);
     }

     [[nodiscard]] bool IsRemovable(const ecpps::ir::NodeBase& node) noexcept
     {
          using namespace ecpps::ir;

          if (const auto* allocation = dynamic_cast<const AllocationNode*>(&node)) return IsUnused(allocation->Node());
          if (const auto* parameter = dynamic_cast<const ParameterNode*>(&node)) return IsUnused(*parameter->Result());
          if (const auto* load = dynamic_cast<const SSALoadNode*>(&node))
               return IsRemovableRead(load->Result(), load->Access());
          if (const auto* deref = dynamic_cast<const SSADerefNode*>(&node))
               return IsRemovableRead(deref->Result(), deref->Access());

          return HasUnusedResult(node, PureOperations{});
     }

     template <typename TOperation> bool UnuseIfPresent(const ecpps::ir::NodeBase& node) noexcept
     {
          if (const auto* operation = dynamic_cast<const TOperation*>(&node))
          {
               if constexpr (requires {
                                  operation->Left().Unuse();
                                  operation->Right().Unuse();
                             })
               {
                    operation->Left().Unuse();
                    operation->Right().Unuse();
               }
               else if constexpr (requires { operation->Src().Unuse(); })
                    operation->Src().Unuse();
               else if constexpr (requires { operation->Operand().Unuse(); })
                    operation->Operand().Unuse();
               else if constexpr (requires { operation->DecayNode(); })
               {
                    const auto* decay = dynamic_cast<const ecpps::ir::LoadArrayDecayNode*>(&operation->DecayNode());
                    if (decay != nullptr && decay->GetAllocReg() != nullptr) decay->GetAllocReg()->Unuse();
               }
               else
                    static_assert(std::is_same_v<TOperation, ecpps::ir::SSAImmNode>,
                                  "Add operand unuse handling for this pure operation");
               return true;
          }
          return false;
     }

     template <typename... TOperations>
     bool UnusePureOperands(const ecpps::ir::NodeBase& node,
                            [[maybe_unused]] OperationSet<TOperations...> operationSet) noexcept
     {
          return (UnuseIfPresent<TOperations>(node) || ...);
     }

     void UnuseOperands(const ecpps::ir::NodeBase& node) noexcept
     {
          using namespace ecpps::ir;

          if (UnusePureOperands(node, PureOperations{})) return;
          if (const auto* load = dynamic_cast<const SSALoadNode*>(&node)) load->Address().Unuse();
          else if (const auto* deref = dynamic_cast<const SSADerefNode*>(&node))
               deref->Ptr().Unuse();
     }
} // namespace

ecpps::optimisations::PassInput ecpps::optimisations::DeadCodePass::Execute(PassInput input) const
{
     for (auto& node : input)
     {
          auto* procedure = dynamic_cast<ir::ProcedureNode*>(node.get());
          if (procedure == nullptr) continue;

          auto& body = procedure->MutableBody();
          bool removed = true;
          while (removed)
          {
               removed = false;
               for (std::size_t index = body.size(); index > 0; --index)
               {
                    auto iterator = body.begin() + static_cast<std::ptrdiff_t>(index - 1);
                    if (*iterator == nullptr || !IsRemovable(**iterator))
                    {
                         if (auto* call = dynamic_cast<ir::SSACallNode*>(iterator->get());
                             call != nullptr && call->HasResult() && IsUnused(call->Result()))
                              call->DiscardResult();
                         continue;
                    }

                    UnuseOperands(**iterator);
                    body.erase(iterator);
                    removed = true;
               }
          }
     }
     return input;
}

void ecpps::optimisations::OptimiseVirtualInstructions(std::vector<ir::abstract::VirtualInstruction>& instructions,
                                                       const ir::abstract::VirtualRegisterMap& registers,
                                                       const bool removeRedundantMoves, const bool eliminateDeadCode)
{
     using namespace ir::abstract;
     if (!removeRedundantMoves && !eliminateDeadCode) return;

     if (eliminateDeadCode) static_cast<void>(EliminateDeadStores(instructions, registers));

     if (removeRedundantMoves)
     {
          std::unordered_map<std::size_t, std::size_t> definitionCounts{};
          for (const auto& instruction : instructions)
               if (const auto destination = DestinationOperandIndex(instruction))
                    definitionCounts[instruction.operands[*destination].index]++;

          std::unordered_map<std::size_t, VirtualRegister> replacements{};
          std::vector<bool> redundant(instructions.size());
          for (std::size_t index = 0; index < instructions.size(); index++)
          {
               auto& instruction = instructions[index];
               ForEachSourceOperand(instruction,
                                    [&replacements](VirtualRegister& source)
                                    {
                                         if (const auto replacement = replacements.find(source.index);
                                             replacement != replacements.end())
                                              source = replacement->second;
                                    });

               if ((instruction.type != VirtualInstructionType::Copy &&
                    instruction.type != VirtualInstructionType::Reinterpret) ||
                   instruction.memoryEffect.has_value() || instruction.operands.size() < 2 ||
                   definitionCounts[instruction.operands[0].index] != 1)
                    continue;

               const auto destination = instruction.operands[0];
               const auto source = instruction.operands[1];
               if (!IsImmutable(destination, registers) || !IsImmutable(source, registers) ||
                   registers.GetWidth(destination) != registers.GetWidth(source))
                    continue;

               if (destination != source) replacements[destination.index] = source;
               redundant[index] = true;
          }

          std::vector<VirtualInstruction> folded{};
          folded.reserve(instructions.size());
          for (std::size_t index = 0; index < instructions.size(); index++)
               if (!redundant[index]) folded.push_back(std::move(instructions[index]));
          instructions = std::move(folded);
     }

     if (!eliminateDeadCode) return;

     auto useCounts = CountVirtualUses(instructions);
     std::unordered_map<std::size_t, std::size_t> definitionCounts{};
     std::unordered_map<std::size_t, std::vector<std::size_t>> definitionIndices{};
     for (std::size_t index = 0; index < instructions.size(); index++)
          if (const auto destination = DestinationOperandIndex(instructions[index]))
          {
               const auto registerIndex = instructions[index].operands[*destination].index;
               definitionCounts[registerIndex]++;
               definitionIndices[registerIndex].push_back(index);
          }

     std::vector<std::size_t> worklist{};
     std::vector<bool> queued(instructions.size());
     std::vector<bool> removed(instructions.size());
     for (std::size_t index = 0; index < instructions.size(); index++)
          if (CanRemoveInstruction(instructions[index], definitionCounts, registers))
          {
               const auto destination = DestinationOperandIndex(instructions[index]);
               if (!destination.has_value()) continue;
               if (useCounts[instructions[index].operands[*destination].index] != 0) continue;
               worklist.push_back(index);
               queued[index] = true;
          }

     bool anyRemoved{};
     while (!worklist.empty())
     {
          const auto index = worklist.back();
          worklist.pop_back();
          if (removed[index] || !CanRemoveInstruction(instructions[index], definitionCounts, registers)) continue;

          const auto destination = DestinationOperandIndex(instructions[index]);
          if (!destination || useCounts[instructions[index].operands[*destination].index] != 0) continue;
          removed[index] = true;
          anyRemoved = true;

          ForEachSourceOperand(instructions[index],
                               [&](const VirtualRegister& source)
                               {
                                    auto& count = useCounts[source.index];
                                    if (count == 0) return;
                                    if (--count != 0) return;
                                    const auto definitions = definitionIndices.find(source.index);
                                    if (definitions == definitionIndices.end()) return;
                                    for (const auto definition : definitions->second)
                                         if (!queued[definition] && CanRemoveInstruction(instructions[definition],
                                                                                         definitionCounts, registers))
                                         {
                                              worklist.push_back(definition);
                                              queued[definition] = true;
                                         }
                               });
     }

     if (anyRemoved)
     {
          std::vector<VirtualInstruction> live{};
          live.reserve(instructions.size());
          for (std::size_t index = 0; index < instructions.size(); index++)
               if (!removed[index]) live.push_back(std::move(instructions[index]));
          instructions = std::move(live);
          static_cast<void>(EliminateDeadStores(instructions, registers));
     }

     useCounts = CountVirtualUses(instructions);
     for (auto& instruction : instructions)
          if (instruction.type == VirtualInstructionType::CallWithResult && instruction.operands.size() == 2 &&
              useCounts[instruction.operands[0].index] == 0)
          {
               instruction.operands.erase(instruction.operands.begin());
               instruction.type = VirtualInstructionType::Call;
          }
}
