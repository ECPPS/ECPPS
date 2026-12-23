#define CATCH_CONFIG_MAIN
#include <Execution/OverloadDiagnostics.h>
#include <IRTestHelpers.h>
#include <Machine/Encoders/API/Target.h>
#include <Machine/Encoders/Backends/x86_64/Core/encoder.h>
#include <Parsing/Preprocessor.h>
#include <TypeSystem/UnresolvedType.h>
#include <catch_amalgamated.hpp>
#include <algorithm>
#include <array>
#include <cctype>
#include <format>
#include <iterator>
#include <ranges>
#include <string_view>
#include <utility>
#include <vector>
#include <Execution/IR.Internal.h>

using namespace irTestHelpers;

namespace
{
     struct TestPointerLayout
     {
          [[nodiscard]] ecpps::abi::MemberLayoutInput operator()(
               const ecpps::typeSystem::NonowningTypePointer pointee) const noexcept
          {
               if (pointee->CastTo<ecpps::typeSystem::FunctionType>() != nullptr) return {.size = 16, .alignment = 8};
               if (pointee->CastTo<ecpps::typeSystem::VoidType>() != nullptr) return {.size = 8, .alignment = 4};
               return {.size = 4, .alignment = 2};
          }
     };

     struct ScopedNullPointerAbi
     {
          ScopedNullPointerAbi()
          {
               ecpps::abi::api::Target target{};
               const ecpps::abi::encoders::x8664::X8664VirtualInstructionEncoder encoder{target};
               auto& abi = ecpps::abi::ABI::Current();
               saved = std::exchange(abi.nullPointer, encoder.NullPointerRepresentation());
               savedPointerLayout = std::exchange(abi.pointerLayout, encoder.PointerLayout());
          }

          ~ScopedNullPointerAbi()
          {
               auto& abi = ecpps::abi::ABI::Current();
               abi.nullPointer = std::move(saved);
               abi.pointerLayout = std::move(savedPointerLayout);
          }

          ecpps::abi::NullPointerAbi saved{};
          ecpps::abi::PointerLayoutQuery savedPointerLayout{};
     };

     std::vector<ecpps::ir::NodePointer> ParseTemplateSource(Fixture& fixture, const std::string& source)
     {
          std::vector<ecpps::MacroReplacement> macros;
          ecpps::Preprocessor preprocessor{fixture.astAllocator};
          const auto tokens = ecpps::Tokeniser::Tokenise(preprocessor.Parse(source, macros, ""), fixture.astAllocator);
          REQUIRE(preprocessor.diagnostics.empty());
          const auto ast = std::make_shared<std::vector<ecpps::ast::NodePointer>>(
               ecpps::ast::AST{tokens, fixture.diagnostics}.Parse(fixture.astAllocator));
          fixture.context.astOwner = ast;
          auto nodes = fixture.Parse(*ast);
          auto& types = ecpps::ir::GetTypeContext();
          for (const auto& info : types.Templates())
               if (!info.syntax.owner_before(ast) && !ast.owner_before(info.syntax))
                    types.Template(info.id).syntax.reset();
          return nodes;
     }

     std::size_t ReferenceDistance(const std::string_view left, const std::string_view right)
     {
          std::vector<std::size_t> previous(right.size() + 1);
          std::vector<std::size_t> current(right.size() + 1);
          std::vector<std::size_t> previousPrevious(right.size() + 1);

          for (std::size_t column = 0; column <= right.size(); column++) previous[column] = column * 2;

          const auto lower = [](const char value)
          {
               return std::tolower(static_cast<unsigned char>(value));
          };
          for (std::size_t row = 0; row < left.size(); row++)
          {
               current[0] = (row + 1) * 2;
               for (std::size_t column = 0; column < right.size(); column++)
               {
                    const auto substitutionCost = left[row] == right[column]                 ? 0uz
                                                  : lower(left[row]) == lower(right[column]) ? 1uz
                                                                                             : 2uz;
                    current[column + 1] =
                         std::min({previous[column + 1] + 2, current[column] + 2, previous[column] + substitutionCost});
                    if (row > 0 && column > 0 && lower(left[row]) == lower(right[column - 1]) &&
                        lower(left[row - 1]) == lower(right[column]))
                         current[column + 1] = std::min(current[column + 1], previousPrevious[column - 1] + 2);
               }
               previousPrevious.swap(previous);
               previous.swap(current);
          }
          return previous[right.size()] / 2;
     }

     std::vector<ecpps::ast::NodePointer> MakeOverloadProgram(Fixture& fixture, const std::string& firstParameter,
                                                              const std::string& secondParameter,
                                                              const std::string& callerParameter)
     {
          std::vector<ecpps::ast::NodePointer> ast{};
          ast.push_back(fixture.MakeFunctionDeclaration("pick", firstParameter));
          ast.push_back(fixture.MakeFunctionDeclaration("pick", secondParameter));
          ast.push_back(fixture.MakeOverloadCaller(callerParameter));
          return ast;
     }

     ecpps::ast::NodePointer MakeFunctionDeclaration(Fixture& fixture, const std::string& name,
                                                     const std::vector<std::string>& parameterTypes)
     {
          std::vector<std::pair<std::string, std::string>> parameters{};
          parameters.reserve(parameterTypes.size());
          for (std::size_t index = 0; index < parameterTypes.size(); index++)
               parameters.emplace_back(parameterTypes[index], std::format("parameter{}", index));
          auto signature = fixture.MakeFunctionSignature("int", name, parameters);
          return MakeASTNode<ecpps::ast::FunctionDeclarationNode>(fixture.astAllocator, std::move(signature), Source);
     }

     ecpps::ast::NodePointer MakeNonMemberOperatorDeclaration(Fixture& fixture, const ecpps::ast::Operator operatorId,
                                                              const std::vector<std::string>& parameterTypes)
     {
          std::vector<std::pair<std::string, std::string>> parameters{};
          parameters.reserve(parameterTypes.size());
          for (std::size_t index = 0; index < parameterTypes.size(); index++)
               parameters.emplace_back(parameterTypes[index], std::format("parameter{}", index));
          auto signature = fixture.MakeFunctionSignature("int", "operator", parameters);
          for (std::size_t index = 0; index < parameterTypes.size(); index++)
               if (parameterTypes[index] == "Thing")
                    signature.parameters.parameters[index].type = fixture.MakeClassType("Thing");
          signature.name = MakeASTNode<ecpps::ast::OperatorFunctionId>(fixture.astAllocator, operatorId, Source);
          return MakeASTNode<ecpps::ast::FunctionDeclarationNode>(fixture.astAllocator, std::move(signature), Source);
     }

     std::vector<ecpps::ast::NodePointer> MakeCallProgram(Fixture& fixture, const std::string& functionName,
                                                          const std::size_t argumentCount)
     {
          ecpps::SBOVector<ecpps::ast::NodePointer> arguments{};
          for (std::size_t index = 0; index < argumentCount; index++) arguments.Push(fixture.MakeIntegerLiteral(index));
          auto call = MakeASTNode<ecpps::ast::CallOperatorNode>(
               fixture.astAllocator, fixture.MakeIdentifier(functionName), std::move(arguments), Source);
          ecpps::SBOVector<ecpps::ast::NodePointer> body{};
          body.Push(MakeASTNode<ecpps::ast::ReturnNode>(fixture.astAllocator, std::move(call), Source));
          auto signature = fixture.MakeFunctionSignature("int", "caller", {});
          std::vector<ecpps::ast::NodePointer> ast{};
          ast.push_back(fixture.MakeFunctionDefinition(std::move(signature), std::move(body)));
          return ast;
     }

     bool ContainsMessage(const ecpps::diagnostics::IDiagnosticsBase& diagnostic, const std::string_view message)
     {
          if (diagnostic.Message().contains(message)) return true;
          return std::ranges::any_of(diagnostic.SubDiagnostics(),
                                     [message](const ecpps::diagnostics::DiagnosticsMessage& child)
                                     {
                                          return child != nullptr && ContainsMessage(*child, message);
                                     });
     }
} // namespace

TEST_CASE("IR - bounded Damerau-Levenshtein distance preserves in-range results", "[unit][ir][distance]")
{
     using ecpps::ir::detail::LevenshteinDistance;
     const std::array identifiers{
          std::string_view{""},    std::string_view{"a"},   std::string_view{"A"},   std::string_view{"b"},
          std::string_view{"ab"},  std::string_view{"ba"},  std::string_view{"aab"}, std::string_view{"aba"},
          std::string_view{"abb"}, std::string_view{"bba"},
     };

     REQUIRE((LevenshteinDistance("ab", "ba", 1) == 1));
     REQUIRE((LevenshteinDistance("A", "a", 0) == 0));
     REQUIRE((LevenshteinDistance("abcd", "ab", 1) == 2));

     for (const auto left : identifiers)
          for (const auto right : identifiers)
          {
               const auto exact = ReferenceDistance(left, right);
               for (std::size_t maximumDistance = 0; maximumDistance <= 3; maximumDistance++)
               {
                    const auto expected = exact > maximumDistance ? maximumDistance + 1 : exact;
                    REQUIRE((LevenshteinDistance(left, right, maximumDistance) == expected));
               }
          }
}

TEST_CASE("IR - Overload resolution prefers an exact match", "[unit][ir][overload-resolution]")
{
     Fixture fixture{};
     auto nodes = fixture.Parse(MakeOverloadProgram(fixture, "short", "int", "short"));

     const auto* procedure = FindProcedure(nodes, "caller");
     REQUIRE((procedure != nullptr));
     const auto* call = FindCall(*procedure);
     REQUIRE((call != nullptr));
     REQUIRE((call->Function().parameters.size() == 1));
     REQUIRE((call->Function().parameters.front().type->RawName() == "short"));
     REQUIRE(fixture.diagnostics.diagnosticsList.empty());
}

TEST_CASE("IR - Namespace using-declaration exposes a previously declared function", "[unit][ir][using-declaration]")
{
     Fixture fixture{};
     const auto nodes = ParseTemplateSource(fixture, R"(
          int puts(int value);
          namespace std { using ::puts; }
          int call() { return std::puts(42); }
     )");

     REQUIRE(fixture.diagnostics.diagnosticsList.empty());
     const auto* procedure = FindProcedure(nodes, "call");
     REQUIRE(procedure != nullptr);
     const auto* call = FindCall(*procedure);
     REQUIRE(call != nullptr);
     REQUIRE(call->Function().parameters.size() == 1);
     CHECK(call->Function().parameters.front().type->RawName() == "int");
}

TEST_CASE("IR - Namespace using-declaration captures only visible overloads", "[unit][ir][using-declaration]")
{
     Fixture fixture{};
     const auto nodes = ParseTemplateSource(fixture, R"(
          namespace source { int select(short value); }
          namespace destination { using source::select; }
          namespace source { int select(int value); }
          int call() { return destination::select(1); }
     )");

     REQUIRE(fixture.diagnostics.diagnosticsList.empty());
     const auto* procedure = FindProcedure(nodes, "call");
     REQUIRE(procedure != nullptr);
     const auto* call = FindCall(*procedure);
     REQUIRE(call != nullptr);
     REQUIRE(call->Function().parameters.size() == 1);
     CHECK(call->Function().parameters.front().type->RawName() == "short");
}

TEST_CASE("IR - Namespace using-declaration imports types and class names", "[unit][ir][using-declaration]")
{
     Fixture fixture{};
     const auto nodes = ParseTemplateSource(fixture, R"(
          typedef int ValueType;
          struct Thing { int data; };
          namespace standard { using ::ValueType; using ::Thing; }
          int consume(standard::Thing* value, standard::ValueType count) { return count; }
     )");

     REQUIRE(fixture.diagnostics.diagnosticsList.empty());
     REQUIRE(FindProcedure(nodes, "consume") != nullptr);
}

TEST_CASE("IR - Non-member operator declarations validate arity and member-only forms",
          "[unit][ir][overload-resolution][operators]")
{
     Fixture fixture{};
     std::vector<ecpps::ast::NodePointer> ast{};
     ast.push_back(fixture.MakeStructDefinition("Thing", {}));
     ast.push_back(MakeNonMemberOperatorDeclaration(fixture, ecpps::ast::Operator::Exclamation, {"Thing"}));
     ast.push_back(MakeNonMemberOperatorDeclaration(fixture, ecpps::ast::Operator::Increment, {"Thing", "int"}));
     ast.push_back(MakeNonMemberOperatorDeclaration(fixture, ecpps::ast::Operator::Plus, {"int", "int", "int"}));
     ast.push_back(MakeNonMemberOperatorDeclaration(fixture, ecpps::ast::Operator::Subscript, {"int", "int"}));

     [[maybe_unused]] const auto nodes = fixture.Parse(ast);

     CHECK(HasTypeErrorContaining(fixture.diagnostics, "Non-member operator+ must have one or two parameters"));
     CHECK(HasTypeErrorContaining(fixture.diagnostics, "operator[] must be a member function"));
     CHECK_FALSE(HasTypeErrorContaining(fixture.diagnostics, "Non-member operator! must have exactly 1 parameter"));
}

TEST_CASE("IR - Invalid non-member conversion operators are diagnosed", "[unit][ir][operators]")
{
     Fixture fixture{};
     [[maybe_unused]] const auto nodes = ParseTemplateSource(fixture, R"(
          using T = int;
          void* operator T(size_t n) { return nullptr; }
          void* operator fbhefyvbrefreyvufvyreufvyruefvyurevfyur(size_t n) { return nullptr; }
          int main() {}
     )");

     CHECK(std::ranges::count_if(fixture.diagnostics.diagnosticsList,
                                 [](const auto& diagnostic)
                                 {
                                      return diagnostic->Message().contains(
                                           "A conversion function must be a non-static member function");
                                 }) == 2);
}

TEST_CASE("IR - Unsupported parameter types are diagnosed", "[unit][ir][functions]")
{
     Fixture fixture{};
     const auto nodes = ParseTemplateSource(fixture, "int test(double n) { return 0; }");
     CHECK(HasTypeErrorContaining(fixture.diagnostics, "The type 'double' is not supported yet"));
     CHECK(FindProcedure(nodes, "test") == nullptr);
}

TEST_CASE("IR - Unknown types in function signatures are diagnosed", "[unit][ir][functions]")
{
     Fixture fixture{};
     const auto* source = GENERATE("void* test(aaasize_t n) { return malloc(n); }", "void test(aaasize_t n);",
                                   "void test(aaasize_t* n);", "aaasize_t& test();", "aaasize_t test() {}");
     CAPTURE(source);
     const auto nodes = ParseTemplateSource(fixture, std::string{source} + " int main() {}");
     REQUIRE(fixture.diagnostics.diagnosticsList.size() == 1);
     CHECK(HasTypeErrorContaining(fixture.diagnostics, "Unknown type name 'aaasize_t'"));
     CHECK(FindProcedure(nodes, "test") == nullptr);
     CHECK(FindProcedure(nodes, "main") != nullptr);
}

TEST_CASE("IR - Unresolved types preserve parameter identity without a layout", "[unit][ir][templates]")
{
     const ecpps::typeSystem::UnresolvedType type{"T"};
     CHECK_FALSE(type.IsComplete());
     const ecpps::typeSystem::UnresolvedType other{"T"};
     CHECK_FALSE(type.CompareTo(&other).IsValid());
     CHECK(type.CompareTo(&type).SameAs());
     CHECK_FALSE(type.CompareTo(ecpps::typeSystem::g_int.get()).IsValid());
     CHECK(type.CommonWith(ecpps::typeSystem::g_int.get()) == nullptr);
}

TEST_CASE("IR - Unused templates check concrete operands inside dependent expressions", "[unit][ir][templates]")
{
     Fixture fixture{};
     const ScopedNullPointerAbi abi{};
     const auto* source = GENERATE(
          "template<class T> T test(T x) { return x + *42; }", "template<class T> void test(T x) { consume(x, *42); }",
          "template<class T> void test(T x) { x.meow(*42); }", "template<class T> void test(T x) { x[*42]; }",
          "template<class T> void test(T x) { if (*42) x(); }",
          "template<class T> T test() { return static_cast<T>(*42); }", "template<class T> void test() { T x = *42; }",
          "template<class T> struct A { int test(int n) { return *n; } };",
          "struct A { template<class T> int test() { return *n; } int n; };", "template<class T> int value = *42;",
          "template<class T> void test(int n = *42);", "template<class T> void test() { while (true) { *42; } }");
     CAPTURE(source);
     const auto nodes = ParseTemplateSource(fixture, std::string{source} + " int main() {}");
     for (const auto& error : fixture.diagnostics.diagnosticsList) UNSCOPED_INFO(error->Message());
     REQUIRE(fixture.diagnostics.diagnosticsList.size() == 1);
     CHECK(HasTypeErrorContaining(fixture.diagnostics, "Cannot perform this unary operation"));
     CHECK(FindProcedure(nodes, "main") != nullptr);
     CHECK(FindProcedure(nodes, "test") == nullptr);
     CHECK(fixture.context.templateTable->specialisations.empty());
}

TEST_CASE("IR - Template expression checks distinguish concrete and dependent types", "[unit][ir][templates]")
{
     Fixture fixture{};
     const ScopedNullPointerAbi abi{};
     SECTION("known return conversion")
     {
          const auto nodes = ParseTemplateSource(fixture, "template<class T> int* test(int x) { return x; }");
          CHECK(HasTypeErrorContaining(fixture.diagnostics, "Cannot convert from"));
     }
     SECTION("known pointer shape")
     {
          const auto nodes = ParseTemplateSource(fixture, "template<class T> int test(T* x) { return x.meow; }");
          CHECK(HasTypeErrorContaining(fixture.diagnostics, "Member access on a pointer"));
     }
     SECTION("concrete delete")
     {
          const auto nodes = ParseTemplateSource(fixture, "template<class T> void test() { delete 42; }");
          CHECK(HasTypeErrorContaining(fixture.diagnostics, "A delete-expression requires a pointer"));
     }
     SECTION("ordinary and dependent operations can coexist")
     {
          const auto nodes = ParseTemplateSource(fixture, R"(
               int read(int);
               template<class T> int test(T* x, T& y, int n) {
                    int local = read(n);
                    consume(y, local);
                    x->meow(local);
                    return (*x).meow + y[local];
               }
          )");
          for (const auto& error : fixture.diagnostics.diagnosticsList) UNSCOPED_INFO(error->Message());
          REQUIRE(fixture.diagnostics.diagnosticsList.empty());
          CHECK(FindProcedure(nodes, "test") == nullptr);
          CHECK(fixture.context.templateTable->specialisations.empty());
     }
}

