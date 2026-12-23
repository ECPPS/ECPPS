#include <algorithm>
#include "CodeGeneration/AbstractNodes.h"
#define CATCH_CONFIG_MAIN
#include <CodeGeneration/Emitters/x86_64/x86_64.h>
#include <CodeGeneration/Nodes.h>
#include <CodeGeneration/PseudoAssembly.h>
#include <Execution/Context.h>
#include <IRTestHelpers.h>
#include <Machine/Encoders/Backends/x86_64/Core/encoder.h>
#include <Machine/Encoders/Backends/x86_64/Platforms/Linux/Linux.h>
#include <Machine/Encoders/Backends/x86_64/Platforms/Windows/Windows.h>
#include <Optimiser/passes/deadCode.h>
#include <TypeSystem/ArithmeticTypes.h>
#include <catch_amalgamated.hpp>
#include <array>
#include <cstddef>
#include <memory>
#include <string>
#include <string_view>
#if defined(__linux__) && defined(__x86_64__)
#include <sys/mman.h>
#include <cstring>
#endif

using namespace irTestHelpers;

namespace
{
     ecpps::ir::SSAPointer MakeSSA(ecpps::BumpAllocator& allocator, const std::size_t index)
     {
          return ecpps::ir::SSAPointer{new (allocator) ecpps::ir::SingleAssignRegisterNode(
               index, ecpps::ir::RegisterPriorityInfo{.regClass = ecpps::ir::RegisterClass::Temporary}, 32, 4, Source)};
     }

     std::vector<ecpps::ir::abstract::Instruction> EncodeSpilledRegisters(
          const std::vector<ecpps::ir::abstract::VirtualInstruction>& instructions, const std::size_t registerCount)
     {
          ecpps::abi::api::Target target{};
          target.EnsureVRM();
          target.platform = std::make_unique<ecpps::abi::encoders::x8664::LinuxPlatform>(nullptr);
          for (std::size_t index = 0; index < registerCount; index++)
               target.registerMap->Describe(index, 64, ecpps::ir::abstract::AllocationClass::Allocation);

          ecpps::abi::encoders::x8664::X8664VirtualInstructionEncoder encoder{
               target, ecpps::abi::encoders::x8664::EncodingSpillage::None};
          return encoder.Encode(instructions);
     }

     bool HasOpcode(const std::vector<ecpps::ir::abstract::Instruction>& instructions, const std::size_t opcode)
     {
          return std::ranges::any_of(instructions,
                                     [opcode](const ecpps::ir::abstract::Instruction& instruction)
                                     {
                                          return instruction.opcode == opcode;
                                     });
     }
} // namespace

TEST_CASE("IR - Addition lowers to SSA and returns the result", "[unit][ir][codegen]")
{
     Fixture fixture{};
     auto addition = MakeASTNode<ecpps::ast::BinaryOperatorNode>(fixture.astAllocator, fixture.MakeIdentifier("lhs"),
                                                                 ecpps::ast::Operator::Plus,
                                                                 fixture.MakeIdentifier("rhs"), Source);

     ecpps::SBOVector<ecpps::ast::NodePointer> body{};
     body.Push(MakeASTNode<ecpps::ast::ReturnNode>(fixture.astAllocator, std::move(addition), Source));

     std::vector<ecpps::ast::NodePointer> ast{};
     ast.push_back(fixture.MakeFunctionDefinition(
          fixture.MakeFunctionSignature("int", "sum", {{"int", "lhs"}, {"int", "rhs"}}), std::move(body)));
     auto nodes = fixture.Parse(ast);

     const auto* procedure = FindProcedure(nodes, "sum");
     REQUIRE((procedure != nullptr));
     REQUIRE(fixture.diagnostics.diagnosticsList.empty());

     const auto* lhsParameter = FindNode<ecpps::ir::ParameterNode>(procedure->Body());
     REQUIRE((lhsParameter != nullptr));
     const ecpps::ir::ParameterNode* rhsParameter = nullptr;
     for (const auto& node : procedure->Body())
          if (const auto* parameter = dynamic_cast<const ecpps::ir::ParameterNode*>(node.get());
              parameter != nullptr && parameter->Index() == 1)
               rhsParameter = parameter;
     REQUIRE((lhsParameter->Index() == 0));
     REQUIRE((rhsParameter != nullptr));

     const ecpps::ir::SSALoadNode* lhsLoad = nullptr;
     const ecpps::ir::SSALoadNode* rhsLoad = nullptr;
     for (const auto& node : procedure->Body())
          if (const auto* load = dynamic_cast<const ecpps::ir::SSALoadNode*>(node.get()))
          {
               if (&load->Address() == lhsParameter->Result()) lhsLoad = load;
               if (&load->Address() == rhsParameter->Result()) rhsLoad = load;
          }
     REQUIRE((lhsLoad != nullptr));
     REQUIRE((rhsLoad != nullptr));

     const auto* additionNode = FindNode<ecpps::ir::SSAAddNode>(procedure->Body());
     REQUIRE((additionNode != nullptr));
     REQUIRE((&additionNode->Left() == &lhsLoad->Result()));
     REQUIRE((&additionNode->Right() == &rhsLoad->Result()));

     const auto* returnNode = FindNode<ecpps::ir::SSAReturnNode>(procedure->Body());
     REQUIRE((returnNode != nullptr));
     REQUIRE((returnNode->Operand() == &additionNode->Result()));
}

TEST_CASE("IR - Unreachable node emits x86-64 UD2", "[unit][ir][codegen]")
{
     ecpps::ir::SSAUnreachableNode unreachable{Source};
     ecpps::codegen::ParsingContext context{ecpps::abi::ABI::Current()};
     context.ParseNode(&unreachable);

     REQUIRE((context.instructions.size() == 1));
     CHECK((context.instructions.front().type == ecpps::ir::abstract::VirtualInstructionType::Unreachable));

     ecpps::abi::api::Target target{};
     target.EnsureVRM();
     target.platform = std::make_unique<ecpps::abi::encoders::x8664::LinuxPlatform>(nullptr);
     ecpps::abi::encoders::x8664::X8664VirtualInstructionEncoder encoder{target};
     const auto encoded = encoder.Encode(context.instructions);

     REQUIRE((encoded.size() == 1));
     CHECK((encoded.front().opcode == ecpps::abi::encoders::x8664::X8664InstructionName::UD2));

     ecpps::codegen::emitters::X8664Emitter emitter{};
     const auto bytes = emitter.EmitInstruction(encoded.front());
     REQUIRE((bytes.size() == 2));
     CHECK((bytes[0] == std::byte{0x0f}));
     CHECK((bytes[1] == std::byte{0x0b}));
}

