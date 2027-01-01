#include <Diagnostics/DamerauLevenshtein.h>
#include <Diagnostics/Diagnostics.h>
#include <Diagnostics/Error.h>
#include <Diagnostics/Progress.h>
#include <Machine/ABI.h>
#include <Parsing/AST.h>
#include <Parsing/ASTContext.h>
#include <Parsing/ASTs/General.h>
#include <Parsing/ASTs/Type.h>
#include <Parsing/Tokeniser.h>
#include <ecpps/utilitieslib/RuntimeAssert.h>
#include <ecpps/utilitieslib/Trace.h>
#include <algorithm>
#include <array>
#include <cstddef>
#include <format>
#include <memory>
#include <optional>
#include <ranges>
#include <string>
#include <string_view>
#include <tuple>
#include <unordered_map>
#include <utility>
#include <vector>

static std::string EscapeTraceSpelling(std::string_view spelling)
{
     constexpr std::size_t limit = 64;
     std::string escaped;
     for (const char ch : spelling.substr(0, limit))
     {
          if (ch == '"' || ch == '\\') escaped += '\\';
          if (static_cast<unsigned char>(ch) < 32 || ch == 127)
               escaped += std::format("\\x{:02x}", static_cast<unsigned char>(ch));
          else
               escaped += ch;
     }
     if (spelling.size() > limit) escaped += "...";
     return escaped;
}

static std::string FormatTraceToken(const ecpps::Token& token, std::size_t index)
{
     static constexpr std::array<std::string_view, 13> kinds{
          "Identifier",   "Keyword",   "Literal",    "Operator",  "LeftParenthesis", "RightParenthesis", "LeftBracket",
          "RightBracket", "LeftBrace", "RightBrace", "SemiColon", "Colon",           "EndOfInput",
     };
     const auto& loc = token.location;
     return std::format("{}:{}:{} {} \"{}\" [token {}]",
                        loc.fileName ? *loc.fileName : ecpps::CurrentICEContext().source, loc.line, loc.position,
                        kinds[static_cast<std::size_t>(token.type)], EscapeTraceSpelling(token.ToString()), index);
}

ecpps::trace::Detail ecpps::ast::AST::TraceDetail(void) const noexcept
{
     struct TokenTrace
     {
          static std::string Describe(const void* owner, std::size_t index, bool current)
          {
               const auto& parser = *static_cast<const AST*>(owner);
               if (current) index = parser._position;
               if (index >= parser._tokens.size()) return "<EOF>";
               return FormatTraceToken(parser._tokens[index], index);
          }
     };

     const auto location = _position < _tokens.size() ? _tokens[_position].location : Location{};
     return {
          .owner = this,
          .position = _position,
          .line = location.line,
          .column = location.position,
          .describe = TokenTrace::Describe,
     };
}

std::string ecpps::ast::AST::TriggerMessage(ICEStage stage) const
{
     for (const auto& request : _requests)
     {
          if (request.stage != stage) continue;
          const auto& loc = _tokens[request.position].location;
          return std::format("deliberate {} at {}:{}:{}", ICENames[static_cast<std::size_t>(stage)],
                             loc.fileName ? *loc.fileName : CurrentICEContext().source, loc.line, loc.position);
     }
     return {};
}

std::string ecpps::ast::AST::TriggerTrace(ICEStage stage) const
{
     for (const auto& request : _requests)
          if (request.stage == stage) return request.trace;
     return {};
}

void ecpps::ast::AST::CheckTrigger(ICEStage stage) const
{
     if (auto message = TriggerMessage(stage); !message.empty()) IssueICEWithTrace(message, TriggerTrace(stage));
}

ecpps::ast::Node::~Node(void) = default;

using ecpps::InternedString;
using ecpps::StringPool;
using ecpps::ast::NodePointer;
static constexpr std::array<std::string_view, 14> SimpleTypes{
     "char", "char8_t", "char16_t", "char32_t", "wchar_t", "bool",   "short",
     "int",  "long",    "signed",   "unsigned", "float",   "double", "void",
};

static InternedString CombineTypeWords(const std::vector<InternedString>& words, StringPool& stringPool);

static bool IsOperatorToken(const ecpps::Token& token, std::string_view op)
{
     return token.type == ecpps::TokenType::Operator && token.AsOperator() == op;
}

static std::optional<ecpps::ast::Operator> MatchOverloadedOperator(const ecpps::Token& token)
{
     if (token.type != ecpps::TokenType::Operator)
     {
          if (token.type == ecpps::TokenType::Keyword)
          {
               if (token.AsKeyword() == "new") return ecpps::ast::Operator::New;
               if (token.AsKeyword() == "delete") return ecpps::ast::Operator::Delete;
          }

          return std::nullopt;
     }

     using ecpps::ast::Operator;
     static const std::unordered_map<std::string_view, Operator> operators{
          {"->", Operator::Arrow},
          {"->*", Operator::PointerToMember},
          {"~", Operator::Tilde},
          {"!", Operator::Exclamation},
          {"+", Operator::Plus},
          {"-", Operator::Minus},
          {"*", Operator::Asterisk},
          {"/", Operator::Solidus},
          {"%", Operator::Percent},
          {"^", Operator::CircumflexAccent},
          {"&", Operator::Ampersand},
          {"|", Operator::VerticalLine},
          {"=", Operator::Assignment},
          {"+=", Operator::PlusAssign},
          {"-=", Operator::MinusAssign},
          {"*=", Operator::MultiplyAssign},
          {"/=", Operator::DivideAssign},
          {"%=", Operator::ModuloAssign},
          {"^=", Operator::XorAssign},
          {"&=", Operator::AndAssign},
          {"|=", Operator::OrAssign},
          {"==", Operator::EqualsSign},
          {"!=", Operator::NotEqual},
          {"<", Operator::Less},
          {">", Operator::Greater},
          {"<=", Operator::LessEqual},
          {">=", Operator::GreaterEqual},
          {"<=>", Operator::Spaceship},
          {"&&", Operator::LogicalAnd},
          {"||", Operator::LogicalOr},
          {"<<", Operator::LeftShift},
          {">>", Operator::RightShift},
          {"<<=", Operator::LeftShiftAssign},
          {">>=", Operator::RightShiftAssign},
          {"++", Operator::Increment},
          {"--", Operator::Decrement},
          {",", Operator::Comma},
     };

     const auto found = operators.find(token.AsOperator().View());
     if (found == operators.end()) return std::nullopt;
     return found->second;
}

static bool IsWord(const ecpps::Token& token, std::string_view word)
{
     if (token.type == ecpps::TokenType::Keyword) return token.AsKeyword() == word;
     if (token.type == ecpps::TokenType::Identifier) return token.AsIdentifier() == word;
     return false;
}

static void ReportSyntaxError(auto& diagnostics, std::string message, const ecpps::Location& location)
{
     diagnostics.push_back(std::make_unique<ecpps::diagnostics::SyntaxError>(std::move(message), location));
}

static std::string ExpectedTokenMessage(const std::string_view expected, const ecpps::Token& token)
{
     auto message = std::format("Expected {}, but found '{}'.", expected, token.ToString());
     if (token.type != ecpps::TokenType::Identifier) return message;

     const auto identifier = token.AsIdentifier().View();
     std::size_t bestDistance = 3;
     std::string_view bestMatch{};
     for (std::size_t quote = expected.find('\''); quote != std::string_view::npos;
          quote = expected.find('\'', quote + 1))
     {
          const auto endQuote = expected.find('\'', quote + 1);
          if (endQuote == std::string_view::npos) break;
          const auto candidate = expected.substr(quote + 1, endQuote - quote - 1);
          if (candidate.empty() || !std::ranges::all_of(candidate,
                                                        [](const char character)
                                                        {
                                                             return character >= 'a' && character <= 'z';
                                                        }))
          {
               quote = endQuote;
               continue;
          }

          const auto maximumDistance = candidate.size() < 5 ? 1uz : 2uz;
          const auto distance = ecpps::detail::DamerauLevenshteinDistance(identifier, candidate, maximumDistance);
          if (distance < bestDistance)
          {
               bestDistance = distance;
               bestMatch = candidate;
          }
          quote = endQuote;
     }

     if (expected.contains("function declaration"))
     {
          constexpr std::array<std::string_view, 5> keywords{"const", "volatile", "noexcept", "override", "final"};
          for (const auto candidate : keywords)
          {
               const auto maximumDistance = candidate.size() < 5 ? 1uz : 2uz;
               const auto distance = ecpps::detail::DamerauLevenshteinDistance(identifier, candidate, maximumDistance);
               if (distance < bestDistance)
               {
                    bestDistance = distance;
                    bestMatch = candidate;
               }
          }
     }

     if (bestMatch.empty()) return message;
     return std::format("{} Did you mean '{}'?", message, bestMatch);
}

static bool HasBinaryOperands(const NodePointer& left, const NodePointer& right, const ecpps::Token& operation,
                              auto& diagnostics, const std::size_t diagnosticsBefore)
{
     if (left != nullptr && right != nullptr) return true;
     if (diagnostics.size() == diagnosticsBefore)
     {
          const auto* missing = left == nullptr ? "before" : "after";
          ReportSyntaxError(diagnostics, std::format("Expected an expression {} '{}'.", missing, operation.ToString()),
                            operation.location);
     }
     return false;
}

std::vector<NodePointer> ecpps::ast::AST::Parse(ASTContext& context)
{
     const trace::Scope scope{"translation unit", TraceDetail()};
     const trace::ProductionGuard production{this, __func__, _position};
     std::vector<NodePointer> nodes{};

     for (trace::ProgressGuard progress; !this->AtEnd();) // declaration-seq
     {
          progress.Check(_position, __func__);
          const auto before = CurrentPosition();
          auto node = this->ParseDeclaration(context);
          if (node != nullptr) nodes.push_back(std::move(node));
          else if (CurrentPosition() == before)
               Advance(); // stray '}' etc.
     }

     CheckTrigger(ICEStage::AST);
     return nodes;
}

std::unique_ptr<ecpps::ast::IdentifierNode, ecpps::ast::ASTDeleter> ecpps::ast::AST::ParseIdentifier(
     ASTContext& context)
{
     const trace::ProductionGuard production{this, __func__, _position};
     if (Peek().type != TokenType::Identifier) return nullptr;
     const auto& identifier = Peek();
     Advance();
     runtime_assert(std::holds_alternative<InternedString>(identifier.value), "Identifier was not an identifier");
     return std::unique_ptr<IdentifierNode, ecpps::ast::ASTDeleter>(
          new (context) IdentifierNode(std::get<InternedString>(identifier.value), identifier.location));
}

NodePointer ecpps::ast::AST::ParseSimpleTypeSpecifier(ASTContext& context, bool isConst, bool isVolatile)
{
     const trace::ProductionGuard production{this, __func__, _position};
     auto source = Peek().location;

     if (Peek().type == TokenType::Keyword &&
         std::ranges::contains(SimpleTypes, std::get<InternedString>(Peek().value).View()))
     {
          source.endPosition = Peek().location.endPosition;
          Advance();
          return std::unique_ptr<BasicType, ecpps::ast::ASTDeleter>(
               new (context) BasicType(std::get<InternedString>(Peek(-1).value), source, isConst, isVolatile));
     }
     const auto& peek = Peek();
     ReportSyntaxError(this->_diagnostics.get().diagnosticsList, ExpectedTokenMessage("a simple type specifier", peek),
                       peek.location);
     Advance();
     return nullptr;
}

NodePointer ecpps::ast::AST::ParseNamedType(ASTContext& context, bool isConst, bool isVolatile, bool hasTypename)
{
     const trace::ProductionGuard production{this, __func__, _position};
     const auto source = Peek().location;
     auto name = ParseIdExpression(context);

     if (name == nullptr) return nullptr;

     for (trace::ProgressGuard progress; !AtEnd() && Peek().type == TokenType::Keyword;)
     {
          progress.Check(_position, __func__);
          if (Peek().AsKeyword() == "const") isConst = true;
          else if (Peek().AsKeyword() == "volatile")
               isVolatile = true;
          else
               break;
          Advance();
     }

     const auto toType = [&](NodePointer part, bool addConst, bool addVolatile) -> NodePointer
     {
          if (const auto* id = dynamic_cast<const IdentifierNode*>(part.get()))
               return NodePointer{new (context) BasicType(id->Value(), id->Source(), addConst, addVolatile)};
          if (auto* templateId = dynamic_cast<SimpleTemplateIdNode*>(part.get()))
          {
               templateId->isConst = addConst;
               templateId->isVolatile = addVolatile;
          }
          return part;
     };

     if (auto* qualified = dynamic_cast<QualifiedIdNode*>(name.get()))
     {
          auto parts = std::move(*qualified).TakePath();
          auto final = toType(std::move(parts.back()), isConst, isVolatile);
          parts.pop_back();
          SBOVector<QualifiedType::Section> sections;
          for (auto& part : parts) sections.EmplaceBack(toType(std::move(part), false, false), false);
          return NodePointer{new (context) QualifiedType(std::move(sections), std::move(final), source)};
     }

     if (!hasTypename) return toType(std::move(name), isConst, isVolatile);

     this->_diagnostics.get().diagnosticsList.push_back(
          std::make_unique<diagnostics::SyntaxError>("Expected a qualified name after 'typename'", source));
     return nullptr;
}

ecpps::ast::ASTExpected ecpps::ast::AST::ParseTypeId(ASTContext& context, bool typeOnly)
{
     const trace::Scope scope{"type", TraceDetail()};
     const trace::ProductionGuard production{this, __func__, _position};
     auto source = this->Peek().location;

     auto parseCV = [this, routine = std::string_view{__func__}]
     {
          bool isConst = false;
          bool isVolatile = false;

          for (trace::ProgressGuard progress; Peek().type == TokenType::Keyword;)
          {
               progress.Check(_position, routine);
               const auto& kw = std::get<InternedString>(Peek().value);
               if (kw == "const")
               {
                    isConst = true;
                    Advance();
               }
               else if (kw == "volatile")
               {
                    isVolatile = true;
                    Advance();
               }
               else
               {
                    break;
               }
          }

          return std::pair{isConst, isVolatile};
     };

     auto [leadConst, leadVolatile] = parseCV();

     NodePointer type = nullptr;
     const bool hasTypename = Peek().type == TokenType::Keyword && Peek().AsKeyword() == "typename";
     if (hasTypename) Advance();

     if (!hasTypename && Peek().type == TokenType::Keyword &&
         std::ranges::contains(SimpleTypes, std::get<InternedString>(Peek().value).View()))
     {
          std::vector<InternedString> typeWords;
          while (Peek().type == TokenType::Keyword &&
                 std::ranges::contains(SimpleTypes, std::get<InternedString>(Peek().value).View()))
          {
               typeWords.push_back(std::get<InternedString>(Peek().value));
               Advance();
          }

          InternedString combinedType = CombineTypeWords(typeWords, context);

          type = std::unique_ptr<BasicType, ecpps::ast::ASTDeleter>(
               new (context) BasicType(combinedType, source, leadConst, leadVolatile));
     }
     else if (hasTypename || Peek().type == TokenType::Identifier || IsOperatorToken(Peek(), "::"))
     {
          if (!hasTypename && !typeOnly && IsOperatorToken(Peek(1), "::") &&
              std::ranges::contains(this->_templateTypeParameters, Peek().AsIdentifier()))
          {
               this->_diagnostics.get().diagnosticsList.push_back(std::make_unique<diagnostics::SyntaxError>(
                    "Dependent qualified type name requires 'typename'!", Peek().location));
               return ASTExpected{nullptr};
          }
          type = ParseNamedType(context, leadConst, leadVolatile, hasTypename);
     }
     else if (type == nullptr)
     {
          type = ParseSimpleTypeSpecifier(context, leadConst, leadVolatile);
     }

     if (type == nullptr) return ASTExpected{std::move(type)};

     if (Peek().type == TokenType::LeftBracket)
     {
          std::vector<NodePointer> bounds;
          while (Match(TokenType::LeftBracket))
          {
               NodePointer bound;
               if (Peek().type != TokenType::RightBracket)
               {
                    bound = ParseConditionalExpression(context);
                    if (bound == nullptr) return ASTExpected{nullptr};
               }
               if (!Match(TokenType::RightBracket)) return ASTExpected{nullptr};
               source.endPosition = Peek(-1).location.endPosition;
               bounds.push_back(std::move(bound));
          }
          for (auto& bound : bounds | std::views::reverse)
               type = std::unique_ptr<ArrayType, ASTDeleter>(new (context)
                                                                  ArrayType(std::move(type), std::move(bound), source));
     }

     for (trace::ProgressGuard progress; true;)
     {
          progress.Check(_position, __func__);
          if (IsOperatorToken(Peek(), "*"))
          {
               Advance();
               auto [isConst, isVolatile] = parseCV();
               source.endPosition = Peek(-1).location.endPosition;
               type = std::unique_ptr<PointerType, ASTDeleter>(
                    new (context) PointerType(std::move(type), isConst, isVolatile, source));
          }
          else if (IsOperatorToken(Peek(), "&"))
          {
               Advance();
               source.endPosition = Peek(-1).location.endPosition;
               type = std::unique_ptr<ReferenceType, ASTDeleter>(
                    new (context) ReferenceType(std::move(type), ReferenceType::Kind::LValue, source));
          }
          else if (IsOperatorToken(Peek(), "&&"))
          {
               Advance();
               source.endPosition = Peek(-1).location.endPosition;
               type = std::unique_ptr<ReferenceType, ASTDeleter>(
                    new (context) ReferenceType(std::move(type), ReferenceType::Kind::RValue, source));
          }
          else
          {
               auto [isConst, isVolatile] = parseCV();
               if (isConst || isVolatile)
               {
                    if (auto* const basicType = dynamic_cast<BasicType*>(type.get()); basicType != nullptr)
                    {
                         if (isConst) basicType->SetConst(true);
                         if (isVolatile) basicType->SetVolatile(true);
                    }
                    else if (auto* const pointerType = dynamic_cast<PointerType*>(type.get()); pointerType != nullptr)
                    {
                         if (isConst) pointerType->SetConst(true);
                         if (isVolatile) pointerType->SetVolatile(true);
                    }
                    else if (auto* const classType = dynamic_cast<ClassType*>(type.get()); classType != nullptr)
                    {
                         if (isConst) classType->SetConst(true);
                         if (isVolatile) classType->SetVolatile(true);
                    }
                    else
                    {
                         const auto* qualified = dynamic_cast<const QualifiedType*>(type.get());
                         auto* name = qualified != nullptr ? qualified->UnqualifiedType().get() : type.get();
                         if (auto* templateId = dynamic_cast<SimpleTemplateIdNode*>(name))
                         {
                              templateId->isConst = templateId->isConst || isConst;
                              templateId->isVolatile = templateId->isVolatile || isVolatile;
                         }
                    }
               }
               else
               {
                    break;
               }
          }
     }

     return ASTExpected{std::move(type)};
}

NodePointer ecpps::ast::AST::ParseDeclaration(ASTContext& context)
{
     const trace::ProductionGuard production{this, __func__, _position};
     // TODO: special-declaration

     const auto start = Peek();
     const auto diagnosticsBefore = this->_diagnostics.get().diagnosticsList.size();
     auto node = ParseNameDeclaration(context);

     if (node == nullptr && start.type != TokenType::SemiColon &&
         this->_diagnostics.get().diagnosticsList.size() == diagnosticsBefore)
          ReportSyntaxError(this->_diagnostics.get().diagnosticsList, ExpectedTokenMessage("a declaration", start),
                            start.location);

     if (node == nullptr && this->_diagnostics.get().diagnosticsList.size() > diagnosticsBefore) SynchroniseMember();

     return node;
}

NodePointer ecpps::ast::AST::ParseBlockDeclaration(ASTContext& context)
{
     const trace::ProductionGuard production{this, __func__, _position};
     Location source = Peek().location;

     if (Match(TokenType::SemiColon)) return nullptr; // empty-declaration
     if (Peek().type == TokenType::Keyword)
     {
          runtime_assert(std::holds_alternative<InternedString>(Peek().value), "Keyword was not an identifier");
          const auto& keyword = std::get<InternedString>(Peek().value);

          if (keyword == "namespace")
          {
               Advance();
               auto namespaceDetail = TraceDetail();
               auto name = ParseIdentifier(context);
               if (name) namespaceDetail.label = name->Value().View();
               const trace::Scope namespaceScope{"namespace", std::move(namespaceDetail)};

               if (name != nullptr && Peek().type == TokenType::Operator &&
                   std::get<InternedString>(Peek().value) == "=")
               {
                    Advance();
                    SBOVector<std::unique_ptr<IdentifierNode, ecpps::ast::ASTDeleter>> aliased{};
                    for (trace::ProgressGuard progress; !AtEnd();)
                    {
                         progress.Check(_position, __func__);
                         auto nested = ParseIdentifier(context);
                         if (nested == nullptr)
                         {
                              ReportSyntaxError(this->_diagnostics.get().diagnosticsList,
                                                ExpectedTokenMessage("an identifier in the namespace alias", Peek()),
                                                Peek().location);
                              return nullptr;
                         }
                         aliased.Push(std::move(nested));
                         if (Peek().type != TokenType::Operator || std::get<InternedString>(Peek().value) != "::")
                              break;
                         Advance(); // eat ::
                    }
                    if (!Match(TokenType::SemiColon))
                    {
                         ReportSyntaxError(this->_diagnostics.get().diagnosticsList,
                                           ExpectedTokenMessage("';' after the namespace alias", Peek()),
                                           Peek().location);
                         return nullptr;
                    }
                    source.endPosition = Peek(-1).location.endPosition;
                    return std::unique_ptr<NamespaceAliasNode, ecpps::ast::ASTDeleter>(
                         new (context) NamespaceAliasNode(std::move(name), std::move(aliased), source));
               }
               std::vector<std::pair<std::unique_ptr<IdentifierNode, ecpps::ast::ASTDeleter>, bool>> nestedNames;
               nestedNames.emplace_back(std::move(name), false);

               for (trace::ProgressGuard progress;
                    Peek().type == TokenType::Operator && std::get<InternedString>(Peek().value) == "::";)
               {
                    progress.Check(_position, __func__);
                    Advance(); // eat ::
                    auto nestedName = ParseIdentifier(context);
                    if (nestedName == nullptr)
                    {
                         this->_diagnostics.get().diagnosticsList.push_back(std::make_unique<diagnostics::SyntaxError>(
                              "Expected identifier in nested namespace declaration", Peek().location));
                         return nullptr;
                    }
                    nestedNames.emplace_back(std::move(nestedName), false);
               }

               if (Peek().type == TokenType::LeftBrace)
               {
                    Advance(); // {
                    SBOVector<NodePointer> declarations{};

                    for (trace::ProgressGuard progress; !AtEnd() && Peek().type != TokenType::RightBrace;)
                    {
                         progress.Check(_position, __func__);
                         const auto before = CurrentPosition();
                         auto decl = ParseDeclaration(context);
                         if (decl != nullptr) declarations.Push(std::move(decl));
                         else if (CurrentPosition() == before)
                              Advance();
                    }

                    if (!Match(TokenType::RightBrace))
                    {
                         this->_diagnostics.get().diagnosticsList.push_back(std::make_unique<diagnostics::SyntaxError>(
                              "Expected '}' at end of namespace definition", Peek().location));
                         return nullptr;
                    }

                    source.endPosition = Peek(-1).location.endPosition;

                    auto back = std::move(nestedNames.back());
                    nestedNames.pop_back();
                    std::unique_ptr<NamespaceNode, ecpps::ast::ASTDeleter> currentNode =
                         std::unique_ptr<NamespaceNode, ecpps::ast::ASTDeleter>(
                              new (context) NamespaceNode(std::move(back.first), std::move(declarations), source));
                    for (auto& nestedName : std::ranges::reverse_view(nestedNames) | std::views::keys)
                    {
                         SBOVector<NodePointer> decls{};
                         decls.Push(std::move(currentNode));
                         currentNode = std::unique_ptr<NamespaceNode, ecpps::ast::ASTDeleter>(
                              new (context) NamespaceNode(std::move(nestedName), std::move(decls), source));
                    }
                    return currentNode;
               }
          }
          else if (keyword == "using")
               return ParseUsingDeclaration(context);
          else if (keyword == "static_assert")
               return ParseStaticAssertDeclaration(context);
     }

     return ParseSimpleDeclaration(context);
}

