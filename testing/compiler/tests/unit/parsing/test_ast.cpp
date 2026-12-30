// NOLINTBEGIN
#include "Parsing/Tokeniser.h"
#define CATCH_CONFIG_MAIN
#include <Parsing/AST.h>
#include <Parsing/ASTs/General.h>
#include <Parsing/ASTs/Type.h>
#include <Parsing/Preprocessor.h>
#include <catch_amalgamated.hpp>
#include <algorithm>

namespace
{
     const ecpps::Location Source{0, 0, 0};

     ecpps::StringPool& TestStringPool(void)
     {
          static ecpps::StringPool pool{64uz * 1024};
          return pool;
     }

     class Fixture
     {
     public:
          ecpps::Diagnostics diagnostics{};
          ecpps::ast::ASTContext allocator{64uz * 1024};

          std::vector<ecpps::ast::NodePointer> Parse(std::vector<ecpps::Token> tokens)
          {
               return ecpps::ast::AST{std::move(tokens), this->diagnostics}.Parse(this->allocator);
          }
     };

     ecpps::Token Keyword(const std::string& value, const ecpps::Location location = Source)
     {
          return ecpps::Token{ecpps::TokenType::Keyword, TestStringPool().Intern(value), location};
     }

     ecpps::Token Identifier(const std::string& value)
     {
          return ecpps::Token{ecpps::TokenType::Identifier, TestStringPool().Intern(value), Source};
     }

     ecpps::Token Operator(const std::string& value)
     {
          return ecpps::Token{ecpps::TokenType::Operator, TestStringPool().Intern(value), Source};
     }

     ecpps::Token Punctuation(const ecpps::TokenType type)
     {
          return ecpps::Token{type, std::monostate{}, Source};
     }

     ecpps::Token Integer(const unsigned long long value)
     {
          return ecpps::Token{ecpps::TokenType::Literal, ecpps::IntegerLiteral{value}, Source};
     }

     std::vector<ecpps::Token> ZeroArgumentFunction(const std::string& name, std::vector<ecpps::Token> expression)
     {
          std::vector<ecpps::Token> tokens{Keyword("int"),
                                           Identifier(name),
                                           Punctuation(ecpps::TokenType::LeftParenthesis),
                                           Punctuation(ecpps::TokenType::RightParenthesis),
                                           Punctuation(ecpps::TokenType::LeftBrace),
                                           Keyword("return")};
          tokens.insert(tokens.end(), std::make_move_iterator(expression.begin()),
                        std::make_move_iterator(expression.end()));
          tokens.push_back(Punctuation(ecpps::TokenType::SemiColon));
          tokens.push_back(Punctuation(ecpps::TokenType::RightBrace));
          return tokens;
     }

     std::vector<ecpps::Token> SubscriptFunction(std::vector<ecpps::Token> arguments)
     {
          std::vector<ecpps::Token> tokens{Keyword("int"),
                                           Identifier("subscript"),
                                           Punctuation(ecpps::TokenType::LeftParenthesis),
                                           Punctuation(ecpps::TokenType::RightParenthesis),
                                           Punctuation(ecpps::TokenType::LeftBrace),
                                           Keyword("return"),
                                           Identifier("object"),
                                           Punctuation(ecpps::TokenType::LeftBracket)};
          tokens.insert(tokens.end(), std::make_move_iterator(arguments.begin()),
                        std::make_move_iterator(arguments.end()));
          tokens.insert(tokens.end(),
                        {Punctuation(ecpps::TokenType::RightBracket), Punctuation(ecpps::TokenType::SemiColon),
                         Punctuation(ecpps::TokenType::RightBrace)});
          return tokens;
     }

     const ecpps::ast::FunctionDefinitionNode* GetFunction(const std::vector<ecpps::ast::NodePointer>& nodes)
     {
          if (nodes.size() != 1) return nullptr;
          return dynamic_cast<const ecpps::ast::FunctionDefinitionNode*>(nodes.front().get());
     }

     const ecpps::ast::ReturnNode* GetReturn(const ecpps::ast::FunctionDefinitionNode& function)
     {
          if (function.Body().Size() != 1) return nullptr;
          return dynamic_cast<const ecpps::ast::ReturnNode*>(function.Body().Front().get());
     }
} // namespace

TEST_CASE("AST - Function definition preserves its signature and return expression", "[unit][parsing][ast]")
{
     Fixture fixture{};
     std::vector<ecpps::Token> tokens{Keyword("int"),
                                      Identifier("add"),
                                      Punctuation(ecpps::TokenType::LeftParenthesis),
                                      Keyword("int"),
                                      Identifier("lhs"),
                                      Operator(","),
                                      Keyword("int"),
                                      Identifier("rhs"),
                                      Punctuation(ecpps::TokenType::RightParenthesis),
                                      Punctuation(ecpps::TokenType::LeftBrace),
                                      Keyword("return"),
                                      Identifier("lhs"),
                                      Operator("+"),
                                      Identifier("rhs"),
                                      Punctuation(ecpps::TokenType::SemiColon),
                                      Punctuation(ecpps::TokenType::RightBrace)};

     auto nodes = fixture.Parse(std::move(tokens));
     const auto* function = GetFunction(nodes);
     REQUIRE((function != nullptr));
     if (function == nullptr) return;
     const auto* functionName = dynamic_cast<const ecpps::ast::IdentifierNode*>(function->Signature().name.get());
     REQUIRE((functionName != nullptr));
     if (functionName == nullptr) return;
     REQUIRE((functionName->Value() == "add"));
     REQUIRE((function->Signature().parameters.parameters.size() == 2));
     if (function->Signature().parameters.parameters.size() != 2) return;

     const auto* firstParameter =
          dynamic_cast<const ecpps::ast::IdentifierNode*>(function->Signature().parameters.parameters[0].name.get());
     const auto* secondParameter =
          dynamic_cast<const ecpps::ast::IdentifierNode*>(function->Signature().parameters.parameters[1].name.get());
     REQUIRE((firstParameter != nullptr));
     REQUIRE((secondParameter != nullptr));
     if (firstParameter == nullptr || secondParameter == nullptr) return;
     REQUIRE((firstParameter->Value() == "lhs"));
     REQUIRE((secondParameter->Value() == "rhs"));

     const auto* returnNode = GetReturn(*function);
     REQUIRE((returnNode != nullptr));
     if (returnNode == nullptr) return;
     const auto* addition = dynamic_cast<const ecpps::ast::BinaryOperatorNode*>(returnNode->Value().get());
     REQUIRE((addition != nullptr));
     if (addition == nullptr) return;
     REQUIRE((addition->Value() == ecpps::ast::Operator::Plus));
     const auto* lhs = dynamic_cast<const ecpps::ast::IdentifierNode*>(addition->Left().get());
     const auto* rhs = dynamic_cast<const ecpps::ast::IdentifierNode*>(addition->Right().get());
     REQUIRE((lhs != nullptr));
     REQUIRE((rhs != nullptr));
     if (lhs == nullptr || rhs == nullptr) return;
     REQUIRE((lhs->Value() == "lhs"));
     REQUIRE((rhs->Value() == "rhs"));
     REQUIRE(fixture.diagnostics.diagnosticsList.empty());
}

TEST_CASE("AST - static_assert-declaration parses condition and optional message", "[unit][parsing][ast]")
{
     SECTION("condition only")
     {
          Fixture fixture{};
          auto nodes = fixture.Parse({Keyword("static_assert"), Punctuation(ecpps::TokenType::LeftParenthesis),
                                      Integer(1), Punctuation(ecpps::TokenType::RightParenthesis),
                                      Punctuation(ecpps::TokenType::SemiColon)});

          REQUIRE(nodes.size() == 1);
          const auto* declaration = dynamic_cast<const ecpps::ast::StaticAssertNode*>(nodes.front().get());
          REQUIRE(declaration != nullptr);
          CHECK(declaration->Condition() != nullptr);
          CHECK(declaration->Message() == nullptr);
          CHECK(fixture.diagnostics.diagnosticsList.empty());
     }

     SECTION("condition and message")
     {
          Fixture fixture{};
          auto nodes = fixture.Parse(
               {Keyword("static_assert"), Punctuation(ecpps::TokenType::LeftParenthesis), Integer(1), Operator(","),
                ecpps::Token{ecpps::TokenType::Literal, ecpps::StringLiteral{TestStringPool().Intern("message")},
                             Source},
                Punctuation(ecpps::TokenType::RightParenthesis), Punctuation(ecpps::TokenType::SemiColon)});

          REQUIRE(nodes.size() == 1);
          const auto* declaration = dynamic_cast<const ecpps::ast::StaticAssertNode*>(nodes.front().get());
          REQUIRE(declaration != nullptr);
          CHECK(declaration->Condition() != nullptr);
          CHECK(declaration->Message() != nullptr);
          CHECK(fixture.diagnostics.diagnosticsList.empty());
     }
}

