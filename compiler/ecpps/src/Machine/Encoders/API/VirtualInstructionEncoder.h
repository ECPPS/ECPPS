#pragma once

#include <cstddef>
#include <functional>
#include <optional>
#include <string_view>
#include <vector>
#include "CodeGeneration/AbstractNodes.h"
#include "Machine/ABI.h"
#include "Machine/Machine.h"
#include "Shared/Config.h"

namespace ecpps::ir
{
     struct FunctionScope;
}

namespace ecpps::codegen
{
     struct Routine;
}

namespace ecpps::abi::api
{
     struct Target;

     struct VirtualInstructionEncoder
     {
          using RoutineOptimisationPass =
               std::function<void(std::vector<codegen::Routine>&, Target&, InlinePolicy, std::optional<std::size_t>)>;
          using EncodedInstructionOptimisationPass = std::function<void(std::vector<ir::abstract::Instruction>&)>;

          explicit VirtualInstructionEncoder(const ecpps::abi::ISA isa, Target& target) : _target(&target), _isa(isa)
          {
          }
          virtual ~VirtualInstructionEncoder(void) = default;

          [[nodiscard]] virtual MemberLayoutInput BooleanLayout(void) const noexcept = 0;
          [[nodiscard]] virtual std::size_t BooleanValueWidth(void) const noexcept = 0;
          virtual void AppendBoolean(std::vector<char8_t>& bytes, bool value) const = 0;
          [[nodiscard]] virtual PointerLayoutQuery PointerLayout(void) const = 0;
          [[nodiscard]] virtual NullPointerAbi NullPointerRepresentation(void) const = 0;

          [[nodiscard]] virtual std::vector<ir::abstract::Instruction> Encode(
               const std::vector<ir::abstract::VirtualInstruction>& input) = 0;

          [[nodiscard]] constexpr ISA IsaName(void) const noexcept
          {
               return this->_isa;
          }

          [[nodiscard]] virtual std::string Stringify(const ir::abstract::Instruction& instruction) const = 0;

          [[nodiscard]] virtual std::vector<std::string_view> PredefinedMacroNames(void) const = 0;

          virtual void Finalise(std::vector<ir::abstract::Instruction>& instructions) = 0;
          virtual void ApplyOptimisations(OptimisationFeatureSets optimisations) = 0;
          [[nodiscard]] virtual std::vector<RoutineOptimisationPass> RoutineOptimisationPasses(
               [[maybe_unused]] const OptimisationFeatureSets& optimisations)
          {
               return {};
          }
          [[nodiscard]] virtual std::vector<EncodedInstructionOptimisationPass> EncodedInstructionOptimisationPasses(
               [[maybe_unused]] const OptimisationFeatureSets& optimisations)
          {
               return {};
          }
          void SetFunctionCallTable(std::vector<const ir::FunctionScope*> scopes)
          {
               this->_scopes = std::move(scopes);
          }
          [[nodiscard]] const std::vector<const ir::FunctionScope*>& Scopes(void) const noexcept
          {
               return this->_scopes;
          }

     protected:
          Target* _target; // TODO: non-null pointer
          [[nodiscard]] std::vector<const ir::FunctionScope*>& Scopes(void) noexcept
          {
               return this->_scopes;
          }

     private:
          ISA _isa;
          std::vector<const ir::FunctionScope*> _scopes{};
     };
} // namespace ecpps::abi::api
