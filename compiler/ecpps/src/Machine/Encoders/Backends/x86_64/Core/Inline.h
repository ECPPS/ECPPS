#pragma once

#include <cstddef>
#include <optional>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include "CodeGeneration/Nodes.h"
#include "Machine/Encoders/API/Target.h"

namespace ecpps::abi::encoders::x8664::detail
{
     [[nodiscard]] ecpps::ir::abstract::VirtualRegister MapRegister(
          const std::unordered_map<std::size_t, ecpps::ir::abstract::VirtualRegister>& registerMap,
          ecpps::ir::abstract::VirtualRegister original);
     [[nodiscard]] bool IsDirectCall(const ecpps::codegen::Routine& routine, std::size_t index);
     [[nodiscard]] std::unordered_set<std::size_t> RoutineRegisters(
          const std::vector<ecpps::ir::abstract::VirtualInstruction>& instructions);
     [[nodiscard]] bool IsLeafInlineCandidate(const ecpps::codegen::Routine& routine) noexcept;
     [[nodiscard]] bool InlineLeafCall(ecpps::codegen::Routine& caller, std::size_t callIndex,
                                       const ecpps::codegen::Routine& callee);
     [[nodiscard]] std::size_t EstimateBytes(const ecpps::ir::abstract::VirtualInstruction& instruction);
     [[nodiscard]] std::size_t RoutineBytes(const ecpps::codegen::Routine& routine);
     void OptimiseRoutineInlining(std::vector<ecpps::codegen::Routine>& routines,
                                  [[maybe_unused]] ecpps::abi::api::Target& target, ecpps::InlinePolicy policy,
                                  std::optional<std::size_t> cache);
} // namespace ecpps::abi::encoders::x8664::detail