TEST_CASE("AST - Delete expressions parses expressions", "[unit][parsing][ast]")
{
     Fixture fixture{};
     std::vector<ecpps::Token> expression{Keyword("delete"), Identifier("x")};
     const auto nodes = fixture.Parse(ZeroArgumentFunction("deallocate", std::move(expression)));
     REQUIRE(fixture.diagnostics.diagnosticsList.empty());
     const auto* function = GetFunction(nodes);
     REQUIRE(function != nullptr);
     const auto* result = GetReturn(*function);
     REQUIRE(result != nullptr);
     const auto* deallocation = dynamic_cast<const ecpps::ast::DeleteExpressionNode*>(result->Value().get());
     REQUIRE(deallocation != nullptr);
     REQUIRE(deallocation->Operand() != nullptr);
     CHECK(deallocation->Type() == ecpps::ast::DeleteExpressionNode::DeleteType::Single);
     CHECK(deallocation->Operand()->ToString(0) == "x");
}

TEST_CASE("AST - Delete[] expressions parses expressions", "[unit][parsing][ast]")
{
     Fixture fixture{};
     std::vector<ecpps::Token> expression{Keyword("delete"), Punctuation(ecpps::TokenType::LeftBracket),
                                          Punctuation(ecpps::TokenType::RightBracket), Identifier("x")};
     const auto nodes = fixture.Parse(ZeroArgumentFunction("deallocate", std::move(expression)));
     REQUIRE(fixture.diagnostics.diagnosticsList.empty());
     const auto* function = GetFunction(nodes);
     REQUIRE(function != nullptr);
     const auto* result = GetReturn(*function);
     REQUIRE(result != nullptr);
     const auto* deallocation = dynamic_cast<const ecpps::ast::DeleteExpressionNode*>(result->Value().get());
     REQUIRE(deallocation != nullptr);
     REQUIRE(deallocation->Operand() != nullptr);
     CHECK(deallocation->Type() == ecpps::ast::DeleteExpressionNode::DeleteType::Array);
     CHECK(deallocation->Operand()->ToString(0) == "x");
}

TEST_CASE("AST - New expressions preserve the allocated type and initialiser", "[unit][parsing][ast]")
{
     Fixture fixture{};
     using enum ecpps::ast::InitialisationType;
     const auto form = GENERATE(Default, ParenthesisedExpressionList, BracedInitialiser);
     std::vector<ecpps::Token> expression{Keyword("new"), Keyword("int")};
     if (form != Default)
     {
          expression.push_back(Punctuation(form == ParenthesisedExpressionList ? ecpps::TokenType::LeftParenthesis
                                                                               : ecpps::TokenType::LeftBrace));
          expression.push_back(Integer(42));
          expression.push_back(Punctuation(form == ParenthesisedExpressionList ? ecpps::TokenType::RightParenthesis
                                                                               : ecpps::TokenType::RightBrace));
     }

     const auto nodes = fixture.Parse(ZeroArgumentFunction("allocate", std::move(expression)));
     REQUIRE(fixture.diagnostics.diagnosticsList.empty());
     const auto* function = GetFunction(nodes);
     REQUIRE(function != nullptr);
     const auto* result = GetReturn(*function);
     REQUIRE(result != nullptr);
     const auto* allocation = dynamic_cast<const ecpps::ast::NewExpressionNode*>(result->Value().get());
     REQUIRE(allocation != nullptr);
     REQUIRE(allocation->TypeId() != nullptr);
     CHECK(allocation->TypeId()->ToString(0) == "int");

     if (form == ParenthesisedExpressionList)
     {
          REQUIRE(allocation->Initialiser() != nullptr);
          CHECK(allocation->Initialiser()->ToString(0) == "42");
     }
     else if (form == BracedInitialiser)
     {
          const auto* list = dynamic_cast<const ecpps::ast::InitialiserListNode*>(allocation->Initialiser().get());
          REQUIRE(list != nullptr);
          REQUIRE(list->Initialisers().size() == 1);
          REQUIRE(list->Initialisers().front() != nullptr);
          CHECK(list->Initialisers().front()->ToString(0) == "42");
          CHECK(allocation->ToString(1) == std::string(ecpps::ast::PrettyIndent, ' ') + "new int" + list->ToString(0));
     }
     else
     {
          CHECK(allocation->Initialiser() == nullptr);
          CHECK(allocation->ToString(0) == "new int");
     }
}

TEST_CASE("AST - Malformed chained assignment reports syntax errors", "[unit][parsing][ast]")
{
     Fixture fixture{};
     std::vector<ecpps::MacroReplacement> macros;
     ecpps::Preprocessor preprocessor{fixture.allocator};
     const auto tokens = ecpps::Tokeniser::Tokenise(
          preprocessor.Parse("int main() { int i = 0; int h = 0; h = = += +i; }", macros, ""), fixture.allocator);
     const auto nodes = fixture.Parse(tokens);
     CHECK_FALSE(fixture.diagnostics.diagnosticsList.empty());
}

TEST_CASE("AST - Missing equality operand reports syntax errors", "[unit][parsing][ast]")
{
     Fixture fixture{};
     std::vector<ecpps::MacroReplacement> macros;
     ecpps::Preprocessor preprocessor{fixture.allocator};
     const auto tokens = ecpps::Tokeniser::Tokenise(
          preprocessor.Parse("int main() { char c1 = 1; char c2 = 1; c1 == = c2; }", macros, ""), fixture.allocator);
     const auto nodes = fixture.Parse(tokens);
     REQUIRE_FALSE(fixture.diagnostics.diagnosticsList.empty());
     CHECK(fixture.diagnostics.diagnosticsList.front()->Message() == "Expected a primary expression, but found '='.");
}

TEST_CASE("AST - Failed grammar productions report syntax errors", "[unit][parsing][ast]")
{
     const std::vector<std::string> sources{
          "namespace Name = ;",         "int main() { int value = 1 + ; }",
          "int main() { function(1; }", "int main() { int value = (1; }",
          "int main() { goto ; }",
     };

     for (const auto& source : sources)
     {
          Fixture fixture{};
          std::vector<ecpps::MacroReplacement> macros;
          ecpps::Preprocessor preprocessor{fixture.allocator};
          const auto tokens = ecpps::Tokeniser::Tokenise(preprocessor.Parse(source, macros, ""), fixture.allocator);
          static_cast<void>(fixture.Parse(tokens));
          INFO(source);
          CHECK_FALSE(fixture.diagnostics.diagnosticsList.empty());
     }
}

TEST_CASE("AST - Expected keyword typos include a suggestion", "[unit][parsing][ast]")
{
     Fixture fixture{};
     std::vector<ecpps::MacroReplacement> macros;
     ecpps::Preprocessor preprocessor{fixture.allocator};
     const auto tokens = ecpps::Tokeniser::Tokenise(preprocessor.Parse("int main() { do {} whlie(true); }", macros, ""),
                                                    fixture.allocator);
     static_cast<void>(fixture.Parse(tokens));
     REQUIRE_FALSE(fixture.diagnostics.diagnosticsList.empty());
     CHECK(fixture.diagnostics.diagnosticsList.front()->Message() ==
           "Expected 'while' after the do-statement body, but found 'whlie'. Did you mean 'while'?");
}

TEST_CASE("AST - Function declarator keyword typos include a suggestion", "[unit][parsing][ast]")
{
     Fixture fixture{};
     std::vector<ecpps::MacroReplacement> macros;
     ecpps::Preprocessor preprocessor{fixture.allocator};
     const auto tokens =
          ecpps::Tokeniser::Tokenise(preprocessor.Parse("int main() noexcetp", macros, ""), fixture.allocator);
     static_cast<void>(fixture.Parse(tokens));
     REQUIRE_FALSE(fixture.diagnostics.diagnosticsList.empty());
     CHECK(fixture.diagnostics.diagnosticsList.front()->Message() ==
           "Expected a valid function declaration, but found 'noexcetp'. Did you mean 'noexcept'?");
}

TEST_CASE("AST - Function declarator qualifier typos include suggestions", "[unit][parsing][ast]")
{
     const std::vector<std::pair<std::string, std::string>> misspellings{
          {"int main() cosnt", "const"},
          {"int main() volatlie", "volatile"},
     };

     for (const auto& [source, keyword] : misspellings)
     {
          Fixture fixture{};
          std::vector<ecpps::MacroReplacement> macros;
          ecpps::Preprocessor preprocessor{fixture.allocator};
          const auto tokens = ecpps::Tokeniser::Tokenise(preprocessor.Parse(source, macros, ""), fixture.allocator);
          static_cast<void>(fixture.Parse(tokens));
          REQUIRE_FALSE(fixture.diagnostics.diagnosticsList.empty());
          CHECK(fixture.diagnostics.diagnosticsList.front()->Message().find(std::string{"Did you mean '"} + keyword +
                                                                            "'") != std::string::npos);
     }
}

