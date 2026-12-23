#include "CodeGeneration/AbstractNodes.h"
#define CATCH_CONFIG_MAIN
#include <CodeGeneration/Emitters/x86_64/Opcodes.h>
#include <CodeGeneration/Nodes.h>
#include <Execution/Context.h>
#include <Machine/Encoders/API/Aggregate.h>
#include <Machine/Encoders/API/Target.h>
#include <Machine/Encoders/Backends/x86_64/Core/encoder.h>
#include <Machine/Encoders/Backends/x86_64/Platforms/Linux/Linux.h>
#include <Machine/Encoders/Backends/x86_64/Platforms/Windows/Windows.h>
#include <Optimiser/TargetPipeline.h>
#include <Optimiser/passes/deadCode.h>
#include <TestHelpers.h>
#include <TypeSystem/ArithmeticTypes.h>
#include <TypeSystem/ClassType.h>
#include <catch_amalgamated.hpp>
#include <algorithm>
#include <concepts>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

static bool AreEqual(const std::vector<std::byte>& a, const std::vector<std::byte>& b) noexcept
{
     if (a.size() != b.size()) return false;
     return std::memcmp(a.data(), b.data(), a.size()) == 0;
}

template <typename PlatformType>
     requires std::derived_from<PlatformType, ecpps::abi::api::PlatformBase>
static void VerifyReturnABI(const std::vector<ecpps::ir::abstract::VirtualInstruction>& returnedChain,
                            std::unique_ptr<PlatformType> platform)
{
     ecpps::abi::api::Target target{};
     target.platform = std::move(platform);
     target.EnsureVRM();
     target.registerMap->Describe(ecpps::ir::abstract::VirtualRegister{0}, 32,
                                  ecpps::ir::abstract::AllocationClass::Temporary);
     ecpps::abi::encoders::x8664::X8664VirtualInstructionEncoder encoder{target};
     auto encoded = encoder.Encode(returnedChain);
     encoder.Finalise(encoded);

     const auto returnRegister =
          static_cast<ecpps::abi::encoders::x8664::RegisterIndex>(target.platform->IntegerReturnRegisterIndex());
     const bool materialisesReturnValue = std::ranges::any_of(
          encoded,
          [returnRegister](const ecpps::ir::abstract::Instruction& instruction)
          {
               if (instruction.opcode != ecpps::abi::encoders::x8664::X8664InstructionName::Mov) return false;
               const auto* move = std::launder(reinterpret_cast<const ecpps::abi::encoders::x8664::MovInstruction*>(
                    instruction.description.data()));
               const auto* destination = std::get_if<ecpps::abi::encoders::x8664::RegisterOperand>(&move->destination);
               const auto* immediate = std::get_if<ecpps::abi::encoders::x8664::IntegerOperand>(&move->source);
               return destination != nullptr && immediate != nullptr && destination->index == returnRegister &&
                      immediate->value == 42;
          });
     CHECK(materialisesReturnValue);
     CHECK(std::ranges::any_of(encoded,
                               [](const ecpps::ir::abstract::Instruction& instruction)
                               {
                                    return instruction.opcode == ecpps::abi::encoders::x8664::X8664InstructionName::Ret;
                               }));
}

[[nodiscard]] static ecpps::ir::abstract::VirtualInstruction StoreInteger(
     const ecpps::ir::MemoryAccess& access, const ecpps::ir::abstract::VirtualRegister storage, const std::size_t value)
{
     return {
          .type = ecpps::ir::abstract::VirtualInstructionType::CopyInteger,
          .operands = {storage, ecpps::ir::abstract::VirtualRegister{value}},
          .memoryEffect = ecpps::ir::abstract::MemoryEffect{.access = access, .isWrite = true},
     };
}

[[nodiscard]] static ecpps::ir::abstract::VirtualInstruction LoadInteger(
     const ecpps::ir::MemoryAccess& access, const ecpps::ir::abstract::VirtualRegister loaded,
     const ecpps::ir::abstract::VirtualRegister storage)
{
     return {
          .type = ecpps::ir::abstract::VirtualInstructionType::Copy,
          .operands = {loaded, storage},
          .memoryEffect =
               ecpps::ir::abstract::MemoryEffect{
                    .access = access,
               },
     };
}

[[nodiscard]] static bool WritesMemory(const ecpps::ir::abstract::Instruction& instruction)
{
     return instruction.memoryEffect && instruction.memoryEffect->isWrite;
}

TEST_CASE("x86-64 encoder exposes platform and ABI predefined macros", "[codegen][x86_64][abi]")
{
     using namespace testHelpers;
     using ecpps::abi::encoders::x8664::LinuxPlatform;
     using ecpps::abi::encoders::x8664::WindowsPlatform;
     using ecpps::abi::encoders::x8664::X8664VirtualInstructionEncoder;

     SECTION("Linux uses the GNU x86-64 architecture macro")
     {
          ecpps::abi::api::Target target{};
          target.platform = std::make_unique<LinuxPlatform>(nullptr);
          X8664VirtualInstructionEncoder encoder{target};

          CHECK(encoder.PredefinedMacroNames() == std::vector<std::string_view>{"__linux__", "__x86_64__"});
     }

     SECTION("Windows adds its 64-bit and Microsoft x64 macros")
     {
          ecpps::abi::api::Target target{};
          target.platform = std::make_unique<WindowsPlatform>(nullptr);
          X8664VirtualInstructionEncoder encoder{target};

          CHECK(encoder.PredefinedMacroNames() == std::vector<std::string_view>{"_WIN32", "_WIN64", "_M_X64"});
     }
}

TEST_CASE("x86-64 Opcodes - Signed multiplication", "[codegen][x86_64][opcodes]")
{
     using namespace testHelpers;
     SECTION("imul r32, [mem]")
     {
          auto result = ecpps::codegen::x86_64::GenerateSignedMulMemToReg32(0, 0, 0);
          std::vector<std::byte> expected{0x0f_b, 0xaf_b, 0x00_b};

          REQUIRE(AreEqual(result, expected));
          INFO("IMUL instruction encoding verified");
     }
}

