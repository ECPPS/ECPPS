#include "PostEncoding.h"
#include <algorithm>
#include <concepts>
#include <functional>
#include <iterator>
#include <ranges>
#include <set>
#include "encoder.h"

template <typename TPredicate>
concept InstructionIndexPredicate = std::predicate<TPredicate, std::size_t>;

void ecpps::abi::encoders::x8664::detail::AddSuccessor(ecpps::abi::encoders::x8664::detail::EncodedBlock& block,
                                                       const std::unordered_map<std::size_t, std::size_t>& labels,
                                                       const std::size_t label)
{
     const auto found = labels.find(label);
     if (found == labels.end()) block.hasUnknownSuccessor = true;
     else
          block.successors.push_back(found->second);
}

std::optional<std::size_t> ecpps::abi::encoders::x8664::detail::LabelOf(
     const ecpps::ir::abstract::Instruction& instruction)
{
     if (instruction.opcode != ecpps::abi::encoders::x8664::X8664InstructionName::Label ||
         instruction.description.size() != sizeof(ecpps::abi::encoders::x8664::LabelInstruction))
          return std::nullopt;
     return std::launder(
                 reinterpret_cast<const ecpps::abi::encoders::x8664::LabelInstruction*>(instruction.description.data()))
          ->labelId;
}

bool ecpps::abi::encoders::x8664::detail::IsTerminator(const ecpps::ir::abstract::Instruction& instruction) noexcept
{
     return instruction.opcode == ecpps::abi::encoders::x8664::X8664InstructionName::Jmp ||
            instruction.opcode == ecpps::abi::encoders::x8664::X8664InstructionName::Ret ||
            instruction.opcode == ecpps::abi::encoders::x8664::X8664InstructionName::UD2;
}

std::vector<ecpps::abi::encoders::x8664::detail::EncodedBlock> ecpps::abi::encoders::x8664::detail::BuildEncodedBlocks(
     const std::vector<ecpps::ir::abstract::Instruction>& instructions)
{
     if (instructions.empty()) return {};
     std::vector<bool> leaders(instructions.size() + 1);
     leaders[0] = true;
     std::ranges::for_each(std::views::iota(0uz, instructions.size()),
                           [&instructions, &leaders](const std::size_t index)
                           {
                                if (LabelOf(instructions[index])) leaders[index] = true;
                                if (IsTerminator(instructions[index]) ||
                                    instructions[index].opcode ==
                                         ecpps::abi::encoders::x8664::X8664InstructionName::Jcc)
                                     leaders[index + 1] = true;
                           });
     std::vector<std::size_t> starts{};
     std::ranges::copy(std::views::iota(0uz, instructions.size()) | std::views::filter(
                                                                         [&leaders](const std::size_t index)
                                                                         {
                                                                              return leaders[index];
                                                                         }),
                       std::back_inserter(starts));
     starts.push_back(instructions.size());

     std::vector<EncodedBlock> blocks{};
     std::ranges::for_each(std::views::iota(0uz, starts.size() - 1),
                           [&blocks, &starts](const std::size_t index)
                           {
                                blocks.push_back({.begin = starts[index], .end = starts[index + 1]});
                           });
     std::unordered_map<std::size_t, std::size_t> labels{};
     std::ranges::for_each(std::views::iota(0uz, blocks.size()),
                           [&instructions, &blocks, &labels](const std::size_t index)
                           {
                                if (const auto label = LabelOf(instructions[blocks[index].begin]))
                                     labels.insert_or_assign(*label, index);
                           });
     std::ranges::for_each(
          std::views::iota(0uz, blocks.size()),
          [&instructions, &blocks, &labels](const std::size_t index)
          {
               auto& block = blocks[index];
               const auto& last = instructions[block.end - 1];
               const bool hasNext = index + 1 < blocks.size();
               if (last.opcode == ecpps::abi::encoders::x8664::X8664InstructionName::Jmp &&
                   last.description.size() == sizeof(ecpps::abi::encoders::x8664::JmpInstruction))
               {
                    const auto* jump = std::launder(
                         reinterpret_cast<const ecpps::abi::encoders::x8664::JmpInstruction*>(last.description.data()));
                    AddSuccessor(block, labels, jump->labelId);
               }
               else if (last.opcode == ecpps::abi::encoders::x8664::X8664InstructionName::Jcc &&
                        last.description.size() == sizeof(ecpps::abi::encoders::x8664::JccInstruction))
               {
                    const auto* jump = std::launder(
                         reinterpret_cast<const ecpps::abi::encoders::x8664::JccInstruction*>(last.description.data()));
                    AddSuccessor(block, labels, jump->labelId);
                    if (hasNext) block.successors.push_back(index + 1);
               }
               else if ((last.opcode == ecpps::abi::encoders::x8664::X8664InstructionName::Jmp ||
                         last.opcode == ecpps::abi::encoders::x8664::X8664InstructionName::Jcc) ||
                        (!IsTerminator(last) && hasNext))
               {
                    if (last.opcode == ecpps::abi::encoders::x8664::X8664InstructionName::Jmp ||
                        last.opcode == ecpps::abi::encoders::x8664::X8664InstructionName::Jcc)
                         block.hasUnknownSuccessor = true;
                    else
                         block.successors.push_back(index + 1);
               }
          });
     return blocks;
}

