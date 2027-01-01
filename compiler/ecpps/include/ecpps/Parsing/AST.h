#pragma once
#include <ecpps/utilitieslib/Trace.h>

#include <ecpps/utilitieslib/SBOVector.h>
#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <variant>
#include <vector>

#include <ecpps/Diagnostics/Diagnostics.h>
#include <ecpps/Diagnostics/Error.h>
#include <ecpps/Machine/Mangling.h>
#include <ecpps/Parsing/ASTContext.h>
#include <ecpps/Parsing/Tokeniser.h>

namespace ecpps::ast
{
     constexpr std::size_t PrettyIndent = 5;

     class Node
     {
     public:
          explicit Node(Location location) : _location(location)
          {
          }
          virtual ~Node(void);

          [[nodiscard]] virtual std::string ToString(std::size_t indent) const = 0;

          [[nodiscard]] const Location& Source(void) const noexcept
          {
               return this->_location;
          }

     private:
          Location _location;
     };
     using ASTDeleter = BumpAllocator::Deleter<Node>;
     using NodePointer = std::unique_ptr<Node, ASTDeleter>;

     enum struct ConstantExpressionSpecifier : std::uint_fast8_t
     {
          None,
          Constexpr,
          Consteval,
          Constinit,
     };
     enum struct StorageClassSpecifier : std::uint8_t
     {
          None = 0,
          Static = 1,
          ThreadLocal = 2,
          Extern = 4,
          Mutable = 8,
     };
     constexpr bool operator&(StorageClassSpecifier a, StorageClassSpecifier b)
     {
          return (std::to_underlying(a) & std::to_underlying(b)) != 0;
     }
     constexpr void operator|=(StorageClassSpecifier& a, StorageClassSpecifier b)
     {
          a = static_cast<StorageClassSpecifier>(std::to_underlying(a) | std::to_underlying(b));
     }

     enum struct Operator : std::uint_fast8_t
     {
          Function,              // ()
          Subscript,             // []
          Ellipsis,              // ...
          QuestionMark,          // ?
          FullStop,              // .
          PointerToMemberObject, // .*
          Arrow,                 // ->
          PointerToMember,       // ->*
          Tilde,                 // ~
          Exclamation,           // !

          Plus,             // +
          Minus,            // -
          Asterisk,         // *
          Solidus,          // /
          Percent,          // %
          CircumflexAccent, // ^
          Ampersand,        // &
          VerticalLine,     // |
          Assignment,       // =
          PlusAssign,       // +=
          MinusAssign,      // -=
          MultiplyAssign,   // *=
          DivideAssign,     // /=
          ModuloAssign,     // %=
          XorAssign,        // ^=
          AndAssign,        // &=
          OrAssign,         // |=

          EqualsSign,       // ==
          NotEqual,         // !=
          Less,             // <
          Greater,          // >
          LessEqual,        // <=
          GreaterEqual,     // >=
          Spaceship,        // <=>
          LogicalAnd,       // &&
          LogicalOr,        // ||
          LeftShift,        // <<
          RightShift,       // >>
          LeftShiftAssign,  // >>=
          RightShiftAssign, // <<=
          Increment,        // ++
          Decrement,        // --
          Comma,            // ,

          New,    // new
          Delete, // delete
     };
     [[nodiscard]] std::string ToString(Operator op) noexcept;

     class AttributeNode : public Node
     {
     public:
          explicit AttributeNode(InternedString name, SBOVector<Token> arguments, Location source)
              : Node(source), _name(name), _arguments(std::move(arguments))
          {
          }
          [[nodiscard]] std::string ToString([[maybe_unused]] std::size_t indent) const override;
          [[nodiscard]] InternedString Name(void) const noexcept
          {
               return this->_name;
          }
          [[nodiscard]] const SBOVector<Token>& Arguments(void) const noexcept
          {
               return this->_arguments;
          }

     private:
          InternedString _name;
          SBOVector<Token> _arguments;
     };

     enum struct ExplicitThisSpecifier : bool
     {
          Yes = true,
          No = false,
     };

     struct PtrOperator
     {
          enum struct Kind : std::uint8_t
          {
               Pointer,
               LValueReference,
               RValueReference,
               PointerToMember,
          };

          Kind kind = Kind::Pointer;
          bool isConst = false;
          bool isVolatile = false;
          NodePointer nestedNameSpecifier{};
          std::vector<std::unique_ptr<AttributeNode, ecpps::ast::ASTDeleter>> attributes{};
          Location location;
     };
     enum struct RefQualifier : std::uint8_t
     {
          None,
          LValue,
          RValue,
     };

     struct NoexceptSpecifier
     {
          bool isPresent = false;
          NodePointer condition{};
     };
     struct ArrayBound
     {
          NodePointer size{}; // nullptr => unbounded: T[]
          std::vector<std::unique_ptr<ecpps::ast::AttributeNode, ecpps::ast::ASTDeleter>> attributes{};
          Location location;
     };

     struct Declarator;
     struct FunctionParameter
     {
          SBOVector<std::unique_ptr<AttributeNode, ASTDeleter>> attributes{};
          ExplicitThisSpecifier explicitThis{};
          NodePointer type{};
          NodePointer name{};
          std::shared_ptr<ecpps::ast::Declarator> syntax{};
          NodePointer defaultInitialiser{};
          bool isParameterPack = false;
     };
     struct TemplateTypeParameter
     {
          // TODO: NodePointer constraint;
          NodePointer name;
          NodePointer defaultValue;
          bool isVariadic = false;
     };
     using TemplateParameter = std::variant<FunctionParameter,
                                            TemplateTypeParameter>; // TODO: [C++ed8] type-tt-parameter,
                                                                    // variable-tt-parameter, concept-tt-parameter
     struct TemplateHead
     {
          bool hasError = false;
          bool isExplicitSpecialisation = false;
          std::vector<TemplateParameter> parameters{};
          // TODO: requires-clause
          [[nodiscard]] static TemplateHead ErrorHead(void)
          {
               return {.hasError = true};
          }
          [[nodiscard]] static TemplateHead ErrorHead(TemplateHead head)
          {
               head.hasError = true;
               return head;
          }
     };