TEST_CASE("IR - Template declarations check non-dependent types before instantiation", "[unit][ir][templates]")
{
     Fixture fixture{};
     const auto* source = GENERATE(
          "template<class T> neufbeyfef test(T);", "template<class T> neufbeyfef* test(T) {}",
          "template<class T> T test(neufbeyfef&);", "template<class T> using Result = neufbeyfef;",
          "template<class T> neufbeyfef value;", "template<class T> neufbeyfef<T> test();",
          "template<class T> void test() { neufbeyfef local; }",
          "namespace ns {} template<class T> ns::neufbeyfef test(T);",
          "template<class T> struct A; template<class T> A<neufbeyfef> test(T);",
          "template<class T> struct A { neufbeyfef field; };", "template<class T> struct A { T test(neufbeyfef); };",
          "template<class T> struct A { template<class U> neufbeyfef test(U); };",
          "template<class T> struct A; template<class T> struct A<T*> { neufbeyfef test(); };",
          "template<class T> struct A; template<> struct A<char> { neufbeyfef meow() {} };");
     CAPTURE(source);
     const auto nodes = ParseTemplateSource(fixture, std::string{source} + " int main() {}");
     CHECK(HasTypeErrorContaining(fixture.diagnostics, "Unknown type name 'neufbeyfef'"));
     CHECK(FindProcedure(nodes, "main") != nullptr);
}

TEST_CASE("IR - Explicit specialisations diagnose every unknown member result type", "[unit][ir][templates]")
{
     Fixture fixture{};
     const auto nodes = ParseTemplateSource(fixture, R"(
          template<class Char> struct traits;
          template<> struct traits<char> {
               using char_type = char;
               static constexpr size_ta length(const char_type* s);
               neufbeyfef meow() {}
          };
     )");
     REQUIRE(fixture.diagnostics.diagnosticsList.size() == 2);
     CHECK(HasTypeErrorContaining(fixture.diagnostics, "Unknown type name 'size_ta'"));
     CHECK(HasTypeErrorContaining(fixture.diagnostics, "Unknown type name 'neufbeyfef'"));
}

TEST_CASE("IR - Initial template checks preserve dependent names and class aliases", "[unit][ir][templates]")
{
     Fixture fixture{};
     const auto nodes = ParseTemplateSource(fixture, R"(
          template<class T> struct A {
               using result = T;
               result get(T* value);
               A* self();
               template<class U> U convert(T value);
          };
          template<int N> struct Count {};
          template<int N> Count<N> count();
          template<class T> using Result = typename T::type;
          template<class T> T& get(T& value);
     )");
     for (const auto& error : fixture.diagnostics.diagnosticsList) UNSCOPED_INFO(error->Message());
     REQUIRE(fixture.diagnostics.diagnosticsList.empty());
     CHECK(fixture.context.templateTable->specialisations.empty());
}

TEST_CASE("IR - Delete rejects a non-pointer operand", "[unit][ir][operators]")
{
     Fixture fixture{};
     const ScopedNullPointerAbi abi{};
     const auto nodes = ParseTemplateSource(fixture, "void destroy() { delete 42; }");
     CHECK(HasTypeErrorContaining(fixture.diagnostics, "A delete-expression requires a pointer type"));
}

TEST_CASE("IR - Scalar new resolves global allocation functions", "[unit][ir][operators]")
{
     Fixture fixture{};
     const ScopedNullPointerAbi abi{};
     const auto* sizeType = ecpps::ir::GetTypeContext().Get({
          .kind = ecpps::ir::TypeKind::Fundamental,
          .data = ecpps::ir::PlatformIntegerRequest{ecpps::ir::PlatformIntegerKind::Size},
     });
     const auto size = sizeType->RawName();
     bool replacement = false;
     std::string source;
     SECTION("Implicit declaration")
     {
          source = "int* make() { return new int; }";
     }
     SECTION("Replacement definition")
     {
          replacement = true;
          source = "void* operator new(" + size + " n) { return nullptr; } int* make() { return new int; }";
     }
     SECTION("An initialiser is not an allocator argument")
     {
          source = "void* operator new(" + size + " n, int tag); int* make() { return new int(42); }";
     }
     SECTION("A defaulted extra parameter makes the call ambiguous")
     {
          const auto nodes = ParseTemplateSource(fixture, "void* operator new(" + size +
                                                               " n, int tag = 0); int* make() { return new int; }");
          CHECK(HasTypeErrorContaining(fixture.diagnostics, "ambiguous"));
          return;
     }
     const auto nodes = ParseTemplateSource(fixture, source);
     for (const auto& error : fixture.diagnostics.diagnosticsList) UNSCOPED_INFO(error->Message());
     REQUIRE(fixture.diagnostics.diagnosticsList.empty());
     const auto* procedure = FindProcedure(nodes, "make");
     REQUIRE(procedure != nullptr);
     const auto* call = FindCall(*procedure);
     REQUIRE(call != nullptr);
     CHECK(call->Function().Name() == "operator new");
     REQUIRE(call->Function().parameters.size() == 1);
     CHECK(*call->Function().parameters.front().type == sizeType);
     REQUIRE(call->Arguments().size() == 1);
     CHECK(call->Function().isMemberFunctionDefined == replacement);
     const auto* immediate = FindNode<ecpps::ir::SSAImmNode>(procedure->Body());
     REQUIRE(immediate != nullptr);
     CHECK(&immediate->Result() == call->Arguments().front());
     const auto* pointer = procedure->Scope()->returnType->CastTo<ecpps::typeSystem::PointerType>();
     REQUIRE(pointer != nullptr);
     CHECK(immediate->Value() == pointer->BaseType()->Size());
}

TEST_CASE("IR - Delete evaluates its operand once and selects global deallocation", "[unit][ir][operators]")
{
     Fixture fixture{};
     const ScopedNullPointerAbi abi{};
     std::string source;
     std::vector<std::string> expected;
     SECTION("scalar class")
     {
          source = "struct Item { ~Item() {} }; Item* get(); void destroy() { delete get(); }";
          expected = {"get", "~Item", "operator delete"};
     }
     SECTION("array")
     {
          source = "int* get(); void destroy() { delete[] get(); }";
          expected = {"get", "operator delete[]"};
     }
     SECTION("scalar")
     {
          source = "const int* get(); void destroy() { delete get(); }";
          expected = {"get", "operator delete"};
     }

     const auto nodes = ParseTemplateSource(fixture, source);
     for (const auto& error : fixture.diagnostics.diagnosticsList) UNSCOPED_INFO(error->Message());
     REQUIRE(fixture.diagnostics.diagnosticsList.empty());
     const auto* procedure = FindProcedure(nodes, "destroy");
     REQUIRE(procedure != nullptr);
     std::vector<std::string> calls;
     for (const auto& node : procedure->Body())
          if (const auto* call = dynamic_cast<const ecpps::ir::SSACallNode*>(node.get()))
               calls.emplace_back(call->Function().Name().value());
     CHECK(calls == expected);
     if (expected.size() == 3) CHECK(FindNode<ecpps::ir::SSABranchNode>(procedure->Body()) != nullptr);
}

TEST_CASE("IR - Delete diagnoses invalid and unsupported operands", "[unit][ir][operators]")
{
     Fixture fixture{};
     const ScopedNullPointerAbi abi{};
     SECTION("integer")
     {
          const auto nodes = ParseTemplateSource(fixture, "void destroy() { delete 42; }");
          CHECK(HasTypeErrorContaining(fixture.diagnostics, "A delete-expression requires a pointer type"));
     }
     SECTION("void pointer")
     {
          const auto nodes = ParseTemplateSource(fixture, "void destroy(void* ptr) { delete ptr; }");
          CHECK(HasTypeErrorContaining(fixture.diagnostics, "a pointer to an object"));
     }
     SECTION("array of classes")
     {
          const auto nodes =
               ParseTemplateSource(fixture, "struct Item { ~Item() {} }; void destroy(Item* ptr) { delete[] ptr; }");
          CHECK(HasTypeErrorContaining(fixture.diagnostics, "Array element destruction is not implemented"));
     }
}

TEST_CASE("IR - Invalid allocation and unsupported operators are diagnosed", "[unit][ir][operators]")
{
     Fixture fixture{};
     std::vector<ecpps::ast::NodePointer> ast{};
     ast.push_back(MakeNonMemberOperatorDeclaration(fixture, ecpps::ast::Operator::New, {"int"}));
     ast.push_back(MakeNonMemberOperatorDeclaration(fixture, ecpps::ast::Operator::Delete, {"void*"}));
     ast.push_back(MakeNonMemberOperatorDeclaration(fixture, ecpps::ast::Operator::Spaceship, {"Thing", "Thing"}));
     [[maybe_unused]] const auto nodes = fixture.Parse(ast);

     CHECK(HasTypeErrorContaining(fixture.diagnostics, "operator new must return void*"));
     CHECK(HasTypeErrorContaining(fixture.diagnostics, "operator delete overloads are not implemented"));
     CHECK(HasTypeErrorContaining(fixture.diagnostics, "operator <=> overloads are not implemented"));
}

TEST_CASE("IR - Overload resolution prefers promotion to conversion", "[unit][ir][overload-resolution]")
{
     Fixture fixture{};
     auto nodes = fixture.Parse(MakeOverloadProgram(fixture, "int", "long long", "short"));

     const auto* procedure = FindProcedure(nodes, "caller");
     REQUIRE((procedure != nullptr));
     const auto* call = FindCall(*procedure);
     REQUIRE((call != nullptr));
     REQUIRE((call->Function().parameters.size() == 1));
     REQUIRE((call->Function().parameters.front().type->RawName() == "int"));
     REQUIRE(fixture.diagnostics.diagnosticsList.empty());
}

TEST_CASE("IR - Overload resolution diagnoses equal-rank candidates", "[unit][ir][overload-resolution]")
{
     Fixture fixture{};
     auto nodes = fixture.Parse(MakeOverloadProgram(fixture, "short", "long long", "int"));

     const auto* procedure = FindProcedure(nodes, "caller");
     REQUIRE((procedure != nullptr));
     REQUIRE((FindCall(*procedure) == nullptr));
     REQUIRE(HasTypeErrorContaining(fixture.diagnostics, "ambiguous"));
     REQUIRE(ContainsMessage(*fixture.diagnostics.diagnosticsList.front(), "Call to 'pick' is ambiguous"));
}

TEST_CASE("IR - No matching overload is a type error with candidate failures", "[unit][ir][overload-resolution]")
{
     Fixture fixture{};
     std::vector<ecpps::ast::NodePointer> ast{};
     ast.push_back(MakeFunctionDeclaration(fixture, "pick", {"int"}));
     auto callProgram = MakeCallProgram(fixture, "pick", 2);
     ast.insert(ast.end(), std::make_move_iterator(callProgram.begin()), std::make_move_iterator(callProgram.end()));

     [[maybe_unused]] const auto nodes = fixture.Parse(ast);
     REQUIRE((fixture.diagnostics.diagnosticsList.size() == 2));
     CHECK((fixture.diagnostics.diagnosticsList.back()->Name() == "warning"));
     const auto& diagnostic = *fixture.diagnostics.diagnosticsList.front();
     CHECK((diagnostic.Name() == "type-error"));
     CHECK(ContainsMessage(diagnostic, "No matching overload for call to 'pick'"));
     CHECK(ContainsMessage(diagnostic, "Expected 1 argument, got 2"));
}

TEST_CASE("IR - Reference binding failures explain why an overload cannot match", "[unit][ir][overload-resolution]")
{
     Fixture fixture{};
     [[maybe_unused]] const auto nodes =
          ParseTemplateSource(fixture, "struct X {};\n"
                                       "template <class T> void forward(X&& __t) {}\n"
                                       "template <class T, class U> void exchange(T&, U&& newValue)\n"
                                       "{\n"
                                       "     forward<U>(newValue);\n"
                                       "}\n"
                                       "int main() { X meow{}; X hehe{}; exchange(meow, hehe); return 0; }\n");
     REQUIRE_FALSE(fixture.diagnostics.diagnosticsList.empty());
     const auto& diagnostic = *fixture.diagnostics.diagnosticsList.front();
     CHECK(ContainsMessage(diagnostic, "No matching overload for call to 'forward'"));
     CHECK(diagnostic.Source().line == 5);
     REQUIRE(diagnostic.SubDiagnostics().size() == 2);

     const auto& candidate = *diagnostic.SubDiagnostics().front();
     CHECK(candidate.Message().contains("Candidate: void forward(X&& __t)"));
     CHECK(candidate.Source().line == 2);
     REQUIRE(candidate.SubDiagnostics().size() == 1);
     CHECK(candidate.SubDiagnostics().front()->Message().contains(
          "Argument 1 is an lvalue and cannot bind to rvalue reference parameter '__t'"));
     CHECK(candidate.SubDiagnostics().front()->Source().line == 5);

     const auto& instantiation = *diagnostic.SubDiagnostics().back();
     CHECK(instantiation.Message().contains("in instantiation of 'exchange<"));
     CHECK(instantiation.Message().contains("X&>"));
     CHECK(instantiation.Source().line == 7);
}

TEST_CASE("IR - No-match diagnostics explain a pointer temporary binding failure", "[unit][ir][overload-resolution]")
{
     Fixture fixture{};
     [[maybe_unused]] const auto nodes =
          ParseTemplateSource(fixture, "struct X {};\n"
                                       "namespace std {\n"
                                       "     template <class T, class U> void exchange(T& __object, U&& newValue) {}\n"
                                       "}\n"
                                       "int main() {\n"
                                       "     X meow{};\n"
                                       "     X hehe{};\n"
                                       "     std::exchange(&meow, hehe);\n"
                                       "     return 0;\n"
                                       "}\n");
     for (const auto& error : fixture.diagnostics.diagnosticsList)
          UNSCOPED_INFO(error->Name() << ": " << error->Message());
     REQUIRE_FALSE(fixture.diagnostics.diagnosticsList.empty());

     const auto& diagnostic = *fixture.diagnostics.diagnosticsList.front();
     CAPTURE(diagnostic.Name(), diagnostic.Message(), diagnostic.Source().line);
     CHECK(ContainsMessage(diagnostic, "No matching overload for call to 'std::exchange'"));
     CHECK(diagnostic.Source().line == 8);
     REQUIRE(diagnostic.SubDiagnostics().size() == 1);

     const auto& candidate = *diagnostic.SubDiagnostics().front();
     CHECK(candidate.Source().line == 3);
     REQUIRE(candidate.SubDiagnostics().size() == 1);
     CHECK(candidate.SubDiagnostics().front()->Message().contains(
          "Argument 1 is an rvalue and cannot bind to non-const lvalue reference parameter '__object'"));
     CHECK(candidate.SubDiagnostics().front()->Source().line == 8);
}

TEST_CASE("IR - Failed class initialiser analysis reports an error only once", "[unit][ir][overload-resolution]")
{
     Fixture fixture{};
     ecpps::abi::ABI::Current().SetPointerSize(sizeof(std::uintptr_t));
     [[maybe_unused]] const auto nodes = ParseTemplateSource(
          fixture, "struct X\n"
                   "{ int value;\n"
                   "     X();\n"
                   "     X(const X&);\n"
                   "     X(X&&) noexcept;\n"
                   "     X& operator=(const X&);\n"
                   "     X& operator=(X&&) noexcept;\n"
                   "     ~X();\n"
                   "};\n"
                   "namespace std\n"
                   "{\n"
                   "     template <typename T> constexpr T&& move(T& value) { return static_cast<T&&>(value); }\n"
                   "     template <typename T> constexpr T&& forward(T& value) { return static_cast<T&&>(value); }\n"
                   "     template <typename T, typename U> constexpr T exchange(T& object, U&& newValue) noexcept\n"
                   "     {\n"
                   "          T oldValue = +std::move(object);\n"
                   "          object = std::forward<U>(newValue);\n"
                   "          return oldValue;\n"
                   "     }\n"
                   "}\n"
                   "void trigger(X& meow)\n"
                   "{\n"
                   "     std::exchange(meow, meow);\n"
                   "}\n");

     REQUIRE(fixture.diagnostics.diagnosticsList.size() == 1);
     const auto& diagnostic = *fixture.diagnostics.diagnosticsList.front();
     CHECK(diagnostic.Message().contains("Unresolved symbol X::operator+"));
     CHECK(diagnostic.Source().line == 16);
     REQUIRE(diagnostic.SubDiagnostics().size() == 1);
     CHECK(diagnostic.SubDiagnostics().front()->Message().contains("in instantiation of 'std::exchange<X, X&>'"));
     CHECK(diagnostic.SubDiagnostics().front()->Source().line == 23);
}

TEST_CASE("IR - A failed template statement suppresses cascading return diagnostics",
          "[unit][ir][templates][overload-resolution]")
{
     Fixture fixture{};
     ecpps::abi::ABI::Current().SetPointerSize(sizeof(std::uintptr_t));
     [[maybe_unused]] const auto nodes = ParseTemplateSource(
          fixture, "struct X\n"
                   "{\n"
                   "     int value;\n"
                   "     X();\n"
                   "     X(const X&);\n"
                   "     X(X&&) noexcept = delete;\n"
                   "};\n"
                   "namespace std\n"
                   "{\n"
                   "     template <typename T> constexpr T&& move(T& value) { return static_cast<T&&>(value); }\n"
                   "     template <typename T> constexpr T exchange(T& object)\n"
                   "     {\n"
                   "          T oldValue = std::move(object);\n"
                   "          return oldValue;\n"
                   "     }\n"
                   "}\n"
                   "void trigger(X& object)\n"
                   "{\n"
                   "     std::exchange(object);\n"
                   "}\n");

     REQUIRE(fixture.diagnostics.diagnosticsList.size() == 1);
     const auto& diagnostic = *fixture.diagnostics.diagnosticsList.front();
     CHECK(diagnostic.Message() == "The selected constructor is deleted");
     CHECK(diagnostic.Source().line == 13);
     REQUIRE(diagnostic.SubDiagnostics().size() == 2);
     CHECK(diagnostic.SubDiagnostics().back()->Message().contains("in instantiation of 'std::exchange<X>'"));
     CHECK(diagnostic.SubDiagnostics().back()->Source().line == 19);
}