std::vector<bool> ecpps::abi::encoders::x8664::detail::ReachableBlocks(
     const std::vector<ecpps::abi::encoders::x8664::detail::EncodedBlock>& blocks)
{
     std::vector<bool> reachable(blocks.size());
     if (blocks.empty()) return reachable;
     std::vector<std::size_t> pending{0};
     std::ranges::for_each(std::views::iota(0uz) | std::views::take_while(
                                                        [&pending](const std::size_t)
                                                        {
                                                             return !pending.empty();
                                                        }),
                           [&blocks, &pending, &reachable](const std::size_t)
                           {
                                const auto current = pending.back();
                                pending.pop_back();
                                if (reachable[current]) return;
                                reachable[current] = true;
                                if (blocks[current].hasUnknownSuccessor)
                                {
                                     std::ranges::for_each(std::views::iota(0uz, blocks.size()),
                                                           [&pending, &reachable](const std::size_t index)
                                                           {
                                                                if (!reachable[index]) pending.push_back(index);
                                                           });
                                }
                                else
                                     std::ranges::copy(blocks[current].successors, std::back_inserter(pending));
                           });
     return reachable;
}

void ecpps::abi::encoders::x8664::detail::RetainInstructions(
     std::vector<ecpps::ir::abstract::Instruction>& instructions, const std::vector<bool>& keep)
{
     std::vector<ecpps::ir::abstract::Instruction> retained{};
     retained.reserve(instructions.size());
     std::ranges::for_each(std::views::iota(0uz, instructions.size()) | std::views::filter(
                                                                             [&keep](const std::size_t index)
                                                                             {
                                                                                  return keep[index];
                                                                             }),
                           [&instructions, &retained](const std::size_t index)
                           {
                                retained.push_back(std::move(instructions[index]));
                           });
     instructions = std::move(retained);
}

void ecpps::abi::encoders::x8664::detail::RemoveUnreachableBlocks(
     std::vector<ecpps::ir::abstract::Instruction>& instructions)
{
     const auto blocks = BuildEncodedBlocks(instructions);
     const auto reachable = ReachableBlocks(blocks);
     std::vector<bool> keep(instructions.size());
     std::ranges::for_each(std::views::iota(0uz, blocks.size()),
                           [&blocks, &reachable, &keep](const std::size_t index)
                           {
                                if (!reachable[index]) return;
                                std::ranges::for_each(std::views::iota(blocks[index].begin, blocks[index].end),
                                                      [&keep](const std::size_t instruction)
                                                      {
                                                           keep[instruction] = true;
                                                      });
                           });
     RetainInstructions(instructions, keep);
}

