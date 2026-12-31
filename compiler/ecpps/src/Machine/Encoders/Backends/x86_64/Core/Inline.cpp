#include "Inline.h"
#include <algorithm>
#include <iterator>
#include <ranges>
#include "CodeGeneration/Nodes.h"
#include "Execution/Context.h"
#include "Shared/RangeCompat.h"
#include "encoder.h"

ecpps::ir::abstract::VirtualRegister ecpps::abi::encoders::x8664::detail::MapRegister(
     const std::unordered_map<std::size_t, ecpps::ir::abstract::VirtualRegister>& registerMap,
     const ecpps::ir::abstract::VirtualRegister original)
{
     const auto found = registerMap.find(original.index);
     runtime_assert(found != registerMap.end(), "Inlining left a virtual register unmapped");
     return found == registerMap.end() ? original : found->second;
}

bool ecpps::abi::encoders::x8664::detail::IsDirectCall(const ecpps::codegen::Routine& routine, const std::size_t index)
{
     const auto& call = routine.virtualInstructions[index];
     return (call.type == ecpps::ir::abstract::VirtualInstructionType::Call && call.operands.size() == 1) ||
            (call.type == ecpps::ir::abstract::VirtualInstructionType::CallWithResult && call.operands.size() == 2);
}

std::unordered_set<std::size_t> ecpps::abi::encoders::x8664::detail::RoutineRegisters(
     const std::vector<ecpps::ir::abstract::VirtualInstruction>& instructions)
{
     std::unordered_set<std::size_t> registers{};
     std::ranges::for_each(instructions,
                           [&registers](const ecpps::ir::abstract::VirtualInstruction& instruction)
                           {
                                if (const auto destination = ecpps::ir::abstract::DestinationOperandIndex(instruction))
                                     registers.insert(instruction.operands[*destination].index);
                                ecpps::ir::abstract::ForEachSourceOperand(
                                     instruction,
                                     [&registers](const ecpps::ir::abstract::VirtualRegister& source)
                                     {
                                          registers.insert(source.index);
                                     });
                           });
     return registers;
}

bool ecpps::abi::encoders::x8664::detail::IsLeafInlineCandidate(const ecpps::codegen::Routine& routine) noexcept
{
     if (routine.currentScope == nullptr || routine.currentScope->isExtern || routine.currentScope->isDllImportExport ||
         routine.currentScope->isVariadic || routine.currentScope->returnsByPointer ||
         routine.currentScope->memberClassInfo != nullptr || routine.currentScope->isDeleted ||
         routine.virtualInstructions.empty())
          return false;

     auto returns = routine.virtualInstructions |
                    std::views::filter(
                         [](const ecpps::ir::abstract::VirtualInstruction& instruction)
                         {
                              return instruction.type == ecpps::ir::abstract::VirtualInstructionType::Return;
                         });
     if (std::ranges::distance(returns) != 1 ||
         routine.virtualInstructions.back().type != ecpps::ir::abstract::VirtualInstructionType::Return)
          return false;
     return std::ranges::none_of(
          routine.virtualInstructions,
          [](const ecpps::ir::abstract::VirtualInstruction& instruction)
          {
               using Type = ecpps::ir::abstract::VirtualInstructionType;
               return instruction.type == Type::Call || instruction.type == Type::CallWithResult ||
                      instruction.type == Type::CallWithAggregateResult || instruction.type == Type::Label ||
                      instruction.type == Type::UnconditionalJump || instruction.type == Type::CompareAndJump ||
                      instruction.type == Type::ReturnAggregate || instruction.type == Type::LoadFunctionAddress ||
                      instruction.type == Type::IndirectStore || instruction.type == Type::Unreachable ||
                      instruction.type == Type::PassArgument || instruction.type == Type::ZeroMemory ||
                      instruction.type == Type::CopyFromData;
          });
}