TEST_CASE("x86-64 passes and returns a small integer aggregate in registers", "[codegen][x86_64][abi]")
{
     using namespace testHelpers;
     using ecpps::abi::encoders::x8664::LinuxPlatform;
     using ecpps::abi::encoders::x8664::X8664VirtualInstructionEncoder;
     using ecpps::ir::abstract::AllocationClass;
     using ecpps::ir::abstract::VirtualInstruction;
     using ecpps::ir::abstract::VirtualInstructionType;
     using ecpps::ir::abstract::VirtualRegister;
     using ecpps::typeSystem::ClassInfo;
     using ecpps::typeSystem::ClassState;
     using ecpps::typeSystem::ClassType;
     using ecpps::typeSystem::IntegralType;
     using ecpps::typeSystem::Qualifiers;
     using ecpps::typeSystem::Signedness;
     using ecpps::typeSystem::TypeKind;

     IntegralType integerType{Signedness::Signed, TypeKind::Int, "int", Qualifiers::None};
     ClassInfo classInfo{};
     classInfo.state = ClassState::Complete;
     classInfo.size = 8;
     classInfo.alignment = 4;
     classInfo.triviallyCopyable = true;
     classInfo.fields = {{.type = &integerType}, {.type = &integerType}};
     ClassType classType{&classInfo, "X", Qualifiers::None};

     const auto aggregateInfo = ecpps::abi::api::AggregateInfo(classType);
     LinuxPlatform platform{nullptr};
     ecpps::abi::encoders::x8664::WindowsPlatform windowsPlatform{nullptr};
     const auto argumentPlan = platform.ClassArgumentPassing(aggregateInfo);
     const auto returnPlan = platform.ClassReturnPassing(aggregateInfo);
     const auto linuxResultAddress = platform.IndirectClassResultAddress();
     const auto windowsResultAddress = windowsPlatform.IndirectClassResultAddress();
     CHECK((platform.ClassArgumentCleanup() == ecpps::abi::api::ClassArgumentCleanupOwner::Caller));
     CHECK((windowsPlatform.ClassArgumentCleanup() == ecpps::abi::api::ClassArgumentCleanupOwner::Callee));
     CHECK((linuxResultAddress.location == ecpps::abi::api::AggregateResultAddressLocation::FirstIntegerArgument));
     CHECK((linuxResultAddress.addressEchoedInIntegerReturnRegister));
     CHECK((windowsResultAddress.location == ecpps::abi::api::AggregateResultAddressLocation::FirstIntegerArgument));
     CHECK((windowsResultAddress.addressEchoedInIntegerReturnRegister));
     REQUIRE((ecpps::abi::api::IsSingleIntegerRegister(argumentPlan, classType.Size())));
     REQUIRE((ecpps::abi::api::IsSingleIntegerRegister(returnPlan, classType.Size())));

     auto function = std::make_shared<ecpps::ir::FunctionScope>();
     function->returnType = &classType;
     function->returnsByPointer = true;
     function->parameters.push_back({.name = "value", .type = &classType});

     ecpps::abi::api::Target target{};
     target.platform = std::make_unique<LinuxPlatform>(nullptr);
     target.EnsureVRM();
     target.registerMap->Describe(VirtualRegister{0}, 64, AllocationClass::Temporary);
     target.registerMap->Describe(VirtualRegister{1}, 64, AllocationClass::Allocation);
     target.registerMap->SetAlignment(VirtualRegister{1}, 8);
     target.registerMap->Describe(VirtualRegister{2}, 64, AllocationClass::Temporary);

     X8664VirtualInstructionEncoder encoder{target};
     encoder.SetFunctionCallTable({function.get()});
     std::vector<VirtualInstruction> input{
          {.type = VirtualInstructionType::CopyInteger, .operands = {VirtualRegister{0}, VirtualRegister{0x1000}}},
          {
               .type = VirtualInstructionType::CopyParameter,
               .operands = {VirtualRegister{0}, VirtualRegister{1}, VirtualRegister{0}, VirtualRegister{1}},
          },
          {.type = VirtualInstructionType::AddressOf, .operands = {VirtualRegister{2}, VirtualRegister{1}}},
          {
               .type = VirtualInstructionType::ReturnAggregate,
               .operands = {VirtualRegister{2}, VirtualRegister{classType.Width()}},
          },
     };

     ecpps::optimisations::OptimiseVirtualInstructions(input, *target.registerMap, true, true);
     CHECK(std::ranges::none_of(input,
                                [](const VirtualInstruction& instruction)
                                {
                                     return instruction.type == VirtualInstructionType::CopyInteger &&
                                            instruction.operands[0].index == 0;
                                }));

     auto encoded = encoder.Encode(input);
     encoder.Finalise(encoded);
     std::string assembly{};
     for (const auto& instruction : encoded) assembly += encoder.Stringify(instruction) + '\n';

     const bool storesIncomingIntegerArgument =
          std::ranges::any_of(encoded,
                              [&encoder](const ecpps::ir::abstract::Instruction& instruction)
                              {
                                   const auto text = encoder.Stringify(instruction);
                                   return text.starts_with("MOV.64 [rbp - ") && text.ends_with(", rdi");
                              });
     const bool loadsAggregateReturnValue =
          std::ranges::any_of(encoded,
                              [&encoder](const ecpps::ir::abstract::Instruction& instruction)
                              {
                                   return encoder.Stringify(instruction).starts_with("MOV.64 rax, [");
                              });
     INFO(assembly);
     CHECK(storesIncomingIntegerArgument);
     CHECK(loadsAggregateReturnValue);
     CHECK((assembly.contains("RET")));
}

TEST_CASE("Generic virtual register cleanup preserves ABI return values", "[codegen][x86_64][abi][optimiser]")
{
     using namespace testHelpers;
     using ecpps::abi::api::Target;
     using ecpps::abi::encoders::x8664::LinuxPlatform;
     using ecpps::abi::encoders::x8664::WindowsPlatform;
     using ecpps::abi::encoders::x8664::X8664VirtualInstructionEncoder;
     using ecpps::ir::abstract::AllocationClass;
     using ecpps::ir::abstract::VirtualInstruction;
     using ecpps::ir::abstract::VirtualInstructionType;
     using ecpps::ir::abstract::VirtualRegister;

     const VirtualRegister value{0};
     const VirtualRegister firstCopy{1};
     const VirtualRegister returnedCopy{2};
     const VirtualRegister deadValue{3};
     const VirtualRegister deadResult{4};
     const VirtualRegister mutableValue{5};
     const VirtualRegister callResult{6};

     ecpps::ir::abstract::VirtualRegisterMap registers{};
     for (const auto reg : {value, firstCopy, returnedCopy, deadValue, deadResult, mutableValue, callResult})
          registers.Describe(reg, 32, AllocationClass::Temporary);
     registers.Describe(mutableValue, 32, AllocationClass::Allocation);

     std::vector<VirtualInstruction> deadChain{
          {.type = VirtualInstructionType::CopyInteger, .operands = {deadValue, VirtualRegister{17}}},
          {.type = VirtualInstructionType::Add, .operands = {deadResult, deadValue, deadValue}},
     };
     ecpps::optimisations::OptimiseVirtualInstructions(deadChain, registers, false, true);
     CHECK(deadChain.empty());

     std::vector<VirtualInstruction> mutableCopy{
          {.type = VirtualInstructionType::CopyInteger, .operands = {deadValue, VirtualRegister{17}}},
          {.type = VirtualInstructionType::Copy, .operands = {mutableValue, deadValue}},
          {.type = VirtualInstructionType::Return, .operands = {mutableValue}},
     };
     ecpps::optimisations::OptimiseVirtualInstructions(mutableCopy, registers, true, true);
     REQUIRE((mutableCopy.size() == 3));
     CHECK((mutableCopy[1].type == VirtualInstructionType::Copy));
     CHECK((mutableCopy[1].operands[0] == mutableValue));

     std::vector<VirtualInstruction> unusedCallResult{
          {.type = VirtualInstructionType::CallWithResult, .operands = {callResult, VirtualRegister{9}}},
     };
     ecpps::optimisations::OptimiseVirtualInstructions(unusedCallResult, registers, false, true);
     REQUIRE((unusedCallResult.size() == 1));
     CHECK((unusedCallResult[0].type == VirtualInstructionType::Call));
     CHECK((unusedCallResult[0].operands == std::vector<VirtualRegister>{VirtualRegister{9}}));

     std::vector<VirtualInstruction> unknownMemoryRead{
          {.type = VirtualInstructionType::CopyInteger, .operands = {deadValue, VirtualRegister{0x1000}}},
          {.type = VirtualInstructionType::Indirection, .operands = {deadResult, deadValue}},
     };
     ecpps::optimisations::OptimiseVirtualInstructions(unknownMemoryRead, registers, false, true);
     CHECK((unknownMemoryRead.size() == 2));

     std::vector<VirtualInstruction> returnedChain{
          {.type = VirtualInstructionType::CopyInteger, .operands = {value, VirtualRegister{42}}},
          {.type = VirtualInstructionType::Copy, .operands = {firstCopy, value}},
          {.type = VirtualInstructionType::Copy, .operands = {returnedCopy, firstCopy}},
          {.type = VirtualInstructionType::Return, .operands = {returnedCopy}},
     };
     ecpps::optimisations::OptimiseVirtualInstructions(returnedChain, registers, true, true);
     REQUIRE((returnedChain.size() == 2));
     CHECK((returnedChain[0].type == VirtualInstructionType::CopyInteger));
     CHECK((returnedChain[1].type == VirtualInstructionType::Return));
     REQUIRE((returnedChain[1].operands.size() == 1));
     CHECK((returnedChain[1].operands[0] == value));

     SECTION("System V")
     {
          VerifyReturnABI(returnedChain, std::make_unique<LinuxPlatform>(nullptr));
     }
     SECTION("Windows")
     {
          VerifyReturnABI(returnedChain, std::make_unique<WindowsPlatform>(nullptr));
     }
}