void ecpps::abi::encoders::x8664::detail::RemoveSelfMoves(std::vector<ecpps::ir::abstract::Instruction>& instructions)
{
     std::erase_if(instructions,
                   [](const ecpps::ir::abstract::Instruction& instruction)
                   {
                        if (instruction.opcode != ecpps::abi::encoders::x8664::X8664InstructionName::Mov ||
                            instruction.memoryEffect ||
                            instruction.description.size() != sizeof(ecpps::abi::encoders::x8664::MovInstruction))
                             return false;
                        const auto& move =
                             *std::launder(reinterpret_cast<const ecpps::abi::encoders::x8664::MovInstruction*>(
                                  instruction.description.data()));
                        const auto* destination =
                             std::get_if<ecpps::abi::encoders::x8664::RegisterOperand>(&move.destination);
                        const auto* source = std::get_if<ecpps::abi::encoders::x8664::RegisterOperand>(&move.source);
                        // Writing a 32-bit register clears the high half.
                        return move.width != ecpps::abi::encoders::x8664::Width::W32 && destination && source &&
                               destination->index == source->index;
                   });
}

void ecpps::abi::encoders::x8664::detail::RemoveFallthroughJumps(
     std::vector<ecpps::ir::abstract::Instruction>& instructions)
{
     std::optional<std::size_t> nextLabel{};
     std::vector<bool> remove(instructions.size());
     std::ranges::for_each(
          std::views::iota(0uz, instructions.size()) | std::views::reverse,
          [&](const std::size_t index)
          {
               const auto& instruction = instructions[index];
               if (nextLabel && instruction.opcode == ecpps::abi::encoders::x8664::X8664InstructionName::Jmp &&
                   instruction.description.size() == sizeof(ecpps::abi::encoders::x8664::JmpInstruction))
                    remove[index] = std::launder(reinterpret_cast<const ecpps::abi::encoders::x8664::JmpInstruction*>(
                                                      instruction.description.data()))
                                         ->labelId == *nextLabel;
               nextLabel = LabelOf(instruction);
          });
     std::vector<bool> keep(remove.size());
     std::ranges::transform(remove, keep.begin(), std::logical_not{});
     RetainInstructions(instructions, keep);
}

std::optional<ecpps::abi::encoders::x8664::detail::EncodedLocation> ecpps::abi::encoders::x8664::detail::FrameLocation(
     const ecpps::abi::encoders::x8664::Operand& operand, const ecpps::abi::encoders::x8664::Width width)
{
     const auto* memory = std::get_if<ecpps::abi::encoders::x8664::MemoryOperand>(&operand);
     if (memory == nullptr) return std::nullopt;
     const bool localFrame =
          memory->relativeTo == ecpps::abi::encoders::x8664::RegisterIndex::Rbp && memory->offset < 0;
     const bool stackFrame =
          memory->relativeTo == ecpps::abi::encoders::x8664::RegisterIndex::Rsp && memory->offset >= 0;
     if (!localFrame && !stackFrame) return std::nullopt;
     return EncodedLocation{.base = memory->relativeTo, .offset = memory->offset, .width = width};
}

std::optional<ecpps::abi::encoders::x8664::detail::EncodedLocation> ecpps::abi::encoders::x8664::detail::MemoryLocation(
     const ecpps::ir::abstract::Instruction& instruction)
{
     if (instruction.opcode != ecpps::abi::encoders::x8664::X8664InstructionName::Mov || !instruction.memoryEffect ||
         instruction.description.size() != sizeof(ecpps::abi::encoders::x8664::MovInstruction))
          return std::nullopt;
     const auto* move = std::launder(
          reinterpret_cast<const ecpps::abi::encoders::x8664::MovInstruction*>(instruction.description.data()));
     return FrameLocation(instruction.memoryEffect->isWrite ? move->destination : move->source, move->width);
}

std::size_t ecpps::abi::encoders::x8664::detail::WidthBytes(const ecpps::abi::encoders::x8664::Width width) noexcept
{
     return std::to_underlying(width) / 8;
}