TEST_CASE("IR - Failed template statements report separate initialisation and assignment errors",
          "[unit][ir][templates][overload-resolution]")
{
     Fixture fixture{};
     ecpps::abi::ABI::Current().SetPointerSize(sizeof(std::uintptr_t));
     [[maybe_unused]] const auto nodes = ParseTemplateSource(fixture, R"(
               struct X
               {
                    X();
                    X(const X&);
                    X(X&&) noexcept = delete;
                    X& operator=(const X&) = delete;
                    X& operator=(X&&) noexcept;
                    ~X();
               };
               namespace std
               {
                    template <typename T> constexpr T&& move(T& value)
                    {
                         return static_cast<T&&>(value);
                    }
                    template <typename T> constexpr T&& forward(T& value)
                    {
                         return static_cast<T&&>(value);
                    }
                    template <typename T, typename U> constexpr T exchange(T& object, U&& newValue)
                    {
                         T oldValue = std::move(object);
                         object = std::forward<U>(newValue);
                         return oldValue;
                    }
               }
               int main()
               {
                    X meow{};
                    X hehe{};
                    std::exchange(meow, hehe);
                    return 0;
               }
          )");

     for (const auto& diagnostic : fixture.diagnostics.diagnosticsList)
          UNSCOPED_INFO(diagnostic->Message() << " at line " << diagnostic->Source().line);
     REQUIRE(fixture.diagnostics.diagnosticsList.size() == 2);
     CAPTURE(fixture.diagnostics.diagnosticsList[1]->Message());
     CHECK(fixture.diagnostics.diagnosticsList[0]->Message().contains("constructor is deleted"));
     CHECK(fixture.diagnostics.diagnosticsList[0]->Source().line == 23);
     CHECK(fixture.diagnostics.diagnosticsList[1]->Message().contains("operator=(const X&)"));
     CHECK(fixture.diagnostics.diagnosticsList[1]->Message().contains("is deleted"));
     CHECK(fixture.diagnostics.diagnosticsList[1]->Source().line == 24);
}

TEST_CASE("IR - static_cast diagnostics explain discarded qualifiers and show the cast expression", "[unit][ir][cast]")
{
     Fixture fixture{};
     [[maybe_unused]] const auto nodes = ParseTemplateSource(
          fixture, "void bind(const int& value)\n{\n     int&& result = static_cast<int&&>(value);\n}\n");
     REQUIRE(fixture.diagnostics.diagnosticsList.size() == 1);
     const auto& diagnostic = *fixture.diagnostics.diagnosticsList.front();
     CHECK(diagnostic.Message().contains("cannot bind source lvalue"));
     CHECK(diagnostic.Message().contains("from 'const int' to 'int&&'"));
     CHECK(diagnostic.Message().contains("discard const qualification"));
     CHECK(diagnostic.Source().line == 3);
     REQUIRE(diagnostic.SubDiagnostics().size() == 1);
     CHECK(diagnostic.SubDiagnostics().front()->Message().contains("static_cast<int&&>(value)"));
     CHECK(diagnostic.SubDiagnostics().front()->Source().line == 3);
}

TEST_CASE("IR - Missing function template is diagnosed", "[unit][ir][overload-resolution]")
{
     Fixture fixture{};
     const ecpps::ast::SimpleTemplateIdNode id{fixture.astAllocator.Intern("missingFunctionTemplate"), {}, Source};
     CHECK(std::holds_alternative<std::monostate>(fixture.context.FindAndInstantiate(id)));
     CHECK(HasTypeErrorContaining(fixture.diagnostics, "Template 'missingFunctionTemplate' not found"));
}

TEST_CASE("IR - Integral static_cast normalises constant values", "[unit][ir][cast]")
{
     Fixture fixture{};
     std::string source;
     std::uint64_t expected{};
     SECTION("Unsigned narrowing discards high bits")
     {
          source = "int cast() { return static_cast<unsigned char>(256); }";
     }
     SECTION("Signed narrowing sign-extends the new value")
     {
          source = "int cast() { return static_cast<signed char>(255); }";
          expected = ~std::uint64_t{};
     }
     SECTION("Integral conversion to bool checks the entire value")
     {
          source = "int cast() { return static_cast<int>(static_cast<bool>(256)); }";
          expected = 1;
     }
     SECTION("True converts to one")
     {
          source = "int cast() { return static_cast<int>(true); }";
          expected = 1;
     }
     SECTION("False converts to zero")
     {
          source = "int cast() { return static_cast<int>(false); }";
     }
     const auto nodes = ParseTemplateSource(fixture, source);
     REQUIRE(fixture.diagnostics.diagnosticsList.empty());
     const auto* procedure = FindProcedure(nodes, "cast");
     REQUIRE(procedure != nullptr);
     const auto& body = procedure->Body();
     const auto* returnNode = dynamic_cast<const ecpps::ir::SSAReturnNode*>(body.back().get());
     REQUIRE(returnNode != nullptr);
     CHECK(std::ranges::any_of(body,
                               [&](const auto& node)
                               {
                                    const auto* immediate = dynamic_cast<const ecpps::ir::SSAImmNode*>(node.get());
                                    return immediate != nullptr && &immediate->Result() == returnNode->Operand() &&
                                           immediate->Value() == expected;
                               }));
}

TEST_CASE("IR - Integral static_cast widens using the source signedness", "[unit][ir][cast]")
{
     Fixture fixture{};
     using enum ecpps::ir::ConversionType;
     std::string source;
     auto expected = SignExtendAndReinterpret;
     SECTION("Signed source and unsigned target")
     {
          source = "unsigned long long cast(short value) { return static_cast<unsigned long long>(value); }";
     }
     SECTION("Unsigned source and signed target")
     {
          source = "long long cast(unsigned short value) { return static_cast<long long>(value); }";
          expected = ZeroExtendAndReinterpret;
     }
     const auto nodes = ParseTemplateSource(fixture, source);
     REQUIRE(fixture.diagnostics.diagnosticsList.empty());
     const auto* procedure = FindProcedure(nodes, "cast");
     REQUIRE(procedure != nullptr);
     CHECK(std::ranges::any_of(procedure->Body(),
                               [expected](const auto& node)
                               {
                                    const auto* conversion = dynamic_cast<const ecpps::ir::SSAConvertNode*>(node.get());
                                    return conversion != nullptr && conversion->Type() == expected;
                               }));
}

TEST_CASE("IR - Copy-initialisation reads an integral rvalue reference", "[unit][ir][initialisation]")
{
     Fixture fixture{};
     const auto nodes = ParseTemplateSource(
          fixture, "int copy() { int value = 7; int result = static_cast<int&&>(value); return result; }");
     REQUIRE(fixture.diagnostics.diagnosticsList.empty());
     const auto* procedure = FindProcedure(nodes, "copy");
     REQUIRE(procedure != nullptr);
     const auto& body = procedure->Body();
     const auto load = std::ranges::find_if(body,
                                            [](const auto& node)
                                            {
                                                 return node->Kind() == ecpps::ir::NodeKind::Load;
                                            });
     const auto store =
          std::ranges::find_if(body,
                               [](const auto& node)
                               {
                                    return dynamic_cast<const ecpps::ir::SSAStoreNode*>(node.get()) != nullptr;
                               });
     REQUIRE(load != body.end());
     REQUIRE(store != body.end());
     const auto* loadNode = dynamic_cast<const ecpps::ir::SSALoadNode*>(load->get());
     const auto* storeNode = dynamic_cast<const ecpps::ir::SSAStoreNode*>(store->get());
     REQUIRE(loadNode != nullptr);
     REQUIRE(storeNode != nullptr);
     CHECK(&storeNode->Src() == &loadNode->Result());
}

TEST_CASE("IR - Class xvalues select rvalue-reference overloads", "[unit][ir][overload-resolution]")
{
     Fixture fixture{};
     ecpps::abi::ABI::Current().SetPointerSize(sizeof(std::uintptr_t));
     const auto nodes = ParseTemplateSource(fixture, R"(
          struct Cat {};
          int pick(const Cat&) { return 1; }
          int pick(Cat&&) { return 2; }
          int call() { Cat cat; return pick(static_cast<Cat&&>(cat)); }
     )");
     REQUIRE(fixture.diagnostics.diagnosticsList.empty());
     const auto* procedure = FindProcedure(nodes, "call");
     REQUIRE(procedure != nullptr);
     const auto* call = FindCall(*procedure);
     REQUIRE(call != nullptr);
     REQUIRE(call->Function().parameters.size() == 1);
     CHECK(call->Function().parameters.front().type->RawName() == "Cat&&");
}

TEST_CASE("IR - Class lvalues select lvalue-reference overloads after static_cast", "[unit][ir][overload-resolution]")
{
     Fixture fixture{};
     ecpps::abi::ABI::Current().SetPointerSize(sizeof(std::uintptr_t));
     const auto nodes = ParseTemplateSource(fixture, R"(
          struct Cat {};
          int pick(Cat&) { return 1; }
          int pick(Cat&&) { return 2; }
          int call() { Cat cat; return pick(static_cast<Cat&>(cat)); }
     )");
     REQUIRE(fixture.diagnostics.diagnosticsList.empty());
     const auto* procedure = FindProcedure(nodes, "call");
     REQUIRE(procedure != nullptr);
     const auto* call = FindCall(*procedure);
     REQUIRE(call != nullptr);
     REQUIRE(call->Function().parameters.size() == 1);
     CHECK(call->Function().parameters.front().type->RawName() == "Cat&");
}

TEST_CASE("IR - Initialising a const class reference from static_cast", "[unit][ir][classes][cast]")
{
     Fixture fixture{};
     ecpps::abi::ABI::Current().SetPointerSize(sizeof(std::uintptr_t));
     const auto nodes = ParseTemplateSource(fixture, R"(
          struct X {
               X(int);
               X(const X&);
               X(X&&);
               ~X();
          };
          int main() {
               X x = 0;
               const X& y = static_cast<const X&>(x);
               return 0;
          }
     )");
     REQUIRE(fixture.diagnostics.diagnosticsList.empty());
     CHECK(FindProcedure(nodes, "main") != nullptr);
}

TEST_CASE("IR - Deleted ordinary function overloads are diagnosed only when selected",
          "[unit][ir][overload-resolution]")
{
     Fixture fixture{};
     const auto nodes = ParseTemplateSource(fixture, R"(
          int select(int) = delete;
          int select(long) { return 1; }
          void good() { select(static_cast<long>(1)); }
          void bad() { select(1); }
     )");
     REQUIRE(fixture.diagnostics.diagnosticsList.size() == 1);
     CHECK(HasTypeErrorContaining(fixture.diagnostics, "Selected overload 'int select(int) -> int' is deleted"));
     CHECK(FindProcedure(nodes, "good") != nullptr);
     CHECK(FindProcedure(nodes, "bad") != nullptr);
     CHECK(FindProcedure(nodes, "select") != nullptr);
     CHECK(fixture.context.globalScope->functions.size() == 4);
     CHECK(nodes.size() == 3);
     const auto deleted = std::ranges::find_if(fixture.context.globalScope->functions,
                                               [](const auto& function)
                                               {
                                                    return function->Name() == "select" && function->isDeleted;
                                               });
     REQUIRE(deleted != fixture.context.globalScope->functions.end());
     CHECK((*deleted)->isInline);
}

TEST_CASE("IR - A deleted ordinary function definition must be its first declaration", "[unit][ir][declarations]")
{
     Fixture fixture{};
     [[maybe_unused]] const auto nodes = ParseTemplateSource(fixture, "void blocked(); void blocked() = delete;");
     REQUIRE(fixture.diagnostics.diagnosticsList.size() == 1);
     CHECK(HasTypeErrorContaining(fixture.diagnostics,
                                  "A deleted definition of a function shall be the first declaration of the function"));
}

TEST_CASE("IR - A deleted function template is its first declaration", "[unit][ir][templates]")
{
     Fixture fixture{};
     const auto nodes = ParseTemplateSource(fixture, R"(
          template<class T> int deleted(T) = delete;
          void call() { deleted(1); }
     )");
     REQUIRE(fixture.diagnostics.diagnosticsList.size() == 1);
     CHECK(HasTypeErrorContaining(fixture.diagnostics, "is deleted"));
     CHECK_FALSE(HasTypeErrorContaining(fixture.diagnostics,
                                        "A deleted definition of a function shall be the first declaration"));
     CHECK(FindProcedure(nodes, "call") != nullptr);
}

TEST_CASE("IR - A deleted function template cannot follow a prior declaration", "[unit][ir][templates]")
{
     Fixture fixture{};
     [[maybe_unused]] const auto nodes = ParseTemplateSource(fixture, R"(
          template<class T> constexpr const T& as_const(const T&&);
          template<class T> constexpr const T& as_const(const T&&) = delete;
     )");
     REQUIRE(fixture.diagnostics.diagnosticsList.size() == 1);
     CHECK(HasTypeErrorContaining(fixture.diagnostics,
                                  "A deleted definition of a function shall be the first declaration of the function"));
}

TEST_CASE("IR - A selected deleted function template is diagnosed", "[unit][ir][templates][overload-resolution]")
{
     Fixture fixture{};
     [[maybe_unused]] const auto nodes = ParseTemplateSource(fixture, R"(
          namespace std
          {
               template <typename T> constexpr const T& as_const(T& value) noexcept { return value; }
               template <typename T> constexpr const T& as_const(const T&&) = delete;
               template <typename T> constexpr T&& move(T& value) { return static_cast<T&&>(value); }
          }
          struct Kitten
          {
               Kitten();
               Kitten(const Kitten&);
               Kitten(Kitten&&);
          };
          int main()
          {
               Kitten x{};
               Kitten moved = std::as_const(std::move(x));
          }
     )");
     CHECK(HasTypeErrorContaining(fixture.diagnostics, "is deleted"));
}

TEST_CASE("IR - static_cast to a non-const lvalue reference rejects prvalues", "[unit][ir][cast]")
{
     Fixture fixture{};
     [[maybe_unused]] const auto nodes = ParseTemplateSource(fixture, "int cast() { return static_cast<int&>(1); }");
     REQUIRE(!fixture.diagnostics.diagnosticsList.empty());
     CHECK(HasTypeErrorContaining(fixture.diagnostics, "is invalid"));
}

TEST_CASE("IR - Copy-initialising a class from an xvalue selects its move constructor", "[unit][ir][classes]")
{
     Fixture fixture{};
     ecpps::abi::ABI::Current().SetPointerSize(sizeof(std::uintptr_t));
     const auto nodes = ParseTemplateSource(fixture, R"(
          struct X {
               X();
               X(int);
               X(const X&);
               X(X&&);
               ~X();
          };
          int main() {
               X x = 0;
               X y = static_cast<X&&>(x);
               return 0;
          }
     )");
     REQUIRE(fixture.diagnostics.diagnosticsList.empty());
     const auto* procedure = FindProcedure(nodes, "main");
     REQUIRE(procedure != nullptr);
     const auto moveConstructorCalls = std::ranges::count_if(
          procedure->Body(),
          [](const auto& node)
          {
               const auto* call = dynamic_cast<const ecpps::ir::SSACallNode*>(node.get());
               if (call == nullptr || call->Function().Name() != "X" || call->Function().parameters.size() != 1)
                    return false;
               const auto* reference =
                    call->Function().parameters.front().type->CastTo<ecpps::typeSystem::ReferenceType>();
               return reference != nullptr && reference->GetKind() == ecpps::typeSystem::ReferenceType::Kind::RValue;
          });
     CHECK(moveConstructorCalls == 1);
}

TEST_CASE("IR - Class xvalue initialisation diagnoses an inaccessible move constructor",
          "[unit][ir][classes][overload-resolution]")
{
     Fixture fixture{};
     ecpps::abi::ABI::Current().SetPointerSize(sizeof(std::uintptr_t));
     [[maybe_unused]] const auto nodes = ParseTemplateSource(fixture, R"(
          struct X {
               X(int);
               X(const X&);
          private:
               X(X&&);
          public:
               ~X();
          };
          int main() {
               X x = 0;
               X y = static_cast<X&&>(x);
               return 0;
          }
     )");
     REQUIRE(fixture.diagnostics.diagnosticsList.size() == 1);
     const auto& diagnostic = *fixture.diagnostics.diagnosticsList.front();
     CHECK(diagnostic.Message() == "Selected constructor is not accessible");
     REQUIRE(diagnostic.SubDiagnostics().size() == 1);
     CHECK(diagnostic.SubDiagnostics().front()->Message().contains("X&&"));
     REQUIRE(diagnostic.SubDiagnostics().front()->SubDiagnostics().size() == 1);
     CHECK(diagnostic.SubDiagnostics().front()->SubDiagnostics().front()->Message().contains("private"));
}

TEST_CASE("IR - Unsupported named casts are diagnosed", "[unit][ir][cast]")
{
     Fixture fixture{};
     const auto* const name = GENERATE("static_cast", "dynamic_cast", "reinterpret_cast");
     const auto nodes = ParseTemplateSource(fixture, std::format("void test() {{ {}<void>(1); }}", name));
     CHECK(HasTypeErrorContaining(fixture.diagnostics, std::format("{} from 'int' to 'void' is not supported", name)));
}

TEST_CASE("IR - Runtime static_cast to bool materialises a value", "[unit][ir][cast]")
{
     Fixture fixture{};
     const auto nodes =
          ParseTemplateSource(fixture, "int cast(int cat) { return static_cast<int>(static_cast<bool>(cat)); }");
     REQUIRE(fixture.diagnostics.diagnosticsList.empty());
     const auto* procedure = FindProcedure(nodes, "cast");
     REQUIRE(procedure != nullptr);
     const auto& body = procedure->Body();
     const auto* comparison = FindNode<ecpps::ir::SSACompareNode>(body);
     const auto* conversion = FindNode<ecpps::ir::SSAConvertNode>(body);
     const auto* returned = FindNode<ecpps::ir::SSAReturnNode>(body);
     REQUIRE(comparison != nullptr);
     REQUIRE(conversion != nullptr);
     REQUIRE(returned != nullptr);
     CHECK(comparison->Predicate() == ecpps::ir::ComparisonPredicate::NotEqual);
     CHECK(&conversion->Src() == &comparison->Result());
     CHECK(conversion->Type() == ecpps::ir::ConversionType::BooleanToInteger);
     CHECK(returned->Operand() == &conversion->Result());
     CHECK(FindNode<ecpps::ir::SSABranchNode>(body) == nullptr);
}

