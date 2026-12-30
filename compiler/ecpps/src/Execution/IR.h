#pragma once
#include <cstdint>
#include <expected>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include "../Parsing/AST.h"
#include "../Parsing/ASTs/Type.h"
#include "../TypeSystem/ArithmeticTypes.h"
#include "CodeGeneration/AbstractNodes.h"
#include "Context.h"
#include "Expressions.h"
#include "NodeBase.h"
#include "TypeSystem/ClassInfo.h"

namespace ecpps::ir
{
     class FunctionCallNode;

     struct LanguageLinkageAdapter
     {
          [[nodiscard]] static std::optional<typeSystem::LanguageLinkage> FromSpelling(
               const std::string_view spelling) noexcept
          {
               if (spelling == "C") return typeSystem::LanguageLinkage::C;
               if (spelling == "C++") return typeSystem::LanguageLinkage::Cpp;
               return std::nullopt;
          }

          [[nodiscard]] static bool SharesEntityAcrossNamespaces(
               const typeSystem::LanguageLinkage languageLinkage) noexcept
          {
               return languageLinkage == typeSystem::LanguageLinkage::C;
          }
     };

     enum struct MatchingScore : std::size_t
     {
          NotMatching = 0,
          MaxScore = static_cast<std::size_t>(-1),
     };

     enum struct StandardConversionKind : std::uint_fast8_t
     {
          Identity,
          LvalueToRvalue,
          ArrayToPointer,
          FunctionToPointer,
          IntegralPromotion,
          FloatingPointPromotion,
          IntegralConversion,
          FloatingPointConversion,
          PointerConversion,
          PointerToMemberConversion,
          BooleanConversion,
          QualificationAdjustment,
          NoConversion, // or error
     };

     struct ImplicitConversion
     {
          enum struct RefBindingKind : std::uint_fast8_t
          {
               None,            // No ref involved (e.g. T <- expr)
               LValueRef,       // T& <- lvalue
               ConstLValueRef,  // const T& <- lvalue
               RValueRef,       // T&& <- xvalue
               ConstRValueRef,  // const T&& <- prvalue
               BindToTemporary, // T& <- prvalue needs temp
               IllFormed,
          };

          ecpps::typeSystem::ConversionSequence typeSequence;
          RefBindingKind refKind = RefBindingKind::None;
          bool isValid = false;

          [[nodiscard]] bool IsExactMatch(void) const noexcept
          {
               return this->isValid && this->typeSequence.SameAs() && this->refKind == RefBindingKind::None;
          }

          explicit ImplicitConversion(ecpps::typeSystem::ConversionSequence typeSequence, const RefBindingKind refKind,
                                      const bool isValid)
              : typeSequence(std::move(typeSequence)), refKind(refKind), isValid(isValid)
          {
          }
          [[nodiscard]] MatchingScore Rank(void) const noexcept;
     };

     /// <summary>
     /// Matches expression to type
     /// </summary>
     /// <returns></returns>
     [[nodiscard]] ImplicitConversion MatchImplicitConversion(const Expression& expression,
                                                              typeSystem::NonowningTypePointer type);

     constexpr bool operator!(const MatchingScore score)
     {
          return score == MatchingScore::NotMatching;
     }
     constexpr auto operator<=>(const MatchingScore left, const MatchingScore right)
     {
          return std::to_underlying(left) <=> std::to_underlying(right);
     }
     constexpr MatchingScore& operator++(MatchingScore& score)
     {
          return score = static_cast<MatchingScore>(std::to_underlying(score) + 1);
     }
     constexpr MatchingScore& operator--(MatchingScore& score)
     {
          return score = static_cast<MatchingScore>(std::to_underlying(score) - 1);
     }
     constexpr MatchingScore& operator+=(MatchingScore& score, const std::size_t value)
     {
          return score = static_cast<MatchingScore>(std::to_underlying(score) + value);
     }
     constexpr MatchingScore& operator-=(MatchingScore& score, const std::size_t value)
     {
          return score = static_cast<MatchingScore>(std::to_underlying(score) - value);
     }

     constexpr MatchingScore& operator+=(MatchingScore& destination, const MatchingScore other)
     {
          return destination += std::to_underlying(other);
     }

     void CreateReferenceMap(abstract::VirtualRegisterMap& map, const std::vector<NodePointer>& irNodes);

     class IR
     {
     public:
          static std::vector<NodePointer> Parse(Context& context, const std::vector<ast::NodePointer>& ast);

     private:
          friend struct Context;
          friend class SpecialisationRegistration;
          friend class TemplateChecker;
          friend class SpecialisationPatternBuilder;
          void RegisterSpecialisation(const ast::TemplateNode& node);

          explicit IR(Context* context) : _context(context)
          {
          }

          std::vector<NodePointer> _built{};
          Context* _context;
          std::optional<typeSystem::LanguageLinkage> _languageLinkage{};
          NamespaceVariableUseKind _namespaceVariableUseKind = NamespaceVariableUseKind::PotentiallyEvaluated;