NodePointer ecpps::ast::AST::ParseUsingDeclaration(ASTContext& context)
{
     const trace::Scope scope{"using declaration", TraceDetail()};
     const trace::ProductionGuard production{this, __func__, _position};
     Location source = Peek().location;
     Advance(); // using

     if (Peek().type != TokenType::Identifier || !IsOperatorToken(Peek(1), "="))
     {
          auto targetName = ParseIdExpression(context);
          const auto* qualifiedName = dynamic_cast<const QualifiedIdNode*>(targetName.get());
          if (targetName == nullptr || qualifiedName == nullptr || qualifiedName->Path().size() < 2 ||
              dynamic_cast<const IdentifierNode*>(qualifiedName->Path().back().get()) == nullptr)
          {
               this->_diagnostics.get().diagnosticsList.push_back(std::make_unique<diagnostics::SyntaxError>(
                    "Expected a qualified name in using-declaration", Peek().location));
               return nullptr;
          }
          if (!Match(TokenType::SemiColon))
          {
               this->_diagnostics.get().diagnosticsList.push_back(std::make_unique<diagnostics::SyntaxError>(
                    "Expected ';' at end of using-declaration", Peek().location));
               return nullptr;
          }

          source.endPosition = Peek(-1).location.endPosition;
          return std::unique_ptr<UsingDeclarationNode, ecpps::ast::ASTDeleter>(
               new (context) UsingDeclarationNode(std::move(targetName), source));
     }

     auto aliasName = ParseIdentifier(context);
     if (aliasName == nullptr)
     {
          this->_diagnostics.get().diagnosticsList.push_back(
               std::make_unique<diagnostics::SyntaxError>("Expected identifier after 'using'", Peek().location));
          return nullptr;
     }

     Advance(); // =
     auto targetType = ParseTypeId(context, true);
     if (!targetType.WasSuccessful() || targetType.value == nullptr) return nullptr;

     if (!Match(TokenType::SemiColon))
     {
          this->_diagnostics.get().diagnosticsList.push_back(std::make_unique<diagnostics::SyntaxError>(
               "Expected ';' at end of using alias-declaration", Peek().location));
          return nullptr;
     }

     source.endPosition = Peek(-1).location.endPosition;
     return std::unique_ptr<TypeAliasNode, ecpps::ast::ASTDeleter>(
          new (context) TypeAliasNode(std::move(aliasName), std::move(targetType.value), source));
}

NodePointer ecpps::ast::AST::ParseNameDeclaration(ASTContext& context)
{
     const trace::ProductionGuard production{this, __func__, _position};
     if (Match(TokenType::SemiColon)) return nullptr; // empty-declaration
     if (Peek().type == TokenType::Keyword && Peek().AsKeyword() == "template")
          return ParseTemplateDeclaration(context);

     if (Peek().type == TokenType::Keyword && std::holds_alternative<InternedString>(Peek().value))
     {
          const auto& keyword = std::get<InternedString>(Peek().value);

          if (keyword == "using" || keyword == "namespace" || keyword == "static_assert")
          {
               return ParseBlockDeclaration(context);
          }

          if (keyword == "extern" && Peek(1).type == TokenType::Literal &&
              std::holds_alternative<StringLiteral>(Peek(1).value) && Peek(2).type == TokenType::LeftBrace)
               return ParseLinkageSpecification(context);

          if (keyword == "typedef" || keyword == "friend" || keyword == "thread_local" || keyword == "mutable" ||
              keyword == "class" || keyword == "struct" || keyword == "union")
               return ParseSimpleDeclaration(context);
     }

     return ParseFunctionDefinition(context);
}

NodePointer ecpps::ast::AST::ParseLinkageSpecification(ASTContext& context)
{
     const trace::Scope scope{"linkage specification", TraceDetail()};
     const trace::ProductionGuard production{this, __func__, _position};
     auto source = Peek().location;
     Advance(); // extern
     if (Peek().type != TokenType::Literal || !std::holds_alternative<StringLiteral>(Peek().value))
     {
          ReportSyntaxError(this->_diagnostics.get().diagnosticsList,
                            ExpectedTokenMessage("a language string after 'extern'", Peek()), Peek().location);
          return nullptr;
     }

     const auto language = std::get<StringLiteral>(Peek().value).value;
     Advance();
     if (!Match(TokenType::LeftBrace))
     {
          ReportSyntaxError(this->_diagnostics.get().diagnosticsList,
                            ExpectedTokenMessage("'{' after a language string", Peek()), Peek().location);
          return nullptr;
     }

     SBOVector<NodePointer> declarations{};
     for (trace::ProgressGuard progress; !AtEnd() && Peek().type != TokenType::RightBrace;)
     {
          progress.Check(_position, __func__);
          const auto before = CurrentPosition();
          auto declaration = ParseDeclaration(context);
          if (declaration != nullptr) declarations.Push(std::move(declaration));
          else if (CurrentPosition() == before)
               Advance();
     }
     if (!Match(TokenType::RightBrace))
     {
          ReportSyntaxError(this->_diagnostics.get().diagnosticsList,
                            ExpectedTokenMessage("'}' at end of linkage specification", Peek()), Peek().location);
          return nullptr;
     }

     source.endPosition = Peek(-1).location.endPosition;
     return std::unique_ptr<LinkageSpecificationNode, ASTDeleter>(
          new (context) LinkageSpecificationNode(language, std::move(declarations), source));
}

static const ecpps::ast::Node* TerminalId(const NodePointer& name)
{
     if (const auto* qualified = dynamic_cast<const ecpps::ast::QualifiedIdNode*>(name.get()))
          return qualified->Path().back().get();
     return name.get();
}

static bool IsPartialSpecialisation(const NodePointer& declaration)
{
     using namespace ecpps::ast;
     const auto* type = declaration.get();
     if (const auto* variable = dynamic_cast<const VariableDeclarationNode*>(type))
          return variable->Declarators().size() == 1 &&
                 dynamic_cast<const SimpleTemplateIdNode*>(TerminalId(variable->Declarators().front().name)) != nullptr;
     if (const auto* member = dynamic_cast<const MemberDeclarationNode*>(type))
     {
          if (!member->Declarators().empty())
          {
               const auto& declarator = member->Declarators().front();
               return !declarator.IsFunction() &&
                      dynamic_cast<const SimpleTemplateIdNode*>(TerminalId(declarator.declaredIdExpression)) != nullptr;
          }
          type = member->Specifiers().definingTypeSpecifier.get();
     }
     const auto* classType = dynamic_cast<const ClassType*>(type);
     return classType != nullptr &&
            dynamic_cast<const SimpleTemplateIdNode*>(TerminalId(classType->DeclaredId())) != nullptr;
}

NodePointer ecpps::ast::AST::ParseTemplateDeclaration(ASTContext& context, bool isMember)
{
     const trace::Scope scope{"template declaration", TraceDetail()};
     const trace::ProductionGuard production{this, __func__, _position};
     auto source = Peek().location;

     auto head = ParseTemplateHead(context);
     const auto templateParameterCount = this->_templateTypeParameters.size();
     for (const auto& parameter : head.parameters)
     {
          const auto* typeParameter = std::get_if<TemplateTypeParameter>(&parameter);
          const auto* name =
               typeParameter == nullptr ? nullptr : dynamic_cast<const IdentifierNode*>(typeParameter->name.get());
          if (name != nullptr) this->_templateTypeParameters.push_back(name->Value());
     }
     if (AtEnd() || Peek().type == TokenType::SemiColon || Peek().type == TokenType::RightBrace)
     {
          this->_templateTypeParameters.resize(templateParameterCount);
          this->_diagnostics.get().diagnosticsList.push_back(
               std::make_unique<diagnostics::SyntaxError>("Expected a declaration after template head", source));
          return nullptr;
     }
     auto declaration = isMember ? ParseMemberDeclaration(context) : ParseNameDeclaration(context);
     this->_templateTypeParameters.resize(templateParameterCount);

     if (declaration == nullptr) return nullptr;
     source.endPosition = Peek(-1).location.endPosition;
     if (head.isExplicitSpecialisation)
          return NodePointer(new (context) ExplicitSpecialisationNode(std::move(head), std::move(declaration), source));

     const auto hasFunctionTemplateId = [](const Node* node)
     {
          if (const auto* body = dynamic_cast<const FunctionDefinitionNode*>(node))
               return dynamic_cast<const SimpleTemplateIdNode*>(TerminalId(body->Signature().name)) != nullptr;
          if (const auto* prototype = dynamic_cast<const FunctionDeclarationNode*>(node))
               return dynamic_cast<const SimpleTemplateIdNode*>(TerminalId(prototype->Signature().name)) != nullptr;
          if (const auto* member = dynamic_cast<const MemberDeclarationNode*>(node);
              member && !member->Declarators().empty())
          {
               const auto& item = member->Declarators().front();
               return item.IsFunction() &&
                      dynamic_cast<const SimpleTemplateIdNode*>(TerminalId(item.declaredIdExpression)) != nullptr;
          }
          return false;
     };
     if (hasFunctionTemplateId(declaration.get()))
     {
          this->_diagnostics.get().diagnosticsList.push_back(std::make_unique<diagnostics::SyntaxError>(
               "Function templates cannot be partially specialised", source));
          return nullptr;
     }
     if (!head.hasError && IsPartialSpecialisation(declaration))
          return NodePointer(new (context) PartialSpecialisationNode(std::move(head), std::move(declaration), source));
     return std::unique_ptr<TemplateNode, ecpps::ast::ASTDeleter>(
          new (context) TemplateNode(std::move(head), std::move(declaration), source));
}

ecpps::ast::TemplateParameter ecpps::ast::AST::ParseTemplateParameter([[maybe_unused]] ASTContext& context)
{
     const trace::Scope scope{"template parameter", TraceDetail()};
     const trace::ProductionGuard production{this, __func__, _position};
     if (Peek().type == TokenType::Keyword && (Peek().AsKeyword() == "typename" || Peek().AsKeyword() == "class"))
     {
          Advance();
          const bool isVariadic = IsOperatorToken(Peek(), "...");
          if (isVariadic) Advance();
          auto identifier = ParseIdentifier(context);
          if (IsOperatorToken(Peek(), "..."))
          {
               this->_diagnostics.get().diagnosticsList.push_back(std::make_unique<diagnostics::SyntaxError>(
                    "A type template parameter pack uses an ellipsis before its identifier", Peek().location));
               Advance();
          }
          return TemplateTypeParameter{
               .name = std::move(identifier),
               .defaultValue = nullptr,
               .isVariadic = isVariadic,
          };
     }
     // TODO: C++ed8
     return ParseFunctionParameter(context);
}
ecpps::ast::TemplateHead ecpps::ast::AST::ParseTemplateHead(ASTContext& context)
{
     const trace::ProductionGuard production{this, __func__, _position};
     runtime_assert(Peek().type == TokenType::Keyword && Peek().AsKeyword() == "template",
                    "Expected 'template' in a template-head");
     Advance(); // template
     if (Peek().type != TokenType::Operator || Peek().AsOperator() != "<")
     {
          this->_diagnostics.get().diagnosticsList.push_back(
               std::make_unique<diagnostics::SyntaxError>("Expected '<' in a template-head", Peek().location));
          return TemplateHead::ErrorHead(); // TODO: Attempt to recover
     }
     Advance(); // <
     TemplateHead head{};

     if (Peek().type == TokenType::Operator && Peek().AsOperator() == ">")
     {
          Advance();
          head.isExplicitSpecialisation = true;
          return head;
     }

     // clang-format off
     do
     {
          head.parameters.emplace_back(ParseTemplateParameter(context));
          // clang-format on
     } while (IsOperatorToken(Peek(), ",") && (Advance(), true));
     if (Peek().type != TokenType::Operator || Peek().AsOperator() != ">")
     {
          this->_diagnostics.get().diagnosticsList.push_back(
               std::make_unique<diagnostics::SyntaxError>("Expected '>' in a template-head", Peek().location));
          return TemplateHead::ErrorHead(std::move(head)); // TODO: Attempt to recover
     }
     Advance(); // >
     return head;
}

NodePointer ecpps::ast::AST::ParseClassDeclaration(ASTContext& context, bool isConst, bool isVolatile)
{
     const trace::ProductionGuard production{this, __func__, _position};
     auto source = Peek().location;

     runtime_assert(Peek().type == TokenType::Keyword, "Cannot parse a non-keyword as a class-key");
     const auto& classKeyString = Peek().AsKeyword();
     Advance();
     ClassKey key{};
     if (classKeyString == "class") key = ClassKey::Class;
     else if (classKeyString == "struct")
          key = ClassKey::Struct;
     else if (classKeyString == "union")
          key = ClassKey::Union;
     // TODO: Attributes
     if (Peek().type != TokenType::Identifier && !IsOperatorToken(Peek(), "::"))
     {
          this->_diagnostics.get().diagnosticsList.push_back(
               std::make_unique<diagnostics::SyntaxError>("Expected a class name", Peek().location));
          return nullptr;
     }
     auto name = ParseIdExpression(context);
     if (!name) return nullptr;
     if (IsOperatorToken(Peek(), "<"))
     {
          this->_diagnostics.get().diagnosticsList.push_back(
               std::make_unique<diagnostics::SyntaxError>("Invalid class template argument list", Peek().location));
          return nullptr;
     }
     const auto* terminal = TerminalId(name);
     const auto* id = dynamic_cast<const SimpleTemplateIdNode*>(terminal);
     const auto className = id ? id->Value() : dynamic_cast<const IdentifierNode&>(*terminal).Value();
     auto classDetail = TraceDetail();
     classDetail.label = className.View();
     const trace::Scope classScope{"class", std::move(classDetail)};
     std::vector<ClassBaseClause> bases{};
     if (Match(TokenType::Colon))
     {
          for (trace::ProgressGuard progress; true;)
          {
               progress.Check(_position, __func__);
               AccessSpecifier accessSpecifier =
                    key == ClassKey::Class ? AccessSpecifier::Private : AccessSpecifier::Public;
               bool baseAccessHasBeenSet = false;
               bool isVirtual = false;

               for (trace::ProgressGuard specifierProgress; Peek().type == TokenType::Keyword;)
               {
                    specifierProgress.Check(_position, __func__);
                    const auto& keyword = Peek().AsKeyword();
                    if (keyword == "public")
                    {
                         if (baseAccessHasBeenSet)
                         {
                              this->_diagnostics.get().diagnosticsList.push_back(
                                   std::make_unique<diagnostics::SyntaxError>(
                                        "A base-specifier cannot have more than one access specifier.",
                                        Peek().location));
                         }
                         accessSpecifier = AccessSpecifier::Public;
                         baseAccessHasBeenSet = true;
                         Advance();
                         continue;
                    }
                    if (keyword == "private")
                    {
                         if (baseAccessHasBeenSet)
                         {
                              this->_diagnostics.get().diagnosticsList.push_back(
                                   std::make_unique<diagnostics::SyntaxError>(
                                        "A base-specifier cannot have more than one access specifier.",
                                        Peek().location));
                         }
                         accessSpecifier = AccessSpecifier::Private;
                         baseAccessHasBeenSet = true;
                         Advance();
                         continue;
                    }
                    if (keyword == "protected")
                    {
                         if (baseAccessHasBeenSet)
                         {
                              this->_diagnostics.get().diagnosticsList.push_back(
                                   std::make_unique<diagnostics::SyntaxError>(
                                        "A base-specifier cannot have more than one access specifier.",
                                        Peek().location));
                         }
                         accessSpecifier = AccessSpecifier::Protected;
                         baseAccessHasBeenSet = true;
                         Advance();
                         continue;
                    }
                    if (keyword == "virtual")
                    {
                         if (isVirtual)
                         {
                              this->_diagnostics.get().diagnosticsList.push_back(
                                   std::make_unique<diagnostics::SyntaxError>(
                                        "The 'virtual' specifier can appear only once in a base-specifier.",
                                        Peek().location));
                         }
                         isVirtual = true;
                         Advance();
                         continue;
                    }
                    break;
               }

               NodePointer base = nullptr;
               if (Peek().type == TokenType::Keyword && Peek().AsKeyword() == "typename")
               {
                    this->_diagnostics.get().diagnosticsList.push_back(std::make_unique<diagnostics::SyntaxError>(
                         "Expected a class-or-decltype in the base-specifier.", Peek().location));
               }
               else
               {
                    base = ParseClassOrDecltype(context);
               }
               if (base == nullptr)
               {
                    while (!AtEnd() && Peek().type != TokenType::LeftBrace && Peek().type != TokenType::SemiColon &&
                           (Peek().type != TokenType::Operator || Peek().AsOperator() != ","))
                    {
                         Advance();
                    }
                    if (Peek().type == TokenType::Operator && Peek().AsOperator() == ",")
                    {
                         Advance();
                         continue;
                    }
                    break;
               }
               if (!AtEnd() && Peek().type != TokenType::LeftBrace && Peek().type != TokenType::SemiColon &&
                   (Peek().type != TokenType::Operator || Peek().AsOperator() != ","))
               {
                    this->_diagnostics.get().diagnosticsList.push_back(std::make_unique<diagnostics::SyntaxError>(
                         "Expected ',' or '{' after base-specifier", Peek().location));
                    while (!AtEnd() && Peek().type != TokenType::LeftBrace && Peek().type != TokenType::SemiColon &&
                           (Peek().type != TokenType::Operator || Peek().AsOperator() != ","))
                    {
                         Advance();
                    }
                    if (Peek().type == TokenType::Operator && Peek().AsOperator() == ",")
                    {
                         Advance();
                         continue;
                    }
                    break;
               }
               bases.emplace_back(accessSpecifier, std::move(base), isVirtual);
               if (Peek().type != TokenType::Operator || Peek().AsOperator() != ",") break;
               Advance(); // ,
          }
     }
     if (!Match(TokenType::LeftBrace))
     {
          source.endPosition = Peek().location.endPosition;
          if (!bases.empty())
          {
               this->_diagnostics.get().diagnosticsList.push_back(std::make_unique<diagnostics::SyntaxError>(
                    "Base classes are only allowed on class definitions.", source));
          }

          return std::unique_ptr<ClassType, ecpps::ast::ASTDeleter>(
               new (context) ClassType(className, key, isConst, isVolatile, source, std::move(name)));
     }
     std::vector<NodePointer> body{};
     for (trace::ProgressGuard progress; !AtEnd() && Peek().type != TokenType::RightBrace;)
     {
          progress.Check(_position, __func__);
          const auto before = CurrentPosition();
          const auto diagnosticsBefore = this->_diagnostics.get().diagnosticsList.size();
          const auto start = Peek();
          auto member = ParseMemberSpecification(context);
          if (member != nullptr) body.push_back(std::move(member));
          else if (start.type != TokenType::SemiColon &&
                   this->_diagnostics.get().diagnosticsList.size() == diagnosticsBefore)
               ReportSyntaxError(this->_diagnostics.get().diagnosticsList,
                                 ExpectedTokenMessage("a member declaration", start), start.location);

          if (CurrentPosition() == before && !AtEnd()) Advance();
     }
     if (!Match(TokenType::RightBrace))
     {
          if (AtEnd())
          {
               this->_diagnostics.get().diagnosticsList.push_back(std::make_unique<diagnostics::SyntaxError>(
                    "Expected '}' after the class definition.", Peek().location));
          }
          return nullptr;
     }
     source.endPosition = Peek(-1).location.endPosition;
     if (Peek().type != TokenType::SemiColon)
          this->_diagnostics.get().diagnosticsList.push_back(
               std::make_unique<diagnostics::SyntaxError>("Expected ';' after the class definition.", Peek().location));

     return std::unique_ptr<ClassDefNode, ecpps::ast::ASTDeleter>(new (context) ClassDefNode(
          className, key, std::move(body), isConst, isVolatile, source, std::move(bases), std::move(name)));
}