TEST_CASE("Codegen - Taking a scalar allocation address spills its current value", "[unit][ir][codegen][regression]")
{
     using namespace ecpps::ir::abstract;
     using ecpps::abi::encoders::x8664::X8664InstructionName;

     ecpps::abi::api::Target target{};
     target.EnsureVRM();
     target.platform = std::make_unique<ecpps::abi::encoders::x8664::LinuxPlatform>(nullptr);
     target.registerMap->Describe(VirtualRegister{0}, 32, AllocationClass::Allocation);
     target.registerMap->Describe(VirtualRegister{1}, 64, AllocationClass::Temporary);
     target.registerMap->Describe(VirtualRegister{2}, 32, AllocationClass::Temporary);
     ecpps::abi::encoders::x8664::X8664VirtualInstructionEncoder encoder{
          target, ecpps::abi::encoders::x8664::EncodingSpillage::Aggressive};

     const auto encoded = encoder.Encode({
          {.type = VirtualInstructionType::CopyInteger, .operands = {VirtualRegister{0}, VirtualRegister{12}}},
          {.type = VirtualInstructionType::AddressOf, .operands = {VirtualRegister{1}, VirtualRegister{0}}},
          {.type = VirtualInstructionType::CopyInteger, .operands = {VirtualRegister{2}, VirtualRegister{13}}},
          {.type = VirtualInstructionType::IndirectStore, .operands = {VirtualRegister{1}, VirtualRegister{2}}},
     });

     const auto address = std::ranges::find_if(encoded,
                                               [](const auto& instruction)
                                               {
                                                    return instruction.opcode == X8664InstructionName::Lea;
                                               });
     REQUIRE(address != encoded.end());
     REQUIRE(address != encoded.begin());
     CHECK(std::prev(address)->opcode == X8664InstructionName::Mov);
}

TEST_CASE("Codegen - Addressing an uninitialised allocation does not materialise an unknown value",
          "[unit][ir][codegen][regression]")
{
     using namespace ecpps::ir::abstract;
     using ecpps::abi::encoders::x8664::X8664InstructionName;

     ecpps::abi::api::Target target{};
     target.EnsureVRM();
     target.platform = std::make_unique<ecpps::abi::encoders::x8664::LinuxPlatform>(nullptr);
     target.registerMap->Describe(VirtualRegister{0}, 32, AllocationClass::Allocation);
     target.registerMap->Describe(VirtualRegister{1}, 64, AllocationClass::Temporary);
     target.registerMap->Describe(VirtualRegister{2}, 32, AllocationClass::Temporary);
     target.registerMap->Describe(VirtualRegister{3}, 32, AllocationClass::Temporary);
     ecpps::abi::encoders::x8664::X8664VirtualInstructionEncoder encoder{
          target, ecpps::abi::encoders::x8664::EncodingSpillage::Aggressive};

     const auto encoded = encoder.Encode({
          {.type = VirtualInstructionType::AddressOf, .operands = {VirtualRegister{1}, VirtualRegister{0}}},
          {.type = VirtualInstructionType::CopyInteger, .operands = {VirtualRegister{2}, VirtualRegister{13}}},
          {.type = VirtualInstructionType::IndirectStore, .operands = {VirtualRegister{1}, VirtualRegister{2}}},
          {.type = VirtualInstructionType::CopyInteger, .operands = {VirtualRegister{0}, VirtualRegister{17}}},
          {.type = VirtualInstructionType::Indirection, .operands = {VirtualRegister{3}, VirtualRegister{1}}},
          {.type = VirtualInstructionType::Return, .operands = {VirtualRegister{3}}},
     });

     const auto address = std::ranges::find_if(encoded,
                                               [](const auto& instruction)
                                               {
                                                    return instruction.opcode == X8664InstructionName::Lea;
                                               });
     REQUIRE(address != encoded.end());
     CHECK(std::ranges::none_of(encoded.begin(), address,
                                [&encoder](const auto& instruction)
                                {
                                     return encoder.Stringify(instruction).find("[locals +") != std::string::npos;
                                }));
     CHECK(std::ranges::any_of(encoded,
                               [&encoder](const auto& instruction)
                               {
                                    return encoder.Stringify(instruction).find("MOV.32 [locals +") != std::string::npos;
                               }));
}

TEST_CASE("Codegen - Readdressing a mutated allocation does not restore its old value",
          "[unit][ir][codegen][regression]")
{
     using namespace ecpps::ir::abstract;

     ecpps::abi::api::Target target{};
     target.EnsureVRM();
     target.platform = std::make_unique<ecpps::abi::encoders::x8664::LinuxPlatform>(nullptr);
     target.registerMap->Describe(VirtualRegister{0}, 32, AllocationClass::Allocation);
     target.registerMap->Describe(VirtualRegister{1}, 64, AllocationClass::Temporary);
     target.registerMap->Describe(VirtualRegister{2}, 64, AllocationClass::Temporary);
     target.registerMap->Describe(VirtualRegister{3}, 32, AllocationClass::Temporary);
     target.registerMap->Describe(VirtualRegister{4}, 32, AllocationClass::Temporary);
     ecpps::abi::encoders::x8664::X8664VirtualInstructionEncoder encoder{
          target, ecpps::abi::encoders::x8664::EncodingSpillage::Aggressive};

     const auto encoded = encoder.Encode({
          {.type = VirtualInstructionType::CopyInteger, .operands = {VirtualRegister{0}, VirtualRegister{12}}},
          {.type = VirtualInstructionType::AddressOf, .operands = {VirtualRegister{1}, VirtualRegister{0}}},
          {.type = VirtualInstructionType::CopyInteger, .operands = {VirtualRegister{3}, VirtualRegister{13}}},
          {.type = VirtualInstructionType::IndirectStore, .operands = {VirtualRegister{1}, VirtualRegister{3}}},
          {.type = VirtualInstructionType::AddressOf, .operands = {VirtualRegister{2}, VirtualRegister{0}}},
          {.type = VirtualInstructionType::Indirection, .operands = {VirtualRegister{4}, VirtualRegister{2}}},
     });
     const auto stackWrites = std::ranges::count_if(
          encoded,
          [&encoder](const auto& instruction)
          {
               return encoder.Stringify(instruction).find("MOV.32 [locals +") != std::string::npos;
          });
     CHECK(stackWrites == 1);
}

TEST_CASE("Codegen - Address-taking spills copied scalar values", "[unit][ir][codegen][regression]")
{
     using namespace ecpps::ir::abstract;
     using ecpps::abi::encoders::x8664::X8664InstructionName;

     ecpps::abi::api::Target target{};
     target.EnsureVRM();
     target.platform = std::make_unique<ecpps::abi::encoders::x8664::LinuxPlatform>(nullptr);
     target.registerMap->Describe(VirtualRegister{0}, 32, AllocationClass::Allocation);
     target.registerMap->Describe(VirtualRegister{1}, 32, AllocationClass::Temporary);
     target.registerMap->Describe(VirtualRegister{2}, 64, AllocationClass::Temporary);
     target.registerMap->Describe(VirtualRegister{3}, 32, AllocationClass::Temporary);
     ecpps::abi::encoders::x8664::X8664VirtualInstructionEncoder encoder{
          target, ecpps::abi::encoders::x8664::EncodingSpillage::Aggressive};

     const auto encoded = encoder.Encode({
          {.type = VirtualInstructionType::CopyInteger, .operands = {VirtualRegister{1}, VirtualRegister{12}}},
          {.type = VirtualInstructionType::Copy, .operands = {VirtualRegister{0}, VirtualRegister{1}}},
          {.type = VirtualInstructionType::AddressOf, .operands = {VirtualRegister{2}, VirtualRegister{0}}},
          {.type = VirtualInstructionType::CopyInteger, .operands = {VirtualRegister{3}, VirtualRegister{13}}},
          {.type = VirtualInstructionType::IndirectStore, .operands = {VirtualRegister{2}, VirtualRegister{3}}},
     });

     const auto address = std::ranges::find_if(encoded,
                                               [](const auto& instruction)
                                               {
                                                    return instruction.opcode == X8664InstructionName::Lea;
                                               });
     REQUIRE(address != encoded.end());
     REQUIRE(address != encoded.begin());
     CHECK(std::prev(address)->opcode == X8664InstructionName::Mov);
}