bool ecpps::abi::encoders::x8664::detail::InlineLeafCall(ecpps::codegen::Routine& caller, const std::size_t callIndex,
                                                         const ecpps::codegen::Routine& callee)
{
     if (!IsLeafInlineCandidate(callee) || callIndex >= caller.virtualInstructions.size()) return false;
     const auto& call = caller.virtualInstructions[callIndex];
     const bool hasResult = call.type == ecpps::ir::abstract::VirtualInstructionType::CallWithResult;
     if ((call.type != ecpps::ir::abstract::VirtualInstructionType::Call || call.operands.size() != 1) &&
         (!hasResult || call.operands.size() != 2))
          return false;

     const auto callScopeIndex = call.operands[hasResult ? 1uz : 0uz].index;
     if (callScopeIndex >= caller.copyOfUsageTable.size() ||
         caller.copyOfUsageTable[callScopeIndex] != callee.currentScope)
          return false;

     const auto argumentIndexes =
          std::views::iota(0uz, callIndex) | std::views::reverse |
          std::views::take_while(
               [&caller, callScopeIndex](const std::size_t index)
               {
                    const auto& instruction = caller.virtualInstructions[index];
                    return instruction.type == ecpps::ir::abstract::VirtualInstructionType::PassArgument &&
                           instruction.operands.size() == 3 && instruction.operands[0].index == callScopeIndex;
               });
     const auto argumentCount = static_cast<std::size_t>(std::ranges::distance(argumentIndexes));
     const auto argumentBegin = callIndex - argumentCount;
     std::unordered_map<std::size_t, ecpps::ir::abstract::VirtualRegister> arguments{};
     bool uniqueArguments = true;
     std::ranges::for_each(std::views::iota(argumentBegin, callIndex),
                           [&caller, callScopeIndex, &arguments, &uniqueArguments](const std::size_t index)
                           {
                                const auto& instruction = caller.virtualInstructions[index];
                                if (instruction.type != ecpps::ir::abstract::VirtualInstructionType::PassArgument ||
                                    instruction.operands.size() != 3 ||
                                    instruction.operands[0].index != callScopeIndex ||
                                    !arguments.emplace(instruction.operands[2].index, instruction.operands[1]).second)
                                     uniqueArguments = false;
                           });
     if (!uniqueArguments || arguments.size() != callee.currentScope->parameters.size() ||
         !std::ranges::all_of(callee.currentScope->parameters,
                              [](const ecpps::ir::FunctionScope::Parameter& parameter)
                              {
                                   return parameter.type != nullptr && !ecpps::typeSystem::IsClass(parameter.type);
                              }))
          return false;

     const auto& returnInstruction = callee.virtualInstructions.back();
     if (returnInstruction.operands.size() > 1 || (hasResult && returnInstruction.operands.size() != 1)) return false;
     const auto resultRegister =
          hasResult ? std::optional<ecpps::ir::abstract::VirtualRegister>{call.operands[0]} : std::nullopt;
     if (hasResult &&
         callee.registerState.GetWidth(returnInstruction.operands[0]) != caller.registerState.GetWidth(*resultRegister))
          return false;

     const auto callerRegisters = RoutineRegisters(caller.virtualInstructions);
     auto nextRegister = callerRegisters.empty() ? 0uz : std::ranges::max(callerRegisters) + 1;
     std::unordered_map<std::size_t, ecpps::ir::abstract::VirtualRegister> registerMap{};
     std::ranges::for_each(
          RoutineRegisters(callee.virtualInstructions),
          [&caller, &callee, &registerMap, &nextRegister](const std::size_t oldIndex)
          {
               const ecpps::ir::abstract::VirtualRegister original{oldIndex};
               const ecpps::ir::abstract::VirtualRegister replacement{nextRegister++};
               registerMap.emplace(oldIndex, replacement);
               caller.registerState.Describe(replacement, callee.registerState.GetWidth(original),
                                             callee.registerState.GetAllocationClass(original));
               caller.registerState.SetStorageSize(replacement, callee.registerState.GetSize(original));
               caller.registerState.SetAlignment(replacement, callee.registerState.GetAlignment(original));
          });
     std::vector<ecpps::ir::abstract::VirtualInstruction> body{};
     body.reserve(callee.virtualInstructions.size());
     bool supportedParameters = true;
     std::ranges::for_each(
          callee.virtualInstructions | std::views::take(callee.virtualInstructions.size() - 1),
          [&supportedParameters, &arguments, &body,
           &registerMap](const ecpps::ir::abstract::VirtualInstruction& original)
          {
               if (original.type == ecpps::ir::abstract::VirtualInstructionType::CopyParameter)
               {
                    if (original.operands.size() != 3 || !arguments.contains(original.operands[2].index))
                    {
                         supportedParameters = false;
                         return;
                    }
                    body.push_back({
                         .type = ecpps::ir::abstract::VirtualInstructionType::Copy,
                         .operands =
                              {
                                   MapRegister(registerMap, original.operands[1]),
                                   arguments.at(original.operands[2].index),
                              },
                    });
                    return;
               }
               auto instruction = original;
               if (const auto destination = ecpps::ir::abstract::DestinationOperandIndex(instruction))
                    instruction.operands[*destination] = MapRegister(registerMap, instruction.operands[*destination]);
               ecpps::ir::abstract::ForEachSourceOperand(instruction,
                                                         [&registerMap](ecpps::ir::abstract::VirtualRegister& source)
                                                         {
                                                              source = MapRegister(registerMap, source);
                                                         });
               body.push_back(std::move(instruction));
          });
     if (!supportedParameters) return false;
     if (hasResult)
          body.push_back({
               .type = ecpps::ir::abstract::VirtualInstructionType::Copy,
               .operands = {*resultRegister, MapRegister(registerMap, returnInstruction.operands[0])},
          });

     std::vector<ecpps::ir::abstract::VirtualInstruction> replacement{};
     replacement.reserve(caller.virtualInstructions.size() - argumentCount - 1 + body.size());
     std::ranges::copy(caller.virtualInstructions | std::views::take(argumentBegin), std::back_inserter(replacement));
     std::ranges::copy(body, std::back_inserter(replacement));
     std::ranges::copy(caller.virtualInstructions | std::views::drop(callIndex + 1), std::back_inserter(replacement));
     caller.virtualInstructions = std::move(replacement);
     return true;
}

