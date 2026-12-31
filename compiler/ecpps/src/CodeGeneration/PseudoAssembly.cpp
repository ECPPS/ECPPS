#include "PseudoAssembly.h"
#include <RuntimeAssert.h>
#include <Shared/Diagnostics.h>
#include <TypeSystem/TypeBase.h>
#include <algorithm>
#include <atomic>
#include <format>
#include <ranges>
#include <utility>
#include <variant>
#include "../Execution/IR.h"
#include "../Execution/Operations.h"
#include "../Execution/Procedural.h"
#include "../Machine/ABI.h"
#include "../Machine/Encoders/API/Aggregate.h"
#include "AbstractNodes.h"
#include "Execution/NodeBase.h"
#include "Nodes.h"
#include "Optimiser/TargetPipeline.h"
#include "Optimiser/passes/deadCode.h"
#include "Shared/Error.h"
#include "Shared/RangeCompat.h"

using ecpps::codegen::Routine;

static bool HasUnsupportedIndirectClassResultLocation(const ecpps::ir::FunctionScope& scope,
                                                      const ecpps::abi::api::PlatformBase& platform)
{
     if (!scope.returnsByPointer || !ecpps::typeSystem::IsClass(scope.returnType)) return false;
     const auto plan = ecpps::abi::api::ClassReturnPassing(platform, scope.returnType);
     if (plan.kind != ecpps::abi::api::AggregatePassingKind::Indirect &&
         plan.kind != ecpps::abi::api::AggregatePassingKind::Memory)
          return false;
     return platform.IndirectClassResultAddress().location !=
            ecpps::abi::api::AggregateResultAddressLocation::FirstIntegerArgument;
}

static bool HasUnsupportedExternalClassArgument(const ecpps::ir::FunctionScope::Parameter& parameter,
                                                const ecpps::abi::api::PlatformBase& platform)
{
     if (!ecpps::typeSystem::IsClass(parameter.type)) return false;
     const auto plan = ecpps::abi::api::ClassArgumentPassing(platform, parameter.type);
     return plan.kind != ecpps::abi::api::AggregatePassingKind::Indirect &&
            !ecpps::abi::api::IsSingleIntegerRegister(plan, parameter.type->Size());
}

static bool HasUnsupportedExternalClassABI(const ecpps::ir::FunctionScope& scope,
                                           const ecpps::abi::api::PlatformBase& platform)
{
     if (scope.returnsByPointer && ecpps::typeSystem::IsClass(scope.returnType))
     {
          const auto plan = ecpps::abi::api::ClassReturnPassing(platform, scope.returnType);
          if (plan.kind == ecpps::abi::api::AggregatePassingKind::Unsupported ||
              (plan.kind == ecpps::abi::api::AggregatePassingKind::Direct &&
               !ecpps::abi::api::IsSingleIntegerRegister(plan, scope.returnType->Size())))
               return true;
     }

     return std::ranges::any_of(scope.parameters,
                                [&platform](const ecpps::ir::FunctionScope::Parameter& parameter)
                                {
                                     return HasUnsupportedExternalClassArgument(parameter, platform);
                                });
}

#ifdef __clang__
[[clang::no_sanitize("address")]]
#endif
std::unordered_map<std::string, std::string> ecpps::codegen::g_functionImports{};

constexpr bool IsAligned(const std::size_t value, const std::size_t alignment)
{
     return (value & (alignment - 1)) == 0;
}

static ecpps::ir::abstract::ConditionCode ToConditionCode(const ecpps::ir::ComparisonPredicate predicate)
{
     using enum ecpps::ir::ComparisonPredicate;
     using ecpps::ir::abstract::ConditionCode;
     switch (predicate)
     {
     case Equal: return ConditionCode::Equal;
     case NotEqual: return ConditionCode::NotEqual;
     case SignedLess: return ConditionCode::Less;
     case SignedLessEqual: return ConditionCode::LessEqual;
     case SignedGreater: return ConditionCode::Greater;
     case SignedGreaterEqual: return ConditionCode::GreaterEqual;
     case UnsignedLess: return ConditionCode::Below;
     case UnsignedLessEqual: return ConditionCode::BelowEqual;
     case UnsignedGreater: return ConditionCode::Above;
     case UnsignedGreaterEqual: return ConditionCode::AboveEqual;
     }
     throw TracedException("Unmapped comparison predicate");
}

std::uint32_t ecpps::codegen::AssemblyContext::ReserveNextStringEntry(void) noexcept
{
     static std::atomic<std::uint32_t> next = 0;
     return next.fetch_add(1, std::memory_order::relaxed);
}

std::size_t ecpps::codegen::ParsingContext::CallFunctionIndex(const ir::FunctionScope* contextPointer)
{
     std::size_t foundIndex{};
     for (const auto* pointer : this->functionUsageTable)
     {
          if (pointer == contextPointer) return foundIndex;
          foundIndex++;
     }
     this->functionUsageTable.push_back(contextPointer);
     return foundIndex;
}

