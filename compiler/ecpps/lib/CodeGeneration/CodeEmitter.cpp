#include <CodeGeneration/CodeEmitter.h>
#include <stdexcept>
#include <Diagnostics/Diagnostics.h>
#include <Shared/RangeCompat.h>
#include <CodeGeneration/Nodes.h>

ecpps::codegen::CodeEmitter::~CodeEmitter(void) = default;

std::vector<std::byte> ecpps::codegen::CodeEmitter::EmitRoutine(const Routine& routine)
{
     std::vector<std::byte> generated{};
     generated.reserve(routine.physicalInstructions.size() * 2);
     for (const auto& instruction : routine.physicalInstructions)
     {
          this->_currentInstructionBase = generated.size();
          ecpps::detail::AppendRange(generated, this->EmitInstruction(instruction));
     }
     return generated;
}
