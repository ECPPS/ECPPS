#define CATCH_CONFIG_MAIN
#include <Execution/OverloadDiagnostics.h>
#include <IRTestHelpers.h>
#include <Parsing/Preprocessor.h>
#include <catch_amalgamated.hpp>
#include <algorithm>
#include <array>
#include <cctype>
#include <format>
#include <iterator>
#include <string_view>
#include <vector>
#include <Execution/IR.Internal.h>

using namespace irTestHelpers;

namespace
{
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

TEST_CASE("IR - Unsupported named casts are diagnosed", "[unit][ir][cast]")
{
     Fixture fixture{};
     const auto* const name = GENERATE("static_cast", "dynamic_cast", "const_cast", "reinterpret_cast");
     const auto nodes = ParseTemplateSource(fixture, std::format("void test() {{ {}<void>(1); }}", name));
     CHECK(HasTypeErrorContaining(fixture.diagnostics, std::format("{} from 'int' to 'void' is not supported", name)));
}

TEST_CASE("IR - Runtime static_cast to bool materialises a value", "[unit][ir][cast]")
{
     Fixture fixture{};
     const auto nodes =
          ParseTemplateSource(fixture, "int cast(int value) { return static_cast<int>(static_cast<bool>(value)); }");
     REQUIRE(fixture.diagnostics.diagnosticsList.empty());
     const auto* procedure = FindProcedure(nodes, "cast");
     REQUIRE(procedure != nullptr);
     const auto& body = procedure->Body();
     const auto branch = std::ranges::find_if(body,
                                              [](const auto& node)
                                              {
                                                   return node->Kind() == ecpps::ir::NodeKind::Branch;
                                              });
     REQUIRE(branch != body.end());
     REQUIRE(branch != body.begin());
     CHECK((*std::prev(branch))->Kind() == ecpps::ir::NodeKind::Compare);
     CHECK(std::ranges::any_of(std::ranges::subrange(branch, body.end()),
                               [](const auto& node)
                               {
                                    return node->Kind() == ecpps::ir::NodeKind::Load;
                               }));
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

TEST_CASE("IR - Equally specialized function templates remain ambiguous", "[unit][ir][overload-resolution]")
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
