#pragma once
#include <ecpps/CodeGeneration/AbstractNodes.h>
#include <cstdint>
#include <string>
#include <vector>

namespace ecpps::ir
{
     struct FunctionScope;
}

namespace ecpps::codegen
{
     enum struct InstructionAlignment : std::uint_fast8_t
     {
          None,
          Aligned,
          Unaligned,
     };

     struct Routine
     {
          std::vector<ir::abstract::VirtualInstruction> virtualInstructions;
          std::string name;

          std::vector<ir::abstract::Instruction> physicalInstructions;
          std::vector<const ir::FunctionScope*> scopes;
          ir::FunctionScope* currentScope;
          std::vector<const ir::FunctionScope*> copyOfUsageTable;

          std::size_t emittedOffset{};
          ir::abstract::VirtualRegisterMap registerState{};
     };
} // namespace ecpps::codegen