TEST_CASE("Codegen - Direct reads after indirect stores reload address-taken allocations",
          "[unit][ir][codegen][regression]")
{
     using namespace ecpps::ir::abstract;

     ecpps::abi::api::Target target{};
     target.EnsureVRM();
     target.platform = std::make_unique<ecpps::abi::encoders::x8664::LinuxPlatform>(nullptr);
     target.registerMap->Describe(VirtualRegister{0}, 32, AllocationClass::Allocation);
     target.registerMap->Describe(VirtualRegister{1}, 64, AllocationClass::Temporary);
     target.registerMap->Describe(VirtualRegister{2}, 32, AllocationClass::Temporary);
     target.registerMap->Describe(VirtualRegister{3}, 32, AllocationClass::Temporary);
     target.registerMap->Describe(VirtualRegister{4}, 32, AllocationClass::Temporary);
     target.registerMap->Describe(VirtualRegister{5}, 32, AllocationClass::Temporary);
     ecpps::abi::encoders::x8664::X8664VirtualInstructionEncoder encoder{
          target, ecpps::abi::encoders::x8664::EncodingSpillage::Aggressive};

     const auto encoded = encoder.Encode({
          {.type = VirtualInstructionType::CopyInteger, .operands = {VirtualRegister{0}, VirtualRegister{12}}},
          {.type = VirtualInstructionType::AddressOf, .operands = {VirtualRegister{1}, VirtualRegister{0}}},
          {.type = VirtualInstructionType::Copy, .operands = {VirtualRegister{2}, VirtualRegister{0}}},
          {.type = VirtualInstructionType::CopyInteger, .operands = {VirtualRegister{3}, VirtualRegister{1}}},
          {
               .type = VirtualInstructionType::Add,
               .operands =
                    {
                         VirtualRegister{4},
                         VirtualRegister{2},
                         VirtualRegister{3},
                    },
          },
          {.type = VirtualInstructionType::IndirectStore, .operands = {VirtualRegister{1}, VirtualRegister{4}}},
          {.type = VirtualInstructionType::Copy, .operands = {VirtualRegister{5}, VirtualRegister{0}}},
          {.type = VirtualInstructionType::Return, .operands = {VirtualRegister{5}}},
     });

     const auto stackLoads = std::ranges::count_if(
          encoded,
          [&encoder](const auto& instruction)
          {
               const auto text = encoder.Stringify(instruction);
               return instruction.opcode == ecpps::abi::encoders::x8664::X8664InstructionName::Mov &&
                      text.find(", [locals +") != std::string::npos;
          });
     CHECK(stackLoads == 1);
}

TEST_CASE("Codegen - Aggressive encoding can keep cold allocations in registers", "[unit][ir][codegen]")
{
     using namespace ecpps::ir::abstract;

     ecpps::abi::api::Target target{};
     target.EnsureVRM();
     target.platform = std::make_unique<ecpps::abi::encoders::x8664::LinuxPlatform>(nullptr);
     target.registerMap->Describe(VirtualRegister{0}, 32, AllocationClass::ColdAllocation);
     ecpps::abi::encoders::x8664::X8664VirtualInstructionEncoder encoder{
          target, ecpps::abi::encoders::x8664::EncodingSpillage::Aggressive};

     const auto encoded = encoder.Encode({
          {.type = VirtualInstructionType::CopyInteger, .operands = {VirtualRegister{0}, VirtualRegister{42}}},
          {.type = VirtualInstructionType::Return, .operands = {VirtualRegister{0}}},
     });

     CHECK(std::ranges::none_of(encoded,
                                [&encoder](const auto& instruction)
                                {
                                     return encoder.Stringify(instruction).find("[locals +") != std::string::npos;
                                }));
}

TEST_CASE("IR - Boolean immediates and stores stringify as boolean values", "[unit][ir][bool]")
{
     Fixture fixture{};
     INFO("cat kitten meow");

     ecpps::ir::SSAImmNode trueImmediate{MakeSSA(fixture.irAllocator, 0), 42, Source, true};
     ecpps::ir::SSAImmNode falseImmediate{MakeSSA(fixture.irAllocator, 1), 0, Source, true};
     CHECK(trueImmediate.ToString(0).ends_with("true"));
     CHECK(falseImmediate.ToString(0).ends_with("false"));

     auto storage = MakeSSA(fixture.irAllocator, 2);
     ecpps::ir::SSAStoreIntegerNode trueStore{storage.get(), 42, ecpps::ir::MemoryAccess{.alignment = 4}, Source, true};
     ecpps::ir::SSAStoreIntegerNode falseStore{storage.get(), 0, ecpps::ir::MemoryAccess{.alignment = 4}, Source, true};
     CHECK(trueStore.ToString(0).ends_with("true"));
     CHECK(falseStore.ToString(0).ends_with("false"));
}

TEST_CASE("IR - Boolean value width is distinct from its object size", "[unit][ir][bool]")
{
     INFO("cat kitten meow");
     ecpps::abi::api::Target target{};
     ecpps::abi::encoders::x8664::X8664VirtualInstructionEncoder encoder{target};
     auto& abi = ecpps::abi::ABI::Current();
     abi.booleanLayout = encoder.BooleanLayout();
     abi.booleanValueWidth = encoder.BooleanValueWidth();

     const ecpps::typeSystem::BooleanType kitten{"bool", ecpps::typeSystem::Qualifiers::None};
     CHECK(kitten.Width() == encoder.BooleanValueWidth());
     CHECK(kitten.Width() == 1);
     CHECK(kitten.Size() == encoder.BooleanLayout().size);
     CHECK(kitten.Width() != kitten.Size() * ecpps::typeSystem::CharWidth);
}

TEST_CASE("Codegen exact string pooling accepts external literal storage", "[unit][ir][codegen]")
{
     std::array<char, 6> executable{'e', 'c', 'p', 'p', 's', '\0'};
     std::array<char, 11> source{'s', 'o', 'u', 'r', 'c', 'e', '.', 'c', 'p', 'p', '\0'};
     std::array<char*, 2> arguments{executable.data(), source.data()};
     ecpps::CompilerConfig config{2, arguments.data()};
     ecpps::codegen::AssemblyContext assembly{config};
     const std::array<ecpps::codegen::Byte, 5> value{u8'h', u8'e', u8'l', u8'l', u8'o'};

     const auto first = assembly.AddString(value);
     const auto duplicate = assembly.AddString(value);

     CHECK((first.indexInTable == duplicate.indexInTable));
     CHECK((first.offset == duplicate.offset));
     CHECK((assembly.GetString(first) == std::u8string_view{value.data(), value.size()}));
}