     struct FunctionParameterList
     {
          std::vector<FunctionParameter> parameters{};
          [[nodiscard]] std::string ToString(void) const;
     };
     struct ParametersAndQualifiers
     {
          std::vector<FunctionParameter> parameters{};
          bool isVariadic = false;
          bool isConst = false;
          bool isVolatile = false;
          RefQualifier refQualifier = RefQualifier::None;
          NoexceptSpecifier noexceptSpecifier{};
          std::vector<std::unique_ptr<ecpps::ast::AttributeNode, ecpps::ast::ASTDeleter>> attributes{};
          NodePointer trailingReturnType{};
          Location location;
     };
     using DeclaratorSuffix = std::variant<ArrayBound, ParametersAndQualifiers>;

     enum struct DeclaratorKind : std::uint8_t
     {
          Plain,
          Pointer,
          Array,
          Function,
     };

     struct Declarator
     {
          std::vector<PtrOperator> ptrOperators{};
          std::unique_ptr<Declarator> nested{};
          NodePointer declaredIdExpression{};
          bool isParameterPack = false;
          std::vector<std::unique_ptr<ecpps::ast::AttributeNode, ecpps::ast::ASTDeleter>> attributes{};
          std::vector<DeclaratorSuffix> suffixes{};
          Location location;

          [[nodiscard]] DeclaratorKind Kind(void) const noexcept
          {
               if (nested != nullptr)
               {
                    const auto inner = nested->Kind();
                    if (inner != DeclaratorKind::Plain) return inner;
               }
               if (!suffixes.empty())
                    return std::holds_alternative<ParametersAndQualifiers>(suffixes.front()) ? DeclaratorKind::Function
                                                                                             : DeclaratorKind::Array;
               if (!ptrOperators.empty()) return DeclaratorKind::Pointer;
               return DeclaratorKind::Plain;
          }

          [[nodiscard]] bool IsFunction(void) const noexcept
          {
               return Kind() == DeclaratorKind::Function;
          }
     };
     enum struct FunctionBodyKind : std::uint8_t
     {
          None,
          Block,     // { ... }
          Defaulted, // = default
          Deleted,   // = delete
     };

     struct FunctionSignature
     {
          NodePointer type{};
          bool isFriend{};
          bool isInline{};
          bool isExtern{};
          StorageClassSpecifier storageClassSpecifier{};
          bool isVariadic{};
          NoexceptSpecifier noexceptSpecifier{};
          std::optional<InternedString> externOptional = std::nullopt;
          ConstantExpressionSpecifier constexprSpecifier{};
          SBOVector<std::unique_ptr<AttributeNode, ASTDeleter>> attributes{};
          NodePointer name;
          abi::CallingConventionName callingConvention;
          FunctionParameterList parameters{};
          bool isConst{};
          bool isVolatile{};
          RefQualifier refQualifier{};
          // TODO: Trailing return types

          [[nodiscard]] std::string ToString(void) const;

          explicit FunctionSignature(NodePointer type, bool isFriend, bool isInline,
                                     ConstantExpressionSpecifier constexprSpecifier,
                                     SBOVector<std::unique_ptr<AttributeNode, ASTDeleter>> attributes, NodePointer name,
                                     const abi::CallingConventionName callingConvention)
              : type(std::move(type)), isFriend(isFriend), isInline(isInline), constexprSpecifier(constexprSpecifier),
                attributes(std::move(attributes)), name(std::move(name)), callingConvention(callingConvention)
          {
          }
     };

     class FunctionDeclarationNode final : public Node
     {
     public:
          explicit FunctionDeclarationNode(FunctionSignature signature, Location source)
              : Node(source), _signature(std::move(signature))
          {
          }

          [[nodiscard]] std::string ToString(std::size_t indent) const override;

          [[nodiscard]] const FunctionSignature& Signature(void) const noexcept
          {
               return this->_signature;
          }

     private:
          FunctionSignature _signature;
     };

     class InitialiserListNode final : public Node
     {
     public:
          explicit InitialiserListNode(std::vector<NodePointer> initialisers, Location source)
              : Node(source), _initialisers(std::move(initialisers))
          {
          }
          [[nodiscard]] const std::vector<NodePointer>& Initialisers(void) const noexcept
          {
               return this->_initialisers;
          }
          [[nodiscard]] std::string ToString(std::size_t indent) const override;

     private:
          std::vector<NodePointer> _initialisers;
     };

     struct MemberInitialiser
     {
          NodePointer target{};
          std::unique_ptr<InitialiserListNode, ASTDeleter> arguments{};
          bool isBraced{};
          bool isPackExpansion{};
     };

     class FunctionDefinitionNode final : public Node
     {
     public:
          explicit FunctionDefinitionNode(FunctionSignature signature, SBOVector<NodePointer> body, Location source,
                                          FunctionBodyKind bodyKind = FunctionBodyKind::Block,
                                          std::vector<MemberInitialiser> memberInitialisers = {})
              : Node(source), _signature(std::move(signature)), _body(std::move(body)), _bodyKind(bodyKind),
                _memberInitialisers(std::move(memberInitialisers))
          {
          }