TEST_CASE("Virtual register DCE removes dead scalar stores and preserves volatile accesses",
          "[codegen][optimiser][dce]")
{
     using namespace testHelpers;
     using ecpps::ir::MemoryAccess;
     using ecpps::ir::abstract::AllocationClass;
     using ecpps::ir::abstract::VirtualInstruction;
     using ecpps::ir::abstract::VirtualInstructionType;
     using ecpps::ir::abstract::VirtualRegister;

     const VirtualRegister storage{0};
     const VirtualRegister firstRead{1};
     const VirtualRegister secondRead{2};
     const VirtualRegister firstCopy{3};
     const VirtualRegister secondCopy{4};
     const VirtualRegister returnValue{5};

     ecpps::ir::abstract::VirtualRegisterMap registers{};
     registers.Describe(storage, 32, AllocationClass::Allocation);
     for (const auto reg : {firstRead, secondRead, firstCopy, secondCopy, returnValue})
          registers.Describe(reg, 32, AllocationClass::Temporary);

     const MemoryAccess plainAccess{.alignment = 4};
     std::vector<VirtualInstruction> deadLocalChain{
          {
               .type = VirtualInstructionType::CopyInteger,
               .operands = {storage, VirtualRegister{0}},
               .memoryEffect =
                    ecpps::ir::abstract::MemoryEffect{
                         .access = plainAccess,
                         .isWrite = true,
                    },
          },
          {
               .type = VirtualInstructionType::Copy,
               .operands = {firstRead, storage},
               .memoryEffect = ecpps::ir::abstract::MemoryEffect{.access = plainAccess},
          },
          {
               .type = VirtualInstructionType::Copy,
               .operands = {secondRead, storage},
               .memoryEffect = ecpps::ir::abstract::MemoryEffect{.access = plainAccess},
          },
          {.type = VirtualInstructionType::Copy, .operands = {firstCopy, firstRead}},
          {.type = VirtualInstructionType::Copy, .operands = {secondCopy, secondRead}},
          {.type = VirtualInstructionType::CopyInteger, .operands = {returnValue, VirtualRegister{0}}},
          {.type = VirtualInstructionType::Return, .operands = {returnValue}},
     };
     ecpps::optimisations::OptimiseVirtualInstructions(deadLocalChain, registers, true, true);
     REQUIRE((deadLocalChain.size() == 2));
     CHECK((deadLocalChain[0].operands[0] == returnValue));
     CHECK((deadLocalChain[1].type == VirtualInstructionType::Return));

     const MemoryAccess volatileAccess{.isVolatile = true, .alignment = 4};
     std::vector<VirtualInstruction> volatileAccesses{
          {
               .type = VirtualInstructionType::CopyInteger,
               .operands = {storage, VirtualRegister{7}},
               .memoryEffect = ecpps::ir::abstract::MemoryEffect{.access = volatileAccess, .isWrite = true},
          },
          {
               .type = VirtualInstructionType::Copy,
               .operands = {firstRead, storage},
               .memoryEffect = ecpps::ir::abstract::MemoryEffect{.access = volatileAccess},
          },
     };
     ecpps::optimisations::OptimiseVirtualInstructions(volatileAccesses, registers, true, true);
     REQUIRE((volatileAccesses.size() == 2));
     CHECK((volatileAccesses[0].memoryEffect->access.isVolatile));
     CHECK((volatileAccesses[1].memoryEffect->access.isVolatile));
}

TEST_CASE("Virtual DSE follows CFG joins and loops", "[codegen][optimiser][dse]")
{
     using namespace testHelpers;
     using ecpps::ir::MemoryAccess;
     using ecpps::ir::abstract::AllocationClass;
     using ecpps::ir::abstract::VirtualInstruction;
     using ecpps::ir::abstract::VirtualInstructionType;
     using ecpps::ir::abstract::VirtualRegister;

     constexpr VirtualRegister storage{0};
     constexpr VirtualRegister condition{1};
     constexpr VirtualRegister loaded{2};
     ecpps::ir::abstract::VirtualRegisterMap registers{};
     registers.Describe(storage, 32, AllocationClass::Allocation);
     registers.Describe(condition, 32, AllocationClass::Temporary);
     registers.Describe(loaded, 32, AllocationClass::Temporary);

     const MemoryAccess access{.alignment = 4};

     std::vector<VirtualInstruction> bothBranchesOverwrite{
          StoreInteger(access, storage, 1),
          {
               .type = VirtualInstructionType::CompareAndJump,
               .operands =
                    {
                         condition,
                         condition,
                         condition,
                         VirtualRegister{10},
                    },
          },
          {.type = VirtualInstructionType::Label, .operands = {VirtualRegister{20}}},
          StoreInteger(access, storage, 2),
          {.type = VirtualInstructionType::UnconditionalJump, .operands = {VirtualRegister{30}}},
          {.type = VirtualInstructionType::Label, .operands = {VirtualRegister{10}}},
          StoreInteger(access, storage, 3),
          {.type = VirtualInstructionType::Label, .operands = {VirtualRegister{30}}},
          LoadInteger(access, loaded, storage),
          {
               .type = VirtualInstructionType::Return,
               .operands =
                    {
                         loaded,
                    },
          },
     };
     ecpps::optimisations::OptimiseVirtualInstructions(bothBranchesOverwrite, registers, false, true);
     CHECK(std::ranges::count_if(bothBranchesOverwrite,
                                 [](const VirtualInstruction& instruction)
                                 {
                                      return instruction.memoryEffect.has_value() && instruction.memoryEffect->isWrite;
                                 }) == 2);

     std::vector<VirtualInstruction> oneBranchLeavesOldValue{
          StoreInteger(access, storage, 1),
          {
               .type = VirtualInstructionType::CompareAndJump,
               .operands =
                    {
                         condition,
                         condition,
                         condition,
                         VirtualRegister{10},
                    },
          },
          {.type = VirtualInstructionType::Label, .operands = {VirtualRegister{20}}},
          {.type = VirtualInstructionType::UnconditionalJump, .operands = {VirtualRegister{30}}},
          {.type = VirtualInstructionType::Label, .operands = {VirtualRegister{10}}},
          StoreInteger(access, storage, 3),
          {.type = VirtualInstructionType::Label, .operands = {VirtualRegister{30}}},
          LoadInteger(access, loaded, storage),
          {
               .type = VirtualInstructionType::Return,
               .operands =
                    {
                         loaded,
                    },
          },
     };
     ecpps::optimisations::OptimiseVirtualInstructions(oneBranchLeavesOldValue, registers, false, true);
     CHECK(std::ranges::count_if(oneBranchLeavesOldValue,
                                 [](const VirtualInstruction& instruction)
                                 {
                                      return instruction.memoryEffect.has_value() && instruction.memoryEffect->isWrite;
                                 }) == 2);

     std::vector<VirtualInstruction> loopOverwritesBeforeExit{
          StoreInteger(access, storage, 1),
          {.type = VirtualInstructionType::Label, .operands = {VirtualRegister{40}}},
          StoreInteger(access, storage, 2),
          {
               .type = VirtualInstructionType::CompareAndJump,
               .operands =
                    {
                         condition,
                         condition,
                         condition,
                         VirtualRegister{50},
                    },
          },
          {.type = VirtualInstructionType::UnconditionalJump, .operands = {VirtualRegister{40}}},
          {.type = VirtualInstructionType::Label, .operands = {VirtualRegister{50}}},
          LoadInteger(access, loaded, storage),
          {
               .type = VirtualInstructionType::Return,
               .operands =
                    {
                         loaded,
                    },
          },
     };
     ecpps::optimisations::OptimiseVirtualInstructions(loopOverwritesBeforeExit, registers, false, true);
     CHECK(std::ranges::count_if(loopOverwritesBeforeExit,
                                 [](const VirtualInstruction& instruction)
                                 {
                                      return instruction.memoryEffect.has_value() && instruction.memoryEffect->isWrite;
                                 }) == 1);

     std::vector<VirtualInstruction> barrier{
          StoreInteger(access, storage, 1),
          {.type = VirtualInstructionType::Call, .operands = {{0}}},
          StoreInteger(access, storage, 2),
          LoadInteger(access, loaded, storage),
          {
               .type = VirtualInstructionType::Return,
               .operands =
                    {
                         loaded,
                    },
          },
     };
     ecpps::optimisations::OptimiseVirtualInstructions(barrier, registers, false, true);
     REQUIRE(barrier.size() == 5);
     CHECK(barrier.front().operands.back().index == 1);

     auto atomic = StoreInteger(access, storage, 1);
     atomic.memoryEffect->access.atomicOrdering = ecpps::ir::MemoryOrdering::Relaxed;
     std::vector<VirtualInstruction> ordered{
          atomic,
          StoreInteger(access, storage, 2),
          LoadInteger(access, loaded, storage),
          {.type = VirtualInstructionType::Return, .operands = {loaded}},
     };
     ecpps::optimisations::OptimiseVirtualInstructions(ordered, registers, false, true);
     REQUIRE(ordered.size() == 4);
     CHECK(ordered.front().memoryEffect->access.atomicOrdering.has_value());
}

