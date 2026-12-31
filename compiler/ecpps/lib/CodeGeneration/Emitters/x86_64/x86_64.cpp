// NOLINT(readability-identifier-length)

#include "Emitters/x86_64/x86_64.h"
#include <cstddef>
#include <cstring>
#include <limits>
#include <string>
#include "Emitters/x86_64/Opcodes.h"
#include <CodeGeneration/PseudoAssembly.h>
#include <Execution/Context.h>
#include "Backends/x86_64/Core/encoder.h"
#include <ecpps/utilitieslib/RuntimeAssert.h>

namespace
{
     std::string MangleFunction(const ecpps::ir::FunctionScope& function)
     {
          const auto parameters = function.parameters |
                                  std::views::transform(
                                       [](const ecpps::ir::FunctionScope::Parameter& parameter)
                                       {
                                            return parameter.type;
                                       }) |
                                  ecpps::detail::ToVector;
          const auto name = function.Name().value_or("__undefined_call");
          if (function.memberClassInfo != nullptr)
               return ecpps::abi::ABI::MangleMemberName(
                    function.linkage, name, function.callingConvention, function.returnType, parameters,
                    function.memberClassInfo->QualifiedScope(), function.memberFunctionInfo);
          return ecpps::abi::ABI::MangleName(function.linkage, name, function.callingConvention, function.returnType,
                                             parameters, function.namespacePath);
     }

     void RegisterFunctionImport(const ecpps::ir::FunctionScope& function, const std::string& mangled)
     {
          const auto [entry, wasInserted] = ecpps::codegen::g_functionImports.try_emplace(mangled);
          if (!wasInserted) return;
          const auto prefix = function.isDllImportExport ? ecpps::abi::ABI::Current().importPrefix : "";
          entry->second = prefix + (function.dllImportName.empty() ? mangled : function.dllImportName);
     }
} // namespace

std::vector<std::byte> ecpps::codegen::emitters::X8664Emitter::EmitInstruction(
     const ir::abstract::Instruction& instruction)
{
     switch (instruction.opcode)
     {
     case abi::encoders::x8664::X8664InstructionName::Mov: return this->EmitMov(instruction.description);
     case abi::encoders::x8664::X8664InstructionName::Add: return this->EmitAdd(instruction.description);
     case abi::encoders::x8664::X8664InstructionName::Ret: return this->EmitRet(instruction.description);
     case abi::encoders::x8664::X8664InstructionName::Sub: return this->EmitSub(instruction.description);
     case abi::encoders::x8664::X8664InstructionName::Push: return this->EmitPush(instruction.description);
     case abi::encoders::x8664::X8664InstructionName::LeftShift: return this->EmitLeftShift(instruction.description);
     case abi::encoders::x8664::X8664InstructionName::RightShift: return this->EmitRightShift(instruction.description);
     case abi::encoders::x8664::X8664InstructionName::Xchg: return this->EmitXchg(instruction.description);
     case abi::encoders::x8664::X8664InstructionName::Pop: return this->EmitPop(instruction.description);
     case abi::encoders::x8664::X8664InstructionName::BinaryOr: return this->EmitBinaryOr(instruction.description);
     case abi::encoders::x8664::X8664InstructionName::BinaryAnd: return this->EmitBinaryAnd(instruction.description);
     case abi::encoders::x8664::X8664InstructionName::BinaryXor: return this->EmitBinaryXor(instruction.description);
     case abi::encoders::x8664::X8664InstructionName::BitwiseNot: return this->EmitBitwiseNot(instruction.description);
     case abi::encoders::x8664::X8664InstructionName::Neg: return this->EmitArithmeticNegation(instruction.description);
     case abi::encoders::x8664::X8664InstructionName::SignExtend: return this->EmitMovsx(instruction.description);
     case abi::encoders::x8664::X8664InstructionName::ZeroExtend: return this->EmitMovzx(instruction.description);
     case abi::encoders::x8664::X8664InstructionName::Call: return this->EmitCall(instruction.description);
     case abi::encoders::x8664::X8664InstructionName::FunctionAddress:
          return this->EmitFunctionAddress(instruction.description);
     case abi::encoders::x8664::X8664InstructionName::Lea: return this->EmitLea(instruction.description);
     case abi::encoders::x8664::X8664InstructionName::Jmp: return this->EmitJmp(instruction.description);
     case abi::encoders::x8664::X8664InstructionName::Label: return this->EmitLabel(instruction.description);
     case abi::encoders::x8664::X8664InstructionName::Cmp: return this->EmitCmp(instruction.description);
     case abi::encoders::x8664::X8664InstructionName::Setcc: return EmitConditional(instruction.description, false);
     case abi::encoders::x8664::X8664InstructionName::Cmov: return EmitConditional(instruction.description, true);
     case abi::encoders::x8664::X8664InstructionName::Jcc: return this->EmitJcc(instruction.description);
     case abi::encoders::x8664::X8664InstructionName::Mul: return this->EmitMul(instruction.description);
     case abi::encoders::x8664::X8664InstructionName::Div: return this->EmitDiv(instruction.description);
     case abi::encoders::x8664::X8664InstructionName::UD2: return x86_64::GenerateUD2();
     default: throw TracedException("x86-64 does not implement this opcode yet");
     }
}