TEST_CASE("IR - Boolean conversions and comparison values", "[unit][ir][bool]")
{
     Fixture fixture{};
     const ScopedNullPointerAbi abi{};
     const auto* source = GENERATE(
          "bool cat(int a, int b) { return a < b; }", "int cat(unsigned a, unsigned b) { return (a < b) + (a == b); }",
          "bool cat(int* p) { return static_cast<bool>(p); }",
          "bool cat(int a) { bool kitten = a; kitten = a != 256; return !kitten; }",
          "bool cat() { bool kitten = true; return kitten; }",
          "bool meow(bool b) { return b; } bool cat(int a) { return meow(a < 0); }",
          "bool cat() { return static_cast<bool>(nullptr); }", "int cat(bool b) { return b; }");
     CAPTURE(source);
     const auto nodes = ParseTemplateSource(fixture, source);
     REQUIRE(fixture.diagnostics.diagnosticsList.empty());
     REQUIRE(FindProcedure(nodes, "cat") != nullptr);
}

TEST_CASE("IR - Null pointer values use the encoder representation", "[unit][ir][nullptr]")
{
     const ScopedNullPointerAbi abi{};
     const ecpps::typeSystem::NullptrType nullptrType{"decltype(nullptr)", ecpps::typeSystem::Qualifiers::None};
     const ecpps::typeSystem::PointerType voidPointer{ecpps::typeSystem::g_void.get(), "void*",
                                                      ecpps::typeSystem::Qualifiers::None};
     CHECK(nullptrType.Size() == voidPointer.Size());
     CHECK(nullptrType.Alignment() == 8);

     Fixture fixture{};
     const auto* source =
          GENERATE("int* cat() { return nullptr; }", "bool cat(int* p) { return p == nullptr; }",
                   "bool cat(int* p) { return nullptr == p; }", "bool cat() { return nullptr == nullptr; }",
                   "bool cat(int* p) { return static_cast<bool>(p); }");
     CAPTURE(source);
     const auto nodes = ParseTemplateSource(fixture, source);
     REQUIRE(fixture.diagnostics.diagnosticsList.empty());
     const auto* procedure = FindProcedure(nodes, "cat");
     REQUIRE(procedure != nullptr);
     const auto* immediate = FindNode<ecpps::ir::SSAImmNode>(procedure->Body());
     REQUIRE(immediate != nullptr);
     CHECK(immediate->Value() == 0);
     CHECK(immediate->Result().Width() == 64);
     CHECK(FindNode<ecpps::ir::SSAPointerConvertNode>(procedure->Body()) == nullptr);
}

TEST_CASE("IR - Pointer layout depends on the pointee type", "[unit][ir][nullptr]")
{
     using namespace ecpps::typeSystem;
     const ScopedNullPointerAbi abi{};
     ecpps::abi::ABI::Current().pointerLayout = TestPointerLayout{};
     const FunctionType function{
          g_void.get(), {}, false, false, LanguageLinkage::Cpp, false, false, FunctionRefQualifier::None, "void()"};
     const std::array pointers{
          PointerType{g_void.get(), "void*", Qualifiers::None},
          PointerType{g_int.get(), "int*", Qualifiers::None},
          PointerType{&function, "void(*)()", Qualifiers::None},
     };
     CHECK(std::ranges::equal(pointers | std::views::transform(&PointerType::Size), std::array{8uz, 4uz, 16uz}));
     CHECK(std::ranges::equal(pointers | std::views::transform(&PointerType::Alignment), std::array{4uz, 2uz, 8uz}));

     const NullptrType nullptrType{"decltype(nullptr)", Qualifiers::None};
     CHECK(nullptrType.Size() == pointers.front().Size());
}

TEST_CASE("IR - Boolean local allocation uses value width", "[unit][ir][bool]")
{
     Fixture fixture{};
     const auto nodes = ParseTemplateSource(fixture, "void cat() { bool meow = true; }");
     REQUIRE(fixture.diagnostics.diagnosticsList.empty());
     const auto* procedure = FindProcedure(nodes, "cat");
     REQUIRE(procedure != nullptr);
     const auto* allocation = FindNode<ecpps::ir::AllocationNode>(procedure->Body());
     REQUIRE(allocation != nullptr);
     CHECK(allocation->Node().Width() == 1);
     CHECK(allocation->Node().StorageSize() == 1);
     CHECK(allocation->ToString(0).contains("width=1"));
}

TEST_CASE("IR - Boolean narrowing and invalid conversions", "[unit][ir][bool]")
{
     Fixture fixture{};
     const auto* source = GENERATE("bool cat() { return nullptr; }", "void cat(bool b) { ++b; }",
                                   "void cat(int* p) { bool kitten{p}; }", "void cat() { bool kitten{2}; }");
     CAPTURE(source);
     const auto nodes = ParseTemplateSource(fixture, source);
     CHECK_FALSE(fixture.diagnostics.diagnosticsList.empty());
}

TEST_CASE("IR - N4950 integer list initialisation narrowing", "[unit][ir][narrowing]")
{
     Fixture fixture{};
     const auto nodes = ParseTemplateSource(fixture, R"(
          void cat() {
               char kitten{-1};
               int x = 999;
               char c1 = x;
               char c4{99};
               unsigned char uc1 = {5};
          }
     )");
     std::string diagnosticMessages{};
     for (const auto& diagnostic : fixture.diagnostics.diagnosticsList)
     {
          diagnosticMessages += diagnostic->Message();
          diagnosticMessages += '\n';
     }
     CAPTURE(diagnosticMessages);
     CHECK(fixture.diagnostics.diagnosticsList.empty());
     CHECK(FindProcedure(nodes, "cat") != nullptr);
}

TEST_CASE("IR - N4950 narrowing list initialisation is diagnosed", "[unit][ir][narrowing]")
{
     Fixture fixture{};
     const auto* source = GENERATE(
          "void cat() { int kitten = 999; char meow{kitten}; }",
          "void cat() { const int kitten = 999; char meow{kitten}; }", "void cat() { unsigned char kitten = {-1}; }",
          "void cat() { unsigned int kitten = {-1}; }", "void cat() { bool kitten = {\"meow\"}; }");
     CAPTURE(source);
     [[maybe_unused]] const auto nodes = ParseTemplateSource(fixture, source);
     std::string diagnosticMessages{};
     for (const auto& diagnostic : fixture.diagnostics.diagnosticsList)
     {
          diagnosticMessages += diagnostic->Message();
          diagnosticMessages += '\n';
     }
     CAPTURE(diagnosticMessages);
     CHECK(HasTypeErrorContaining(fixture.diagnostics, "Narrowing conversion"));
}

TEST_CASE("IR - Static cast from an object pointer to cv void pointer", "[unit][ir][cast]")
{
     Fixture fixture{};
     ecpps::abi::ABI::Current().SetPointerSize(sizeof(std::uintptr_t));
     SECTION("The source pointer is loaded and its pointee qualifiers are preserved")
     {
          const auto nodes = ParseTemplateSource(
               fixture, "const void* cast(const int* value) { return static_cast<const void*>(value); }");
          REQUIRE(fixture.diagnostics.diagnosticsList.empty());
          const auto* procedure = FindProcedure(nodes, "cast");
          REQUIRE(procedure != nullptr);
          const auto& body = procedure->Body();
          const auto cast = std::ranges::find_if(body,
                                                 [](const auto& node)
                                                 {
                                                      return node->Kind() == ecpps::ir::NodeKind::PointerConversion;
                                                 });
          REQUIRE(cast != body.end());
          REQUIRE(cast != body.begin());
          const auto* conversion = dynamic_cast<const ecpps::ir::SSAPointerConvertNode*>(cast->get());
          REQUIRE(conversion != nullptr);
          const auto* load = dynamic_cast<const ecpps::ir::SSALoadNode*>(std::prev(cast)->get());
          REQUIRE(load != nullptr);
          CHECK(&conversion->Src() == &load->Result());
     }
     SECTION("Discarding const on the pointed-to object is invalid")
     {
          const auto nodes =
               ParseTemplateSource(fixture, "void* cast(const int* value) { return static_cast<void*>(value); }");
          CHECK(HasTypeErrorContaining(fixture.diagnostics, "is invalid"));
     }
}

TEST_CASE("IR - Static cast respects pointee qualification", "[unit][ir][cast]")
{
     Fixture fixture{};
     ecpps::abi::ABI::Current().SetPointerSize(sizeof(std::uintptr_t));
     SECTION("Cannot discard const even when the object is mutable")
     {
          const auto nodes = ParseTemplateSource(fixture, R"(
               int main()
               {
                    int kitten{};
                    const int* ptr = &kitten;
                    int* unmeow = static_cast<int*>(ptr);
               }
          )");
          CHECK(HasTypeErrorContaining(fixture.diagnostics, "static_cast from 'const int* ' to 'int* ' is invalid"));
     }
     SECTION("Can add const")
     {
          const auto nodes = ParseTemplateSource(fixture, R"(
               int main()
               {
                    int kitten{};
                    int* ptr = &kitten;
                    const int* unmeow = static_cast<const int*>(ptr);
               }
          )");
          REQUIRE(fixture.diagnostics.diagnosticsList.empty());
          CHECK(FindProcedure(nodes, "main") != nullptr);
     }
     SECTION("Cannot remove const through nested pointers")
     {
          const auto nodes = ParseTemplateSource(fixture, R"(
               void meow(const int** ptr)
               {
                    int kitten{};
                    int** unmeow = static_cast<int**>(ptr);
               }
          )");
          CHECK(HasTypeErrorContaining(fixture.diagnostics, "static_cast"));
     }
}

TEST_CASE("IR - Const cast follows qualification and reference rules", "[unit][ir][cast]")
{
     Fixture fixture{};
     ecpps::abi::ABI::Current().SetPointerSize(sizeof(std::uintptr_t));
     SECTION("Qualification changes")
     {
          const auto* const declaration = GENERATE("int* cat(const int* value) { return const_cast<int*>(value); }",
                                                   "int* cat(const int*& value) { return const_cast<int*>(value); }",
                                                   "int** cat(const int** value) { return const_cast<int**>(value); }",
                                                   "void* cat(const void* value) { return const_cast<void*>(value); }",
                                                   "int& cat(const int& value) { return const_cast<int&>(value); }",
                                                   "int&& cat(const int& value) { return const_cast<int&&>(value); }");
          const auto nodes = ParseTemplateSource(fixture, declaration);
          REQUIRE(fixture.diagnostics.diagnosticsList.empty());
          CHECK(FindProcedure(nodes, "cat") != nullptr);
     }
     SECTION("Invalid conversions")
     {
          const auto* const expression =
               GENERATE("const_cast<void*>(value)", "const_cast<void>(1)", "const_cast<int&&>(1)");
          const auto nodes = ParseTemplateSource(
               fixture, std::format("void test() {{ int kitten{{}}; const int* value = &kitten; {}; }}", expression));
          CHECK(HasTypeErrorContaining(fixture.diagnostics, "is invalid"));
     }
     SECTION("Accepts null pointers and same-type prvalues")
     {
          const ScopedNullPointerAbi abi{};
          const auto nodes = ParseTemplateSource(fixture, R"(
               int main()
               {
                    int kitten{};
                    int* ptr = const_cast<int*>(nullptr);
                    const int value = const_cast<const int>(kitten);
               }
          )");
          CHECK(fixture.diagnostics.diagnosticsList.empty());
          CHECK(FindProcedure(nodes, "main") != nullptr);
     }
}

TEST_CASE("IR - Static cast from cv void pointer to an object pointer", "[unit][ir][cast]")
{
     Fixture fixture{};
     ecpps::abi::ABI::Current().SetPointerSize(sizeof(std::uintptr_t));
     SECTION("Converts void pointer to int pointer and loads the pointer value")
     {
          const auto nodes =
               ParseTemplateSource(fixture, "int* cast(void* value) { return static_cast<int*>(value); }");
          REQUIRE(fixture.diagnostics.diagnosticsList.empty());
          const auto* procedure = FindProcedure(nodes, "cast");
          REQUIRE(procedure != nullptr);
          const auto& body = procedure->Body();
          const auto cast = std::ranges::find_if(body,
                                                 [](const auto& node)
                                                 {
                                                      return node->Kind() == ecpps::ir::NodeKind::PointerConversion;
                                                 });
          REQUIRE(cast != body.end());
          REQUIRE(cast != body.begin());
          const auto* conversion = dynamic_cast<const ecpps::ir::SSAPointerConvertNode*>(cast->get());
          const auto* load = dynamic_cast<const ecpps::ir::SSALoadNode*>(std::prev(cast)->get());
          REQUIRE(conversion != nullptr);
          REQUIRE(load != nullptr);
          CHECK(&conversion->Src() == &load->Result());
     }
     SECTION("Allows adding pointee qualifiers")
     {
          const auto nodes = ParseTemplateSource(
               fixture,
               "const volatile int* cast(const void* value) { return static_cast<const volatile int*>(value); }");
          REQUIRE(fixture.diagnostics.diagnosticsList.empty());
          CHECK(FindProcedure(nodes, "cast") != nullptr);
     }
     SECTION("Rejects dropping a pointee qualifier")
     {
          const auto nodes =
               ParseTemplateSource(fixture, "int* cast(const void* value) { return static_cast<int*>(value); }");
          CHECK(HasTypeErrorContaining(fixture.diagnostics, "is invalid"));
     }
}

TEST_CASE("IR - Deduced pointer template supports member access and built-in address-of",
          "[unit][ir][overload-resolution]")
{
     Fixture fixture{};
     ecpps::abi::ABI::Current().SetPointerSize(sizeof(std::uintptr_t));
     const auto nodes = ParseTemplateSource(fixture, R"(
          template <typename T> int chromosomes(T* object_ptr) {
               return static_cast<T*>(object_ptr)->meow();
          }
          struct X { int meow(); };
          int main() { X p; return chromosomes(&p); }
     )");

     REQUIRE(fixture.diagnostics.diagnosticsList.empty());
     const auto* main = FindProcedure(nodes, "main");
     REQUIRE(main != nullptr);
     const auto* call = FindCall(*main);
     REQUIRE(call != nullptr);
     CHECK(call->Function().Name() == "chromosomes");
     CHECK(call->Function().templateId != ecpps::typeSystem::InvalidTemplateId);
     REQUIRE(call->Function().parameters.size() == 1);
     CHECK(call->Function().parameters.front().type->RawName() == "X*");

     const auto* chromosomes = FindProcedure(nodes, "chromosomes");
     REQUIRE(chromosomes != nullptr);
     CHECK_FALSE(chromosomes->Body().empty());
     CHECK(std::ranges::any_of(chromosomes->Body(),
                               [](const auto& node)
                               {
                                    return node->Kind() == ecpps::ir::NodeKind::Call;
                               }));
}

TEST_CASE("IR - Deduced pointer template accepts an identity static_cast", "[unit][ir][overload-resolution]")
{
     Fixture fixture{};
     const auto nodes = ParseTemplateSource(fixture, R"(
          template <typename T> T read(T* object_ptr) {
               return *static_cast<T*>(object_ptr);
          }
          int main() { int value = 7; return read(&value); }
     )");

     REQUIRE(fixture.diagnostics.diagnosticsList.empty());
     const auto* main = FindProcedure(nodes, "main");
     REQUIRE(main != nullptr);
     const auto* call = FindCall(*main);
     REQUIRE(call != nullptr);
     CHECK(call->Function().Name() == "read");
     CHECK(call->Function().templateId != ecpps::typeSystem::InvalidTemplateId);
     REQUIRE(call->Function().parameters.size() == 1);
     CHECK(call->Function().parameters.front().type->RawName() == "int*");

     const auto* read = FindProcedure(nodes, "read");
     REQUIRE(read != nullptr);
     CHECK(std::ranges::any_of(read->Body(),
                               [](const auto& node)
                               {
                                    return node->Kind() == ecpps::ir::NodeKind::Load;
                               }));
}

TEST_CASE("IR - Template specialisations are accepted as types", "[unit][ir][overload-resolution]")
{
     Fixture fixture{};
     SECTION("Alias template in a local declaration")
     {
          const auto nodes = ParseTemplateSource(fixture, R"(
               template <typename T> using U = T;
               int main() { U<int> a = 1; }
          )");
          CHECK(FindProcedure(nodes, "main") != nullptr);
     }
     SECTION("Qualified class with a nested alias from the use site")
     {
          const auto nodes = ParseTemplateSource(fixture, R"(
               namespace ns { template <class T> struct Box { T value; }; }
               template <class T> using U = T;
               int main() {
                    using Local = int;
                    ::ns::Box<U<Local>> box;
                    box.value = 9;
                    return box.value;
               }
          )");
          CHECK(FindProcedure(nodes, "main") != nullptr);
     }
     SECTION("A dependent qualified alias target is a type-only context")
     {
          const auto nodes = ParseTemplateSource(fixture, R"(
               struct Owner { using meow = int; };
               template <typename T> using U = T::meow;
               int main() { U<Owner> a = 1; return a; }
          )");
          CHECK(FindProcedure(nodes, "main") != nullptr);
     }
     SECTION("A class specialisation can qualify a member type")
     {
          const auto nodes = ParseTemplateSource(fixture, R"(
               template <typename T> struct MyClass { using Layout = T; };
               int main() { MyClass<short>::Layout a = 1; return a; }
          )");
          CHECK(FindProcedure(nodes, "main") != nullptr);
     }
     SECTION("Pointer use defers the definition and later object use completes it")
     {
          ecpps::abi::ABI::Current().SetPointerSize(sizeof(std::uintptr_t));
          const auto nodes = ParseTemplateSource(fixture, R"(
               template <class T> struct Box { T value; };
               template <class T> using U = Box<T>;
               int read(Box<int>* p) { return p->value; }
               int main() { U<void>* unused; Box<int> actual; actual.value = 11; return actual.value; }
          )");
          CHECK(FindProcedure(nodes, "main") != nullptr);
          CHECK(std::ranges::count(fixture.context.templateTable->specialisations, true,
                                   &ecpps::ir::TemplateSideTable::Specialisation::deferredClass) == 1);
     }
     CHECK(fixture.diagnostics.diagnosticsList.empty());
}