NodePointer ecpps::ast::AST::ParseFunctionDefinition(ASTContext& context)
{
     const trace::ProductionGuard production{this, __func__, _position};
     const auto declarationStart = CurrentPosition();
     const auto diagnosticsStart = this->_diagnostics.get().diagnosticsList.size();
     auto source = Peek().location;

     if (Peek().type == TokenType::Keyword && std::holds_alternative<InternedString>(Peek().value))
     {
          const auto& keyword = std::get<InternedString>(Peek().value);
          if (keyword == "using" || keyword == "typedef" || keyword == "namespace")
          {
               if (keyword == "using" || keyword == "namespace") return ParseBlockDeclaration(context);

               return ParseSimpleDeclaration(context);
          }
     }

     const auto fallBackToSimpleDeclaration = [&] -> NodePointer
     {
          auto& list = this->_diagnostics.get().diagnosticsList;
          list.erase(list.begin() + static_cast<std::ptrdiff_t>(diagnosticsStart), list.end());
          SetPosition(declarationStart);
          return ParseSimpleDeclaration(context);
     };

     auto parsedAttributes = ParseAttributeSpecifierSeq(context);
     SBOVector<std::unique_ptr<AttributeNode, ASTDeleter>> attributes{};
     attributes.Reserve(parsedAttributes.size());
     for (auto& attribute : parsedAttributes) attributes.Push(std::move(attribute));

     const bool isInlineConstructor = Peek().type == TokenType::Keyword && Peek().AsKeyword() == "inline";
     const std::ptrdiff_t constructorNameOffset = isInlineConstructor ? 1 : 0;
     std::ptrdiff_t constructorPathOffset = constructorNameOffset;
     if (IsOperatorToken(Peek(constructorPathOffset), "::")) constructorPathOffset++;
     std::vector<std::string> constructorPath{};
     while (Peek(constructorPathOffset).type == TokenType::Identifier)
     {
          constructorPath.emplace_back(Peek(constructorPathOffset).AsIdentifier().View());
          constructorPathOffset++;
          if (IsOperatorToken(Peek(constructorPathOffset), "<"))
          {
               int depth = 1;
               constructorPathOffset++;
               while (depth > 0 &&
                      CurrentPosition() + static_cast<std::size_t>(constructorPathOffset) < this->_tokens.size())
               {
                    const auto& token = Peek(constructorPathOffset++);
                    if (IsOperatorToken(token, "<")) depth++;
                    if (IsOperatorToken(token, ">")) depth--;
                    if (IsOperatorToken(token, ">>")) depth -= 2;
                    if (token.type == TokenType::SemiColon) break;
               }
          }
          if (IsOperatorToken(Peek(constructorPathOffset), "::") &&
              IsOperatorToken(Peek(constructorPathOffset + 1), "~"))
          {
               constructorPathOffset += 2;
               continue;
          }
          if (!IsOperatorToken(Peek(constructorPathOffset), "::") ||
              Peek(constructorPathOffset + 1).type != TokenType::Identifier)
               break;
          constructorPathOffset++;
     }
     const bool isQualifiedConstructorDefinition =
          constructorPath.size() >= 2 && constructorPath.back() == constructorPath[constructorPath.size() - 2] &&
          Peek(constructorPathOffset).type == TokenType::LeftParenthesis;
     if (isQualifiedConstructorDefinition)
     {
          if (isInlineConstructor) Advance();
          NodePointer name = ParseDeclaratorId(context);
          auto parameters = ParseParametersAndQualifiers(context);
          if (name == nullptr || !parameters.has_value()) return nullptr;
          if (parameters->isConst || parameters->isVolatile || parameters->refQualifier != RefQualifier::None)
               this->_diagnostics.get().diagnosticsList.push_back(std::make_unique<diagnostics::SyntaxError>(
                    "A constructor cannot have cv-qualifiers or a ref-qualifier", parameters->location));
          SBOVector<NodePointer> body{};
          auto bodyKind = FunctionBodyKind::Block;

          std::vector<MemberInitialiser> memberInitialisers{};
          if (Peek().type == TokenType::Colon && !ParseCtorInitialiser(context, memberInitialisers)) return nullptr;

          if (Match(TokenType::LeftBrace))
          {
               std::vector<NodePointer> statements{};
               ParseBlockBody(context, statements);
               body.Reserve(statements.size());
               for (auto& statement : statements) body.Push(std::move(statement));
          }
          else if (IsOperatorToken(Peek(), "="))
          {
               Advance();
               if (Peek().type != TokenType::Keyword || Peek().AsKeyword() != "default")
               {
                    this->_diagnostics.get().diagnosticsList.push_back(std::make_unique<diagnostics::SyntaxError>(
                         "Expected 'default' after '=' in an out-of-class constructor definition", Peek().location));
                    return nullptr;
               }
               Advance();
               if (!Match(TokenType::SemiColon))
               {
                    this->_diagnostics.get().diagnosticsList.push_back(std::make_unique<diagnostics::SyntaxError>(
                         "Expected ';' after a defaulted constructor definition", Peek().location));
                    return nullptr;
               }
               bodyKind = FunctionBodyKind::Defaulted;
          }
          else
          {
               this->_diagnostics.get().diagnosticsList.push_back(std::make_unique<diagnostics::SyntaxError>(
                    "Expected a constructor body or '= default' after the declarator", Peek().location));
               return nullptr;
          }

          NodePointer voidType = std::unique_ptr<BasicType, ASTDeleter>(
               new (context) BasicType(context.Intern("void"), source, false, false));
          FunctionSignature signature{std::move(voidType),
                                      false,
                                      isInlineConstructor,
                                      ConstantExpressionSpecifier::None,
                                      std::move(attributes),
                                      std::move(name),
                                      abi::ABI::Current().DefaultCallingConventionName()};
          signature.parameters.parameters = std::move(parameters->parameters);
          signature.isVariadic = parameters->isVariadic;
          signature.noexceptSpecifier = std::move(parameters->noexceptSpecifier);
          source.endPosition = Peek(-1).location.endPosition;
          return std::unique_ptr<FunctionDefinitionNode, ASTDeleter>(new (context) FunctionDefinitionNode(
               std::move(signature), std::move(body), source, bodyKind, std::move(memberInitialisers)));
     }

     bool isExtern = false;
     std::optional<InternedString> externOptional = std::nullopt;
     for (trace::ProgressGuard progress; Peek().type == TokenType::Keyword;)
     {
          progress.Check(_position, __func__);
          const auto& keyword = std::get<InternedString>(Peek().value);
          if (keyword != "extern") break;

          Advance();
          isExtern = true;
          if (Peek().type == TokenType::Literal && std::holds_alternative<StringLiteral>(Peek().value))
          {
               externOptional = std::get<StringLiteral>(Peek().value).value;
               Advance();
          }
     }

     auto specifiers = ParseDeclSpecifiers(context);
     if (specifiers.definingTypeSpecifier == nullptr) return fallBackToSimpleDeclaration();

     abi::CallingConventionName callingConvention = abi::ABI::Current().DefaultCallingConventionName();
     if (Peek().type == TokenType::Keyword && std::get<InternedString>(Peek().value) == "__mscall")
     {
          Advance();
          callingConvention = abi::CallingConventionName::Microsoftx64;
     }

     auto functionDetail = TraceDetail();
     auto declarator = ParseDeclarator(context);
     if (!declarator.has_value()) return fallBackToSimpleDeclaration();
     if (!declarator->IsFunction()) return fallBackToSimpleDeclaration();
     if (const auto* id = dynamic_cast<const IdentifierNode*>(TerminalId(declarator->declaredIdExpression)))
          functionDetail.label = id->Value().View();
     const trace::Scope functionScope{"function", std::move(functionDetail)};

     if (declarator->nested != nullptr)
     {
          this->_diagnostics.get().diagnosticsList.push_back(std::make_unique<diagnostics::SyntaxError>(
               "Parenthesised declarators in function definitions are not yet supported", declarator->location));
          return nullptr;
     }

     auto& suffix = std::get<ParametersAndQualifiers>(declarator->suffixes.front());
     if ((suffix.isConst || suffix.isVolatile || suffix.refQualifier != RefQualifier::None) &&
         !dynamic_cast<const QualifiedIdNode*>(declarator->declaredIdExpression.get()))
          this->_diagnostics.get().diagnosticsList.push_back(std::make_unique<diagnostics::SyntaxError>(
               "A non-member function cannot have cv-qualifiers or a ref-qualifier", suffix.location));

     NodePointer type = std::move(specifiers.definingTypeSpecifier);
     if (suffix.trailingReturnType != nullptr) type = std::move(suffix.trailingReturnType);
     for (auto& op : declarator->ptrOperators)
     {
          switch (op.kind)
          {
          case PtrOperator::Kind::Pointer:
               type = std::unique_ptr<PointerType, ASTDeleter>(
                    new (context) PointerType(std::move(type), op.isConst, op.isVolatile, op.location));
               break;
          case PtrOperator::Kind::LValueReference:
               type = std::unique_ptr<ReferenceType, ASTDeleter>(
                    new (context) ReferenceType(std::move(type), ReferenceType::Kind::LValue, op.location));
               break;
          case PtrOperator::Kind::RValueReference:
               type = std::unique_ptr<ReferenceType, ASTDeleter>(
                    new (context) ReferenceType(std::move(type), ReferenceType::Kind::RValue, op.location));
               break;
          case PtrOperator::Kind::PointerToMember:
               this->_diagnostics.get().diagnosticsList.push_back(std::make_unique<diagnostics::SyntaxError>(
                    "Pointer-to-member return types are not yet supported", op.location));
               return nullptr;
          }
     }

     for (auto& attribute : declarator->attributes) attributes.Push(std::move(attribute));

     FunctionSignature signature{std::move(type),       specifiers.isFriend,
                                 specifiers.isInline,   specifiers.constexprSpecifier,
                                 std::move(attributes), std::move(declarator->declaredIdExpression),
                                 callingConvention};
     signature.isExtern = isExtern || (specifiers.storageSpecifier & StorageClassSpecifier::Extern);
     signature.externOptional = externOptional;
     signature.storageClassSpecifier = specifiers.storageSpecifier;
     signature.parameters.parameters = std::move(suffix.parameters);
     signature.isVariadic = suffix.isVariadic;
     signature.isConst = suffix.isConst;
     signature.isVolatile = suffix.isVolatile;
     signature.refQualifier = suffix.refQualifier;
     signature.noexceptSpecifier = std::move(suffix.noexceptSpecifier);

     bool isOverride = false;
     bool isFinal = false;
     const auto virtLocation = Peek().location;
     ParseVirtSpecifierSeq(isOverride, isFinal);
     if (isOverride || isFinal)
          this->_diagnostics.get().diagnosticsList.push_back(std::make_unique<diagnostics::SyntaxError>(
               "'override' and 'final' can only be used on virtual member functions", virtLocation));

     if (IsOperatorToken(Peek(), "=") && IsWord(Peek(1), "delete"))
     {
          Advance();                        // =
          Advance();                        // delete
          if (!Match(TokenType::SemiColon)) // TODO: = delete("reason") [P2573]
          {
               this->_diagnostics.get().diagnosticsList.push_back(
                    std::make_unique<diagnostics::SyntaxError>("Expected ';' after '= delete'", Peek().location));
               return nullptr;
          }
          source.endPosition = Peek(-1).location.endPosition;
          return std::unique_ptr<FunctionDefinitionNode, ASTDeleter>(new (context) FunctionDefinitionNode(
               std::move(signature), SBOVector<NodePointer>{}, source, FunctionBodyKind::Deleted));
     }

     if (Match(TokenType::SemiColon))
     {
          source.endPosition = Peek(-1).location.endPosition;
          return std::unique_ptr<FunctionDeclarationNode, ASTDeleter>(
               new (context) FunctionDeclarationNode(std::move(signature), source));
     }
     if (!Match(TokenType::LeftBrace))
     {
          ReportSyntaxError(this->_diagnostics.get().diagnosticsList,
                            ExpectedTokenMessage("a valid function declaration", Peek()), Peek().location);
          return nullptr;
     }

     std::vector<NodePointer> statements{};
     ParseBlockBody(context, statements);
     SBOVector<NodePointer> body{};
     body.Reserve(statements.size());
     for (auto& statement : statements) body.Push(std::move(statement));

     source.endPosition = Peek(-1).location.endPosition;
     return std::unique_ptr<FunctionDefinitionNode, ASTDeleter>(
          new (context) FunctionDefinitionNode(std::move(signature), std::move(body), source));
}

NodePointer ecpps::ast::AST::ParseMemberSpecification(ASTContext& context)
{
     const trace::ProductionGuard production{this, __func__, _position};
     if (Peek().type == TokenType::Keyword)
     {
          const auto& keyword = Peek().AsKeyword();
          if (keyword == "template") return ParseTemplateDeclaration(context, true);
          if ((keyword == "public" || keyword == "private" || keyword == "protected") &&
              Peek(1).type == TokenType::Colon)
          {
               auto source = Peek().location;
               Advance();
               Advance();

               AccessSpecifier specifier{};
               if (keyword == "public") specifier = AccessSpecifier::Public;
               else if (keyword == "private")
                    specifier = AccessSpecifier::Private;
               else if (keyword == "protected")
                    specifier = AccessSpecifier::Protected;

               source.endPosition = Peek(-1).location.endPosition;
               return std::unique_ptr<AccessSpecifierNode, ecpps::ast::ASTDeleter>(
                    new (context) AccessSpecifierNode(specifier, source));
          }
     }

     return ParseMemberDeclaration(context);
}
NodePointer ecpps::ast::AST::ParseMemberDeclaration(ASTContext& context)
{
     const trace::ProductionGuard production{this, __func__, _position};
     /*
     [*] attribute-specifier-seqopt decl-specifier-seqopt member-declarator-listopt ;
     function-definition
     [*] using-declaration
     [*] using-enum-declaration
     template-declaration
     explicit-specialization
     deduction-guide
     [*] alias-declaration
     opaque-enum-declaration
     [*] empty-declaration
*/
     if (Match(TokenType::SemiColon)) return nullptr;
     if (Peek().type == TokenType::Keyword)
     {
          const auto& keyword = Peek().AsKeyword();
          if (keyword == "using")
          {
               if (Peek(1).type == TokenType::Keyword && Peek(1).AsKeyword() == "namespace")
               {
                    this->_diagnostics.get().diagnosticsList.push_back(std::make_unique<diagnostics::SyntaxError>(
                         "using-directive cannot appear in this context", Peek().location));

                    return nullptr;
               }
               return ParseBlockDeclaration(context);
          }
          if (keyword == "static_assert") return ParseStaticAssertDeclaration(context);
     }

     auto source = Peek().location;

     auto attributes = ParseAttributeSpecifierSeq(context);
     auto declSpecifiers = ParseDeclSpecifiers(context);

     std::vector<MemberDeclarator> members{};
     if (Peek().type != TokenType::SemiColon)
     {
          members = ParseMemberDeclarators(context);
          if (members.empty()) // error already reported
          {
               SynchroniseMember();
               return nullptr;
          }
     }

     const bool endsWithFunctionBody = !members.empty() && members.back().functionBody == FunctionBodyKind::Block;

     if (endsWithFunctionBody)
     {
          if (members.size() > 1)
          {
               this->_diagnostics.get().diagnosticsList.push_back(std::make_unique<diagnostics::SyntaxError>(
                    "A function definition cannot appear in a member-declarator-list", source));
               return nullptr;
          }
     }
     else if (!Match(TokenType::SemiColon))
     {
          this->_diagnostics.get().diagnosticsList.push_back(std::make_unique<diagnostics::SyntaxError>(
               "Expected ';' after the member declaration", Peek().location));
          SynchroniseMember();
          return nullptr;
     }

     source.endPosition = Peek(-1).location.endPosition;
     return std::unique_ptr<MemberDeclarationNode, ASTDeleter>(new (context) MemberDeclarationNode(
          std::move(attributes), std::move(declSpecifiers), std::move(members), source));
}

bool ecpps::ast::AST::IsDeclarationStart([[maybe_unused]] ASTContext& context)
{
     std::ptrdiff_t i = 0;
     bool sawSpecifier = false;

     while (CurrentPosition() + static_cast<std::size_t>(i) < this->_tokens.size() &&
            Peek(i).type == TokenType::Keyword)
     {
          const auto& kw = std::get<InternedString>(Peek(i).value);
          if (std::ranges::contains(SimpleTypes, kw.View()) || kw == "struct" || kw == "class" || kw == "union" ||
              kw == "typedef" || kw == "using" || kw == "namespace" || kw == "static_assert")
               return true;
          if (kw == "typename") return true;
          if (kw != "const" && kw != "volatile" && kw != "extern" && kw != "static" && kw != "inline" &&
              kw != "constexpr" && kw != "consteval" && kw != "constinit" && kw != "thread_local" && kw != "mutable")
               break;
          sawSpecifier = true;
          i++;
     }
     if (sawSpecifier) return true;
     if (IsOperatorToken(Peek(i), "::")) i++;
     if (Peek(i).type != TokenType::Identifier) return false;

     std::ptrdiff_t j = i + 1;
     while (true)
     {
          if (IsOperatorToken(Peek(j), "<"))
          {
               std::ptrdiff_t templateDepth = 0;
               std::ptrdiff_t parenthesesDepth = 0;
               while (CurrentPosition() + static_cast<std::size_t>(j) < this->_tokens.size())
               {
                    const auto& token = Peek(j);
                    if (token.type == TokenType::LeftParenthesis) parenthesesDepth++;
                    else if (token.type == TokenType::RightParenthesis && parenthesesDepth != 0)
                         parenthesesDepth--;
                    else if (parenthesesDepth == 0 && IsOperatorToken(token, "<"))
                         templateDepth++;
                    else if (parenthesesDepth == 0 && IsOperatorToken(token, ">"))
                         templateDepth--;
                    else if (parenthesesDepth == 0 && IsOperatorToken(token, ">>"))
                         templateDepth -= 2;
                    j++;
                    if (templateDepth <= 0) break;
               }
               if (templateDepth > 0) return false;
          }
          if (!IsOperatorToken(Peek(j), "::") || Peek(j + 1).type != TokenType::Identifier) break;
          j += 2;
     }
     while (CurrentPosition() + static_cast<std::size_t>(j) < this->_tokens.size() &&
            Peek(j).type == TokenType::Keyword && (Peek(j).AsKeyword() == "const" || Peek(j).AsKeyword() == "volatile"))
          j++;
     if (Peek(j).type == TokenType::Identifier) return true; // Foo x
     while (CurrentPosition() + static_cast<std::size_t>(j) < this->_tokens.size() &&
            (IsOperatorToken(Peek(j), "*") || IsOperatorToken(Peek(j), "&") || IsOperatorToken(Peek(j), "&&")))
          j++;
     return j > i + 1 && Peek(j).type == TokenType::Identifier; // Foo* x, Foo& x
}

InternedString CombineTypeWords(const std::vector<InternedString>& words, ecpps::StringPool& stringPool)
{
     std::string result;
     for (const auto& word : words)
     {
          if (!result.empty()) result += ' ';
          result += word.View();
     }
     return stringPool.Intern(result);
}
std::tuple<NodePointer, ecpps::ast::InitialisationType> ecpps::ast::AST::ParseInitialiser(ASTContext& context)
{
     const trace::Scope scope{"initialiser", TraceDetail()};
     const trace::ProductionGuard production{this, __func__, _position};
     InitialisationType initialisationType = InitialisationType::Default;
     NodePointer initialiser = nullptr;
     if (IsOperatorToken(Peek(), "="))
     {
          initialisationType = InitialisationType::EqualInitialiser;
          Advance();
          initialiser = ParseInitialiserClause(context);
          if (!initialiser) return {nullptr, InitialisationType::Error};
     }
     else if (Match(TokenType::LeftParenthesis))
     {
          initialisationType = InitialisationType::ParenthesisedExpressionList;
          if (Match(TokenType::RightParenthesis)) return {nullptr, initialisationType};
          initialiser = ParseExpression(context);
          if (!initialiser) return {nullptr, InitialisationType::Error};
          if (!Match(TokenType::RightParenthesis))
          {
               ReportSyntaxError(this->_diagnostics.get().diagnosticsList,
                                 ExpectedTokenMessage("')' after the initialiser", Peek()), Peek().location);
          }
     }
     else if (Peek().type == TokenType::LeftBrace) // braced-init-list
     {
          initialisationType = InitialisationType::BracedInitialiser;
          initialiser = ParseInitialiserList(context);
     }

     return {std::move(initialiser), initialisationType};
}
std::unique_ptr<ecpps::ast::InitialiserListNode, ecpps::ast::ASTDeleter> ecpps::ast::AST::ParseInitialiserList(
     ASTContext& context)
{
     const trace::Scope scope{"initialiser list", TraceDetail()};
     const trace::ProductionGuard production{this, __func__, _position};
     if (!Match(TokenType::LeftBrace))
     {
          ReportSyntaxError(this->_diagnostics.get().diagnosticsList,
                            ExpectedTokenMessage("'{' to start the initialiser list", Peek()), Peek().location);
          return nullptr;
     }

     std::vector<NodePointer> initialisers{};
     for (trace::ProgressGuard progress; !AtEnd() && Peek().type != TokenType::RightBrace;)
     {
          progress.Check(_position, __func__);
          NodePointer initialiser{};
          if (IsOperatorToken(Peek(), "."))
          {
               const auto source = Peek().location;
               Advance();
               if (AtEnd() || Peek().type != TokenType::Identifier)
               {
                    this->_diagnostics.get().diagnosticsList.push_back(std::make_unique<diagnostics::SyntaxError>(
                         "Expected a member name after '.'", Peek().location));
                    return nullptr;
               }

               const auto member = Peek().AsIdentifier();
               Advance();
               if (!IsOperatorToken(Peek(), "="))
               {
                    this->_diagnostics.get().diagnosticsList.push_back(std::make_unique<diagnostics::SyntaxError>(
                         "Expected '=' after designated member", Peek().location));
                    return nullptr;
               }
               Advance();

               auto value = ParseInitialiserClause(context);
               if (value == nullptr) return nullptr;
               initialiser = std::unique_ptr<DesignatedInitialiserNode, ecpps::ast::ASTDeleter>(
                    new (context) DesignatedInitialiserNode(member, std::move(value), source));
          }
          else
          {
               initialiser = ParseInitialiserClause(context, true);
          }

          if (initialiser == nullptr) return nullptr;
          initialisers.push_back(std::move(initialiser));
          if (Peek().type == TokenType::Operator && std::get<InternedString>(Peek().value) == ",")
          {
               Advance();
          }
          else
          {
               break;
          }
     }
     if (!Match(TokenType::RightBrace))
     {
          ReportSyntaxError(this->_diagnostics.get().diagnosticsList,
                            ExpectedTokenMessage("'}' to close the initialiser list", Peek()), Peek().location);
          return nullptr;
     }
     return std::unique_ptr<InitialiserListNode, ecpps::ast::ASTDeleter>(
          new (context) InitialiserListNode(std::move(initialisers), Peek(-1).location));
}