void ecpps::codegen::emitters::X8664Emitter::PatchCalls(std::vector<std::byte>& instructions, const Routine& routine)
{
     constexpr static auto ApplyImportLambda = [](const bool isIndirect) -> std::vector<std::byte>
     {
          return isIndirect ? x86_64::GenerateIndirectCall2(0) : x86_64::GenerateCallRel32(0);
     };

     for (const auto offset : this->_callPatches)
     {
          if (instructions.size() <= offset) continue; // ???
          runtime_assert(instructions[offset] == std::byte{0xe8}, "Invalid offset");
          std::int32_t index{};
          std::memcpy(&index, instructions.data() + offset + 1uz, sizeof(std::int32_t));
          const ir::FunctionScope* function = routine.scopes[static_cast<std::size_t>(index)];

          if (function->emittedOffset == std::numeric_limits<std::size_t>::max())
          {
               const auto mangled = MangleFunction(*function);
               this->linkerForwardedRelocations.emplace(ByteOffset(offset + routine.emittedOffset),
                                                        Relocation{
                                                             .symbolName = mangled,
                                                             .apply = ApplyImportLambda,
                                                             .applyOutputSize = 2uz,
                                                             .isIndirect = function->isDllImportExport,
                                                        }); // Linker pass handles that, hopefully

               RegisterFunctionImport(*function, mangled);

               continue;
          }

          const std::int32_t displacement = static_cast<std::int32_t>(function->emittedOffset) -
                                            static_cast<std::int32_t>(offset + routine.emittedOffset) - 5;
          std::memcpy(instructions.data() + offset + 1uz, &displacement, sizeof(std::int32_t));
     }
     for (auto patch : this->_functionAddressPatches)
     {
          patch.instructionOffset += routine.emittedOffset;
          this->_pendingFunctionAddressPatches.push_back(patch);
     }
     for (const auto& patch : this->_jumpPatches)
     {
          const auto label = this->_labelOffsets.find(patch.labelId);
          runtime_assert(label != this->_labelOffsets.end(), "Jump to a label that was never emitted");
          runtime_assert(patch.instructionOffset + patch.length <= instructions.size(), "Jump patch out of range");

          const auto displacement =
               static_cast<std::int32_t>(static_cast<std::int64_t>(label->second) -
                                         static_cast<std::int64_t>(patch.instructionOffset + patch.length));
          std::memcpy(instructions.data() + patch.instructionOffset + patch.length - sizeof(std::int32_t),
                      &displacement, sizeof(std::int32_t));
     }
     this->_callPatches.clear();
     this->_functionAddressPatches.clear();
     this->_jumpPatches.clear();
     this->_labelOffsets.clear();
}

void ecpps::codegen::emitters::X8664Emitter::PatchFunctionAddresses(std::vector<std::byte>& instructions)
{
     constexpr auto invalidOffset = std::numeric_limits<std::size_t>::max();
     const auto displacementBetween = [](const std::size_t target, const std::size_t nextInstruction)
     {
          if (target >= nextInstruction)
          {
               const auto distance = target - nextInstruction;
               runtime_assert(distance <= static_cast<std::size_t>(std::numeric_limits<std::int32_t>::max()),
                              "Function address is out of range for RIP-relative addressing");
               return static_cast<std::int32_t>(distance);
          }

          const auto distance = nextInstruction - target;
          const auto minimumMagnitude = static_cast<std::size_t>(std::numeric_limits<std::int32_t>::max()) + 1uz;
          runtime_assert(distance <= minimumMagnitude, "Function address is out of range for RIP-relative addressing");
          if (distance == minimumMagnitude) return std::numeric_limits<std::int32_t>::min();
          return -static_cast<std::int32_t>(distance);
     };
     for (const auto& patch : this->_pendingFunctionAddressPatches)
     {
          runtime_assert(patch.function != nullptr, "Function address references an invalid function");
          if (patch.function == nullptr) continue;
          runtime_assert(patch.instructionOffset <= instructions.size() &&
                              instructions.size() - patch.instructionOffset >= 7uz,
                         "Function address patch is out of range");
          if (patch.function->emittedOffset != invalidOffset)
          {
               const auto displacement =
                    displacementBetween(patch.function->emittedOffset, patch.instructionOffset + 7uz);
               std::memcpy(instructions.data() + patch.instructionOffset + 3, &displacement, sizeof(displacement));
               continue;
          }

          const auto mangled = MangleFunction(*patch.function);
          std::vector<std::byte> instruction(
               instructions.begin() + static_cast<std::ptrdiff_t>(patch.instructionOffset),
               instructions.begin() + static_cast<std::ptrdiff_t>(patch.instructionOffset + 7));
          this->linkerForwardedRelocations.emplace(ByteOffset(patch.instructionOffset),
                                                   Relocation{
                                                        .symbolName = mangled,
                                                        .apply =
                                                             [instruction = std::move(instruction)](bool)
                                                        {
                                                             return instruction;
                                                        },
                                                        .applyOutputSize = 7,
                                                        .relativeOffset = 3,
                                                        .kind = RelocationKind::FunctionAddress,
                                                   });

          RegisterFunctionImport(*patch.function, mangled);
     }
     this->_pendingFunctionAddressPatches.clear();
}

void ecpps::codegen::emitters::X8664Emitter::PatchStrings(std::vector<std::byte>& instructions,
                                                          std::vector<StringPatch> stringPatches,
                                                          const AssemblyContext& asmContext, const Routine& routine)
{
     this->stringRelocation.reserve(stringPatches.size());
     for (const auto& patch : stringPatches)
     {
          const auto index = asmContext.GetStringOffset(patch.string);
          std::memcpy(&instructions[patch.instructionOffset + 3], &index, sizeof(std::uint32_t));
          this->stringRelocation.push_back(patch.instructionOffset + routine.emittedOffset + 3);
     }
}