TEST_CASE("IR - Function template calls reuse a specialisation", "[unit][ir][overload-resolution]")
{
     Fixture fixture{};
     const auto nodes = ParseTemplateSource(fixture, R"(
          namespace ns {
               using Result = int;
               template <class T, T N> Result value() { return N; }
               int caller() {
                    using Result = short;
                    using Arg = int;
                    return value<Arg, 7>() + value<int, 7>() + value<int, 8>();
               }
          }
     )");
     REQUIRE(fixture.diagnostics.diagnosticsList.empty());
     CHECK(FindProcedure(nodes, "caller") != nullptr);
     CHECK(fixture.context.templateTable->specialisations.size() == 2);
     const auto* function = FindProcedure(nodes, "value");
     REQUIRE(function != nullptr);
}

TEST_CASE("IR - Qualified ids are resolved when parsing call expressions", "[unit][ir][overload-resolution]")
{
     SECTION("Nested namespaces and overload selection")
     {
          Fixture fixture{};
          const auto nodes = ParseTemplateSource(fixture, R"(
               namespace outer { namespace inner {
                    int value(int input) { return input; }
                    long long value(long long input) { return input; }
               } }
               int main() { return outer::inner::value(1); }
          )");

          CHECK(nodes.size() == 3);
          REQUIRE(fixture.diagnostics.diagnosticsList.empty());
          const auto* main = FindProcedure(nodes, "main");
          REQUIRE(main != nullptr);
          const auto* call = FindCall(*main);
          REQUIRE(call != nullptr);
          CHECK(call->Function().Name() == "value");
          REQUIRE(call->Function().parameters.size() == 1);
          CHECK(call->Function().parameters.front().type->RawName() == "int");
     }

     SECTION("Leading global scope")
     {
          Fixture fixture{};
          const auto nodes = ParseTemplateSource(fixture, R"(
               namespace api { int value(int input) { return input; } }
               int main() { return ::api::value(1); }
          )");

          REQUIRE(fixture.diagnostics.diagnosticsList.empty());
          const auto* main = FindProcedure(nodes, "main");
          REQUIRE(main != nullptr);
          const auto* call = FindCall(*main);
          REQUIRE(call != nullptr);
          CHECK(call->Function().Name() == "value");
     }

     SECTION("Qualified explicit template-ids")
     {
          Fixture fixture{};
          const auto nodes = ParseTemplateSource(fixture, R"(
               namespace api { template <class T> T identity(T value) { return value; } }
               int main() { return api::identity<int>(1); }
          )");

          REQUIRE(fixture.diagnostics.diagnosticsList.empty());
          const auto* main = FindProcedure(nodes, "main");
          REQUIRE(main != nullptr);
          const auto* call = FindCall(*main);
          REQUIRE(call != nullptr);
          CHECK(call->Function().Name() == "identity");
          REQUIRE(call->Function().parameters.size() == 1);
          CHECK(call->Function().parameters.front().type->RawName() == "int");
     }

     SECTION("Global-scope terminal template-id")
     {
          Fixture fixture{};
          const auto nodes = ParseTemplateSource(fixture, R"(
               template <class T> T identity(T value) { return value; }
               int main() { return ::identity<int>(1); }
          )");

          REQUIRE(fixture.diagnostics.diagnosticsList.empty());
          const auto* main = FindProcedure(nodes, "main");
          REQUIRE(main != nullptr);
          const auto* call = FindCall(*main);
          REQUIRE(call != nullptr);
          CHECK(call->Function().Name() == "identity");
          CHECK(call->Function().returnType->RawName() == "int");
     }

     SECTION("Qualified template argument deduction")
     {
          Fixture fixture{};
          const auto nodes = ParseTemplateSource(fixture, R"(
               namespace api { template <class T> T identity(T value) { return value; } }
               int main() { return api::identity(1); }
          )");

          REQUIRE(fixture.diagnostics.diagnosticsList.empty());
          const auto* main = FindProcedure(nodes, "main");
          REQUIRE(main != nullptr);
          const auto* call = FindCall(*main);
          REQUIRE(call != nullptr);
          CHECK(call->Function().Name() == "identity");
          CHECK(call->Function().returnType->RawName() == "int");
     }

     SECTION("Same-named templates use their qualified namespace")
     {
          Fixture fixture{};
          const auto nodes = ParseTemplateSource(fixture, R"(
               namespace first { template <class T> int convert(T value) { return 1; } }
               namespace second { template <class T> int convert(T* value) { return 2; } }
               int main() { int value = 1; return second::convert<int>(&value); }
          )");

          REQUIRE(fixture.diagnostics.diagnosticsList.empty());
          const auto* main = FindProcedure(nodes, "main");
          REQUIRE(main != nullptr);
          const auto* call = FindCall(*main);
          REQUIRE(call != nullptr);
          CHECK(call->Function().Name() == "convert");
          REQUIRE(call->Function().parameters.size() == 1);
          CHECK(call->Function().parameters.front().type->RawName() == "int*");
     }

     SECTION("Parenthesized address of a class-qualified static function")
     {
          Fixture fixture{};
          const auto nodes = ParseTemplateSource(fixture, R"(
               struct MyMeow { static void add(); };
               int main() { (&MyMeow::add)(); return 0; }
          )");

          REQUIRE(fixture.diagnostics.diagnosticsList.empty());
          const auto* main = FindProcedure(nodes, "main");
          REQUIRE(main != nullptr);
          const auto* call = FindCall(*main);
          REQUIRE(call != nullptr);
          CHECK(call->Function().Name() == "add");
          CHECK(call->Function().memberClassInfo != nullptr);
          CHECK(call->Function().isStatic);
     }
}

TEST_CASE("IR - Function pointer declarators and indirect calls are retained", "[unit][ir][overload-resolution]")
{
     Fixture fixture{};
     const auto nodes = ParseTemplateSource(fixture, R"(
          int add(int a, int b) { return a + b; }
          int apply(int (*fn)(int, int), int a, int b) { return fn(a, b); }
          int main() {
               int (*op)(int, int) = *add;
               int (*meow)(int, int) = **add;
               return apply(op, 1, 2) + apply(meow, 1, 2);
          }
     )");

     REQUIRE(fixture.diagnostics.diagnosticsList.empty());
     const auto* apply = FindProcedure(nodes, "apply");
     const auto* main = FindProcedure(nodes, "main");
     REQUIRE(apply != nullptr);
     REQUIRE(main != nullptr);

     const auto* indirectCall = FindCall(*apply);
     REQUIRE(indirectCall != nullptr);
     CHECK(indirectCall->IsIndirect());
     CHECK(indirectCall->Function().parameters.size() == 2);
     CHECK(indirectCall->FunctionPointer().Width() == sizeof(std::uintptr_t) * 8);

     const auto* directCall = FindCall(*main);
     REQUIRE(directCall != nullptr);
     CHECK_FALSE(directCall->IsIndirect());
}

TEST_CASE("IR - Function designators decay in target-directed function pointer contexts",
          "[unit][ir][overload-resolution]")
{
     Fixture fixture{};
     const auto nodes = ParseTemplateSource(fixture, R"(
          int choose(int value) { return value; }
          long long choose(long long value) { return value; }
          int invoke(int (*fn)(int)) { return fn(1); }
          int main() {
               int (*single)(int) = *choose;
               int (*double_indirection)(int) = **choose;
               int (*addressed)(int) = &choose;
               return invoke(choose) + single(1) + double_indirection(1) + addressed(1);
          }
     )");

     CHECK(fixture.context.globalScope->Lookup<ecpps::ir::ScopeNameKind::Function>("choose").size() == 2);
     REQUIRE(fixture.diagnostics.diagnosticsList.empty());
     const auto* invoke = FindProcedure(nodes, "invoke");
     REQUIRE(invoke != nullptr);
     const auto* indirectCall = FindCall(*invoke);
     REQUIRE(indirectCall != nullptr);
     CHECK(indirectCall->IsIndirect());
}

TEST_CASE("IR - Function pointer assignment and calls through dereference preserve function type",
          "[unit][ir][overload-resolution]")
{
     Fixture fixture{};
     const auto nodes = ParseTemplateSource(fixture, R"(
          int choose(int value) { return value; }
          long long choose(long long value) { return value; }
          int main() {
               int (*op)(int) = choose;
               op = *choose;
               return (*op)(1);
          }
     )");

     CHECK(fixture.context.globalScope->Lookup<ecpps::ir::ScopeNameKind::Function>("choose").size() == 2);
     REQUIRE(fixture.diagnostics.diagnosticsList.empty());
     const auto* main = FindProcedure(nodes, "main");
     REQUIRE(main != nullptr);
     const auto* indirectCall = FindCall(*main);
     REQUIRE(indirectCall != nullptr);
     CHECK(indirectCall->IsIndirect());
}

TEST_CASE("IR - Overloaded function arguments use each call candidate's function pointer target",
          "[unit][ir][overload-resolution]")
{
     Fixture fixture{};
     const auto nodes = ParseTemplateSource(fixture, R"(
          int choose(int value) { return value; }
          long long choose(long long value) { return value; }
          int invoke(int (*fn)(int)) { return fn(1); }
          int invoke(int (*fn)(long)) { return fn(1); }
          int main() { return invoke(choose); }
     )");

     CHECK(fixture.context.globalScope->Lookup<ecpps::ir::ScopeNameKind::Function>("choose").size() == 2);
     REQUIRE(fixture.diagnostics.diagnosticsList.empty());
     const auto* main = FindProcedure(nodes, "main");
     REQUIRE(main != nullptr);
     const auto* call = FindCall(*main);
     REQUIRE(call != nullptr);
     CHECK(call->Function().parameters.front().type->RawName().contains("int (int)"));
}

TEST_CASE("IR - Function pointer comparisons apply function and noexcept conversions",
          "[unit][ir][overload-resolution]")
{
     const ScopedNullPointerAbi abi{};
     Fixture fixture{};
     [[maybe_unused]] const auto nodes = ParseTemplateSource(fixture, R"(
          int safe(int value) noexcept { return value; }
          int throwing(int value) { return value; }
          int main() {
               int (*no_throw)(int) noexcept = safe;
               int (*may_throw)(int) = throwing;
               bool has_function = safe;
               if (throwing) has_function = false;
               return (no_throw == may_throw) + (safe == throwing) + (no_throw < may_throw) + !throwing +
                      has_function;
          }
     )");

     CHECK(fixture.diagnostics.diagnosticsList.empty());
}

TEST_CASE("IR - Function parameter types discard top-level pointer qualifiers", "[unit][ir][overload-resolution]")
{
     Fixture fixture{};
     [[maybe_unused]] const auto nodes = ParseTemplateSource(fixture, R"(
          int callback(int value) { return value; }
          int invoke(int (* const fn)(int)) { return fn(1); }
          int main() {
               int (*forward)(int (*fn)(int)) = invoke;
               return forward(&callback);
          }
     )");

     CHECK(fixture.diagnostics.diagnosticsList.empty());
}

TEST_CASE("IR - cv and ref qualified function types are rejected outside member function types",
          "[unit][ir][overload-resolution]")
{
     Fixture fixture{};
     [[maybe_unused]] const auto nodes = ParseTemplateSource(fixture, R"(
          int callback(int value) { return value; }
          int main() {
               int (*invalid)(int) const = callback;
               return 0;
          }
     )");

     CHECK_FALSE(fixture.diagnostics.diagnosticsList.empty());
}

TEST_CASE("IR - Variadic function calls apply default integer promotions", "[unit][ir][overload-resolution]")
{
     Fixture fixture{};
     const auto nodes = ParseTemplateSource(fixture, R"(
          int consume(int fixed, ...) { return fixed; }
          int main() {
               unsigned short extra = 2;
               return consume(1, extra);
          }
     )");

     REQUIRE(fixture.diagnostics.diagnosticsList.empty());
     const auto* main = FindProcedure(nodes, "main");
     REQUIRE(main != nullptr);
     const auto* call = FindCall(*main);
     REQUIRE(call != nullptr);
     CHECK_FALSE(call->IsIndirect());
     CHECK(call->Arguments().size() == 2);
     CHECK(call->Arguments().back()->Width() == ecpps::typeSystem::g_int->Width());
     CHECK(ecpps::typeSystem::PromoteInteger(ecpps::typeSystem::g_unsignedShort.get()) ==
           ecpps::typeSystem::g_int.get());
}

TEST_CASE("IR - Non-static member functions do not decay to ordinary function pointers",
          "[unit][ir][overload-resolution]")
{
     Fixture fixture{};
     [[maybe_unused]] const auto nodes = ParseTemplateSource(fixture, R"(
          struct cat {
               int meow(int value) { return value; }
               int invalid() {
                    int (*ordinary_pointer)(int) = meow;
                    return 0;
               }
          };
     )");

     CHECK_FALSE(fixture.diagnostics.diagnosticsList.empty());
}

TEST_CASE("IR - Unreachable internal-linkage functions are omitted and reachable ones are retained",
          "[unit][ir][linkage]")
{
     Fixture fixture{};
     const auto nodes = ParseTemplateSource(fixture, R"(
          static int unused() { return 1; }
          static int called() { return 2; }
          static int caller() { return called(); }
          static int declared_static();
          int declaration_caller() { return declared_static(); }
          int declared_static() { return 3; }
          static int external_callee() { return 4; }
          int externally_visible() { return external_callee(); }
          inline int inline_function() { return 4; }
          constexpr int constexpr_function() { return 5; }
          namespace {
               int anonymous_unused() { return 6; }
               template <typename T> int local_template(T value) { return value; }
               int template_caller() { return local_template(8); }
          }
          int main() { return caller(); }
     )");
     CHECK(fixture.diagnostics.diagnosticsList.empty());

     const auto hasProcedure = [&nodes](const std::string_view name)
     {
          return std::ranges::any_of(nodes,
                                     [name](const auto& node)
                                     {
                                          const auto* procedure =
                                               dynamic_cast<const ecpps::ir::ProcedureNode*>(node.get());
                                          return procedure != nullptr && procedure->Name() == name;
                                     });
     };

     CHECK_FALSE(hasProcedure("unused"));
     CHECK(hasProcedure("called"));
     CHECK(hasProcedure("caller"));
     CHECK(hasProcedure("declared_static"));
     CHECK(hasProcedure("declaration_caller"));
     CHECK(hasProcedure("external_callee"));
     CHECK(hasProcedure("externally_visible"));
     CHECK(hasProcedure("inline_function"));
     CHECK(hasProcedure("constexpr_function"));
     CHECK_FALSE(hasProcedure("anonymous_unused"));
     CHECK_FALSE(hasProcedure("local_template"));
     CHECK_FALSE(hasProcedure("template_caller"));
     CHECK(hasProcedure("main"));

     for (const auto& node : nodes)
          if (const auto* procedure = dynamic_cast<const ecpps::ir::ProcedureNode*>(node.get()))
          {
               if (procedure->Name() == "inline_function" || procedure->Name() == "constexpr_function")
                    CHECK(procedure->Linkage() == ecpps::abi::Linkage::External);
               if (procedure->Name() == "called") CHECK(procedure->Linkage() == ecpps::abi::Linkage::Internal);
               if (procedure->Name() == "declared_static") CHECK(procedure->Linkage() == ecpps::abi::Linkage::Internal);
          }
}

TEST_CASE("IR - Taking the address of an internal-linkage function retains its procedure", "[unit][ir][linkage]")
{
     Fixture fixture{};
     const auto nodes = ParseTemplateSource(fixture, R"(
          static int target() { return 1; }
          int main() {
               int (*function)() = &target;
               return function();
          }
     )");
     CHECK(fixture.diagnostics.diagnosticsList.empty());

     CHECK(std::ranges::any_of(nodes,
                               [](const auto& node)
                               {
                                    const auto* procedure = dynamic_cast<const ecpps::ir::ProcedureNode*>(node.get());
                                    return procedure != nullptr && procedure->Name() == "target";
                               }));
}

TEST_CASE("IR - Unreachable mutually recursive internal functions are omitted", "[unit][ir][linkage]")
{
     Fixture fixture{};
     const auto nodes = ParseTemplateSource(fixture, R"(
          static int second(int value);
          static int first(int value) { return second(value); }
          static int second(int value) { return first(value); }
          int main() { return 0; }
     )");
     CHECK(fixture.diagnostics.diagnosticsList.empty());

     CHECK(std::ranges::none_of(nodes,
                                [](const auto& node)
                                {
                                     const auto* procedure = dynamic_cast<const ecpps::ir::ProcedureNode*>(node.get());
                                     return procedure != nullptr &&
                                            (procedure->Name() == "first" || procedure->Name() == "second");
                                }));
}

TEST_CASE("IR - Function pointers do not convert to object pointers", "[unit][ir][overload-resolution]")
{
     Fixture fixture{};
     [[maybe_unused]] const auto nodes = ParseTemplateSource(fixture, R"(
          int function(int value) { return value; }
          int main() {
               void* object_pointer = function;
               return 0;
          }
     )");

     CHECK_FALSE(fixture.diagnostics.diagnosticsList.empty());
}

TEST_CASE("IR - Function pointer exception specifications follow N4950 conversion direction",
          "[unit][ir][overload-resolution]")
{
     SECTION("A noexcept function converts to a potentially throwing function pointer")
     {
          Fixture fixture{};
          [[maybe_unused]] const auto nodes = ParseTemplateSource(fixture, R"(
               void safe() noexcept {}
               void throwing() noexcept(false) {}
               int main() {
                    void (*can_throw)() = safe;
                    void (*also_can_throw)() = throwing;
                    void (*no_throw)() noexcept = safe;
                    return 0;
               }
          )");
          CHECK(fixture.diagnostics.diagnosticsList.empty());
     }

     SECTION("A potentially throwing function cannot convert to a noexcept function pointer")
     {
          Fixture fixture{};
          [[maybe_unused]] const auto nodes = ParseTemplateSource(fixture, R"(
               void throwing() {}
               int main() {
                    void (*no_throw)() noexcept = throwing;
                    return 0;
               }
          )");
          CHECK_FALSE(fixture.diagnostics.diagnosticsList.empty());
     }
}