TEST_CASE("VInst DCE preserves volatile loads and stores", "[unit][ir][codegen][dce]")
{
     Fixture fixture{};
     ecpps::abi::api::Target target{};
     target.EnsureVRM();
     ecpps::codegen::ParsingContext volatileContext{ecpps::abi::ABI::Current()};
     volatileContext.target = &target;

     auto volatileStorage = MakeSSA(fixture.irAllocator, 0);
     const auto* volatileStoragePointer = volatileStorage.get();
     ecpps::ir::AllocationNode volatileAllocation{std::move(volatileStorage), Source};
     volatileContext.ParseAllocateNode(volatileAllocation);
     target.registerMap->ReferenceRegister(ecpps::ir::abstract::VirtualRegister{0});

     const ecpps::ir::MemoryAccess volatileAccess{.isVolatile = true, .alignment = 4};
     ecpps::ir::SSALoadNode volatileLoad{MakeSSA(fixture.irAllocator, 1), volatileStoragePointer, volatileAccess,
                                         Source};
     volatileContext.ParseLoadNode(volatileLoad);
     ecpps::optimisations::OptimiseVirtualInstructions(volatileContext.instructions, *target.registerMap, false, true);

     REQUIRE((volatileContext.instructions.size() == 1));
     REQUIRE((volatileContext.instructions[0].memoryEffect.has_value()));
     CHECK((volatileContext.instructions[0].memoryEffect->access.isVolatile));

     target.registerMap->Reset();
     ecpps::codegen::ParsingContext volatileStoreContext{ecpps::abi::ABI::Current()};
     volatileStoreContext.target = &target;
     auto storeStorage = MakeSSA(fixture.irAllocator, 0);
     const auto* storeStoragePointer = storeStorage.get();
     ecpps::ir::AllocationNode storeAllocation{std::move(storeStorage), Source};
     volatileStoreContext.ParseAllocateNode(storeAllocation);
     ecpps::ir::SSAStoreIntegerNode volatileStore{storeStoragePointer, 7, volatileAccess, Source};
     volatileStoreContext.ParseStoreIntNode(volatileStore);
     ecpps::optimisations::OptimiseVirtualInstructions(volatileStoreContext.instructions, *target.registerMap, false,
                                                       true);

     REQUIRE((volatileStoreContext.instructions.size() == 1));
     REQUIRE((volatileStoreContext.instructions[0].memoryEffect.has_value()));
     CHECK((volatileStoreContext.instructions[0].memoryEffect->isWrite));
     CHECK((volatileStoreContext.instructions[0].memoryEffect->access.isVolatile));
}

TEST_CASE("Codegen - cat comparison materialises and selects numeric values", "[unit][ir][codegen][bool]")
{
     using namespace ecpps::ir::abstract;
     using namespace ecpps::abi::encoders::x8664;
     ecpps::abi::api::Target target{};
     target.EnsureVRM();
     target.platform = std::make_unique<LinuxPlatform>(nullptr);
     const auto alternate = GENERATE(false, true);
     const X8664VirtualInstructionEncoder::BooleanEncoding encoding =
          alternate ? X8664VirtualInstructionEncoder::BooleanEncoding{.falsity = 42, .truth = 165}
                    : X8664VirtualInstructionEncoder::BooleanEncoding{.falsity = 0, .truth = 1};
     X8664VirtualInstructionEncoder encoder{target, EncodingSpillage::Aggressive, FramePointer::Keep, encoding};
     for (std::size_t i = 0; i < 6; i++) target.registerMap->Describe(i, i == 2 ? 8 : 32, AllocationClass::Temporary);
     using enum VirtualInstructionType;
     const VirtualRegister cat{0};
     const VirtualRegister kitten{1};
     const VirtualRegister condition{2};
     const VirtualRegister yes{3};
     const VirtualRegister no{4};
     const VirtualRegister result{5};
     const auto encoded = encoder.Encode({
          {.type = CopyInteger, .operands = {cat, VirtualRegister{256}}},
          {.type = CopyInteger, .operands = {kitten, VirtualRegister{0}}},
          {
               .type = CompareValue,
               .operands =
                    {
                         condition,
                         cat,
                         kitten,
                         VirtualRegister{std::to_underlying(ConditionCode::NotEqual)},
                    },
          },
          {.type = CopyInteger, .operands = {yes, VirtualRegister{1}}},
          {.type = CopyInteger, .operands = {no, VirtualRegister{0}}},
          {.type = Select, .operands = {result, condition, yes, no}},
          {.type = Return, .operands = {result}},
     });
     ecpps::codegen::emitters::X8664Emitter emitter{};
     bool sawSet = false;
     bool sawMove = false;
     for (const auto& instruction : encoded)
     {
          CAPTURE(encoder.Stringify(instruction));
          if (instruction.opcode == X8664InstructionName::Setcc) sawSet = true;
          if (instruction.opcode == X8664InstructionName::Cmov) sawMove = true;
          if (instruction.opcode != X8664InstructionName::Ret)
               CHECK_FALSE(emitter.EmitInstruction(instruction).empty());
     }
     CHECK(sawSet);
     CHECK(sawMove);
}

TEST_CASE("Codegen - multiplication with an immediate factor keeps allocator ownership", "[unit][ir][codegen][x86_64]")
{
     using namespace ecpps::ir::abstract;
     using namespace ecpps::abi::encoders::x8664;

     ecpps::abi::api::Target target{};
     target.EnsureVRM();
     target.platform = std::make_unique<LinuxPlatform>(nullptr);
     for (std::size_t index = 0; index < 5; index++)
          target.registerMap->Describe(index, 32, AllocationClass::Temporary);

     X8664VirtualInstructionEncoder encoder{target};
     const VirtualRegister left{0};
     const VirtualRegister factor{1};
     const VirtualRegister product{2};
     const VirtualRegister addend{3};
     const VirtualRegister result{4};
     using enum VirtualInstructionType;

     const auto encoded = encoder.Encode({
          {.type = CopyInteger, .operands = {left, VirtualRegister{3}}},
          {.type = CopyInteger, .operands = {factor, VirtualRegister{4}}},
          {.type = Multiplication, .operands = {product, left, factor}},
          {.type = CopyInteger, .operands = {addend, VirtualRegister{1}}},
          {.type = Add, .operands = {result, product, addend}},
          {.type = Return, .operands = {result}},
     });

     bool emittedMultiply = false;
     for (const auto& instruction : encoded)
          if (instruction.opcode == X8664InstructionName::Mul) emittedMultiply = true;

     CHECK(emittedMultiply);
}

TEST_CASE("Codegen - division with immediate operands keeps allocator ownership", "[unit][ir][codegen][x86_64]")
{
     using namespace ecpps::ir::abstract;
     using namespace ecpps::abi::encoders::x8664;

     ecpps::abi::api::Target target{};
     target.EnsureVRM();
     target.platform = std::make_unique<LinuxPlatform>(nullptr);
     for (std::size_t index = 0; index < 5; index++)
          target.registerMap->Describe(index, 32, AllocationClass::Temporary);

     X8664VirtualInstructionEncoder encoder{target};
     const VirtualRegister dividend{0};
     const VirtualRegister divisor{1};
     const VirtualRegister quotient{2};
     const VirtualRegister addend{3};
     const VirtualRegister result{4};
     using enum VirtualInstructionType;

     const auto encoded = encoder.Encode({
          {.type = CopyInteger, .operands = {dividend, VirtualRegister{40}}},
          {.type = CopyInteger, .operands = {divisor, VirtualRegister{2}}},
          {.type = Division, .operands = {quotient, dividend, divisor}},
          {.type = CopyInteger, .operands = {addend, VirtualRegister{1}}},
          {.type = Add, .operands = {result, quotient, addend}},
          {.type = Return, .operands = {result}},
     });

     bool emittedDivide = false;
     for (const auto& instruction : encoded)
          if (instruction.opcode == X8664InstructionName::Div) emittedDivide = true;

     CHECK(emittedDivide);
}

