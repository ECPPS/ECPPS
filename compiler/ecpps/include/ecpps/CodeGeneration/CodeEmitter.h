#pragma once

#include <ecpps/utilitieslib/Numbers.h>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>
#include <ecpps/Machine/Machine.h>
#include <ecpps/CodeGeneration/AbstractNodes.h>
#include <ecpps/CodeGeneration/Nodes.h>
#include <ecpps/Parsing/SourceMap.h>
#include <ecpps/CodeGeneration/PseudoAssembly.h>

define_number(ByteOffset, std::size_t);
define_number(Address, std::size_t);

namespace ecpps::ir
{
     struct FunctionScope;
}

namespace ecpps::codegen
{
     enum struct RelocationKind : std::uint8_t
     {
          FunctionCall,
          FunctionAddress,
     };

     struct Relocation
     {
          std::string symbolName;
          std::function<std::vector<std::byte>(bool isIndirect)> apply;
          std::size_t applyOutputSize;
          bool isIndirect = false;
          std::size_t relativeOffset = 1;
          RelocationKind kind = RelocationKind::FunctionCall;
     };
     struct StringRelocation
     {
          std::size_t offset;
          std::uint8_t _register; // NOLINT(readability-identifier-naming)
          std::function<std::vector<std::byte>(std::uint8_t _register, std::size_t stringTableOffset)> apply;
     };
     using LinkerRelocationMap = std::unordered_map<ByteOffset, Relocation>;

     /// <summary>
     /// Provides a foundation for all emitters.
     /// An emitter might add custom emittees, but it has to implement the instructions added here
     /// Note that each emitter header might define its own instruction set on top of the existing one, mainly for the
     /// architecture-specific optimiser. Each custom-defined instruction should be generated from the Optimise virtual
     /// member function. Note that the Optimise function is called after the generic optimiser, and the generic
     /// optimiser will not understand its output. For each custom-defined instruction, it shall inherit from
     /// ArchitectureInstruction class that is part of the Instruction variant.
     /// </summary>
     class CodeEmitter
     {
     public:
          virtual ~CodeEmitter(void);
          [[nodiscard]] std::vector<std::byte> EmitRoutine(const Routine& routine);
          [[nodiscard]] const std::string& Name(void) const noexcept
          {
               return this->_name;
          }

          static std::unique_ptr<CodeEmitter> New(abi::ISA isa);
          virtual void PatchCalls(std::vector<std::byte>& instructions, const Routine& routine) = 0;
          virtual void PatchFunctionAddresses(std::vector<std::byte>& instructions) = 0;
          virtual void PatchStrings(std::vector<std::byte>& instructions, std::vector<StringPatch> stringPatches,
                                    const AssemblyContext& asmContext, const Routine& routine) = 0;

          LinkerRelocationMap linkerForwardedRelocations{}; // part of the public API
          std::size_t stringRelocationSize{};               // in bytes
          std::vector<std::size_t> stringRelocation{};
          std::vector<StringPatch> patches;
          void AddStringPatch(std::uint32_t instructionOffset, InstructionPatchType patchType, StringIndex index)
          {
               this->patches.emplace_back(index, instructionOffset, patchType);
          }

     protected:
          explicit CodeEmitter(std::string name) : _name(std::move(name))
          {
          }

          std::size_t _currentInstructionBase{};
          // PRE emitting: used to store locations of calls to be patched later
          // POST emitting: contains offsets to be patched with the function address (imports)
          std::map<std::size_t, std::string> _relocationTable{};

     private:
          [[nodiscard]] virtual std::vector<std::byte> EmitInstruction(
               const ir::abstract::Instruction& instruction) = 0;

          std::string _name;
     };
} // namespace ecpps::codegen