TEST_CASE("AST - Operator function ids map to their operators", "[unit][parsing][ast]")
{
     const std::vector<std::pair<std::string, ecpps::ast::Operator>> operators{
          {"()", ecpps::ast::Operator::Function},
          {"[]", ecpps::ast::Operator::Subscript},
          {"->", ecpps::ast::Operator::Arrow},
          {"->*", ecpps::ast::Operator::PointerToMember},
          {"~", ecpps::ast::Operator::Tilde},
          {"!", ecpps::ast::Operator::Exclamation},
          {"+", ecpps::ast::Operator::Plus},
          {"-", ecpps::ast::Operator::Minus},
          {"*", ecpps::ast::Operator::Asterisk},
          {"/", ecpps::ast::Operator::Solidus},
          {"%", ecpps::ast::Operator::Percent},
          {"^", ecpps::ast::Operator::CircumflexAccent},
          {"&", ecpps::ast::Operator::Ampersand},
          {"|", ecpps::ast::Operator::VerticalLine},
          {"=", ecpps::ast::Operator::Assignment},
          {"+=", ecpps::ast::Operator::PlusAssign},
          {"-=", ecpps::ast::Operator::MinusAssign},
          {"*=", ecpps::ast::Operator::MultiplyAssign},
          {"/=", ecpps::ast::Operator::DivideAssign},
          {"%=", ecpps::ast::Operator::ModuloAssign},
          {"^=", ecpps::ast::Operator::XorAssign},
          {"&=", ecpps::ast::Operator::AndAssign},
          {"|=", ecpps::ast::Operator::OrAssign},
          {"==", ecpps::ast::Operator::EqualsSign},
          {"!=", ecpps::ast::Operator::NotEqual},
          {"<", ecpps::ast::Operator::Less},
          {">", ecpps::ast::Operator::Greater},
          {"<=", ecpps::ast::Operator::LessEqual},
          {">=", ecpps::ast::Operator::GreaterEqual},
          {"<=>", ecpps::ast::Operator::Spaceship},
          {"&&", ecpps::ast::Operator::LogicalAnd},
          {"||", ecpps::ast::Operator::LogicalOr},
          {"<<", ecpps::ast::Operator::LeftShift},
          {">>", ecpps::ast::Operator::RightShift},
          {"<<=", ecpps::ast::Operator::LeftShiftAssign},
          {">>=", ecpps::ast::Operator::RightShiftAssign},
          {"++", ecpps::ast::Operator::Increment},
          {"--", ecpps::ast::Operator::Decrement},
          {",", ecpps::ast::Operator::Comma},
     };

     std::vector<ecpps::Token> tokens{};
     for (const auto& [spelling, unusedOperator] : operators)
     {
          static_cast<void>(unusedOperator);
          tokens.push_back(Keyword("int"));
          tokens.push_back(Keyword("operator"));
          if (spelling == "()")
          {
               tokens.push_back(Punctuation(ecpps::TokenType::LeftParenthesis));
               tokens.push_back(Punctuation(ecpps::TokenType::RightParenthesis));
          }
          else if (spelling == "[]")
          {
               tokens.push_back(Punctuation(ecpps::TokenType::LeftBracket));
               tokens.push_back(Punctuation(ecpps::TokenType::RightBracket));
          }
          else
               tokens.push_back(Operator(spelling));
          tokens.push_back(Punctuation(ecpps::TokenType::LeftParenthesis));
          tokens.push_back(Punctuation(ecpps::TokenType::RightParenthesis));
          tokens.push_back(Punctuation(ecpps::TokenType::SemiColon));
     }

     Fixture fixture{};
     auto nodes = fixture.Parse(std::move(tokens));
     REQUIRE((nodes.size() == operators.size()));
     if (nodes.size() != operators.size()) return;

     for (std::size_t index = 0; index < operators.size(); index++)
     {
          const auto* declaration = dynamic_cast<const ecpps::ast::FunctionDeclarationNode*>(nodes[index].get());
          REQUIRE((declaration != nullptr));
          if (declaration == nullptr) return;

          const auto* operatorId =
               dynamic_cast<const ecpps::ast::OperatorFunctionId*>(declaration->Signature().name.get());
          REQUIRE((operatorId != nullptr));
          if (operatorId == nullptr) return;
          REQUIRE((operatorId->GetOperator() == operators[index].second));
          REQUIRE((operatorId->ToString(0) == "operator" + operators[index].first));
     }
     REQUIRE(fixture.diagnostics.diagnosticsList.empty());
}

TEST_CASE("AST - Operator function ids are primary expressions", "[unit][parsing][ast]")
{
     Fixture fixture{};
     const bool allocation = GENERATE(false, true);
     auto nodes = fixture.Parse(
          ZeroArgumentFunction("invoke", {Keyword("operator"), allocation ? Keyword("new") : Operator("+"),
                                          Punctuation(ecpps::TokenType::LeftParenthesis), Integer(1),
                                          Punctuation(ecpps::TokenType::RightParenthesis)}));
     REQUIRE(fixture.diagnostics.diagnosticsList.empty());
     const auto* function = GetFunction(nodes);
     REQUIRE(function != nullptr);
     const auto* result = GetReturn(*function);
     REQUIRE(result != nullptr);
     const auto* call = dynamic_cast<const ecpps::ast::CallOperatorNode*>(result->Value().get());
     REQUIRE(call != nullptr);
     const auto* id = dynamic_cast<const ecpps::ast::OperatorFunctionId*>(call->Function().get());
     REQUIRE(id != nullptr);
     CHECK(id->GetOperator() == (allocation ? ecpps::ast::Operator::New : ecpps::ast::Operator::Plus));
     CHECK(!call->Arguments().Empty());
}

TEST_CASE("AST - Explicit operator calls preserve operator function ids", "[unit][parsing][ast]")
{
     Fixture fixture{};
     auto nodes = fixture.Parse(
          ZeroArgumentFunction("explicit_arrow_call", {Identifier("object"), Operator("."), Keyword("operator"),
                                                       Operator("->"), Punctuation(ecpps::TokenType::LeftParenthesis),
                                                       Punctuation(ecpps::TokenType::RightParenthesis)}));

     const auto* function = GetFunction(nodes);
     REQUIRE((function != nullptr));
     const auto* returnNode = GetReturn(*function);
     REQUIRE((returnNode != nullptr));
     const auto* call = dynamic_cast<const ecpps::ast::CallOperatorNode*>(returnNode->Value().get());
     REQUIRE((call != nullptr));
     const auto* memberAccess = dynamic_cast<const ecpps::ast::BinaryOperatorNode*>(call->Function().get());
     REQUIRE((memberAccess != nullptr));
     CHECK((memberAccess->Value() == ecpps::ast::Operator::FullStop));
     const auto* operatorId = dynamic_cast<const ecpps::ast::OperatorFunctionId*>(memberAccess->Right().get());
     REQUIRE((operatorId != nullptr));
     CHECK((operatorId->GetOperator() == ecpps::ast::Operator::Arrow));
     CHECK((call->Arguments().Empty()));
     REQUIRE(fixture.diagnostics.diagnosticsList.empty());
}

TEST_CASE("AST - Conversion function ids preserve their target type", "[unit][parsing][ast]")
{
     Fixture fixture{};
     std::vector<ecpps::Token> tokens{Keyword("struct"),
                                      Identifier("ScalarConversion"),
                                      Punctuation(ecpps::TokenType::LeftBrace),
                                      Keyword("operator"),
                                      Keyword("int"),
                                      Punctuation(ecpps::TokenType::LeftParenthesis),
                                      Punctuation(ecpps::TokenType::RightParenthesis),
                                      Keyword("const"),
                                      Punctuation(ecpps::TokenType::SemiColon),
                                      Punctuation(ecpps::TokenType::RightBrace),
                                      Punctuation(ecpps::TokenType::SemiColon)};

     const auto nodes = fixture.Parse(std::move(tokens));
     REQUIRE((nodes.size() == 1));
     const auto* classDefinition = dynamic_cast<const ecpps::ast::ClassDefNode*>(nodes.front().get());
     REQUIRE((classDefinition != nullptr));
     REQUIRE((classDefinition->MemberSpecifiers().size() == 1));
     const auto* declaration =
          dynamic_cast<const ecpps::ast::MemberDeclarationNode*>(classDefinition->MemberSpecifiers().front().get());
     REQUIRE((declaration != nullptr));
     REQUIRE((declaration->Declarators().size() == 1));
     const auto* conversionId = dynamic_cast<const ecpps::ast::ConversionFunctionId*>(
          declaration->Declarators().front().declaredIdExpression.get());
     REQUIRE((conversionId != nullptr));
     const auto* conversionType = dynamic_cast<const ecpps::ast::BasicType*>(conversionId->ConversionType().get());
     REQUIRE((conversionType != nullptr));
     CHECK((conversionType->ToString(0) == "int"));
     CHECK((conversionId->ToString(0) == "operator int"));
     REQUIRE(fixture.diagnostics.diagnosticsList.empty());
}