TEST_CASE("x86-64 post-encoding pipeline removes an overwritten local store", "[codegen][x86_64][optimiser][dse]")
{
     using namespace testHelpers;
     using ecpps::abi::api::Target;
     using ecpps::abi::encoders::x8664::LinuxPlatform;
     using ecpps::abi::encoders::x8664::X8664VirtualInstructionEncoder;
     using ecpps::ir::abstract::AllocationClass;
     using ecpps::ir::abstract::VirtualInstruction;
     using ecpps::ir::abstract::VirtualInstructionType;
     using ecpps::ir::abstract::VirtualRegister;

     constexpr VirtualRegister storage{0};
     constexpr VirtualRegister loaded{1};
     Target target{};
     target.platform = std::make_unique<LinuxPlatform>(nullptr);
     target.EnsureVRM();
     target.registerMap->Describe(storage, 32, AllocationClass::Allocation);
     target.registerMap->SetStorageSize(storage, 4);
     target.registerMap->SetAlignment(storage, 4);
     target.registerMap->Describe(loaded, 32, AllocationClass::Temporary);
     X8664VirtualInstructionEncoder encoder{target, ecpps::abi::encoders::x8664::EncodingSpillage::None};

     const ecpps::ir::MemoryAccess access{.alignment = 4};
     std::vector<VirtualInstruction> virtualInstructions{
          {
               .type = VirtualInstructionType::CopyInteger,
               .operands = {storage, VirtualRegister{0x1000}},
               .memoryEffect =
                    ecpps::ir::abstract::MemoryEffect{
                         .access = access,
                         .isWrite = true,
                    },
          },
          {
               .type = VirtualInstructionType::CopyInteger,
               .operands = {storage, VirtualRegister{0x2000}},
               .memoryEffect =
                    ecpps::ir::abstract::MemoryEffect{
                         .access = access,
                         .isWrite = true,
                    },
          },
          {
               .type = VirtualInstructionType::Copy,
               .operands = {loaded, storage},
               .memoryEffect =
                    ecpps::ir::abstract::MemoryEffect{
                         .access = access,
                    },
          },
          {
               .type = VirtualInstructionType::Return,
               .operands =
                    {
                         loaded,
                    },
          },
     };

     SECTION("volatile writes remain observable")
     {
          virtualInstructions.front().memoryEffect->access.isVolatile = true;
     }
     SECTION("ordinary writes can be removed")
     {
     }
     auto encoded = encoder.Encode(virtualInstructions);
     encoder.Finalise(encoded);
     ecpps::OptimisationFeatureSets features{};
     REQUIRE(std::ranges::count_if(encoded, WritesMemory) == 2);
     features.Enable(ecpps::Optimisation::DeadCodeElimination);
     ecpps::optimisations::PostEncodingPassPipeline{encoder, features}.Execute(encoded);

     CHECK(std::ranges::count_if(encoded, WritesMemory) ==
           (virtualInstructions.front().memoryEffect->access.isVolatile ? 2 : 1));
}

TEST_CASE("Encoded control flow cleanup respects pass selection", "[codegen][optimiser]")
{
     using namespace testHelpers;
     using namespace ecpps::abi::encoders::x8664;
     using namespace ecpps::ir::abstract;
     using enum VirtualInstructionType;
     ecpps::abi::api::Target target{};
     target.platform = std::make_unique<LinuxPlatform>(nullptr);
     target.EnsureVRM();
     X8664VirtualInstructionEncoder encoder{target};
     auto instructions = encoder.Encode({
          {.type = UnconditionalJump, .operands = {{1}}},
          {.type = Unreachable},
          {.type = Label, .operands = {{1}}},
          {
               .type = Return,
          },
     });
     encoder.Finalise(instructions);
     ecpps::OptimisationFeatureSets features{};
     ecpps::optimisations::PostEncodingPassPipeline{encoder, features}.Execute(instructions);
     REQUIRE(std::ranges::count(instructions, X8664InstructionName::UD2, &Instruction::opcode) == 1);
     features.Enable(ecpps::Optimisation::DeadCodeElimination);
     ecpps::optimisations::PostEncodingPassPipeline{encoder, features}.Execute(instructions);
     CHECK(std::ranges::count(instructions, X8664InstructionName::UD2, &Instruction::opcode) == 0);
     REQUIRE(std::ranges::count(instructions, X8664InstructionName::Jmp, &Instruction::opcode) == 1);
     features.Enable(ecpps::Optimisation::OptimiseDeadJumps);
     ecpps::optimisations::PostEncodingPassPipeline{encoder, features}.Execute(instructions);
     CHECK(std::ranges::count(instructions, X8664InstructionName::Jmp, &Instruction::opcode) == 0);
     CHECK(std::ranges::count(instructions, X8664InstructionName::Ret, &Instruction::opcode) == 1);
}