          [[nodiscard]] std::string ToString(std::size_t indent) const override;

          [[nodiscard]] const FunctionSignature& Signature(void) const noexcept
          {
               return this->_signature;
          }
          [[nodiscard]] const SBOVector<NodePointer>& Body(void) const noexcept
          {
               return this->_body;
          }
          [[nodiscard]] FunctionBodyKind BodyKind(void) const noexcept
          {
               return this->_bodyKind;
          }

          [[nodiscard]] const std::vector<MemberInitialiser>& MemberInitialisers(void) const noexcept
          {
               return this->_memberInitialisers;
          }

     private:
          FunctionSignature _signature;
          SBOVector<NodePointer> _body;
          FunctionBodyKind _bodyKind{FunctionBodyKind::Block};
          std::vector<MemberInitialiser> _memberInitialisers;
     };
     class CastNode final : public Node
     {
     public:
          enum struct CastType : std::uint8_t
          {
               StaticCast,
               DynamicCast,
               ReinterpretCast,
               ConstCast,
          };
          explicit CastNode(NodePointer operand, NodePointer type, const CastType category, Location source)
              : Node(source), _expression(std::move(operand)), _type(std::move(type)), _castType(category)
          {
          }

          [[nodiscard]] std::string ToString(std::size_t indent) const override;

          [[nodiscard]] const NodePointer& Operand(void) const noexcept
          {
               return this->_expression;
          }
          [[nodiscard]] const NodePointer& Type(void) const noexcept
          {
               return this->_type;
          }
          [[nodiscard]] CastType Category(void) const noexcept
          {
               return this->_castType;
          }

     private:
          NodePointer _expression;
          NodePointer _type;
          CastType _castType;
     };

     class TemplateNode : public Node
     {
     public:
          explicit TemplateNode(TemplateHead head, NodePointer declaration, Location source)
              : Node(source), _head(std::move(head)), _declarationNode(std::move(declaration))
          {
          }
          [[nodiscard]] const TemplateHead& Head(void) const noexcept
          {
               return this->_head;
          }
          [[nodiscard]] const NodePointer& Declaration(void) const noexcept
          {
               return this->_declarationNode;
          }
          [[nodiscard]] bool IsExplicitSpecialisation(void) const noexcept
          {
               return this->_head.isExplicitSpecialisation;
          }

          [[nodiscard]] std::string ToString(std::size_t indent) const override;

     private:
          TemplateHead _head;
          NodePointer _declarationNode;
     };

     class ExplicitSpecialisationNode final : public TemplateNode
     {
     public:
          using TemplateNode::TemplateNode;
     };

     class PartialSpecialisationNode final : public TemplateNode
     {
     public:
          using TemplateNode::TemplateNode;
     };

     // Not a template
     class CallOperatorNode final : public Node
     {
     public:
          explicit CallOperatorNode(NodePointer function, SBOVector<NodePointer> arguments, Location source)
              : Node(source), _function(std::move(function)), _arguments(std::move(arguments))
          {
          }

          [[nodiscard]] std::string ToString(std::size_t indent) const override;

          [[nodiscard]] const NodePointer& Function(void) const noexcept
          {
               return this->_function;
          }
          [[nodiscard]] const SBOVector<NodePointer>& Arguments(void) const noexcept
          {
               return this->_arguments;
          }

     private:
          NodePointer _function;
          SBOVector<NodePointer> _arguments;
     };

     class SubscriptOperatorNode final : public Node
     {
     public:
          explicit SubscriptOperatorNode(NodePointer object, SBOVector<NodePointer> arguments, Location source)
              : Node(source), _object(std::move(object)), _arguments(std::move(arguments))
          {
          }

          [[nodiscard]] const NodePointer& Object(void) const noexcept
          {
               return this->_object;
          }
          [[nodiscard]] const SBOVector<NodePointer>& Arguments(void) const noexcept
          {
               return this->_arguments;
          }
          [[nodiscard]] std::string ToString(std::size_t indent) const override;

     private:
          NodePointer _object;
          SBOVector<NodePointer> _arguments;
     };

     class IdentifierNode;

     class ThisNode final : public Node
     {
     public:
          explicit ThisNode(Location source) : Node(source)
          {
          }
          [[nodiscard]] std::string ToString(std::size_t indent) const override;
     };

     enum struct UnaryOperatorType : std::uint_fast8_t
     {
          Prefix,
          Postfix,
     };

     class UnaryOperatorNode final : public Node
     {
     public:
          explicit UnaryOperatorNode(Operator value, NodePointer operand, const UnaryOperatorType type, Location source)
              : Node(source), _value(value), _operand(std::move(operand)), _type(type)
          {
          }
          [[nodiscard]] const Operator& Value(void) const noexcept
          {
               return this->_value;
          }
          [[nodiscard]] const NodePointer& Operand(void) const noexcept
          {
               return this->_operand;
          }
          [[nodiscard]] UnaryOperatorType UnaryType(void) const noexcept
          {
               return this->_type;
          }
          [[nodiscard]] std::string ToString(std::size_t indent) const override;

     private:
          Operator _value;
          NodePointer _operand;
          UnaryOperatorType _type;
     };

