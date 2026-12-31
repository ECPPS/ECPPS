#pragma once

#include <algorithm>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <print>
#include <ranges>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>
#include "Execution/MemoryAccess.h"
#include "Shared/Diagnostics.h"
#include "TypeSystem/TypeBase.h"

namespace ecpps::ir::abstract
{
     enum struct DescriptionType // NOLINT(performance-enum-size)
     {
     };
     enum struct OperandType : std::uint8_t
     {
          Input = 0b01,
          Output = 0b10,
          Both = 0b11,
     };
     enum struct OperandCompatibility : std::uint8_t
     {
          Register = 0b0100,
          Memory = 0b1000,
          Both = 0b1100,
     };
     struct Operand
     {
          explicit constexpr Operand(OperandType type, OperandCompatibility compatibility)
              : _value(std::to_underlying(type) | std::to_underlying(compatibility))
          {
          }
          explicit constexpr Operand(std::uint8_t initial) : _value(initial)
          {
          }
          explicit constexpr Operand() : _value(0)
          {
          }
          [[nodiscard]] constexpr OperandType Type(void) const noexcept
          {
               return static_cast<OperandType>(this->_value & 0b11uz);
          }
          [[nodiscard]] constexpr OperandCompatibility Compatibility(void) const noexcept
          {
               return static_cast<OperandCompatibility>(this->_value & 0b1100uz);
          }

     private:
          std::uint8_t _value;
     };

     using DynamicBytecode = std::vector<std::byte>;
     using EncodedOpcode = std::uint64_t;

     struct MemoryEffect
     {
          MemoryAccess access{};
          bool isWrite{};
     };