TEST_CASE("IR - C and C++ language linkage are retained across function redeclarations",
          "[unit][ir][overload-resolution]")
{
     Fixture fixture{};
     [[maybe_unused]] const auto nodes = ParseTemplateSource(fixture, R"(
          extern "C" int c_add(int left, int right);
          int c_add(int left, int right) { return left + right; }
          extern "C++" int cpp_add(int left, int right);
          int cpp_add(int left, int right) { return left + right; }
          extern "C" int apply(int (*callback)(int, int)) { return callback(1, 2); }
          extern "C" int c_identity(int value);
          int c_identity(int value) { return value; }
          extern "C" int callback_apply(int (*callback)(int));
          int callback_apply(int (*callback)(int)) { return callback(1); }
          int main() { return apply(c_add) + callback_apply(c_identity) + cpp_add(1, 2); }
     )");

     CHECK(fixture.diagnostics.diagnosticsList.empty());
}

TEST_CASE("IR - C language linkage functions cannot be overloaded", "[unit][ir][overload-resolution]")
{
     Fixture fixture{};
     [[maybe_unused]] const auto nodes = ParseTemplateSource(fixture, R"(
          extern "C" int conflict(int value);
          extern "C" int conflict(long value);
          int main() { return 0; }
     )");

     CHECK_FALSE(fixture.diagnostics.diagnosticsList.empty());
}

TEST_CASE("IR - Indirect calls preserve reference returns and variadic promotions", "[unit][ir][overload-resolution]")
{
     Fixture fixture{};
     [[maybe_unused]] const auto nodes = ParseTemplateSource(fixture, R"(
          int& identity(int& value) { return value; }
          int consume(int fixed, ...) { return fixed; }
          int main() {
               int& (*reference_fn)(int&) = identity;
               int (*variadic_fn)(int, ...) = consume;
               int value = 1;
               char extra = 2;
               reference_fn(value) = variadic_fn(value, extra);
               return value;
          }
     )");

     REQUIRE(fixture.diagnostics.diagnosticsList.empty());
}

TEST_CASE("IR - sizeof rejects function designators", "[unit][ir][overload-resolution]")
{
     Fixture fixture{};
     [[maybe_unused]] const auto nodes = ParseTemplateSource(fixture, R"(
          int add(int left, int right) { return left + right; }
          int main() { return sizeof(add); }
     )");
     CHECK_FALSE(fixture.diagnostics.diagnosticsList.empty());
}

TEST_CASE("IR - Function pointer data members support qualified template addresses and calls",
          "[unit][ir][overload-resolution]")
{
     Fixture fixture{};
     [[maybe_unused]] const auto nodes = ParseTemplateSource(fixture, R"(
          struct cat { int chromosomes() { return 38; } };
          template <typename T> int chromosomes(void* object_ptr)
          {
               return static_cast<T*>(object_ptr)->chromosomes();
          }
          struct lifeform_vtable { int (*chromosomes)(void*); };
          class lifeform_ref
          {
               lifeform_vtable vtable;
               void* object_ptr;
          public:
               template <typename T> lifeform_ref(T& lifeform)
               {
                    vtable.chromosomes = ::chromosomes<T>;
                    object_ptr = &lifeform;
               }
               int chromosomes() { return vtable.chromosomes(object_ptr); }
          };
          int main() { cat c{}; lifeform_ref c_ref{c}; return c_ref.chromosomes(); }
     )");

     for (const auto& error : fixture.diagnostics.diagnosticsList)
          UNSCOPED_INFO(error->Source().line << " " << error->Message());
     REQUIRE(fixture.diagnostics.diagnosticsList.empty());
}

TEST_CASE("IR - Invalid template uses are diagnosed", "[unit][ir][overload-resolution]")
{
     Fixture fixture{};
     std::string source;
     std::string expected;
     SECTION("A function specialisation still checks call arguments")
     {
          source = "template<class T> void f(T value) {} int main() { f<int>(); }";
          expected = "No matching overload for call to 'f'";
     }
     SECTION("A function template cannot supply a type")
     {
          source = "template<class T> void f() {} int main() { f<int> value; }";
          expected = "Expected a type template";
     }
     SECTION("Integral template arguments cannot narrow")
     {
          source = "template<unsigned char N> int f() { return N; } int main() { return f<256>(); }";
          expected = "Expected an integral converted constant expression";
     }
     SECTION("Recursive instantiation fails without re-entering the same specialisation")
     {
          source = "template<class T> int f() { return f<int>(); } int main() { return f<int>(); }";
          expected = "Recursive template instantiation";
     }
     const auto nodes = ParseTemplateSource(fixture, source);
     CHECK(HasTypeErrorContaining(fixture.diagnostics, expected));
}

TEST_CASE("IR - Member templates are registered in class scope", "[unit][ir][overload-resolution]")
{
     Fixture fixture{};
     const auto nodes = ParseTemplateSource(fixture, R"(
          class C {
               template<class T> T hidden(T value) { return value; }
          public:
               template<class T> C(T value) {}
          };
     )");
     REQUIRE(fixture.diagnostics.diagnosticsList.empty());
     const auto id = fixture.context.globalScope->classes.at("C");
     const auto& scope = *fixture.context.classTable->classes.at(id).scope;
     CHECK(scope.memberAccess.at("hidden") == ecpps::typeSystem::Access::Private);
     CHECK(scope.memberAccess.at("C") == ecpps::typeSystem::Access::Public);
     CHECK(fixture.context.templateTable->definitionScopes.size() == 2);
     for (const auto& contexts : fixture.context.templateTable->definitionScopes | std::views::values)
          CHECK(&contexts.back()->GetScope() == &scope);
     CHECK(FindProcedure(nodes, "hidden") == nullptr);
}

TEST_CASE("IR - Member template declarations and definitions reuse a specialisation", "[unit][ir][overload-resolution]")
{
     Fixture fixture{};
     ecpps::abi::ABI::Current().SetPointerSize(sizeof(std::uintptr_t));
     std::vector<ecpps::MacroReplacement> macros;
     ecpps::Preprocessor preprocessor{fixture.astAllocator};
     std::string source;
     SECTION("Member function")
     {
          source = "struct C { template<class T> T get(T value) { return value; } };";
     }
     SECTION("Constructor")
     {
          source = "struct C { template<class T> C(T value) {} };";
     }
     const auto tokens = preprocessor.Parse(source, macros, "");
     const auto ast = std::make_shared<std::vector<ecpps::ast::NodePointer>>(
          ecpps::ast::AST{ecpps::Tokeniser::Tokenise(tokens, fixture.astAllocator), fixture.diagnostics}.Parse(
               fixture.astAllocator));
     fixture.context.astOwner = ast;
     const auto nodes = fixture.Parse(*ast);
     auto& types = ecpps::ir::GetTypeContext();
     const auto id = fixture.context.templateTable->definitionScopes.begin()->first;
     const auto& info = types.Template(id);
     const auto classId = fixture.context.globalScope->classes.at("C");
     const auto& constructors = fixture.context.classTable->classes.at(classId).constructors;
     const auto constructorCount = constructors.size();
     const std::array arguments{
          ecpps::ir::TemplateSideTable::Argument{.first = ecpps::typeSystem::g_int.get(), .second = std::nullopt},
     };
     using enum ecpps::ir::Context::InstantiationMode;
     const auto declaration = fixture.context.TryInstantiate(info, arguments, DeclarationOnly);
     const auto bodiesAfterProbe = fixture.context.templateTable->built.size();
     const auto definition = fixture.context.TryInstantiate(info, arguments, Definition);
     const auto repeated = fixture.context.TryInstantiate(info, arguments, Definition);
     types.Template(id).syntax.reset();

     REQUIRE(fixture.diagnostics.diagnosticsList.empty());
     CHECK(bodiesAfterProbe == 0);
     const auto& function = std::get<std::shared_ptr<ecpps::ir::FunctionScope>>(declaration);
     REQUIRE(function != nullptr);
     CHECK(function->templateId == id);
     CHECK(std::get<std::shared_ptr<ecpps::ir::FunctionScope>>(definition) == function);
     CHECK(std::get<std::shared_ptr<ecpps::ir::FunctionScope>>(repeated) == function);
     CHECK(fixture.context.templateTable->built.size() == 1);
     CHECK(constructors.size() == constructorCount);
}

TEST_CASE("IR - A member call accepts explicit template arguments", "[unit][ir][overload-resolution]")
{
     Fixture fixture{};
     ecpps::abi::ABI::Current().SetPointerSize(sizeof(std::uintptr_t));
     const auto nodes = ParseTemplateSource(fixture, R"(
          struct Cat {
               int purr() { return 1; }
               template<class T> T purr() { return 7; }
          };
          int main() { Cat meow; return meow.purr<int>(); }
     )");
     REQUIRE(fixture.diagnostics.diagnosticsList.empty());
     const auto* main = FindProcedure(nodes, "main");
     REQUIRE(main != nullptr);
     const auto* call = FindCall(*main);
     REQUIRE(call != nullptr);
     CHECK(call->Function().Name() == "purr");
     CHECK(call->Function().templateId != ecpps::typeSystem::InvalidTemplateId);
}

TEST_CASE("IR - Function template arguments are deduced from call arguments", "[unit][ir][overload-resolution]")
{
     Fixture fixture{};
     const auto nodes = ParseTemplateSource(fixture, R"(
          template<class T> T&& pass(T&& value);
          template<class T> const T& observe(const T& value) { return value; }
          void lvalue_call() { int value = 3; pass(value); }
          void rvalue_call() { pass(4); }
          void const_reference_call() { const int value = 5; observe(value); observe(value); }
     )");

     REQUIRE(fixture.diagnostics.diagnosticsList.empty());
     const auto* lvalueProcedure = FindProcedure(nodes, "lvalue_call");
     const auto* rvalueProcedure = FindProcedure(nodes, "rvalue_call");
     const auto* constReferenceProcedure = FindProcedure(nodes, "const_reference_call");
     REQUIRE(lvalueProcedure != nullptr);
     REQUIRE(rvalueProcedure != nullptr);
     REQUIRE(constReferenceProcedure != nullptr);
     const auto* lvalueCall = FindCall(*lvalueProcedure);
     const auto* rvalueCall = FindCall(*rvalueProcedure);
     const auto* constReferenceCall = FindCall(*constReferenceProcedure);
     REQUIRE(lvalueCall != nullptr);
     REQUIRE(rvalueCall != nullptr);
     REQUIRE(constReferenceCall != nullptr);
     CHECK(lvalueCall->Function().parameters.front().type->RawName() == "int&");
     CHECK(rvalueCall->Function().parameters.front().type->RawName() == "int&&");
     CHECK(constReferenceCall->Function().parameters.front().type->RawName() == "const int&");
     CHECK(constReferenceCall->Function().isMemberFunctionDefined);
     CHECK(fixture.context.templateTable->specialisations.size() == 3);
     const auto* observeDefinition = FindProcedure(nodes, "observe");
     REQUIRE(observeDefinition != nullptr);
     CHECK_FALSE(observeDefinition->Body().empty());

     const auto deducedLvalue = std::ranges::find_if(
          fixture.context.templateTable->specialisations,
          [&](const auto& entry)
          {
               const auto* function = std::get_if<std::shared_ptr<ecpps::ir::FunctionScope>>(&entry.result);
               return function != nullptr && function->get() == std::addressof(lvalueCall->Function());
          });
     REQUIRE(deducedLvalue != fixture.context.templateTable->specialisations.end());
     REQUIRE(deducedLvalue->arguments.size() == 1);
     CHECK(deducedLvalue->arguments.front().first->RawName() == "int&");
}

TEST_CASE("IR - A deduced function template instantiates its arithmetic body", "[unit][ir][overload-resolution]")
{
     CHECK(ecpps::typeSystem::InvalidTemplateId != static_cast<ecpps::typeSystem::TemplateId>(0));
     CHECK(ecpps::typeSystem::InvalidClassId != static_cast<ecpps::typeSystem::ClassId>(0));
     Fixture fixture{};
     const auto nodes = ParseTemplateSource(fixture, R"(
          template <typename T> T add(T a, T b) { return a + b; }
          int main() { (add)(1, 2); return 0; }
     )");

     REQUIRE(fixture.diagnostics.diagnosticsList.empty());
     const auto* main = FindProcedure(nodes, "main");
     REQUIRE(main != nullptr);
     const auto* call = FindCall(*main);
     REQUIRE(call != nullptr);
     CHECK(call->Function().Name() == "add");
     CHECK(call->Function().templateId != ecpps::typeSystem::InvalidTemplateId);
     CHECK(call->Function().returnType->RawName() == "int");
     CHECK(call->Function().isMemberFunctionDefined);

     const auto* addDefinition = FindProcedure(nodes, "add");
     REQUIRE(addDefinition != nullptr);
     CHECK_FALSE(addDefinition->Body().empty());
     REQUIRE(fixture.context.templateTable->specialisations.size() == 1);
     const auto& specialisation = fixture.context.templateTable->specialisations.front();
     REQUIRE(specialisation.arguments.size() == 1);
     CHECK(specialisation.arguments.front().first->RawName() == "int");
}

TEST_CASE("IR - Function template deduction preserves function default arguments", "[unit][ir][overload-resolution]")
{
     Fixture fixture{};
     const auto nodes = ParseTemplateSource(fixture, R"(
          template<class T> T choose(T value, T fallback = 7) { return fallback; }
          int main() { return choose(1); }
     )");

     REQUIRE(fixture.diagnostics.diagnosticsList.empty());
     const auto* main = FindProcedure(nodes, "main");
     REQUIRE(main != nullptr);
     const auto* call = FindCall(*main);
     REQUIRE(call != nullptr);
     CHECK(call->Function().Name() == "choose");
     REQUIRE(call->Arguments().size() == 2);
     CHECK(call->Function().parameters.size() == 2);
     CHECK(call->Function().templateId != ecpps::typeSystem::InvalidTemplateId);
}

TEST_CASE("IR - Function template deduction applies cv and array adjustments", "[unit][ir][overload-resolution]")
{
     Fixture fixture{};
     const auto nodes = ParseTemplateSource(fixture, R"(
          template<class T> void by_value(const T value) {}
          template<class T> void by_pointer(T* value) {}
          template<class T> void by_reference(T& value) {}
          void value_call() { const int value = 1; by_value(value); }
          void pointer_cv_call() { const int value = 1; by_pointer(&value); }
          void array_call() { int values[3]; by_pointer(values); }
          void reference_cv_call() { const int value = 1; by_reference(value); }
     )");

     REQUIRE(fixture.diagnostics.diagnosticsList.empty());
     const auto* valueProcedure = FindProcedure(nodes, "value_call");
     const auto* pointerCvProcedure = FindProcedure(nodes, "pointer_cv_call");
     const auto* arrayProcedure = FindProcedure(nodes, "array_call");
     const auto* referenceCvProcedure = FindProcedure(nodes, "reference_cv_call");
     REQUIRE(valueProcedure != nullptr);
     REQUIRE(pointerCvProcedure != nullptr);
     REQUIRE(arrayProcedure != nullptr);
     REQUIRE(referenceCvProcedure != nullptr);
     const auto* valueCall = FindCall(*valueProcedure);
     const auto* pointerCvCall = FindCall(*pointerCvProcedure);
     const auto* arrayCall = FindCall(*arrayProcedure);
     const auto* referenceCvCall = FindCall(*referenceCvProcedure);
     REQUIRE(valueCall != nullptr);
     REQUIRE(pointerCvCall != nullptr);
     REQUIRE(arrayCall != nullptr);
     REQUIRE(referenceCvCall != nullptr);
     CHECK(valueCall->Function().parameters.front().type->RawName() == "const int");
     CHECK(pointerCvCall->Function().parameters.front().type->RawName() == "const int*");
     CHECK(arrayCall->Function().parameters.front().type->RawName() == "int*");
     CHECK(referenceCvCall->Function().parameters.front().type->RawName() == "const int&");
     CHECK(fixture.context.templateTable->specialisations.size() == 4);
}

TEST_CASE("IR - A non-template function wins an equal-rank template overload", "[unit][ir][overload-resolution]")
{
     Fixture fixture{};
     const auto nodes = ParseTemplateSource(fixture, R"(
          template<class T> int select(T value) { return 1; }
          int select(int value) { return 2; }
          int call() { return select(1); }
     )");

     REQUIRE(fixture.diagnostics.diagnosticsList.empty());
     const auto* procedure = FindProcedure(nodes, "call");
     REQUIRE(procedure != nullptr);
     const auto* call = FindCall(*procedure);
     REQUIRE(call != nullptr);
     CHECK(call->Function().templateId == ecpps::typeSystem::InvalidTemplateId);
}

TEST_CASE("IR - Better conversion sequences are considered before the non-template tie-breaker",
          "[unit][ir][overload-resolution]")
{
     Fixture fixture{};
     const auto nodes = ParseTemplateSource(fixture, R"(
          template<class T> int choose(T first, long second) { return 1; }
          int choose(long first, int second) { return 2; }
          int call() { return choose(1, 1); }
     )");

     CHECK(HasTypeErrorContaining(fixture.diagnostics, "ambiguous"));
     const auto* procedure = FindProcedure(nodes, "call");
     REQUIRE(procedure != nullptr);
     CHECK(FindCall(*procedure) == nullptr);
}