     class BinaryOperatorNode final : public Node
     {
     public:
          explicit BinaryOperatorNode(NodePointer left, Operator value, NodePointer right, Location source)
              : Node(source), _left(std::move(left)), _value(value), _right(std::move(right))
          {
          }
          [[nodiscard]] const Operator& Value(void) const noexcept
          {
               return this->_value;
          }
          [[nodiscard]] const NodePointer& Left(void) const noexcept
          {
               return this->_left;
          }
          [[nodiscard]] const NodePointer& Right(void) const noexcept
          {
               return this->_right;
          }
          [[nodiscard]] std::string ToString(std::size_t indent) const override;

     private:
          NodePointer _left;
          Operator _value;
          NodePointer _right;
     };
     class IfStatementNode final : public Node
     {
     public:
          explicit IfStatementNode(NodePointer condition, std::vector<NodePointer> body,
                                   std::vector<NodePointer> elseBody, Location source)
              : Node(source), _condition(std::move(condition)), _body(std::move(body)), _elseBody(std::move(elseBody))
          {
          }
          [[nodiscard]] const NodePointer& Condition(void) const noexcept
          {
               return this->_condition;
          }
          [[nodiscard]] const std::vector<NodePointer>& Body(void) const noexcept
          {
               return this->_body;
          }
          [[nodiscard]] const std::vector<NodePointer>& ElseBody(void) const noexcept
          {
               return this->_elseBody;
          }
          [[nodiscard]] std::string ToString(std::size_t indent) const override;

     private:
          NodePointer _condition;
          std::vector<NodePointer> _body;
          std::vector<NodePointer> _elseBody;
     };
     class WhileStatementNode final : public Node
     {
     public:
          explicit WhileStatementNode(NodePointer condition, std::vector<NodePointer> body, Location source)
              : Node(source), _condition(std::move(condition)), _body(std::move(body))
          {
          }
          [[nodiscard]] const NodePointer& Condition(void) const noexcept
          {
               return this->_condition;
          }
          [[nodiscard]] const std::vector<NodePointer>& Body(void) const noexcept
          {
               return this->_body;
          }
          [[nodiscard]] std::string ToString(std::size_t indent) const override;

     private:
          NodePointer _condition;
          std::vector<NodePointer> _body;
     };
     class ForStatementNode final : public Node
     {
     public:
          explicit ForStatementNode(NodePointer init, NodePointer condition, NodePointer expression,
                                    std::vector<NodePointer> body, Location source)
              : Node(source), _init(std::move(init)), _condition(std::move(condition)),
                _expression(std::move(expression)), _body(std::move(body))
          {
          }
          [[nodiscard]] const NodePointer& InitStatement(void) const noexcept
          {
               return this->_init;
          }
          [[nodiscard]] const NodePointer& Condition(void) const noexcept
          {
               return this->_condition;
          }
          [[nodiscard]] const NodePointer& Expression(void) const noexcept
          {
               return this->_expression;
          }
          [[nodiscard]] const std::vector<NodePointer>& Body(void) const noexcept
          {
               return this->_body;
          }
          [[nodiscard]] std::string ToString(std::size_t indent) const override;

     private:
          NodePointer _init;
          NodePointer _condition;
          NodePointer _expression;
          std::vector<NodePointer> _body;
     };
     class DoWhileStatementNode final : public Node
     {
     public:
          explicit DoWhileStatementNode(NodePointer condition, std::vector<NodePointer> body, Location source)
              : Node(source), _condition(std::move(condition)), _body(std::move(body))
          {
          }
          [[nodiscard]] const NodePointer& Condition(void) const noexcept
          {
               return this->_condition;
          }
          [[nodiscard]] const std::vector<NodePointer>& Body(void) const noexcept
          {
               return this->_body;
          }
          [[nodiscard]] std::string ToString(std::size_t indent) const override;

     private:
          NodePointer _condition;
          std::vector<NodePointer> _body;
     };
     class LabelNode final : public Node
     {
     public:
          explicit LabelNode(InternedString name, Location source) : Node(source), _name(name)
          {
          }
          [[nodiscard]] InternedString Name(void) const noexcept
          {
               return this->_name;
          }
          [[nodiscard]] std::string ToString(std::size_t indent) const override;

     private:
          InternedString _name;
     };
     class GotoNode final : public Node
     {
     public:
          explicit GotoNode(InternedString name, Location source) : Node(source), _name(name)
          {
          }
          [[nodiscard]] InternedString Name(void) const noexcept
          {
               return this->_name;
          }
          [[nodiscard]] std::string ToString(std::size_t indent) const override;

     private:
          InternedString _name;
     };

     class ReturnNode final : public Node
     {
     public:
          explicit ReturnNode(NodePointer expression, Location source)
              : Node(source), _expression(std::move(expression))
          {
          }

          [[nodiscard]] const NodePointer& Value(void) const noexcept
          {
               return this->_expression;
          }
          [[nodiscard]] std::string ToString(std::size_t indent) const override;

     private:
          NodePointer _expression;
     };
     class BreakNode final : public Node
     {
     public:
          explicit BreakNode(Location source) : Node(source)
          {
          }

          [[nodiscard]] std::string ToString(std::size_t indent) const override;
     };
     class ContinueNode final : public Node
     {
     public:
          explicit ContinueNode(Location source) : Node(source)
          {
          }

          [[nodiscard]] std::string ToString(std::size_t indent) const override;
     };

     class TypeAliasNode final : public Node
     {
     public:
          explicit TypeAliasNode(NodePointer aliasName, NodePointer targetType, Location source)
              : Node(source), _aliasName(std::move(aliasName)), _targetType(std::move(targetType))
          {
          }

          [[nodiscard]] const NodePointer& AliasName(void) const noexcept
          {
               return this->_aliasName;
          }
          [[nodiscard]] const NodePointer& TargetType(void) const noexcept
          {
               return this->_targetType;
          }