     struct Instruction
     {
          EncodedOpcode opcode{};
          DynamicBytecode description{};
          bool isLabelled{};
          std::optional<MemoryEffect> memoryEffect{};
     };
     enum struct ConditionCode : std::uint8_t
     {
          Equal,
          NotEqual,
          Less,
          LessEqual,
          Greater,
          GreaterEqual,
          Below,
          BelowEqual,
          Above,
          AboveEqual,
     };
     [[nodiscard]] constexpr ConditionCode Invert(const ConditionCode c) noexcept
     {
          switch (c)
          {
          case ConditionCode::Equal: return ConditionCode::NotEqual;
          case ConditionCode::NotEqual: return ConditionCode::Equal;
          case ConditionCode::Less: return ConditionCode::GreaterEqual;
          case ConditionCode::LessEqual: return ConditionCode::Greater;
          case ConditionCode::Greater: return ConditionCode::LessEqual;
          case ConditionCode::GreaterEqual: return ConditionCode::Less;
          case ConditionCode::Below: return ConditionCode::AboveEqual;
          case ConditionCode::BelowEqual: return ConditionCode::Above;
          case ConditionCode::Above: return ConditionCode::BelowEqual;
          case ConditionCode::AboveEqual: return ConditionCode::Below;
          }
          std::unreachable();
     }
     enum struct VirtualInstructionType : std::uint32_t // NOLINT(performance-enum-size)
     {
          Copy,
          CopyInteger,
          Add,
          Return,
          Sub,
          LeftShift,
          RightShift,
          BinaryOr,
          BinaryAnd,
          BinaryXor,
          BitwiseNot,
          ArithmeticNegate,
          Reinterpret,              // same width, different sign
          ZeroExtension,            // widening (unsigned)
          SignExtension,            // widening (signed)
          SignExtendAndReinterpret, // widening (unsigned <- signed)
          ZeroExtendAndReinterpret, // widening (signed <- unsigned)
          Truncate,                 // narrowing (signed/unsigned)
          Call,
          CallWithResult,
          CopyParameter,
          PassArgument,
          AddressOf,
          LoadFunctionAddress,
          LoadStringAddress,
          UnconditionalJump,
          Label,
          CopyTrue,
          CopyFalse,
          CompareValue,
          Select,
          CompareAndJump,
          Multiplication,
          ZeroMemory,
          CopyFromData,
          Division,
          Indirection,
          IndirectStore,
          Unreachable,
          ReturnAggregate,
          CallWithAggregateResult,
     };
     constexpr std::string_view ToString(const VirtualInstructionType type)
     {
          switch (type)
          {
          case VirtualInstructionType::Copy: return "copy";
          case VirtualInstructionType::CopyInteger: return "copy-int";
          case VirtualInstructionType::ZeroMemory: return "zero";
          case VirtualInstructionType::CopyFromData: return "copy-blob";
          case VirtualInstructionType::Add: return "add";
          case VirtualInstructionType::Sub: return "sub";
          case VirtualInstructionType::Return: return "return";
          case VirtualInstructionType::LeftShift: return "left-shift";
          case VirtualInstructionType::RightShift: return "right-shift";
          case VirtualInstructionType::BinaryOr: return "bin-or";
          case VirtualInstructionType::BinaryAnd: return "bin-and";
          case VirtualInstructionType::BinaryXor: return "bin-xor";
          case VirtualInstructionType::BitwiseNot: return "compl";
          case VirtualInstructionType::Reinterpret: return "reinterpret";
          case VirtualInstructionType::ZeroExtension: return "zero-extension";
          case VirtualInstructionType::SignExtension: return "sign-extension";
          case VirtualInstructionType::SignExtendAndReinterpret: return "sign-extend-and-reinterpret";
          case VirtualInstructionType::ZeroExtendAndReinterpret: return "zero-extend-and-reinterpret";
          case VirtualInstructionType::Truncate: return "truncate";
          case VirtualInstructionType::Call: return "call";
          case VirtualInstructionType::CallWithResult: return "call+";
          case VirtualInstructionType::CopyParameter: return "copy-param";
          case VirtualInstructionType::PassArgument: return "pass-argument";
          case VirtualInstructionType::ArithmeticNegate: return "negate";
          case VirtualInstructionType::AddressOf: return "address-of";
          case VirtualInstructionType::LoadFunctionAddress: return "function-address";
          case VirtualInstructionType::LoadStringAddress: return "string";
          case VirtualInstructionType::UnconditionalJump: return "jump";
          case VirtualInstructionType::Label: return "label";
          case VirtualInstructionType::CopyTrue: return "true";
          case VirtualInstructionType::CopyFalse: return "false";
          case VirtualInstructionType::CompareValue: return "compare-value";
          case VirtualInstructionType::Select: return "select";
          case VirtualInstructionType::CompareAndJump: return "compare-and-jump";
          case VirtualInstructionType::Multiplication: return "multiply";
          case VirtualInstructionType::Division: return "divide";
          case VirtualInstructionType::Indirection: return "indirect";
          case VirtualInstructionType::IndirectStore: return "indirect-store";
          case VirtualInstructionType::Unreachable: return "unreachable";
          case VirtualInstructionType::ReturnAggregate: return "return-aggregate";
          case VirtualInstructionType::CallWithAggregateResult: return "call-aggregate";
          }
          throw TracedException("control flow");
     }

     struct VirtualRegister
     {
          std::size_t index{};

          [[nodiscard]] constexpr bool operator==(const VirtualRegister other) const noexcept
          {
               return other.index == this->index;
          }
     };
     struct VirtualInstruction
     {
          VirtualInstructionType type{};
          std::vector<VirtualRegister> operands{};
          std::optional<MemoryEffect> memoryEffect{};
     };

     template <typename TInstruction>
     concept VirtualInstructionLike = requires(TInstruction& instruction) {
          instruction.type;
          instruction.operands.size();
     };

     template <typename TCallback>
     concept SourceOperandVisitor =
          std::invocable<TCallback, VirtualRegister&> || std::invocable<TCallback, const VirtualRegister&>;

     constexpr void EmitSourceOperand(VirtualInstructionLike auto& instruction, SourceOperandVisitor auto&& callback,
                                      const std::size_t index)
     {
          if (index < instruction.operands.size()) callback(instruction.operands[index]);
     }

     constexpr void EmitSourceOperandRange(VirtualInstructionLike auto& instruction,
                                           SourceOperandVisitor auto&& callback, const std::size_t first)
     {
          std::ranges::for_each(
               std::views::iota(first, instruction.operands.size()),
               [instructionPointer = &instruction, callbackPointer = &callback](const std::size_t index)
               {
                    EmitSourceOperand(*instructionPointer, *callbackPointer, index);
               });
     }

