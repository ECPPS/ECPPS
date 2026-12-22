#define CATCH_CONFIG_MAIN
#include <CodeGeneration/Emitters/x86_64/x86_64.h>
#include <CodeGeneration/PseudoAssembly.h>
#include <IRTestHelpers.h>
#include <Machine/Encoders/Backends/x86_64/Core/encoder.h>
#include <Machine/Encoders/Backends/x86_64/Platforms/Linux/Linux.h>
#include <Optimiser/passes/deadCode.h>
#include <catch_amalgamated.hpp>
#include <array>
#include <cstddef>
#include <memory>
#include <string>
#include <string_view>

using namespace irTestHelpers;

namespace
{
     ecpps::ir::SSAPointer MakeSSA(ecpps::BumpAllocator& allocator, const std::size_t index)
     {
          return ecpps::ir::SSAPointer{new (allocator) ecpps::ir::SingleAssignRegisterNode(
               index, ecpps::ir::RegisterPriorityInfo{.regClass = ecpps::ir::RegisterClass::Temporary}, 32, 4, Source)};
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