void ecpps::codegen::ParsingContext::ParseNode(const ir::NodeBase* node)
{
     if (node == nullptr) return;
     try
     {
          switch (node->Kind())
          {
          case ecpps::ir::NodeKind::Allocate:
          {
               const auto* allocationNode = dynamic_cast<const ecpps::ir::AllocationNode*>(node);
               runtime_assert(allocationNode != nullptr, "Allocate node was not an allocation!");
               this->ParseAllocateNode(*allocationNode);
          }
          break;
          case ecpps::ir::NodeKind::Return:
          {
               const auto* returnNode = dynamic_cast<const ecpps::ir::SSAReturnNode*>(node);
               runtime_assert(returnNode != nullptr, "Return node was not a return!");
               this->ParseReturnNode(*returnNode);
          }
          break;
          case ecpps::ir::NodeKind::Store:
          {
               if (const auto* storeIntNode = dynamic_cast<const ecpps::ir::SSAStoreIntegerNode*>(node);
                   storeIntNode != nullptr)
               {
                    this->ParseStoreIntNode(*storeIntNode);
                    return;
               }
               if (const auto* arrayStoreNode = dynamic_cast<const ecpps::ir::SSAArrayStoreNode*>(node);
                   arrayStoreNode != nullptr)
               {
                    this->ParseArrayStoreNode(*arrayStoreNode);
                    return;
               }
               if (const auto* indirectStoreNode = dynamic_cast<const ecpps::ir::SSAIndirectStoreNode*>(node);
                   indirectStoreNode != nullptr)
               {
                    this->ParseIndirectStoreNode(*indirectStoreNode);
                    return;
               }
               const auto* storeNode = dynamic_cast<const ecpps::ir::SSAStoreNode*>(node);
               runtime_assert(storeNode != nullptr, "Store node was not a store!");
               this->ParseStoreNode(*storeNode);
          }
          break;
          case ecpps::ir::NodeKind::Integer:
          {
               const auto* intNode = dynamic_cast<const ecpps::ir::SSAImmNode*>(node);
               runtime_assert(intNode != nullptr, "Integer node was not an immediate!");
               this->ParseIntNode(*intNode);
          }
          break;
          case ecpps::ir::NodeKind::Addition:
          {
               const auto* addNode = dynamic_cast<const ecpps::ir::SSAAddNode*>(node);
               runtime_assert(addNode != nullptr, "Addition node was not an addition!");
               this->ParseAddNode(*addNode);
          }
          break;
          case ecpps::ir::NodeKind::Subtraction:
          {
               const auto* subNode = dynamic_cast<const ecpps::ir::SSASubNode*>(node);
               runtime_assert(subNode != nullptr, "Subtraction node was not a subtraction!");
               this->ParseSubNode(*subNode);
          }
          break;
          case ecpps::ir::NodeKind::LeftBitShift:
          {
               const auto* leftShiftNode = dynamic_cast<const ecpps::ir::SSALeftShiftNode*>(node);
               runtime_assert(leftShiftNode != nullptr, "Addition node was not a left-shift!");
               this->ParseLeftShiftNode(*leftShiftNode);
          }
          break;
          case ecpps::ir::NodeKind::RightBitShift:
          {
               const auto* rightShiftNode = dynamic_cast<const ecpps::ir::SSARightShiftNode*>(node);
               runtime_assert(rightShiftNode != nullptr, "Addition node was not a right-shift!");
               this->ParseRightShiftNode(*rightShiftNode);
          }
          break;
          case ecpps::ir::NodeKind::Load:
          {
               const auto* loadNode = dynamic_cast<const ecpps::ir::SSALoadNode*>(node);
               runtime_assert(loadNode != nullptr, "Load node was not a load!");
               this->ParseLoadNode(*loadNode);
          }
          break;
          case ecpps::ir::NodeKind::Or:
          {
               const auto* orNode = dynamic_cast<const ecpps::ir::SSABinOrNode*>(node);
               runtime_assert(orNode != nullptr, "Or node was not an or!");
               this->ParseBinOrNode(*orNode);
          }
          break;
          case ecpps::ir::NodeKind::And:
          {
               const auto* andNode = dynamic_cast<const ecpps::ir::SSABinAndNode*>(node);
               runtime_assert(andNode != nullptr, "And node was not an and!");
               this->ParseBinAndNode(*andNode);
          }
          break;
          case ecpps::ir::NodeKind::Xor:
          {
               const auto* xorNode = dynamic_cast<const ecpps::ir::SSABinXorNode*>(node);
               runtime_assert(xorNode != nullptr, "Xor node was not a xor!");
               this->ParseBinXorNode(*xorNode);
          }
          break;
          case ecpps::ir::NodeKind::BitwiseNot:
          {
               const auto* complementNode = dynamic_cast<const ecpps::ir::SSABitwiseNotNode*>(node);
               runtime_assert(complementNode != nullptr, "Complement node was not a complement!");
               this->ParseBitwiseNotNode(*complementNode);
          }
          break;
          case ecpps::ir::NodeKind::Multiplication:
          {
               const auto* mul = dynamic_cast<const ecpps::ir::SSAMulNode*>(node);
               runtime_assert(mul != nullptr, "Invalid node type!");
               this->ParseMultiplicationNode(*mul);
          }
          break;
          case ecpps::ir::NodeKind::Division:
          {
               const auto* div = dynamic_cast<const ecpps::ir::SSADivNode*>(node);
               runtime_assert(div != nullptr, "Invalid node type!");
               this->ParseDivisionNode(*div);
          }
          break;
          case ecpps::ir::NodeKind::ArithmeticNegation:
          {
               const auto* negNode = dynamic_cast<const ecpps::ir::SSAArithmeticNegationNode*>(node);
               runtime_assert(negNode != nullptr, "Arithmetic negation node was not an arithmetic negation!");
               this->ParseArithmeticNegationNode(*negNode);
          }
          break;
          case ecpps::ir::NodeKind::Convert:
          {
               const auto* convertNode = dynamic_cast<const ecpps::ir::SSAConvertNode*>(node);
               runtime_assert(convertNode != nullptr, "Integral conversion was not a conversion!");
               this->ParseConvertNode(*convertNode);
          }
          break;
          case ecpps::ir::NodeKind::Call:
          {
               const auto* callNode = dynamic_cast<const ecpps::ir::SSACallNode*>(node);
               runtime_assert(callNode != nullptr, "Call node was not a call!");
               this->ParseCallNode(*callNode);
          }
          break;
          case ecpps::ir::NodeKind::IncomingParameter:
          {
               const auto* paramNode = dynamic_cast<const ecpps::ir::ParameterNode*>(node);
               runtime_assert(paramNode != nullptr, "Invalid node type!");
               this->ParseParameterStoreNode(*paramNode);
          }
          break;
          case ecpps::ir::NodeKind::PointerConversion:
          {
               if (const auto* decayNode = dynamic_cast<const ecpps::ir::SSAPointerConvertFromDecayNode*>(node))
               {
                    this->ParsePointerConvertNode(*decayNode);
               }
               else if (const auto* convertNode = dynamic_cast<const ecpps::ir::SSAPointerConvertNode*>(node))
               {
                    this->ParsePointerConvertNode(*convertNode);
               }
               else
               {
                    runtime_assert(false, "Pointer conversion was not a conversion!");
               }
          }
          break;
          case ecpps::ir::NodeKind::AddressOf:
          {
               const auto* addressOfNode = dynamic_cast<const ecpps::ir::SSAAddressOfNode*>(node);
               runtime_assert(addressOfNode != nullptr, "Address-of was not an address-of!");
               this->ParseAddressOfNode(*addressOfNode);
          }
          break;
          case ecpps::ir::NodeKind::FunctionAddress:
          {
               const auto* functionAddressNode = dynamic_cast<const ecpps::ir::SSAFunctionAddressNode*>(node);
               runtime_assert(functionAddressNode != nullptr, "Function address was not a function address!");
               this->ParseFunctionAddressNode(*functionAddressNode);
          }
          break;
          case ecpps::ir::NodeKind::Label:
          {
               if (const auto* gotoNode = dynamic_cast<const ecpps::ir::SSAGotoNode*>(node))
               {
                    this->ParseGotoNode(*gotoNode);
                    break;
               }
               const auto* labelNode = dynamic_cast<const ecpps::ir::SSALabelNode*>(node);
               runtime_assert(labelNode != nullptr, "Not a label!");
               this->ParseLabelNode(*labelNode);
          }
          break;
          case ecpps::ir::NodeKind::Jump:
          {
               const auto* gotoNode = dynamic_cast<const ecpps::ir::SSAGotoNode*>(node);
               runtime_assert(gotoNode != nullptr, "Jump node was not a jump!");
               this->ParseGotoNode(*gotoNode);
          }
          break;
          case ecpps::ir::NodeKind::Compare:
          {
               const auto* compareNode = dynamic_cast<const ecpps::ir::SSACompareNode*>(node);
               runtime_assert(compareNode != nullptr, "Compare node was not a compare!");
               this->ParseCompareNode(*compareNode);
          }
          break;
          case ecpps::ir::NodeKind::Branch:
          {
               const auto* branchNode = dynamic_cast<const ecpps::ir::SSABranchNode*>(node);
               runtime_assert(branchNode != nullptr, "Branch node was not a branch!");
               this->ParseBranchNode(*branchNode);
          }
          break;
          case ecpps::ir::NodeKind::Unreachable:
               this->instructions.push_back({.type = ir::abstract::VirtualInstructionType::Unreachable});
               break;
          case ecpps::ir::NodeKind::Dereference:
          {
               const auto* indirect = dynamic_cast<const ecpps::ir::SSADerefNode*>(node);
               runtime_assert(indirect != nullptr, "Dereference node was not a dereference!");
               this->ParseDereferenceNode(*indirect);
          }
          break;
          default:
               this->diagnostics.push_back(std::make_unique<diagnostics::TypeError>(
                    std::format("Not implemented: {}", std::to_underlying(node->Kind())), node->Source()));
               break;
          }
     }
     catch (const VirtualNotFoundError& error)
     {
          this->diagnostics.push_back(std::make_unique<diagnostics::TypeError>(
               std::format("See earlier diagnostics [{}]", error.what()), node->Source()));
     }
}
void ecpps::codegen::ParsingContext::ParseReturnNode([[maybe_unused]] const ir::SSAReturnNode& node)
{
     if (!node.HasOperand())
     {
          if (this->currentScope != nullptr && this->currentScope->returnsByPointer &&
              ecpps::abi::api::IsSingleIntegerRegister(
                   ecpps::abi::api::ClassReturnPassing(*this->target->platform, this->currentScope->returnType),
                   this->currentScope->returnType->Size()))
          {
               if (!this->aggregateReturnBufferVirtual.has_value())
               {
                    this->diagnostics.push_back(std::make_unique<diagnostics::TypeError>(
                         "Direct class return has no local result storage", node.Source()));
                    return;
               }
               const auto* resultType = this->currentScope->returnType;
               this->instructions.push_back({
                    .type = ir::abstract::VirtualInstructionType::ReturnAggregate,
                    .operands =
                         {
                              ir::abstract::VirtualRegister{*this->aggregateReturnBufferVirtual},
                              ir::abstract::VirtualRegister{resultType->Width()},
                         },
               });
               return;
          }
          if (this->currentScope != nullptr && this->currentScope->returnsByPointer &&
              this->target->platform->IndirectClassResultAddress().addressEchoedInIntegerReturnRegister &&
              this->aggregateReturnBufferVirtual.has_value())
          {
               this->instructions.push_back({
                    .type = ir::abstract::VirtualInstructionType::Return,
                    .operands = {ir::abstract::VirtualRegister{*this->aggregateReturnBufferVirtual}},
               });
               return;
          }
          ir::abstract::VirtualInstruction instruction{
               .type = ir::abstract::VirtualInstructionType::Return,
               .operands = {},
          };
          this->instructions.push_back(instruction);
          return;
     }
     auto ssaSourceIndex = node.Operand()->Index();
     auto virtualSourceIndex = this->virtualRegisterAllocationMap.FindVirtualBySSA(ssaSourceIndex);
     this->DereferenceSSA(ssaSourceIndex);
     ir::abstract::VirtualRegister virtualSource{virtualSourceIndex};

     ir::abstract::VirtualInstruction instruction{
          .type = ir::abstract::VirtualInstructionType::Return,
          .operands = {virtualSource},
     };
     this->instructions.push_back(instruction);
}
void ecpps::codegen::ParsingContext::ParseStoreNode(const ir::SSAStoreNode& node)
{
     auto ssaSourceIndex = node.Src().Index();
     auto ssaTargetIndex = node.Target().Index();

     auto virtualSourceIndex = this->virtualRegisterAllocationMap.FindVirtualBySSA(ssaSourceIndex);
     auto virtualTargetIndex = this->virtualRegisterAllocationMap.FindVirtualBySSA(ssaTargetIndex);
     this->DereferenceSSA(ssaSourceIndex);
     this->DereferenceSSA(ssaTargetIndex);

     ir::abstract::VirtualRegister virtualSource{virtualSourceIndex};
     ir::abstract::VirtualRegister virtualTarget{virtualTargetIndex};

     ir::abstract::VirtualInstruction instruction{
          .type = ir::abstract::VirtualInstructionType::Copy,
          .operands = {virtualTarget, virtualSource},
          .memoryEffect = ir::abstract::MemoryEffect{.access = node.Access(), .isWrite = true},
     };
     this->instructions.push_back(instruction);
}
void ecpps::codegen::ParsingContext::ParseIndirectStoreNode(const ir::SSAIndirectStoreNode& node)
{
     const auto ssaTargetIndex = node.Target().Index();
     const auto ssaSourceIndex = node.Src().Index();
     const auto virtualTargetIndex = this->virtualRegisterAllocationMap.FindVirtualBySSA(ssaTargetIndex);
     const auto virtualSourceIndex = this->virtualRegisterAllocationMap.FindVirtualBySSA(ssaSourceIndex);

     this->DereferenceSSA(ssaTargetIndex);
     this->DereferenceSSA(ssaSourceIndex);

     this->instructions.push_back({
          .type = ir::abstract::VirtualInstructionType::IndirectStore,
          .operands =
               {
                    ir::abstract::VirtualRegister{virtualTargetIndex},
                    ir::abstract::VirtualRegister{virtualSourceIndex},
               },
          .memoryEffect = ir::abstract::MemoryEffect{.access = node.Access(), .isWrite = true},
     });
}
void ecpps::codegen::ParsingContext::ParseStoreIntNode(const ir::SSAStoreIntegerNode& node)
{
     auto ssaIndex = node.Target().Index();
     ir::abstract::VirtualRegister virtualIndex{this->virtualRegisterAllocationMap.FindVirtualBySSA(ssaIndex)};
     ir::abstract::VirtualRegister sourceVirtualised{node.Src()};
     ir::abstract::VirtualInstruction instruction{};
     if (node.IsBoolean())
     {
          instruction.type = node.Src() == 0 ? ir::abstract::VirtualInstructionType::CopyFalse
                                             : ir::abstract::VirtualInstructionType::CopyTrue;
          instruction.operands = {virtualIndex};
     }
     else
     {
          instruction.type = ir::abstract::VirtualInstructionType::CopyInteger;
          instruction.operands = {virtualIndex, sourceVirtualised};
     }
     instruction.memoryEffect = ir::abstract::MemoryEffect{.access = node.Access(), .isWrite = true};
     this->instructions.push_back(instruction);
}
void ecpps::codegen::ParsingContext::ParseArrayStoreNode(const ir::SSAArrayStoreNode& node)
{
     const auto* arrayNode = dynamic_cast<const ir::IntegerArrayNode*>(&node.ArrayNode());
     if (arrayNode == nullptr)
     {
          this->diagnostics.push_back(
               std::make_unique<diagnostics::TypeError>("Unsupported aggregate store source", node.Source()));
          return;
     }

     const auto elementSize = arrayNode->Type()->Size();
     const auto& values = arrayNode->Values();
     const std::size_t totalSize = values.size() * elementSize;
     if (totalSize == 0) return;

     const ir::abstract::VirtualRegister virtualTarget{
          this->virtualRegisterAllocationMap.FindVirtualBySSA(node.Target().Index()),
     };

     if (!typeSystem::IsBoolean(arrayNode->Type()) && std::ranges::all_of(values,
                                                                          [](const std::uint32_t value)
                                                                          {
                                                                               return value == 0;
                                                                          }))
     {
          this->instructions.push_back({
               .type = ir::abstract::VirtualInstructionType::ZeroMemory,
               .operands = {virtualTarget, ir::abstract::VirtualRegister{totalSize}},
          });
          return;
     }

     runtime_assert(this->assembly != nullptr, "String pool is unavailable while lowering an aggregate store");

     std::vector<Byte> bytes{};
     bytes.reserve(totalSize);
     for (const auto value : values)
     {
          if (typeSystem::IsBoolean(arrayNode->Type()))
          {
               target->encoder->AppendBoolean(bytes, value != 0);
               continue;
          }
          for (std::size_t byteIndex = 0; byteIndex < elementSize; byteIndex++)
               bytes.push_back(byteIndex < 4 ? static_cast<Byte>((value >> (byteIndex * 8)) & 0xFFu)
                                             : static_cast<Byte>(0));
     }

     const auto stringIndex = this->assembly->AddString(bytes);

     this->instructions.push_back({
          .type = ir::abstract::VirtualInstructionType::CopyFromData,
          .operands =
               {
                    virtualTarget,
                    ir::abstract::VirtualRegister{static_cast<std::size_t>(stringIndex.indexInTable)},
                    ir::abstract::VirtualRegister{static_cast<std::size_t>(stringIndex.offset)},
                    ir::abstract::VirtualRegister{totalSize},
               },
     });
}
void ecpps::codegen::ParsingContext::ParseAddNode(const ir::SSAAddNode& node)
{
     auto ssaLeftIndex = node.Left().Index();
     auto ssaRightIndex = node.Right().Index();
     auto ssaResultIndex = node.Result().Index();

     auto virtualLeftIndex = this->virtualRegisterAllocationMap.FindVirtualBySSA(ssaLeftIndex);
     auto virtualRightIndex = this->virtualRegisterAllocationMap.FindVirtualBySSA(ssaRightIndex);
     auto& describedLeft = this->virtualRegisterAllocationMap.GetDescriptorFromVirtual(virtualLeftIndex);
     [[maybe_unused]] const auto rightWidth =
          this->virtualRegisterAllocationMap.GetDescriptorFromVirtual(virtualRightIndex).width;

     auto width = describedLeft.width;

     runtime_assert(width == rightWidth,
                    std::format("Addition operands have different widths ({} and {} bits; SSA registers {} and {})",
                                width, rightWidth, ssaLeftIndex, ssaRightIndex));

     ir::abstract::VirtualRegister allocatedIndex(
          this->AllocateVirtual(ssaResultIndex, width, AllocationDescriptor::Type::Temporary));

     this->DereferenceSSA(ssaLeftIndex);
     this->DereferenceSSA(ssaRightIndex);

     ir::abstract::VirtualRegister virtualLeft{virtualLeftIndex};
     ir::abstract::VirtualRegister virtualRight{virtualRightIndex};

     ir::abstract::VirtualInstruction instruction{
          .type = ir::abstract::VirtualInstructionType::Add,
          .operands = {allocatedIndex, virtualLeft, virtualRight},
     };
     this->instructions.push_back(instruction);
}
void ecpps::codegen::ParsingContext::ParseSubNode(const ir::SSASubNode& node)
{
     auto ssaLeftIndex = node.Left().Index();
     auto ssaRightIndex = node.Right().Index();
     auto ssaResultIndex = node.Result().Index();

     auto virtualLeftIndex = this->virtualRegisterAllocationMap.FindVirtualBySSA(ssaLeftIndex);
     auto virtualRightIndex = this->virtualRegisterAllocationMap.FindVirtualBySSA(ssaRightIndex);
     auto& describedLeft = this->virtualRegisterAllocationMap.GetDescriptorFromVirtual(virtualLeftIndex);

     auto width = describedLeft.width;

     runtime_assert(width == this->virtualRegisterAllocationMap.GetDescriptorFromVirtual(virtualRightIndex).width,
                    "Widths don't match while getting a common width");

     ir::abstract::VirtualRegister allocatedIndex(
          this->AllocateVirtual(ssaResultIndex, width, AllocationDescriptor::Type::Temporary));

     this->DereferenceSSA(ssaLeftIndex);
     this->DereferenceSSA(ssaRightIndex);

     ir::abstract::VirtualRegister virtualLeft{virtualLeftIndex};
     ir::abstract::VirtualRegister virtualRight{virtualRightIndex};

     ir::abstract::VirtualInstruction instruction{
          .type = ir::abstract::VirtualInstructionType::Sub,
          .operands = {allocatedIndex, virtualLeft, virtualRight},
     };
     this->instructions.push_back(instruction);
}
void ecpps::codegen::ParsingContext::ParseLeftShiftNode(const ir::SSALeftShiftNode& node)
{
     auto ssaLeftIndex = node.Left().Index();
     auto ssaRightIndex = node.Right().Index();
     auto ssaResultIndex = node.Result().Index();

     auto virtualLeftIndex = this->virtualRegisterAllocationMap.FindVirtualBySSA(ssaLeftIndex);
     auto virtualRightIndex = this->virtualRegisterAllocationMap.FindVirtualBySSA(ssaRightIndex);
     auto& describedLeft = this->virtualRegisterAllocationMap.GetDescriptorFromVirtual(virtualLeftIndex);

     auto width = describedLeft.width;

     runtime_assert(width == this->virtualRegisterAllocationMap.GetDescriptorFromVirtual(virtualRightIndex).width,
                    "Widths don't match while getting a common width");

     ir::abstract::VirtualRegister allocatedIndex(
          this->AllocateVirtual(ssaResultIndex, width, AllocationDescriptor::Type::Temporary));

     this->DereferenceSSA(ssaLeftIndex);
     this->DereferenceSSA(ssaRightIndex);

     ir::abstract::VirtualRegister virtualLeft{virtualLeftIndex};
     ir::abstract::VirtualRegister virtualRight{virtualRightIndex};

     ir::abstract::VirtualInstruction instruction{
          .type = ir::abstract::VirtualInstructionType::LeftShift,
          .operands = {allocatedIndex, virtualLeft, virtualRight},
     };
     this->instructions.push_back(instruction);
}
void ecpps::codegen::ParsingContext::ParseRightShiftNode(const ir::SSARightShiftNode& node)
{
     auto ssaLeftIndex = node.Left().Index();
     auto ssaRightIndex = node.Right().Index();
     auto ssaResultIndex = node.Result().Index();

     auto virtualLeftIndex = this->virtualRegisterAllocationMap.FindVirtualBySSA(ssaLeftIndex);
     auto virtualRightIndex = this->virtualRegisterAllocationMap.FindVirtualBySSA(ssaRightIndex);
     auto& describedLeft = this->virtualRegisterAllocationMap.GetDescriptorFromVirtual(virtualLeftIndex);

     auto width = describedLeft.width;

     runtime_assert(width == this->virtualRegisterAllocationMap.GetDescriptorFromVirtual(virtualRightIndex).width,
                    "Widths don't match while getting a common width");

     ir::abstract::VirtualRegister allocatedIndex(
          this->AllocateVirtual(ssaResultIndex, width, AllocationDescriptor::Type::Temporary));

     this->DereferenceSSA(ssaLeftIndex);
     this->DereferenceSSA(ssaRightIndex);

     ir::abstract::VirtualRegister virtualLeft{virtualLeftIndex};
     ir::abstract::VirtualRegister virtualRight{virtualRightIndex};

     ir::abstract::VirtualInstruction instruction{
          .type = ir::abstract::VirtualInstructionType::RightShift,
          .operands = {allocatedIndex, virtualLeft, virtualRight},
     };
     this->instructions.push_back(instruction);
}
void ecpps::codegen::ParsingContext::ParseBinOrNode(const ir::SSABinOrNode& node)
{
     auto ssaLeftIndex = node.Left().Index();
     auto ssaRightIndex = node.Right().Index();
     auto ssaResultIndex = node.Result().Index();

     auto virtualLeftIndex = this->virtualRegisterAllocationMap.FindVirtualBySSA(ssaLeftIndex);
     auto virtualRightIndex = this->virtualRegisterAllocationMap.FindVirtualBySSA(ssaRightIndex);
     auto& describedLeft = this->virtualRegisterAllocationMap.GetDescriptorFromVirtual(virtualLeftIndex);

     auto width = describedLeft.width;

     runtime_assert(width == this->virtualRegisterAllocationMap.GetDescriptorFromVirtual(virtualRightIndex).width,
                    "Widths don't match while getting a common width");

     ir::abstract::VirtualRegister allocatedIndex(
          this->AllocateVirtual(ssaResultIndex, width, AllocationDescriptor::Type::Temporary));

     this->DereferenceSSA(ssaLeftIndex);
     this->DereferenceSSA(ssaRightIndex);

     ir::abstract::VirtualRegister virtualLeft{virtualLeftIndex};
     ir::abstract::VirtualRegister virtualRight{virtualRightIndex};

     ir::abstract::VirtualInstruction instruction{
          .type = ir::abstract::VirtualInstructionType::BinaryOr,
          .operands = {allocatedIndex, virtualLeft, virtualRight},
     };
     this->instructions.push_back(instruction);
}
void ecpps::codegen::ParsingContext::ParseBinAndNode(const ir::SSABinAndNode& node)
{
     auto ssaLeftIndex = node.Left().Index();
     auto ssaRightIndex = node.Right().Index();
     auto ssaResultIndex = node.Result().Index();

     auto virtualLeftIndex = this->virtualRegisterAllocationMap.FindVirtualBySSA(ssaLeftIndex);
     auto virtualRightIndex = this->virtualRegisterAllocationMap.FindVirtualBySSA(ssaRightIndex);
     auto& describedLeft = this->virtualRegisterAllocationMap.GetDescriptorFromVirtual(virtualLeftIndex);

     auto width = describedLeft.width;

     runtime_assert(width == this->virtualRegisterAllocationMap.GetDescriptorFromVirtual(virtualRightIndex).width,
                    "Widths don't match while getting a common width");

     ir::abstract::VirtualRegister allocatedIndex(
          this->AllocateVirtual(ssaResultIndex, width, AllocationDescriptor::Type::Temporary));

     this->DereferenceSSA(ssaLeftIndex);
     this->DereferenceSSA(ssaRightIndex);

     ir::abstract::VirtualRegister virtualLeft{virtualLeftIndex};
     ir::abstract::VirtualRegister virtualRight{virtualRightIndex};

     ir::abstract::VirtualInstruction instruction{
          .type = ir::abstract::VirtualInstructionType::BinaryAnd,
          .operands = {allocatedIndex, virtualLeft, virtualRight},
     };
     this->instructions.push_back(instruction);
}
void ecpps::codegen::ParsingContext::ParseBinXorNode(const ir::SSABinXorNode& node)
{

     auto ssaLeftIndex = node.Left().Index();
     auto ssaRightIndex = node.Right().Index();
     auto ssaResultIndex = node.Result().Index();

     auto virtualLeftIndex = this->virtualRegisterAllocationMap.FindVirtualBySSA(ssaLeftIndex);
     auto virtualRightIndex = this->virtualRegisterAllocationMap.FindVirtualBySSA(ssaRightIndex);
     auto& describedLeft = this->virtualRegisterAllocationMap.GetDescriptorFromVirtual(virtualLeftIndex);

     auto width = describedLeft.width;

     runtime_assert(width == this->virtualRegisterAllocationMap.GetDescriptorFromVirtual(virtualRightIndex).width,
                    "Widths don't match while getting a common width");

     ir::abstract::VirtualRegister allocatedIndex(
          this->AllocateVirtual(ssaResultIndex, width, AllocationDescriptor::Type::Temporary));

     this->DereferenceSSA(ssaLeftIndex);
     this->DereferenceSSA(ssaRightIndex);

     ir::abstract::VirtualRegister virtualLeft{virtualLeftIndex};
     ir::abstract::VirtualRegister virtualRight{virtualRightIndex};

     ir::abstract::VirtualInstruction instruction{
          .type = ir::abstract::VirtualInstructionType::BinaryXor,
          .operands = {allocatedIndex, virtualLeft, virtualRight},
     };
     this->instructions.push_back(instruction);
}
void ecpps::codegen::ParsingContext::ParseBitwiseNotNode(const ir::SSABitwiseNotNode& node)
{

     auto ssaOperandIndex = node.Operand().Index();
     auto ssaResultIndex = node.Result().Index();

     auto virtualOperandIndex = this->virtualRegisterAllocationMap.FindVirtualBySSA(ssaOperandIndex);
     auto& describedLeft = this->virtualRegisterAllocationMap.GetDescriptorFromVirtual(virtualOperandIndex);

     auto width = describedLeft.width;

     ir::abstract::VirtualRegister allocatedIndex(
          this->AllocateVirtual(ssaResultIndex, width, AllocationDescriptor::Type::Temporary));

     this->DereferenceSSA(ssaOperandIndex);

     ir::abstract::VirtualRegister virtualOperand{virtualOperandIndex};

     ir::abstract::VirtualInstruction instruction{
          .type = ir::abstract::VirtualInstructionType::BitwiseNot,
          .operands = {allocatedIndex, virtualOperand},
     };
     this->instructions.push_back(instruction);
}
void ecpps::codegen::ParsingContext::ParseMultiplicationNode(const ir::SSAMulNode& node)
{
     auto ssaLeftIndex = node.Left().Index();
     auto ssaRightIndex = node.Right().Index();
     auto ssaResultIndex = node.Result().Index();

     auto virtualLeftIndex = this->virtualRegisterAllocationMap.FindVirtualBySSA(ssaLeftIndex);
     auto virtualRightIndex = this->virtualRegisterAllocationMap.FindVirtualBySSA(ssaRightIndex);
     auto& describedLeft = this->virtualRegisterAllocationMap.GetDescriptorFromVirtual(virtualLeftIndex);

     auto width = describedLeft.width;

     runtime_assert(width == this->virtualRegisterAllocationMap.GetDescriptorFromVirtual(virtualRightIndex).width,
                    "Widths don't match while getting a common width");

     ir::abstract::VirtualRegister allocatedIndex(
          this->AllocateVirtual(ssaResultIndex, width, AllocationDescriptor::Type::Temporary));

     this->DereferenceSSA(ssaLeftIndex);
     this->DereferenceSSA(ssaRightIndex);

     ir::abstract::VirtualRegister virtualLeft{virtualLeftIndex};
     ir::abstract::VirtualRegister virtualRight{virtualRightIndex};

     ir::abstract::VirtualInstruction instruction{
          .type = ir::abstract::VirtualInstructionType::Multiplication,
          .operands = {allocatedIndex, virtualLeft, virtualRight},
     };
     this->instructions.push_back(instruction);
}
void ecpps::codegen::ParsingContext::ParseDivisionNode(const ir::SSADivNode& node)
{
     auto ssaLeftIndex = node.Left().Index();
     auto ssaRightIndex = node.Right().Index();
     auto ssaResultIndex = node.Result().Index();

     auto virtualLeftIndex = this->virtualRegisterAllocationMap.FindVirtualBySSA(ssaLeftIndex);
     auto virtualRightIndex = this->virtualRegisterAllocationMap.FindVirtualBySSA(ssaRightIndex);
     auto& describedLeft = this->virtualRegisterAllocationMap.GetDescriptorFromVirtual(virtualLeftIndex);

     auto width = describedLeft.width;

     runtime_assert(width == this->virtualRegisterAllocationMap.GetDescriptorFromVirtual(virtualRightIndex).width,
                    "Widths don't match while getting a common width");

     ir::abstract::VirtualRegister allocatedIndex(
          this->AllocateVirtual(ssaResultIndex, width, AllocationDescriptor::Type::Temporary));

     this->DereferenceSSA(ssaLeftIndex);
     this->DereferenceSSA(ssaRightIndex);

     ir::abstract::VirtualRegister virtualLeft{virtualLeftIndex};
     ir::abstract::VirtualRegister virtualRight{virtualRightIndex};

     ir::abstract::VirtualInstruction instruction{
          .type = ir::abstract::VirtualInstructionType::Division,
          .operands = {allocatedIndex, virtualLeft, virtualRight},
     };
     this->instructions.push_back(instruction);
}
void ecpps::codegen::ParsingContext::ParseArithmeticNegationNode(const ir::SSAArithmeticNegationNode& node)
{
     auto ssaOperandIndex = node.Operand().Index();
     auto ssaResultIndex = node.Result().Index();

     auto virtualOperandIndex = this->virtualRegisterAllocationMap.FindVirtualBySSA(ssaOperandIndex);
     auto& describedLeft = this->virtualRegisterAllocationMap.GetDescriptorFromVirtual(virtualOperandIndex);

     auto width = describedLeft.width;

     ir::abstract::VirtualRegister allocatedIndex(
          this->AllocateVirtual(ssaResultIndex, width, AllocationDescriptor::Type::Temporary));

     this->DereferenceSSA(ssaOperandIndex);

     ir::abstract::VirtualRegister virtualOperand{virtualOperandIndex};

     ir::abstract::VirtualInstruction instruction{
          .type = ir::abstract::VirtualInstructionType::ArithmeticNegate,
          .operands = {allocatedIndex, virtualOperand},
     };
     this->instructions.push_back(instruction);
}
void ecpps::codegen::ParsingContext::ParseConvertNode(const ir::SSAConvertNode& node)
{
     auto ssaSourceIndex = node.Src().Index();
     auto ssaResultIndex = node.Result().Index();

     auto virtualSourceIndex = this->virtualRegisterAllocationMap.FindVirtualBySSA(ssaSourceIndex);
     auto& describedSource = this->virtualRegisterAllocationMap.GetDescriptorFromVirtual(virtualSourceIndex);

     [[maybe_unused]] auto width = describedSource.width;

     const auto targetSize = node.Result().Width();

     runtime_assert(width == this->virtualRegisterAllocationMap.GetDescriptorFromVirtual(virtualSourceIndex).width,
                    "Sizes don't match while getting a common size");

     ir::abstract::VirtualRegister allocatedIndex(
          this->AllocateVirtual(ssaResultIndex, targetSize, AllocationDescriptor::Type::Temporary));

     this->DereferenceSSA(ssaSourceIndex);

     ir::abstract::VirtualRegister virtualOperand{virtualSourceIndex};
     ir::abstract::VirtualInstructionType type = ir::abstract::VirtualInstructionType::Copy;

     switch (node.Type())
     {
     case ir::ConversionType::BooleanToInteger:
     {
          using enum ir::abstract::VirtualInstructionType;
          const ir::abstract::VirtualRegister one{
               AllocateSyntheticVirtual(targetSize, node.Result().AlignmentRequirement(),
                                        AllocationDescriptor::Type::Temporary),
          };
          const ir::abstract::VirtualRegister zero{
               AllocateSyntheticVirtual(targetSize, node.Result().AlignmentRequirement(),
                                        AllocationDescriptor::Type::Temporary),
          };
          instructions.push_back({.type = CopyInteger, .operands = {one, ir::abstract::VirtualRegister{1}}});
          instructions.push_back({.type = CopyInteger, .operands = {zero, ir::abstract::VirtualRegister{0}}});
          instructions.push_back({.type = Select, .operands = {allocatedIndex, virtualOperand, one, zero}});
          return;
     }
     case ecpps::ir::ConversionType::Reinterpret: type = ir::abstract::VirtualInstructionType::Reinterpret; break;
     case ecpps::ir::ConversionType::SignExtendAndReinterpret:
          type = ir::abstract::VirtualInstructionType::SignExtendAndReinterpret;
          break;
     case ecpps::ir::ConversionType::ZeroExtendAndReinterpret:
          type = ir::abstract::VirtualInstructionType::ZeroExtendAndReinterpret;
          break;
     case ecpps::ir::ConversionType::SignExtension: type = ir::abstract::VirtualInstructionType::SignExtension; break;
     case ecpps::ir::ConversionType::ZeroExtension: type = ir::abstract::VirtualInstructionType::ZeroExtension; break;
     case ecpps::ir::ConversionType::Truncate: type = ir::abstract::VirtualInstructionType::Truncate; break;
     }

     ir::abstract::VirtualInstruction instruction{
          .type = type,
          .operands = {allocatedIndex, virtualOperand},
     };
     this->instructions.push_back(instruction);
}
void ecpps::codegen::ParsingContext::ParseLoadNode(const ir::SSALoadNode& node)
{
     auto ssaSourceIndex = node.Address().Index();
     auto ssaResultIndex = node.Result().Index();

     auto virtualSourceIndex = this->virtualRegisterAllocationMap.FindVirtualBySSA(ssaSourceIndex);

     const auto width = node.Result().Width();

     const auto allocationType =
          node.Access().isAggregate ? AllocationDescriptor::Type::Allocation : AllocationDescriptor::Type::Temporary;
     ir::abstract::VirtualRegister allocatedIndex(this->AllocateVirtual(ssaResultIndex, width, allocationType));

     this->DereferenceSSA(ssaSourceIndex);

     ir::abstract::VirtualRegister virtualSource{virtualSourceIndex};

     ir::abstract::VirtualInstruction instruction{
          .type = ir::abstract::VirtualInstructionType::Copy,
          .operands = {allocatedIndex, virtualSource},
          .memoryEffect = ir::abstract::MemoryEffect{.access = node.Access(), .isWrite = false},
     };
     this->instructions.push_back(instruction);
}
void ecpps::codegen::ParsingContext::ParseAllocateNode(const ir::AllocationNode& node)
{
     const auto index =
          this->AllocateVirtual(node.Node().Index(), node.Node().Width(), AllocationDescriptor::Type::Allocation);
     this->target->registerMap->SetStorageSize(index, node.Node().StorageSize());
     this->target->registerMap->SetAlignment(index, node.Node().AlignmentRequirement());
}
void ecpps::codegen::ParsingContext::ParseIntNode(const ir::SSAImmNode& node)
{
     auto width = node.Result().Width();

     auto ssaIndex = node.Result().Index();

     ir::abstract::VirtualRegister virtualIndex{
          this->AllocateVirtual(ssaIndex, width, AllocationDescriptor::Type::Temporary),
     };
     if (node.IsBoolean())
     {
          using enum ir::abstract::VirtualInstructionType;
          instructions.push_back({.type = node.Value() ? CopyTrue : CopyFalse, .operands = {virtualIndex}});
          return;
     }
     ir::abstract::VirtualRegister sourceVirtualised{node.Value()};
     ir::abstract::VirtualInstruction instruction{
          .type = ir::abstract::VirtualInstructionType::CopyInteger,
          .operands = {virtualIndex, sourceVirtualised},
     };
     this->instructions.push_back(instruction);
}
void ecpps::codegen::ParsingContext::ParseCallNode(const ir::SSACallNode& node)
{
     const auto& functionScope = node.Function();
     if (HasUnsupportedIndirectClassResultLocation(functionScope, *this->target->platform) ||
         ((functionScope.isExtern || functionScope.isDllImportExport) &&
          HasUnsupportedExternalClassABI(functionScope, *this->target->platform)))
     {
          this->diagnostics.push_back(std::make_unique<diagnostics::TypeError>(
               "The selected target ABI has no implemented lowering for this class-by-value signature", node.Source()));
          return;
     }
     const auto cleanupOwner = this->target->platform->ClassArgumentCleanup();
     if ((node.AbiCleanupKind() == ir::ABICleanupKind::ByValueParameter &&
          cleanupOwner == abi::api::ClassArgumentCleanupOwner::Caller) ||
         (node.AbiCleanupKind() == ir::ABICleanupKind::ByValueArgument &&
          cleanupOwner == abi::api::ClassArgumentCleanupOwner::Callee))
          return;
     const auto callIndex = CallFunctionIndex(&node.Function());
     const bool hasResultBuffer = node.Function().returnsByPointer && typeSystem::IsClass(node.Function().returnType);
     const bool directAggregateReturn =
          hasResultBuffer &&
          ecpps::abi::api::IsSingleIntegerRegister(
               ecpps::abi::api::ClassReturnPassing(*this->target->platform, node.Function().returnType),
               node.Function().returnType->Size());
     std::optional<ir::abstract::VirtualRegister> aggregateResultBuffer{};

     std::size_t nextIndex{};
     for (const auto& argument : node.Arguments())
     {
          const auto argumentIndex = nextIndex++;
          if (directAggregateReturn && argumentIndex == 0)
          {
               aggregateResultBuffer = ir::abstract::VirtualRegister{
                    this->virtualRegisterAllocationMap.FindVirtualBySSA(argument->Index()),
               };
               continue;
          }
          auto ssaTargetIndex = argument->Index();

          auto virtualSourceIndex = this->virtualRegisterAllocationMap.FindVirtualBySSA(ssaTargetIndex);

          ir::abstract::VirtualRegister virtualTarget{virtualSourceIndex};

          ir::abstract::VirtualInstruction instruction{
               .type = ir::abstract::VirtualInstructionType::PassArgument,
               .operands =
                    {
                         ir::abstract::VirtualRegister{callIndex},
                         virtualTarget,
                         ir::abstract::VirtualRegister{
                              argumentIndex - static_cast<std::size_t>(directAggregateReturn),
                         },
                    },
          };
          this->instructions.push_back(instruction);
     }

     if (directAggregateReturn)
     {
          if (!aggregateResultBuffer.has_value())
          {
               this->diagnostics.push_back(std::make_unique<diagnostics::TypeError>(
                    "Direct class return call has no result storage", node.Source()));
               return;
          }
          std::vector<ir::abstract::VirtualRegister> operands{
               ir::abstract::VirtualRegister{callIndex},
               *aggregateResultBuffer,
          };
          if (node.IsIndirect())
               operands.push_back(ir::abstract::VirtualRegister{
                    this->virtualRegisterAllocationMap.FindVirtualBySSA(node.FunctionPointer().Index()),
               });
          this->instructions.push_back({
               .type = ir::abstract::VirtualInstructionType::CallWithAggregateResult,
               .operands = std::move(operands),
          });
          return;
     }

     if (node.HasResult())
     {
          auto width = node.Result().Width();
          auto ssaIndex = node.Result().Index();

          ir::abstract::VirtualRegister virtualIndex{
               this->AllocateVirtual(ssaIndex, width, AllocationDescriptor::Type::Temporary),
          };
          ir::abstract::VirtualRegister sourceVirtualised{callIndex};
          ir::abstract::VirtualInstruction instruction{
               .type = ir::abstract::VirtualInstructionType::CallWithResult,
               .operands = {virtualIndex, sourceVirtualised},
          };
          if (node.IsIndirect())
               instruction.operands.push_back(ir::abstract::VirtualRegister{
                    this->virtualRegisterAllocationMap.FindVirtualBySSA(node.FunctionPointer().Index()),
               });
          this->instructions.push_back(instruction);
          return;
     }

     ir::abstract::VirtualRegister sourceVirtualised{callIndex};
     ir::abstract::VirtualInstruction instruction{
          .type = ir::abstract::VirtualInstructionType::Call,
          .operands = {sourceVirtualised},
     };
     if (node.IsIndirect())
          instruction.operands.push_back(ir::abstract::VirtualRegister{
               this->virtualRegisterAllocationMap.FindVirtualBySSA(node.FunctionPointer().Index()),
          });
     this->instructions.push_back(instruction);
}