NodePointer ecpps::ast::AST::MakePackExpansion(ASTContext& context, NodePointer pattern, const Location& ellipsis)
{
     auto source = pattern->Source();
     source.endPosition = ellipsis.endPosition;
     return NodePointer{
          new (context) UnaryOperatorNode(Operator::Ellipsis, std::move(pattern), UnaryOperatorType::Postfix, source)};
}

NodePointer ecpps::ast::AST::ParseInitialiserClause(ASTContext& context, bool allowPackExpansion)
{
     const trace::ProductionGuard production{this, __func__, _position};
     auto clause =
          Peek().type == TokenType::LeftBrace ? ParseInitialiserList(context) : ParseAssignmentExpression(context);
     if (clause == nullptr || !allowPackExpansion || !IsOperatorToken(Peek(), "...")) return clause;

     Advance();
     return MakePackExpansion(context, std::move(clause), Peek(-1).location);
}
ecpps::ast::DeclSpecifierSequence ecpps::ast::AST::ParseDeclSpecifiers(ASTContext& context)
{
     const trace::ProductionGuard production{this, __func__, _position};
     Location source = Peek().location;

     bool isFriend = false;
     bool isTypedef = false;
     bool isConstexpr = false;
     bool isConsteval = false;
     bool isConstinit = false;
     std::optional<Location> constexprSpecifierLocation;
     bool isInline = false;
     bool isVirtual = false;
     bool isStatic = false;
     bool isThreadLocal = false;
     bool isExtern = false;
     bool isMutable = false;
     bool isTypenameSpecifier = false;
     std::optional<NodePointer> optExplicitSpecifier = std::nullopt;

     NodePointer typeSpecifier = nullptr;
     bool nextConst = false;
     bool nextVolatile = false;

     for (trace::ProgressGuard progress; true;)
     {
          progress.Check(_position, __func__);
          if (Peek().type == TokenType::Keyword)
          {
               auto& keyword = std::get<InternedString>(Peek().value);
               if (keyword == "friend")
               {
                    if (isFriend)
                    {
                         this->_diagnostics.get().diagnosticsList.push_back(std::make_unique<diagnostics::SyntaxError>(
                              "Duplicate 'friend' specifier", Peek().location));
                    }
                    isFriend = true;
               }
               else if (keyword == "typedef")
               {
                    if (isTypedef)
                    {
                         this->_diagnostics.get().diagnosticsList.push_back(std::make_unique<diagnostics::SyntaxError>(
                              "Duplicate 'typedef' specifier", Peek().location));
                    }
                    isTypedef = true;
               }
               else if (keyword == "virtual")
               {
                    if (isVirtual)
                    {
                         this->_diagnostics.get().diagnosticsList.push_back(std::make_unique<diagnostics::SyntaxError>(
                              "Duplicate 'virtual' specifier", Peek().location));
                    }
                    isVirtual = true;
               }
               else if (keyword == "constexpr")
               {
                    if (isConstexpr)
                    {
                         this->_diagnostics.get().diagnosticsList.push_back(std::make_unique<diagnostics::SyntaxError>(
                              "Duplicate 'constexpr' specifier", Peek().location));
                    }
                    isConstexpr = true;
                    if (!constexprSpecifierLocation.has_value()) constexprSpecifierLocation = Peek().location;
               }
               else if (keyword == "consteval")
               {
                    if (isConsteval)
                    {
                         this->_diagnostics.get().diagnosticsList.push_back(std::make_unique<diagnostics::SyntaxError>(
                              "Duplicate 'consteval' specifier", Peek().location));
                    }
                    isConsteval = true;
                    if (!constexprSpecifierLocation.has_value()) constexprSpecifierLocation = Peek().location;
               }
               else if (keyword == "constinit")
               {
                    if (isConstinit)
                    {
                         this->_diagnostics.get().diagnosticsList.push_back(std::make_unique<diagnostics::SyntaxError>(
                              "Duplicate 'constinit' specifier", Peek().location));
                    }
                    isConstinit = true;
                    if (!constexprSpecifierLocation.has_value()) constexprSpecifierLocation = Peek().location;
               }
               else if (keyword == "inline")
               {
                    if (isInline)
                    {
                         this->_diagnostics.get().diagnosticsList.push_back(std::make_unique<diagnostics::SyntaxError>(
                              "Duplicate 'inline' specifier", Peek().location));
                    }
                    isInline = true;
               }
               else if (keyword == "static")
               {
                    if (isStatic)
                    {
                         this->_diagnostics.get().diagnosticsList.push_back(std::make_unique<diagnostics::SyntaxError>(
                              "Duplicate 'static' specifier", Peek().location));
                    }
                    isStatic = true;
               }
               else if (keyword == "thread_local")
               {
                    if (isThreadLocal)
                    {
                         this->_diagnostics.get().diagnosticsList.push_back(std::make_unique<diagnostics::SyntaxError>(
                              "Duplicate 'thread_local' specifier", Peek().location));
                    }
                    isThreadLocal = true;
               }
               else if (keyword == "extern")
               {
                    if (isExtern)
                    {
                         this->_diagnostics.get().diagnosticsList.push_back(std::make_unique<diagnostics::SyntaxError>(
                              "Duplicate 'extern' specifier", Peek().location));
                    }
                    isExtern = true;
               }
               else if (keyword == "mutable")
               {
                    if (isMutable)
                    {
                         this->_diagnostics.get().diagnosticsList.push_back(std::make_unique<diagnostics::SyntaxError>(
                              "Duplicate 'mutable' specifier", Peek().location));
                    }
                    isMutable = true;
               }
               else if (keyword == "typename")
               {
                    isTypenameSpecifier = true;
               }
               else if (keyword == "explicit") // explicit-specifier
               {
                    if (optExplicitSpecifier.has_value())
                    {
                         this->_diagnostics.get().diagnosticsList.push_back(std::make_unique<diagnostics::SyntaxError>(
                              "Duplicate 'explicit' specifier", Peek().location));
                    }
                    Advance();
                    NodePointer condition = nullptr;
                    if (Match(TokenType::LeftParenthesis))
                    {
                         condition = ParseConditionalExpression(context);
                         if (!Match(TokenType::RightParenthesis))
                              this->_diagnostics.get().diagnosticsList.push_back(
                                   std::make_unique<diagnostics::SyntaxError>("Expected ')' after explicit(...)",
                                                                              Peek().location));
                    }
                    optExplicitSpecifier = std::move(condition);
                    continue;
               }
               else if (keyword == "const") // cv-qualifier
               {
                    if (nextConst)
                    {
                         this->_diagnostics.get().diagnosticsList.push_back(std::make_unique<diagnostics::SyntaxError>(
                              "Duplicate 'const' specifier", Peek().location));
                    }
                    nextConst = true;
               }
               else if (keyword == "volatile") // cv-qualifier
               {
                    if (nextVolatile)
                    {
                         this->_diagnostics.get().diagnosticsList.push_back(std::make_unique<diagnostics::SyntaxError>(
                              "Duplicate 'volatile' specifier", Peek().location));
                    }
                    nextVolatile = true;
               }
               else if (keyword == "struct" || keyword == "class" ||
                        keyword == "union") // elaborated-type-specifier & defining-type-specifier
               {
                    if (typeSpecifier != nullptr)
                    {
                         this->_diagnostics.get().diagnosticsList.push_back(std::make_unique<diagnostics::SyntaxError>(
                              "Cannot declare a class in this context", Peek().location));
                    }
                    const auto isConst = std::exchange(nextConst, false);
                    const auto isVolatile = std::exchange(nextVolatile, false);
                    typeSpecifier = ParseClassDeclaration(context, isConst, isVolatile);
                    continue;
               }
               else if (keyword == "enum") // elaborated-type-specifier
               {
               }
               else if (std::ranges::contains(SimpleTypes, keyword.View())) // simple-type-specifier
               {
                    std::vector<InternedString> typeWords;
                    while (Peek().type == TokenType::Keyword &&
                           std::ranges::contains(SimpleTypes, std::get<InternedString>(Peek().value).View()))
                    {
                         typeWords.push_back(std::get<InternedString>(Peek().value));
                         Advance();
                    }

                    InternedString combinedType = CombineTypeWords(typeWords, context);

                    std::size_t pointerLevel = 0;
                    for (trace::ProgressGuard pointerProgress;
                         Peek().type == TokenType::Operator && std::get<InternedString>(Peek().value) == "*";)
                    {
                         pointerProgress.Check(_position, __func__);
                         pointerLevel++;
                         Advance();
                    }

                    NodePointer base = std::unique_ptr<BasicType, ecpps::ast::ASTDeleter>(new (context) BasicType(
                         combinedType, source, std::exchange(nextConst, false), std::exchange(nextVolatile, false)));

                    for (std::size_t i = 0; i < pointerLevel; i++)
                    {
                         base = std::unique_ptr<PointerType, ecpps::ast::ASTDeleter>(
                              new (context) PointerType(std::move(base), source));
                    }

                    typeSpecifier = std::move(base);
                    break;
               }
               else
               {
                    break;
               }

               Advance();
          }
          else if (Peek().type == TokenType::Identifier || IsOperatorToken(Peek(), "::"))
          {
               if (typeSpecifier != nullptr) break;
               if (Peek(1).type == TokenType::LeftParenthesis) break;
               if (!isTypenameSpecifier && IsOperatorToken(Peek(1), "::") &&
                   std::ranges::contains(this->_templateTypeParameters, Peek().AsIdentifier()))
               {
                    this->_diagnostics.get().diagnosticsList.push_back(std::make_unique<diagnostics::SyntaxError>(
                         "Dependent qualified type name requires 'typename'", Peek().location));
                    return {};
               }
               typeSpecifier = ParseNamedType(context, nextConst, nextVolatile, isTypenameSpecifier);
               if (typeSpecifier == nullptr) return {};

               std::size_t pointerLevel = 0;
               for (trace::ProgressGuard pointerProgress;
                    Peek().type == TokenType::Operator && std::get<InternedString>(Peek().value) == "*";)
               {
                    pointerProgress.Check(_position, __func__);
                    pointerLevel++;
                    Advance();
               }

               for (std::size_t i = 0; i < pointerLevel; i++)
               {
                    typeSpecifier = std::unique_ptr<PointerType, ecpps::ast::ASTDeleter>(
                         new (context) PointerType(std::move(typeSpecifier), source));
               }

               break;
          }
          else
          {
               break;
          }
     }
     ecpps::ast::ConstantExpressionSpecifier constexprSpec{};

     if (isConstexpr) constexprSpec = ecpps::ast::ConstantExpressionSpecifier::Constexpr;
     else if (isConsteval)
          constexprSpec = ecpps::ast::ConstantExpressionSpecifier::Consteval;
     else if (isConstinit)
          constexprSpec = ecpps::ast::ConstantExpressionSpecifier::Constinit;

     ecpps::ast::StorageClassSpecifier storageSpecifier = ecpps::ast::StorageClassSpecifier::None;
     if (isStatic) storageSpecifier |= ecpps::ast::StorageClassSpecifier::Static;
     if (isThreadLocal) storageSpecifier |= ecpps::ast::StorageClassSpecifier::ThreadLocal;
     if (isExtern) storageSpecifier |= ecpps::ast::StorageClassSpecifier::Extern;
     if (isMutable) storageSpecifier |= ecpps::ast::StorageClassSpecifier::Mutable;

     return ecpps::ast::DeclSpecifierSequence{
          .isFriend = isFriend,
          .isTypedef = isTypedef,
          .constexprSpecifier = constexprSpec,
          .constexprSpecifierLocation = constexprSpecifierLocation,
          .isInline = isInline,
          .storageSpecifier = storageSpecifier,
          .definingTypeSpecifier = std::move(typeSpecifier),
          .functionSpecifier =
               FunctionSpecifier{.isVirtual = isVirtual, .explicitSpecifier = std::move(optExplicitSpecifier)},
     };
}

void ecpps::ast::AST::SynchroniseMember(void)
{
     int braceDepth = 0;
     for (trace::ProgressGuard progress; !AtEnd();)
     {
          progress.Check(_position, __func__);
          const auto type = Peek().type;
          if (type == TokenType::LeftBrace)
          {
               braceDepth++;
          }
          else if (type == TokenType::RightBrace)
          {
               if (braceDepth == 0) return;
               if (--braceDepth == 0)
               {
                    Advance();
                    return;
               }
          }
          else if (type == TokenType::SemiColon && braceDepth == 0)
          {
               Advance();
               return;
          }
          Advance();
     }
}

std::vector<std::unique_ptr<ecpps::ast::AttributeNode, ecpps::ast::ASTDeleter>> ecpps::ast::AST::
     ParseAttributeSpecifierSeq(ASTContext& context)
{
     std::vector<std::unique_ptr<ecpps::ast::AttributeNode, ecpps::ast::ASTDeleter>> attributes{};

     for (trace::ProgressGuard progress;
          Peek().type == TokenType::LeftBracket && Peek(1).type == TokenType::LeftBracket;)
     {
          progress.Check(_position, __func__);
          Advance();
          Advance();

          for (trace::ProgressGuard attributeProgress; !AtEnd() && Peek().type != TokenType::RightBracket;)
          {
               attributeProgress.Check(_position, __func__);
               auto attributeSource = Peek().location;
               if (Peek().type != TokenType::Identifier)
               {
                    this->_diagnostics.get().diagnosticsList.push_back(
                         std::make_unique<diagnostics::SyntaxError>("Expected an attribute name", Peek().location));
                    break;
               }

               std::string name{Peek().AsIdentifier().View()};
               Advance();
               while (IsOperatorToken(Peek(), "::") && Peek(1).type == TokenType::Identifier) // scoped attribute
               {
                    Advance();
                    name += "::";
                    name += Peek().AsIdentifier().View();
                    Advance();
               }

               SBOVector<Token> arguments{};
               if (Match(TokenType::LeftParenthesis))
               {
                    int depth = 1;
                    for (trace::ProgressGuard parenthesisProgress; !AtEnd();)
                    {
                         parenthesisProgress.Check(_position, __func__);
                         if (Peek().type == TokenType::LeftParenthesis) ++depth;
                         else if (Peek().type == TokenType::RightParenthesis && --depth == 0)
                              break;
                         arguments.EmplaceBack(Peek());
                         Advance();
                    }
                    if (!Match(TokenType::RightParenthesis))

                         this->_diagnostics.get().diagnosticsList.push_back(std::make_unique<diagnostics::SyntaxError>(
                              "Expected ')' after the attribute arguments", Peek().location));
               }

               attributeSource.endPosition = Peek(-1).location.endPosition;
               attributes.emplace_back(std::unique_ptr<AttributeNode, ASTDeleter>(
                    new (context) AttributeNode(context.Intern(name), arguments, attributeSource)));

               if (IsOperatorToken(Peek(), ",")) Advance();
               else
                    break;
          }

          if (!Match(TokenType::RightBracket) || !Match(TokenType::RightBracket))
               this->_diagnostics.get().diagnosticsList.push_back(std::make_unique<diagnostics::SyntaxError>(
                    "Expected ']]' to close the attribute list", Peek().location));
     }

     return attributes;
}

void ecpps::ast::AST::ParseCvQualifierSeq(bool& isConst, bool& isVolatile)
{
     const trace::ProductionGuard production{this, __func__, _position};
     for (trace::ProgressGuard progress; Peek().type == TokenType::Keyword;)
     {
          progress.Check(_position, __func__);
          const auto& keyword = Peek().AsKeyword();
          if (keyword == "const")
          {
               if (isConst)
                    this->_diagnostics.get().diagnosticsList.push_back(
                         std::make_unique<diagnostics::SyntaxError>("Duplicate 'const' qualifier", Peek().location));
               isConst = true;
          }
          else if (keyword == "volatile")
          {
               if (isVolatile)
                    this->_diagnostics.get().diagnosticsList.push_back(
                         std::make_unique<diagnostics::SyntaxError>("Duplicate 'volatile' qualifier", Peek().location));
               isVolatile = true;
          }
          else
          {
               break;
          }
          Advance();
     }
}

std::vector<ecpps::ast::PtrOperator> ecpps::ast::AST::ParsePtrOperators(ASTContext& context)
{
     const trace::ProductionGuard production{this, __func__, _position};
     auto isPointerToMember = [this]
     {
          std::ptrdiff_t i = 0;
          if (IsOperatorToken(Peek(i), "::")) i++;
          bool sawName = false;
          while (Peek(i).type == TokenType::Identifier && IsOperatorToken(Peek(i + 1), "::"))
          {
               i += 2;
               sawName = true;
          }
          return sawName && IsOperatorToken(Peek(i), "*");
     };

     std::vector<PtrOperator> operators{};

     for (trace::ProgressGuard progress; !AtEnd();)
     {
          progress.Check(_position, __func__);
          PtrOperator op{};
          op.location = Peek().location;

          if (IsOperatorToken(Peek(), "*"))
          {
               Advance();
               op.kind = PtrOperator::Kind::Pointer;
               op.attributes = ParseAttributeSpecifierSeq(context);
               ParseCvQualifierSeq(op.isConst, op.isVolatile);
          }
          else if (IsOperatorToken(Peek(), "&"))
          {
               Advance();
               op.kind = PtrOperator::Kind::LValueReference;
               op.attributes = ParseAttributeSpecifierSeq(context);
          }
          else if (IsOperatorToken(Peek(), "&&"))
          {
               Advance();
               op.kind = PtrOperator::Kind::RValueReference;
               op.attributes = ParseAttributeSpecifierSeq(context);
          }
          else if (isPointerToMember())
          {
               auto source = Peek().location;
               std::vector<NodePointer> parts{};
               if (IsOperatorToken(Peek(), "::"))
               {
                    Advance();
                    parts.push_back(
                         std::unique_ptr<GlobalScopeNode, ASTDeleter>(new (context) GlobalScopeNode(source)));
               }
               for (trace::ProgressGuard qualifierProgress;
                    Peek().type == TokenType::Identifier && IsOperatorToken(Peek(1), "::");)
               {
                    qualifierProgress.Check(_position, __func__);
                    parts.push_back(std::unique_ptr<IdentifierNode, ASTDeleter>(
                         new (context) IdentifierNode(Peek().AsIdentifier(), Peek().location)));
                    Advance(); // identifier
                    Advance(); // ::
               }
               source.endPosition = Peek(-1).location.endPosition;

               if (parts.size() == 1) op.nestedNameSpecifier = std::move(parts.front());
               else
                    op.nestedNameSpecifier = std::unique_ptr<QualifiedIdNode, ASTDeleter>(
                         new (context) QualifiedIdNode(std::move(parts), source));

               Advance(); // *
               op.kind = PtrOperator::Kind::PointerToMember;
               op.attributes = ParseAttributeSpecifierSeq(context);
               ParseCvQualifierSeq(op.isConst, op.isVolatile);
          }
          else
          {
               break;
          }

          op.location.endPosition = Peek(-1).location.endPosition;
          operators.push_back(std::move(op));
     }

     return operators;
}

NodePointer ecpps::ast::AST::ParseDeclaratorId(ASTContext& context)
{
     const trace::ProductionGuard production{this, __func__, _position};
     const auto& token = Peek();

     if (token.type == TokenType::Identifier || IsWord(token, "operator")) return ParseIdExpression(context);

     if (token.type == TokenType::Operator)
     {
          if (IsOperatorToken(token, "::")) return ParseIdExpression(context);

          if (IsOperatorToken(token, "~") && Peek(1).type == TokenType::Identifier)
          {
               auto source = token.location;
               Advance(); // ~
               const InternedString name = context.Intern("~" + std::string(Peek().AsIdentifier().View()));
               source.endPosition = Peek().location.endPosition;
               Advance();
               return std::unique_ptr<IdentifierNode, ASTDeleter>(new (context) IdentifierNode(name, source));
          }
     }

     this->_diagnostics.get().diagnosticsList.push_back(
          std::make_unique<diagnostics::SyntaxError>("Expected a declarator-id", token.location));
     return nullptr;
}

NodePointer ecpps::ast::AST::ParseClassOrDecltype(ASTContext& context)
{
     const trace::ProductionGuard production{this, __func__, _position};
     auto source = Peek().location;
     NodePointer decltypeSpecifier{};
     if (Peek().type == TokenType::Keyword && Peek().AsKeyword() == "decltype")
     {
          this->_diagnostics.get().diagnosticsList.push_back(std::make_unique<diagnostics::SyntaxError>(
               "decltype-specifiers are not supported yet", Peek().location));
          return nullptr;
     }

     if (IsWord(Peek(), "template"))
     {
          this->_diagnostics.get().diagnosticsList.push_back(
               std::make_unique<diagnostics::SyntaxError>("Expected a qualifier before 'template'", Peek().location));
          return nullptr;
     }

     auto name = ParseIdExpression(context);
     if (name == nullptr) return nullptr;
     const auto* terminal = TerminalId(name);

     if (dynamic_cast<const IdentifierNode*>(terminal) == nullptr &&
         dynamic_cast<const SimpleTemplateIdNode*>(terminal) == nullptr)
     {
          this->_diagnostics.get().diagnosticsList.push_back(
               std::make_unique<diagnostics::SyntaxError>("Expected a type name", terminal->Source()));
          return nullptr;
     }
     if (decltypeSpecifier == nullptr) return name;

     std::vector<NodePointer> path{};
     if (auto* qualified = dynamic_cast<QualifiedIdNode*>(name.get())) path = std::move(*qualified).TakePath();
     else
          path.push_back(std::move(name));
     path.insert(path.begin(), std::move(decltypeSpecifier));
     source.endPosition = Peek(-1).location.endPosition;
     return NodePointer{new (context) QualifiedIdNode(std::move(path), source)};
}