TEST_CASE("IR - Function template partial ordering prefers a pointer pattern", "[unit][ir][overload-resolution]")
{
     Fixture fixture{};
     const auto nodes = ParseTemplateSource(fixture, R"(
          template<class T> int select(T value) { return 1; }
          template<class T> int select(T* value) { return 2; }
          int call() { int value = 0; return select(&value); }
     )");

     REQUIRE(fixture.diagnostics.diagnosticsList.empty());
     const auto* procedure = FindProcedure(nodes, "call");
     REQUIRE(procedure != nullptr);
     const auto* call = FindCall(*procedure);
     REQUIRE(call != nullptr);
     REQUIRE(call->Function().templateId != ecpps::typeSystem::InvalidTemplateId);
     const auto specialisation =
          std::ranges::find_if(fixture.context.templateTable->specialisations,
                               [&](const auto& entry)
                               {
                                    const auto* function =
                                         std::get_if<std::shared_ptr<ecpps::ir::FunctionScope>>(&entry.result);
                                    return function != nullptr && function->get() == std::addressof(call->Function());
                               });
     REQUIRE(specialisation != fixture.context.templateTable->specialisations.end());
     REQUIRE(specialisation->arguments.size() == 1);
     CHECK(specialisation->arguments.front().first->RawName() == "int");
}

TEST_CASE("IR - Function template deduction rejects missing and conflicting argument types",
          "[unit][ir][overload-resolution]")
{
     Fixture fixture{};
     const auto nodes = ParseTemplateSource(fixture, R"(
          template<class T> void same(T left, T right) {}
          template<class T> void defaulted(T value = 0) {}
          template<class T> T return_only();
          void conflicting_call() { same(1, true); }
          void defaulted_call() { defaulted(); }
          void return_only_call() { return_only(); }
     )");

     CHECK(HasTypeErrorContaining(fixture.diagnostics, "No matching overload for call to 'same'"));
     CHECK(HasTypeErrorContaining(fixture.diagnostics, "No matching overload for call to 'defaulted'"));
     CHECK(HasTypeErrorContaining(fixture.diagnostics, "No matching overload for call to 'return_only'"));
     const auto* conflictingProcedure = FindProcedure(nodes, "conflicting_call");
     const auto* defaultedProcedure = FindProcedure(nodes, "defaulted_call");
     const auto* returnOnlyProcedure = FindProcedure(nodes, "return_only_call");
     REQUIRE(conflictingProcedure != nullptr);
     REQUIRE(defaultedProcedure != nullptr);
     REQUIRE(returnOnlyProcedure != nullptr);
     CHECK(FindCall(*conflictingProcedure) == nullptr);
     CHECK(FindCall(*defaultedProcedure) == nullptr);
     CHECK(FindCall(*returnOnlyProcedure) == nullptr);
}

TEST_CASE("IR - Equally specialised function templates remain ambiguous", "[unit][ir][overload-resolution]")
{
     Fixture fixture{};
     const auto nodes = ParseTemplateSource(fixture, R"(
          template<class T> int pick(T first, int second) { return 1; }
          template<class T> int pick(int first, T second) { return 2; }
          int call() { return pick(1, 1); }
     )");

     CHECK(HasTypeErrorContaining(fixture.diagnostics, "ambiguous"));
     const auto* procedure = FindProcedure(nodes, "call");
     REQUIRE(procedure != nullptr);
     CHECK(FindCall(*procedure) == nullptr);
}

TEST_CASE("IR - A braced call argument is a non-deduced context for a plain type parameter",
          "[unit][ir][overload-resolution]")
{
     Fixture fixture{};
     const auto nodes = ParseTemplateSource(fixture, R"(
          template<class T> void consume(T value) {}
          void call() { consume({1, 2}); }
     )");

     CHECK(HasTypeErrorContaining(fixture.diagnostics, "No matching overload for call to 'consume'"));
     const auto* procedure = FindProcedure(nodes, "call");
     REQUIRE(procedure != nullptr);
     CHECK(FindCall(*procedure) == nullptr);
}

TEST_CASE("IR - List initialisation deduces a constructor template", "[unit][ir][overload-resolution]")
{
     Fixture fixture{};
     ecpps::abi::ABI::Current().SetPointerSize(sizeof(std::uintptr_t));
     const auto nodes = ParseTemplateSource(fixture, R"(
          struct X { template<typename T> X(T) {} };
          int main() { X x = {1}; return 0; }
     )");

     REQUIRE(fixture.diagnostics.diagnosticsList.empty());
     const auto* main = FindProcedure(nodes, "main");
     REQUIRE(main != nullptr);
     const auto* call = FindCall(*main);
     REQUIRE(call != nullptr);
     CHECK(call->Function().Name() == "X");
     CHECK(call->Function().templateId != ecpps::typeSystem::InvalidTemplateId);
     CHECK(call->Arguments().size() == 2);
     const auto* constructor = FindProcedure(nodes, "X");
     REQUIRE(constructor != nullptr);
     CHECK_FALSE(constructor->Body().empty());
}

TEST_CASE("IR - Function template parameter packs deduce and expand", "[unit][ir][overload-resolution]")
{
     Fixture fixture{};
     const auto nodes = ParseTemplateSource(fixture, R"(
          template <typename... Ts> void collect(Ts... values) {}
          void call_sequence() { collect(1, true, 3); }
          void call_empty() { collect(); }
     )");

     REQUIRE(fixture.diagnostics.diagnosticsList.empty());
     const auto* sequenceProcedure = FindProcedure(nodes, "call_sequence");
     const auto* emptyProcedure = FindProcedure(nodes, "call_empty");
     REQUIRE(sequenceProcedure != nullptr);
     REQUIRE(emptyProcedure != nullptr);
     const auto* sequenceCall = FindCall(*sequenceProcedure);
     const auto* emptyCall = FindCall(*emptyProcedure);
     REQUIRE(sequenceCall != nullptr);
     REQUIRE(emptyCall != nullptr);
     REQUIRE(sequenceCall->Function().parameters.size() == 3);
     CHECK(sequenceCall->Function().parameters[0].type->RawName() == "int");
     CHECK(sequenceCall->Function().parameters[1].type->RawName() == "bool");
     CHECK(sequenceCall->Function().parameters[2].type->RawName() == "int");
     CHECK(emptyCall->Function().parameters.empty());
     REQUIRE(fixture.context.templateTable->specialisations.size() == 2);
     CHECK(std::ranges::count_if(fixture.context.templateTable->specialisations,
                                 [](const auto& specialisation)
                                 {
                                      return specialisation.arguments.size() == 1 &&
                                             specialisation.arguments.front().isPack &&
                                             specialisation.arguments.front().pack.size() == 3;
                                 }) == 1);
     CHECK(std::ranges::count_if(fixture.context.templateTable->specialisations,
                                 [](const auto& specialisation)
                                 {
                                      return specialisation.arguments.size() == 1 &&
                                             specialisation.arguments.front().isPack &&
                                             specialisation.arguments.front().pack.empty();
                                 }) == 1);
}

TEST_CASE("IR - A function template parameter pack used only outside the parameter list is not deduced",
          "[unit][ir][overload-resolution]")
{
     Fixture fixture{};
     const auto nodes = ParseTemplateSource(fixture, R"(
          template <typename... Ts> void unused() {}
          void call() { unused(); }
     )");

     CHECK(HasTypeErrorContaining(fixture.diagnostics, "No matching overload for call to 'unused'"));
     const auto* procedure = FindProcedure(nodes, "call");
     REQUIRE(procedure != nullptr);
     CHECK(FindCall(*procedure) == nullptr);
}

TEST_CASE("IR - Member function templates deduce arguments from calls", "[unit][ir][overload-resolution]")
{
     Fixture fixture{};
     ecpps::abi::ABI::Current().SetPointerSize(sizeof(std::uintptr_t));
     const auto nodes = ParseTemplateSource(fixture, R"(
          struct Cat { template<class T> T purr(T value) { return value; } };
          int call() { Cat cat; return cat.purr(7) + cat.purr(8); }
     )");

     REQUIRE(fixture.diagnostics.diagnosticsList.empty());
     const auto* procedure = FindProcedure(nodes, "call");
     REQUIRE(procedure != nullptr);
     const auto* call = FindCall(*procedure);
     REQUIRE(call != nullptr);
     CHECK(call->Function().templateId != ecpps::typeSystem::InvalidTemplateId);
     REQUIRE(call->Function().parameters.size() == 1);
     CHECK(call->Function().parameters.front().type->RawName() == "int");
     CHECK(call->Function().isMemberFunctionDefined);
     CHECK(fixture.context.templateTable->specialisations.size() == 1);
     const auto* purrDefinition = FindProcedure(nodes, "purr");
     REQUIRE(purrDefinition != nullptr);
     CHECK_FALSE(purrDefinition->Body().empty());
}

TEST_CASE("IR - Function call deduction does not deduce from a qualified type", "[unit][ir][overload-resolution]")
{
     Fixture fixture{};
     const auto nodes = ParseTemplateSource(fixture, R"(
          template<class T> struct Identity { using type = T; };
          template<class T> T select(T value, typename Identity<T>::type other) { return value; }
          int call() { return select(1, 2); }
     )");
     REQUIRE(fixture.diagnostics.diagnosticsList.empty());
     const auto* procedure = FindProcedure(nodes, "call");
     REQUIRE(procedure != nullptr);
     const auto* call = FindCall(*procedure);
     REQUIRE(call != nullptr);
     CHECK(call->Function().parameters.size() == 2);
     CHECK(call->Function().parameters.front().type->RawName() == "int");
     CHECK(call->Function().parameters.back().type->RawName() == "int");
}

TEST_CASE("IR - Constructor diagnostics include undeduced templates", "[unit][ir][overload-resolution]")
{
     Fixture fixture{};
     ecpps::abi::ABI::Current().SetPointerSize(sizeof(std::uintptr_t));
     const auto nodes = ParseTemplateSource(fixture, R"(
          struct Cat { template<class T> Cat(T value) {} };
          int main() { Cat meow; }
     )");
     REQUIRE(HasTypeErrorContaining(fixture.diagnostics, "No constructor of 'Cat' matches"));
     CHECK(std::ranges::any_of(fixture.diagnostics.diagnosticsList,
                               [](const auto& diagnostic)
                               {
                                    return ContainsMessage(*diagnostic,
                                                           "Candidate: template <typename T> Cat(T value)");
                               }));
}

TEST_CASE("IR - Diagnose the implicitly deleted default constructor of the enclosing class",
          "[unit][ir][overload-resolution]")
{
     Fixture fixture{};
     ecpps::abi::ABI::Current().SetPointerSize(sizeof(std::uintptr_t));
     [[maybe_unused]] const auto nodes = ParseTemplateSource(fixture, R"(
          struct D { D() = delete; };
          struct Meow { D d; };
          int main() { Meow m; }
     )");
     REQUIRE(fixture.diagnostics.diagnosticsList.size() == 1);
     const auto& diagnostic = *fixture.diagnostics.diagnosticsList.front();
     CHECK(diagnostic.Message() == "The selected constructor is deleted");
     REQUIRE(diagnostic.SubDiagnostics().size() == 1);
     CHECK(ContainsMessage(diagnostic, "Candidate: Meow::Meow()"));
     CHECK(ContainsMessage(diagnostic, "This candidate is deleted"));
     CHECK(ContainsMessage(diagnostic, "This candidate was implicitly declared"));
}

TEST_CASE("IR - Template instantiation binds explicit arguments", "[unit][ir][overload-resolution]")
{
     Fixture fixture{};
     const auto name = fixture.astAllocator.Intern("TemplateArgumentMatch");
     ecpps::ast::TemplateHead head;
     head.parameters.emplace_back(
          ecpps::ast::TemplateTypeParameter{.name = fixture.MakeIdentifier("T"), .defaultValue = nullptr});
     ecpps::ast::FunctionParameter parameter;
     parameter.type = fixture.MakeBasicType("T");
     parameter.name = fixture.MakeIdentifier("N");
     head.parameters.emplace_back(std::move(parameter));
     auto ast = std::make_shared<std::vector<ecpps::ast::NodePointer>>();
     ecpps::ast::NodePointer declaration;
     SECTION("Class with a dependent field")
     {
          declaration = fixture.MakeStructDefinition("TemplateArgumentMatch", {{"T", "value"}});
     }
     SECTION("Alias with a dependent target")
     {
          declaration = MakeASTNode<ecpps::ast::TypeAliasNode>(fixture.astAllocator,
                                                               fixture.MakeIdentifier("TemplateArgumentMatch"),
                                                               fixture.MakeBasicType("T"), Source);
     }
     SECTION("Variable with a dependent initialiser")
     {
          std::vector<ecpps::ast::VariableDeclarationNode::Declarator> declarators;
          declarators.emplace_back(fixture.MakeIdentifier("TemplateArgumentMatch"),
                                   ecpps::ast::InitialisationType::EqualInitialiser, fixture.MakeIdentifier("N"));
          declaration = MakeASTNode<ecpps::ast::VariableDeclarationNode>(
               fixture.astAllocator, fixture.MakeBasicType("T"), std::move(declarators),
               ecpps::ast::VariableDeclarationNode::Flags{}, std::nullopt, Source); // NOLINT
     }
     ast->push_back(
          MakeASTNode<ecpps::ast::TemplateNode>(fixture.astAllocator, std::move(head), std::move(declaration), Source));
     fixture.context.astOwner = ast;
     const auto nodes = fixture.Parse(*ast);
     std::vector<ecpps::ast::NodePointer> matched;
     matched.push_back(fixture.MakeBasicType("int"));
     matched.push_back(fixture.MakeIntegerLiteral(1));
     std::vector<ecpps::ast::NodePointer> wrongForm;
     wrongForm.push_back(fixture.MakeIntegerLiteral(1));
     wrongForm.push_back(fixture.MakeBasicType("int"));

     const auto instantiate = [&](std::vector<ecpps::ast::NodePointer> arguments)
     {
          return fixture.context.FindAndInstantiate(
               ecpps::ast::SimpleTemplateIdNode{name, std::move(arguments), Source});
     };
     const auto result = instantiate(std::move(matched));
     const auto diagnosticsAfterMatch = fixture.diagnostics.diagnosticsList.size();
     const auto formMismatch = instantiate(std::move(wrongForm));
     const auto countMismatch = instantiate({});
     for (const auto& info : ecpps::ir::GetTypeContext().Templates())
          if (info.syntax.get() == ast->front().get()) ecpps::ir::GetTypeContext().Template(info.id).syntax.reset();

     CHECK_FALSE(std::holds_alternative<std::monostate>(result));
     CHECK(std::holds_alternative<std::monostate>(formMismatch));
     CHECK(std::holds_alternative<std::monostate>(countMismatch));
     CHECK(diagnosticsAfterMatch == 0);
     REQUIRE(fixture.diagnostics.diagnosticsList.size() == 2);
     for (const auto& diagnostic : fixture.diagnostics.diagnosticsList)
          CHECK(ContainsMessage(*diagnostic, "Template arguments do not match"));
}

TEST_CASE("IR - Unknown function suggestions rank argument matches", "[unit][ir][overload-resolution]")
{
     Fixture fixture{};
     std::vector<ecpps::ast::NodePointer> ast{};
     ast.push_back(MakeFunctionDeclaration(fixture, "fob", {"int", "int"}));
     ast.push_back(MakeFunctionDeclaration(fixture, "fool", {"int"}));
     auto callProgram = MakeCallProgram(fixture, "fop", 1);
     ast.insert(ast.end(), std::make_move_iterator(callProgram.begin()), std::make_move_iterator(callProgram.end()));

     [[maybe_unused]] const auto nodes = fixture.Parse(ast);
     REQUIRE((fixture.diagnostics.diagnosticsList.size() == 2));
     CHECK((fixture.diagnostics.diagnosticsList.back()->Name() == "warning"));
     const auto& diagnostic = *fixture.diagnostics.diagnosticsList.front();
     CHECK((diagnostic.Name() == "unresolved-symbol-error"));
     CHECK(ContainsMessage(diagnostic, "Did you mean:"));
     CHECK(ContainsMessage(diagnostic, "* fool [distance=2; accepts these arguments]"));
     CHECK(ContainsMessage(diagnostic, "fob [distance=1; no overload accepts these arguments]"));
     REQUIRE((diagnostic.SubDiagnostics().front()->SubDiagnostics().size() == 2));
     CHECK((diagnostic.SubDiagnostics().front()->SubDiagnostics().front()->Message().contains("fool")));
}

TEST_CASE("IR - No-match calls also suggest similar viable functions", "[unit][ir][overload-resolution]")
{
     Fixture fixture{};
     std::vector<ecpps::ast::NodePointer> ast{};
     ast.push_back(MakeFunctionDeclaration(fixture, "pick", {}));
     ast.push_back(MakeFunctionDeclaration(fixture, "pack", {"int"}));
     auto callProgram = MakeCallProgram(fixture, "pick", 1);
     ast.insert(ast.end(), std::make_move_iterator(callProgram.begin()), std::make_move_iterator(callProgram.end()));

     [[maybe_unused]] const auto nodes = fixture.Parse(ast);
     REQUIRE((fixture.diagnostics.diagnosticsList.size() == 2));
     CHECK((fixture.diagnostics.diagnosticsList.back()->Name() == "warning"));
     const auto& diagnostic = *fixture.diagnostics.diagnosticsList.front();
     CHECK((diagnostic.Name() == "type-error"));
     CHECK(ContainsMessage(diagnostic, "No matching overload for call to 'pick'"));
     CHECK(ContainsMessage(diagnostic, "* pack [distance=1; accepts these arguments]"));
}

TEST_CASE("IR - Constructor overload diagnostic templates are shared", "[unit][ir][overload-resolution]")
{
     using namespace ecpps::ir::overloadDiagnostics;
     Candidate candidate{.signature = "Widget::Widget(int)", .source = Source};
     auto noMatch = NoMatchingConstructor("Widget", Source, {candidate});
     auto ambiguous = AmbiguousConstructor("Widget", Source, {candidate});
     auto inaccessible = SelectedConstructorFailure("Selected constructor is not accessible", Source, candidate);

     CHECK((noMatch->Message() == "No constructor of 'Widget' matches these arguments"));
     CHECK((ambiguous->Message() == "Constructor call for 'Widget' is ambiguous"));
     CHECK(ContainsMessage(*noMatch, "Candidate: Widget::Widget(int)"));
     CHECK(ContainsMessage(*ambiguous, "Candidate: Widget::Widget(int)"));
     CHECK(ContainsMessage(*inaccessible, "Candidate: Widget::Widget(int)"));
}