          enum struct ObjectInitialisationMode : std::uint_fast8_t
          {
               Default,
               Value,
               Explicit,
               EmptyList,
          };
          struct ActiveObjectInitialisation
          {
               typeSystem::NonowningTypePointer type{};
               const SingleAssignRegisterNode* address{};
               bool allowLocalLookup{};
          };
          struct StorageSlot
          {
               const SingleAssignRegisterNode* reg{};
               bool indirect{};
               typeSystem::NonowningTypePointer type{};
               Location source{};
          };
          struct DeferredMemberInitialiser
          {
               typeSystem::ClassId classId{};
               std::size_t fieldIndex{};
               const ast::MemberDeclarator* declarator{};
               typeSystem::NonowningTypePointer memberType{};
               Location source{};
          };
          struct DeferredFunctionBody
          {
               typeSystem::ClassId classId{};
               const ast::MemberDeclarator* declarator{};
               std::shared_ptr<FunctionScope> function{};
               bool isConstructor{};
          };
          struct ConstructorSelection
          {
               const ClassConstructor* constructor{};
               std::unique_ptr<ClassConstructor> ownedConstructor{};
               std::vector<Expression> arguments{};
          };
          class DefaultMemberInitialiserValidator
          {
          public:
               DefaultMemberInitialiserValidator(IR& ir, typeSystem::ClassId ownerId, Location source,
                                                 std::size_t diagnosticCount);
               [[nodiscard]] bool Validate(typeSystem::NonowningTypePointer type, const ast::NodePointer& value,
                                           ast::InitialisationType initialisationType, bool aggregateElement);

          private:
               IR& _ir; // NOLINT
               typeSystem::ClassId _ownerId;
               Location _source;
               std::size_t _diagnosticCount;

               void Report(std::string message, const Location& at);
               [[nodiscard]] bool ValidateConstructor(const typeSystem::ClassType* classType,
                                                      const std::vector<const ast::NodePointer*>& argumentNodes,
                                                      bool copyList, bool isListInitialisation, const Location& at);
               [[nodiscard]] bool ValidateEmpty(typeSystem::NonowningTypePointer type);
               [[nodiscard]] bool ValidateClassList(const typeSystem::ClassType* classType,
                                                    const ast::InitialiserListNode& list, bool copyList);
          };
          std::vector<ActiveObjectInitialisation> _objectInitialisationStack{};
          [[nodiscard]] Context& GetContext(void) const noexcept
          {
               return *this->_context;
          }

          const ecpps::ir::SingleAssignRegisterNode* LowerExpression(Expression expression,
                                                                     std::vector<NodePointer>& built);
          const ecpps::ir::SingleAssignRegisterNode* LowerExpressionLoaded(Expression expression,
                                                                           std::vector<NodePointer>& built);
          [[nodiscard]] std::unique_ptr<SingleAssignRegisterNode, IRDeleter> CreateTemporaryRegister(
               FunctionContext& function, const Location& source, std::size_t width, std::size_t alignment);
          [[nodiscard]] typeSystem::NonowningTypePointer AccessTypeOf(typeSystem::NonowningTypePointer type) const;
          [[nodiscard]] StorageSlot LowerStorageSlot(Expression lvalue, FunctionContext& function,
                                                     const Location& source, std::vector<NodePointer>& built);
          [[nodiscard]] const SingleAssignRegisterNode* LoadStorageSlot(const StorageSlot& slot,
                                                                        FunctionContext& function,
                                                                        std::vector<NodePointer>& built);
          void StoreStorageSlot(const StorageSlot& slot, const SingleAssignRegisterNode* value,
                                std::vector<NodePointer>& built);
          [[nodiscard]] const ecpps::ir::SingleAssignRegisterNode* ResolveAllocReg(const std::string& name) const;