          [[nodiscard]] std::string ToString(std::size_t indent) const override;

     private:
          NodePointer _aliasName;
          NodePointer _targetType;
     };

     class UsingDeclarationNode final : public Node
     {
     public:
          explicit UsingDeclarationNode(NodePointer targetName, Location source)
              : Node(source), _targetName(std::move(targetName))
          {
          }

          [[nodiscard]] const NodePointer& TargetName(void) const noexcept
          {
               return this->_targetName;
          }

          [[nodiscard]] std::string ToString(std::size_t indent) const override
          {
               return std::string(indent * PrettyIndent, ' ') + "using " + this->_targetName->ToString(0);
          }

     private:
          NodePointer _targetName;
     };

     enum struct InitialisationType : std::uint8_t
     {
          ParenthesisedExpressionList,
          BracedInitialiser,
          EqualInitialiser,
          Error,
          Default,
     };

     class VariableDeclarationNode final : public Node
     {
     public:
          struct Declarator
          {
               NodePointer name;
               NodePointer initialiser;
               InitialisationType initialiserType;
               std::vector<NodePointer> arrayLevels;
               std::shared_ptr<ecpps::ast::Declarator> syntax;
               Location source{};
               explicit Declarator(NodePointer name, InitialisationType initialiserType,
                                   NodePointer initialiser = nullptr, std::vector<NodePointer> arrayLevels = {},
                                   std::shared_ptr<ecpps::ast::Declarator> syntax = nullptr, Location source = {})
                   : name(std::move(name)), initialiser(std::move(initialiser)), initialiserType(initialiserType),
                     arrayLevels(std::move(arrayLevels)), syntax(std::move(syntax)), source(source)
               {
               }
          };

          struct Flags
          {
               bool isTypedef = false;
               bool isFriend = false;
               ConstantExpressionSpecifier constexprSpecifier = ConstantExpressionSpecifier::None;
               std::optional<Location> constexprSpecifierLocation;
               std::optional<InternedString> languageLinkage;
               bool isDirectLinkageSpecification{};
               bool isInline = false;
               StorageClassSpecifier storageClassSpecifier = StorageClassSpecifier::None;
               bool hasExplicitStorageClassSpecifier{};
          };

          VariableDeclarationNode(NodePointer type, std::vector<Declarator> declarators, Flags flags,
                                  std::optional<NodePointer> explicitSpecifier, Location source)
              : Node(source), _type(std::move(type)), _declarators(std::move(declarators)), _flags(flags),
                _explicitSpecifier(std::move(explicitSpecifier))
          {
          }

          [[nodiscard]] const NodePointer& Type(void) const noexcept
          {
               return this->_type;
          }
          [[nodiscard]] const std::vector<Declarator>& Declarators(void) const noexcept
          {
               return this->_declarators;
          }
          [[nodiscard]] const Flags& GetFlags(void) const noexcept
          {
               return this->_flags;
          }
          [[nodiscard]] const std::optional<NodePointer>& ExplicitSpecifier(void) const noexcept
          {
               return this->_explicitSpecifier;
          }

          [[nodiscard]] std::string ToString(std::size_t indent) const override;

     private:
          NodePointer _type;
          std::vector<Declarator> _declarators;
          Flags _flags;
          std::optional<NodePointer> _explicitSpecifier;
     };

     class BooleanLiteralNode final : public Node
     {
     public:
          explicit BooleanLiteralNode(const bool value, Location source) : Node(source), _value(value)
          {
          }
          [[nodiscard]] bool Value(void) const noexcept
          {
               return this->_value;
          }
          [[nodiscard]] std::string ToString(std::size_t indent) const override;

     private:
          bool _value;
     };
     class NullptrNode final : public Node
     {
     public:
          explicit NullptrNode(Location source) : Node(source)
          {
          }
          [[nodiscard]] std::string ToString(std::size_t indent) const override;
     };
     class StringLiteralNode final : public Node
     {
     public:
          explicit StringLiteralNode(InternedString value, Location source) : Node(source), _value(value)
          {
          }

          [[nodiscard]] std::string ToString(std::size_t indent) const override;
          [[nodiscard]] InternedString Value(void) const noexcept
          {
               return this->_value;
          }

     private:
          InternedString _value;
     };

     class IntegerLiteralNode : public Node
     {
     public:
          explicit IntegerLiteralNode(const unsigned long long value, Location source) : Node(source), _value(value)
          {
          }
          [[nodiscard]] unsigned long long Value(void) const noexcept
          {
               return this->_value;
          }
          [[nodiscard]] std::string ToString(std::size_t indent) const override;

     private:
          unsigned long long _value;
     };

     enum struct ICEStage : std::uint8_t
     {
          AST,
          IR,
          Optimisation,
          CodeGeneration,
          Assembly,
          Linking
     };
     inline constexpr std::array<std::string_view, 6> ICENames{"__ice_ast",     "__ice_ir",  "__ice_opt",
                                                               "__ice_codegen", "__ice_asm", "__ice_link"};

     class ICEExpressionNode final : public IntegerLiteralNode
     {
     public:
          explicit ICEExpressionNode(ICEStage target, Location source) : IntegerLiteralNode(0, source), stage(target)
          {
          }
          ICEStage stage;
          std::string ToString(std::size_t indent) const override
          {
               return std::string(indent, ' ') + std::string(ICENames[static_cast<std::size_t>(stage)]);
          }
     };