TEST_CASE("Routine pipeline budgets growth before register allocation", "[codegen][optimiser][inline]")
{
     using namespace testHelpers;
     using namespace ecpps::abi::encoders::x8664;
     using namespace ecpps::ir::abstract;
     using enum VirtualInstructionType;
     ecpps::ir::FunctionScope leaf{};
     ecpps::ir::FunctionScope caller{};
     std::vector<ecpps::codegen::Routine> routines(2);
     routines[0].currentScope = &leaf;
     routines[0].registerState.Describe(0uz, 32, AllocationClass::Temporary);
     routines[0].virtualInstructions = {
          {.type = CopyInteger, .operands = {{0}, {42}}},
          {.type = Return, .operands = {{0}}},
     };
     routines[1].currentScope = &caller;
     routines[1].copyOfUsageTable = {&leaf};
     routines[1].registerState.Describe(0uz, 32, AllocationClass::Temporary);
     routines[1].virtualInstructions = {
          {.type = CallWithResult, .operands = {{0}, {0}}},
          {.type = Return, .operands = {{0}}},
     };
     ecpps::abi::api::Target target{};
     target.encoder = std::make_unique<X8664VirtualInstructionEncoder>(target);
     ecpps::OptimisationFeatureSets features{};
     features.Enable(ecpps::Optimisation::InlineRegularFunctions);
     // Supply enough module headroom for a four-byte expansion.
     routines[1].virtualInstructions.insert(routines[1].virtualInstructions.begin(),
                                            {.type = Label, .operands = {{1}}});
     routines[1].virtualInstructions.insert(routines[1].virtualInstructions.begin(),
                                            {.type = CopyInteger, .operands = {{1}, {9}}});
     routines[1].registerState.Describe(1uz, 32, AllocationClass::Temporary);
     ecpps::optimisations::RunRoutineOptimisationPipeline(routines, target, features, 8);
     CHECK(std::ranges::count(routines[1].virtualInstructions, CallWithResult, &VirtualInstruction::type) == 1);
     features.inlinePolicy = ecpps::InlinePolicy::Size;
     ecpps::optimisations::RunRoutineOptimisationPipeline(routines, target, features, std::nullopt);
     CHECK(std::ranges::count(routines[1].virtualInstructions, CallWithResult, &VirtualInstruction::type) == 1);
     features.inlinePolicy = ecpps::InlinePolicy::Speed;
     ecpps::optimisations::RunRoutineOptimisationPipeline(routines, target, features, std::nullopt);
     CHECK(std::ranges::count(routines[1].virtualInstructions, CallWithResult, &VirtualInstruction::type) == 0);
     CHECK(routines[1].virtualInstructions.back().operands.front().index == 0);
}

TEST_CASE("x86-64 register allocation - immediate shifts stay immediate", "[codegen][x86_64][regalloc]")
{
     using namespace testHelpers;
     using ecpps::abi::api::Target;
     using ecpps::abi::encoders::x8664::LinuxPlatform;
     using ecpps::abi::encoders::x8664::X8664InstructionName;
     using ecpps::abi::encoders::x8664::X8664VirtualInstructionEncoder;
     using ecpps::ir::abstract::VirtualInstruction;
     using ecpps::ir::abstract::VirtualInstructionType;
     using ecpps::ir::abstract::VirtualRegister;

     for (const auto shiftType : {VirtualInstructionType::LeftShift, VirtualInstructionType::RightShift})
     {
          DYNAMIC_SECTION(ecpps::ir::abstract::ToString(shiftType))
          {
               Target target{};
               target.EnsureVRM();
               target.platform = std::make_unique<LinuxPlatform>(nullptr);
               X8664VirtualInstructionEncoder encoder{target};

               for (const VirtualRegister reg : {VirtualRegister{0}, VirtualRegister{1}, VirtualRegister{2}})
                    target.registerMap->Describe(reg, 32, ecpps::ir::abstract::AllocationClass::Temporary);

               const std::size_t expectedShiftOpcode = shiftType == VirtualInstructionType::LeftShift
                                                            ? X8664InstructionName::LeftShift
                                                            : X8664InstructionName::RightShift;
               const std::vector<VirtualInstruction> input{
                    {
                         .type = VirtualInstructionType::CopyInteger,
                         .operands = {VirtualRegister{0}, VirtualRegister{42}},
                    },
                    {
                         .type = VirtualInstructionType::CopyInteger,
                         .operands = {VirtualRegister{1}, VirtualRegister{13}},
                    },
                    {.type = shiftType, .operands = {VirtualRegister{2}, VirtualRegister{0}, VirtualRegister{1}}},
                    {.type = VirtualInstructionType::Return, .operands = {VirtualRegister{2}}},
               };

               const auto encoded = encoder.Encode(input);
               CHECK(std::ranges::none_of(encoded,
                                          [](const ecpps::ir::abstract::Instruction& instruction)
                                          {
                                               return instruction.opcode == X8664InstructionName::Xchg;
                                          }));

               const auto shift =
                    std::ranges::find_if(encoded,
                                         [expectedShiftOpcode](const ecpps::ir::abstract::Instruction& instruction)
                                         {
                                              return instruction.opcode == expectedShiftOpcode;
                                         });
               REQUIRE((shift != encoded.end()));
               const auto& shiftInstruction = *std::launder(
                    reinterpret_cast<const ecpps::abi::encoders::x8664::ShiftInstruction*>(shift->description.data()));
               const auto* immediate =
                    std::get_if<ecpps::abi::encoders::x8664::IntegerOperand>(&shiftInstruction.source);
               REQUIRE((immediate != nullptr));
               CHECK((immediate->value == 13));
          }
     }
}

TEST_CASE("x86-64 indirect call materialises a function address", "[codegen][x86_64][function-pointer]")
{
     using namespace testHelpers;
     using ecpps::abi::api::Target;
     using ecpps::abi::encoders::x8664::LinuxPlatform;
     using ecpps::abi::encoders::x8664::X8664InstructionName;
     using ecpps::abi::encoders::x8664::X8664VirtualInstructionEncoder;
     using ecpps::ir::abstract::AllocationClass;
     using ecpps::ir::abstract::VirtualInstruction;
     using ecpps::ir::abstract::VirtualInstructionType;
     using ecpps::ir::abstract::VirtualRegister;

     Target target{};
     target.EnsureVRM();
     target.platform = std::make_unique<LinuxPlatform>(nullptr);

     auto function = std::make_shared<ecpps::ir::FunctionScope>();
     function->SetName("target");
     function->returnType = ecpps::typeSystem::g_int.get();
     function->callingConvention = ecpps::abi::ABI::Current().DefaultCallingConventionName();

     X8664VirtualInstructionEncoder encoder{target};
     encoder.SetFunctionCallTable({function.get()});
     target.registerMap->Describe(VirtualRegister{0}, 64, AllocationClass::Temporary);
     target.registerMap->Describe(VirtualRegister{1}, 32, AllocationClass::Temporary);

     const std::vector<VirtualInstruction> input{
          {.type = VirtualInstructionType::LoadFunctionAddress, .operands = {VirtualRegister{0}, VirtualRegister{0}}},
          {
               .type = VirtualInstructionType::CallWithResult,
               .operands =
                    {
                         VirtualRegister{1},
                         VirtualRegister{0},
                         VirtualRegister{0},
                    },
          },
          {.type = VirtualInstructionType::Return, .operands = {VirtualRegister{1}}},
     };

     const auto encoded = encoder.Encode(input);
     const auto address = std::ranges::find_if(encoded,
                                               [](const ecpps::ir::abstract::Instruction& instruction)
                                               {
                                                    return instruction.opcode == X8664InstructionName::FunctionAddress;
                                               });
     REQUIRE(address != encoded.end());
     const auto call = std::ranges::find_if(encoded,
                                            [](const ecpps::ir::abstract::Instruction& instruction)
                                            {
                                                 return instruction.opcode == X8664InstructionName::Call;
                                            });
     REQUIRE(call != encoded.end());
     const auto& callData = *std::launder(
          reinterpret_cast<const ecpps::abi::encoders::x8664::CallInstruction*>(call->description.data()));
     CHECK(callData.isIndirect);
}