TEST_CASE("AST - Subscript expressions preserve separate arguments and comma expressions", "[unit][parsing][ast]")
{
     Fixture multiArgumentFixture{};
     auto multiArgumentNodes =
          multiArgumentFixture.Parse(SubscriptFunction({Identifier("row"), Operator(","), Identifier("column")}));
     const auto* multiArgumentFunction = GetFunction(multiArgumentNodes);
     REQUIRE((multiArgumentFunction != nullptr));
     const auto* multiArgumentReturn = GetReturn(*multiArgumentFunction);
     REQUIRE((multiArgumentReturn != nullptr));
     const auto* multiArgumentSubscript =
          dynamic_cast<const ecpps::ast::SubscriptOperatorNode*>(multiArgumentReturn->Value().get());
     REQUIRE((multiArgumentSubscript != nullptr));
     REQUIRE((multiArgumentSubscript->Arguments().Size() == 2));
     CHECK(dynamic_cast<const ecpps::ast::IdentifierNode*>(multiArgumentSubscript->Arguments()[0].get()) != nullptr);
     CHECK(dynamic_cast<const ecpps::ast::IdentifierNode*>(multiArgumentSubscript->Arguments()[1].get()) != nullptr);

     Fixture commaExpressionFixture{};
     auto commaExpressionNodes = commaExpressionFixture.Parse(
          SubscriptFunction({Punctuation(ecpps::TokenType::LeftParenthesis), Identifier("row"), Operator(","),
                             Identifier("column"), Punctuation(ecpps::TokenType::RightParenthesis)}));
     const auto* commaExpressionFunction = GetFunction(commaExpressionNodes);
     REQUIRE((commaExpressionFunction != nullptr));
     const auto* commaExpressionReturn = GetReturn(*commaExpressionFunction);
     REQUIRE((commaExpressionReturn != nullptr));
     const auto* commaExpressionSubscript =
          dynamic_cast<const ecpps::ast::SubscriptOperatorNode*>(commaExpressionReturn->Value().get());
     REQUIRE((commaExpressionSubscript != nullptr));
     REQUIRE((commaExpressionSubscript->Arguments().Size() == 1));
     const auto* commaExpression =
          dynamic_cast<const ecpps::ast::BinaryOperatorNode*>(commaExpressionSubscript->Arguments().Front().get());
     REQUIRE((commaExpression != nullptr));
     CHECK((commaExpression->Value() == ecpps::ast::Operator::Comma));

     Fixture emptyFixture{};
     auto emptyNodes = emptyFixture.Parse(SubscriptFunction({}));
     const auto* emptyFunction = GetFunction(emptyNodes);
     REQUIRE((emptyFunction != nullptr));
     const auto* emptyReturn = GetReturn(*emptyFunction);
     REQUIRE((emptyReturn != nullptr));
     const auto* emptySubscript = dynamic_cast<const ecpps::ast::SubscriptOperatorNode*>(emptyReturn->Value().get());
     REQUIRE((emptySubscript != nullptr));
     CHECK((emptySubscript->Arguments().Size() == 0));
}

TEST_CASE("AST - Multiplicative expressions bind more tightly than addition", "[unit][parsing][ast]")
{
     Fixture fixture{};
     auto nodes = fixture.Parse(
          ZeroArgumentFunction("value", {Integer(1), Operator("+"), Integer(2), Operator("*"), Integer(3)}));

     const auto* function = GetFunction(nodes);
     REQUIRE((function != nullptr));
     if (function == nullptr) return;
     const auto* returnNode = GetReturn(*function);
     REQUIRE((returnNode != nullptr));
     if (returnNode == nullptr) return;
     const auto* addition = dynamic_cast<const ecpps::ast::BinaryOperatorNode*>(returnNode->Value().get());
     REQUIRE((addition != nullptr));
     if (addition == nullptr) return;
     REQUIRE((addition->Value() == ecpps::ast::Operator::Plus));
     const auto* multiplication = dynamic_cast<const ecpps::ast::BinaryOperatorNode*>(addition->Right().get());
     REQUIRE((multiplication != nullptr));
     if (multiplication == nullptr) return;
     REQUIRE((multiplication->Value() == ecpps::ast::Operator::Asterisk));
     REQUIRE(fixture.diagnostics.diagnosticsList.empty());
}

TEST_CASE("AST - Subtraction groups from left to right", "[unit][parsing][ast]")
{
     Fixture fixture{};
     auto nodes = fixture.Parse(
          ZeroArgumentFunction("value", {Integer(9), Operator("-"), Integer(4), Operator("-"), Integer(1)}));

     const auto* function = GetFunction(nodes);
     REQUIRE((function != nullptr));
     if (function == nullptr) return;
     const auto* returnNode = GetReturn(*function);
     REQUIRE((returnNode != nullptr));
     if (returnNode == nullptr) return;
     const auto* outerSubtraction = dynamic_cast<const ecpps::ast::BinaryOperatorNode*>(returnNode->Value().get());
     REQUIRE((outerSubtraction != nullptr));
     if (outerSubtraction == nullptr) return;
     REQUIRE((outerSubtraction->Value() == ecpps::ast::Operator::Minus));
     const auto* innerSubtraction = dynamic_cast<const ecpps::ast::BinaryOperatorNode*>(outerSubtraction->Left().get());
     REQUIRE((innerSubtraction != nullptr));
     if (innerSubtraction == nullptr) return;
     REQUIRE((innerSubtraction->Value() == ecpps::ast::Operator::Minus));
     REQUIRE(fixture.diagnostics.diagnosticsList.empty());
}

TEST_CASE("AST - If/else retains its condition and both bodies", "[unit][parsing][ast]")
{
     Fixture fixture{};
     std::vector<ecpps::Token> tokens{Keyword("int"),
                                      Identifier("choose"),
                                      Punctuation(ecpps::TokenType::LeftParenthesis),
                                      Keyword("bool"),
                                      Identifier("condition"),
                                      Punctuation(ecpps::TokenType::RightParenthesis),
                                      Punctuation(ecpps::TokenType::LeftBrace),
                                      Keyword("if"),
                                      Punctuation(ecpps::TokenType::LeftParenthesis),
                                      Identifier("condition"),
                                      Punctuation(ecpps::TokenType::RightParenthesis),
                                      Keyword("return"),
                                      Integer(1),
                                      Punctuation(ecpps::TokenType::SemiColon),
                                      Keyword("else"),
                                      Keyword("return"),
                                      Integer(0),
                                      Punctuation(ecpps::TokenType::SemiColon),
                                      Punctuation(ecpps::TokenType::RightBrace)};

     auto nodes = fixture.Parse(std::move(tokens));
     const auto* function = GetFunction(nodes);
     REQUIRE((function != nullptr));
     if (function == nullptr) return;
     REQUIRE((function->Body().Size() == 1));
     if (function->Body().Size() != 1) return;
     const auto* ifStatement = dynamic_cast<const ecpps::ast::IfStatementNode*>(function->Body().Front().get());
     REQUIRE((ifStatement != nullptr));
     if (ifStatement == nullptr) return;
     const auto* condition = dynamic_cast<const ecpps::ast::IdentifierNode*>(ifStatement->Condition().get());
     REQUIRE((condition != nullptr));
     if (condition == nullptr) return;
     REQUIRE((condition->Value() == "condition"));
     REQUIRE((ifStatement->Body().size() == 1));
     if (ifStatement->Body().size() != 1) return;
     REQUIRE((ifStatement->ElseBody().size() == 1));
     if (ifStatement->ElseBody().size() != 1) return;

     const auto* thenReturn = dynamic_cast<const ecpps::ast::ReturnNode*>(ifStatement->Body().front().get());
     const auto* elseReturn = dynamic_cast<const ecpps::ast::ReturnNode*>(ifStatement->ElseBody().front().get());
     REQUIRE((thenReturn != nullptr));
     REQUIRE((elseReturn != nullptr));
     if (thenReturn == nullptr || elseReturn == nullptr) return;
     const auto* thenValue = dynamic_cast<const ecpps::ast::IntegerLiteralNode*>(thenReturn->Value().get());
     const auto* elseValue = dynamic_cast<const ecpps::ast::IntegerLiteralNode*>(elseReturn->Value().get());
     REQUIRE((thenValue != nullptr));
     REQUIRE((elseValue != nullptr));
     if (thenValue == nullptr || elseValue == nullptr) return;
     REQUIRE((thenValue->Value() == 1));
     REQUIRE((elseValue->Value() == 0));
     REQUIRE(fixture.diagnostics.diagnosticsList.empty());
}

TEST_CASE("AST - While retains its condition and continue statement", "[unit][parsing][ast]")
{
     Fixture fixture{};
     std::vector<ecpps::Token> tokens{Keyword("void"),
                                      Identifier("repeat"),
                                      Punctuation(ecpps::TokenType::LeftParenthesis),
                                      Keyword("bool"),
                                      Identifier("condition"),
                                      Punctuation(ecpps::TokenType::RightParenthesis),
                                      Punctuation(ecpps::TokenType::LeftBrace),
                                      Keyword("while"),
                                      Punctuation(ecpps::TokenType::LeftParenthesis),
                                      Identifier("condition"),
                                      Punctuation(ecpps::TokenType::RightParenthesis),
                                      Punctuation(ecpps::TokenType::LeftBrace),
                                      Keyword("continue"),
                                      Punctuation(ecpps::TokenType::SemiColon),
                                      Punctuation(ecpps::TokenType::RightBrace),
                                      Punctuation(ecpps::TokenType::RightBrace)};

     auto nodes = fixture.Parse(std::move(tokens));
     const auto* function = GetFunction(nodes);
     REQUIRE((function != nullptr));
     if (function == nullptr) return;
     REQUIRE((function->Body().Size() == 1));
     if (function->Body().Size() != 1) return;
     const auto* whileStatement = dynamic_cast<const ecpps::ast::WhileStatementNode*>(function->Body().Front().get());
     REQUIRE((whileStatement != nullptr));
     if (whileStatement == nullptr) return;
     const auto* condition = dynamic_cast<const ecpps::ast::IdentifierNode*>(whileStatement->Condition().get());
     REQUIRE((condition != nullptr));
     if (condition == nullptr) return;
     REQUIRE((condition->Value() == "condition"));
     REQUIRE((whileStatement->Body().size() == 1));
     if (whileStatement->Body().size() != 1) return;
     REQUIRE((dynamic_cast<const ecpps::ast::ContinueNode*>(whileStatement->Body().front().get()) != nullptr));
     REQUIRE(fixture.diagnostics.diagnosticsList.empty());
}