TEST_CASE("Codegen - addition materialises spilled operands", "[unit][ir][codegen][x86_64][regression]")
{
     using namespace ecpps::ir::abstract;
     using namespace ecpps::abi::encoders::x8664;

     ecpps::abi::api::Target target{};
     target.EnsureVRM();
     target.platform = std::make_unique<LinuxPlatform>(nullptr);
     for (std::size_t index = 0; index < 3; index++)
          target.registerMap->Describe(index, 32, AllocationClass::Allocation);

     X8664VirtualInstructionEncoder encoder{target, EncodingSpillage::None};
     const VirtualRegister left{0};
     const VirtualRegister right{1};
     const VirtualRegister result{2};
     using enum VirtualInstructionType;

     const auto encoded = encoder.Encode({
          {.type = CopyInteger, .operands = {left, VirtualRegister{40}}},
          {.type = CopyInteger, .operands = {right, VirtualRegister{2}}},
          {.type = Add, .operands = {result, left, right}},
          {.type = Return, .operands = {result}},
     });

     bool emittedAdd = false;
     for (const auto& instruction : encoded)
          if (instruction.opcode == X8664InstructionName::Add) emittedAdd = true;

     CHECK(emittedAdd);
}

TEST_CASE("Codegen - spilled bitwise and shift operands materialise", "[unit][ir][codegen][x86_64][regression]")
{
     using namespace ecpps::ir::abstract;
     using ecpps::abi::encoders::x8664::X8664InstructionName;
     using enum VirtualInstructionType;

     const auto andCode = EncodeSpilledRegisters(
          {
               {.type = CopyInteger, .operands = {VirtualRegister{0}, VirtualRegister{7}}},
               {.type = CopyInteger, .operands = {VirtualRegister{1}, VirtualRegister{3}}},
               {.type = BinaryAnd, .operands = {VirtualRegister{2}, VirtualRegister{0}, VirtualRegister{1}}},
               {.type = Return, .operands = {VirtualRegister{2}}},
          },
          3);
     const auto orCode = EncodeSpilledRegisters(
          {
               {.type = CopyInteger, .operands = {VirtualRegister{0}, VirtualRegister{7}}},
               {.type = CopyInteger, .operands = {VirtualRegister{1}, VirtualRegister{3}}},
               {.type = BinaryOr, .operands = {VirtualRegister{2}, VirtualRegister{0}, VirtualRegister{1}}},
               {.type = Return, .operands = {VirtualRegister{2}}},
          },
          3);
     const auto xorCode = EncodeSpilledRegisters(
          {
               {.type = CopyInteger, .operands = {VirtualRegister{0}, VirtualRegister{7}}},
               {.type = CopyInteger, .operands = {VirtualRegister{1}, VirtualRegister{3}}},
               {.type = BinaryXor, .operands = {VirtualRegister{2}, VirtualRegister{0}, VirtualRegister{1}}},
               {.type = Return, .operands = {VirtualRegister{2}}},
          },
          3);
     const auto notCode = EncodeSpilledRegisters(
          {
               {.type = CopyInteger, .operands = {VirtualRegister{0}, VirtualRegister{7}}},
               {.type = BitwiseNot, .operands = {VirtualRegister{1}, VirtualRegister{0}}},
               {.type = Return, .operands = {VirtualRegister{1}}},
          },
          2);
     const auto leftShiftCode = EncodeSpilledRegisters(
          {
               {.type = CopyInteger, .operands = {VirtualRegister{0}, VirtualRegister{7}}},
               {.type = CopyInteger, .operands = {VirtualRegister{1}, VirtualRegister{3}}},
               {.type = LeftShift, .operands = {VirtualRegister{2}, VirtualRegister{0}, VirtualRegister{1}}},
               {.type = Return, .operands = {VirtualRegister{2}}},
          },
          3);
     const auto rightShiftCode = EncodeSpilledRegisters(
          {
               {.type = CopyInteger, .operands = {VirtualRegister{0}, VirtualRegister{7}}},
               {.type = CopyInteger, .operands = {VirtualRegister{1}, VirtualRegister{3}}},
               {.type = RightShift, .operands = {VirtualRegister{2}, VirtualRegister{0}, VirtualRegister{1}}},
               {.type = Return, .operands = {VirtualRegister{2}}},
          },
          3);

     CHECK(HasOpcode(andCode, X8664InstructionName::BinaryAnd));
     CHECK(HasOpcode(orCode, X8664InstructionName::BinaryOr));
     CHECK(HasOpcode(xorCode, X8664InstructionName::BinaryXor));
     CHECK(HasOpcode(notCode, X8664InstructionName::BitwiseNot));
     CHECK(HasOpcode(leftShiftCode, X8664InstructionName::LeftShift));
     CHECK(HasOpcode(rightShiftCode, X8664InstructionName::RightShift));
}

TEST_CASE("Codegen - spilled address results materialise", "[unit][ir][codegen][x86_64][regression]")
{
     using namespace ecpps::ir::abstract;
     using ecpps::abi::encoders::x8664::X8664InstructionName;
     using enum VirtualInstructionType;

     const auto addressCode = EncodeSpilledRegisters(
          {
               {.type = CopyInteger, .operands = {VirtualRegister{0}, VirtualRegister{7}}},
               {.type = AddressOf, .operands = {VirtualRegister{1}, VirtualRegister{0}}},
               {.type = Return, .operands = {VirtualRegister{1}}},
          },
          2);
     const auto stringCode = EncodeSpilledRegisters(
          {
               {.type = LoadStringAddress, .operands = {VirtualRegister{0}, VirtualRegister{1}, VirtualRegister{3}}},
               {.type = Return, .operands = {VirtualRegister{0}}},
          },
          1);

     CHECK(HasOpcode(addressCode, X8664InstructionName::Lea));
     CHECK(HasOpcode(stringCode, X8664InstructionName::Lea));
}

namespace
{
     using namespace ecpps::ir::abstract;
     using namespace ecpps::abi::encoders::x8664;
     using enum VirtualInstructionType;
     using Op = X8664InstructionName;

     struct SpillFixture
     {
          ecpps::abi::api::Target target{};
          ecpps::ir::FunctionScope function{};

          explicit SpillFixture(bool windows = false)
          {
               target.EnsureVRM();
               if (windows) target.platform = std::make_unique<WindowsPlatform>(nullptr);
               else
                    target.platform = std::make_unique<LinuxPlatform>(nullptr);
               function.returnType = ecpps::typeSystem::g_int.get();
               for (std::size_t index = 0; index < 8; index++)
               {
                    function.parameters.push_back({.name = "arg", .type = function.returnType});
                    target.registerMap->Describe(index, 64, AllocationClass::Allocation);
               }
          }

          std::vector<Instruction> Encode(const std::vector<VirtualInstruction>& input,
                                          EncodingSpillage mode = EncodingSpillage::None,
                                          FramePointer frame = FramePointer::Keep)
          {
               X8664VirtualInstructionEncoder encoder{target, mode, frame};
               encoder.SetFunctionCallTable({&function});
               auto code = encoder.Encode(input);
               encoder.Finalise(code);
               ecpps::codegen::emitters::X8664Emitter emitter{};
               for (const auto& instruction : code)
                    if (instruction.opcode != Op::Label) REQUIRE_FALSE(emitter.EmitInstruction(instruction).empty());
               return code;
          }
     };

     constexpr VirtualRegister x{0}, y{1}, z{2}, resultReg{3};

     TEST_CASE("Codegen - spilled call results execute once", "[spill][codegen]")
     {
          for (const bool indirect : {false, true})
          {
               SpillFixture fixture{};
               std::vector<VirtualInstruction> input{{.type = CopyInteger, .operands = {x, {4096}}}};
               if (indirect) input.push_back({.type = CallWithResult, .operands = {y, x, x}});
               else
                    input.push_back({.type = CallWithResult, .operands = {y, x}});
               input.push_back({.type = BinaryXor, .operands = {z, y, y}});
               input.push_back({.type = Return, .operands = {z}});
               const auto code = fixture.Encode(input);
               CHECK(std::ranges::count(code, Op::Call, &Instruction::opcode) == 1);
          }
     }