void ecpps::codegen::ParsingContext::ParseParameterStoreNode(const ir::ParameterNode& node)
{
     auto ssaTargetIndex = node.Result()->Index();
     const auto parameterIndex = static_cast<std::size_t>(node.Index());

     auto virtualSourceIndex = this->virtualRegisterAllocationMap.FindVirtualBySSA(ssaTargetIndex);

     ir::abstract::VirtualRegister virtualTarget{virtualSourceIndex};
     const auto* scope = node.GetFunctionScope();
     const bool hasResultBuffer = scope->returnsByPointer && typeSystem::IsClass(scope->returnType);
     const bool directAggregateReturn =
          hasResultBuffer && ecpps::abi::api::IsSingleIntegerRegister(
                                  ecpps::abi::api::ClassReturnPassing(*this->target->platform, scope->returnType),
                                  scope->returnType->Size());
     const std::size_t hiddenResultParameterCount = static_cast<std::size_t>(directAggregateReturn);
     const auto functionIndex = this->CallFunctionIndex(node.GetFunctionScope());

     if (directAggregateReturn && parameterIndex == 0)
     {
          const auto* classType = scope->returnType->CastTo<typeSystem::ClassType>();
          runtime_assert(classType != nullptr, "Direct aggregate return type is not a class");
          const auto objectVirtualIndex = this->AllocateSyntheticVirtual(classType->Width(), classType->Alignment(),
                                                                         AllocationDescriptor::Type::Allocation);
          const ir::abstract::VirtualRegister objectVirtual{objectVirtualIndex};
          const auto pointerVirtualIndex =
               this->AllocateSyntheticVirtual(abi::ABI::Current().PointerSize() * typeSystem::CharWidth,
                                              abi::ABI::Current().PointerSize(), AllocationDescriptor::Type::Temporary);
          const ir::abstract::VirtualRegister pointerVirtual{pointerVirtualIndex};
          this->aggregateReturnBufferVirtual = virtualTarget.index;
          this->instructions.push_back(
               {.type = ir::abstract::VirtualInstructionType::AddressOf, .operands = {pointerVirtual, objectVirtual}});
          this->instructions.push_back(
               {.type = ir::abstract::VirtualInstructionType::Copy, .operands = {virtualTarget, pointerVirtual}});
          return;
     }

     if (hasResultBuffer && parameterIndex == 0) this->aggregateReturnBufferVirtual = virtualTarget.index;

     const auto physicalParameterIndex = parameterIndex - hiddenResultParameterCount;
     const bool hasThisPointer = scope->memberClassInfo != nullptr && !scope->isStatic;
     const auto explicitParameterIndex = physicalParameterIndex - static_cast<std::size_t>(hasThisPointer);
     if (physicalParameterIndex >= static_cast<std::size_t>(hasThisPointer) &&
         explicitParameterIndex < scope->parameters.size())
     {
          const auto* type = scope->parameters[explicitParameterIndex].type;
          if (ecpps::abi::api::IsSingleIntegerRegister(
                   ecpps::abi::api::ClassArgumentPassing(*this->target->platform, type), type->Size()))
          {
               const auto* classType = type->CastTo<typeSystem::ClassType>();
               runtime_assert(classType != nullptr, "Direct aggregate parameter type is not a class");
               const auto objectVirtualIndex = this->AllocateSyntheticVirtual(
                    classType->Width(), classType->Alignment(), AllocationDescriptor::Type::Allocation);
               const ir::abstract::VirtualRegister objectVirtual{objectVirtualIndex};
               const auto pointerVirtualIndex = this->AllocateSyntheticVirtual(
                    abi::ABI::Current().PointerSize() * typeSystem::CharWidth, abi::ABI::Current().PointerSize(),
                    AllocationDescriptor::Type::Temporary);
               const ir::abstract::VirtualRegister pointerVirtual{pointerVirtualIndex};
               this->instructions.push_back({
                    .type = ir::abstract::VirtualInstructionType::CopyParameter,
                    .operands =
                         {
                              ir::abstract::VirtualRegister{functionIndex},
                              objectVirtual,
                              ir::abstract::VirtualRegister{physicalParameterIndex},
                              ir::abstract::VirtualRegister{1},
                         },
               });
               this->instructions.push_back({
                    .type = ir::abstract::VirtualInstructionType::AddressOf,
                    .operands = {pointerVirtual, objectVirtual},
               });
               this->instructions.push_back(
                    {.type = ir::abstract::VirtualInstructionType::Copy, .operands = {virtualTarget, pointerVirtual}});
               return;
          }
     }

     ir::abstract::VirtualInstruction instruction{
          .type = ir::abstract::VirtualInstructionType::CopyParameter,
          .operands =
               {
                    ir::abstract::VirtualRegister{functionIndex},
                    virtualTarget,
                    ir::abstract::VirtualRegister{physicalParameterIndex},
               },
     };
     this->instructions.push_back(instruction);
}
void ecpps::codegen::ParsingContext::ParsePointerConvertNode(const ir::SSAPointerConvertNode& node)
{
     const auto ssaSourceIndex = node.Src().Index();
     const auto ssaResultIndex = node.Result().Index();
     const auto resultWidth = node.Result().Width();
     runtime_assert(node.Src().Width() == resultWidth, "Pointer conversion changed the pointer width");

     const auto virtualSourceIndex = this->virtualRegisterAllocationMap.FindVirtualBySSA(ssaSourceIndex);
     const ir::abstract::VirtualRegister allocatedIndex(
          this->AllocateVirtual(ssaResultIndex, resultWidth, AllocationDescriptor::Type::Temporary));
     const ir::abstract::VirtualRegister virtualSource{virtualSourceIndex};

     this->DereferenceSSA(ssaSourceIndex);

     ir::abstract::VirtualInstruction instruction{
          .type = ir::abstract::VirtualInstructionType::Copy,
          .operands = {allocatedIndex, virtualSource},
     };
     this->instructions.push_back(instruction);
}