TEST_CASE("AST - Initialised variable retains its type, name, and value", "[unit][parsing][ast]")
{
     Fixture fixture{};
     std::vector<ecpps::Token> tokens{Keyword("int"), Identifier("count"), Operator("="), Integer(5),
                                      Punctuation(ecpps::TokenType::SemiColon)};

     auto nodes = fixture.Parse(std::move(tokens));
     REQUIRE((nodes.size() == 1));
     if (nodes.size() != 1) return;
     const auto* declaration = dynamic_cast<const ecpps::ast::VariableDeclarationNode*>(nodes.front().get());
     REQUIRE((declaration != nullptr));
     if (declaration == nullptr) return;
     const auto* type = dynamic_cast<const ecpps::ast::BasicType*>(declaration->Type().get());
     REQUIRE((type != nullptr));
     if (type == nullptr) return;
     REQUIRE((type->Value() == "int"));
     REQUIRE((declaration->Declarators().size() == 1));
     if (declaration->Declarators().size() != 1) return;
     const auto& declarator = declaration->Declarators().front();
     const auto* name = dynamic_cast<const ecpps::ast::IdentifierNode*>(declarator.name.get());
     REQUIRE((name != nullptr));
     if (name == nullptr) return;
     REQUIRE((name->Value() == "count"));
     REQUIRE((declarator.initialiserType == ecpps::ast::InitialisationType::EqualInitialiser));
     const auto* initialiser = dynamic_cast<const ecpps::ast::IntegerLiteralNode*>(declarator.initialiser.get());
     REQUIRE((initialiser != nullptr));
     if (initialiser == nullptr) return;
     REQUIRE((initialiser->Value() == 5));
     REQUIRE(fixture.diagnostics.diagnosticsList.empty());
}

TEST_CASE("AST - Distinguish namespace initialisers from function declarators", "[unit][parsing][ast]")
{
     using ecpps::ast::InitialisationType;
     using ecpps::ast::VariableDeclarationNode;
     Fixture fixture{};
     const auto nodes = fixture.Parse(
          {Keyword("int"), Identifier("a"), Operator("="), Integer(1), Operator(","), Identifier("b"),
           Punctuation(ecpps::TokenType::LeftBrace), Identifier("a"), Punctuation(ecpps::TokenType::RightBrace),
           Operator(","), Identifier("c"), Punctuation(ecpps::TokenType::LeftParenthesis), Integer(2),
           Punctuation(ecpps::TokenType::RightParenthesis), Punctuation(ecpps::TokenType::SemiColon)});
     REQUIRE(fixture.diagnostics.diagnosticsList.empty());
     REQUIRE(nodes.size() == 1);
     const auto* declaration = dynamic_cast<const VariableDeclarationNode*>(nodes.front().get());
     REQUIRE(declaration != nullptr);
     const auto& variables = declaration->Declarators();
     REQUIRE(variables.size() == 3);
     CHECK(variables[0].initialiserType == InitialisationType::EqualInitialiser);
     CHECK(variables[1].initialiserType == InitialisationType::BracedInitialiser);
     CHECK(variables[2].initialiserType == InitialisationType::ParenthesisedExpressionList);
}

TEST_CASE("AST - Function declaration retains its signature", "[unit][parsing][ast]")
{
     Fixture fixture{};
     std::vector<ecpps::Token> tokens{Keyword("int"),
                                      Identifier("add"),
                                      Punctuation(ecpps::TokenType::LeftParenthesis),
                                      Keyword("int"),
                                      Identifier("lhs"),
                                      Operator(","),
                                      Keyword("int"),
                                      Identifier("rhs"),
                                      Punctuation(ecpps::TokenType::RightParenthesis),
                                      Punctuation(ecpps::TokenType::SemiColon)};

     auto nodes = fixture.Parse(std::move(tokens));
     REQUIRE((nodes.size() == 1));
     if (nodes.size() != 1) return;
     const auto* declaration = dynamic_cast<const ecpps::ast::FunctionDeclarationNode*>(nodes.front().get());
     REQUIRE((declaration != nullptr));
     if (declaration == nullptr) return;
     const auto& signature = declaration->Signature();
     const auto* returnType = dynamic_cast<const ecpps::ast::BasicType*>(signature.type.get());
     const auto* name = dynamic_cast<const ecpps::ast::IdentifierNode*>(signature.name.get());
     REQUIRE((returnType != nullptr));
     REQUIRE((name != nullptr));
     if (returnType == nullptr || name == nullptr) return;
     REQUIRE((returnType->Value() == "int"));
     REQUIRE((name->Value() == "add"));
     REQUIRE((signature.parameters.parameters.size() == 2));
     if (signature.parameters.parameters.size() != 2) return;

     const auto& lhsParameter = signature.parameters.parameters[0];
     const auto& rhsParameter = signature.parameters.parameters[1];
     const auto* lhsType = dynamic_cast<const ecpps::ast::BasicType*>(lhsParameter.type.get());
     const auto* rhsType = dynamic_cast<const ecpps::ast::BasicType*>(rhsParameter.type.get());
     const auto* lhsName = dynamic_cast<const ecpps::ast::IdentifierNode*>(lhsParameter.name.get());
     const auto* rhsName = dynamic_cast<const ecpps::ast::IdentifierNode*>(rhsParameter.name.get());
     REQUIRE((lhsType != nullptr));
     REQUIRE((rhsType != nullptr));
     REQUIRE((lhsName != nullptr));
     REQUIRE((rhsName != nullptr));
     if (lhsType == nullptr || rhsType == nullptr || lhsName == nullptr || rhsName == nullptr) return;
     REQUIRE((lhsType->Value() == "int"));
     REQUIRE((rhsType->Value() == "int"));
     REQUIRE((lhsName->Value() == "lhs"));
     REQUIRE((rhsName->Value() == "rhs"));
     REQUIRE(fixture.diagnostics.diagnosticsList.empty());
}

TEST_CASE("AST - Out-of-class constructor definitions preserve their qualified name", "[unit][parsing][ast]")
{
     Fixture fixture{};
     std::vector<ecpps::Token> tokens{Keyword("struct"),
                                      Identifier("Widget"),
                                      Punctuation(ecpps::TokenType::LeftBrace),
                                      Identifier("Widget"),
                                      Punctuation(ecpps::TokenType::LeftParenthesis),
                                      Punctuation(ecpps::TokenType::RightParenthesis),
                                      Punctuation(ecpps::TokenType::SemiColon),
                                      Punctuation(ecpps::TokenType::RightBrace),
                                      Punctuation(ecpps::TokenType::SemiColon),
                                      Identifier("Widget"),
                                      Operator("::"),
                                      Identifier("Widget"),
                                      Punctuation(ecpps::TokenType::LeftParenthesis),
                                      Punctuation(ecpps::TokenType::RightParenthesis),
                                      Punctuation(ecpps::TokenType::LeftBrace),
                                      Keyword("return"),
                                      Punctuation(ecpps::TokenType::SemiColon),
                                      Punctuation(ecpps::TokenType::RightBrace)};

     const auto nodes = fixture.Parse(std::move(tokens));
     REQUIRE((nodes.size() == 2));
     const auto* classDefinition = dynamic_cast<const ecpps::ast::ClassDefNode*>(nodes.front().get());
     REQUIRE((classDefinition != nullptr));
     const auto* function = dynamic_cast<const ecpps::ast::FunctionDefinitionNode*>(nodes.back().get());
     REQUIRE((function != nullptr));
     if (function == nullptr) return;
     const auto* name = dynamic_cast<const ecpps::ast::QualifiedIdNode*>(function->Signature().name.get());
     REQUIRE((name != nullptr));
     if (name == nullptr) return;
     REQUIRE((name->Path().size() == 2));
     CHECK((name->ToString(0) == "Widget::Widget"));
     CHECK((function->Body().Size() == 1));
     CHECK(fixture.diagnostics.diagnosticsList.empty());
}

TEST_CASE("AST - Out-of-class defaulted constructors preserve their body kind", "[unit][parsing][ast]")
{
     Fixture fixture{};
     std::vector<ecpps::Token> tokens{Identifier("Widget"),
                                      Operator("::"),
                                      Identifier("Widget"),
                                      Punctuation(ecpps::TokenType::LeftParenthesis),
                                      Punctuation(ecpps::TokenType::RightParenthesis),
                                      Operator("="),
                                      Keyword("default"),
                                      Punctuation(ecpps::TokenType::SemiColon)};

     const auto nodes = fixture.Parse(std::move(tokens));
     REQUIRE((nodes.size() == 1));
     const auto* function = dynamic_cast<const ecpps::ast::FunctionDefinitionNode*>(nodes.front().get());
     REQUIRE((function != nullptr));
     CHECK((function->BodyKind() == ecpps::ast::FunctionBodyKind::Defaulted));
     CHECK((function->Body().Size() == 0));
     CHECK(function->ToString(0).ends_with("= default;"));
     CHECK(fixture.diagnostics.diagnosticsList.empty());
}