TEST_CASE("IR - Member overload diagnostics retain candidate detail trees", "[unit][ir][overload-resolution]")
{
     using namespace ecpps::ir::overloadDiagnostics;
     Candidate candidate{
          .signature = "Widget::pick(int)",
          .source = Source,
          .details = {CandidateDetail{.message = "Expected 1 argument, got 2", .source = Source}},
          .access = "private",
          .isDeleted = true,
     };
     SimilarName suggestion{
          .name = "picks",
          .source = Source,
          .distance = 1,
          .argumentFailureCount = 0,
          .acceptsArguments = true,
          .candidates = {candidate},
     };
     auto diagnostic = NoMatchingOverload("Widget::pick", Source, {candidate}, {suggestion}, SimilarNamesKind::Members);
     auto selected = SelectedOverloadFailure(candidate.signature, Source, true, true, candidate);

     CHECK((diagnostic->Message() == "No matching overload for call to 'Widget::pick'"));
     REQUIRE((diagnostic->SubDiagnostics().size() == 2));
     CHECK(ContainsMessage(*diagnostic, "Candidate: Widget::pick(int)"));
     CHECK(ContainsMessage(*diagnostic, "Similar members"));
     CHECK(ContainsMessage(*diagnostic, "* Similar member 'picks'"));
     CHECK((selected->Message() == "Selected overload 'Widget::pick(int)' is inaccessible and deleted"));
}

TEST_CASE("IR - Declared specialisations have separate canonical identities", "[unit][ir][templates][specialisations]")
{
     Fixture fixture{};
     const auto& table = *fixture.context.templateTable;
     SECTION("Aliases, forward declarations, definitions and renamed partial parameters")
     {
          const auto nodes = ParseTemplateSource(fixture, R"(
               using I = int;
               template<class T> struct A {};
               template<> struct A<I>;
               template<> struct A<int> {};
               template<> struct A<int>;
               template<class T> struct A<T*>;
               template<class U> struct A<U*> {};
               template<class T> int value = 0;
               template<> int value<int> = 1;
               template<class T> int value<T*> = 2;
          )");
          for (const auto& error : fixture.diagnostics.diagnosticsList) UNSCOPED_INFO(error->Message());
          REQUIRE(fixture.diagnostics.diagnosticsList.empty());
          CHECK(table.definitionScopes.size() == 2);
          CHECK(table.specialisations.empty());
          REQUIRE(table.declaredSpecialisations.size() == 4);
          CHECK(table.declaredSpecialisations[0].primary == table.declaredSpecialisations[1].primary);
          CHECK(table.declaredSpecialisations[0].definition);
          CHECK(table.declaredSpecialisations[1].definition);
          CHECK(table.declaredSpecialisations[1].arguments.front().kind ==
                ecpps::ir::TemplateSideTable::Pattern::Kind::Pointer);
     }
     SECTION("Qualified primaries and integral values")
     {
          const auto nodes = ParseTemplateSource(fixture, R"(
               namespace ns { template<int N> struct A {}; }
               template<int N> struct A {};
               template<> struct ns::A<1>;
               template<> struct ns::A<1> {};
               template<> struct A<1> {};
               template<> struct A<2> {};
          )");
          REQUIRE(fixture.diagnostics.diagnosticsList.empty());
          REQUIRE(table.declaredSpecialisations.size() == 3);
          CHECK(table.declaredSpecialisations[0].primary != table.declaredSpecialisations[1].primary);
          CHECK(table.declaredSpecialisations[1].arguments != table.declaredSpecialisations[2].arguments);
     }
     SECTION("Function ordering, deduced return type and explicit argument prefix")
     {
          const auto nodes = ParseTemplateSource(fixture, R"(
               template<class T> int f(T x);
               template<class T> int f(T* x);
               template<> int f(int* x);
               template<> int f<int>(int* x) { return 1; }
               template<class T, class U> T convert(U x);
               template<> int convert<int>(long x);
               template<> int convert(long x);
          )");
          for (const auto& error : fixture.diagnostics.diagnosticsList) UNSCOPED_INFO(error->Message());
          REQUIRE(fixture.diagnostics.diagnosticsList.empty());
          REQUIRE(table.declaredSpecialisations.size() == 2);
          const auto& selected = table.declaredSpecialisations.front();
          REQUIRE(selected.definition);
          REQUIRE(selected.arguments.size() == 1);
          REQUIRE(selected.arguments.front().type);
          CHECK(selected.arguments.front().type->RawName() == "int");
          CHECK(table.declaredSpecialisations.back().arguments.size() == 2);
          CHECK(table.specialisations.empty());
     }
     SECTION("Repeated primary declarations, cv ordering and nested patterns")
     {
          const auto nodes = ParseTemplateSource(fixture, R"(
               template<class T> struct A;
               template<class T> struct A {};
               template<> struct A<int> {};
               template<class T> struct A<A<T*>> {};
               template<class T> void pick(T* x);
               template<class U> void pick(U* x) {}
               template<class T> void pick(const T* x);
               template<> void pick(const int* x) {}
          )");
          for (const auto& error : fixture.diagnostics.diagnosticsList) UNSCOPED_INFO(error->Message());
          REQUIRE(fixture.diagnostics.diagnosticsList.empty());
          REQUIRE(table.declaredSpecialisations.size() == 3);
          CHECK_FALSE(table.declaredSpecialisations.back().arguments.front().isConst);
     }
     SECTION("In-class specialisations and nested class template owners")
     {
          const auto nodes = ParseTemplateSource(fixture, R"(
               struct C {
                    template<class T> struct V {};
                    template<class T> struct V<T*> {};
                    template<class U> void f(U x);
                    template<> void f<int>(int x);
               };
               template<class T> struct A {
                    template<class U> struct B { void run(T x, U y); };
               };
               template<> template<> void A<int>::B<long>::run(int x, long y) {}
          )");
          for (const auto& error : fixture.diagnostics.diagnosticsList) UNSCOPED_INFO(error->Message());
          REQUIRE(fixture.diagnostics.diagnosticsList.empty());
          CHECK(table.declaredSpecialisations.size() == 3);
     }
     SECTION("A concrete enclosing class can specialise a member that remains a template")
     {
          const auto nodes = ParseTemplateSource(fixture, R"(
               template<class T> struct A { template<class U> struct Inner {}; template<class U> void f(U x); };
               template<> template<class X> struct A<int>::Inner {};
               template<> template<class X> void A<int>::f(X x) {}
          )");
          for (const auto& error : fixture.diagnostics.diagnosticsList) UNSCOPED_INFO(error->Message());
          REQUIRE(fixture.diagnostics.diagnosticsList.empty());
          CHECK(table.declaredSpecialisations.size() == 2);
     }
     SECTION("Declaration deduction adjusts a forwarding reference")
     {
          const auto nodes =
               ParseTemplateSource(fixture, "template<class T> void f(T&& x); template<> void f(int& x);");
          REQUIRE(fixture.diagnostics.diagnosticsList.empty());
          REQUIRE(table.declaredSpecialisations.size() == 1);
          CHECK(table.declaredSpecialisations.front().arguments.front().kind ==
                ecpps::ir::TemplateSideTable::Pattern::Kind::LValue);
     }
     SECTION("Declaration-only overload probes do not count as instantiation")
     {
          const auto nodes = ParseTemplateSource(fixture, R"(
               template<class T> int f(T x) { return 1; }
               int f(int x) { return 0; }
               int call() { return f(1); }
               template<> int f<int>(int x);
          )");
          for (const auto& error : fixture.diagnostics.diagnosticsList) UNSCOPED_INFO(error->Message());
          REQUIRE(fixture.diagnostics.diagnosticsList.empty());
          CHECK(table.declaredSpecialisations.size() == 1);
     }
     SECTION("Member templates, nested heads and ordinary members of concrete owners")
     {
          const auto nodes = ParseTemplateSource(fixture, R"(
               template<class T> struct A {
                    void run(T x) const;
                    static int value;
                    template<class U> void get(U x);
                    template<class U> struct Inner {};
               };
               template<> void A<int>::run(int x) const {}
               template<> int A<int>::value;
               template<> int A<int>::value = 1;
               template<> template<> void A<int>::get<long>(long x) {}
               template<> template<class U> struct A<int>::Inner<U*> {};
          )");
          for (const auto& error : fixture.diagnostics.diagnosticsList) UNSCOPED_INFO(error->Message());
          REQUIRE(fixture.diagnostics.diagnosticsList.empty());
          REQUIRE(table.declaredSpecialisations.size() == 4);
          CHECK(table.declaredSpecialisations[1].definition);
          CHECK(table.specialisations.size() == 1);
     }
}

TEST_CASE("IR - Explicit class specialisation supplies members at use", "[unit][ir][templates][specialisations]")
{
     Fixture fixture{};
     const auto nodes = ParseTemplateSource(fixture, R"(
          template <class T> struct A {};
          template <> struct A<int> { int meow = 42; };

          int main()
          {
               A<int> a;
               return a.meow;
          }
     )");
     for (const auto& error : fixture.diagnostics.diagnosticsList) UNSCOPED_INFO(error->Message());
     REQUIRE(fixture.diagnostics.diagnosticsList.empty());

     const auto* main = FindProcedure(nodes, "main");
     REQUIRE(main != nullptr);
     const auto* returnNode = FindNode<ecpps::ir::SSAReturnNode>(main->Body());
     REQUIRE(returnNode != nullptr);
     const auto* fieldLoad = FindNode<ecpps::ir::SSADerefNode>(main->Body());
     REQUIRE(fieldLoad != nullptr);
     CHECK(returnNode->Operand() == &fieldLoad->Result());
     CHECK(std::ranges::any_of(main->Body(),
                               [](const auto& node)
                               {
                                    const auto* immediate = dynamic_cast<const ecpps::ir::SSAImmNode*>(node.get());
                                    return immediate != nullptr && immediate->Value() == 42;
                               }));
}

TEST_CASE("IR - Partial class specialisation supplies members at use", "[unit][ir][templates][specialisations]")
{
     Fixture fixture{};
     const auto nodes = ParseTemplateSource(fixture, R"(
          template <typename T> struct A {};
          template <typename T> struct A<T&> { int meow = 42; };

          int main()
          {
               A<int&> a{};
               return a.meow;
          }
     )");
     for (const auto& error : fixture.diagnostics.diagnosticsList) UNSCOPED_INFO(error->Message());
     REQUIRE(fixture.diagnostics.diagnosticsList.empty());

     const auto* main = FindProcedure(nodes, "main");
     REQUIRE(main != nullptr);
     const auto* returnNode = FindNode<ecpps::ir::SSAReturnNode>(main->Body());
     REQUIRE(returnNode != nullptr);
     const auto* fieldLoad = FindNode<ecpps::ir::SSADerefNode>(main->Body());
     REQUIRE(fieldLoad != nullptr);
     CHECK(returnNode->Operand() == &fieldLoad->Result());
     CHECK(std::ranges::any_of(main->Body(),
                               [](const auto& node)
                               {
                                    const auto* immediate = dynamic_cast<const ecpps::ir::SSAImmNode*>(node.get());
                                    return immediate != nullptr && immediate->Value() == 42;
                               }));
}

TEST_CASE("IR - Function return types are checked after alias resolution", "[unit][ir][functions]")
{
     Fixture fixture{};
     SECTION("An array result never reaches implicit return lowering")
     {
          const auto nodes = ParseTemplateSource(fixture, "using T = int[32]; T main() {}");
          CHECK(HasTypeErrorContaining(fixture.diagnostics, "A function cannot return an array by value"));
          CHECK(FindProcedure(nodes, "main") == nullptr);
     }
     SECTION("An array result is rejected on a declaration")
     {
          const auto nodes = ParseTemplateSource(fixture, "using T = int[32]; T make(); int main() {}");
          CHECK(HasTypeErrorContaining(fixture.diagnostics, "A function cannot return an array by value"));
          CHECK(FindProcedure(nodes, "main") != nullptr);
     }
     SECTION("References and pointers to arrays are valid results")
     {
          const auto nodes = ParseTemplateSource(fixture, R"(
               using T = int[32];
               T& test(T& a) { return a; }
               T* ptr(T* a) { return a; }
          )");
          REQUIRE(fixture.diagnostics.diagnosticsList.empty());
          CHECK(FindProcedure(nodes, "test") != nullptr);
          CHECK(FindProcedure(nodes, "ptr") != nullptr);
     }
     SECTION("Global main requires int even for a valid aggregate type")
     {
          const auto nodes = ParseTemplateSource(fixture, "struct Block { int values[32]; }; Block main() {}");
          CHECK(HasTypeErrorContaining(fixture.diagnostics, "'main' must return 'int'"));
          CHECK(FindProcedure(nodes, "main") == nullptr);
     }
     SECTION("A namespace function named main may return an aggregate")
     {
          const auto nodes = ParseTemplateSource(fixture, R"(
               namespace api {
                    struct Block { int values[32]; };
                    Block main() { Block result{}; return result; }
               }
               using Result = int;
               Result main() {}
          )");
          for (const auto& error : fixture.diagnostics.diagnosticsList) UNSCOPED_INFO(error->Message());
          REQUIRE(fixture.diagnostics.diagnosticsList.empty());
          CHECK(nodes.size() == 2);
     }
}

TEST_CASE("IR - Array partial specialisations deduce elements and bounds", "[unit][ir][templates][specialisations]")
{
     Fixture fixture{};
     const auto nodes = ParseTemplateSource(fixture, R"(
          template<class T> struct remove_extent {};
          template<class T> struct remove_extent<T[]> { using unknown = T; };
          template<class T, int N> struct remove_extent<T[N]> { using known = T; };
          template<class T> struct bound_type {};
          template<class T, T N> struct bound_type<int[N]> { using type = T; };

          int main()
          {
               using A = remove_extent<int[]>::unknown;
               using B = remove_extent<int[3]>::known;
               using C = bound_type<int[4]>::type;
               A a = 1;
               B b = 2;
               C c = 3;
               return a + b + c;
          }
     )");
     for (const auto& error : fixture.diagnostics.diagnosticsList) UNSCOPED_INFO(error->Message());
     REQUIRE(fixture.diagnostics.diagnosticsList.empty());
     REQUIRE(FindProcedure(nodes, "main") != nullptr);
}

TEST_CASE("IR - Partial class specialisation exposes its nested type alias", "[unit][ir][templates][specialisations]")
{
     Fixture fixture{};
     const auto nodes = ParseTemplateSource(fixture, R"(
          template <typename T> struct A
          {
               using type = T;
          };
          template <typename T> struct A<T&>
          {
               using type = T;
          };

          int main()
          {
               using hehe = A<int&>::type;
               hehe meow = 42;
               return meow;
          }
     )");
     for (const auto& error : fixture.diagnostics.diagnosticsList) UNSCOPED_INFO(error->Message());
     REQUIRE(fixture.diagnostics.diagnosticsList.empty());

     const auto* main = FindProcedure(nodes, "main");
     REQUIRE(main != nullptr);
     const auto* returnNode = FindNode<ecpps::ir::SSAReturnNode>(main->Body());
     REQUIRE(returnNode != nullptr);
     CHECK(returnNode->HasOperand());
}

TEST_CASE("IR - Invalid specialisations are diagnosed", "[unit][ir][templates][specialisations]")
{
     SECTION("A partial function specialisation is rejected")
     {
          Fixture fixture{};
          const auto nodes =
               ParseTemplateSource(fixture, "template<class T> void f(T x); template<class U> void f<U*>(U* x);");
          REQUIRE_FALSE(fixture.diagnostics.diagnosticsList.empty());
          CHECK(fixture.diagnostics.diagnosticsList.front()->Message().contains("cannot be partially specialised"));
     }
     const auto check = [](const std::string& source, const std::string& message)
     {
          CAPTURE(source);
          Fixture fixture{};
          const auto nodes = ParseTemplateSource(fixture, source);
          for (const auto& error : fixture.diagnostics.diagnosticsList) UNSCOPED_INFO(error->Message());
          CHECK(HasTypeErrorContaining(fixture.diagnostics, message));
     };
     check("template<class T> void f(T x) noexcept; template<> void f(int x);", "No matching primary");
     check("template<class T> struct A {}; namespace other { template<> struct ::A<int>; }", "Invalid scope");
     check("template<> struct Missing<int>;", "No matching primary");
     check("template<class T> struct A {}; template<> struct A<int,int>;", "No matching primary");
     check("template<class T> struct A {}; template<> struct A<1>;", "No matching primary");
     check("template<class T> struct A {}; namespace other { template<> struct A<int>; }", "No matching primary");
     check("template<class T> struct A {}; template<> struct A<int> {}; template<> struct A<int> {};", "Redefinition");
     check("template<class T> struct A {}; template<class X> struct A<X*> {}; template<class Y> struct A<Y*> {};",
           "Redefinition");
     check("template<class T> struct A {}; template<class U> struct A<U> {};", "more specialised");
     check("template<class T> struct A {}; template<class U> struct A<int> {};", "Non-deducible");
     check("template<class T> int f(T x); template<> void f(int x);", "No matching primary");
     check("template<class T> int f(T x); template<> int f(int x = 1);", "Default function argument");
     check("template<class T> int f(T x); template<> static int f(int x);", "storage class");
     check("template<class T> void f(T* a, int* b); template<class U> void f(int* a, U* b); template<> void f(int* a, "
           "int* b);",
           "Ambiguous");
     check("template<class T> struct A { T x; }; void use() { A<int> a; } template<> struct A<int>;",
           "after instantiation");
}

TEST_CASE("IR - Default member initialisers find later member functions", "[unit][ir][classes][templates]")
{
     Fixture fixture{};
     const auto nodes = ParseTemplateSource(fixture, R"(
          template<class T> struct Complete
          {
               T first = Later();
               T read() { return Later(); }
               T readLater() { return _later; }
               static T Later() { return 'c'; }
               T _later = 'd';
          };

          int main()
          {
               Complete<char> value;
               if (value.first != 'c') return 1;
               if (value.read() != 'c') return 2;
               if (value.readLater() != 'd') return 3;
               return 0;
          }
     )");
     for (const auto& error : fixture.diagnostics.diagnosticsList) UNSCOPED_INFO(error->Message());
     REQUIRE(fixture.diagnostics.diagnosticsList.empty());
     REQUIRE(FindProcedure(nodes, "main") != nullptr);
}