     class CharacterLiteralNode final : public Node
     {
     public:
          explicit CharacterLiteralNode(const char value, Location source) : Node(source), _value(value)
          {
          }
          [[nodiscard]] char Value(void) const noexcept
          {
               return this->_value;
          }
          [[nodiscard]] std::string ToString(std::size_t indent) const override;

     private:
          char _value;
     };

     class GlobalScopeNode final : public Node
     {
     public:
          explicit GlobalScopeNode(Location source) : Node(source)
          {
          }
          [[nodiscard]] std::string ToString(std::size_t indent) const override;
     };

     class SizeOfNode final : public Node
     {
     public:
          explicit SizeOfNode(NodePointer node, bool canBeTypeId, Location source)
              : Node(source), _node(std::move(node)), _canBeTypeId(canBeTypeId)
          {
          }
          [[nodiscard]] const NodePointer& Value(void) const noexcept
          {
               return this->_node;
          }
          [[nodiscard]] NodePointer&& Value(void) noexcept
          {
               return std::move(this->_node);
          }
          [[nodiscard]] bool CanBeTypeId(void) const noexcept
          {
               return this->_canBeTypeId;
          }
          [[nodiscard]] std::string ToString(std::size_t indent) const override;

     private:
          NodePointer _node;
          bool _canBeTypeId;
     };

     class NewExpressionNode final : public Node
     {
     public:
          explicit NewExpressionNode(NodePointer typeId, NodePointer initialiser, Location source)
              : Node(source), _typeId(std::move(typeId)), _initialiser(std::move(initialiser))
          {
          }
          [[nodiscard]] const NodePointer& TypeId(void) const noexcept
          {
               return this->_typeId;
          }
          [[nodiscard]] const NodePointer& Initialiser(void) const noexcept
          {
               return this->_initialiser;
          }
          [[nodiscard]] std::string ToString(std::size_t indent) const final;

     private:
          NodePointer _typeId;
          NodePointer _initialiser;
     };
     class DeleteExpressionNode final : public Node
     {
     public:
          enum struct DeleteType : bool
          {
               Single = true,
               Array = false,
          };
          explicit DeleteExpressionNode(NodePointer operand, DeleteType type, Location source)
              : Node(source), _operand(std::move(operand)), _type(type)
          {
          }
          [[nodiscard]] const NodePointer& Operand(void) const noexcept
          {
               return this->_operand;
          }
          [[nodiscard]] DeleteType Type(void) const noexcept
          {
               return this->_type;
          }
          [[nodiscard]] std::string ToString(std::size_t indent) const final;

     private:
          NodePointer _operand;
          DeleteType _type;
     };

     class AlignOfNode final : public Node
     {
     public:
          explicit AlignOfNode(NodePointer node, bool canBeTypeId, Location source)
              : Node(source), _node(std::move(node)), _canBeTypeId(canBeTypeId)
          {
          }
          [[nodiscard]] const NodePointer& Value(void) const noexcept
          {
               return this->_node;
          }
          [[nodiscard]] NodePointer&& Value(void) noexcept
          {
               return std::move(this->_node);
          }
          [[nodiscard]] bool CanBeTypeId(void) const noexcept
          {
               return this->_canBeTypeId;
          }
          [[nodiscard]] std::string ToString(std::size_t indent) const override;

     private:
          NodePointer _node;
          bool _canBeTypeId;
     };
     class StaticAssertNode final : public Node
     {
     public:
          explicit StaticAssertNode(NodePointer condition, NodePointer message, Location source)
              : Node(source), _condition(std::move(condition)), _message(std::move(message))
          {
          }
          [[nodiscard]] const NodePointer& Condition(void) const noexcept
          {
               return this->_condition;
          }
          [[nodiscard]] const NodePointer& Message(void) const noexcept
          {
               return this->_message;
          }
          [[nodiscard]] std::string ToString(std::size_t indent) const override;

     private:
          NodePointer _condition;
          NodePointer _message;
     };

     class DesignatedInitialiserNode final : public Node
     {
     public:
          explicit DesignatedInitialiserNode(InternedString member, NodePointer initialiser, Location source)
              : Node(source), _member(member), _initialiser(std::move(initialiser))
          {
          }
          [[nodiscard]] InternedString Member(void) const noexcept
          {
               return this->_member;
          }
          [[nodiscard]] const NodePointer& Initialiser(void) const noexcept
          {
               return this->_initialiser;
          }
          [[nodiscard]] std::string ToString(std::size_t indent) const override;

     private:
          InternedString _member;
          NodePointer _initialiser;
     };

     /// <summary>
     /// Keep both operands for error recovery.
     /// </summary>
     struct ASTExpected
     {
          NodePointer value{};
          std::vector<diagnostics::DiagnosticsMessage> diagnostics{};
          [[nodiscard]] bool HasValue(void) const noexcept
          {
               return this->value != nullptr;
          }
          [[nodiscard]] bool WasSuccessful(void) const noexcept
          {
               return this->_wasSuccessful;
          }
          explicit ASTExpected(NodePointer value) : value(std::move(value)), _wasSuccessful(true)
          {
          }
          explicit ASTExpected(NodePointer value, std::vector<diagnostics::DiagnosticsMessage> diagnostics)
              : value(std::move(value)), diagnostics(std::move(diagnostics)), _wasSuccessful(false)
          {
          }

     private:
          bool _wasSuccessful;
     };

     struct FunctionSpecifier
     {
          bool isVirtual = false;
          std::optional<NodePointer> explicitSpecifier = std::nullopt;
     };