     constexpr void ForEachSourceOperand(VirtualInstructionLike auto& instruction, SourceOperandVisitor auto&& callback)
     {
          using Type = VirtualInstructionType;
          switch (instruction.type)
          {
          case Type::CompareValue:
               EmitSourceOperand(instruction, callback, 1);
               EmitSourceOperand(instruction, callback, 2);
               return;
          case Type::CopyTrue:
          case Type::CopyFalse:
          case Type::CopyInteger:
          case Type::LoadStringAddress:
          case Type::LoadFunctionAddress:
          case Type::CopyParameter:
          case Type::Label:
          case Type::UnconditionalJump:
          case Type::Unreachable:
          case Type::ZeroMemory:
          case Type::CopyFromData: return;
          case Type::IndirectStore:
          case Type::Return: EmitSourceOperandRange(instruction, callback, 0); return;
          case Type::ReturnAggregate: EmitSourceOperand(instruction, callback, 0); return;
          case Type::PassArgument: EmitSourceOperand(instruction, callback, 1); return;
          case Type::Call:
               if (instruction.operands.size() > 1) EmitSourceOperand(instruction, callback, 1);
               return;
          case Type::CallWithResult:
               if (instruction.operands.size() > 2) EmitSourceOperand(instruction, callback, 2);
               return;
          case Type::CallWithAggregateResult:
               EmitSourceOperand(instruction, callback, 1);
               if (instruction.operands.size() > 2) EmitSourceOperand(instruction, callback, 2);
               return;
          case Type::CompareAndJump:
               EmitSourceOperand(instruction, callback, 0);
               EmitSourceOperand(instruction, callback, 1);
               return;
          default: EmitSourceOperandRange(instruction, callback, 1); return;
          }
     }

     [[nodiscard]] inline std::vector<VirtualRegister> SourceRegistersOf(const VirtualInstruction& instruction)
     {
          std::vector<VirtualRegister> sources{};
          ForEachSourceOperand(instruction,
                               [&sources](const VirtualRegister& source)
                               {
                                    sources.push_back(source);
                               });
          return sources;
     }

     [[nodiscard]] constexpr std::optional<std::size_t> DestinationOperandIndex(
          const VirtualInstruction& instruction) noexcept
     {
          if (instruction.type == VirtualInstructionType::CopyParameter)
               return instruction.operands.size() >= 2 ? std::optional<std::size_t>{1} : std::nullopt;

          switch (instruction.type)
          {
          case VirtualInstructionType::CallWithAggregateResult:
          case VirtualInstructionType::Return:
          case VirtualInstructionType::ReturnAggregate:
          case VirtualInstructionType::Call:
          case VirtualInstructionType::PassArgument:
          case VirtualInstructionType::Label:
          case VirtualInstructionType::UnconditionalJump:
          case VirtualInstructionType::Unreachable:
          case VirtualInstructionType::CompareAndJump: return std::nullopt;
          default: return instruction.operands.empty() ? std::nullopt : std::optional<std::size_t>{0};
          }
     }

     enum struct StateType : std::uint8_t
     {
          Unknown,
          Allocation,
          Impossible,
     };
     enum struct AllocationClass : std::uint8_t // NOLINT
     {
          Locked,
          HotTemporary,
          HotAllocation,
          Temporary,
          Allocation,
          ColdAllocation,

          Invalid = std::numeric_limits<std::uint8_t>::max(),
     };

     struct State
     {
          StateType type = StateType::Unknown;
          DynamicBytecode data;
     };
     struct RegisterData
     {
          std::size_t useCount{};
          std::optional<State> materialised;
          State currentValue{};
          std::size_t width{};
          std::size_t storageSize{};
          AllocationClass allocationClass = AllocationClass::Temporary;

          std::size_t alignmentRequirements = 1;
     };

     template <typename TPossibleRegister>
     concept VirtualRegisterUsable =
          std::same_as<TPossibleRegister, VirtualRegister> || std::unsigned_integral<TPossibleRegister>;