void ecpps::codegen::ParsingContext::ParsePointerConvertNode(const ir::SSAPointerConvertFromDecayNode& node)
{
     const auto ssaResultIndex = node.Result().Index();
     const auto resultWidth = node.Result().Width();

     if (const auto* loadDecayNode = dynamic_cast<const ir::LoadArrayDecayNode*>(&node.DecayNode());
         loadDecayNode != nullptr)
     {
          const auto* allocationRegister = loadDecayNode->GetAllocReg();
          if (allocationRegister == nullptr) throw TracedException("Array decay has no allocation register");

          const auto ssaSourceIndex = allocationRegister->Index();
          const auto virtualSourceIndex = this->virtualRegisterAllocationMap.FindVirtualBySSA(ssaSourceIndex);

          ir::abstract::VirtualRegister allocatedIndex(
               this->AllocateVirtual(ssaResultIndex, resultWidth, AllocationDescriptor::Type::Temporary));

          this->DereferenceSSA(ssaSourceIndex);

          ir::abstract::VirtualRegister virtualSource{virtualSourceIndex};

          ir::abstract::VirtualInstruction instruction{
               .type = ir::abstract::VirtualInstructionType::AddressOf,
               .operands = {allocatedIndex, virtualSource},
          };
          this->instructions.push_back(instruction);
          return;
     }

     if (const auto* temporaryDecayNode = dynamic_cast<const ir::TemporaryIntegerArrayDecayNode*>(&node.DecayNode());
         temporaryDecayNode != nullptr)
     {
          runtime_assert(this->assembly != nullptr, "String pool is unavailable while lowering array decay");

          const auto& arrayNode = temporaryDecayNode;
          const auto elementSize = arrayNode->Type()->Size();

          std::vector<Byte> bytes{};
          bytes.reserve(arrayNode->Values().size() * elementSize);
          for (const auto value : arrayNode->Values())
          {
               for (std::size_t byteIndex = 0; byteIndex < elementSize; byteIndex++)
                    bytes.push_back(static_cast<Byte>((value >> (byteIndex * 8)) & 0xFFu));
          }

          const auto stringIndex = this->assembly->AddString(bytes);

          ir::abstract::VirtualRegister allocatedIndex(
               this->AllocateVirtual(ssaResultIndex, resultWidth, AllocationDescriptor::Type::Temporary));
          ir::abstract::VirtualRegister tableIndex{static_cast<std::size_t>(stringIndex.indexInTable)};
          ir::abstract::VirtualRegister tableOffset{static_cast<std::size_t>(stringIndex.offset)};

          ir::abstract::VirtualInstruction instruction{
               .type = ir::abstract::VirtualInstructionType::LoadStringAddress,
               .operands = {allocatedIndex, tableIndex, tableOffset},
          };
          this->instructions.push_back(instruction);
          return;
     }

     this->diagnostics.push_back(
          std::make_unique<diagnostics::TypeError>("Unsupported array-to-pointer conversion source", node.Source()));
}
void ecpps::codegen::ParsingContext::ParseAddressOfNode(const ir::SSAAddressOfNode& node)
{
     const auto* resultRegister = &node.Result();
     const auto* operandRegister = &node.Operand();

     const auto virtualResultIndex =
          AllocateVirtual(resultRegister->Index(), resultRegister->Width(), ir::abstract::AllocationClass::Temporary);
     const auto virtualSourceIndex = this->virtualRegisterAllocationMap.FindVirtualBySSA(operandRegister->Index());

     ir::abstract::VirtualRegister virtualResult{virtualResultIndex};
     ir::abstract::VirtualRegister virtualSource{virtualSourceIndex};

     ir::abstract::VirtualInstruction instruction{
          .type = ir::abstract::VirtualInstructionType::AddressOf,
          .operands = {virtualResult, virtualSource},
     };
     this->instructions.push_back(instruction);
}