          void ParseNode(const ast::NodePointer& node);
          void ParseFunctionDeclaration(const ast::FunctionDeclarationNode& node);
          void ParseFunctionDeclaration(const ast::FunctionSignature& signature, const Location& source);
          [[nodiscard]] std::optional<std::vector<FunctionScope::Parameter>> ParseFunctionParameters(
               std::span<const ast::FunctionParameter> parameters,
               typeSystem::LanguageLinkage languageLinkage = typeSystem::LanguageLinkage::Cpp, bool isVariadic = false);
          void ParseFunctionDefinition(const ast::FunctionDefinitionNode& node);
          [[nodiscard]] bool ParseConstructorDefinition(const ast::FunctionDefinitionNode& node);
          void ParseReturn(const ast::ReturnNode& node);
          [[nodiscard]] bool CheckUnsupportedVariableSpecifier(const ast::VariableDeclarationNode& node);
          void ParseVariableDeclaration(const ast::VariableDeclarationNode& node);
          void ParseNamespaceVariableDeclaration(const ast::VariableDeclarationNode& node, NamespaceScope& scope,
                                                 bool isBlockExtern = false);
          void ParseLinkageSpecification(const ast::LinkageSpecificationNode& node);
          void RecordNamespaceVariableUse(NamespaceVariable& variable, const Location& source);
          struct NamespaceVariableHasId
          {
               VariableId id{};
               [[nodiscard]] bool operator()(
                    const std::pair<const std::string, std::shared_ptr<NamespaceVariable>>& entry) const noexcept;
          };
          struct NamespaceVariableFromContext
          {
               IR* ir{}; // TODO: nonnull
               VariableId id{};
               [[nodiscard]] NamespaceVariable* operator()(const ContextPointer& scopeContext) const;
          };
          struct NamespaceVariableWasFound
          {
               [[nodiscard]] bool operator()(NamespaceVariable* variable) const noexcept;
          };
          [[nodiscard]] NamespaceVariable* FindNamespaceVariableInScope(NamespaceScope& scope, VariableId id);
          [[nodiscard]] NamespaceVariable* FindNamespaceVariableById(VariableId id);
          void CheckInlineVariableDefinitions(void);
          struct IsInlineVariableDeclaration
          {
               [[nodiscard]] bool operator()(const NamespaceVariableDeclaration& declaration) const noexcept;
          };
          struct RequiresVariableDefinition
          {
               [[nodiscard]] bool operator()(const NamespaceVariableUse& use) const noexcept;
          };
          void CheckInlineVariableDefinition(const std::string& name, NamespaceVariable& variable,
                                             std::vector<VariableId>& checkedVariables);
          void CheckInlineVariableEntry(std::vector<VariableId>& checkedVariables,
                                        const std::pair<const std::string, std::shared_ptr<NamespaceVariable>>& entry);
          void CheckInlineNamespaceScope(std::vector<VariableId>& checkedVariables, NamespaceScope* scope);
          [[nodiscard]] bool CheckNamespaceVariableConflict(const NamespaceScope& scope, const std::string& name,
                                                            std::string_view declarationKind, const Location& source);

          void InitialiseLocal(const ast::VariableDeclarationNode::Declarator& decl,
                               typeSystem::NonowningTypePointer variableType, const std::string& varName,
                               SingleAssignRegisterNode* ssaNode, bool isArray);
          void ParseNamespace(const ast::NamespaceNode& node);
          void ParseIfStatement(const ast::IfStatementNode& node);
          void ParseWhileStatement(const ast::WhileStatementNode& node);
          void ParseForStatement(const ast::ForStatementNode& node);
          void ParseDoWhileStatement(const ast::DoWhileStatementNode& node);
          void ParseLabelNode(const ast::LabelNode& node);
          void ParseGotoNode(const ast::GotoNode& node);
          void ParseBreakNode(const ast::BreakNode& node);
          void ParseContinueNode(const ast::ContinueNode& node);
          void ParseClassNode(const ast::ClassType& node);
          void ParseTemplateNode(const ast::TemplateNode& node);
          [[nodiscard]] std::optional<std::vector<TemplateSideTable::Argument>> DeduceFunctionTemplateArguments(
               const typeSystem::TemplateInfo& info, std::span<const ast::FunctionParameter> parameters,
               std::span<const Expression> arguments);
          [[nodiscard]] Context::Instantiation ParseTemplateSpecialisation(const ast::NodePointer& declaration,
                                                                           Scope& scope, bool requireComplete,
                                                                           bool declarationOnly = false);

          [[nodiscard]] std::vector<std::string> NamespacePathFromContext(void) const;

          [[nodiscard]] Expression ParseAdditiveExpression(Expression left, ast::Operator operator_, Expression right,
                                                           const Location& source) const;
          [[nodiscard]] Expression ParseMultiplicativeExpression(Expression left, ast::Operator operator_,
                                                                 Expression right, const Location& source) const;
          [[nodiscard]] Expression ParseShiftExpression(Expression left, ast::Operator operator_, Expression right,
                                                        const Location& source);
          [[nodiscard]] Expression ParseSubscriptExpression(Expression left, Expression right,
                                                            const Location& source) const;
          [[nodiscard]] Expression ParseBinaryOrExpression(Expression left, Expression right,
                                                           const Location& source) const;
          template <typename Node>
          [[nodiscard]] Expression ParseBitwiseExpression(Expression left, Expression right, const Location& source,
                                                          std::string_view operation) const;
          [[nodiscard]] Expression ParseBinaryAndExpression(Expression left, Expression right,
                                                            const Location& source) const;
          [[nodiscard]] Expression ParseBinaryXorExpression(Expression left, Expression right,
                                                            const Location& source) const;
          [[nodiscard]] Expression ParseDereferenceExpression(Expression operand, const Location& source) const;
          [[nodiscard]] Expression ParseAddressOfExpression(Expression operand, const Location& source) const;
          [[nodiscard]] Expression ParsePreIncrementExpression(Expression operand, const Location& source) const;
          [[nodiscard]] Expression ParsePostIncrementExpression(Expression operand, const Location& source) const;
          [[nodiscard]] Expression ParsePreDecrementExpression(Expression operand, const Location& source) const;
          [[nodiscard]] Expression ParsePostDecrementExpression(Expression operand, const Location& source) const;
          [[nodiscard]] Expression ParseBitwiseNotExpression(Expression operand, const Location& source) const;
          [[nodiscard]] Expression ParseArithmeticNegationExpression(Expression operand, const Location& source) const;
          [[nodiscard]] Expression ParseAssignmentExpression(Expression left, Expression right, const Location& source);
          [[nodiscard]] Expression ParseCompoundAssignmentExpression(Expression left, Expression right,
                                                                     ast::Operator operator_,
                                                                     const Location& source) const;

