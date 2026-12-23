#pragma once

#include <algorithm>
#include <cstddef>
#include <optional>
#include <vector>
#include "Machine/Encoders/API/Target.h"
#include "Shared/Config.h"

namespace ecpps::optimisations
{
     class PostEncodingPassPipeline
     {
     public:
          PostEncodingPassPipeline(abi::api::VirtualInstructionEncoder& encoder,
                                   const OptimisationFeatureSets& features)
              : _passes(encoder.EncodedInstructionOptimisationPasses(features))
          {
          }

          void Execute(std::vector<ir::abstract::Instruction>& instructions) const
          {
               std::ranges::for_each(
                    this->_passes,
                    [&instructions](const abi::api::VirtualInstructionEncoder::EncodedInstructionOptimisationPass& pass)
                    {
                         pass(instructions);
                    });
          }

     private:
          std::vector<abi::api::VirtualInstructionEncoder::EncodedInstructionOptimisationPass> _passes{};
     };

     inline void RunRoutineOptimisationPipeline(std::vector<codegen::Routine>& routines, abi::api::Target& target,
                                                const OptimisationFeatureSets& features,
                                                const std::optional<std::size_t> l1InstructionCacheBytes)
     {
          if (target.encoder == nullptr) return;
          const auto passes = target.encoder->RoutineOptimisationPasses(features);
          std::ranges::for_each(passes,
                                [&routines, &target, &features, l1InstructionCacheBytes](
                                     const abi::api::VirtualInstructionEncoder::RoutineOptimisationPass& pass)
                                {
                                     pass(routines, target, features.inlinePolicy, l1InstructionCacheBytes);
                                });
     }
} // namespace ecpps::optimisations
