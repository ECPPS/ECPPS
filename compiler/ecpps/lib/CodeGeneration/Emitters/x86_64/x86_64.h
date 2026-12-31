#pragma once
#include <cstddef>
#include <cstdint>
#include <unordered_map>
#include <vector>
#include <CodeGeneration/CodeEmitter.h>
#include <CodeGeneration/Nodes.h>
#include <Machine/Storage.h>
#include <TypeSystem/TypeBase.h>

namespace ecpps::codegen::emitters
{
     enum struct OperandCombination : std::uint8_t
     {
          RegisterToRegister,
          RegisterToMemory,
          MemoryToRegister,
          ImmediateToRegister,
          ImmediateToMemory,
     };
     struct JumpPatch
     {
          std::size_t instructionOffset{};
          std::size_t length{};
          std::size_t labelId{};
     };
     struct FunctionAddressPatch
     {
          std::size_t instructionOffset{};
          const ir::FunctionScope* function{};
     };

     class X8664Emitter final : public CodeEmitter
     {
     public:
          explicit X8664Emitter(void) : CodeEmitter("x86_64")
          {
               this->stringRelocationSize = abi::dwordSize / typeSystem::CharWidth;
          }

          [[nodiscard]] std::vector<std::byte> EmitInstruction(const ir::abstract::Instruction& instruction) final;
          void PatchCalls(std::vector<std::byte>& instructions, const Routine& routine) final;
          void PatchFunctionAddresses(std::vector<std::byte>& instructions) final;
          void PatchStrings(std::vector<std::byte>& instructions, std::vector<StringPatch> stringPatches,
                            const AssemblyContext& asmContext, const Routine& routine) final;

     private:
          [[nodiscard]] std::vector<std::byte> EmitMov(const ir::abstract::DynamicBytecode& description);
          [[nodiscard]] std::vector<std::byte> EmitAdd(const ir::abstract::DynamicBytecode& description);
          [[nodiscard]] std::vector<std::byte> EmitSub(const ir::abstract::DynamicBytecode& description);
          [[nodiscard]] std::vector<std::byte> EmitRet(const ir::abstract::DynamicBytecode& description);
          [[nodiscard]] std::vector<std::byte> EmitPop(const ir::abstract::DynamicBytecode& description);
          [[nodiscard]] std::vector<std::byte> EmitPush(const ir::abstract::DynamicBytecode& description);
          [[nodiscard]] std::vector<std::byte> EmitLeftShift(const ir::abstract::DynamicBytecode& description);
          [[nodiscard]] std::vector<std::byte> EmitRightShift(const ir::abstract::DynamicBytecode& description);
          [[nodiscard]] std::vector<std::byte> EmitXchg(const ir::abstract::DynamicBytecode& description);
          [[nodiscard]] std::vector<std::byte> EmitBinaryOr(const ir::abstract::DynamicBytecode& description);
          [[nodiscard]] std::vector<std::byte> EmitBinaryAnd(const ir::abstract::DynamicBytecode& description);
          [[nodiscard]] std::vector<std::byte> EmitBinaryXor(const ir::abstract::DynamicBytecode& description);
          [[nodiscard]] std::vector<std::byte> EmitBitwiseNot(const ir::abstract::DynamicBytecode& description);
          [[nodiscard]] std::vector<std::byte> EmitArithmeticNegation(const ir::abstract::DynamicBytecode& description);
          [[nodiscard]] std::vector<std::byte> EmitMovsx(const ir::abstract::DynamicBytecode& description);
          [[nodiscard]] std::vector<std::byte> EmitMovzx(const ir::abstract::DynamicBytecode& description);
          [[nodiscard]] std::vector<std::byte> EmitCall(const ir::abstract::DynamicBytecode& description);
          [[nodiscard]] std::vector<std::byte> EmitFunctionAddress(const ir::abstract::DynamicBytecode& description);
          [[nodiscard]] std::vector<std::byte> EmitLea(const ir::abstract::DynamicBytecode& description);
          [[nodiscard]] std::vector<std::byte> EmitJmp(const ir::abstract::DynamicBytecode& description);
          [[nodiscard]] std::vector<std::byte> EmitLabel(const ir::abstract::DynamicBytecode& description);
          [[nodiscard]] std::vector<std::byte> EmitCmp(const ir::abstract::DynamicBytecode& description);
          [[nodiscard]] std::vector<std::byte> EmitConditional(const ir::abstract::DynamicBytecode& description,
                                                               bool select);
          [[nodiscard]] std::vector<std::byte> EmitJcc(const ir::abstract::DynamicBytecode& description);
          [[nodiscard]] std::vector<std::byte> EmitMul(const ir::abstract::DynamicBytecode& description);
          [[nodiscard]] std::vector<std::byte> EmitDiv(const ir::abstract::DynamicBytecode& description);

          std::vector<std::size_t> _callPatches{};
          std::vector<FunctionAddressPatch> _functionAddressPatches{};
          std::vector<FunctionAddressPatch> _pendingFunctionAddressPatches{};
          std::vector<JumpPatch> _jumpPatches{};
          std::unordered_map<std::size_t, std::size_t> _labelOffsets{};
     };
} // namespace ecpps::codegen::emitters