          Expression ParseUnaryExpression(const ast::UnaryOperatorNode& node);
          Expression ParseBinaryExpression(const ast::BinaryOperatorNode& node);
          Expression ParseDataMemberAccess(const ast::BinaryOperatorNode& node, Expression left);
          Expression BuildSelectedCall(const std::shared_ptr<FunctionScope>& function,
                                       std::vector<Expression> arguments, const Location& source);
          Expression BuildDirectCall(const ast::CallOperatorNode& node, const std::shared_ptr<FunctionScope>& candidate,
                                     std::vector<Expression> arguments,
                                     const std::vector<bool>& deferredTargetArguments, bool instantiated,
                                     const Location& calleeSource);
          struct CallLookup;
          struct CallCandidates;
          struct MemberLookup;
          struct MemberReceiver;

          Expression ParseNamedCall(const ast::CallOperatorNode& node, const ast::QualifiedIdNode* qualifiedFunction);

          std::optional<Expression> LookupMemberFunctions(const ast::CallOperatorNode& node,
                                                          const std::vector<Expression>& arguments,
                                                          Expression& receiverPointer, MemberLookup& lookup);
          Expression ParseCallExpression(const ast::CallOperatorNode& node);
          [[nodiscard]] bool IsLocalFunctionName(const std::string& name) const;
          Expression ParseFunctionAddress(const ast::IdentifierNode& expression);
          Expression ParseFunctionAddress(const ast::IdentifierNode& expression,
                                          typeSystem::NonowningTypePointer targetType);
          Expression ParseFunctionAddress(const ast::SimpleTemplateIdNode& expression,
                                          const Scope* lookupScope = nullptr);
          Expression ParseFunctionAddress(const ast::QualifiedIdNode& expression);
          Expression ParseFunctionAddress(std::shared_ptr<FunctionScope> found, const Location& source);
          Expression ParseIndirectCall(const ast::CallOperatorNode& node, Expression callee);
          Expression PrepareVariadicArgument(Expression argument, const Location& source, bool isFunctionPointer);
          Expression BuildFunctionCallResult(typeSystem::NonowningTypePointer returnType,
                                             std::unique_ptr<FunctionCallNode, IRDeleter> call,
                                             const Location& source) const;
          Expression ParseSubscriptOperatorExpression(const ast::SubscriptOperatorNode& node);
          Expression ParseMemberOperatorCall(std::string_view name, Expression object,
                                             std::vector<Expression> arguments, const Location& source);
          Expression ParseMemberCallExpression(const ast::CallOperatorNode& node,
                                               const ast::BinaryOperatorNode& memberAccess);
          [[nodiscard]] Expression ParseStringLiteral(const ast::StringLiteralNode& expression) const;
          Expression ParseThisExpression(const Location& source);
          Expression ParseIdExpression(const ast::IdentifierNode& expression);
          Expression ParseSizeofExpression(const ast::SizeOfNode& expression);
          Expression ParseAlignofExpression(const ast::AlignOfNode& expression);
          Expression ParseCastExpression(const ast::CastNode& expression);
          Expression ParseNullptrLiteral(const ast::NullptrNode& expression);
          Expression ParseNewExpression(const ast::NewExpressionNode& expression);
          Expression ParseDeleteExpression(const ast::DeleteExpressionNode& expression);

          enum struct CastFailure : std::uint8_t
          {
               Unsupported,
               Invalid,
               CastsAwayQualifiers,
          };
          using CastAttempt = std::expected<Expression, CastFailure>;
          CastAttempt TryStaticCast(Expression& operand, typeSystem::NonowningTypePointer target,
                                    const Location& source) const;
          CastAttempt TryDynamicCast(Expression& operand, typeSystem::NonowningTypePointer target,
                                     const Location& source) const;
          CastAttempt TryConstCast(Expression& operand, typeSystem::NonowningTypePointer target,
                                   const Location& source) const;
          CastAttempt TryReinterpretCast(Expression& operand, typeSystem::NonowningTypePointer target,
                                         const Location& source) const;
          Expression ParseExpression(const ast::NodePointer& expression);
          Expression ParseExpression(const ast::NodePointer& expression, typeSystem::NonowningTypePointer targetType);