bool ecpps::ast::AST::ParseCtorInitialiser(ASTContext& context, std::vector<MemberInitialiser>& initialisers)
{
     const trace::ProductionGuard production{this, __func__, _position};
     Advance(); // :
     do
     {
          auto target = ParseClassOrDecltype(context);
          if (target == nullptr) return false;

          auto source = Peek().location;
          const bool isBraced = Peek().type == TokenType::LeftBrace;
          std::unique_ptr<InitialiserListNode, ASTDeleter> arguments;
          if (isBraced)
          {
               arguments = ParseInitialiserList(context);
               if (arguments == nullptr) return false;
          }
          else if (Match(TokenType::LeftParenthesis))
          {
               std::vector<NodePointer> clauses{};
               if (Peek().type != TokenType::RightParenthesis)
               {
                    do
                    {
                         auto clause = ParseInitialiserClause(context, true);
                         if (clause == nullptr) return false;
                         clauses.push_back(std::move(clause));
                    } while (IsOperatorToken(Peek(), ",") && (Advance(), true));
               }
               if (AtEnd() || !Match(TokenType::RightParenthesis))
               {
                    this->_diagnostics.get().diagnosticsList.push_back(std::make_unique<diagnostics::SyntaxError>(
                         "Expected ')' after constructor initialiser arguments", Peek().location));
                    return false;
               }
               source.endPosition = Peek(-1).location.endPosition;
               arguments.reset(new (context) InitialiserListNode(std::move(clauses), source));
          }
          else
          {
               this->_diagnostics.get().diagnosticsList.push_back(std::make_unique<diagnostics::SyntaxError>(
                    "Expected '(' or '{' after constructor initialiser target", Peek().location));
               return false;
          }

          const bool isPackExpansion = IsOperatorToken(Peek(), "...");
          if (isPackExpansion) Advance();
          initialisers.push_back({
               .target = std::move(target),
               .arguments = std::move(arguments),
               .isBraced = isBraced,
               .isPackExpansion = isPackExpansion,
          });
     } while (IsOperatorToken(Peek(), ",") && (Advance(), true));

     if (!AtEnd() && Peek().type == TokenType::LeftBrace) return true;
     this->_diagnostics.get().diagnosticsList.push_back(std::make_unique<diagnostics::SyntaxError>(
          "Expected a body after constructor initialisers", Peek().location));
     return false;
}

std::optional<ecpps::ast::ParametersAndQualifiers> ecpps::ast::AST::ParseParametersAndQualifiers(ASTContext& context)
{
     const trace::ProductionGuard production{this, __func__, _position};
     ParametersAndQualifiers result{};
     result.location = Peek().location;

     if (!Match(TokenType::LeftParenthesis))
     {
          this->_diagnostics.get().diagnosticsList.push_back(
               std::make_unique<diagnostics::SyntaxError>("Expected '(' to start the parameter list", Peek().location));
          return std::nullopt;
     }

     // parameter-declaration-clause
     if (!Match(TokenType::RightParenthesis))
     {
          for (trace::ProgressGuard progress; !AtEnd();)
          {
               progress.Check(_position, __func__);
               if (IsOperatorToken(Peek(), "..."))
               {
                    Advance();
                    result.isVariadic = true;
                    break;
               }

               auto parameter = ParseFunctionParameter(context);
               if (parameter.type == nullptr) return std::nullopt; // error already reported
               result.parameters.push_back(std::move(parameter));

               if (IsOperatorToken(Peek(), ",")) Advance();
               else
                    break;
          }

          if (!Match(TokenType::RightParenthesis))
          {
               this->_diagnostics.get().diagnosticsList.push_back(std::make_unique<diagnostics::SyntaxError>(
                    "Expected ')' after the parameter list", Peek().location));
               return std::nullopt;
          }
     }

     ParseCvQualifierSeq(result.isConst, result.isVolatile);

     if (IsOperatorToken(Peek(), "&"))
     {
          result.refQualifier = RefQualifier::LValue;
          Advance();
     }
     else if (IsOperatorToken(Peek(), "&&"))
     {
          result.refQualifier = RefQualifier::RValue;
          Advance();
     }

     if (Peek().type == TokenType::Keyword && Peek().AsKeyword() == "noexcept")
     {
          Advance();
          result.noexceptSpecifier.isPresent = true;
          if (Match(TokenType::LeftParenthesis))
          {
               result.noexceptSpecifier.condition = ParseConditionalExpression(context);
               if (result.noexceptSpecifier.condition == nullptr)
               {
                    this->_diagnostics.get().diagnosticsList.push_back(std::make_unique<diagnostics::SyntaxError>(
                         "Expected a constant expression inside 'noexcept(...)'", Peek().location));
                    return std::nullopt;
               }
               if (!Match(TokenType::RightParenthesis))
               {
                    this->_diagnostics.get().diagnosticsList.push_back(std::make_unique<diagnostics::SyntaxError>(
                         "Expected ')' after the noexcept condition", Peek().location));
                    return std::nullopt;
               }
          }
     }

     result.attributes = ParseAttributeSpecifierSeq(context);

     if (IsOperatorToken(Peek(), "->"))
     {
          Advance();
          auto typeId = ParseTypeId(context);
          if (!typeId.WasSuccessful())
          {
               for (auto& diagnostic : typeId.diagnostics)
                    this->_diagnostics.get().diagnosticsList.push_back(std::move(diagnostic));
               return std::nullopt;
          }
          result.trailingReturnType = std::move(typeId.value);
     }

     result.location.endPosition = Peek(-1).location.endPosition;
     return std::optional<ParametersAndQualifiers>{std::move(result)};
}

std::optional<ecpps::ast::Declarator> ecpps::ast::AST::ParseDeclarator(ASTContext& context,
                                                                       const bool parseFunctionSuffix)
{
     const trace::ProductionGuard production{this, __func__, _position};
     Declarator declarator{};
     declarator.location = Peek().location;

     declarator.ptrOperators = ParsePtrOperators(context);

     if (Peek().type == TokenType::LeftParenthesis) // ( ptr-declarator )
     {
          Advance();
          auto inner = ParseDeclarator(context);
          if (!inner.has_value()) return std::nullopt;
          if (!Match(TokenType::RightParenthesis))
          {
               this->_diagnostics.get().diagnosticsList.push_back(std::make_unique<diagnostics::SyntaxError>(
                    "Expected ')' after the nested declarator", Peek().location));
               return std::nullopt;
          }
          declarator.nested = std::make_unique<Declarator>(std::move(*inner));
     }
     else
     {
          if (IsOperatorToken(Peek(), "..."))
          {
               Advance();
               declarator.isParameterPack = true;
          }

          declarator.declaredIdExpression = ParseDeclaratorId(context);
          if (declarator.declaredIdExpression == nullptr) return std::nullopt; // error already reported

          declarator.attributes = ParseAttributeSpecifierSeq(context);
     }

     for (trace::ProgressGuard progress; !AtEnd();)
     {
          progress.Check(_position, __func__);
          if (parseFunctionSuffix && Peek().type == TokenType::LeftParenthesis)
          {
               auto parameters = ParseParametersAndQualifiers(context);
               if (!parameters.has_value()) return std::nullopt;
               declarator.suffixes.emplace_back(std::move(*parameters));
          }
          else if (Peek().type == TokenType::LeftBracket && Peek(1).type != TokenType::LeftBracket)
          {
               ArrayBound bound{.location = Location{0, 0, 0}};
               bound.location = Peek().location;
               Advance(); // [

               if (Peek().type != TokenType::RightBracket)
               {
                    bound.size = ParseConditionalExpression(context);
                    if (bound.size == nullptr)
                    {
                         this->_diagnostics.get().diagnosticsList.push_back(std::make_unique<diagnostics::SyntaxError>(
                              "Expected an array bound expression or ']'", Peek().location));
                         return std::nullopt;
                    }
               }
               if (!Match(TokenType::RightBracket))
               {
                    this->_diagnostics.get().diagnosticsList.push_back(std::make_unique<diagnostics::SyntaxError>(
                         "Expected ']' after the array bound", Peek().location));
                    return std::nullopt;
               }

               bound.attributes = ParseAttributeSpecifierSeq(context);
               bound.location.endPosition = Peek(-1).location.endPosition;
               declarator.suffixes.emplace_back(std::move(bound));
          }
          else
          {
               break;
          }
     }

     declarator.location.endPosition = Peek(-1).location.endPosition;
     return std::optional<Declarator>{std::move(declarator)};
}

std::optional<ecpps::ast::MemberDeclarator> ecpps::ast::AST::ParseMemberDeclarator(ASTContext& context)
{
     const trace::ProductionGuard production{this, __func__, _position};
     auto memberDetail = TraceDetail();
     MemberDeclarator member{};

     const bool startsUnnamedBitField = Peek().type == TokenType::Colon || (Peek().type == TokenType::LeftBracket &&
                                                                            Peek(1).type == TokenType::LeftBracket);

     if (startsUnnamedBitField)
     {
          member.location = Peek().location;
          member.attributes = ParseAttributeSpecifierSeq(context);
          if (Peek().type != TokenType::Colon)
          {
               this->_diagnostics.get().diagnosticsList.push_back(std::make_unique<diagnostics::SyntaxError>(
                    "Expected ':' after the attributes of an unnamed bit-field", Peek().location));
               return std::nullopt;
          }
     }
     else
     {
          auto declarator = ParseDeclarator(context);
          if (!declarator.has_value()) return std::nullopt;
          static_cast<Declarator&>(member) = std::move(*declarator);
     }

     const bool isFunction = member.IsFunction();
     if (const auto* id = dynamic_cast<const IdentifierNode*>(TerminalId(member.declaredIdExpression)))
          memberDetail.label = id->Value().View();
     const trace::Scope memberScope{isFunction ? "member function" : "data member", std::move(memberDetail)};

     if (isFunction)
     {
          if (Peek().type == TokenType::Colon)
          {
               if (!ParseCtorInitialiser(context, member.memberInitialisers)) return std::nullopt;
          }
          else
          {
               ParseVirtSpecifierSeq(member.isOverride, member.isFinal);
          }

          if (IsOperatorToken(Peek(), "="))
          {
               const auto& next = Peek(1);
               if (next.type == TokenType::Literal && std::holds_alternative<IntegerLiteral>(next.value) &&
                   std::get<IntegerLiteral>(next.value).value == 0)
               {
                    member.isPure = true;
               }
               else if (IsWord(next, "default"))
               {
                    member.functionBody = FunctionBodyKind::Defaulted;
               }
               else if (IsWord(next, "delete"))
               {
                    member.functionBody = FunctionBodyKind::Deleted;
               }
               else
               {
                    this->_diagnostics.get().diagnosticsList.push_back(std::make_unique<diagnostics::SyntaxError>(
                         "Expected '0', 'default' or 'delete' after '=' in a function declarator", next.location));
                    return std::nullopt;
               }
               Advance(); // =
               Advance(); // 0 | default | delete
               return std::optional<MemberDeclarator>{std::move(member)};
          }

          if (Peek().type == TokenType::LeftBrace)
          {
               Advance(); // {
               member.functionBody = FunctionBodyKind::Block;
               ParseBlockBody(context, member.body);
          }

          return std::optional<MemberDeclarator>{std::move(member)};
     }

     if (Match(TokenType::Colon))
     {
          member.isBitField = true;
          member.bitFieldWidth = ParseConditionalExpression(context);
          if (member.bitFieldWidth == nullptr)
          {
               this->_diagnostics.get().diagnosticsList.push_back(std::make_unique<diagnostics::SyntaxError>(
                    "Expected a bit-field width after ':'", Peek().location));
               return std::nullopt;
          }
     }

     if (IsOperatorToken(Peek(), "="))
     {
          Advance();
          member.initialisationType = InitialisationType::EqualInitialiser;
          member.initialiser = ParseInitialiserClause(context);
          if (member.initialiser == nullptr)
          {
               this->_diagnostics.get().diagnosticsList.push_back(std::make_unique<diagnostics::SyntaxError>(
                    "Expected a member initialiser after '='", Peek().location));
               return std::nullopt;
          }
     }
     else if (Peek().type == TokenType::LeftBrace)
     {
          member.initialisationType = InitialisationType::BracedInitialiser;
          member.initialiser = ParseInitialiserList(context);
          if (member.initialiser == nullptr) return std::nullopt; // error already reported
     }

     return std::optional<MemberDeclarator>{std::move(member)};
}

std::vector<ecpps::ast::MemberDeclarator> ecpps::ast::AST::ParseMemberDeclarators(ASTContext& context)
{
     const trace::ProductionGuard production{this, __func__, _position};
     std::vector<MemberDeclarator> declarators{};

     // clang-format off
     do
     {
          // clang-format on
          auto declarator = ParseMemberDeclarator(context);
          if (!declarator.has_value())
          {
               declarators.clear();
               return declarators;
          }

          const bool hasBlockBody = declarator->functionBody == FunctionBodyKind::Block;
          declarators.push_back(std::move(*declarator));

          if (hasBlockBody) break;
     } while (IsOperatorToken(Peek(), ",") && (Advance(), true));

     return declarators;
}
NodePointer ecpps::ast::AST::ParseSimpleDeclaration(ASTContext& context)
{
     const trace::ProductionGuard production{this, __func__, _position};
     const auto start = CurrentPosition();
     Location source = Peek().location;

     std::optional<InternedString> languageLinkage{};
     if (Peek().type == TokenType::Keyword && Peek().AsKeyword() == "extern" && Peek(1).type == TokenType::Literal &&
         std::holds_alternative<StringLiteral>(Peek(1).value))
     {
          Advance(); // extern
          languageLinkage = std::get<StringLiteral>(Peek().value).value;
          Advance();
     }

     auto [isFriend, isTypedef, constexprSpecifier, constexprSpecifierLocation, isInline, storageSpecifier,
           definingTypeSpecifier, functionSpecifier] = ParseDeclSpecifiers(context);
     auto [isVirtual, optExplicitSpecifier] = std::move(functionSpecifier);
     // note: definingTypeSpecifier is a bit misleading. this has to be addressed at some point

     if (definingTypeSpecifier == nullptr)
     {
          this->_diagnostics.get().diagnosticsList.push_back(
               std::make_unique<diagnostics::SyntaxError>("Expected a type specifier", Peek().location));
          if (CurrentPosition() == start) Advance();
          return nullptr;
     }
     const bool hasExplicitStorageClassSpecifier = storageSpecifier != StorageClassSpecifier::None;
     if (languageLinkage.has_value()) storageSpecifier |= StorageClassSpecifier::Extern;
     if (Match(TokenType::SemiColon))
     {
          // TODO: Check if it's defining
          return std::move(definingTypeSpecifier);
     }

     using VariableDeclarator = VariableDeclarationNode::Declarator;

     std::vector<VariableDeclarator> declarators{};
     // clang-format off
     do
     {
          // clang-format on
          auto variableDetail = TraceDetail();
          const auto declaratorStart = CurrentPosition();
          auto& diagnostics = this->_diagnostics.get().diagnosticsList;
          const auto diagnosticsBeforeDeclarator = diagnostics.size();
          auto parsedDeclarator = ParseDeclarator(context);
          if (!parsedDeclarator.has_value())
          {
               diagnostics.resize(diagnosticsBeforeDeclarator);
               SetPosition(declaratorStart);
               parsedDeclarator = ParseDeclarator(context, false);
          }
          if (!parsedDeclarator.has_value()) return nullptr;
          const auto declaratorSource = parsedDeclarator->location;
          std::vector<NodePointer> arrayLevels{};
          const bool hasFunctionSuffix =
               std::ranges::any_of(parsedDeclarator->suffixes,
                                   [](const DeclaratorSuffix& suffix)
                                   {
                                        return std::holds_alternative<ParametersAndQualifiers>(suffix);
                                   });
          const bool hasComplexDeclarator =
               hasFunctionSuffix || parsedDeclarator->nested != nullptr || !parsedDeclarator->ptrOperators.empty();
          auto* nameDeclarator = &*parsedDeclarator;
          while (nameDeclarator->nested != nullptr) nameDeclarator = nameDeclarator->nested.get();
          NodePointer id{};
          if (hasComplexDeclarator)
          {
               if (const auto* identifier =
                        dynamic_cast<const IdentifierNode*>(nameDeclarator->declaredIdExpression.get()))
                    id = std::unique_ptr<IdentifierNode, ASTDeleter>(
                         new (context) IdentifierNode(identifier->Value(), identifier->Source()));
          }
          else
               id = std::move(parsedDeclarator->declaredIdExpression);
          if (!hasComplexDeclarator)
          {
               for (auto& suffix : parsedDeclarator->suffixes)
               {
                    auto* array = std::get_if<ArrayBound>(&suffix);
                    runtime_assert(array != nullptr, "Simple variable declarator has a non-array suffix");
                    arrayLevels.emplace_back(std::move(array->size));
               }
          }

          if (const auto* identifier = dynamic_cast<const IdentifierNode*>(TerminalId(id)))
               variableDetail.label = identifier->Value().View();
          const trace::Scope variableScope{"variable", std::move(variableDetail)};
          auto [initialiser, initialisationType] = ParseInitialiser(context);

          auto syntax = hasComplexDeclarator ? std::make_shared<ecpps::ast::Declarator>(std::move(*parsedDeclarator))
                                             : std::shared_ptr<ecpps::ast::Declarator>{};
          declarators.emplace_back(std::move(id), initialisationType, std::move(initialiser), std::move(arrayLevels),
                                   std::move(syntax), declaratorSource);
     } while ((Peek().type == TokenType::Operator && std::get<InternedString>(Peek().value) == ",") &&
              (Advance(), true));

     if (!Match(TokenType::SemiColon))
          this->_diagnostics.get().diagnosticsList.push_back(std::make_unique<diagnostics::SyntaxError>(
               ExpectedTokenMessage("';' after the expression statement", Peek()), Peek().location));
     source.endPosition = Peek(-1).location.endPosition;

     return std::unique_ptr<VariableDeclarationNode, ecpps::ast::ASTDeleter>(new (context) VariableDeclarationNode(
          std::move(definingTypeSpecifier), std::move(declarators),
          /*flags*/
          VariableDeclarationNode::Flags{
               .isTypedef = isTypedef,
               .isFriend = isFriend,
               .constexprSpecifier = constexprSpecifier,
               .constexprSpecifierLocation = constexprSpecifierLocation,
               .languageLinkage = languageLinkage,
               .isDirectLinkageSpecification = languageLinkage.has_value(),
               .isInline = isInline,
               .storageClassSpecifier = storageSpecifier,
               .hasExplicitStorageClassSpecifier = hasExplicitStorageClassSpecifier,
          },
          std::move(optExplicitSpecifier), source));
}

NodePointer ecpps::ast::AST::TryParseDeclSpecifier([[maybe_unused]] ASTContext& context)
{
     return {};
}

NodePointer ecpps::ast::AST::TryParseDefiningTypeSpecifier([[maybe_unused]] ASTContext& context)
{
     return {};
}

NodePointer ecpps::ast::AST::ParseInitDeclarator([[maybe_unused]] ASTContext& context)
{
     return {};
}

NodePointer ecpps::ast::AST::TryParseDeclarator([[maybe_unused]] ASTContext& context)
{
     return {};
}

NodePointer ecpps::ast::AST::TryParsePtrDeclarator([[maybe_unused]] ASTContext& context)
{
     return {};
}

NodePointer ecpps::ast::AST::TryParseNoPtrDeclarator([[maybe_unused]] ASTContext& context)
{
     return {};
}

NodePointer ecpps::ast::AST::ParsePrimaryExpression([[maybe_unused]] ASTContext& context)
{
     const trace::ProductionGuard production{this, __func__, _position};
     if (this->AtEnd())
     {
          ReportSyntaxError(this->_diagnostics.get().diagnosticsList,
                            "Expected a primary expression, but reached the end of input.", Peek().location);
          return nullptr;
     }

     const auto& currentToken = this->Peek();

     switch (currentToken.type)
     {
     case TokenType::Literal:
     {
          this->Advance();
          auto expression = std::visit(
               OverloadedVisitor{
                    [&currentToken, &context](const bool boolean) -> NodePointer
                    {
                         return std::unique_ptr<BooleanLiteralNode, ecpps::ast::ASTDeleter>(
                              new (context) BooleanLiteralNode(boolean, currentToken.location));
                    },
                    [&currentToken, &context](const std::nullptr_t) -> NodePointer
                    {
                         return std::unique_ptr<NullptrNode, ecpps::ast::ASTDeleter>(
                              new (context) NullptrNode(currentToken.location));
                    },
                    [&currentToken, &context](const StringLiteral& literal) -> NodePointer
                    {
                         return std::unique_ptr<StringLiteralNode, ecpps::ast::ASTDeleter>(
                              new (context) StringLiteralNode(literal.value, currentToken.location));
                    },
                    [&currentToken, &context](const IntegerLiteral& literal) -> NodePointer
                    {
                         return std::unique_ptr<IntegerLiteralNode, ecpps::ast::ASTDeleter>(
                              new (context) IntegerLiteralNode(literal.value, currentToken.location));
                    },
                    [&currentToken, &context](const char literal) -> NodePointer
                    {
                         return std::unique_ptr<CharacterLiteralNode, ecpps::ast::ASTDeleter>(
                              new (context) CharacterLiteralNode(literal, currentToken.location));
                    },
                    [](auto&&) static -> NodePointer
                    {
                         return nullptr;
                    },
               },
               currentToken.value);
          if (expression == nullptr)
               ReportSyntaxError(this->_diagnostics.get().diagnosticsList,
                                 "This literal form is not supported in a primary expression.", currentToken.location);
          return expression;
     }
     case TokenType::Keyword:
     {
          const auto& keyword = std::get<InternedString>(currentToken.value);
          if (keyword == "operator") return ParseIdExpression(context);
          if (keyword == "this")
          {
               this->Advance();
               return std::unique_ptr<ThisNode, ecpps::ast::ASTDeleter>(new (context) ThisNode(currentToken.location));
          }
     }
     break;
     case TokenType::LeftParenthesis: // ( expression )
     {
          this->Advance();
          const trace::Scope group{"parenthesised expression", TraceDetail()};
          auto expression = this->ParseExpression(context);
          if (!Match(TokenType::RightParenthesis))
          {
               ReportSyntaxError(this->_diagnostics.get().diagnosticsList,
                                 ExpectedTokenMessage("')' after the parenthesised expression", Peek()),
                                 Peek().location);
               return nullptr;
          }
          return expression;
     }
     case TokenType::Operator:
     {
          // ::
          if (std::get<InternedString>(currentToken.value) == "::")
          {
               auto idExpr = ParseIdExpression(context);
               if (!idExpr)
               {
                    return nullptr;
               }
               return idExpr;
          }
          break;
     }
     case TokenType::Identifier:
     {
          if (trace::Settings().nodes)
          {
               const auto name = currentToken.AsIdentifier().View();
               const auto stageName = std::ranges::find(ICENames, name);
               if (stageName != ICENames.end())
               {
                    const auto stage = static_cast<ICEStage>(std::ranges::distance(ICENames.begin(), stageName));
                    _requests.push_back({.position = _position, .stage = stage, .trace = trace::Snapshot()});
                    Advance();
                    return NodePointer(new (context) ICEExpressionNode(stage, currentToken.location));
               }
          }
          return ParseIdExpression(context);
     }
     default:
          ReportSyntaxError(this->_diagnostics.get().diagnosticsList,
                            ExpectedTokenMessage("a primary expression", currentToken), currentToken.location);
          Advance();
          return nullptr;
     }

     ReportSyntaxError(this->_diagnostics.get().diagnosticsList,
                       ExpectedTokenMessage("a primary expression", currentToken), currentToken.location);
     return nullptr;
}