     TEST_CASE("Codegen - spilled parameters feed subtraction", "[spill][codegen]")
     {
          SpillFixture fixture{};
          const auto code = fixture.Encode({
               {.type = CopyParameter, .operands = {x, x, x}},
               {.type = CopyParameter, .operands = {x, y, y}},
               {.type = Sub, .operands = {z, x, y}},
               {.type = Return, .operands = {z}},
          });
          CHECK(HasOpcode(code, Op::Sub));
     }

     TEST_CASE("Codegen - extended spills feed register consumers", "[spill][codegen]")
     {
          const auto operation =
               GENERATE(SignExtension, ZeroExtension, SignExtendAndReinterpret, ZeroExtendAndReinterpret);
          const bool spilled = GENERATE(false, true);
          SpillFixture fixture{};
          fixture.target.registerMap->Describe(x, 8,
                                               spilled ? AllocationClass::Allocation : AllocationClass::Temporary);
          const auto code = fixture.Encode({
               {.type = CopyInteger, .operands = {x, {128}}},
               {.type = operation, .operands = {y, x}},
               {.type = BitwiseNot, .operands = {z, y}},
               {.type = Return, .operands = {z}},
          });
          CHECK(HasOpcode(code, Op::BitwiseNot));
     }

     TEST_CASE("Codegen - reloaded spill passed on stack", "[spill][codegen]")
     {
          SpillFixture fixture{};
          const auto code = fixture.Encode({
               {.type = CopyInteger, .operands = {x, {9}}},
               {.type = BitwiseNot, .operands = {y, x}},
               {.type = PassArgument, .operands = {x, x, {6}}},
               {.type = Call, .operands = {x}},
               {.type = Return, .operands = {x}},
          });
          CHECK(HasOpcode(code, Op::Call));
     }

     TEST_CASE("Codegen - wide subtraction immediate", "[spill][codegen]")
     {
          SpillFixture fixture{};
          fixture.target.registerMap->Describe(y, 64, AllocationClass::Temporary);
          const auto code = fixture.Encode({
               {.type = CopyInteger, .operands = {x, {4}}},
               {.type = CopyInteger, .operands = {y, {0xffffffff}}},
               {.type = Sub, .operands = {z, x, y}},
               {.type = Return, .operands = {z}},
          });
          CHECK(HasOpcode(code, Op::Sub));
     }

     TEST_CASE("Codegen - overwritten spills do not retain their old colour", "[spill][codegen]")
     {
          const auto op = GENERATE(CopyTrue, CopyFalse, CompareValue, Select, Copy);
          SpillFixture fixture{};
          fixture.target.registerMap->Describe(y, 64, AllocationClass::Temporary);
          std::vector<VirtualInstruction> input{
               {.type = CopyInteger, .operands = {x, {5}}},
               {.type = CopyInteger, .operands = {y, {12}}},
               {.type = BitwiseNot, .operands = {z, x}},
          };
          if (op == Copy)
          {
               input.push_back({.type = Call, .operands = {x}});
               input.push_back({.type = BitwiseNot, .operands = {z, x}});
               input.push_back({.type = Copy, .operands = {x, y}});
          }
          else if (op == CompareValue)
               input.push_back({.type = op, .operands = {x, y, z, {0}}});
          else if (op == Select)
               input.push_back({.type = op, .operands = {x, y, z, y}});
          else
               input.push_back({.type = op, .operands = {x}});
          input.push_back({.type = BitwiseNot, .operands = {resultReg, x}});
          input.push_back({.type = Return, .operands = {resultReg}});
          CHECK(HasOpcode(fixture.Encode(input), Op::Ret));
     }

     TEST_CASE("Codegen - repeated subtraction releases its input", "[spill][codegen]")
     {
          SpillFixture fixture{};
          const auto code = fixture.Encode({
               {.type = CopyInteger, .operands = {x, {33}}},
               {.type = Sub, .operands = {z, x, x}},
               {.type = Return, .operands = {z}},
          });
          CHECK_FALSE(fixture.target.registerMap->IsMaterialised(x));
          CHECK(HasOpcode(code, Op::Ret));
     }

     TEST_CASE("Codegen - incoming stack slots include the ABI reserve", "[spill][codegen]")
     {
          const bool windows = GENERATE(false, true);
          const auto frame = GENERATE(FramePointer::Keep, FramePointer::Omit);
          SpillFixture fixture{windows};
          const auto first = fixture.target.platform->IntegerParameterRegisterCount();
          const auto code = fixture.Encode(
               {
                    {.type = CopyParameter, .operands = {x, x, {first}}},
                    {.type = CopyParameter, .operands = {x, y, {first + 1}}},
                    {.type = Sub, .operands = {z, x, y}},
                    {.type = Return, .operands = {z}},
               },
               EncodingSpillage::None, frame);
          std::vector<std::int32_t> offsets{};
          for (const auto& instruction : code)
          {
               if (instruction.opcode != Op::Mov) continue;
               const auto& move =
                    *std::launder(reinterpret_cast<const MovInstruction*>(instruction.description.data()));
               if (const auto* memory = std::get_if<MemoryOperand>(&move.source);
                   memory != nullptr && memory->offset > 0)
                    offsets.push_back(memory->offset);
          }
          REQUIRE(offsets.size() >= 2);
          const int reserve = windows ? 32 : 0;
          CHECK(offsets[0] == (frame == FramePointer::Keep ? 16 : 32 + reserve) + reserve);
          CHECK(offsets[1] == offsets[0] + 8);
     }

     TEST_CASE("Codegen - narrow outgoing arguments read only their source width", "[spill][codegen]")
     {
          const bool windows = GENERATE(false, true);
          SpillFixture fixture{windows};
          fixture.target.registerMap->Describe(x, 8, AllocationClass::Allocation);
          const auto first = fixture.target.platform->IntegerParameterRegisterCount();
          const auto code = fixture.Encode({
               {.type = CopyInteger, .operands = {x, {128}}},
               {.type = PassArgument, .operands = {x, x, {first}}},
               {.type = Call, .operands = {x}},
               {.type = Return, .operands = {}},
          });
          if (windows) CHECK(HasOpcode(code, Op::ZeroExtend));
          else
          {
               bool narrowLoad = false;
               for (const auto& instruction : code)
               {
                    if (instruction.opcode != Op::Mov) continue;
                    const auto& move =
                         *std::launder(reinterpret_cast<const MovInstruction*>(instruction.description.data()));
                    if (std::holds_alternative<MemoryOperand>(move.source)) narrowLoad = move.width == Width::W8;
               }
               CHECK(narrowLoad);
          }
     }

#if defined(__linux__) && defined(__x86_64__)
     struct UnmapCode
     {
          std::size_t size;
          void operator()(void* address) const noexcept
          {
               std::ignore = munmap(address, size);
          }
     };