void ecpps::codegen::ParsingContext::ParseFunctionAddressNode(const ir::SSAFunctionAddressNode& node)
{
     const auto resultIndex =
          this->AllocateVirtual(node.Result().Index(), node.Result().Width(), AllocationDescriptor::Type::Temporary);
     const auto functionIndex = this->CallFunctionIndex(node.Function().get());
     this->instructions.push_back({
          .type = ir::abstract::VirtualInstructionType::LoadFunctionAddress,
          .operands = {ir::abstract::VirtualRegister{resultIndex}, ir::abstract::VirtualRegister{functionIndex}},
     });
}

std::size_t ecpps::codegen::ParsingContext::LabelId(const std::string& name)
{
     const auto [it, inserted] = this->labelIds.try_emplace(name, this->nextLabelId);
     if (inserted) this->nextLabelId++;
     return it->second;
}
void ecpps::codegen::ParsingContext::PlaceLabel(const std::size_t id)
{
     this->instructions.push_back(
          {.type = ir::abstract::VirtualInstructionType::Label, .operands = {ir::abstract::VirtualRegister{id}}});
}
void ecpps::codegen::ParsingContext::EmitJump(const std::size_t id)
{
     this->instructions.push_back({
          .type = ir::abstract::VirtualInstructionType::UnconditionalJump,
          .operands = {ir::abstract::VirtualRegister{id}},
     });
}
void ecpps::codegen::ParsingContext::EmitCompareAndJump(const ir::abstract::ConditionCode cc,
                                                        const ir::abstract::VirtualRegister lhs,
                                                        const ir::abstract::VirtualRegister rhs, const std::size_t id)
{
     this->instructions.push_back({
          .type = ir::abstract::VirtualInstructionType::CompareAndJump,
          .operands =
               {
                    lhs,
                    rhs,
                    ir::abstract::VirtualRegister{static_cast<std::size_t>(cc)},
                    ir::abstract::VirtualRegister{id},
               },
     });
}