          // initialisers
          Expression PickInitialiser(const ast::NodePointer& expression, typeSystem::NonowningTypePointer desiredType,
                                     ast::InitialisationType type);
          Expression ParseDirectInitialisation(const ast::NodePointer& expression,
                                               typeSystem::NonowningTypePointer desiredType);
          Expression ParseCopyInitialisation(const ast::NodePointer& expression,
                                             typeSystem::NonowningTypePointer desiredType);
          Expression ParseListInitialisation(const ast::NodePointer& expression,
                                             typeSystem::NonowningTypePointer desiredType);
          Expression ParseDefaultInitialisation(typeSystem::NonowningTypePointer desiredType);
          Expression ParseZeroInitialisation(typeSystem::NonowningTypePointer desiredType, const Location& source);
          Expression ParseValueInitialisation(typeSystem::NonowningTypePointer desiredType, const Location& source);
          Expression ParseAggregateInitialisation(const ast::NodePointer& expression,
                                                  typeSystem::NonowningTypePointer desiredType);
          [[nodiscard]] bool IsAggregateClass(typeSystem::NonowningTypePointer type) const;
          [[nodiscard]] bool IsConstDefaultConstructible(typeSystem::NonowningTypePointer type) const;
          [[nodiscard]] typeSystem::NonowningTypePointer PointerTo(typeSystem::NonowningTypePointer type) const;
          [[nodiscard]] const SingleAssignRegisterNode* AddressOfAllocation(const SingleAssignRegisterNode* object,
                                                                            typeSystem::NonowningTypePointer type,
                                                                            const Location& source);
          [[nodiscard]] const SingleAssignRegisterNode* AddByteOffset(const SingleAssignRegisterNode* address,
                                                                      std::size_t offset, const Location& source);
          void InitialiseAtAddress(typeSystem::NonowningTypePointer type, const SingleAssignRegisterNode* address,
                                   const ast::NodePointer* initialiser, ast::InitialisationType initialisationType,
                                   ObjectInitialisationMode mode, const Location& source,
                                   bool aggregateElement = false);
          void InitialiseClassAtAddress(typeSystem::NonowningTypePointer type, const SingleAssignRegisterNode* address,
                                        const ast::NodePointer* initialiser, ast::InitialisationType initialisationType,
                                        ObjectInitialisationMode mode, const Location& source);
          void InitialiseClassFromExpression(typeSystem::NonowningTypePointer type,
                                             const SingleAssignRegisterNode* address, Expression initialiser,
                                             const Location& source, bool allowExplicit = true);
          [[nodiscard]] Expression PrepareByValueArgument(Expression argument,
                                                          typeSystem::NonowningTypePointer parameterType,
                                                          const Location& source);
          void CopyClassAtAddress(typeSystem::NonowningTypePointer type, const SingleAssignRegisterNode* destination,
                                  const SingleAssignRegisterNode* source, const Location& location,
                                  bool moveFromSource = false,
                                  typeSystem::Qualifiers sourceQualifiers = typeSystem::Qualifiers::None);
          void CopyAggregateAtAddress(typeSystem::NonowningTypePointer type,
                                      const SingleAssignRegisterNode* destination,
                                      const SingleAssignRegisterNode* source, const Location& location);
          void AssignClassAtAddress(typeSystem::NonowningTypePointer type, const SingleAssignRegisterNode* destination,
                                    Expression source, const Location& location);
          void AssignClassSubobjectAtAddress(typeSystem::NonowningTypePointer type,
                                             const SingleAssignRegisterNode* destination,
                                             const SingleAssignRegisterNode* source, const Location& location,
                                             bool moveFromSource, typeSystem::Qualifiers sourceQualifiers);
          void RegisterObjectForDestruction(typeSystem::NonowningTypePointer type,
                                            const SingleAssignRegisterNode* address, const Location& source,
                                            ABICleanupKind abiCleanupKind = ABICleanupKind::None);
          void RegisterTemporaryForDestruction(typeSystem::NonowningTypePointer type,
                                               const SingleAssignRegisterNode* address, const Location& source,
                                               ABICleanupKind abiCleanupKind = ABICleanupKind::None);
          void RegisterByValueParameterForDestruction(typeSystem::NonowningTypePointer type,
                                                      const SingleAssignRegisterNode* parameterStorage,
                                                      const Location& source);
          void RegisterCallArgumentDestructors(const FunctionScope& function,
                                               const std::vector<const SingleAssignRegisterNode*>& arguments,
                                               const Location& source);
          void EmitDestructorsFrom(std::size_t depth);
          void EmitTemporaryDestructorsFrom(std::size_t depth);
          void EmitFunctionScopeDestruction(FunctionContext& function, const Location& source);
          void DestroyObjectAtAddress(typeSystem::NonowningTypePointer type, const SingleAssignRegisterNode* address,
                                      const Location& source, ABICleanupKind abiCleanupKind = ABICleanupKind::None);
          void DestroyClassMembersAtAddress(const typeSystem::ClassInfo& info, const SingleAssignRegisterNode* address,
                                            ABICleanupKind abiCleanupKind = ABICleanupKind::None);
          [[nodiscard]] std::optional<std::vector<Expression>> ParseConstructorArguments(
               const ast::NodePointer* initialiser, ObjectInitialisationMode mode);
          [[nodiscard]] std::optional<std::size_t> ConstructorArgumentCost(
               typeSystem::NonowningTypePointer parameterType, const Expression& argument) const;
          [[nodiscard]] std::optional<ConstructorSelection> SelectConstructor(const typeSystem::ClassInfo& info,
                                                                              std::vector<Expression> arguments,
                                                                              const Location& source,
                                                                              bool allowExplicit = true);
          void InitialiseClassWithConstructors(typeSystem::NonowningTypePointer type,
                                               const SingleAssignRegisterNode* address,
                                               const ast::NodePointer* initialiser,
                                               ast::InitialisationType initialisationType,
                                               ObjectInitialisationMode mode, const Location& source,
                                               const typeSystem::ClassType* classType);
          void ExecuteConstructor(typeSystem::NonowningTypePointer type, const SingleAssignRegisterNode* address,
                                  const typeSystem::ClassInfo& info, ConstructorSelection selection,
                                  ObjectInitialisationMode mode, const ast::NodePointer* initialiser,
                                  const Location& source);
          void InitialiseClassWithoutConstructors(typeSystem::NonowningTypePointer type,
                                                  const SingleAssignRegisterNode* address,
                                                  const ast::NodePointer* initialiser, ObjectInitialisationMode mode,
                                                  const Location& source, const typeSystem::ClassType* classType);
          void InitialiseEmptyClassList(typeSystem::NonowningTypePointer type, const SingleAssignRegisterNode* address,
                                        const Location& source, const typeSystem::ClassType* classType);
          void InitialisePositionalAggregate(const SingleAssignRegisterNode* address,
                                             const ast::InitialiserListNode& list, const Location& source,
                                             const typeSystem::ClassType* classType);
          void InitialisePositionalAggregateFields(const std::vector<ast::NodePointer>& clauses,
                                                   std::size_t& nextClause, const typeSystem::ClassType* aggregate,
                                                   const SingleAssignRegisterNode* aggregateAddress,
                                                   const Location& source);
          void InitialisePositionalAggregateSubobject(const std::vector<ast::NodePointer>& clauses,
                                                      std::size_t& nextClause,
                                                      typeSystem::NonowningTypePointer subobjectType,
                                                      const SingleAssignRegisterNode* subobjectAddress,
                                                      const typeSystem::ClassType* owningClass,
                                                      const SingleAssignRegisterNode* owningObjectAddress,
                                                      std::size_t owningFieldIndex, const Location& source);
          void InitialiseDesignatedAggregate(typeSystem::NonowningTypePointer type,
                                             const SingleAssignRegisterNode* address,
                                             const ast::InitialiserListNode& list, const Location& source,
                                             const typeSystem::ClassType* classType);
          void InitialiseArrayAtAddress(typeSystem::NonowningTypePointer type, const SingleAssignRegisterNode* address,
                                        const ast::NodePointer* initialiser, ObjectInitialisationMode mode,
                                        const Location& source);
          void InitialiseClassMembers(typeSystem::NonowningTypePointer type, const SingleAssignRegisterNode* address,
                                      const Location& source);
          void InitialiseDefaultMember(typeSystem::NonowningTypePointer classType, const typeSystem::ClassField& field,
                                       std::size_t fieldIndex, const SingleAssignRegisterNode* objectAddress,
                                       const SingleAssignRegisterNode* memberAddress, const Location& source);
          void ZeroInitialiseAtAddress(typeSystem::NonowningTypePointer type, const SingleAssignRegisterNode* address,
                                       const Location& source);
          void InitialiseReferenceAtAddress(typeSystem::NonowningTypePointer type,
                                            const SingleAssignRegisterNode* address,
                                            const ast::NodePointer* initialiser,
                                            ast::InitialisationType initialisationType, const Location& source,
                                            bool aggregateElement = false);
          [[nodiscard]] const SingleAssignRegisterNode* BindReferenceExpression(typeSystem::NonowningTypePointer type,
                                                                                Expression referent,
                                                                                const Location& source,
                                                                                bool materialise = true);
          void StoreAtAddress(const SingleAssignRegisterNode* address, const SingleAssignRegisterNode* value,
                              typeSystem::NonowningTypePointer type, const Location& source);
          [[nodiscard]] Expression BuildMemberAccess(Expression objectPointer, const typeSystem::ClassInfo& info,
                                                     const typeSystem::ClassField& field, const Location& source);

