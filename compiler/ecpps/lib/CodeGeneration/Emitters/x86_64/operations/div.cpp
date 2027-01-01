#include <Diagnostics/Diagnostics.h>
#include <Parsing/Tokeniser.h>
#include <cstddef>
#include <utility>
#include <variant>
#include <vector>
#include "Backends/x86_64/Core/encoder.h"
#include "Emitters/x86_64/Opcodes.h"
#include "Emitters/x86_64/x86_64.h"

using namespace ecpps::abi::encoders::x8664;
using namespace ecpps::codegen::x86_64;

static std::vector<std::byte> AsmDiv(Width width, RegisterOperand operand)
{
     const auto operandIndex = std::to_underlying(operand.index);

     return GenerateUnaryReg(UnaryOp::Div, width, operandIndex);
}

static std::vector<std::byte> AsmDiv(Width width, MemoryOperand operand)
{
     const auto baseIndex = std::to_underlying(operand.relativeTo);
     const auto offset = operand.offset;

     return GenerateUnaryMem(UnaryOp::Div, width, MemBase(baseIndex, offset));
}

static std::vector<std::byte> AsmDiv(Width width, const Operand& operand)
{
     return std::visit(
          ecpps::OverloadedVisitor{
               [width](const RegisterOperand reg) -> std::vector<std::byte>
               {
                    return AsmDiv(width, reg);
               },
               [width](const MemoryOperand mem) -> std::vector<std::byte>
               {
                    return AsmDiv(width, mem);
               },
               [] [[noreturn]] (const StackOperand&) -> std::vector<std::byte>
               {
                    throw TracedException("unresolved StackOperand: Finalise must run before emission");
               },
               [] [[noreturn]] (const IntegerOperand&) -> std::vector<std::byte>
               {
                    throw TracedException("invalid DIV operand: x86-64 DIV does not accept an immediate operand");
               },
               [] [[noreturn]] (auto&&...) -> std::vector<std::byte>
               {
                    throw TracedException("invalid DIV operand");
               },
          },
          operand);
}

std::vector<std::byte> ecpps::codegen::emitters::X8664Emitter::EmitDiv(const ir::abstract::DynamicBytecode& description)
{
     runtime_assert(description.size() == sizeof(abi::encoders::x8664::DivInstruction), "Invalid div");

     const auto& div = *std::launder(reinterpret_cast<const abi::encoders::x8664::DivInstruction*>(description.data()));

     return AsmDiv(div.width, div.source);
}