void ecpps::codegen::ParsingContext::ParseLabelNode(const ir::SSALabelNode& node)
{
     const auto id = this->LabelId(std::string{node.Name()});
     if (!this->definedLabels.insert(id).second)
     {
          this->diagnostics.push_back(std::make_unique<diagnostics::TypeError>(
               std::format("Duplicate label '{}'", node.Name()), node.Source()));
          return;
     }
     this->PlaceLabel(id);
}
void ecpps::codegen::ParsingContext::ParseGotoNode(const ir::SSAGotoNode& node)
{
     const auto id = this->LabelId(std::string{node.Name()});
     this->gotoReferences.try_emplace(id, &node);
     this->EmitJump(id);
}

void ecpps::codegen::ParsingContext::ParseDereferenceNode(const ir::SSADerefNode& node)
{
     const auto* resultRegister = &node.Result();
     const auto* operandRegister = &node.Ptr();

     const auto allocationType = node.Access().isAggregate ? ir::abstract::AllocationClass::Allocation
                                                           : ir::abstract::AllocationClass::Temporary;
     const auto virtualResultIndex = AllocateVirtual(resultRegister->Index(), resultRegister->Width(), allocationType);
     const auto virtualSourceIndex = this->virtualRegisterAllocationMap.FindVirtualBySSA(operandRegister->Index());

     ir::abstract::VirtualRegister virtualResult{virtualResultIndex};
     ir::abstract::VirtualRegister virtualSource{virtualSourceIndex};

     ir::abstract::VirtualInstruction instruction{
          .type = ir::abstract::VirtualInstructionType::Indirection,
          .operands = {virtualResult, virtualSource},
          .memoryEffect = ir::abstract::MemoryEffect{.access = node.Access(), .isWrite = false},
     };
     this->instructions.push_back(instruction);
}
std::size_t ecpps::codegen::ParsingContext::ControlFlowTarget(const ir::abstract::VirtualInstruction& instruction)
{
     using Type = ir::abstract::VirtualInstructionType;
     if (instruction.type == Type::UnconditionalJump) return instruction.operands[0].index;
     if (instruction.type == Type::CompareAndJump) return instruction.operands[3].index;
     return std::numeric_limits<std::size_t>::max();
}