bool ecpps::abi::encoders::x8664::detail::OverlapsOtherLocation(
     const ecpps::abi::encoders::x8664::detail::EncodedLocation& location,
     const std::set<ecpps::abi::encoders::x8664::detail::EncodedLocation>& tracked)
{
     const auto base = location.base;
     const auto offset = location.offset;
     const auto width = location.width;
     const auto size = static_cast<std::int64_t>(WidthBytes(width));
     return std::ranges::any_of(tracked,
                                [&location, base, offset, size](const EncodedLocation& other)
                                {
                                     if (other == location || other.base != base) return false;
                                     const auto otherStart = static_cast<std::int64_t>(other.offset);
                                     const auto otherEnd =
                                          otherStart + static_cast<std::int64_t>(WidthBytes(other.width));
                                     const auto start = static_cast<std::int64_t>(offset);
                                     return start < otherEnd && otherStart < start + size;
                                });
}

bool ecpps::abi::encoders::x8664::detail::HasMemoryOperand(const ecpps::abi::encoders::x8664::Operand& operand) noexcept
{
     return std::get_if<ecpps::abi::encoders::x8664::MemoryOperand>(&operand) != nullptr;
}

bool ecpps::abi::encoders::x8664::detail::HasUnknownMemoryAccess(const ecpps::ir::abstract::Instruction& instruction)
{
     using Op = ecpps::abi::encoders::x8664::X8664InstructionName;
     switch (instruction.opcode)
     {
     case Op::Label:
     case Op::Jmp:
     case Op::Jcc:
     case Op::Ret:
     case Op::UD2: return false;
     case Op::Mov:
     {
          if (instruction.description.size() != sizeof(ecpps::abi::encoders::x8664::MovInstruction)) return true;
          const auto& move = *std::launder(
               reinterpret_cast<const ecpps::abi::encoders::x8664::MovInstruction*>(instruction.description.data()));
          const auto* reg = std::get_if<ecpps::abi::encoders::x8664::RegisterOperand>(&move.destination);
          return HasMemoryOperand(move.source) || !reg ||
                 reg->index == ecpps::abi::encoders::x8664::RegisterIndex::Rsp ||
                 reg->index == ecpps::abi::encoders::x8664::RegisterIndex::Rbp;
     }
     default: return true;
     }
}

bool ecpps::abi::encoders::x8664::detail::IsElidableMemoryAccess(const ecpps::ir::MemoryAccess& access) noexcept
{
     return !access.isVolatile && !access.atomicOrdering && !access.isAggregate && access.addressSpace == 0;
}

void ecpps::abi::encoders::x8664::detail::MakeAllLive(
     std::set<ecpps::abi::encoders::x8664::detail::EncodedLocation>& live,
     const std::set<ecpps::abi::encoders::x8664::detail::EncodedLocation>& tracked)
{
     live.insert(tracked.begin(), tracked.end());
}

void ecpps::abi::encoders::x8664::detail::TransferEncodedInstruction(
     const std::vector<ecpps::ir::abstract::Instruction>& instructions, const std::size_t index,
     const std::set<ecpps::abi::encoders::x8664::detail::EncodedLocation>& tracked,
     std::set<ecpps::abi::encoders::x8664::detail::EncodedLocation>& live)
{
     const auto& instruction = instructions[index];
     if (instruction.memoryEffect)
     {
          if (!IsElidableMemoryAccess(instruction.memoryEffect->access) ||
              instruction.opcode != ecpps::abi::encoders::x8664::X8664InstructionName::Mov)
          {
               MakeAllLive(live, tracked);
               return;
          }
          const auto location = MemoryLocation(instruction);
          if (!location || !tracked.contains(*location) || OverlapsOtherLocation(*location, tracked))
          {
               MakeAllLive(live, tracked);
               return;
          }
          if (instruction.memoryEffect->isWrite) live.erase(*location);
          else
               live.insert(*location);
          return;
     }
     if (HasUnknownMemoryAccess(instruction)) MakeAllLive(live, tracked);
}