TEST_CASE("x86-64 Opcodes - MOV instructions", "[codegen][x86_64][opcodes]")
{
     using namespace testHelpers;
     SECTION("mov reg64, reg64")
     {
          auto result =
               ecpps::codegen::x86_64::GenerateMovRegToReg64(ecpps::codegen::x86_64::Rax, ecpps::codegen::x86_64::Rbx);
          REQUIRE(!result.empty());
          INFO("MOV RAX, RBX encoding");
     }

     SECTION("mov reg32, reg32")
     {
          auto result =
               ecpps::codegen::x86_64::GenerateMovRegToReg32(ecpps::codegen::x86_64::Rcx, ecpps::codegen::x86_64::Rdx);
          REQUIRE(!result.empty());
          INFO("MOV ECX, EDX encoding");
     }

     SECTION("mov reg64, imm")
     {
          auto result =
               ecpps::codegen::x86_64::GenerateMovImmToReg64(ecpps::codegen::x86_64::Rax, 0x1234567890ABCDEFull);
          REQUIRE(!result.empty());
          REQUIRE((result.size() >= 10)); // REX + opcode + 8-byte immediate
          INFO("MOV RAX, immediate64 encoding");
     }

     SECTION("mov reg32, imm")
     {
          auto result = ecpps::codegen::x86_64::GenerateMovImmToReg32(ecpps::codegen::x86_64::Rcx, 0x12345678u);
          REQUIRE(!result.empty());
          REQUIRE((result.size() >= 5)); // Opcode + 4-byte immediate
          INFO("MOV ECX, immediate32 encoding");
     }

     SECTION("mov reg64, [mem]")
     {
          auto result = ecpps::codegen::x86_64::GenerateMovMemToReg64(ecpps::codegen::x86_64::Rax, 0,
                                                                      ecpps::codegen::x86_64::Rbx);
          REQUIRE(!result.empty());
          INFO("MOV RAX, [RBX] encoding");
     }

     SECTION("mov [mem], reg64")
     {
          auto result = ecpps::codegen::x86_64::GenerateMovRegToMem64(ecpps::codegen::x86_64::Rax, 0,
                                                                      ecpps::codegen::x86_64::Rbx);
          REQUIRE(!result.empty());
          INFO("MOV [RAX], RBX encoding");
     }

     SECTION("movzx - zero extend 8-bit to 64-bit")
     {
          auto result = ecpps::codegen::x86_64::GenerateMovZeroExtendReg8ToReg64(ecpps::codegen::x86_64::Rax,
                                                                                 ecpps::codegen::x86_64::Rbx);
          REQUIRE(!result.empty());
          INFO("MOVZX RAX, BL encoding");
     }

     SECTION("movzx - zero extend 32-bit to 64-bit")
     {
          auto result = ecpps::codegen::x86_64::GenerateMovZeroExtendReg32ToReg64(ecpps::codegen::x86_64::Rax,
                                                                                  ecpps::codegen::x86_64::Rbx);
          REQUIRE(!result.empty());
          INFO("MOV EAX, EBX (zero-extends to RAX)");
     }
}

TEST_CASE("x86-64 Opcodes - Arithmetic instructions", "[codegen][x86_64][opcodes]")
{
     using namespace testHelpers;
     SECTION("ADD reg64, reg64")
     {
          auto result =
               ecpps::codegen::x86_64::GenerateAddRegToReg64(ecpps::codegen::x86_64::Rax, ecpps::codegen::x86_64::Rbx);
          REQUIRE(!result.empty());
          INFO("ADD RAX, RBX encoding");
     }

     SECTION("ADD reg32, reg32")
     {
          auto result =
               ecpps::codegen::x86_64::GenerateAddRegToReg32(ecpps::codegen::x86_64::Rcx, ecpps::codegen::x86_64::Rdx);
          REQUIRE(!result.empty());
          INFO("ADD ECX, EDX encoding");
     }

     SECTION("ADD reg64, imm")
     {
          auto result = ecpps::codegen::x86_64::GenerateAddImmToReg64(ecpps::codegen::x86_64::Rax, 0x1234);
          REQUIRE(!result.empty());
          INFO("ADD RAX, immediate encoding");
     }

     SECTION("SUB reg64, reg64")
     {
          auto result =
               ecpps::codegen::x86_64::GenerateSubRegToReg64(ecpps::codegen::x86_64::Rax, ecpps::codegen::x86_64::Rbx);
          REQUIRE(!result.empty());
          INFO("SUB RAX, RBX encoding");
     }

     SECTION("SUB reg32, reg32")
     {
          auto result =
               ecpps::codegen::x86_64::GenerateSubRegToReg32(ecpps::codegen::x86_64::Rcx, ecpps::codegen::x86_64::Rdx);
          REQUIRE(!result.empty());
          INFO("SUB ECX, EDX encoding");
     }

     SECTION("SUB reg64, imm")
     {
          auto result = ecpps::codegen::x86_64::GenerateSubImmToReg64(ecpps::codegen::x86_64::Rsp, 0x20);
          REQUIRE(!result.empty());
          INFO("SUB RSP, 0x20 (stack frame allocation)");
     }

     SECTION("IMUL reg64, reg64")
     {
          auto result = ecpps::codegen::x86_64::GenerateSignedMulRegToReg64(ecpps::codegen::x86_64::Rax,
                                                                            ecpps::codegen::x86_64::Rbx);
          REQUIRE(!result.empty());
          INFO("IMUL RAX, RBX encoding");
     }

     SECTION("IMUL reg32, reg32")
     {
          auto result = ecpps::codegen::x86_64::GenerateSignedMulRegToReg32(ecpps::codegen::x86_64::Rcx,
                                                                            ecpps::codegen::x86_64::Rdx);
          REQUIRE(!result.empty());
          INFO("IMUL ECX, EDX encoding");
     }

     SECTION("MUL (unsigned) reg32")
     {
          auto result = ecpps::codegen::x86_64::GenerateUnsignedMulRegToReg32(ecpps::codegen::x86_64::Rax,
                                                                              ecpps::codegen::x86_64::Rbx);
          REQUIRE(!result.empty());
          INFO("MUL EBX (unsigned, result in EDX:EAX)");
     }

     SECTION("DIV (unsigned) reg64")
     {
          auto result = ecpps::codegen::x86_64::GenerateUnsignedDiv64(ecpps::codegen::x86_64::Rbx);
          REQUIRE(!result.empty());
          INFO("DIV RBX (unsigned, RDX:RAX / RBX)");
     }

     SECTION("IDIV (signed) reg32")
     {
          auto result = ecpps::codegen::x86_64::GenerateSignedDiv32(ecpps::codegen::x86_64::Rcx);
          REQUIRE(!result.empty());
          INFO("IDIV ECX (signed division)");
     }

     SECTION("XOR reg64, reg64 (zeroing idiom)")
     {
          auto result =
               ecpps::codegen::x86_64::GenerateXorReg64(ecpps::codegen::x86_64::Rax, ecpps::codegen::x86_64::Rax);
          REQUIRE(!result.empty());
          INFO("XOR RAX, RAX (common zeroing pattern)");
     }

     SECTION("XOR reg32, reg32")
     {
          auto result =
               ecpps::codegen::x86_64::GenerateXorReg32(ecpps::codegen::x86_64::Rcx, ecpps::codegen::x86_64::Rdx);
          REQUIRE(!result.empty());
          INFO("XOR ECX, EDX encoding");
     }
}