          struct TypeNameLookup
          {
               enum struct Kind : std::uint_fast8_t
               {
                    NotFound,
                    NonType,
                    Alias,
                    Class,
               };

               Kind kind{Kind::NotFound};
               typeSystem::NonowningTypePointer alias{};
               typeSystem::ClassId classId{typeSystem::InvalidClassId};
          };

          struct DeclaratorTypeResult
          {
               typeSystem::NonowningTypePointer type{};
               bool unboundedArray{};
               bool failed{};
          };

          [[nodiscard]] TypeNameLookup LookupTypeName(const std::string& name) const; // ordinary lookup
          [[nodiscard]] std::optional<typeSystem::ClassId> LookupClassForElaboration(const std::string& name,
                                                                                     const Location& /*source*/);
          [[nodiscard]] Scope& NearestNamespaceOrBlockScope(void) const;
          [[nodiscard]] std::vector<typeSystem::ScopeSegment> EnclosingPathUpTo(const Scope& target) const;
          typeSystem::ClassId DeclareClassInScope(Scope& scope, const ast::ClassType& node);
          typeSystem::ClassId ResolveElaboratedClass(const ast::ClassType& node); // `struct X *p`
          typeSystem::ClassId DefineClass(const ast::ClassDefNode& node);
          void ParseClassMember(const ast::NodePointer& member, typeSystem::ClassId id, typeSystem::Access& access,
                                std::vector<typeSystem::ClassField>& fields,
                                std::vector<DeferredMemberInitialiser>& deferredInitialisers,
                                std::vector<DeferredFunctionBody>& deferredFunctionBodies);
          void DeclareImplicitConstructors(typeSystem::ClassId id);
          void MarkDefaultedConstructorsDeleted(typeSystem::ClassId id);
          [[nodiscard]] DeclaratorTypeResult ResolveDeclaratorType(
               const ast::Declarator& declarator, typeSystem::NonowningTypePointer base, const std::string& name,
               bool allowUnboundedOutermost, std::optional<std::size_t> ignoredFunctionSuffix = std::nullopt,
               typeSystem::LanguageLinkage languageLinkage = typeSystem::LanguageLinkage::Cpp);
          void CheckClassKey(const typeSystem::ClassInfo& info, const ast::ClassType& node);
          void ParseMemberDeclaration(const ast::MemberDeclarationNode& node, typeSystem::ClassId id,
                                      typeSystem::Access access, std::vector<typeSystem::ClassField>& fields,
                                      std::vector<DeferredMemberInitialiser>& deferredInitialisers,
                                      std::vector<DeferredFunctionBody>& deferredFunctionBodies,
                                      ClassConstructor* templateConstructor = nullptr);
          void EmitMemberFunctionBody(const ast::MemberDeclarator& declarator,
                                      const std::shared_ptr<FunctionScope>& function, typeSystem::ClassId id);
          void EmitConstructorBody(const std::shared_ptr<FunctionScope>& function, typeSystem::ClassId id,
                                   Location source, std::span<const ast::NodePointer> body);
          [[nodiscard]] bool RequireComplete(typeSystem::NonowningTypePointer type, const Location& source,
                                             std::string_view what) const;
          [[nodiscard]] bool RejectClassByValue(typeSystem::NonowningTypePointer type, const Location& source,
                                                std::string_view what) const;
          [[nodiscard]] bool CanAccess(typeSystem::ClassId id, typeSystem::Access access) const;
          [[nodiscard]] typeSystem::NonowningTypePointer AddQualifiers(typeSystem::NonowningTypePointer type,
                                                                       typeSystem::Qualifiers qualifiers) const;
          void StoreDefaultMemberInitialiser(typeSystem::ClassId id, std::size_t fieldIndex,
                                             const ast::MemberDeclarator& declarator,
                                             typeSystem::NonowningTypePointer memberType, const Location& source);
          void ParseNestedClass(const ast::ClassType& nested, typeSystem::Access access,
                                std::vector<typeSystem::ClassField>& fields);