     struct DeclSpecifierSequence
     {
          bool isFriend = false;
          bool isTypedef = false;
          ConstantExpressionSpecifier constexprSpecifier = ConstantExpressionSpecifier::None;
          std::optional<Location> constexprSpecifierLocation;
          bool isInline = false;
          StorageClassSpecifier storageSpecifier = StorageClassSpecifier::None;
          NodePointer definingTypeSpecifier = nullptr;
          FunctionSpecifier functionSpecifier{};
     };

     struct MemberDeclarator : Declarator
     {
          bool isBitField = false;
          NodePointer bitFieldWidth{};

          InitialisationType initialisationType = InitialisationType::Default;
          NodePointer initialiser{};

          bool isOverride = false;
          bool isFinal = false;
          bool isPure = false;

          FunctionBodyKind functionBody = FunctionBodyKind::None;
          std::vector<NodePointer> body{};
          std::vector<MemberInitialiser> memberInitialisers{};
     };

     class MemberDeclarationNode final : public Node
     {
     public:
          MemberDeclarationNode(
               std::vector<std::unique_ptr<ecpps::ast::AttributeNode, ecpps::ast::ASTDeleter>> attributes,
               DeclSpecifierSequence specifiers, std::vector<MemberDeclarator> declarators, Location source)
              : Node(source), _attributes(std::move(attributes)), _specifiers(std::move(specifiers)),
                _declarators(std::move(declarators))
          {
          }

          [[nodiscard]] const std::vector<std::unique_ptr<ecpps::ast::AttributeNode, ecpps::ast::ASTDeleter>>&
          Attributes(void) const noexcept
          {
               return _attributes;
          }
          [[nodiscard]] const DeclSpecifierSequence& Specifiers(void) const noexcept
          {
               return _specifiers;
          }
          [[nodiscard]] const std::vector<MemberDeclarator>& Declarators(void) const noexcept
          {
               return _declarators;
          }

          [[nodiscard]] std::string ToString(std::size_t indent) const override;

     private:
          std::vector<std::unique_ptr<ecpps::ast::AttributeNode, ecpps::ast::ASTDeleter>> _attributes;
          DeclSpecifierSequence _specifiers;
          std::vector<MemberDeclarator> _declarators;
     };

     class AST
     {
     public:
          explicit AST(std::vector<Token> tokens, Diagnostics& diagnostics)
              : _tokens(std::move(tokens)), _diagnostics(std::ref(diagnostics))
          {
          }
          [[nodiscard]] std::vector<NodePointer> Parse(ASTContext& context);

          [[nodiscard]] std::string TriggerMessage(ICEStage stage) const;
          [[nodiscard]] std::string TriggerTrace(ICEStage stage) const;
          void CheckTrigger(ICEStage stage) const;

     private:
          struct Request
          {
               std::size_t position{};
               ICEStage stage{};
               std::string trace{};
          };
          std::vector<Request> _requests;
          trace::Detail TraceDetail(void) const noexcept;

          std::vector<Token> _tokens;
          Token _end{TokenType::EndOfInput, std::monostate{}, _tokens.empty() ? Location{} : _tokens.back().location};
          std::size_t _position{};
          std::reference_wrapper<Diagnostics> _diagnostics;
          std::vector<InternedString> _templateTypeParameters;

          [[nodiscard]] bool AtEnd(void) const
          {
               return this->_position >= this->_tokens.size();
          }
          [[nodiscard]] const Token& Peek(const std::ptrdiff_t offset = 0) const noexcept
          {
               const auto index = static_cast<std::ptrdiff_t>(this->_position) + offset;
               if (index < 0) return this->_tokens.empty() ? this->_end : _tokens.front();
               if (static_cast<std::size_t>(index) >= this->_tokens.size()) return this->_end;
               return this->_tokens[static_cast<std::size_t>(index)];
          }
          [[nodiscard]] Token& Peek(const std::ptrdiff_t offset = 0)
          {
               return const_cast<Token&>(std::as_const(*this).Peek(offset)); // NOLINT
          }
          void Advance(void) noexcept
          {
               if (_position < this->_tokens.size()) this->_position++;
          }
          void Retreat(void) noexcept
          {
               if (this->_position > 0) SetPosition(this->_position - 1);
          }
          [[nodiscard]] std::size_t CurrentPosition(void) const noexcept
          {
               return this->_position;
          }
          void SetPosition(const std::size_t newPosition) noexcept
          {
               while (!this->_requests.empty() && this->_requests.back().position >= newPosition)
                    this->_requests.pop_back();
               this->_position = newPosition;
          }
          [[nodiscard]] bool Match(const TokenType type) noexcept
          {
               if (Peek().type != type) return false;
               Advance();
               return true;
          }

          // General
          std::unique_ptr<IdentifierNode, ASTDeleter> ParseIdentifier(ASTContext& context);
          NodePointer ParseSimpleTypeSpecifier(ASTContext& context, bool isConst = false, bool isVolatile = false);
          NodePointer ParseNamedType(ASTContext& context, bool isConst, bool isVolatile, bool hasTypename);
          ASTExpected ParseTypeId(ASTContext& context, bool typeOnly = false);

          // Declarations
          NodePointer ParseDeclaration(ASTContext& context);
          NodePointer ParseBlockDeclaration(ASTContext& context);
          NodePointer ParseUsingDeclaration(ASTContext& context);
          NodePointer ParseLinkageSpecification(ASTContext& context);
          NodePointer ParseClassDeclaration(ASTContext& context, bool isConst, bool isVolatile);
          NodePointer ParseNameDeclaration(ASTContext& context);
          NodePointer ParseTemplateDeclaration(ASTContext& context, bool isMember = false);
          NodePointer ParseFunctionDefinition(ASTContext& context);
          NodePointer ParseMemberSpecification(ASTContext& context);
          NodePointer ParseMemberDeclaration(ASTContext& context);
          NodePointer ParseStaticAssertDeclaration(ASTContext& context);
          bool IsDeclarationStart(ASTContext& context);