void ecpps::abi::encoders::x8664::detail::EliminateEncodedDeadStores(
     std::vector<ecpps::ir::abstract::Instruction>& instructions)
{
     std::set<EncodedLocation> tracked{};
     std::ranges::for_each(instructions,
                           [&tracked](const ecpps::ir::abstract::Instruction& instruction)
                           {
                                if (instruction.memoryEffect && instruction.memoryEffect->isWrite &&
                                    IsElidableMemoryAccess(instruction.memoryEffect->access))
                                     if (const auto location = MemoryLocation(instruction)) tracked.insert(*location);
                           });
     if (tracked.empty()) return;
     const auto blocks = BuildEncodedBlocks(instructions);
     std::vector<std::set<EncodedLocation>> liveIn(blocks.size());
     std::vector<std::set<EncodedLocation>> liveOut(blocks.size());
     bool changed = true;
     std::ranges::for_each(
          std::views::iota(0uz) | std::views::take_while(
                                       [&changed](const std::size_t)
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
                         std::set<EncodedLocation> out{};
                         if (blocks[blockIndex].hasUnknownSuccessor) MakeAllLive(out, tracked);
                         std::ranges::for_each(blocks[blockIndex].successors,
                                               [&](const std::size_t successor)
                                               {
                                                    out.insert(liveIn[successor].begin(), liveIn[successor].end());
                                               });
                         auto in = out;
                         std::ranges::for_each(std::views::iota(blocks[blockIndex].begin, blocks[blockIndex].end) |
                                                    std::views::reverse,
                                               [&](const std::size_t index)
                                               {
                                                    TransferEncodedInstruction(instructions, index, tracked, in);
                                               });
                         if (in != liveIn[blockIndex] || out != liveOut[blockIndex])
                         {
                              liveIn[blockIndex] = std::move(in);
                              liveOut[blockIndex] = std::move(out);
                              changed = true;
                         }
                    });
          });

     std::vector<bool> remove(instructions.size());
     std::ranges::for_each(
          std::views::iota(0uz, blocks.size()),
          [&](const std::size_t blockIndex)
          {
               auto live = liveOut[blockIndex];
               std::ranges::for_each(
                    std::views::iota(blocks[blockIndex].begin, blocks[blockIndex].end) | std::views::reverse,
                    [&](const std::size_t index)
                    {
                         const auto& instruction = instructions[index];
                         if (instruction.memoryEffect && instruction.memoryEffect->isWrite &&
                             IsElidableMemoryAccess(instruction.memoryEffect->access))
                         {
                              const auto location = MemoryLocation(instruction);
                              if (location && tracked.contains(*location) && !OverlapsOtherLocation(*location, tracked))
                              {
                                   if (!live.contains(*location)) remove[index] = true;
                                   live.erase(*location);
                                   return;
                              }
                         }
                         TransferEncodedInstruction(instructions, index, tracked, live);
                    });
          });
     std::vector<bool> keep(remove.size());
     std::ranges::transform(remove, keep.begin(), std::logical_not{});
     RetainInstructions(instructions, keep);
}

std::vector<ecpps::abi::api::VirtualInstructionEncoder::EncodedInstructionOptimisationPass> ecpps::abi::encoders::
     x8664::X8664VirtualInstructionEncoder::EncodedInstructionOptimisationPasses(
          const ecpps::OptimisationFeatureSets& features)
{
     std::vector<ecpps::abi::api::VirtualInstructionEncoder::EncodedInstructionOptimisationPass> passes{};
     if (features.IsEnabled(Optimisation::DeadCodeElimination)) passes.emplace_back(detail::RemoveUnreachableBlocks);
     if (features.IsEnabled(Optimisation::RemoveRedundantMovs)) passes.emplace_back(detail::RemoveSelfMoves);
     if (features.IsEnabled(Optimisation::OptimiseDeadJumps)) passes.emplace_back(detail::RemoveFallthroughJumps);
     if (features.IsEnabled(Optimisation::DeadCodeElimination)) passes.emplace_back(detail::EliminateEncodedDeadStores);
     return passes;
}