          [[nodiscard]] std::optional<std::uint64_t> EvaluateArrayBound(const ast::NodePointer& bound,
                                                                        const std::string& name);
          [[nodiscard]] std::optional<bool> EvaluateNoexceptSpecifier(const ast::NoexceptSpecifier& specifier);
          Expression ParseArrayInitialiser(const ast::NodePointer& initialiser,
                                           typeSystem::NonowningTypePointer arrayType, const std::string& name);
          [[nodiscard]] std::optional<std::uint64_t> InferArrayLength(const ast::NodePointer& initialiser,
                                                                      typeSystem::NonowningTypePointer elementType,
                                                                      const std::string& name, const Location& source);

          [[nodiscard]] bool IsNarrowingConversion(const Expression& expression,
                                                   typeSystem::NonowningTypePointer toType) const;

          [[nodiscard]] TypeRequest TypeASTToRequest(const ast::NodePointer& type, bool requireComplete = true);
          [[nodiscard]] static TypeRequest ResolvedTypeToRequest(typeSystem::NonowningTypePointer type, bool isConst,
                                                                 bool isVolatile);
          [[nodiscard]] TypeRequest TemplateTypeToRequest(const ast::SimpleTemplateIdNode& templateId,
                                                          const Scope* lookupScope, bool requireComplete);
          [[nodiscard]] typeSystem::NonowningTypePointer ParseType(const ast::NodePointer& type);
          [[nodiscard]] Expression ConvertTo(Expression expression, typeSystem::NonowningTypePointer toType,
                                             bool isDirect = false) const;
          [[nodiscard]] bool IsEligibleForStringLiteralInitialisation(typeSystem::NonowningTypePointer type) const;