std::size_t ecpps::abi::encoders::x8664::detail::EstimateBytes(
     const ecpps::ir::abstract::VirtualInstruction& instruction)
{
     using enum ecpps::ir::abstract::VirtualInstructionType;
     switch (instruction.type)
     {
     case Label: return 0;
     case Return: return instruction.operands.empty() ? 1 : 4;
     case Call:
     case CallWithResult:
     case UnconditionalJump: return 5;
     case CompareAndJump: return 9;
     case CopyInteger: return instruction.operands.at(1).index > 0xffffffffuz ? 10 : 6;
     case Copy: return instruction.memoryEffect ? 7 : 3;
     case CopyParameter:
     case PassArgument: return 3;
     case Division: return 12;
     default: return 5;
     }
}

std::size_t ecpps::abi::encoders::x8664::detail::RoutineBytes(const ecpps::codegen::Routine& routine)
{
     std::size_t bytes{};
     std::ranges::for_each(routine.virtualInstructions | std::views::transform(EstimateBytes),
                           [&](const std::size_t size)
                           {
                                bytes += size;
                           });
     return bytes;
}

void ecpps::abi::encoders::x8664::detail::OptimiseRoutineInlining(std::vector<ecpps::codegen::Routine>& routines,
                                                                  [[maybe_unused]] ecpps::abi::api::Target& target,
                                                                  const ecpps::InlinePolicy policy,
                                                                  const std::optional<std::size_t> cache)
{
     std::size_t moduleBytes{};
     std::unordered_map<const ecpps::ir::FunctionScope*, const ecpps::codegen::Routine*> leaves{};
     std::ranges::for_each(routines,
                           [&](const ecpps::codegen::Routine& routine)
                           {
                                moduleBytes += RoutineBytes(routine);
                                if (IsLeafInlineCandidate(routine)) leaves.emplace(routine.currentScope, &routine);
                           });
     auto remaining = policy == ecpps::InlinePolicy::Size ? 0uz : moduleBytes / 5;
     std::ranges::for_each(
          routines,
          [&](ecpps::codegen::Routine& caller)
          {
               auto budget = cache ? std::min(*cache / 8, 4096uz) : 512uz;
               auto bytes = RoutineBytes(caller);
               auto calls = std::views::iota(0uz, caller.virtualInstructions.size()) | std::views::reverse |
                            std::views::filter(
                                 [&caller](const std::size_t index)
                                 {
                                      return IsDirectCall(caller, index);
                                 }) |
                            ecpps::detail::ToVector;
               std::ranges::for_each(calls,
                                     [&](const std::size_t index)
                                     {
                                          const auto scope = caller.virtualInstructions[index].operands.back().index;
                                          if (scope >= caller.copyOfUsageTable.size()) return;
                                          const auto found = leaves.find(caller.copyOfUsageTable[scope]);
                                          if (found == leaves.end()) return;
                                          auto trial = caller;
                                          if (!InlineLeafCall(trial, index, *found->second)) return;
                                          const auto size = RoutineBytes(trial);
                                          const auto growth = size > bytes ? size - bytes : 0uz;
                                          if (growth > std::min(remaining, budget)) return;
                                          remaining -= growth;
                                          budget -= growth;
                                          bytes = size;
                                          caller = std::move(trial);
                                     });
          });
}

std::vector<ecpps::abi::api::VirtualInstructionEncoder::RoutineOptimisationPass> ecpps::abi::encoders::x8664::
     X8664VirtualInstructionEncoder::RoutineOptimisationPasses(const ecpps::OptimisationFeatureSets& features)
{
     if (!features.IsEnabled(ecpps::Optimisation::InlineRegularFunctions)) return {};
     return {detail::OptimiseRoutineInlining};
}