     struct VirtualRegisterMap
     {
          void ReferenceRegister(VirtualRegisterUsable auto reg)
          {
               DataFromRegister(reg).useCount++;
          }
          std::size_t DereferenceRegister(VirtualRegisterUsable auto reg)
          {
               const auto result = --DataFromRegister(reg).useCount;
               if (static_cast<decltype(0z)>(result) < 0)
                    std::println("WARNING: Reference count dropped below 0"); // TODO: ICE? ICW?!
               return result;
          }
          void Reset()
          {
               _map.clear();
          }
          void Materialise(VirtualRegisterUsable auto reg, State&& bytecode)
          {
               DataFromRegister(reg).materialised = std::move(bytecode);
          }
          void Materialise(VirtualRegisterUsable auto reg, const State& bytecode)
          {
               DataFromRegister(reg).materialised = bytecode;
          }
          void ClearMaterialisation(VirtualRegisterUsable auto reg)
          {
               DataFromRegister(reg).materialised = std::nullopt;
          }
          [[nodiscard]] bool IsMaterialised(VirtualRegisterUsable auto reg) const
          {
               return DataFromRegister(reg).materialised.has_value();
          }
          [[nodiscard]] const std::optional<State>& GetMaterialisation(VirtualRegisterUsable auto reg) const
          {
               return DataFromRegister(reg).materialised;
          }

          void UpdateValue(VirtualRegisterUsable auto reg, State&& bytecode)
          {
               DataFromRegister(reg).currentValue = std::move(bytecode);
          }
          void UpdateValue(VirtualRegisterUsable auto reg, const State& bytecode)
          {
               DataFromRegister(reg).currentValue = bytecode;
          }
          [[nodiscard]] const State& GetValue(VirtualRegisterUsable auto reg) const
          {
               return DataFromRegister(reg).currentValue;
          }

          void Describe(VirtualRegisterUsable auto reg, const std::size_t width, const AllocationClass allocationClass)
          {
               auto& data = DataFromRegister(reg);
               data.width = width;
               data.allocationClass = allocationClass;
          }
          [[nodiscard]] std::size_t GetWidth(VirtualRegisterUsable auto reg) const
          {
               return DataFromRegister(reg).width;
          }
          [[nodiscard]] std::size_t GetSize(VirtualRegisterUsable auto reg) const
          {
               const auto storageSize = DataFromRegister(reg).storageSize;
               if (storageSize != 0) return storageSize;
               const auto width = GetWidth(reg);
               const auto charBit = typeSystem::CharWidth;
               return (width + charBit - 1) / charBit;
          }
          void SetStorageSize(VirtualRegisterUsable auto reg, const std::size_t storageSize)
          {
               DataFromRegister(reg).storageSize = storageSize;
          }
          [[nodiscard]] std::size_t GetAlignment(VirtualRegisterUsable auto reg) const
          {
               return DataFromRegister(reg).alignmentRequirements;
          }
          void SetAlignment(VirtualRegisterUsable auto reg, std::size_t newRequirement)
          {
               DataFromRegister(reg).alignmentRequirements = newRequirement;
          }
          [[nodiscard]] AllocationClass GetAllocationClass(VirtualRegisterUsable auto reg) const
          {
               return DataFromRegister(reg).allocationClass;
          }

     private:
          std::unordered_map<std::size_t, RegisterData> _map;

          [[nodiscard]] static constexpr std::size_t IndexFromRegister(VirtualRegisterUsable auto reg)
          {
               if constexpr (std::integral<decltype(reg)>) return reg;
               else
                    return reg.index;
          }
          [[nodiscard]] RegisterData& DataFromRegister(VirtualRegisterUsable auto reg)
          {
               return this->_map[IndexFromRegister(reg)];
          }
          [[nodiscard]] const RegisterData& DataFromRegister(VirtualRegisterUsable auto reg) const
          {
               if (!this->_map.contains(IndexFromRegister(reg))) throw TracedException("Invalid index");
               return this->_map.at(IndexFromRegister(reg));
          }
     };
} // namespace ecpps::ir::abstract