static bool IsTemplateArgumentTerminator(const ecpps::Token& token)
{
     return IsOperatorToken(token, ",") || IsOperatorToken(token, ">") || IsOperatorToken(token, ">>") ||
            IsOperatorToken(token, "...");
}

NodePointer ecpps::ast::AST::ParseTemplateArgument(ASTContext& context)
{
     const trace::Scope scope{"template argument", TraceDetail()};
     const trace::ProductionGuard production{this, __func__, _position};
     const auto position = CurrentPosition();
     const auto diagnosticsBefore = this->_diagnostics.get().diagnosticsList.size();
     auto typeId = ParseTypeId(context);

     if (typeId.WasSuccessful() && typeId.value != nullptr && IsTemplateArgumentTerminator(Peek()))
          return std::move(typeId.value);

     SetPosition(position);
     auto& diagnostics = this->_diagnostics.get().diagnosticsList;
     diagnostics.resize(diagnosticsBefore);

     auto idExpression = ParseIdExpression(context);
     if (idExpression != nullptr && IsTemplateArgumentTerminator(Peek())) return idExpression;

     SetPosition(position);
     diagnostics.resize(diagnosticsBefore);

     std::size_t parentheses = 0;
     std::size_t closingAngle = 0;

     for (const auto potentialAngle : std::views::iota(position, this->_tokens.size()))
     {
          if (this->_tokens[potentialAngle].type == TokenType::LeftParenthesis) parentheses++;
          else if (this->_tokens[potentialAngle].type == TokenType::RightParenthesis && parentheses != 0)
               parentheses--;
          else if (parentheses == 0 && IsOperatorToken(this->_tokens[potentialAngle], ">"))
          {
               closingAngle = potentialAngle;
               break;
          }
     }

     if (closingAngle == 0) return ParseConditionalExpression(context);

     auto& closingToken = this->_tokens[closingAngle];
     auto closingValue = closingToken.value;
     closingToken.value = context.Intern(",");
     auto expression = ParseConditionalExpression(context);
     closingToken.value = closingValue;
     return expression;
}

NodePointer ecpps::ast::AST::ParseIdExpression([[maybe_unused]] ASTContext& context)
{
     const trace::ProductionGuard production{this, __func__, _position};
     const auto source = Peek().location;
     std::vector<NodePointer> parts;

     bool sawTemplateKeyword = false;
     bool isGlobalScope = false;

     if (!AtEnd() && Peek().type == TokenType::Operator && std::get<InternedString>(Peek().value) == "::")
     {
          Advance();
          isGlobalScope = true;
     }

     if (isGlobalScope)
     {
          parts.push_back(
               std::unique_ptr<GlobalScopeNode, ecpps::ast::ASTDeleter>(new (context) GlobalScopeNode(source)));
     }

     for (trace::ProgressGuard progress; true;)
     {
          progress.Check(_position, __func__);
          if (!AtEnd() && Peek().type == TokenType::Keyword && std::get<InternedString>(Peek().value) == "template")
          {
               sawTemplateKeyword = true;
               Advance();
          }
          if (!sawTemplateKeyword && !AtEnd() && IsWord(Peek(), "operator"))
          {
               auto location = Peek().location;
               Advance();
               auto op = MatchOverloadedOperator(Peek());
               if ((Peek().type == TokenType::LeftParenthesis && Peek(1).type == TokenType::RightParenthesis) ||
                   (Peek().type == TokenType::LeftBracket && Peek(1).type == TokenType::RightBracket))
               {
                    op = Peek().type == TokenType::LeftParenthesis ? Operator::Function : Operator::Subscript;
                    Advance();
               }
               if (op.has_value())
               {
                    location.endPosition = Peek().location.endPosition;
                    Advance();
                    parts.push_back(NodePointer{new (context) OperatorFunctionId(*op, location)});
               }
               else
               {
                    auto conversionType = ParseTypeId(context);
                    if (!conversionType.WasSuccessful() || conversionType.value == nullptr)
                    {
                         for (auto& diagnostic : conversionType.diagnostics)
                              this->_diagnostics.get().diagnosticsList.push_back(std::move(diagnostic));
                         return nullptr;
                    }
                    location.endPosition = Peek(-1).location.endPosition;
                    parts.push_back(
                         NodePointer{new (context) ConversionFunctionId(std::move(conversionType.value), location)});
               }
               break;
          }
          if (AtEnd() || Peek().type != TokenType::Identifier)
          {
               this->_diagnostics.get().diagnosticsList.push_back(std::make_unique<diagnostics::SyntaxError>(
                    "Expected an identifier in an id-expression", Peek().location));
               return nullptr;
          }

          const auto& currentToken = Peek();
          const auto& identifierName = std::get<InternedString>(currentToken.value);
          Advance();
          bool isTemplateId = false;
          std::vector<NodePointer> templateArguments{};

          if (!AtEnd() && IsOperatorToken(Peek(), "<"))
          {
               const auto savedPosition = CurrentPosition();
               const auto savedDiagnostics = this->_diagnostics.get().diagnosticsList.size();

               Advance(); // <
               for (trace::ProgressGuard templateArgumentProgress; !AtEnd();)
               {
                    templateArgumentProgress.Check(_position, __func__);
                    if (!templateArguments.empty() || (!IsOperatorToken(Peek(), ">") && !IsOperatorToken(Peek(), ">>")))
                    {
                         auto parsed = ParseTemplateArgument(context);
                         if (parsed == nullptr || AtEnd()) break;
                         if (IsOperatorToken(Peek(), "..."))
                         {
                              Advance();
                              parsed = MakePackExpansion(context, std::move(parsed), Peek(-1).location);
                         }
                         templateArguments.push_back(std::move(parsed));
                         if (IsOperatorToken(Peek(), ","))
                         {
                              Advance();
                              continue;
                         }
                    }
                    if (IsOperatorToken(Peek(), ">"))
                    {
                         Advance();
                         isTemplateId = true;
                         break;
                    }
                    if (IsOperatorToken(Peek(), ">>")) // split
                    {
                         Peek().value = context.Intern(">");
                         isTemplateId = true;
                         break;
                    }
                    break;
               }
               if (!isTemplateId)
               {
                    SetPosition(savedPosition);
                    auto& list = this->_diagnostics.get().diagnosticsList;
                    list.erase(list.begin() + static_cast<std::ptrdiff_t>(savedDiagnostics), list.end());
               }
          }
          if (isTemplateId)
          {
               parts.push_back(std::unique_ptr<SimpleTemplateIdNode, ecpps::ast::ASTDeleter>(
                    new (context)
                         SimpleTemplateIdNode(identifierName, std::move(templateArguments), currentToken.location)));
          }
          else
          {
               parts.push_back(std::unique_ptr<IdentifierNode, ecpps::ast::ASTDeleter>(
                    new (context) IdentifierNode(identifierName, currentToken.location)));
          }

          if (sawTemplateKeyword && !isTemplateId)
          {
               this->_diagnostics.get().diagnosticsList.push_back(std::make_unique<diagnostics::SyntaxError>(
                    "Expected a template-id after 'template'", currentToken.location));
               return nullptr;
          }

          sawTemplateKeyword = false;

          if (AtEnd()) break;

          if (Peek().type == TokenType::Operator && std::get<InternedString>(Peek().value) == "::")
          {
               Advance();

               if (!AtEnd() && IsOperatorToken(Peek(), "~"))
               {
                    auto member = ParseDeclaratorId(context);
                    if (!member) return nullptr;
                    parts.push_back(std::move(member));
                    break;
               }
               if (AtEnd() ||
                   (Peek().type != TokenType::Identifier && !IsWord(Peek(), "template") && !IsWord(Peek(), "operator")))
               {
                    this->_diagnostics.get().diagnosticsList.push_back(std::make_unique<diagnostics::SyntaxError>(
                         "Expected an identifier after '::' in qualified-id", Peek().location));
                    return nullptr;
               }

               continue;
          }

          break;
     }

     if (parts.empty()) return nullptr;
     if (parts.size() == 1) return std::move(parts.front());
     return std::unique_ptr<QualifiedIdNode, ecpps::ast::ASTDeleter>(new (context)
                                                                          QualifiedIdNode(std::move(parts), source));
}

NodePointer ecpps::ast::AST::ParsePostfixExpresssion([[maybe_unused]] ASTContext& context)
{
     const trace::ProductionGuard production{this, __func__, _position};
     auto currentToken = this->Peek();
     auto source = currentToken.location;
     NodePointer expression = nullptr;

     if (currentToken.type == TokenType::Keyword) // NOLINT
     {
          /*
           * TODO:
           * dynamic_cast < type-id > ( expression )
           * reinterpret_cast < type-id > ( expression )
           * const_cast < type-id > ( expression )
           * typeid ( expression )
           * typeid ( type-id )
           */

          if (currentToken.AsKeyword() == "static_cast" || currentToken.AsKeyword() == "const_cast" ||
              currentToken.AsKeyword() == "reinterpret_cast" || currentToken.AsKeyword() == "dynamic_cast")
          {
               const auto& typeStr = currentToken.AsKeyword();
               CastNode::CastType type = currentToken.AsKeyword() == "static_cast"  ? CastNode::CastType::StaticCast
                                         : currentToken.AsKeyword() == "const_cast" ? CastNode::CastType::ConstCast
                                         : currentToken.AsKeyword() == "reinterpret_cast"
                                              ? CastNode::CastType::ReinterpretCast
                                              : CastNode::CastType::DynamicCast;

               Advance(); // static_cast
               if (Peek().type != TokenType::Operator || Peek().AsOperator() != "<")
               {
                    ReportSyntaxError(this->_diagnostics.get().diagnosticsList,
                                      ExpectedTokenMessage(std::format("'<' after '{}'", typeStr), Peek()),
                                      Peek().location);
                    return nullptr;
               }
               Advance(); // <
               auto typeId = ParseTypeId(context);

               if (!typeId.WasSuccessful())
               {
                    std::vector<diagnostics::DiagnosticsMessage> diagnostics = std::move(typeId.diagnostics);

                    std::ranges::move(diagnostics, std::back_inserter(this->_diagnostics.get().diagnosticsList));
               }

               if (Peek().type != TokenType::Operator || Peek().AsOperator() != ">")
               {
                    ReportSyntaxError(this->_diagnostics.get().diagnosticsList,
                                      ExpectedTokenMessage("'>' after the cast type", Peek()), Peek().location);
                    return nullptr;
               }
               Advance(); // >
               if (!Match(TokenType::LeftParenthesis))
               {
                    ReportSyntaxError(this->_diagnostics.get().diagnosticsList,
                                      ExpectedTokenMessage("'(' after the cast type", Peek()), Peek().location);
                    return nullptr;
               }
               auto operand = ParseExpression(context);
               if (!Match(TokenType::RightParenthesis))
               {
                    ReportSyntaxError(this->_diagnostics.get().diagnosticsList,
                                      ExpectedTokenMessage("')' after the cast operand", Peek()), Peek().location);
                    return nullptr;
               }
               expression = std::unique_ptr<CastNode, ASTDeleter>(
                    new (context) CastNode(std::move(operand), std::move(typeId.value), type, source));
          }
     }

     if (expression == nullptr && currentToken.type == TokenType::Keyword &&
         std::ranges::contains(SimpleTypes, std::get<InternedString>(currentToken.value).View()))
     {
          std::vector<InternedString> typeWords;
          while (!AtEnd() && Peek().type == TokenType::Keyword &&
                 std::ranges::contains(SimpleTypes, std::get<InternedString>(Peek().value).View()))
          {
               typeWords.push_back(std::get<InternedString>(Peek().value));
               Advance();
          }
          source.endPosition = Peek(-1).location.endPosition;
          expression = std::unique_ptr<BasicType, ASTDeleter>(
               new (context) BasicType(CombineTypeWords(typeWords, context), source, false, false));
     }
     else if (expression == nullptr)
     {
          expression = ParsePrimaryExpression(context);
     }
     if (expression == nullptr) return nullptr;

     for (trace::ProgressGuard progress; !AtEnd();)
     {
          progress.Check(_position, __func__);
          currentToken = this->Peek();
          if (currentToken.type == TokenType::Operator)
          {
               if (std::get<InternedString>(currentToken.value) == "++" ||
                   std::get<InternedString>(currentToken.value) == "--")
               {
                    Advance();
                    source.endPosition = currentToken.location.endPosition;
                    Operator operatorId = std::get<InternedString>(currentToken.value) == "++" ? Operator::Increment
                                                                                               : Operator::Decrement;
                    expression = std::unique_ptr<UnaryOperatorNode, ecpps::ast::ASTDeleter>(
                         new (context)
                              UnaryOperatorNode(operatorId, std::move(expression), UnaryOperatorType::Postfix, source));
                    continue;
               }
               if (std::get<InternedString>(currentToken.value) == "." ||
                   std::get<InternedString>(currentToken.value) == "->")
               {
                    Advance();
                    // TODO: template
                    source.endPosition = currentToken.location.endPosition;
                    Operator operatorId =
                         std::get<InternedString>(currentToken.value) == "." ? Operator::FullStop : Operator::Arrow;
                    const auto diagnosticsBefore = this->_diagnostics.get().diagnosticsList.size();
                    auto memberId = ParseIdExpression(context);
                    if (!HasBinaryOperands(expression, memberId, currentToken, this->_diagnostics.get().diagnosticsList,
                                           diagnosticsBefore))
                         return nullptr;
                    expression = std::unique_ptr<BinaryOperatorNode, ecpps::ast::ASTDeleter>(new (
                         context) BinaryOperatorNode(std::move(expression), operatorId, std::move(memberId), source));
                    continue;
               }
          }
          if (currentToken.type == TokenType::LeftBracket)
          {
               Advance();
               SBOVector<NodePointer> arguments{};
               if (!Match(TokenType::RightBracket))
               {
                    for (trace::ProgressGuard subscriptProgress; !AtEnd();)
                    {
                         subscriptProgress.Check(_position, __func__);
                         const auto diagnosticsBefore = this->_diagnostics.get().diagnosticsList.size();
                         const trace::Scope indexScope{"subscript", TraceDetail()};
                         auto argument = ParseAssignmentExpression(context);
                         if (argument == nullptr)
                         {
                              if (this->_diagnostics.get().diagnosticsList.size() == diagnosticsBefore)
                                   ReportSyntaxError(this->_diagnostics.get().diagnosticsList,
                                                     "Expected an expression in the subscript.", Peek().location);
                              return nullptr;
                         }
                         arguments.Push(std::move(argument));

                         if (Match(TokenType::RightBracket)) break;
                         if (IsOperatorToken(Peek(), ","))
                         {
                              Advance();
                              continue;
                         }

                         this->_diagnostics.get().diagnosticsList.push_back(
                              diagnostics::DiagnosticsBuilder<diagnostics::SyntaxError>{}.Build(
                                   "Expected a comma or closing bracket in subscript expression", Peek().location));
                         return nullptr;
                    }
                    if (AtEnd() && Peek(-1).type != TokenType::RightBracket)
                    {
                         this->_diagnostics.get().diagnosticsList.push_back(
                              diagnostics::DiagnosticsBuilder<diagnostics::SyntaxError>{}.Build(
                                   "Expected a closing bracket in subscript expression", currentToken.location));
                         return nullptr;
                    }
               }
               source.endPosition = Peek(-1).location.endPosition;
               expression = std::unique_ptr<SubscriptOperatorNode, ecpps::ast::ASTDeleter>(
                    new (context) SubscriptOperatorNode(std::move(expression), std::move(arguments), source));
               continue;
          }
          if (currentToken.type == TokenType::LeftParenthesis)
          {
               auto callDetail = TraceDetail();
               if (const auto* callee = dynamic_cast<const IdentifierNode*>(expression.get()))
                    callDetail.label = callee->Value().View();
               const trace::Scope call{"function call", std::move(callDetail)};
               SBOVector<NodePointer> argumentList{}; // TODO: Initialiser lists; for now expressions only
               bool closed = false;
               Advance();
               if (Match(TokenType::RightParenthesis)) closed = true;
               for (trace::ProgressGuard argumentProgress; !AtEnd() && !closed;)
               {
                    argumentProgress.Check(_position, __func__);
                    const auto diagnosticsBefore = this->_diagnostics.get().diagnosticsList.size();
                    const trace::Scope argumentScope{"argument", TraceDetail()};
                    auto argument = ParseInitialiserClause(context);
                    if (argument == nullptr)
                    {
                         if (this->_diagnostics.get().diagnosticsList.size() == diagnosticsBefore)
                              ReportSyntaxError(this->_diagnostics.get().diagnosticsList,
                                                "Expected an expression in the function call.", Peek().location);
                         return nullptr;
                    }
                    argumentList.Push(std::move(argument));
                    if (Match(TokenType::RightParenthesis))
                    {
                         closed = true;
                         break;
                    }
                    if (IsOperatorToken(Peek(), ","))
                    {
                         Advance();
                         if (AtEnd() || Peek().type == TokenType::RightParenthesis)
                         {
                              ReportSyntaxError(this->_diagnostics.get().diagnosticsList,
                                                "Expected an argument after ','.", Peek().location);
                              return nullptr;
                         }
                         continue;
                    }
                    const auto& token = Peek();
                    ReportSyntaxError(this->_diagnostics.get().diagnosticsList,
                                      ExpectedTokenMessage("',' or ')' in the function argument list", token),
                                      token.location);
                    return nullptr;
               }
               if (!closed)
               {
                    ReportSyntaxError(this->_diagnostics.get().diagnosticsList,
                                      "Expected ')' to close the function argument list.", Peek().location);
                    return nullptr;
               }

               source.endPosition = currentToken.location.endPosition;
               expression = std::unique_ptr<CallOperatorNode, ecpps::ast::ASTDeleter>(
                    new (context) CallOperatorNode(std::move(expression), std::move(argumentList), source));

               continue;
          }

          break;
     }
     return expression;
}

NodePointer ecpps::ast::AST::ParseUnaryExpression(ASTContext& context)
{
     const trace::ProductionGuard production{this, __func__, _position};
     const auto& currentToken = this->Peek();
     if ((currentToken.type == TokenType::Operator) &&
         (std::get<InternedString>(currentToken.value) == "++" || std::get<InternedString>(currentToken.value) == "--"))

     {
          Advance();
          auto source = currentToken.location;
          auto expression = ParseCastExpression(context);
          source.endPosition = Peek().location.endPosition;
          const auto operatorId =
               std::get<InternedString>(currentToken.value) == "++" ? Operator::Increment : Operator::Decrement;
          return std::unique_ptr<UnaryOperatorNode, ecpps::ast::ASTDeleter>(
               new (context) UnaryOperatorNode(operatorId, std::move(expression), UnaryOperatorType::Prefix, source));
     }

     if (currentToken.type == TokenType::Operator)
     {
          if (std::get<InternedString>(currentToken.value) == "+" ||
              std::get<InternedString>(currentToken.value) == "-")
          {
               Advance();
               auto source = currentToken.location;
               auto expression = ParseCastExpression(context);
               source.endPosition = Peek().location.endPosition;
               const auto operatorId =
                    std::get<InternedString>(currentToken.value) == "+" ? Operator::Plus : Operator::Minus;
               return std::unique_ptr<UnaryOperatorNode, ecpps::ast::ASTDeleter>(new (context) UnaryOperatorNode(
                    operatorId, std::move(expression), UnaryOperatorType::Prefix, source));
          }
          if (std::get<InternedString>(currentToken.value) == "*" ||
              std::get<InternedString>(currentToken.value) == "&")
          {
               Advance();
               auto source = currentToken.location;
               auto expression = ParseCastExpression(context);
               source.endPosition = Peek().location.endPosition;
               const auto operatorId =
                    std::get<InternedString>(currentToken.value) == "*" ? Operator::Asterisk : Operator::Ampersand;
               return std::unique_ptr<UnaryOperatorNode, ecpps::ast::ASTDeleter>(new (context) UnaryOperatorNode(
                    operatorId, std::move(expression), UnaryOperatorType::Prefix, source));
          }
          if (std::get<InternedString>(currentToken.value) == "~" ||
              std::get<InternedString>(currentToken.value) == "!")
          {
               Advance();
               auto source = currentToken.location;
               auto expression = ParseCastExpression(context);
               source.endPosition = Peek().location.endPosition;
               const auto operatorId =
                    std::get<InternedString>(currentToken.value) == "!" ? Operator::Exclamation : Operator::Tilde;
               return std::unique_ptr<UnaryOperatorNode, ecpps::ast::ASTDeleter>(new (context) UnaryOperatorNode(
                    operatorId, std::move(expression), UnaryOperatorType::Prefix, source));
          }
     }
     // sizeof / alignof
     if (currentToken.type == TokenType::Keyword && (std::get<InternedString>(currentToken.value) == "sizeof" ||
                                                     std::get<InternedString>(currentToken.value) == "alignof"))
     {
          NodePointer typeOrExpressionInside{};
          bool canHoldTypeId = false;
          Advance();
          if (this->Peek().type == TokenType::LeftParenthesis)
          {
               const auto currentPosition = CurrentPosition();
               Advance();
               canHoldTypeId = true;
               if (Peek().type == TokenType::Keyword &&
                   !std::ranges::contains(SimpleTypes, std::get<InternedString>(Peek().value).View()))
               {
                    typeOrExpressionInside = ParseUnaryExpression(context);
                    canHoldTypeId = false;
               }
               else if (Peek().type != TokenType::Literal)
               {
                    auto typeId = ParseTypeId(context);
                    if (!typeId.WasSuccessful())
                    {
                         std::vector<diagnostics::DiagnosticsMessage> diagnostics = std::move(typeId.diagnostics);

                         std::ranges::move(diagnostics, std::back_inserter(this->_diagnostics.get().diagnosticsList));
                    }
                    typeOrExpressionInside = std::move(typeId.value);
               }
               else
               {
                    typeOrExpressionInside = ParseUnaryExpression(context);
                    canHoldTypeId = false;
               }
               if (!Match(TokenType::RightParenthesis))
               {
                    this->SetPosition(currentPosition);
                    typeOrExpressionInside = ParseUnaryExpression(context);
                    canHoldTypeId = false;
               }
          }
          else
          {
               typeOrExpressionInside = ParseUnaryExpression(context);
          }
          auto source = currentToken.location;
          source.endPosition = Peek().location.endPosition;

          if (std::get<InternedString>(currentToken.value) == "alignof")
               return std::unique_ptr<AlignOfNode, ecpps::ast::ASTDeleter>(
                    new (context) AlignOfNode(std::move(typeOrExpressionInside), canHoldTypeId, source));

          return std::unique_ptr<SizeOfNode, ecpps::ast::ASTDeleter>(
               new (context) SizeOfNode(std::move(typeOrExpressionInside), canHoldTypeId, source));
     }
     if (currentToken.type == TokenType::Keyword &&
         std::get<InternedString>(currentToken.value) == "new") // TODO: ::new syntax
     {
          Advance();
          // TODO: new-placement
          auto type = ParseTypeId(context);
          if (!type.HasValue()) return nullptr;
          NodePointer initialiser = nullptr;
          if (Peek().type == TokenType::LeftParenthesis || Peek().type == TokenType::LeftBrace)
          {
               std::tie(initialiser, std::ignore) = ParseInitialiser(context); // perhaps type is useful...?
          }
          auto source = currentToken.location;
          source.endPosition = Peek().location.endPosition;
          return std::unique_ptr<NewExpressionNode, ecpps::ast::ASTDeleter>(
               new (context) NewExpressionNode(std::move(type.value), std::move(initialiser), source));
     }
     if (currentToken.type == TokenType::Keyword &&
         std::get<InternedString>(currentToken.value) == "delete") // TODO: ::delete syntax
     {
          Advance();
          DeleteExpressionNode::DeleteType type = DeleteExpressionNode::DeleteType::Single;
          if (Peek().type == TokenType::LeftBracket && Peek(1).type == TokenType::RightBracket)
          {
               type = DeleteExpressionNode::DeleteType::Array;
               Advance();
               Advance();
          }
          auto operand = ParseCastExpression(context);
          auto source = currentToken.location;
          source.endPosition = Peek().location.endPosition;
          return std::unique_ptr<DeleteExpressionNode, ecpps::ast::ASTDeleter>(
               new (context) DeleteExpressionNode(std::move(operand), type, source));
     }

     // TODO:
     // unary-operator cast-expression
     // sizeof unary-expression
     // sizeof (type-id)
     // sizeof... (identifier)
     // alignof (type-id)
     // noexcept-expression
     // delete-expression

     return ParsePostfixExpresssion(context);
}