std::size_t ecpps::codegen::ParsingContext::SkipControlFlowLabels(
     const std::vector<ir::abstract::VirtualInstruction>& code, const std::size_t count, const std::size_t index)
{
     const auto indexes = std::views::iota(index, count);
     const auto result =
          std::ranges::find_if_not(indexes,
                                   [&code](const auto i)
                                   {
                                        return code[i].type == ir::abstract::VirtualInstructionType::Label;
                                   });
     return result == indexes.end() ? count : *result;
}

void ecpps::codegen::ParsingContext::FinaliseControlFlow(bool optimiseDeadJumps)
{
     using Type = ir::abstract::VirtualInstructionType;
     constexpr auto None = std::numeric_limits<std::size_t>::max();
     constexpr auto MaximumPasses = 8uz;
     constexpr auto MaximumJumpHops = 32uz;

     std::ranges::for_each(this->gotoReferences,
                           [this](const auto& reference)
                           {
                                const auto& [id, node] = reference;
                                if (!this->definedLabels.contains(id))
                                     this->diagnostics.push_back(std::make_unique<diagnostics::TypeError>(
                                          std::format("Undefined label '{}'", node->Name()), node->Source()));
                           });

     if (!optimiseDeadJumps)
     {
          std::erase_if(this->instructions,
                        [this](const auto& instruction)
                        {
                             const auto t = ControlFlowTarget(instruction);
                             return t != None && !this->definedLabels.contains(t);
                        });
          return;
     }

     auto& code = this->instructions;
     bool hasChanged = true;
     auto pass = 0uz;

     ecpps::detail::ForEachWhile(
          [&]
          {
               return hasChanged && pass < MaximumPasses;
          },
          [&]
          {
               pass++;
               hasChanged = false;
               const auto count = code.size();
               const auto indexes = std::views::iota(0uz, count);

               std::unordered_map<std::size_t, std::size_t> position{};
               std::ranges::for_each(indexes,
                                     [&](const auto i)
                                     {
                                          if (code[i].type == Type::Label) position[code[i].operands[0].index] = i;
                                     });

               std::vector<bool> dead(count, false);

               std::ranges::for_each(indexes,
                                     [&](const auto i)
                                     {
                                          const auto original = ControlFlowTarget(code[i]);
                                          if (original == None) return;
                                          if (!position.contains(original))
                                          {
                                               dead[i] = true;
                                               return;
                                          }

                                          auto targetIndex = original;
                                          auto hops = 0uz;
                                          bool canFollow = true;

                                          ecpps::detail::ForEachWhile(
                                               [&]
                                               {
                                                    return canFollow && hops < MaximumJumpHops;
                                               },
                                               [&]
                                               {
                                                    hops++;
                                                    const auto next =
                                                         SkipControlFlowLabels(code, count, position.at(targetIndex));
                                                    if (next >= count || code[next].type != Type::UnconditionalJump)
                                                    {
                                                         canFollow = false;
                                                         return;
                                                    }

                                                    const auto onward = ControlFlowTarget(code[next]);
                                                    if (onward == targetIndex || !position.contains(onward))
                                                    {
                                                         canFollow = false;
                                                         return;
                                                    }

                                                    targetIndex = onward;
                                               });

                                          if (targetIndex == original) return;
                                          code[i].operands[code[i].type == Type::UnconditionalJump ? 0uz : 3uz] =
                                               ir::abstract::VirtualRegister{targetIndex};
                                          hasChanged = true;
                                     });

               std::ranges::for_each(indexes,
                                     [&](const auto i)
                                     {
                                          const auto targetIndex = ControlFlowTarget(code[i]);
                                          if (targetIndex == None || dead[i]) return;

                                          const auto labels = std::views::iota(i + 1, count) |
                                                              std::views::take_while(
                                                                   [&code](const auto j)
                                                                   {
                                                                        return code[j].type == Type::Label;
                                                                   });

                                          dead[i] =
                                               std::ranges::any_of(labels,
                                                                   [&](const auto j)
                                                                   {
                                                                        return code[j].operands[0].index == targetIndex;
                                                                   });
                                     });

               std::unordered_map<std::size_t, std::size_t> references{};
               std::ranges::for_each(indexes,
                                     [&](const auto i)
                                     {
                                          if (dead[i]) return;
                                          const auto target = ControlFlowTarget(code[i]);
                                          if (target != None) references[target]++;
                                     });

               bool unreachable = false;
               std::ranges::for_each(indexes,
                                     [&](const auto i)
                                     {
                                          if (code[i].type == Type::Label)
                                          {
                                               if (!references.contains(code[i].operands[0].index)) dead[i] = true;
                                               else
                                                    unreachable = false;
                                               return;
                                          }

                                          if (unreachable) dead[i] = true;
                                          if (dead[i]) return;

                                          if (code[i].type == Type::Return || code[i].type == Type::UnconditionalJump ||
                                              code[i].type == Type::Unreachable)
                                               unreachable = true;
                                     });

               auto write = 0uz;
               std::ranges::for_each(indexes,
                                     [&](const auto read)
                                     {
                                          if (dead[read])
                                          {
                                               hasChanged = true;
                                               return;
                                          }

                                          if (write != read) code[write] = std::move(code[read]);
                                          write++;
                                     });
               code.erase(code.begin() + static_cast<std::ptrdiff_t>(write), code.end());
          });
}

