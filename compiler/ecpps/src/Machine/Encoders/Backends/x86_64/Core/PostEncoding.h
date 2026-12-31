#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <set>
#include <unordered_map>
#include <vector>
#include "CodeGeneration/AbstractNodes.h"
#include "Machine/Encoders/Backends/x86_64/Core/encoder.h"

namespace ecpps::abi::encoders::x8664::detail
{
     struct EncodedLocation
     {
          ecpps::abi::encoders::x8664::RegisterIndex base{};
          std::int32_t offset{};
          ecpps::abi::encoders::x8664::Width width = Width::W8;
          auto operator<=>(const EncodedLocation&) const = default;
     };

     struct EncodedBlock
     {
          std::size_t begin{};
          std::size_t end{};
          std::vector<std::size_t> successors{};
          bool hasUnknownSuccessor{};
     };

     void AddSuccessor(EncodedBlock& block, const std::unordered_map<std::size_t, std::size_t>& labels,
                       std::size_t label);
     [[nodiscard]] std::optional<std::size_t> LabelOf(const ecpps::ir::abstract::Instruction& instruction);
     [[nodiscard]] bool IsTerminator(const ecpps::ir::abstract::Instruction& instruction) noexcept;
     [[nodiscard]] std::vector<EncodedBlock> BuildEncodedBlocks(
          const std::vector<ecpps::ir::abstract::Instruction>& instructions);
     [[nodiscard]] std::vector<bool> ReachableBlocks(const std::vector<EncodedBlock>& blocks);
     void RetainInstructions(std::vector<ecpps::ir::abstract::Instruction>& instructions,
                             const std::vector<bool>& keep);
     void RemoveUnreachableBlocks(std::vector<ecpps::ir::abstract::Instruction>& instructions);
     void RemoveSelfMoves(std::vector<ecpps::ir::abstract::Instruction>& instructions);
     void RemoveFallthroughJumps(std::vector<ecpps::ir::abstract::Instruction>& instructions);
     [[nodiscard]] std::optional<EncodedLocation> FrameLocation(const ecpps::abi::encoders::x8664::Operand& operand,
                                                                ecpps::abi::encoders::x8664::Width width);
     [[nodiscard]] std::optional<EncodedLocation> MemoryLocation(const ecpps::ir::abstract::Instruction& instruction);
     [[nodiscard]] std::size_t WidthBytes(ecpps::abi::encoders::x8664::Width width) noexcept;
     [[nodiscard]] bool OverlapsOtherLocation(const EncodedLocation& location,
                                              const std::set<EncodedLocation>& tracked);
     [[nodiscard]] bool HasMemoryOperand(const ecpps::abi::encoders::x8664::Operand& operand) noexcept;
     [[nodiscard]] bool HasUnknownMemoryAccess(const ecpps::ir::abstract::Instruction& instruction);
     [[nodiscard]] bool IsElidableMemoryAccess(const ecpps::ir::MemoryAccess& access) noexcept;
     void MakeAllLive(std::set<EncodedLocation>& live, const std::set<EncodedLocation>& tracked);
     void TransferEncodedInstruction(const std::vector<ecpps::ir::abstract::Instruction>& instructions,
                                     std::size_t index, const std::set<EncodedLocation>& tracked,
                                     std::set<EncodedLocation>& live);
     void EliminateEncodedDeadStores(std::vector<ecpps::ir::abstract::Instruction>& instructions);
} // namespace ecpps::abi::encoders::x8664::detail