TEST_CASE("AST - In-class function templates wrap member declarations", "[unit][parsing][ast]")
{
     Fixture fixture{};
     std::vector<ecpps::MacroReplacement> macros;
     ecpps::Preprocessor preprocessor{fixture.allocator};
     const auto tokens = preprocessor.Parse(R"(
          struct C {
               template<class T> C(T) {}
               template<class T> T get(T value) { return value; }
               template<class T> T declared(T value);
               template<class T> T operator+(T value) { return value; }
               template<class T> operator T();
          };
     )",
                                            macros, "");
     const auto nodes = fixture.Parse(ecpps::Tokeniser::Tokenise(tokens, fixture.allocator));
     REQUIRE(fixture.diagnostics.diagnosticsList.empty());
     REQUIRE(nodes.size() == 1);
     const auto* classDefinition = dynamic_cast<const ecpps::ast::ClassDefNode*>(nodes.front().get());
     REQUIRE(classDefinition != nullptr);
     REQUIRE(classDefinition->MemberSpecifiers().size() == 5);
     for (const auto& member : classDefinition->MemberSpecifiers())
     {
          const auto* templated = dynamic_cast<const ecpps::ast::TemplateNode*>(member.get());
          REQUIRE(templated != nullptr);
          CHECK(templated->Head().parameters.size() == 1);
          CHECK(dynamic_cast<const ecpps::ast::MemberDeclarationNode*>(templated->Declaration().get()) != nullptr);
     }
}

TEST_CASE("AST - Class definitions retain base specifiers", "[unit][parsing][ast][classes]")
{
     using namespace ecpps::ast;
     Fixture fixture{};
     std::vector<ecpps::MacroReplacement> macros;
     ecpps::Preprocessor preprocessor{fixture.allocator};
     const auto tokens = preprocessor.Parse(R"(
          struct Cat {};
          struct Dog {};
          struct Mouse {};
          struct Kitten : public Cat, private virtual Dog, virtual protected Mouse {};
     )",
                                            macros, "");
     const auto nodes = fixture.Parse(ecpps::Tokeniser::Tokenise(tokens, fixture.allocator));

     REQUIRE(fixture.diagnostics.diagnosticsList.empty());
     REQUIRE(nodes.size() == 4);
     const auto* kitten = dynamic_cast<const ClassDefNode*>(nodes.back().get());
     REQUIRE(kitten != nullptr);
     REQUIRE(kitten->Bases().size() == 3);
     CHECK(kitten->Bases()[0].access == AccessSpecifier::Public);
     CHECK_FALSE(kitten->Bases()[0].isVirtual);
     CHECK(kitten->Bases()[0].node->ToString(0) == "Cat");
     CHECK(kitten->Bases()[1].access == AccessSpecifier::Private);
     CHECK(kitten->Bases()[1].isVirtual);
     CHECK(kitten->Bases()[1].node->ToString(0) == "Dog");
     CHECK(kitten->Bases()[2].access == AccessSpecifier::Protected);
     CHECK(kitten->Bases()[2].isVirtual);
     CHECK(kitten->Bases()[2].node->ToString(0) == "Mouse");
}

TEST_CASE("AST - Class bases retain qualified and decltype specifiers", "[unit][parsing][ast][classes]")
{
     using namespace ecpps::ast;
     Fixture fixture{};
     std::vector<ecpps::MacroReplacement> macros;
     ecpps::Preprocessor preprocessor{fixture.allocator};
     const auto tokens = preprocessor.Parse("struct Derived : scope::Base<int> {};", macros, "");
     const auto nodes = fixture.Parse(ecpps::Tokeniser::Tokenise(tokens, fixture.allocator));

     REQUIRE(fixture.diagnostics.diagnosticsList.empty());
     REQUIRE(nodes.size() == 1);
     const auto* derived = dynamic_cast<const ClassDefNode*>(nodes.front().get());
     REQUIRE(derived != nullptr);
     REQUIRE(derived->Bases().size() == 1);
     CHECK(derived->Bases()[0].node->ToString(0) == "scope::Base<int>");
}

TEST_CASE("AST - Constructors retain member initialisers and their bodies", "[unit][parsing][ast][classes]")
{
     using namespace ecpps::ast;
     Fixture fixture{};
     std::vector<ecpps::MacroReplacement> macros;
     ecpps::Preprocessor preprocessor{fixture.allocator};
     const auto tokens = preprocessor.Parse(R"(
          struct Widget {
               Widget() : scope::Base(), member({1}, 2), other{3}, Bases(args...)... { return; }
               Widget(int);
               unsigned bits : 2;
          };
          Widget::Widget(int) : Widget() {}
     )",
                                            macros, "");
     const auto nodes = fixture.Parse(ecpps::Tokeniser::Tokenise(tokens, fixture.allocator));

     REQUIRE(fixture.diagnostics.diagnosticsList.empty());
     REQUIRE(nodes.size() == 2);
     const auto* widget = dynamic_cast<const ClassDefNode*>(nodes.front().get());
     REQUIRE(widget != nullptr);
     REQUIRE(widget->MemberSpecifiers().size() == 3);
     const auto* constructor = dynamic_cast<const MemberDeclarationNode*>(widget->MemberSpecifiers().front().get());
     REQUIRE(constructor != nullptr);
     REQUIRE(constructor->Declarators().size() == 1);
     const auto& declarator = constructor->Declarators().front();
     CHECK_FALSE(declarator.isBitField);
     CHECK(declarator.functionBody == FunctionBodyKind::Block);
     CHECK(declarator.body.size() == 1);
     REQUIRE(declarator.memberInitialisers.size() == 4);
     const auto& base = declarator.memberInitialisers[0];
     const auto& member = declarator.memberInitialisers[1];
     const auto& other = declarator.memberInitialisers[2];
     CHECK(base.target->ToString(0) == "scope::Base");
     CHECK(base.arguments->Initialisers().empty());
     CHECK(member.target->ToString(0) == "member");
     CHECK_FALSE(member.isBraced);
     REQUIRE(member.arguments->Initialisers().size() == 2);
     CHECK(dynamic_cast<const InitialiserListNode*>(member.arguments->Initialisers().front().get()) != nullptr);
     CHECK(other.target->ToString(0) == "other");
     CHECK(other.isBraced);
     CHECK(other.arguments->Initialisers().size() == 1);
     const auto& pack = declarator.memberInitialisers[3];
     CHECK(pack.isPackExpansion);
     REQUIRE(pack.arguments->Initialisers().size() == 1);
     CHECK(pack.arguments->Initialisers().front()->ToString(0) == "args...");

     const auto* bits = dynamic_cast<const MemberDeclarationNode*>(widget->MemberSpecifiers().back().get());
     REQUIRE(bits != nullptr);
     REQUIRE(bits->Declarators().size() == 1);
     CHECK(bits->Declarators().front().isBitField);

     const auto* definition = dynamic_cast<const FunctionDefinitionNode*>(nodes.back().get());
     REQUIRE(definition != nullptr);
     REQUIRE(definition->MemberInitialisers().size() == 1);
     CHECK(definition->MemberInitialisers().front().target->ToString(0) == "Widget");
     CHECK(definition->ToString(0).contains(" : Widget()"));
}

TEST_CASE("AST - Constructor initialiser lists require a body", "[unit][parsing][ast][classes]")
{
     Fixture fixture{};
     std::vector<ecpps::MacroReplacement> macros;
     ecpps::Preprocessor preprocessor{fixture.allocator};
     const auto tokens = preprocessor.Parse("struct S { S() : member(); int member; };", macros, "");
     const auto nodes = fixture.Parse(ecpps::Tokeniser::Tokenise(tokens, fixture.allocator));

     REQUIRE(fixture.diagnostics.diagnosticsList.size() == 1);
     CHECK(fixture.diagnostics.diagnosticsList.front()->Message() == "Expected a body after constructor initialisers");
     REQUIRE(nodes.size() == 1);
     CHECK(nodes.front()->ToString(0).contains("int member;"));
}

TEST_CASE("AST - Class base clauses are rejected on declarations", "[unit][parsing][ast][classes]")
{
     Fixture fixture{};
     std::vector<ecpps::MacroReplacement> macros;
     ecpps::Preprocessor preprocessor{fixture.allocator};
     const auto tokens = preprocessor.Parse("struct Cat {}; struct Kitten : Cat;", macros, "");
     const auto nodes = fixture.Parse(ecpps::Tokeniser::Tokenise(tokens, fixture.allocator));

     CHECK(nodes.size() == 2);
     REQUIRE(fixture.diagnostics.diagnosticsList.size() == 1);
     CHECK(fixture.diagnostics.diagnosticsList.front()->Message() ==
           "Base classes are only allowed on class definitions.");
}

