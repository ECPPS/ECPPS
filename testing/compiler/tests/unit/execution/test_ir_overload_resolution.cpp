#define CATCH_CONFIG_MAIN
#include <Execution/OverloadDiagnostics.h>
#include <IRTestHelpers.h>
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

TEST_CASE("IR - Class template lookup matches argument count and form", "[unit][ir][overload-resolution]")
{
     Fixture fixture{};
     auto& types = ecpps::ir::GetTypeContext();
     const auto name = fixture.astAllocator.Intern("TemplateArgumentMatch");
     ecpps::typeSystem::TemplateInfo info;
     info.parameters.emplace_back(ecpps::typeSystem::TemplateTypeParameter{});
     info.parameters.emplace_back(ecpps::typeSystem::TemplateNonTypeParameter{});
     info.syntax = std::make_shared<ecpps::ast::TemplateNode>(ecpps::ast::TemplateHead{},
                                                              fixture.MakeClassType("TemplateArgumentMatch"), Source);
     const auto id = types.DeclareTemplate(std::move(info));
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
     types.Template(id).syntax.reset();

     CHECK(std::holds_alternative<std::monostate>(result));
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