NodePointer ecpps::ast::AST::ParseCastExpression(ASTContext& context)
{
     const trace::ProductionGuard production{this, __func__, _position};
     const auto currentToken = this->Peek();
     if (currentToken.type == TokenType::LeftParenthesis)
     {
          // TODO: (type-id) cast-expression
     }

     return ParseUnaryExpression(context);
}

NodePointer ecpps::ast::AST::ParsePmExpression(ASTContext& context)
{
     const trace::ProductionGuard production{this, __func__, _position};
     const auto diagnosticsBefore = this->_diagnostics.get().diagnosticsList.size();
     auto currentToken = this->Peek();
     auto source = currentToken.location;

     auto expression = ParseCastExpression(context);
     for (trace::ProgressGuard progress; true;)
     {
          progress.Check(_position, __func__);
          currentToken = this->Peek();
          if ((currentToken.type == TokenType::Operator) && (std::get<InternedString>(currentToken.value) == ".*" ||
                                                             std::get<InternedString>(currentToken.value) == "->*"))

          {
               Advance();
               // TODO: implement PM and not.. that placeholder
               source.endPosition = currentToken.location.endPosition;
               const auto operatorId = std::get<InternedString>(currentToken.value) == ".*"
                                            ? Operator::PointerToMemberObject
                                            : Operator::PointerToMember;
               auto operandDetail = TraceDetail();
               if (Peek(-1).type == TokenType::Operator) operandDetail.label = Peek(-1).AsOperator().View();
               const trace::Scope operandScope{"right operand of", std::move(operandDetail)};
               auto right = ParseCastExpression(context);
               if (!HasBinaryOperands(expression, right, currentToken, this->_diagnostics.get().diagnosticsList,
                                      diagnosticsBefore))
                    return nullptr;
               expression = std::unique_ptr<BinaryOperatorNode, ecpps::ast::ASTDeleter>(
                    new (context) BinaryOperatorNode(std::move(expression), operatorId, std::move(right), source));
               continue;
          }

          break;
     }
     return expression;
}

NodePointer ecpps::ast::AST::ParseMultiplicativeExpression(ASTContext& context)
{
     const trace::ProductionGuard production{this, __func__, _position};
     const auto diagnosticsBefore = this->_diagnostics.get().diagnosticsList.size();
     auto currentToken = this->Peek();
     auto source = currentToken.location;

     auto expression = ParsePmExpression(context);
     for (trace::ProgressGuard progress; true;)
     {
          progress.Check(_position, __func__);
          currentToken = this->Peek();
          if ((currentToken.type == TokenType::Operator) && (std::get<InternedString>(currentToken.value) == "*" ||
                                                             std::get<InternedString>(currentToken.value) == "/" ||
                                                             std::get<InternedString>(currentToken.value) == "%"))

          {
               Advance();
               source.endPosition = currentToken.location.endPosition;
               const auto operatorId = std::get<InternedString>(currentToken.value) == "*"   ? Operator::Asterisk
                                       : std::get<InternedString>(currentToken.value) == "/" ? Operator::Solidus
                                                                                             : Operator::Percent;
               auto operandDetail = TraceDetail();
               if (Peek(-1).type == TokenType::Operator) operandDetail.label = Peek(-1).AsOperator().View();
               const trace::Scope operandScope{"right operand of", std::move(operandDetail)};
               auto right = ParsePmExpression(context);
               if (!HasBinaryOperands(expression, right, currentToken, this->_diagnostics.get().diagnosticsList,
                                      diagnosticsBefore))
                    return nullptr;

               expression = std::unique_ptr<BinaryOperatorNode, ecpps::ast::ASTDeleter>(
                    new (context) BinaryOperatorNode(std::move(expression), operatorId, std::move(right), source));
               continue;
          }

          break;
     }
     return expression;
}

NodePointer ecpps::ast::AST::ParseAdditiveExpression(ASTContext& context)
{
     const trace::ProductionGuard production{this, __func__, _position};
     const auto diagnosticsBefore = this->_diagnostics.get().diagnosticsList.size();
     auto currentToken = this->Peek();
     auto source = currentToken.location;

     auto expression = ParseMultiplicativeExpression(context);
     for (trace::ProgressGuard progress; true;)
     {
          progress.Check(_position, __func__);
          currentToken = this->Peek();
          if ((currentToken.type == TokenType::Operator) && (std::get<InternedString>(currentToken.value) == "+" ||
                                                             std::get<InternedString>(currentToken.value) == "-"))

          {
               Advance();
               source.endPosition = currentToken.location.endPosition;
               const auto operatorId =
                    std::get<InternedString>(currentToken.value) == "+" ? Operator::Plus : Operator::Minus;
               auto operandDetail = TraceDetail();
               if (Peek(-1).type == TokenType::Operator) operandDetail.label = Peek(-1).AsOperator().View();
               const trace::Scope operandScope{"right operand of", std::move(operandDetail)};
               auto right = ParseMultiplicativeExpression(context);
               if (!HasBinaryOperands(expression, right, currentToken, this->_diagnostics.get().diagnosticsList,
                                      diagnosticsBefore))
                    return nullptr;
               expression = std::unique_ptr<BinaryOperatorNode, ecpps::ast::ASTDeleter>(
                    new (context) BinaryOperatorNode(std::move(expression), operatorId, std::move(right), source));
               continue;
          }

          break;
     }
     return expression;
}

NodePointer ecpps::ast::AST::ParseShiftExpression(ASTContext& context)
{
     const trace::ProductionGuard production{this, __func__, _position};
     const auto diagnosticsBefore = this->_diagnostics.get().diagnosticsList.size();
     auto currentToken = this->Peek();
     auto source = currentToken.location;

     auto expression = ParseAdditiveExpression(context);
     for (trace::ProgressGuard progress; true;)
     {
          progress.Check(_position, __func__);
          currentToken = this->Peek();
          if ((currentToken.type == TokenType::Operator) && (std::get<InternedString>(currentToken.value) == ">>" ||
                                                             std::get<InternedString>(currentToken.value) == "<<"))

          {
               Advance();
               source.endPosition = currentToken.location.endPosition;
               const auto operatorId =
                    std::get<InternedString>(currentToken.value) == ">>" ? Operator::RightShift : Operator::LeftShift;
               auto operandDetail = TraceDetail();
               if (Peek(-1).type == TokenType::Operator) operandDetail.label = Peek(-1).AsOperator().View();
               const trace::Scope operandScope{"right operand of", std::move(operandDetail)};
               auto right = ParseAdditiveExpression(context);
               if (!HasBinaryOperands(expression, right, currentToken, this->_diagnostics.get().diagnosticsList,
                                      diagnosticsBefore))
                    return nullptr;
               expression = std::unique_ptr<BinaryOperatorNode, ecpps::ast::ASTDeleter>(
                    new (context) BinaryOperatorNode(std::move(expression), operatorId, std::move(right), source));
               continue;
          }

          break;
     }
     return expression;
}

NodePointer ecpps::ast::AST::ParseCompareExpression(ASTContext& context)
{
     const trace::ProductionGuard production{this, __func__, _position};
     const auto diagnosticsBefore = this->_diagnostics.get().diagnosticsList.size();
     auto currentToken = this->Peek();
     auto source = currentToken.location;

     auto expression = ParseShiftExpression(context);
     for (trace::ProgressGuard progress; true;)
     {
          progress.Check(_position, __func__);
          currentToken = this->Peek();
          if ((currentToken.type == TokenType::Operator) && (std::get<InternedString>(currentToken.value) == "<=>"))

          {
               Advance();
               source.endPosition = currentToken.location.endPosition;
               auto operandDetail = TraceDetail();
               if (Peek(-1).type == TokenType::Operator) operandDetail.label = Peek(-1).AsOperator().View();
               const trace::Scope operandScope{"right operand of", std::move(operandDetail)};
               auto right = ParseShiftExpression(context);
               if (!HasBinaryOperands(expression, right, currentToken, this->_diagnostics.get().diagnosticsList,
                                      diagnosticsBefore))
                    return nullptr;
               expression = std::unique_ptr<BinaryOperatorNode, ecpps::ast::ASTDeleter>(new (
                    context) BinaryOperatorNode(std::move(expression), Operator::Spaceship, std::move(right), source));
               continue;
          }

          break;
     }
     return expression;
}

#ifdef __clang__
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-variable"
#endif

NodePointer ecpps::ast::AST::ParseRelationalExpression(ASTContext& context)
{
     const trace::ProductionGuard production{this, __func__, _position};
     const auto diagnosticsBefore = this->_diagnostics.get().diagnosticsList.size();
     auto currentToken = this->Peek();
     auto source = currentToken.location;

     auto expression = ParseCompareExpression(context);
     for (trace::ProgressGuard progress; true;)
     {
          progress.Check(_position, __func__);
          currentToken = this->Peek();
          if (currentToken.type == TokenType::Operator)
          {
               const auto& operatorr = currentToken.AsOperator();
               if (operatorr == "<" || operatorr == ">" || operatorr == "<=" || operatorr == ">=")
               {
                    Advance();
                    source.endPosition = currentToken.location.endPosition;
                    const auto operatorId = operatorr == "<"    ? Operator::Less
                                            : operatorr == ">"  ? Operator::Greater
                                            : operatorr == "<=" ? Operator::LessEqual
                                                                : Operator::GreaterEqual;
                    auto operandDetail = TraceDetail();
                    if (Peek(-1).type == TokenType::Operator) operandDetail.label = Peek(-1).AsOperator().View();
                    const trace::Scope operandScope{"right operand of", std::move(operandDetail)};
                    auto right = ParseCompareExpression(context);
                    if (!HasBinaryOperands(expression, right, currentToken, this->_diagnostics.get().diagnosticsList,
                                           diagnosticsBefore))
                         return nullptr;
                    expression = std::unique_ptr<BinaryOperatorNode, ecpps::ast::ASTDeleter>(
                         new (context) BinaryOperatorNode(std::move(expression), operatorId, std::move(right), source));
                    continue;
               }
          }

          break;
     }
     return expression;
}

NodePointer ecpps::ast::AST::ParseEqualityExpression(ASTContext& context)
{
     const trace::ProductionGuard production{this, __func__, _position};
     const auto diagnosticsBefore = this->_diagnostics.get().diagnosticsList.size();
     auto currentToken = this->Peek();
     auto source = currentToken.location;

     auto expression = ParseRelationalExpression(context);
     for (trace::ProgressGuard progress; true;)
     {
          progress.Check(_position, __func__);
          currentToken = this->Peek();
          if (currentToken.type == TokenType::Operator)
          {
               const auto& operatorr = currentToken.AsOperator();
               if (operatorr == "==" || operatorr == "!=")
               {
                    Advance();
                    source.endPosition = currentToken.location.endPosition;
                    const auto operatorId = operatorr == "==" ? Operator::EqualsSign : Operator::NotEqual;
                    auto operandDetail = TraceDetail();
                    if (Peek(-1).type == TokenType::Operator) operandDetail.label = Peek(-1).AsOperator().View();
                    const trace::Scope operandScope{"right operand of", std::move(operandDetail)};
                    auto right = ParseRelationalExpression(context);
                    if (!HasBinaryOperands(expression, right, currentToken, this->_diagnostics.get().diagnosticsList,
                                           diagnosticsBefore))
                         return nullptr;
                    expression = std::unique_ptr<BinaryOperatorNode, ecpps::ast::ASTDeleter>(
                         new (context) BinaryOperatorNode(std::move(expression), operatorId, std::move(right), source));
                    continue;
               }
          }

          break;
     }
     return expression;
}

NodePointer ecpps::ast::AST::ParseBinaryAndExpression(ASTContext& context)
{
     const trace::ProductionGuard production{this, __func__, _position};
     const auto diagnosticsBefore = this->_diagnostics.get().diagnosticsList.size();
     auto currentToken = this->Peek();
     auto source = currentToken.location;

     auto expression = ParseEqualityExpression(context);
     for (trace::ProgressGuard progress; true;)
     {
          progress.Check(_position, __func__);
          currentToken = this->Peek();
          if ((currentToken.type == TokenType::Operator) && (std::get<InternedString>(currentToken.value) == "&"))

          {
               Advance();
               source.endPosition = currentToken.location.endPosition;
               const auto operatorId = Operator::Ampersand;
               auto operandDetail = TraceDetail();
               if (Peek(-1).type == TokenType::Operator) operandDetail.label = Peek(-1).AsOperator().View();
               const trace::Scope operandScope{"right operand of", std::move(operandDetail)};
               auto right = ParseEqualityExpression(context);
               if (!HasBinaryOperands(expression, right, currentToken, this->_diagnostics.get().diagnosticsList,
                                      diagnosticsBefore))
                    return nullptr;
               expression = std::unique_ptr<BinaryOperatorNode, ecpps::ast::ASTDeleter>(
                    new (context) BinaryOperatorNode(std::move(expression), operatorId, std::move(right), source));
               continue;
          }

          break;
     }
     return expression;
}

NodePointer ecpps::ast::AST::ParseBinaryExclusiveOrExpression(ASTContext& context)
{
     const trace::ProductionGuard production{this, __func__, _position};
     const auto diagnosticsBefore = this->_diagnostics.get().diagnosticsList.size();
     auto currentToken = this->Peek();
     auto source = currentToken.location;

     auto expression = ParseBinaryAndExpression(context);
     for (trace::ProgressGuard progress; true;)
     {
          progress.Check(_position, __func__);
          currentToken = this->Peek();
          if ((currentToken.type == TokenType::Operator) && (std::get<InternedString>(currentToken.value) == "^"))

          {
               Advance();
               source.endPosition = currentToken.location.endPosition;
               const auto operatorId = Operator::CircumflexAccent;
               auto operandDetail = TraceDetail();
               if (Peek(-1).type == TokenType::Operator) operandDetail.label = Peek(-1).AsOperator().View();
               const trace::Scope operandScope{"right operand of", std::move(operandDetail)};
               auto right = ParseBinaryAndExpression(context);
               if (!HasBinaryOperands(expression, right, currentToken, this->_diagnostics.get().diagnosticsList,
                                      diagnosticsBefore))
                    return nullptr;
               expression = std::unique_ptr<BinaryOperatorNode, ecpps::ast::ASTDeleter>(
                    new (context) BinaryOperatorNode(std::move(expression), operatorId, std::move(right), source));
               continue;
          }

          break;
     }
     return expression;
}

NodePointer ecpps::ast::AST::ParseBinaryInclusiveOrExpression(ASTContext& context)
{
     const trace::ProductionGuard production{this, __func__, _position};
     const auto diagnosticsBefore = this->_diagnostics.get().diagnosticsList.size();
     auto currentToken = this->Peek();
     auto source = currentToken.location;

     auto expression = ParseBinaryExclusiveOrExpression(context);
     for (trace::ProgressGuard progress; true;)
     {
          progress.Check(_position, __func__);
          currentToken = this->Peek();
          if ((currentToken.type == TokenType::Operator) && (std::get<InternedString>(currentToken.value) == "|"))

          {
               Advance();
               source.endPosition = currentToken.location.endPosition;
               const auto operatorId = Operator::VerticalLine;
               auto operandDetail = TraceDetail();
               if (Peek(-1).type == TokenType::Operator) operandDetail.label = Peek(-1).AsOperator().View();
               const trace::Scope operandScope{"right operand of", std::move(operandDetail)};
               auto right = ParseBinaryExclusiveOrExpression(context);
               if (!HasBinaryOperands(expression, right, currentToken, this->_diagnostics.get().diagnosticsList,
                                      diagnosticsBefore))
                    return nullptr;
               expression = std::unique_ptr<BinaryOperatorNode, ecpps::ast::ASTDeleter>(
                    new (context) BinaryOperatorNode(std::move(expression), operatorId, std::move(right), source));
               continue;
          }

          break;
     }
     return expression;
}

NodePointer ecpps::ast::AST::ParseLogicalAndExpression(ASTContext& context)
{
     const trace::ProductionGuard production{this, __func__, _position};
     const auto diagnosticsBefore = this->_diagnostics.get().diagnosticsList.size();
     auto source = this->Peek().location;
     auto expression = ParseBinaryInclusiveOrExpression(context);
     for (trace::ProgressGuard progress; !AtEnd() && IsOperatorToken(Peek(), "&&");)
     {
          progress.Check(_position, __func__);
          const auto operation = Peek();
          Advance();
          auto operandDetail = TraceDetail();
          if (Peek(-1).type == TokenType::Operator) operandDetail.label = Peek(-1).AsOperator().View();
          const trace::Scope operandScope{"right operand of", std::move(operandDetail)};
          auto right = ParseBinaryInclusiveOrExpression(context);
          if (!HasBinaryOperands(expression, right, operation, this->_diagnostics.get().diagnosticsList,
                                 diagnosticsBefore))
               return nullptr;
          source.endPosition = Peek(-1).location.endPosition;
          expression = std::unique_ptr<BinaryOperatorNode, ASTDeleter>(
               new (context) BinaryOperatorNode(std::move(expression), Operator::LogicalAnd, std::move(right), source));
     }
     return expression;
}

NodePointer ecpps::ast::AST::ParseLogicalOrExpression(ASTContext& context)
{
     const trace::ProductionGuard production{this, __func__, _position};
     const auto diagnosticsBefore = this->_diagnostics.get().diagnosticsList.size();
     auto source = this->Peek().location;
     auto expression = ParseLogicalAndExpression(context);
     for (trace::ProgressGuard progress; !AtEnd() && IsOperatorToken(Peek(), "||");)
     {
          progress.Check(_position, __func__);
          const auto operation = Peek();
          Advance();
          auto operandDetail = TraceDetail();
          if (Peek(-1).type == TokenType::Operator) operandDetail.label = Peek(-1).AsOperator().View();
          const trace::Scope operandScope{"right operand of", std::move(operandDetail)};
          auto right = ParseLogicalAndExpression(context);
          if (!HasBinaryOperands(expression, right, operation, this->_diagnostics.get().diagnosticsList,
                                 diagnosticsBefore))
               return nullptr;
          source.endPosition = Peek(-1).location.endPosition;
          expression = std::unique_ptr<BinaryOperatorNode, ASTDeleter>(
               new (context) BinaryOperatorNode(std::move(expression), Operator::LogicalOr, std::move(right), source));
     }
     return expression;
}

NodePointer ecpps::ast::AST::ParseConditionalExpression(ASTContext& context)
{
     const trace::ProductionGuard production{this, __func__, _position};
     [[maybe_unused]] auto currentToken = this->Peek();
     [[maybe_unused]] auto source = currentToken.location;

     auto expression = ParseLogicalOrExpression(context);
     return expression;
}

NodePointer ecpps::ast::AST::ParseAssignmentExpression(ASTContext& context)
{
     const trace::ProductionGuard production{this, __func__, _position};
     const auto diagnosticsBefore = this->_diagnostics.get().diagnosticsList.size();
     auto source = this->Peek().location;
     auto expression = ParseConditionalExpression(context);
     if (AtEnd() || Peek().type != TokenType::Operator) return expression;

     static const std::unordered_map<std::string_view, Operator> assignmentOperators{
          {"=", Operator::Assignment},        {"+=", Operator::PlusAssign},        {"-=", Operator::MinusAssign},
          {"*=", Operator::MultiplyAssign},   {"/=", Operator::DivideAssign},      {"%=", Operator::ModuloAssign},
          {"^=", Operator::XorAssign},        {"&=", Operator::AndAssign},         {"|=", Operator::OrAssign},
          {"<<=", Operator::LeftShiftAssign}, {">>=", Operator::RightShiftAssign},
     };

     const auto found = assignmentOperators.find(Peek().AsOperator().View());
     if (found == assignmentOperators.end()) return expression;
     const auto operation = Peek();
     Advance();
     auto operandDetail = TraceDetail();
     if (Peek(-1).type == TokenType::Operator) operandDetail.label = Peek(-1).AsOperator().View();
     const trace::Scope operandScope{"right operand of", std::move(operandDetail)};
     auto right = ParseAssignmentExpression(context);
     if (!HasBinaryOperands(expression, right, operation, this->_diagnostics.get().diagnosticsList, diagnosticsBefore))
     {
          return nullptr;
     }
     source.endPosition = Peek(-1).location.endPosition;
     return std::unique_ptr<BinaryOperatorNode, ASTDeleter>(
          new (context) BinaryOperatorNode(std::move(expression), found->second, std::move(right), source));
}