TEST_CASE("x86-64 register allocation preserves values used after an indirect store", "[codegen][x86_64][regalloc]")
{
     using namespace testHelpers;
     using ecpps::abi::encoders::x8664::LinuxPlatform;
     using ecpps::abi::encoders::x8664::X8664VirtualInstructionEncoder;
     using ecpps::ir::abstract::AllocationClass;
     using ecpps::ir::abstract::VirtualInstruction;
     using ecpps::ir::abstract::VirtualInstructionType;
     using ecpps::ir::abstract::VirtualRegister;

     const VirtualRegister innerPointer{.index = 1};
     const VirtualRegister outerPointer{.index = 2};
     const VirtualRegister value{.index = 3};
     const VirtualRegister copiedValue{.index = 4};

     ecpps::abi::api::Target target{};
     target.platform = std::make_unique<LinuxPlatform>(nullptr);
     target.EnsureVRM();
     target.registerMap->Describe(innerPointer, 64, AllocationClass::Temporary);
     target.registerMap->Describe(outerPointer, 64, AllocationClass::Temporary);
     target.registerMap->Describe(value, 32, AllocationClass::Temporary);
     target.registerMap->Describe(copiedValue, 32, AllocationClass::Temporary);

     X8664VirtualInstructionEncoder encoder{target};
     const std::vector<VirtualInstruction> input{
          {.type = VirtualInstructionType::CopyInteger, .operands = {innerPointer, VirtualRegister{.index = 0x1000}}},
          {.type = VirtualInstructionType::CopyInteger, .operands = {outerPointer, VirtualRegister{.index = 0x2000}}},
          {.type = VirtualInstructionType::CopyInteger, .operands = {value, VirtualRegister{.index = 42}}},
          {.type = VirtualInstructionType::IndirectStore, .operands = {innerPointer, value}},
          {.type = VirtualInstructionType::Copy, .operands = {copiedValue, value}},
          {.type = VirtualInstructionType::IndirectStore, .operands = {outerPointer, copiedValue}},
          {.type = VirtualInstructionType::Return, .operands = {copiedValue}},
     };

     std::vector<ecpps::ir::abstract::Instruction> encoded{};
     REQUIRE_NOTHROW(encoded = encoder.Encode(input));
     REQUIRE(!encoded.empty());
}

TEST_CASE("x86-64 indirect stores preserve reused and aliased operands", "[codegen][x86_64][regalloc]")
{
     using namespace testHelpers;
     using ecpps::abi::encoders::x8664::LinuxPlatform;
     using ecpps::abi::encoders::x8664::X8664VirtualInstructionEncoder;
     using ecpps::ir::abstract::AllocationClass;
     using ecpps::ir::abstract::VirtualInstruction;
     using ecpps::ir::abstract::VirtualInstructionType;
     using ecpps::ir::abstract::VirtualRegister;

     SECTION("the pointer remains live for the next store")
     {
          const VirtualRegister pointer{.index = 1};
          const VirtualRegister value{.index = 2};
          ecpps::abi::api::Target target{};
          target.platform = std::make_unique<LinuxPlatform>(nullptr);
          target.EnsureVRM();
          target.registerMap->Describe(pointer, 64, AllocationClass::Temporary);
          target.registerMap->Describe(value, 32, AllocationClass::Temporary);

          X8664VirtualInstructionEncoder encoder{target};
          const std::vector<VirtualInstruction> input{
               {.type = VirtualInstructionType::CopyInteger, .operands = {pointer, VirtualRegister{.index = 0x1000}}},
               {.type = VirtualInstructionType::CopyInteger, .operands = {value, VirtualRegister{.index = 42}}},
               {.type = VirtualInstructionType::IndirectStore, .operands = {pointer, value}},
               {.type = VirtualInstructionType::IndirectStore, .operands = {pointer, value}},
               {.type = VirtualInstructionType::Return, .operands = {value}},
          };

          REQUIRE_NOTHROW(encoder.Encode(input));
     }

     SECTION("the pointer is also the stored value")
     {
          const VirtualRegister pointerAndValue{.index = 1};
          ecpps::abi::api::Target target{};
          target.platform = std::make_unique<LinuxPlatform>(nullptr);
          target.EnsureVRM();
          target.registerMap->Describe(pointerAndValue, 64, AllocationClass::Temporary);

          X8664VirtualInstructionEncoder encoder{target};
          const std::vector<VirtualInstruction> input{
               {
                    .type = VirtualInstructionType::CopyInteger,
                    .operands = {pointerAndValue, VirtualRegister{.index = 0x1000}},
               },
               {.type = VirtualInstructionType::IndirectStore, .operands = {pointerAndValue, pointerAndValue}},
               {.type = VirtualInstructionType::Return, .operands = {pointerAndValue}},
          };

          REQUIRE_NOTHROW(encoder.Encode(input));
     }
}

TEST_CASE("x86-64 Opcodes - REX prefix", "[codegen][x86_64][opcodes]")
{
     using namespace testHelpers;
     SECTION("REX.W for 64-bit operands")
     {
          auto result =
               ecpps::codegen::x86_64::GenerateMovRegToReg64(ecpps::codegen::x86_64::Rax, ecpps::codegen::x86_64::Rbx);
          REQUIRE(!result.empty());
          REQUIRE((result.size() >= 3));
          // REX.W prefix should be 0x48 for simple reg-to-reg 64-bit operations
          REQUIRE((result[0] >= std::byte{0x48} && result[0] <= std::byte{0x4F}));
          INFO("REX.W prefix = 0x48-0x4F for 64-bit operations");
     }

     SECTION("REX for extended registers (R8)")
     {
          auto result =
               ecpps::codegen::x86_64::GenerateMovRegToReg64(ecpps::codegen::x86_64::Rax, ecpps::codegen::x86_64::R8);
          REQUIRE(!result.empty());
          REQUIRE((result.size() >= 3));
          // When using R8-R15, REX.B bit should be set
          REQUIRE((result[0] >= std::byte{0x40}));
          INFO("REX prefix with extended register encoding (R8-R15)");
     }

     SECTION("REX for R15 (highest extended register)")
     {
          auto result =
               ecpps::codegen::x86_64::GenerateMovRegToReg64(ecpps::codegen::x86_64::R15, ecpps::codegen::x86_64::Rax);
          REQUIRE(!result.empty());
          REQUIRE((result.size() >= 3));
          // R15 requires REX prefix
          REQUIRE((result[0] >= std::byte{0x40}));
          INFO("REX prefix for R15 register");
     }

     SECTION("32-bit operations on extended registers")
     {
          auto result =
               ecpps::codegen::x86_64::GenerateMovRegToReg32(ecpps::codegen::x86_64::R8, ecpps::codegen::x86_64::R9);
          REQUIRE(!result.empty());
          // 32-bit operations with extended registers still need REX
          REQUIRE((result.size() >= 3));
          INFO("REX prefix required even for 32-bit ops on R8-R15");
     }
}