     std::uint64_t RunScalar(const std::vector<Instruction>& code)
     {
          ecpps::codegen::emitters::X8664Emitter emitter{};
          ecpps::codegen::Routine routine{};
          routine.physicalInstructions = code;
          auto bytes = emitter.EmitRoutine(routine);
          emitter.PatchCalls(bytes, routine);
          void* address = mmap(nullptr, bytes.size(), PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
          REQUIRE(address != MAP_FAILED);
          const std::unique_ptr<void, UnmapCode> mapping{address, UnmapCode{bytes.size()}};
          std::memcpy(mapping.get(), bytes.data(), bytes.size());
          REQUIRE(mprotect(mapping.get(), bytes.size(), PROT_READ | PROT_EXEC) == 0);
          using Function = std::uint64_t (*)();
          return reinterpret_cast<Function>(mapping.get())();
     }

     TEST_CASE("Codegen - integer extensions preserve the source bit pattern", "[spill][codegen]")
     {
          const auto operation = GENERATE(SignExtension, ZeroExtension);
          const auto sourceClass = GENERATE(AllocationClass::Temporary, AllocationClass::Allocation);
          const auto destinationClass = GENERATE(AllocationClass::Temporary, AllocationClass::Allocation);
          const auto destinationBits = GENERATE(16uz, 32uz, 64uz);
          for (const auto bits : {8uz, 16uz, 32uz})
          {
               if (bits >= destinationBits) continue;
               const auto sign = 1uz << (bits - 1);
               const auto mask = (sign * 2) - 1;
               for (const auto literal : {0uz, sign - 1, sign, mask, mask + 1, ~0uz})
               {
                    CAPTURE(bits, literal, operation, sourceClass, destinationClass, destinationBits);
                    SpillFixture fixture{};
                    fixture.target.registerMap->Describe(x, bits, sourceClass);
                    fixture.target.registerMap->Describe(y, destinationBits, destinationClass);
                    const auto code = fixture.Encode({
                         {.type = CopyInteger, .operands = {x, {literal}}},
                         {.type = operation, .operands = {y, x}},
                         {.type = Return, .operands = {y}},
                    });
                    auto expected = literal & mask;
                    if (operation == SignExtension && (expected & sign) != 0) expected |= ~mask;
                    const auto destinationMask = ~0uz >> (64 - destinationBits);
                    CHECK((RunScalar(code) & destinationMask) == (expected & destinationMask));
               }
          }
     }

     TEST_CASE("Codegen - scalar copies and aliases preserve current values", "[spill][codegen]")
     {
          const auto mode = GENERATE(EncodingSpillage::None, EncodingSpillage::Moderate, EncodingSpillage::Aggressive);
          const auto frame = GENERATE(FramePointer::Keep, FramePointer::Omit);
          SpillFixture fixture{};
          fixture.target.registerMap->Describe(y, 64, AllocationClass::Temporary);
          const auto code = fixture.Encode(
               {
                    {.type = CopyInteger, .operands = {x, {7}}},
                    {.type = Copy, .operands = {z, x}},
                    {.type = Copy, .operands = {z, z}},
                    {.type = AddressOf, .operands = {y, x}},
                    {.type = BitwiseNot, .operands = {resultReg, x}},
                    {.type = IndirectStore, .operands = {y, z}},
                    {.type = CopyInteger, .operands = {z, {19}}},
                    {.type = IndirectStore, .operands = {y, z}},
                    {.type = Sub, .operands = {resultReg, x, z}},
                    {.type = Return, .operands = {resultReg}},
               },
               mode, frame);
          CHECK(RunScalar(code) == 0);
     }
     std::uint64_t SeventhAndEighth(int /*first*/, int /*second*/, int /*third*/, int /*fourth*/, int /*fifth*/,
                                    int /*sixth*/, std::uint64_t seventh, std::uint64_t eighth)
     {
          return seventh - eighth;
     }

     TEST_CASE("Codegen - repeated stack arguments survive a call", "[spill][codegen]")
     {
          SpillFixture fixture{};
          fixture.target.registerMap->Describe(x, 64, AllocationClass::Temporary);
          const auto code = fixture.Encode({
               {.type = CopyInteger, .operands = {x, {reinterpret_cast<std::uintptr_t>(&SeventhAndEighth)}}},
               {.type = CopyInteger, .operands = {y, {0xffffffff}}},
               {.type = BitwiseNot, .operands = {z, y}},
               {.type = PassArgument, .operands = {{0}, y, {6}}},
               {.type = PassArgument, .operands = {{0}, y, {7}}},
               {.type = CallWithResult, .operands = {resultReg, {0}, x}},
               {.type = Add, .operands = {z, resultReg, y}},
               {.type = Return, .operands = {z}},
          });
          CHECK(RunScalar(code) == 0xffffffffULL);
     }

     TEST_CASE("Codegen - stack definitions replace previous values", "[spill][codegen]")
     {
          const auto op = GENERATE(Copy, Truncate, Reinterpret, ZeroMemory, CopyTrue, CopyFalse);
          SpillFixture fixture{};
          std::vector<VirtualInstruction> input{
               {.type = CopyInteger, .operands = {x, {5}}},
               {.type = CopyInteger, .operands = {y, {42}}},
               {.type = BitwiseNot, .operands = {z, x}},
          };
          if (op == ZeroMemory) input.push_back({.type = op, .operands = {x, {8}}});
          else if (op == CopyTrue || op == CopyFalse)
               input.push_back({.type = op, .operands = {x}});
          else
               input.push_back({.type = op, .operands = {x, y}});
          input.push_back({.type = BitwiseNot, .operands = {z, x}});
          input.push_back({.type = Return, .operands = {z}});
          const auto expected = op == ZeroMemory || op == CopyFalse ? 0ULL : op == CopyTrue ? 1ULL : 42ULL;
          CHECK(RunScalar(fixture.Encode(input)) == ~expected);
     }

     std::uint64_t MutateScalar(std::uint64_t* value)
     {
          *value = 51;
          return 0;
     }

     TEST_CASE("Codegen - escaped scalar reloads after a mutating call", "[spill][codegen]")
     {
          SpillFixture fixture{};
          fixture.target.registerMap->Describe(y, 64, AllocationClass::Temporary);
          const auto code = fixture.Encode({
               {.type = CopyInteger, .operands = {x, {17}}},
               {.type = AddressOf, .operands = {y, x}},
               {.type = CopyInteger, .operands = {z, {reinterpret_cast<std::uintptr_t>(&MutateScalar)}}},
               {.type = PassArgument, .operands = {{0}, y, {0}}},
               {.type = BitwiseNot, .operands = {resultReg, x}},
               {.type = Call, .operands = {{0}, z}},
               {.type = BitwiseNot, .operands = {resultReg, x}},
               {.type = Return, .operands = {resultReg}},
          });
          CHECK(RunScalar(code) == ~51ULL);
     }

     std::uint64_t callCount{};
     std::uint64_t CountCall()
     {
          return ++callCount;
     }

     TEST_CASE("Codegen - indirect calls preserve targets and live results", "[spill][codegen]")
     {
          const auto mode = GENERATE(EncodingSpillage::None, EncodingSpillage::Aggressive);
          SpillFixture fixture{};
          callCount = 0;
          const auto code = fixture.Encode(
               {
                    {.type = CopyInteger, .operands = {x, {reinterpret_cast<std::uintptr_t>(&CountCall)}}},
                    {.type = CallWithResult, .operands = {y, {0}, x}},
                    {.type = CallWithResult, .operands = {z, {0}, x}},
                    {.type = CallWithResult, .operands = {resultReg, {0}, x}},
                    {.type = Sub, .operands = {resultReg, z, y}},
                    {.type = Return, .operands = {resultReg}},
               },
               mode);
          REQUIRE(std::ranges::count(code, Op::Call, &Instruction::opcode) == 3);
          CHECK(RunScalar(code) == 1);
          CHECK(callCount == 3);
     }

     TEST_CASE("Codegen - repeated operands survive fixed register instructions", "[spill][codegen]")
     {
          const auto operation =
               GENERATE(Multiplication, Division, LeftShift, RightShift, BinaryAnd, BinaryOr, BinaryXor);
          SpillFixture fixture{};
          const auto code = fixture.Encode({
               {.type = CopyInteger, .operands = {x, {3}}},
               {.type = operation, .operands = {z, x, x}},
               {.type = Add, .operands = {resultReg, z, x}},
               {.type = Return, .operands = {resultReg}},
          });
          const auto expected = operation == Multiplication                         ? 9
                                : operation == Division                             ? 1
                                : operation == LeftShift                            ? 24
                                : operation == RightShift || operation == BinaryXor ? 0
                                                                                    : 3;
          CHECK(RunScalar(code) == static_cast<std::uint64_t>(expected + 3));
     }

     TEST_CASE("Codegen - dead accumulator can be reused by multiply and divide", "[spill][codegen]")
     {
          SpillFixture fixture{};
          const auto operation = GENERATE(Multiplication, Division);
          const auto code = fixture.Encode(
               {
                    {.type = CopyInteger, .operands = {x, {3}}},
                    {.type = CopyInteger, .operands = {y, {7}}},
                    {.type = CopyInteger, .operands = {z, {4}}},
                    {.type = operation, .operands = {resultReg, y, z}},
                    {.type = Return, .operands = {resultReg}},
               },
               EncodingSpillage::Aggressive);
          CHECK(RunScalar(code) == (operation == Multiplication ? 28u : 1u));
     }

     TEST_CASE("Codegen - wide ALU immediates retain all bits", "[spill][codegen]")
     {
          const auto op = GENERATE(Add, Sub, BinaryAnd, BinaryOr, BinaryXor);
          SpillFixture fixture{};
          fixture.target.registerMap->Describe(y, 64, AllocationClass::Temporary);
          constexpr auto left = 0x100000007ULL;
          constexpr auto right = 0xffffffffULL;
          const auto code = fixture.Encode({
               {.type = CopyInteger, .operands = {x, {left}}},
               {.type = CopyInteger, .operands = {y, {right}}},
               {.type = op, .operands = {z, x, y}},
               {.type = Return, .operands = {z}},
          });
          const auto value = RunScalar(code);
          if (op == Add) CHECK(value == left + right);
          if (op == Sub) CHECK(value == left - right);
          if (op == BinaryAnd) CHECK(value == (left & right));
          if (op == BinaryOr) CHECK(value == (left | right));
          if (op == BinaryXor) CHECK(value == (left ^ right));
     }

     TEST_CASE("Codegen - subtraction preserves operand order and repeated uses", "[spill][codegen]")
     {
          const auto left = GENERATE(AllocationClass::Temporary, AllocationClass::Allocation);
          const auto right = GENERATE(AllocationClass::Temporary, AllocationClass::Allocation);
          SpillFixture fixture{};
          fixture.target.registerMap->Describe(x, 64, left);
          fixture.target.registerMap->Describe(y, 64, right);
          const auto code = fixture.Encode({
               {.type = CopyInteger, .operands = {x, {0x100000007}}},
               {.type = CopyInteger, .operands = {y, {0xffffffff}}},
               {.type = Sub, .operands = {z, x, x}},
               {.type = Sub, .operands = {resultReg, x, y}},
               {.type = Add, .operands = {x, resultReg, z}},
               {.type = Return, .operands = {x}},
          });
          CHECK(RunScalar(code) == 8);
     }

     TEST_CASE("Codegen - live spills survive a loop and a branch join", "[spill][codegen]")
     {
          SpillFixture fixture{};
          const VirtualRegister loop{10};
          const VirtualRegister skip{11};
          const VirtualRegister exitLabel{12};
          const auto code = fixture.Encode({
               {.type = CopyInteger, .operands = {x, {3}}},
               {.type = CopyInteger, .operands = {y, {1}}},
               {.type = CopyInteger, .operands = {z, {0}}},
               {.type = Label, .operands = {loop}},
               {.type = Sub, .operands = {resultReg, x, y}},
               {.type = Copy, .operands = {x, resultReg}},
               {.type = CompareAndJump, .operands = {x, z, {std::to_underlying(ConditionCode::NotEqual)}, loop}},
               {.type = CompareAndJump, .operands = {x, z, {std::to_underlying(ConditionCode::Equal)}, skip}},
               {.type = CopyInteger, .operands = {x, {9}}},
               {.type = UnconditionalJump, .operands = {exitLabel}},
               {.type = Label, .operands = {skip}},
               {.type = CopyInteger, .operands = {x, {42}}},
               {.type = Label, .operands = {exitLabel}},
               {.type = Return, .operands = {x}},
          });
          CHECK(RunScalar(code) == 42);
     }

     TEST_CASE("Codegen - pressure evicts live values across fixed register operations", "[spill][codegen]")
     {
          SpillFixture fixture{};
          std::vector<VirtualInstruction> input{};
          for (std::size_t index = 0; index < 24; index++)
          {
               fixture.target.registerMap->Describe(index, 64, AllocationClass::Allocation);
               input.push_back({.type = CopyInteger, .operands = {{index}, {index + 1}}});
          }
          VirtualRegister total{24};
          fixture.target.registerMap->Describe(total, 64, AllocationClass::Temporary);
          input.push_back({.type = Multiplication, .operands = {total, x, y}});
          for (std::size_t index = 2; index < 24; index++)
          {
               const VirtualRegister next{total.index + 1};
               fixture.target.registerMap->Describe(next, 64, AllocationClass::Temporary);
               input.push_back({.type = Add, .operands = {next, total, {index}}});
               total = next;
          }
          input.push_back({.type = Division, .operands = {x, total, y}});
          input.push_back({.type = Return, .operands = {x}});
          CHECK(RunScalar(fixture.Encode(input, EncodingSpillage::Aggressive)) == 149);
     }

     TEST_CASE("Codegen - spilled comparison and selection retain full width", "[spill][codegen]")
     {
          SpillFixture fixture{};
          const auto code = fixture.Encode({
               {.type = CopyInteger, .operands = {x, {42}}},
               {.type = CopyInteger, .operands = {y, {17}}},
               {.type = CompareValue, .operands = {z, x, y, {std::to_underlying(ConditionCode::NotEqual)}}},
               {.type = Select, .operands = {resultReg, z, x, y}},
               {.type = Add, .operands = {x, resultReg, z}},
               {.type = Return, .operands = {x}},
          });
          CHECK(RunScalar(code) == 43);
     }
#endif
} // namespace

TEST_CASE("x86-64 extension preserves base register and signed displacement", "[codegen][spill]")
{
     using namespace ecpps::abi::encoders::x8664;
     const bool sign = GENERATE(true, false);
     ecpps::ir::abstract::Instruction instruction{};
     instruction.opcode = sign ? X8664InstructionName::SignExtend : X8664InstructionName::ZeroExtend;
     instruction.description.resize(sizeof(MovExtendInstruction));
     new (instruction.description.data()) MovExtendInstruction{
          .destinationWidth = Width::W64,
          .sourceWidth = Width::W8,
          .destination = RegisterOperand{RegisterIndex::Rax},
          .source = MemoryOperand{.relativeTo = RegisterIndex::Rbp, .offset = -8},
     };
     ecpps::codegen::emitters::X8664Emitter emitter{};
     const std::vector<std::byte> expected{
          std::byte{0x48}, std::byte{0x0f}, sign ? std::byte{0xbe} : std::byte{0xb6}, std::byte{0x45}, std::byte{0xf8},
     };
     CHECK(emitter.EmitInstruction(instruction) == expected);
}