          [[nodiscard]] Expression MakeNonZeroTest(Expression operand, const Location& source) const;

          /// <summary>
          /// Only for integral conversions that are known to be integral conversions. If the conversion is not
          /// integral, the behaviour of this function is undefined.
          /// </summary>
          /// <param name="expression"></param>
          /// <param name="type"></param>
          /// <returns></returns>
          Expression ConvertIntegral(Expression expression, const typeSystem::IntegralType* type) const;

          // matching
          MatchingScore MatchFunction(const std::shared_ptr<FunctionScope>& function,
                                      const std::vector<Expression>& arguments,
                                      std::vector<std::size_t>* argumentCosts = nullptr);

          std::size_t _nextLabelIndex{};

          struct JumpTargets
          {
               std::string breakLabel;
               std::optional<std::string> continueLabel;
               std::size_t destructionDepth{};
          };

          std::vector<JumpTargets> _jumpStack{};

          struct JumpScope
          {
               JumpScope(IR& ir, std::string breakLabel, std::optional<std::string> continueLabel) : _ir(&ir)
               {
                    const auto* function =
                         dynamic_cast<const FunctionContext*>(ir.GetContext().contextSequence.back().get());
                    const auto depth = function == nullptr ? 0 : function->automaticObjects.size();
                    this->_depth = depth;
                    this->_ir->_jumpStack.push_back({
                         .breakLabel = std::move(breakLabel),
                         .continueLabel = std::move(continueLabel),
                         .destructionDepth = depth,
                    });
               }
               JumpScope(const JumpScope&) = delete;
               JumpScope& operator=(const JumpScope&) = delete;
               ~JumpScope()
               {
                    this->_ir->_jumpStack.pop_back();
               }
               [[nodiscard]] std::size_t Depth(void) const noexcept
               {
                    return this->_depth;
               }

          private:
               IR* _ir;
               std::size_t _depth{};
          };

          [[nodiscard]] bool EmitConditionalBranch(const ast::NodePointer& condition, const std::string& trueLabel,
                                                   const std::string& falseLabel, const Location& source);

          [[nodiscard]] Expression ParseCondition(const ast::NodePointer& condition); // already converts!!1!
          [[nodiscard]] std::string MakeLabelName(std::string_view hint);
          void EmitLabel(std::string name, const Location& source);
          void EmitJump(std::string target, const Location& source);
          void EmitBranch(const SingleAssignRegisterNode* condition, std::string trueLabel, std::string falseLabel,
                          const Location& source);

          struct CommonOperands
          {
               Expression left;
               Expression right;
               const typeSystem::IntegralType* type;
          };

          [[nodiscard]] std::optional<CommonOperands> UsualArithmeticConversions(Expression left,
                                                                                 Expression right) const;

          template <typename TNode>
          [[nodiscard]] Expression ParseIntegralBinary(Expression left, Expression right, const Location& source) const
          {
               auto operands = UsualArithmeticConversions(std::move(left), std::move(right));
               if (!operands) return nullptr;

               return std::make_unique<PRValue>(
                    operands->type,
                    std::unique_ptr<TNode, IRDeleter>{
                         new (*this->GetContext().nodeAllocator)
                              TNode(std::move(operands->left), std::move(operands->right), source),
                    },
                    false);
          }

          [[nodiscard]] Expression ParseRelationalExpression(Expression left, ast::Operator operator_, Expression right,
                                                             const Location& source) const;

          struct BlockScope
          {
               explicit BlockScope(IR& ir) noexcept : _ir(&ir)
               {
               }
               BlockScope(const BlockScope&) = delete;
               BlockScope& operator=(const BlockScope&) = delete;
               ~BlockScope() = default;

          private:
               [[maybe_unused]] IR* _ir;
          };

          void EmitThisPrologue(typeSystem::NonowningTypePointer thisType, const Location& source);
          void LowerClassFunctionCallInto(FunctionCallNode& call, const SingleAssignRegisterNode* destination,
                                          const Location& source, std::vector<NodePointer>& built);
     };
} // namespace ecpps::ir