NodePointer ecpps::ast::AST::ParseExpression(ASTContext& context)
{
     const trace::ProductionGuard production{this, __func__, _position};
     const auto diagnosticsBefore = this->_diagnostics.get().diagnosticsList.size();
     auto source = this->Peek().location;
     auto expression = ParseAssignmentExpression(context);
     for (trace::ProgressGuard progress; !AtEnd() && IsOperatorToken(Peek(), ",");)
     {
          progress.Check(_position, __func__);
          const auto operation = Peek();
          Advance();
          auto operandDetail = TraceDetail();
          if (Peek(-1).type == TokenType::Operator) operandDetail.label = Peek(-1).AsOperator().View();
          const trace::Scope operandScope{"right operand of", std::move(operandDetail)};
          auto right = ParseAssignmentExpression(context);
          if (!HasBinaryOperands(expression, right, operation, this->_diagnostics.get().diagnosticsList,
                                 diagnosticsBefore))
               return nullptr;
          source.endPosition = Peek(-1).location.endPosition;
          expression = std::unique_ptr<BinaryOperatorNode, ASTDeleter>(
               new (context) BinaryOperatorNode(std::move(expression), Operator::Comma, std::move(right), source));
     }
     return expression;
}
NodePointer ecpps::ast::AST::ParseCondition(ASTContext& context)
{
     const trace::Scope scope{"condition", TraceDetail()};
     const trace::ProductionGuard production{this, __func__, _position};
     // TODO: decl-specifier-seq declarator brace-or-equal-initialiser
     const auto diagnosticsBefore = this->_diagnostics.get().diagnosticsList.size();
     auto condition = ParseExpression(context);
     if (condition == nullptr && this->_diagnostics.get().diagnosticsList.size() == diagnosticsBefore)
          ReportSyntaxError(this->_diagnostics.get().diagnosticsList, "Expected an expression in the condition.",
                            Peek().location);
     return condition;
}

#ifdef __clang__
#pragma GCC diagnostic pop
#endif

NodePointer ecpps::ast::AST::ParseStatement(ASTContext& context)
{
     const trace::ProductionGuard production{this, __func__, _position};
     auto source = this->Peek().location;
     if (Peek().type == TokenType::Identifier && Peek(1).type == TokenType::Colon)
     {
          const auto& name = std::get<InternedString>(Peek().value);
          Advance();
          Advance();

          return std::unique_ptr<LabelNode, ecpps::ast::ASTDeleter>(new (context) LabelNode(name, source));
     }
     if (Peek().type == TokenType::Keyword)
     {
          if (std::get<InternedString>(Peek().value) == "goto" && Peek(1).type == TokenType::Identifier)
          {
               const trace::Scope statement{"goto statement", TraceDetail()};
               Advance();
               const auto& name = std::get<InternedString>(Peek().value);
               Advance();
               if (!Match(TokenType::SemiColon))
               {
                    ReportSyntaxError(this->_diagnostics.get().diagnosticsList,
                                      ExpectedTokenMessage("';' after the goto statement", Peek()), Peek().location);
                    return nullptr;
               }

               return std::unique_ptr<GotoNode, ecpps::ast::ASTDeleter>(new (context) GotoNode(name, source));
          }
          if (std::get<InternedString>(Peek().value) == "return")
          {
               const trace::Scope statement{"return statement", TraceDetail()};

               Advance();
               if (Match(TokenType::SemiColon))
                    return std::unique_ptr<ReturnNode, ecpps::ast::ASTDeleter>(new (context)
                                                                                    ReturnNode(nullptr, source));
               const auto diagnosticsBefore = this->_diagnostics.get().diagnosticsList.size();
               auto value = ParseExpression(context);
               if (value == nullptr && this->_diagnostics.get().diagnosticsList.size() == diagnosticsBefore)
                    ReportSyntaxError(this->_diagnostics.get().diagnosticsList,
                                      "Expected an expression after 'return'.", Peek().location);
               source.endPosition = Peek().location.endPosition;
               if (!Match(TokenType::SemiColon))
               {
                    ReportSyntaxError(this->_diagnostics.get().diagnosticsList,
                                      ExpectedTokenMessage("';' after the return statement", Peek()), Peek().location);
               }
               return std::unique_ptr<ReturnNode, ecpps::ast::ASTDeleter>(new (context)
                                                                               ReturnNode(std::move(value), source));
          }
          if (std::get<InternedString>(Peek().value) == "break")
          {
               const trace::Scope statement{"break statement", TraceDetail()};

               Advance();

               if (!Match(TokenType::SemiColon))
               {
                    ReportSyntaxError(this->_diagnostics.get().diagnosticsList,
                                      ExpectedTokenMessage("';' after the break statement", Peek()), Peek().location);
               }
               return std::unique_ptr<BreakNode, ecpps::ast::ASTDeleter>(new (context) BreakNode(source));
          }
          if (std::get<InternedString>(Peek().value) == "continue")
          {
               const trace::Scope statement{"continue statement", TraceDetail()};

               Advance();

               if (!Match(TokenType::SemiColon))
               {
                    ReportSyntaxError(this->_diagnostics.get().diagnosticsList,
                                      ExpectedTokenMessage("';' after the continue statement", Peek()),
                                      Peek().location);
               }
               return std::unique_ptr<ContinueNode, ecpps::ast::ASTDeleter>(new (context) ContinueNode(source));
          }
          if (std::get<InternedString>(Peek().value) == "if")
          {
               const trace::Scope statement{"if statement", TraceDetail()};
               Advance();
               return ParseIfStatement(context);
          }
          if (std::get<InternedString>(Peek().value) == "while")
          {
               const trace::Scope statement{"while statement", TraceDetail()};

               Advance();
               return ParseWhileStatement(context);
          }
          if (std::get<InternedString>(Peek().value) == "for")
          {
               const trace::Scope statement{"for statement", TraceDetail()};

               Advance();
               return ParseForStatement(context);
          }
          if (std::get<InternedString>(Peek().value) == "do")
          {
               const trace::Scope statement{"do statement", TraceDetail()};

               Advance();
               return ParseDoWhileStatement(context);
          }
     }
     if (IsDeclarationStart(context)) return ParseDeclarationStatement(context);
     return ParseExpressionStatement(context);
}
NodePointer ecpps::ast::AST::ParseIfStatement(ASTContext& context)
{
     const trace::ProductionGuard production{this, __func__, _position};
     auto source = this->Peek().location;

     bool hadLeftParen = true;
     if (!Match(TokenType::LeftParenthesis))
     {
          hadLeftParen = false;
          ReportSyntaxError(this->_diagnostics.get().diagnosticsList, ExpectedTokenMessage("'(' after 'if'", Peek()),
                            Peek().location);
     }
     auto condition = ParseCondition(context);
     if (!Match(TokenType::RightParenthesis))
     {
          auto diagnostic = std::make_unique<diagnostics::SyntaxError>(
               ExpectedTokenMessage("')' after the if condition", Peek()), Peek().location);
          if (!hadLeftParen)
               diagnostic->SubDiagnostics().push_back(std::make_unique<diagnostics::Information>(
                    "hint", "The condition needs to be parenthesised", source));
          this->_diagnostics.get().diagnosticsList.push_back(std::move(diagnostic));
     }
     std::vector<NodePointer> body{};
     std::vector<NodePointer> elseBody{};

     {
          const trace::Scope branch{"then branch", TraceDetail()};
          ParseBodyOrStatement(context, body);
     }

     if (Peek().type == TokenType::Keyword && Peek().AsKeyword() == "else")
     {
          Advance();
          const trace::Scope branch{"else branch", TraceDetail()};
          if (Match(TokenType::LeftBrace)) ParseBlockBody(context, elseBody);
          else
               ParseBodyOrStatement(context, elseBody);
     }

     source.endPosition = Peek(-1).location.endPosition;
     return std::unique_ptr<IfStatementNode, ecpps::ast::ASTDeleter>(
          new (context) IfStatementNode(std::move(condition), std::move(body), std::move(elseBody), source));
}
NodePointer ecpps::ast::AST::ParseWhileStatement(ASTContext& context)
{
     const trace::ProductionGuard production{this, __func__, _position};
     auto source = this->Peek().location;

     bool hadLeftParen = true;
     if (!Match(TokenType::LeftParenthesis))
     {
          hadLeftParen = false;
          ReportSyntaxError(this->_diagnostics.get().diagnosticsList, ExpectedTokenMessage("'(' after 'while'", Peek()),
                            Peek().location);
     }
     auto condition = ParseCondition(context);
     if (!Match(TokenType::RightParenthesis))
     {
          auto diagnostic = std::make_unique<diagnostics::SyntaxError>(
               ExpectedTokenMessage("')' after the while condition", Peek()), Peek().location);
          if (!hadLeftParen)
               diagnostic->SubDiagnostics().push_back(std::make_unique<diagnostics::Information>(
                    "hint", "The condition needs to be parenthesised", source));
          this->_diagnostics.get().diagnosticsList.push_back(std::move(diagnostic));
     }
     std::vector<NodePointer> body{};

     if (Match(TokenType::LeftBrace)) ParseBlockBody(context, body);
     else
          ParseBodyOrStatement(context, body);

     source.endPosition = Peek(-1).location.endPosition;
     return std::unique_ptr<WhileStatementNode, ecpps::ast::ASTDeleter>(
          new (context) WhileStatementNode(std::move(condition), std::move(body), source));
}
NodePointer ecpps::ast::AST::ParseForStatement(ASTContext& context)
{
     const trace::ProductionGuard production{this, __func__, _position};
     auto source = this->Peek().location;

     bool hadLeftParen = true;
     if (!Match(TokenType::LeftParenthesis))
     {
          hadLeftParen = false;
          ReportSyntaxError(this->_diagnostics.get().diagnosticsList, ExpectedTokenMessage("'(' after 'for'", Peek()),
                            Peek().location);
     }

     auto init = ParseStatement(context);
     auto condition = Peek().type == TokenType::SemiColon ? nullptr : ParseCondition(context);
     if (!Match(TokenType::SemiColon))
     {
          this->_diagnostics.get().diagnosticsList.push_back(
               diagnostics::DiagnosticsBuilder<diagnostics::SyntaxError>{}.Build(
                    ExpectedTokenMessage("';' between the for-loop condition and iteration expression", Peek()),
                    Peek().location));
     }
     auto expression = Peek().type == TokenType::RightParenthesis ? nullptr : ParseExpression(context);

     if (!Match(TokenType::RightParenthesis))
     {
          auto diagnostic = std::make_unique<diagnostics::SyntaxError>(
               ExpectedTokenMessage("')' after the for-loop clauses", Peek()), Peek().location);
          if (!hadLeftParen)
               diagnostic->SubDiagnostics().push_back(std::make_unique<diagnostics::Information>(
                    "hint", "The condition needs to be parenthesised", source));
          this->_diagnostics.get().diagnosticsList.push_back(std::move(diagnostic));
     }
     std::vector<NodePointer> body{};

     if (Match(TokenType::LeftBrace)) ParseBlockBody(context, body);
     else
          ParseBodyOrStatement(context, body);

     source.endPosition = Peek(-1).location.endPosition;
     return std::unique_ptr<ForStatementNode, ecpps::ast::ASTDeleter>(new (context) ForStatementNode(
          std::move(init), std::move(condition), std::move(expression), std::move(body), source));
}
NodePointer ecpps::ast::AST::ParseDoWhileStatement(ASTContext& context)
{
     const trace::ProductionGuard production{this, __func__, _position};
     auto source = this->Peek().location;

     std::vector<NodePointer> body{};

     if (Match(TokenType::LeftBrace)) ParseBlockBody(context, body);
     else
          ParseBodyOrStatement(context, body);

     if (Peek().type != TokenType::Keyword || Peek().AsKeyword() != "while")
     {
          ReportSyntaxError(this->_diagnostics.get().diagnosticsList,
                            ExpectedTokenMessage("'while' after the do-statement body", Peek()), Peek().location);
          return nullptr;
     }
     Advance();

     bool hadLeftParen = true;
     if (!Match(TokenType::LeftParenthesis))
     {
          hadLeftParen = false;
          ReportSyntaxError(this->_diagnostics.get().diagnosticsList, ExpectedTokenMessage("'(' after 'while'", Peek()),
                            Peek().location);
     }
     auto condition = ParseCondition(context);
     if (!Match(TokenType::RightParenthesis))
     {
          auto diagnostic = std::make_unique<diagnostics::SyntaxError>(
               ExpectedTokenMessage("')' after the do/while condition", Peek()), Peek().location);
          if (!hadLeftParen)
               diagnostic->SubDiagnostics().push_back(std::make_unique<diagnostics::Information>(
                    "hint", "The condition needs to be parenthesised", source));
          this->_diagnostics.get().diagnosticsList.push_back(std::move(diagnostic));
     }

     if (!Match(TokenType::SemiColon))
     {
          ReportSyntaxError(this->_diagnostics.get().diagnosticsList,
                            ExpectedTokenMessage("';' after the do/while statement", Peek()), Peek().location);
     }

     source.endPosition = Peek(-1).location.endPosition;
     return std::unique_ptr<DoWhileStatementNode, ecpps::ast::ASTDeleter>(
          new (context) DoWhileStatementNode(std::move(condition), std::move(body), source));
}

NodePointer ecpps::ast::AST::ParseExpressionStatement(ASTContext& context)
{
     const trace::Scope scope{"expression statement", TraceDetail()};
     const trace::ProductionGuard production{this, __func__, _position};
     if (Match(TokenType::SemiColon)) return nullptr;

     const auto diagnosticsBefore = this->_diagnostics.get().diagnosticsList.size();
     auto expression = ParseExpression(context);
     if (expression == nullptr)
     {
          if (this->_diagnostics.get().diagnosticsList.size() == diagnosticsBefore)
               ReportSyntaxError(this->_diagnostics.get().diagnosticsList,
                                 ExpectedTokenMessage("an expression", Peek()), Peek().location);
          return nullptr;
     }

     if (!Match(TokenType::SemiColon))
          ReportSyntaxError(this->_diagnostics.get().diagnosticsList,
                            ExpectedTokenMessage("';' after the expression statement", Peek()), Peek().location);

     return expression;
}

ecpps::ast::FunctionParameter ecpps::ast::AST::ParseFunctionParameter(ASTContext& context)
{
     const trace::Scope scope{"parameter", TraceDetail()};
     const trace::ProductionGuard production{this, __func__, _position};
     // TODO: Attributes
     // TODO: explicit this

     FunctionParameter parameter{};
     auto typeId = ParseTypeId(context);
     if (typeId.value == nullptr) return parameter;
     parameter.type = std::move(typeId.value);

     if (IsOperatorToken(Peek(), "..."))
     {
          Advance();
          parameter.isParameterPack = true;
     }
     if (Peek().type != TokenType::RightParenthesis && Peek().type != TokenType::Operator)
     {
          auto declarator = ParseDeclarator(context);
          if (declarator.has_value())
          {
               const bool isComplex =
                    declarator->nested != nullptr || !declarator->ptrOperators.empty() || !declarator->suffixes.empty();
               auto* nameDeclarator = &*declarator;
               while (nameDeclarator->nested != nullptr) nameDeclarator = nameDeclarator->nested.get();
               if (isComplex)
               {
                    if (const auto* identifier =
                             dynamic_cast<const IdentifierNode*>(nameDeclarator->declaredIdExpression.get()))
                         parameter.name = std::unique_ptr<IdentifierNode, ASTDeleter>(
                              new (context) IdentifierNode(identifier->Value(), identifier->Source()));
                    parameter.syntax = std::make_shared<Declarator>(std::move(*declarator));
               }
               else
                    parameter.name = std::move(declarator->declaredIdExpression);
          }
     }

     if (IsOperatorToken(Peek(), "="))
     {
          Advance();
          parameter.defaultInitialiser = ParseAssignmentExpression(context);
     }
     return parameter;
}

void ecpps::ast::AST::ParseVirtSpecifierSeq(bool& isOverride, bool& isFinal)
{
     const trace::ProductionGuard production{this, __func__, _position};
     for (trace::ProgressGuard progress; true;)
     {
          progress.Check(_position, __func__);
          const auto& token = Peek();
          if (IsWord(token, "override"))
          {
               if (isOverride)
                    this->_diagnostics.get().diagnosticsList.push_back(std::make_unique<diagnostics::SyntaxError>(
                         "Duplicate 'override' virt-specifier", token.location));
               isOverride = true;
          }
          else if (IsWord(token, "final"))
          {
               if (isFinal)
                    this->_diagnostics.get().diagnosticsList.push_back(std::make_unique<diagnostics::SyntaxError>(
                         "Duplicate 'final' virt-specifier", token.location));
               isFinal = true;
          }
          else
          {
               break;
          }
          Advance();
     }
}

void ecpps::ast::AST::SynchroniseStatement(void)
{
     int braceDepth = 0;
     for (trace::ProgressGuard progress; !AtEnd();)
     {
          progress.Check(_position, __func__);
          const auto type = Peek().type;
          if (type == TokenType::LeftBrace)
          {
               braceDepth++;
          }
          else if (type == TokenType::RightBrace)
          {
               if (braceDepth == 0) return;
               braceDepth--;
          }
          else if (type == TokenType::SemiColon && braceDepth == 0)
          {
               Advance();
               return;
          }
          Advance();
     }
}

void ecpps::ast::AST::ParseBlockBody(ASTContext& context, std::vector<NodePointer>& body)
{
     const trace::ProductionGuard production{this, __func__, _position};
     for (trace::ProgressGuard progress; !AtEnd() && Peek().type != TokenType::RightBrace;)
     {
          progress.Check(_position, __func__);
          const auto before = CurrentPosition();
          const auto diagnosticsBefore = this->_diagnostics.get().diagnosticsList.size();
          const auto start = Peek();

          auto statement = ParseStatement(context);
          if (statement != nullptr)
          {
               body.push_back(std::move(statement));
               continue;
          }

          if (start.type != TokenType::SemiColon &&
              this->_diagnostics.get().diagnosticsList.size() == diagnosticsBefore)
               ReportSyntaxError(this->_diagnostics.get().diagnosticsList, ExpectedTokenMessage("a statement", start),
                                 start.location);

          if (CurrentPosition() == before || this->_diagnostics.get().diagnosticsList.size() > diagnosticsBefore)
               SynchroniseStatement();
     }

     if (!Match(TokenType::RightBrace))
          this->_diagnostics.get().diagnosticsList.push_back(
               std::make_unique<diagnostics::SyntaxError>("Expected '}' at the end of the block.", Peek().location));
}

void ecpps::ast::AST::ParseBodyOrStatement(ASTContext& context, std::vector<NodePointer>& body)
{
     const trace::ProductionGuard production{this, __func__, _position};
     if (Match(TokenType::LeftBrace))
     {
          ParseBlockBody(context, body);
          return;
     }
     const auto start = Peek();
     const auto before = CurrentPosition();
     const auto diagnosticsBefore = this->_diagnostics.get().diagnosticsList.size();
     auto statement = ParseStatement(context);
     if (statement != nullptr)
     {
          body.push_back(std::move(statement));
          return;
     }

     if (start.type != TokenType::SemiColon && this->_diagnostics.get().diagnosticsList.size() == diagnosticsBefore)
          ReportSyntaxError(this->_diagnostics.get().diagnosticsList, ExpectedTokenMessage("a statement", start),
                            start.location);
     if (CurrentPosition() == before || this->_diagnostics.get().diagnosticsList.size() > diagnosticsBefore)
          SynchroniseStatement();
}

NodePointer ecpps::ast::AST::ParseStaticAssertDeclaration(ASTContext& context)
{
     const trace::Scope scope{"static assertion", TraceDetail()};
     const trace::ProductionGuard production{this, __func__, _position};
     auto source = Peek().location;
     if (!Match(TokenType::Keyword) || Peek(-1).AsKeyword() != "static_assert")
          throw TracedException("Expected a static_assert-declaration");

     if (!Match(TokenType::LeftParenthesis))
     {
          ReportSyntaxError(this->_diagnostics.get().diagnosticsList,
                            ExpectedTokenMessage("'(' after 'static_assert'", Peek()), Peek().location);
          return nullptr;
     }
     const auto diagnosticsBefore = this->_diagnostics.get().diagnosticsList.size();
     auto condition = ParseConditionalExpression(context);
     if (condition == nullptr && this->_diagnostics.get().diagnosticsList.size() == diagnosticsBefore)
          ReportSyntaxError(this->_diagnostics.get().diagnosticsList,
                            "Expected a constant expression in the static assertion.", Peek().location);
     NodePointer message = nullptr;
     if (Peek().type == TokenType::Operator && Peek().AsOperator() == ",")
     {
          Advance();
          // TODO: C++ed8 expression
          if (Peek().type == TokenType::Literal && std::holds_alternative<StringLiteral>(Peek().value))
          {
               message = std::unique_ptr<StringLiteralNode, ecpps::ast::ASTDeleter>(
                    new (context) StringLiteralNode(std::get<StringLiteral>(Peek().value).value, Peek().location));
               Advance();
          }
          else
               ReportSyntaxError(this->_diagnostics.get().diagnosticsList,
                                 ExpectedTokenMessage("a string literal after ','", Peek()), Peek().location);
     }
     if (!Match(TokenType::RightParenthesis))
     {
          ReportSyntaxError(this->_diagnostics.get().diagnosticsList,
                            ExpectedTokenMessage("')' after the static assertion", Peek()), Peek().location);
          return nullptr;
     }
     source.endPosition = Peek().location.endPosition;
     if (!Match(TokenType::SemiColon))
     {
          ReportSyntaxError(this->_diagnostics.get().diagnosticsList,
                            ExpectedTokenMessage("';' after the static assertion", Peek()), Peek().location);
          return nullptr;
     }
     return std::unique_ptr<StaticAssertNode, ecpps::ast::ASTDeleter>(
          new (context) StaticAssertNode(std::move(condition), std::move(message), source));
}