          static NodePointer MakePackExpansion(ASTContext& context, NodePointer pattern, const Location& ellipsis);
          NodePointer ParseInitialiserClause(ASTContext& context, bool allowPackExpansion = false);
          std::unique_ptr<InitialiserListNode, ASTDeleter> ParseInitialiserList(ASTContext& context);
          std::tuple<NodePointer, InitialisationType> ParseInitialiser(ASTContext& context);

          [[nodiscard]] DeclSpecifierSequence ParseDeclSpecifiers(ASTContext& context);
          [[nodiscard]] std::optional<MemberDeclarator> ParseMemberDeclarator(ASTContext& context);
          [[nodiscard]] std::vector<MemberDeclarator> ParseMemberDeclarators(ASTContext& context);

          // simple-declaration
          NodePointer ParseSimpleDeclaration(ASTContext& context);               // simple-declaration
          static NodePointer TryParseDeclSpecifier(ASTContext& context);         // decl-specifier
          static NodePointer TryParseDefiningTypeSpecifier(ASTContext& context); // defining-type-specifier
          static NodePointer ParseInitDeclarator(ASTContext& context);           // init-declarator
          static NodePointer TryParseDeclarator(ASTContext& context);            // declarator
          static NodePointer TryParsePtrDeclarator(ASTContext& context);         // ptr-declarator
          static NodePointer TryParseNoPtrDeclarator(ASTContext& context);       // no-ptr-declarator

          // Expressions
          [[nodiscard]] NodePointer ParsePrimaryExpression(ASTContext& context);
          [[nodiscard]] NodePointer ParseIdExpression(ASTContext& context);
          [[nodiscard]] NodePointer ParsePostfixExpresssion(ASTContext& context);
          [[nodiscard]] NodePointer ParseUnaryExpression(ASTContext& context);
          [[nodiscard]] NodePointer ParseCastExpression(ASTContext& context);
          [[nodiscard]] NodePointer ParsePmExpression(ASTContext& context);
          [[nodiscard]] NodePointer ParseMultiplicativeExpression(ASTContext& context);
          [[nodiscard]] NodePointer ParseAdditiveExpression(ASTContext& context);
          [[nodiscard]] NodePointer ParseShiftExpression(ASTContext& context);
          [[nodiscard]] NodePointer ParseCompareExpression(ASTContext& context);
          [[nodiscard]] NodePointer ParseRelationalExpression(ASTContext& context);
          [[nodiscard]] NodePointer ParseEqualityExpression(ASTContext& context);
          [[nodiscard]] NodePointer ParseBinaryAndExpression(ASTContext& context);
          [[nodiscard]] NodePointer ParseBinaryExclusiveOrExpression(ASTContext& context);
          [[nodiscard]] NodePointer ParseBinaryInclusiveOrExpression(ASTContext& context);
          [[nodiscard]] NodePointer ParseLogicalAndExpression(ASTContext& context);
          [[nodiscard]] NodePointer ParseLogicalOrExpression(ASTContext& context);
          [[nodiscard]] NodePointer ParseConditionalExpression(ASTContext& context);
          [[nodiscard]] NodePointer ParseAssignmentExpression(ASTContext& context);
          [[nodiscard]] NodePointer ParseExpression(ASTContext& context);

          [[nodiscard]] NodePointer ParseCondition(ASTContext& context);

          // Statements
          NodePointer ParseStatement(ASTContext& context);
          NodePointer ParseIfStatement(ASTContext& context);
          NodePointer ParseWhileStatement(ASTContext& context);
          NodePointer ParseForStatement(ASTContext& context);
          NodePointer ParseDoWhileStatement(ASTContext& context);
          NodePointer ParseDeclarationStatement(ASTContext& context)
          {
               return ParseBlockDeclaration(context);
          }
          NodePointer ParseExpressionStatement(ASTContext& context);

          // Helpers (parse sub-components)
          FunctionParameter ParseFunctionParameter(ASTContext& context);
          NodePointer ParseTemplateArgument(ASTContext& context);
          TemplateHead ParseTemplateHead(ASTContext& context);
          TemplateParameter ParseTemplateParameter(ASTContext& context);

          void SynchroniseMember(void);
          std::vector<std::unique_ptr<AttributeNode, ASTDeleter>> ParseAttributeSpecifierSeq(ASTContext& context);
          void ParseCvQualifierSeq(bool& isConst, bool& isVolatile);
          std::vector<ecpps::ast::PtrOperator> ParsePtrOperators(ASTContext& context);
          NodePointer ParseDeclaratorId(ASTContext& context);
          NodePointer ParseClassOrDecltype(ASTContext& context); // class-or-decltype
          bool ParseCtorInitialiser(ASTContext& context, std::vector<MemberInitialiser>& initialisers);
          std::optional<ParametersAndQualifiers> ParseParametersAndQualifiers(ASTContext& context);
          std::optional<Declarator> ParseDeclarator(ASTContext& context, bool parseFunctionSuffix = true);
          void ParseBlockBody(ASTContext& context, std::vector<NodePointer>& body);
          void ParseBodyOrStatement(ASTContext& context, std::vector<NodePointer>& body);
          void ParseVirtSpecifierSeq(bool& isOverride, bool& isFinal);
          void SynchroniseStatement(void);
     };
} // namespace ecpps::ast