std::size_t ecpps::codegen::ParsingContext::AllocateVirtual(const std::size_t ssaIndex, const std::size_t width,
                                                            AllocationDescriptor::Type type)
{
     const auto virtualIndex = this->virtualRegisterAllocationMap.EmplaceAllocate(ssaIndex, width, type);
     this->target->registerMap->Describe(virtualIndex, width, type);
     return virtualIndex;
}

std::size_t ecpps::codegen::ParsingContext::AllocateSyntheticVirtual(const std::size_t width,
                                                                     const std::size_t alignment,
                                                                     AllocationDescriptor::Type type)
{
     const auto virtualIndex = this->virtualRegisterAllocationMap.EmplaceAllocateSynthetic(width, type);
     this->target->registerMap->Describe(virtualIndex, width, type);
     this->target->registerMap->SetAlignment(virtualIndex, alignment);
     return virtualIndex;
}

void ecpps::codegen::ParsingContext::DereferenceSSA(const std::size_t ssaIndex)
{
     if (this->target->registerMap->DereferenceRegister(ssaIndex) != 0) return;

     this->virtualRegisterAllocationMap.ReleaseSSA(ssaIndex);
}

static Routine CompileRoutine(ecpps::codegen::AssemblyContext& context, const ecpps::ir::ProcedureNode& node,
                              ecpps::abi::api::Target* target,
                              std::vector<ecpps::diagnostics::DiagnosticsMessage>& diagnostics, bool optimiseJumps)
{
     auto& currentAbi = ecpps::abi::ABI::Current();

     std::vector<const ecpps::ir::FunctionCallNode*> allFunctionCalls;

     for (const auto* call : allFunctionCalls)
     {
          [[maybe_unused]] const auto& function = *call->Function();
     }

     for (const auto& decl : node.Locals())
     {
          if (!std::holds_alternative<ecpps::ir::Variable>(decl.local)) continue;
          const auto& variableDecl = std::get<ecpps::ir::Variable>(decl.local);

          [[maybe_unused]] const auto& type = variableDecl.type;
     }

     ecpps::codegen::ParsingContext parseContext(currentAbi);
     parseContext.target = target;
     parseContext.assembly = &context;
     parseContext.currentScope = node.Scope();
     if (HasUnsupportedIndirectClassResultLocation(*node.Scope(), *target->platform) ||
         ((node.Scope()->isExtern || node.Scope()->isDllImportExport) &&
          HasUnsupportedExternalClassABI(*node.Scope(), *target->platform)))
          parseContext.diagnostics.push_back(std::make_unique<ecpps::diagnostics::TypeError>(
               "The selected target ABI has no implemented lowering for this class-by-value signature",
               node.Scope()->source));

     const auto& body = node.Body();
     for (std::size_t index = 0; index < body.size(); index++)
     {
          if (const auto* compare = dynamic_cast<const ecpps::ir::SSACompareNode*>(body[index].get());
              compare && compare->Result().UseCount() == 1 && index + 1 < body.size())
          {
               if (const auto* branch = dynamic_cast<const ecpps::ir::SSABranchNode*>(body[index + 1].get());
                   branch && &branch->Condition() == &compare->Result())
               {
                    parseContext.ParseCompareNode(*compare, branch);
                    index++;
                    continue;
               }
          }
          parseContext.ParseNode(body[index].get());
     }
     parseContext.FinaliseControlFlow(optimiseJumps);

     ecpps::detail::AppendRange(diagnostics, parseContext.diagnostics | std::views::as_rvalue);

     const auto parameters = node.ParameterList() |
                             std::views::transform(
                                  [](const ecpps::ir::FunctionScope::Parameter& parameter)
                                  {
                                       return parameter.type;
                                  }) |
                             ecpps::detail::ToVector;
     const auto* functionScope = node.Scope();
     const auto mangledName =
          functionScope->memberClassInfo != nullptr
               ? ecpps::abi::ABI::MangleMemberName(
                      node.Linkage(), node.Name(), node.CallingConvention(), node.ReturnType(), parameters,
                      functionScope->memberClassInfo->QualifiedScope(), functionScope->memberFunctionInfo)
               : ecpps::abi::ABI::MangleName(node.Linkage(), node.Name(), node.CallingConvention(), node.ReturnType(),
                                             parameters, node.NamespacePath());

     return Routine(std::move(parseContext.instructions), mangledName, std::vector<ecpps::ir::abstract::Instruction>{},
                    parseContext.functionUsageTable, node.Scope(), parseContext.functionUsageTable);
}

void ecpps::codegen::Compile(AssemblyContext& context, CompilerConfig& config, SourceFile& source,
                             const std::vector<ecpps::ir::NodePointer>& intermediateRepresentation,
                             ecpps::abi::api::Target* target)
{
     ir::CreateReferenceMap(*target->registerMap, intermediateRepresentation);

     for (const auto& node : intermediateRepresentation)
     {
          auto* procedure = dynamic_cast<ecpps::ir::ProcedureNode*>(node.get());
          if (procedure == nullptr) continue;

          target->registerMap->Reset();
          ir::CreateReferenceMap(*target->registerMap, procedure->Body()); // per routine, not global

          auto routine = CompileRoutine(context, *procedure, target, source.diagnostics.diagnosticsList,
                                        config.optimisations.IsEnabled(Optimisation::OptimiseDeadJumps));
          optimisations::OptimiseVirtualInstructions(routine.virtualInstructions, *target->registerMap,
                                                     config.optimisations.IsEnabled(Optimisation::RemoveRedundantMovs),
                                                     config.optimisations.IsEnabled(Optimisation::DeadCodeElimination));
          routine.registerState = *target->registerMap;
          source.compiledRoutines.push_back(std::move(routine));
     }
     config.stringArray = context.GetStringSection();
     ecpps::optimisations::RunRoutineOptimisationPipeline(source.compiledRoutines, *target, config.optimisations,
                                                          config.l1InstructionCacheBytes);
}
void ecpps::codegen::ParsingContext::ParseCompareNode(const ir::SSACompareNode& node, const ir::SSABranchNode* branch)
{
     const auto lhsSsa = node.Left().Index();
     const auto rhsSsa = node.Right().Index();

     const auto lhsVirtual = this->virtualRegisterAllocationMap.FindVirtualBySSA(lhsSsa);
     const auto rhsVirtual = this->virtualRegisterAllocationMap.FindVirtualBySSA(rhsSsa);

     runtime_assert(this->virtualRegisterAllocationMap.GetDescriptorFromVirtual(lhsVirtual).width ==
                         this->virtualRegisterAllocationMap.GetDescriptorFromVirtual(rhsVirtual).width,
                    "Widths don't match in a comparison");

     using ir::abstract::VirtualRegister;
     const auto cc = ToConditionCode(node.Predicate());
     DereferenceSSA(lhsSsa);
     DereferenceSSA(rhsSsa);
     if (branch)
     {
          const auto trueId = LabelId(branch->TrueLabel());
          EmitCompareAndJump(ir::abstract::Invert(cc), VirtualRegister{lhsVirtual}, VirtualRegister{rhsVirtual},
                             LabelId(branch->FalseLabel()));
          EmitJump(trueId);
          return;
     }
     const VirtualRegister result{
          AllocateVirtual(node.Result().Index(), node.Result().Width(), AllocationDescriptor::Type::Temporary),
     };
     instructions.push_back({
          .type = ir::abstract::VirtualInstructionType::CompareValue,
          .operands =
               {
                    result,
                    VirtualRegister{lhsVirtual},
                    VirtualRegister{rhsVirtual},
                    VirtualRegister{static_cast<std::size_t>(cc)},
               },
     });
}

void ecpps::codegen::ParsingContext::ParseBranchNode(const ir::SSABranchNode& node)
{
     using ir::abstract::VirtualRegister;
     const auto& condition = node.Condition();
     const VirtualRegister value{virtualRegisterAllocationMap.FindVirtualBySSA(condition.Index())};
     const VirtualRegister falsity{
          AllocateSyntheticVirtual(condition.Width(), condition.AlignmentRequirement(),
                                   AllocationDescriptor::Type::Temporary),
     };
     instructions.push_back({.type = ir::abstract::VirtualInstructionType::CopyFalse, .operands = {falsity}});
     this->DereferenceSSA(condition.Index());
     const auto trueId = LabelId(node.TrueLabel());
     this->EmitCompareAndJump(ir::abstract::ConditionCode::Equal, value, falsity, LabelId(node.FalseLabel()));
     this->EmitJump(trueId);
}