TEST_CASE("AST - Malformed declarations identify the expected syntax", "[unit][parsing][ast]")
{
     const auto [source, expected] = GENERATE(table<std::string_view, std::string_view>({
          {"struct Cat { int member };", "Expected ';' after the member declaration"},
          {"struct Cat { int member[[42]]; };", "Expected an attribute name"},
          {"struct Cat { int member[[maybe_unused]; };", "Expected ']]' to close the attribute list"},
          {"struct Cat { void f() const const; };", "Duplicate 'const' qualifier"},
          {"struct Cat { void f() volatile volatile; };", "Duplicate 'volatile' qualifier"},
          {"int values[3;", "Expected ']' after the array bound"},
          {"struct Cat { int member : ; };", "Expected a bit-field width after ':'"},
          {"struct Cat { void f() noexcept(true; };", "Expected ')' after the noexcept condition"},
     }));
     CAPTURE(source);
     Fixture fixture{};
     std::vector<ecpps::MacroReplacement> macros;
     ecpps::Preprocessor preprocessor{fixture.allocator};
     const auto tokens = preprocessor.Parse(std::string{source}, macros, "");
     [[maybe_unused]] const auto nodes = fixture.Parse(ecpps::Tokeniser::Tokenise(tokens, fixture.allocator));

     CHECK(std::ranges::any_of(fixture.diagnostics.diagnosticsList,
                               [expected](const auto& diagnostic)
                               {
                                    return diagnostic->Message() == expected;
                               }));
}

TEST_CASE("AST - typename base specifiers diagnose and reach following declarations", "[unit][parsing][ast][classes]")
{
     Fixture fixture{};
     std::vector<ecpps::Token> tokens{Keyword("struct"),
                                      Identifier("Cat"),
                                      Punctuation(ecpps::TokenType::LeftBrace),
                                      Punctuation(ecpps::TokenType::RightBrace),
                                      Punctuation(ecpps::TokenType::SemiColon),
                                      Keyword("struct"),
                                      Identifier("Base"),
                                      Punctuation(ecpps::TokenType::LeftBrace),
                                      Punctuation(ecpps::TokenType::RightBrace),
                                      Punctuation(ecpps::TokenType::SemiColon),
                                      Keyword("struct"),
                                      Identifier("Derived"),
                                      Punctuation(ecpps::TokenType::Colon),
                                      Keyword("typename"),
                                      Identifier("templat"),
                                      Operator("<"),
                                      Identifier("id"),
                                      Operator(">"),
                                      Punctuation(ecpps::TokenType::LeftBrace),
                                      Punctuation(ecpps::TokenType::RightBrace),
                                      Punctuation(ecpps::TokenType::SemiColon),
                                      Keyword("struct"),
                                      Identifier("After"),
                                      Punctuation(ecpps::TokenType::LeftBrace),
                                      Punctuation(ecpps::TokenType::RightBrace),
                                      Punctuation(ecpps::TokenType::SemiColon)};
     const auto nodes = fixture.Parse(std::move(tokens));

     REQUIRE(fixture.diagnostics.diagnosticsList.size() == 1);
     CHECK(fixture.diagnostics.diagnosticsList.front()->Message() ==
           "Expected a class-or-decltype in the base-specifier.");
     REQUIRE(nodes.size() == 4);
     const auto* derived = dynamic_cast<const ecpps::ast::ClassDefNode*>(nodes[2].get());
     REQUIRE(derived != nullptr);
     CHECK(derived->Bases().empty());
     CHECK(nodes.back()->ToString(0).contains("struct After"));
}

TEST_CASE("AST - Class base specifiers reject duplicates", "[unit][parsing][ast][classes]")
{
     SECTION("Two access specifiers")
     {
          Fixture fixture{};
          std::vector<ecpps::MacroReplacement> macros;
          ecpps::Preprocessor preprocessor{fixture.allocator};
          const auto tokens = preprocessor.Parse("struct Cat {}; struct Kitten : public private Cat {};", macros, "");
          static_cast<void>(fixture.Parse(ecpps::Tokeniser::Tokenise(tokens, fixture.allocator)));

          REQUIRE(fixture.diagnostics.diagnosticsList.size() == 1);
          CHECK(fixture.diagnostics.diagnosticsList.front()->Message() ==
                "A base-specifier cannot have more than one access specifier.");
     }

     SECTION("Two virtual specifiers")
     {
          Fixture fixture{};
          std::vector<ecpps::MacroReplacement> macros;
          ecpps::Preprocessor preprocessor{fixture.allocator};
          const auto tokens = preprocessor.Parse("struct Cat {}; struct Kitten : virtual virtual Cat {};", macros, "");
          static_cast<void>(fixture.Parse(ecpps::Tokeniser::Tokenise(tokens, fixture.allocator)));

          REQUIRE(fixture.diagnostics.diagnosticsList.size() == 1);
          CHECK(fixture.diagnostics.diagnosticsList.front()->Message() ==
                "The 'virtual' specifier can appear only once in a base-specifier.");
     }
}

TEST_CASE("AST - Alias templates retain template argument pack expansions", "[unit][parsing][ast][templates]")
{
     using namespace ecpps::ast;
     Fixture fixture{};
     std::vector<ecpps::MacroReplacement> macros;
     ecpps::Preprocessor preprocessor{fixture.allocator};
     const auto tokens = preprocessor.Parse(R"(
          template <typename Q, typename... Ts> using mp_apply = Q::template fn<Ts...>;
          template <typename Q, typename... Ts> using nested = Q::template fn<Ts*..., Wrap<Ts...>>;
     )",
                                            macros, "");
     const auto nodes = fixture.Parse(ecpps::Tokeniser::Tokenise(tokens, fixture.allocator));

     REQUIRE(fixture.diagnostics.diagnosticsList.empty());
     REQUIRE(nodes.size() == 2);
     const auto* declaration = dynamic_cast<const TemplateNode*>(nodes.front().get());
     REQUIRE(declaration != nullptr);
     const auto* alias = dynamic_cast<const TypeAliasNode*>(declaration->Declaration().get());
     REQUIRE(alias != nullptr);
     CHECK(alias->AliasName()->ToString(0) == "mp_apply");
     const auto* target = dynamic_cast<const QualifiedType*>(alias->TargetType().get());
     REQUIRE(target != nullptr);
     const auto* fn = dynamic_cast<const SimpleTemplateIdNode*>(target->UnqualifiedType().get());
     REQUIRE(fn != nullptr);
     CHECK(fn->Value() == "fn");
     REQUIRE(fn->Arguments().size() == 1);
     const auto* expansion = dynamic_cast<const UnaryOperatorNode*>(fn->Arguments().front().get());
     REQUIRE(expansion != nullptr);
     CHECK(expansion->Value() == Operator::Ellipsis);
     CHECK(expansion->Operand()->ToString(0) == "Ts");
     CHECK(nodes.back()->ToString(0).contains("Q::fn<Ts*..., Wrap<Ts...>>"));
}