TEST_CASE("x86-64 Opcodes - Stack operations", "[codegen][x86_64][opcodes]")
{
     using namespace testHelpers;
     SECTION("PUSH RAX")
     {
          auto result = ecpps::codegen::x86_64::GeneratePushReg64(ecpps::codegen::x86_64::Rax);
          REQUIRE(!result.empty());
          REQUIRE((result.size() == 1));
          REQUIRE((result[0] == std::byte{0x50}));
          INFO("PUSH RAX = 0x50");
     }

     SECTION("PUSH RBX")
     {
          auto result = ecpps::codegen::x86_64::GeneratePushReg64(ecpps::codegen::x86_64::Rbx);
          REQUIRE(!result.empty());
          REQUIRE((result.size() == 1));
          REQUIRE((result[0] == std::byte{0x53}));
          INFO("PUSH RBX = 0x53");
     }

     SECTION("PUSH R8 (extended register)")
     {
          auto result = ecpps::codegen::x86_64::GeneratePushReg64(ecpps::codegen::x86_64::R8);
          REQUIRE(!result.empty());
          REQUIRE((result.size() == 2)); // REX prefix + opcode
          INFO("PUSH R8 requires REX prefix");
     }

     SECTION("POP RAX")
     {
          auto result = ecpps::codegen::x86_64::GeneratePopReg64(ecpps::codegen::x86_64::Rax);
          REQUIRE(!result.empty());
          REQUIRE((result.size() == 1));
          REQUIRE((result[0] == std::byte{0x58}));
          INFO("POP RAX = 0x58");
     }

     SECTION("POP RCX")
     {
          auto result = ecpps::codegen::x86_64::GeneratePopReg64(ecpps::codegen::x86_64::Rcx);
          REQUIRE(!result.empty());
          REQUIRE((result.size() == 1));
          REQUIRE((result[0] == std::byte{0x59}));
          INFO("POP RCX = 0x59");
     }

     SECTION("POP R15 (extended register)")
     {
          auto result = ecpps::codegen::x86_64::GeneratePopReg64(ecpps::codegen::x86_64::R15);
          REQUIRE(!result.empty());
          REQUIRE((result.size() == 2)); // REX prefix + opcode
          INFO("POP R15 requires REX prefix");
     }
}

TEST_CASE("x86-64 Opcodes - Control flow", "[codegen][x86_64][opcodes]")
{
     using namespace testHelpers;
     SECTION("RET instruction")
     {
          auto result = ecpps::codegen::x86_64::GenerateRet();
          REQUIRE((result.size() == 1));
          REQUIRE((result[0] == std::byte{0xC3}));
          INFO("RET = 0xC3 (near return)");
     }

     SECTION("CALL indirect via displacement")
     {
          auto result = ecpps::codegen::x86_64::GenerateIndirectCall(0x1000);
          REQUIRE(!result.empty());
          INFO("CALL [RIP + displacement] encoding");
     }

     SECTION("CALL register indirect")
     {
          auto result = ecpps::codegen::x86_64::GenerateRegisterCall(ecpps::codegen::x86_64::Rax);
          REQUIRE(!result.empty());
          REQUIRE((result.size() >= 2));
          INFO("CALL RAX (register indirect call)");
     }

     SECTION("CALL via R11")
     {
          auto result = ecpps::codegen::x86_64::GenerateRegisterCall(ecpps::codegen::x86_64::R11);
          REQUIRE(!result.empty());
          INFO("CALL R11 (extended register indirect call)");
     }

     SECTION("NOP instruction")
     {
          auto result = ecpps::codegen::x86_64::GenerateNop();
          REQUIRE((result.size() == 1));
          REQUIRE((result[0] == std::byte{0x90}));
          INFO("NOP = 0x90 (no operation)");
     }

     SECTION("UD2 instruction (undefined opcode)")
     {
          auto result = ecpps::codegen::x86_64::GenerateUD2();
          REQUIRE(!result.empty());
          INFO("UD2 (generates #UD exception for unreachable code)");
     }
}

TEST_CASE("x86-64 Opcodes - LEA instruction", "[codegen][x86_64][opcodes]")
{
     using namespace testHelpers;
     SECTION("LEA RAX, [RBX + 0]")
     {
          auto result =
               ecpps::codegen::x86_64::GenerateLeaToReg(ecpps::codegen::x86_64::Rbx, 0, ecpps::codegen::x86_64::Rax);
          REQUIRE(!result.empty());
          INFO("LEA RAX, [RBX] - load effective address");
     }

     SECTION("LEA RCX, [RDX + 0x10]")
     {
          auto result =
               ecpps::codegen::x86_64::GenerateLeaToReg(ecpps::codegen::x86_64::Rdx, 0x10, ecpps::codegen::x86_64::Rcx);
          REQUIRE(!result.empty());
          INFO("LEA RCX, [RDX + 0x10] - effective address calculation");
     }

     SECTION("LEA with large displacement")
     {
          auto result = ecpps::codegen::x86_64::GenerateLeaToReg(ecpps::codegen::x86_64::Rsp, 0x1000,
                                                                 ecpps::codegen::x86_64::Rax);
          REQUIRE(!result.empty());
          INFO("LEA RAX, [RSP + 0x1000] - large displacement");
     }

     SECTION("LEA with extended register source")
     {
          auto result =
               ecpps::codegen::x86_64::GenerateLeaToReg(ecpps::codegen::x86_64::R10, 0x20, ecpps::codegen::x86_64::Rax);
          REQUIRE(!result.empty());
          INFO("LEA RAX, [R10 + 0x20] - extended register addressing");
     }

     SECTION("LEA with extended register destination")
     {
          auto result =
               ecpps::codegen::x86_64::GenerateLeaToReg(ecpps::codegen::x86_64::Rbx, 0x8, ecpps::codegen::x86_64::R12);
          REQUIRE(!result.empty());
          INFO("LEA R12, [RBX + 0x8] - extended register as destination");
     }

     SECTION("LEA for address arithmetic (no memory access)")
     {
          auto result =
               ecpps::codegen::x86_64::GenerateLeaToReg(ecpps::codegen::x86_64::Rdi, 0, ecpps::codegen::x86_64::Rsi);
          REQUIRE(!result.empty());
          INFO("LEA RSI, [RDI] - copy address without dereferencing");
     }
}

TEST_CASE("x86-64 positive high-bit immediates retain a zero upper word", "[codegen][spill]")
{
     using namespace testHelpers;
     CHECK(AreEqual(
          ecpps::codegen::x86_64::GenerateMovImmToMem64(0, 0, 0xffffffffULL),
          {0xc7_b, 0x00_b, 0xff_b, 0xff_b, 0xff_b, 0xff_b, 0xc7_b, 0x40_b, 0x04_b, 0x00_b, 0x00_b, 0x00_b, 0x00_b}));
     CHECK(AreEqual(ecpps::codegen::x86_64::GenerateMovImmToMem64(0, 0, 0xffffffffffffffffULL),
                    {0x48_b, 0xc7_b, 0x00_b, 0xff_b, 0xff_b, 0xff_b, 0xff_b}));
}