TEST_CASE("AST - Specialisation declarations retain their heads and declared ids", "[unit][parsing][ast][templates]")
{
     using namespace ecpps::ast;
     Fixture fixture{};
     const auto parse = [&](const std::string& source)
     {
          std::vector<ecpps::MacroReplacement> macros;
          ecpps::Preprocessor preprocessor{fixture.allocator};
          const auto tokens = preprocessor.Parse(source, macros, "");
          return fixture.Parse(ecpps::Tokeniser::Tokenise(tokens, fixture.allocator));
     };

     SECTION("Primary, explicit forward declaration and partial definition")
     {
          const auto nodes = parse(R"(
               template<class T> struct Box;
               template<> struct Box<int>;
               template<class T> struct Box<T*> { T value; };
               template<> struct ns::Box<> {};
               template<> struct Box<Inner<>>;
          )");
          REQUIRE(fixture.diagnostics.diagnosticsList.empty());
          REQUIRE(nodes.size() == 5);
          const auto* primary = dynamic_cast<const TemplateNode*>(nodes[0].get());
          REQUIRE(primary);
          CHECK_FALSE(primary->IsExplicitSpecialisation());
          CHECK_FALSE(dynamic_cast<const PartialSpecialisationNode*>(primary));
          const auto* full = dynamic_cast<const ExplicitSpecialisationNode*>(nodes[1].get());
          REQUIRE(full);
          CHECK(full->Head().parameters.empty());
          CHECK(full->IsExplicitSpecialisation());
          CHECK(full->ToString(0).contains("Box<int>"));
          const auto* partial = dynamic_cast<const PartialSpecialisationNode*>(nodes[2].get());
          REQUIRE(partial);
          REQUIRE(partial->Head().parameters.size() == 1);
          const auto* body = dynamic_cast<const ClassDefNode*>(partial->Declaration().get());
          REQUIRE(body);
          CHECK(body->Value() == "Box");
          CHECK(body->MemberSpecifiers().size() == 1);
          const auto* id = dynamic_cast<const SimpleTemplateIdNode*>(body->DeclaredId().get());
          REQUIRE(id);
          REQUIRE(id->Arguments().size() == 1);
          CHECK(dynamic_cast<const PointerType*>(id->Arguments().front().get()));
          CHECK(nodes[3]->ToString(0).contains("ns::Box<>"));
          CHECK(nodes[4]->ToString(0).contains("Box<Inner<>>"));
     }

     SECTION("Function, variable and qualified member declarations")
     {
          const auto nodes = parse(R"(
               template<> int f<int>(int x) { return x; }
               template<> int f(double x);
               template<> int value<int> = 1;
               template<class T> int value<T*> = 2;
               template<> void Box<int>::run();
               template<> template<> void Box<int>::get<double>();
          )");
          REQUIRE(fixture.diagnostics.diagnosticsList.empty());
          REQUIRE(nodes.size() == 6);
          for (const auto i : {0uz, 1uz, 2uz, 4uz, 5uz})
               CHECK(dynamic_cast<const ExplicitSpecialisationNode*>(nodes[i].get()));
          CHECK(dynamic_cast<const PartialSpecialisationNode*>(nodes[3].get()));
          CHECK(nodes[0]->ToString(0).contains("f<int>"));
          CHECK(nodes[3]->ToString(0).contains("value<T*>"));
          CHECK(nodes[4]->ToString(0).contains("Box<int>::run"));
          const auto* outer = dynamic_cast<const ExplicitSpecialisationNode*>(nodes[5].get());
          REQUIRE(outer);
          CHECK(dynamic_cast<const ExplicitSpecialisationNode*>(outer->Declaration().get()));
     }

     SECTION("In-class specialisations")
     {
          const auto nodes = parse("struct C { template<class T> struct Inner<T*> {}; template<> void f<int>(); };");
          REQUIRE(fixture.diagnostics.diagnosticsList.empty());
          REQUIRE(nodes.size() == 1);
          const auto* body = dynamic_cast<const ClassDefNode*>(nodes.front().get());
          REQUIRE(body);
          REQUIRE(body->MemberSpecifiers().size() == 2);
          CHECK(dynamic_cast<const PartialSpecialisationNode*>(body->MemberSpecifiers()[0].get()));
          CHECK(dynamic_cast<const ExplicitSpecialisationNode*>(body->MemberSpecifiers()[1].get()));
     }

     SECTION("Recovery after an incomplete declaration")
     {
          const auto nodes = parse("template<> ; template<> struct Box<int; int after;");
          REQUIRE(fixture.diagnostics.diagnosticsList.size() >= 2);
          REQUIRE(nodes.size() == 1);
          CHECK(nodes.back()->ToString(0).contains("after"));
     }
}

TEST_CASE("AST - Function calls with constant template arguments parse", "[unit][parsing][ast]")
{
     Fixture fixture{};
     std::vector<ecpps::Token> tokens{Keyword("void"),
                                      Identifier("test"),
                                      Punctuation(ecpps::TokenType::LeftParenthesis),
                                      Punctuation(ecpps::TokenType::RightParenthesis),
                                      Punctuation(ecpps::TokenType::LeftBrace),
                                      Identifier("Function"),
                                      Operator("<"),
                                      Integer(42),
                                      Operator(","),
                                      Integer(23),
                                      Operator(">"),
                                      Punctuation(ecpps::TokenType::LeftParenthesis),
                                      Punctuation(ecpps::TokenType::RightParenthesis),
                                      Punctuation(ecpps::TokenType::SemiColon),
                                      Punctuation(ecpps::TokenType::RightBrace)};

     const auto nodes = fixture.Parse(std::move(tokens));
     REQUIRE((nodes.size() == 1));
     CHECK(fixture.diagnostics.diagnosticsList.empty());
}

TEST_CASE("AST - Template-id types parse in declaration statements", "[unit][parsing][ast]")
{
     Fixture fixture{};
     std::vector<ecpps::Token> tokens{Keyword("void"),
                                      Identifier("test"),
                                      Punctuation(ecpps::TokenType::LeftParenthesis),
                                      Punctuation(ecpps::TokenType::RightParenthesis),
                                      Punctuation(ecpps::TokenType::LeftBrace),
                                      Identifier("T"),
                                      Operator("<"),
                                      Identifier("U"),
                                      Operator(">"),
                                      Identifier("x"),
                                      Punctuation(ecpps::TokenType::SemiColon),
                                      Identifier("T"),
                                      Operator("<"),
                                      Keyword("int"),
                                      Operator(","),
                                      Keyword("int"),
                                      Operator(","),
                                      Integer(42),
                                      Operator(","),
                                      Integer(23),
                                      Operator(">"),
                                      Identifier("y"),
                                      Punctuation(ecpps::TokenType::SemiColon),
                                      Identifier("ns"),
                                      Operator("::"),
                                      Identifier("T"),
                                      Operator("<"),
                                      Identifier("U"),
                                      Operator("<"),
                                      Identifier("V"),
                                      Operator(">>"),
                                      Identifier("z"),
                                      Punctuation(ecpps::TokenType::SemiColon),
                                      Punctuation(ecpps::TokenType::RightBrace)};

     const auto nodes = fixture.Parse(std::move(tokens));
     REQUIRE((nodes.size() == 1));
     const auto* function = GetFunction(nodes);
     REQUIRE((function != nullptr));
     if (function == nullptr) return;
     CHECK((function->Body().Size() == 3));
     CHECK(fixture.diagnostics.diagnosticsList.empty());
}

TEST_CASE("AST - typename-specifiers parse in dependent type declarations", "[unit][parsing][ast]")
{
     Fixture fixture{};
     std::vector<ecpps::Token> tokens{Keyword("void"),
                                      Identifier("test"),
                                      Punctuation(ecpps::TokenType::LeftParenthesis),
                                      Punctuation(ecpps::TokenType::RightParenthesis),
                                      Punctuation(ecpps::TokenType::LeftBrace),
                                      Keyword("typename"),
                                      Identifier("T"),
                                      Operator("::"),
                                      Identifier("type"),
                                      Identifier("value"),
                                      Punctuation(ecpps::TokenType::SemiColon),
                                      Keyword("typename"),
                                      Identifier("T"),
                                      Operator("::"),
                                      Keyword("template"),
                                      Identifier("rebind"),
                                      Operator("<"),
                                      Identifier("U"),
                                      Operator(">"),
                                      Operator("::"),
                                      Identifier("type"),
                                      Identifier("other"),
                                      Punctuation(ecpps::TokenType::SemiColon),
                                      Keyword("using"),
                                      Identifier("alias"),
                                      Operator("="),
                                      Keyword("typename"),
                                      Identifier("T"),
                                      Operator("::"),
                                      Identifier("type"),
                                      Punctuation(ecpps::TokenType::SemiColon),
                                      Identifier("Box"),
                                      Operator("<"),
                                      Keyword("typename"),
                                      Identifier("U"),
                                      Operator("::"),
                                      Identifier("type"),
                                      Operator(">"),
                                      Identifier("item"),
                                      Punctuation(ecpps::TokenType::SemiColon),
                                      Punctuation(ecpps::TokenType::RightBrace)};

     const auto nodes = fixture.Parse(std::move(tokens));
     REQUIRE((nodes.size() == 1));
     const auto* function = GetFunction(nodes);
     REQUIRE((function != nullptr));
     if (function == nullptr) return;
     CHECK((function->Body().Size() == 4));
     CHECK(fixture.diagnostics.diagnosticsList.empty());
}

TEST_CASE("AST - dependent qualified types require typename", "[unit][parsing][ast]")
{
     Fixture fixture{};
     std::vector<ecpps::Token> tokens{Keyword("template"),
                                      Operator("<"),
                                      Keyword("typename"),
                                      Identifier("T"),
                                      Operator(">"),
                                      Keyword("void"),
                                      Identifier("test"),
                                      Punctuation(ecpps::TokenType::LeftParenthesis),
                                      Punctuation(ecpps::TokenType::RightParenthesis),
                                      Punctuation(ecpps::TokenType::LeftBrace),
                                      Identifier("T"),
                                      Operator("::"),
                                      Identifier("U"),
                                      Identifier("value"),
                                      Punctuation(ecpps::TokenType::SemiColon),
                                      Punctuation(ecpps::TokenType::RightBrace)};

     static_cast<void>(fixture.Parse(std::move(tokens)));
     REQUIRE((fixture.diagnostics.diagnosticsList.size() >= 1));
     CHECK((fixture.diagnostics.diagnosticsList.front()->Message() ==
            "Dependent qualified type name requires 'typename'"));
}

TEST_CASE("AST - Stringification tolerates missing child nodes", "[unit][parsing][ast]")
{
     ecpps::ast::UnaryOperatorNode unary{ecpps::ast::Operator::Minus, nullptr, ecpps::ast::UnaryOperatorType::Prefix,
                                         Source};
     CHECK((unary.ToString(0) == "-__unknown"));

     ecpps::ast::BinaryOperatorNode binary{nullptr, ecpps::ast::Operator::Plus, nullptr, Source};
     CHECK((binary.ToString(0) == "(__unknown + __unknown)"));

     ecpps::ast::TypeAliasNode alias{nullptr, nullptr, Source};
     CHECK((alias.ToString(0) == "using __unknown = __unknown"));
}
// NOLINTEND
