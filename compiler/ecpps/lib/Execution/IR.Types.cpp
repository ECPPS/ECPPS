#include <Diagnostics/Diagnostics.h>
#include <Diagnostics/Error.h>
#include <Execution/Constexpr.h>
#include <Execution/Context.h>
#include <Execution/Diagnostics.h>
#include <Execution/Expressions.h>
#include <Execution/HighLevel.h>
#include <Execution/IR.h>
#include <Execution/NodeBase.h>
#include <Execution/Operations.h>
#include <Execution/OverloadDiagnostics.h>
#include <Execution/Procedural.h>
#include <Parsing/AST.h>
#include <Parsing/ASTs/Type.h>
#include <Shared/BumpAllocator.h>
#include <TypeSystem/ArithmeticTypes.h>
#include <TypeSystem/ClassInfo.h>
#include <TypeSystem/ClassType.h>
#include <TypeSystem/CompoundTypes.h>
#include <TypeSystem/TypeBase.h>
#include <ecpps/utilitieslib/RuntimeAssert.h>
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <format>
#include <iterator>
#include <limits>
#include <memory>
#include <optional>
#include <ranges>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

#include "IR.Internal.h"

using IRNodePointer = ecpps::ir::NodePointer;
using ASTNodePointer = ecpps::ast::NodePointer;
using ecpps::Expression;

using ecpps::ir::detail::DeclaratorIdentifier;
using ecpps::ir::detail::DeclaresNonType;
using ecpps::ir::detail::Derivation;
using ecpps::ir::detail::ErrorRequest;
using ecpps::ir::detail::IsValidIntegerSpecifierCombination;
using ecpps::ir::detail::LastDerivation;
using ecpps::ir::detail::QualifiersFrom;

namespace
{
     bool HasMisplacedFunctionQualifiers(const ecpps::typeSystem::NonowningTypePointer type, const bool allowTopLevel)
     {
          if (type == nullptr) return false;
          if (const auto* function = type->CastTo<ecpps::typeSystem::FunctionType>())
          {
               const bool isQualified = function->IsConst() || function->IsVolatile() ||
                                        function->RefQualifier() != ecpps::typeSystem::FunctionRefQualifier::None;
               if (isQualified && !allowTopLevel) return true;
               if (HasMisplacedFunctionQualifiers(function->ReturnType(), false)) return true;
               return std::ranges::any_of(function->ParameterTypes(),
                                          [](const auto* parameter)
                                          {
                                               return HasMisplacedFunctionQualifiers(parameter, false);
                                          });
          }
          if (const auto* pointer = type->CastTo<ecpps::typeSystem::PointerType>())
               return HasMisplacedFunctionQualifiers(pointer->BaseType(), false);
          if (const auto* array = type->CastTo<ecpps::typeSystem::ArrayType>())
               return HasMisplacedFunctionQualifiers(array->ElementType(), false);
          if (const auto* reference = type->CastTo<ecpps::typeSystem::ReferenceType>())
               return HasMisplacedFunctionQualifiers(reference->BaseType(), false);
          return false;
     }

     ecpps::ir::ComparisonPredicate SelectPredicate(const ecpps::ast::Operator operator_, const bool isSigned)
     {
          using enum ecpps::ir::ComparisonPredicate;
          using ecpps::ast::Operator;
          switch (operator_)
          {
          case Operator::EqualsSign: return Equal;
          case Operator::NotEqual: return NotEqual;
          case Operator::Less: return isSigned ? SignedLess : UnsignedLess;
          case Operator::LessEqual: return isSigned ? SignedLessEqual : UnsignedLessEqual;
          case Operator::Greater: return isSigned ? SignedGreater : UnsignedGreater;
          case Operator::GreaterEqual: return isSigned ? SignedGreaterEqual : UnsignedGreaterEqual;
          default: throw TracedException(std::logic_error("Invalid relational operator"));
          }
     }
} // namespace

ecpps::ir::TypeRequest ecpps::ir::IR::ResolvedTypeToRequest(typeSystem::NonowningTypePointer type, bool isConst,
                                                            bool isVolatile)
{
     if (const auto* qualified = type->CastTo<typeSystem::QualifiedType>())
     {
          isConst = isConst || qualified->IsConst();
          isVolatile = isVolatile || qualified->IsVolatile();
     }
     const auto cv = QualifiersFrom(isConst, isVolatile);
     if (const auto* classType = type->CastTo<typeSystem::ClassType>())
          return {.kind = TypeKind::Compound, .qualifiers = cv, .data = ClassRequest{.id = classType->Info().id}};
     if (const auto* pointer = type->CastTo<typeSystem::PointerType>())
          return {
               .kind = TypeKind::Compound,
               .qualifiers = cv,
               .data = PointerRequest{.elementType = pointer->BaseType()},
          };
     if (const auto* function = type->CastTo<typeSystem::FunctionType>())
          return {
               .kind = TypeKind::Compound,
               .data =
                    FunctionRequest{
                         .returnType = function->ReturnType(),
                         .parameterTypes = function->ParameterTypes(),
                         .isVariadic = function->IsVariadic(),
                         .isNoexcept = function->IsNoexcept(),
                         .languageLinkage = function->GetLanguageLinkage(),
                         .isConst = function->IsConst(),
                         .isVolatile = function->IsVolatile(),
                         .refQualifier = function->RefQualifier(),
                    },
          };
     if (const auto* array = type->CastTo<typeSystem::ArrayType>())
          return {
               .kind = TypeKind::Compound,
               .data = BoundedArrayRequest{.elementType = array->ElementType(), .size = array->ElementCount()},
          };
     if (const auto* reference = type->CastTo<typeSystem::ReferenceType>())
          return {
               .kind = TypeKind::Compound,
               .qualifiers = {},
               .data = ReferenceRequest{.elementType = reference->BaseType(), .kind = reference->GetKind()},
          };
     if (type->CastTo<typeSystem::BooleanType>() != nullptr)
          return {.kind = TypeKind::Fundamental, .qualifiers = cv, .data = BooleanRequest{}};
     if (const auto* integer = type->CastTo<typeSystem::IntegralType>())
          return {
               .kind = TypeKind::Fundamental,
               .qualifiers = cv,
               .data =
                    StandardSignedIntegerRequest{
                         .size = integer->Kind(),
                         .signedness = integer->Sign(),
                         .isCharWithoutSign =
                              typeSystem::IsCharacter(type) && type->CastTo<typeSystem::CharacterType>()->IsPlainChar(),
                    },
          };
     if (type->CastTo<typeSystem::VoidType>() != nullptr)
          return {.kind = TypeKind::Fundamental, .qualifiers = cv, .data = VoidRequest{}};
     throw TracedException("Type aliases for this kind of type not yet implemented");
}

ecpps::ir::TypeRequest ecpps::ir::IR::TemplateTypeToRequest(const ast::SimpleTemplateIdNode& templateId,
                                                            const Scope* lookupScope, bool requireComplete)
{
     auto instantiation = this->GetContext().FindAndInstantiate(templateId, lookupScope, requireComplete);
     if (const auto* target = std::get_if<typeSystem::NonowningTypePointer>(&instantiation);
         target != nullptr && *target != nullptr)
          return ResolvedTypeToRequest(*target, templateId.isConst, templateId.isVolatile);
     if (!std::holds_alternative<std::monostate>(instantiation))
          DiagnosticSink::Report<diagnostics::TypeError>(this->GetContext(), "Expected a type template",
                                                         templateId.Source());
     return ErrorRequest();
}

[[nodiscard]] ecpps::ir::TypeRequest ecpps::ir::IR::TypeASTToRequest(const ast::NodePointer& type, bool requireComplete)
{
     auto& typeContext = GetTypeContext();

     const ast::Node* base = type.get();
     ecpps::ir::TypeRequest request{};

     if (const auto* templateId = dynamic_cast<const ast::SimpleTemplateIdNode*>(base))
          return TemplateTypeToRequest(*templateId, nullptr, requireComplete);

     if (const auto* array = dynamic_cast<const ast::ArrayType*>(base))
     {
          auto elementRequest = TypeASTToRequest(array->elementType, false);
          if (elementRequest.kind == TypeKind::Error) return elementRequest;

          const auto* element = typeContext.Get(elementRequest);
          if (element == nullptr || element->CastTo<typeSystem::ReferenceType>() != nullptr) return ErrorRequest();
          const auto length =
               array->size ? EvaluateArrayBound(array->size, array->ToString(0)) : std::optional<std::uint64_t>{0};
          if (!length.has_value()) return ErrorRequest();
          return TypeRequest{
               .kind = TypeKind::Compound,
               .data = BoundedArrayRequest{.elementType = element, .size = *length},
          };
     }

     if (const auto* basicType = dynamic_cast<const ast::BasicType*>(base); basicType != nullptr)
     {
          const std::string value{basicType->Value().View()};

          const auto qualifiers = QualifiersFrom(basicType->IsConst(), basicType->IsVolatile());
          const auto lookup = LookupTypeName(value);
          switch (lookup.kind)
          {
          case TypeNameLookup::Kind::Class:
               request.kind = TypeKind::Compound;
               request.qualifiers = qualifiers;
               request.data = ClassRequest{.id = lookup.classId};
               return request;

          case TypeNameLookup::Kind::NonType:
               DiagnosticSink::Report(this->GetContext(),
                                      diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                                           "'" + value + "' is not a type name", basicType->Source()));
               return ErrorRequest();

          case TypeNameLookup::Kind::Alias:
               return ResolvedTypeToRequest(lookup.alias, basicType->IsConst(), basicType->IsVolatile());
          case TypeNameLookup::Kind::NotFound: break;
          }

          request.kind = TypeKind::Fundamental;
          request.qualifiers = qualifiers;

          const auto fail = [&](std::string message)
          {
               std::vector<diagnostics::DiagnosticsMessage> diagnosticsList{};
               diagnosticsList.push_back(diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                    std::move(message), basicType->Source()));
               return ErrorRequest(std::move(diagnosticsList));
          };

          if (value == "void")
          {
               request.data = VoidRequest{};
               return request;
          }
          if (value == "bool")
          {
               request.data = BooleanRequest{};
               return request;
          }

          std::vector<std::string_view> tokens;
          std::string_view sv{value};
          while (!sv.empty())
          {
               const auto pos = sv.find(' ');
               tokens.emplace_back(sv.substr(0, pos));
               if (pos == std::string_view::npos) break;
               sv.remove_prefix(pos + 1);
          }
          using std::operator""sv;

          constexpr std::array integerKeywords{"char"sv, "short"sv, "int"sv, "long"sv, "signed"sv, "unsigned"sv};
          constexpr std::array unsupportedKeywords{
               "float"sv, "double"sv, "wchar_t"sv, "char8_t"sv, "char16_t"sv, "char32_t"sv,
          };
          for (const auto token : tokens)
          {
               if (std::ranges::contains(unsupportedKeywords, token))
                    return fail(std::format("The type '{}' is not supported yet", token));
               if (!std::ranges::contains(integerKeywords, token))
                    return fail(tokens.size() == 1 ? std::format("Unknown type name '{}'", value)
                                                   : std::format("Invalid type specifier '{}'", value));
          }
          if (!IsValidIntegerSpecifierCombination(tokens))
               return fail(std::format("Invalid type specifier '{}'", value));

          StandardSignedIntegerRequest signedRequest{};
          const auto has = [&](const std::string_view t)
          {
               return std::ranges::contains(tokens, t);
          };
          const auto longCount = std::ranges::count(tokens, "long"sv);
          const bool isChar = has("char");
          const bool isShort = has("short");
          const bool isSigned = has("signed");
          const bool isUnsigned = has("unsigned");

          if (isChar && !isSigned && !isUnsigned)
          {
               signedRequest.isCharWithoutSign = true;
          }
          else
          {
               signedRequest.signedness =
                    isUnsigned ? typeSystem::Signedness::Unsigned : typeSystem::Signedness::Signed;
               if (isChar) signedRequest.size = typeSystem::TypeKind::Char;
               else if (isShort)
                    signedRequest.size = typeSystem::TypeKind::Short;
               else if (longCount == 1)
                    signedRequest.size = typeSystem::TypeKind::Long;
               else if (longCount >= 2)
                    signedRequest.size = typeSystem::TypeKind::LongLong;
               else
                    signedRequest.size = typeSystem::TypeKind::Int;
          }
          request.data = signedRequest;
          return request;
     }
     if (const auto* pointerType = dynamic_cast<const ast::PointerType*>(base); pointerType != nullptr)
     {
          auto baseTypeRequest = TypeASTToRequest(pointerType->BaseType(), false);
          if (baseTypeRequest.kind == TypeKind::Error) return baseTypeRequest;

          const auto* baseType = typeContext.Get(baseTypeRequest);
          if (baseType == nullptr) return ErrorRequest();
          request.kind = TypeKind::Compound;
          request.qualifiers = QualifiersFrom(pointerType->IsConst(), pointerType->IsVolatile());

          request.data = PointerRequest{.elementType = baseType};
          return request;
     }
     if (const auto* referenceType = dynamic_cast<const ast::ReferenceType*>(base); referenceType != nullptr)
     {
          auto baseTypeRequest = TypeASTToRequest(referenceType->BaseType(), false);
          if (baseTypeRequest.kind == TypeKind::Error) return baseTypeRequest;

          const auto* baseType = typeContext.Get(baseTypeRequest);
          if (baseType == nullptr) return ErrorRequest();
          auto referenceKind = referenceType->GetKind() == ast::ReferenceType::Kind::LValue
                                    ? typeSystem::ReferenceType::Kind::LValue
                                    : typeSystem::ReferenceType::Kind::RValue;
          if (const auto* existingReference = baseType->CastTo<typeSystem::ReferenceType>())
          {
               referenceKind = existingReference->GetKind() == typeSystem::ReferenceType::Kind::LValue ||
                                         referenceKind == typeSystem::ReferenceType::Kind::LValue
                                    ? typeSystem::ReferenceType::Kind::LValue
                                    : typeSystem::ReferenceType::Kind::RValue;
               baseType = existingReference->BaseType();
          }
          request.kind = TypeKind::Compound;
          request.data = ReferenceRequest{.elementType = baseType, .kind = referenceKind};
          return request;
     }
     if (const auto* qualifiedType = dynamic_cast<const ast::QualifiedType*>(base); qualifiedType != nullptr)
     {
          if (qualifiedType->Sections().Size() == 0)
               return TypeASTToRequest(qualifiedType->UnqualifiedType(), requireComplete);

          Scope* targetScope{};
          std::shared_ptr<ClassContext> optClassCtx = nullptr;
          const auto classScope = [&](typeSystem::NonowningTypePointer type, Location source) -> Scope*
          {
               const auto* classType = type->CastTo<typeSystem::ClassType>();
               if (classType == nullptr || !RequireComplete(classType, source, "a nested type lookup")) return nullptr;
               const auto record = this->GetContext().classTable->classes.find(classType->Info().id);
               if (record == this->GetContext().classTable->classes.end() || record->second.scope == nullptr)
                    return nullptr;
               optClassCtx = std::make_shared<ClassContext>(record->second.scope, classType->Info().id);
               return record->second.scope;
          };
          for (const auto& context : this->GetContext().contextSequence | std::views::reverse)
          {
               auto* scope = &context->GetScope();
               optClassCtx.reset();
               for (const auto& section : qualifiedType->Sections())
               {
                    if (scope == nullptr) break;
                    if (dynamic_cast<const ast::GlobalScopeNode*>(section.node.get()) != nullptr)
                    {
                         scope = this->GetContext().globalScope.get();
                         continue;
                    }
                    if (const auto* templateId = dynamic_cast<const ast::SimpleTemplateIdNode*>(section.node.get()))
                    {
                         const auto* lookupScope = &section == &qualifiedType->Sections()[0] ? nullptr : scope;
                         const auto* qualifier = typeContext.Get(TemplateTypeToRequest(*templateId, lookupScope, true));
                         if (qualifier == nullptr) return ErrorRequest();
                         scope = classScope(qualifier, templateId->Source());
                         continue;
                    }
                    const auto* name = dynamic_cast<const ast::BasicType*>(section.node.get());
                    if (name == nullptr)
                    {
                         scope = nullptr;
                         break;
                    }
                    Scope* nestedScope{};
                    const auto aliases = scope->Lookup<ScopeNameKind::TypeAlias>(std::string{name->Value().View()});
                    if (!aliases.empty())
                    {
                         scope = classScope(aliases.front(), section.node->Source());
                         continue;
                    }
                    auto* namespaceScope = dynamic_cast<NamespaceScope*>(scope);
                    if (namespaceScope != nullptr)
                    {
                         for (const auto& candidate : namespaceScope->subNamespaces)
                              if (candidate->Name() == std::string{name->Value().View()})
                              {
                                   nestedScope = candidate.get();
                                   break;
                              }
                    }

                    for (const auto& candidate : scope->classScopes)
                         if (candidate->name == std::string{name->Value().View()})
                         {
                              nestedScope = candidate.get();
                              optClassCtx = std::make_shared<ClassContext>(nestedScope, candidate->id);
                              break;
                         }

                    scope = nestedScope;
               }
               if (scope != nullptr)
               {
                    targetScope = scope;
                    break;
               }
          }
          if (targetScope == nullptr)
          {
               std::vector<diagnostics::DiagnosticsMessage> diagnosticsList{};
               diagnosticsList.push_back(diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                    std::format("Unknown type name '{}'", qualifiedType->ToString(0)), qualifiedType->Source()));
               return ErrorRequest(std::move(diagnosticsList));
          }

          if (const auto* templateId =
                   dynamic_cast<const ast::SimpleTemplateIdNode*>(qualifiedType->UnqualifiedType().get()))
               return TemplateTypeToRequest(*templateId, targetScope, requireComplete);

          auto lookupContext = this->GetContext();
          lookupContext.contextSequence.clear();
          const auto isNamespace = optClassCtx == nullptr;
          if (isNamespace) lookupContext.contextSequence.push_back(std::make_shared<NamespaceContext>(targetScope));
          else
               lookupContext.contextSequence.push_back(optClassCtx);
          IR lookupIr{&lookupContext};
          return lookupIr.TypeASTToRequest(qualifiedType->UnqualifiedType(), requireComplete);
     }
     if (const auto* classType = dynamic_cast<const ast::ClassType*>(base); classType != nullptr)
     {
          const auto id = dynamic_cast<const ast::ClassDefNode*>(classType) != nullptr
                               ? DefineClass(static_cast<const ast::ClassDefNode&>(*classType)) // NOLINT
                               : ResolveElaboratedClass(*classType);
          if (id == typeSystem::InvalidClassId) return ErrorRequest();
          request.kind = TypeKind::Compound;
          request.qualifiers = QualifiersFrom(classType->IsConst(), classType->IsVolatile());
          request.data = ClassRequest{.id = id};
          return request;
     }

     throw TracedException("not implemented");
}

ecpps::typeSystem::NonowningTypePointer ecpps::ir::IR::ParseType(const ast::NodePointer& type)
{
     auto& typeContext = GetTypeContext();
     auto request = TypeASTToRequest(type);
     if (auto* invalid = std::get_if<InvalidRequest>(&request.data))
          for (auto& diagnostic : invalid->diagnostics)
               DiagnosticSink::Report(this->GetContext(), std::move(diagnostic));

     return typeContext.Get(request);
}

Expression ecpps::ir::IR::ConvertTo(Expression expression, typeSystem::NonowningTypePointer toType, bool isDirect) const
{
     if (expression == nullptr || toType == nullptr) return nullptr;

     if (IsBoolean(toType))
     {
          if (isDirect && expression->Type()->CastTo<typeSystem::NullptrType>() != nullptr)
               return std::make_unique<PRValue>(
                    toType,
                    std::unique_ptr<IntegralNode, IRDeleter>{new (*this->GetContext().nodeAllocator)
                                                                  IntegralNode(false, expression->Value()->Source())},
                    true);

          if (const auto* array = expression->Type()->CastTo<typeSystem::ArrayType>())
          {
               expression = ConvertTo(std::move(expression), PointerTo(array->ElementType()));
               if (!expression) return nullptr;
          }
     }
     if (const auto* functionType = expression->Type()->CastTo<typeSystem::FunctionType>();
         functionType != nullptr && toType->CastTo<typeSystem::BooleanType>() != nullptr)
     {
          expression = ConvertTo(std::move(expression), PointerTo(functionType));
          if (expression == nullptr) return nullptr;
     }

     const auto constexprResult = expression->Value()->TryConstantEvaluate(EvaluationContext{.currentDepth = 0});
     if (constexprResult.has_value())
     {
          const auto& value = *constexprResult;
          try
          {
               expression =
                    ConstantEvaluationResultToExpression(value, expression->Type(), *this->GetContext().nodeAllocator);
          }
          catch (...)
          {
               DiagnosticSink::Report(
                    this->GetContext(),
                    std::make_unique<diagnostics::ConstantEvaluationWarning>(
                         "Failed to use the constant expression evaluation result", expression->Value()->Source()));
          }
     }

     auto comparison = toType->CompareTo(expression->Type());

     if (!comparison.IsValid())
     {
          const auto userDefined =
               detail::FindConversionFunction(this->GetContext(), expression, toType, isDirect && IsBoolean(toType));
          if (userDefined.has_value())
          {
               if (userDefined->ambiguous || userDefined->function == nullptr)
               {
                    DiagnosticSink::Report(this->GetContext(),
                                           diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                                                std::format("Conversion from '{}' to '{}' is ambiguous",
                                                            expression->Type()->Name(), toType->Name()),
                                                expression->Value()->Source()));
                    return nullptr;
               }
               const auto& function = userDefined->function;
               if (!this->CanAccess(function->memberClassInfo->id, function->memberAccess) || function->isDeleted)
               {
                    const auto candidate = overloadDiagnostics::Candidate{
                         .signature = detail::FormatFunctionSignature(function),
                         .source = function->source,
                         .isDeleted = function->isDeleted,
                    };
                    DiagnosticSink::Report(this->GetContext(),
                                           overloadDiagnostics::SelectedOverloadFailure(
                                                candidate.signature, expression->Value()->Source(),
                                                !this->CanAccess(function->memberClassInfo->id, function->memberAccess),
                                                function->isDeleted, candidate));
                    return nullptr;
               }
               if (!expression->IsGLValue())
               {
                    DiagnosticSink::Report(this->GetContext(),
                                           diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                                                "Conversion functions on class prvalues are not supported yet",
                                                expression->Value()->Source()));
                    return nullptr;
               }

               const auto source = expression->Value()->Source();
               auto objectPointer = this->ParseAddressOfExpression(std::move(expression), source);
               if (objectPointer == nullptr) return nullptr;
               std::vector<Expression> arguments{};
               arguments.push_back(std::move(objectPointer));
               auto call = std::unique_ptr<FunctionCallNode, IRDeleter>{
                    new (*this->GetContext().nodeAllocator) FunctionCallNode(function, std::move(arguments), source)};
               if (const auto* reference = function->returnType->CastTo<typeSystem::ReferenceType>();
                   reference != nullptr)
               {
                    auto pointerResult =
                         std::make_unique<PRValue>(PointerTo(reference->BaseType()), std::move(call), false);
                    auto dereference = std::unique_ptr<high::DereferenceNode, IRDeleter>{new (
                         *this->GetContext().nodeAllocator) high::DereferenceNode(std::move(pointerResult), source)};
                    if (reference->GetKind() == typeSystem::ReferenceType::Kind::LValue)
                         expression = std::make_unique<LValue>(reference->BaseType(), std::move(dereference), false);
                    else
                         expression = std::make_unique<XValue>(reference->BaseType(), std::move(dereference), false);
               }
               else
               {
                    expression = std::make_unique<PRValue>(function->returnType, std::move(call), false);
               }
               comparison = toType->CompareTo(expression->Type());
          }
     }

     if (!comparison.IsValid())
     {
          DiagnosticSink::Report(this->GetContext(), diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                                                          "Cannot convert from " + expression->Type()->Name() +
                                                               " (aka " + expression->Type()->RawName() + ") to type " +
                                                               toType->Name() + " (aka " + toType->RawName() + ")",
                                                          expression->Value()->Source()));
          return nullptr;
     }

     if (comparison.Sequence().Size() == 0) return expression;

     if (comparison.Sequence().Size() == 2 &&
         *comparison.Sequence().begin() == typeSystem::ConversionSequence::ConversionKind::FunctionToPointer &&
         *std::next(comparison.Sequence().begin()) ==
              typeSystem::ConversionSequence::ConversionKind::FunctionPointerConversion)
     {
          auto* const dereference = dynamic_cast<high::DereferenceNode*>(expression->Value().get());
          runtime_assert(dereference != nullptr, "Function lvalues must be represented by an indirection node");
          return ConvertTo(std::move(*dereference).Operand(), toType);
     }

     if (comparison.Sequence().Size() == 1)
     {
          const auto& conversion = *comparison.Sequence().begin();
          if (conversion == typeSystem::ConversionSequence::ConversionKind::BooleanConversion)
          {
               const auto source = expression->Value()->Source();
               return MakeNonZeroTest(std::move(expression), source);
          }
          if (conversion == typeSystem::ConversionSequence::ConversionKind::IntegralConversion ||
              conversion == typeSystem::ConversionSequence::ConversionKind::IntegralPromotion)
          {
               const auto* intType = toType->CastTo<typeSystem::IntegralType>();
               runtime_assert(intType != nullptr,
                              std::format("Presumed integral type {} turned out not to be one", toType->RawName()));
               return ConvertIntegral(std::move(expression), intType);
          }
          if (conversion == typeSystem::ConversionSequence::ConversionKind::ArrayToPointer)
          {
               const auto* pointerType = toType->CastTo<typeSystem::PointerType>();
               runtime_assert(pointerType != nullptr,
                              std::format("Presumed pointer type {} turned out not to be one", toType->RawName()));

               runtime_assert(expression->IsRValue() || expression->IsLValue(), "Expected an rvalue or an lvalue for "
                                                                                "the array-to-pointer conversion. See "
                                                                                "[conv.array]");

               const auto wasConstexpr = expression->IsConstantExpression();
               if (expression->IsPRValue())
               {
                    NodePointer decayNode{};

                    if (auto* const intArray = dynamic_cast<IntegerArrayNode*>(expression->Value().get()))
                    {
                         const auto source = intArray->Source();

                         decayNode = std::unique_ptr<TemporaryIntegerArrayDecayNode, IRDeleter>(
                              new (*this->GetContext().nodeAllocator)
                                   TemporaryIntegerArrayDecayNode(std::move(expression), source));
                    }
                    else
                    {
                         throw TracedException("array-to-pointer is not supported yet");
                    }

                    return std::make_unique<PRValue>(pointerType, std::move(decayNode), wasConstexpr);
               }

               if (expression->IsLValue())
               {
                    std::string variableName{};
                    if (const auto* const referenceNode = dynamic_cast<const ReferenceNode*>(expression->Value().get()))
                         variableName = referenceNode->Address();
                    else if (const auto* const loadNode = dynamic_cast<const LoadNode*>(expression->Value().get()))
                         variableName = loadNode->Address();

                    const auto source = expression->Value()->Source();
                    if (!variableName.empty())
                    {
                         const auto* const allocReg = ResolveAllocReg(variableName);
                         if (allocReg == nullptr)
                         {
                              DiagnosticSink::Report(
                                   this->GetContext(),
                                   diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                                        "Cannot resolve allocation register for variable '" + variableName + "'",
                                        source));
                              return nullptr;
                         }

                         auto& allocator = *this->GetContext().nodeAllocator;
                         auto registerReference =
                              std::make_unique<LValue>(expression->Type(),
                                                       std::unique_ptr<SSARegisterReferenceNode, IRDeleter>{
                                                            new (allocator) SSARegisterReferenceNode(allocReg, source)},
                                                       false);

                         NodePointer decayNode = std::unique_ptr<LoadArrayDecayNode, IRDeleter>(
                              new (allocator) LoadArrayDecayNode(std::move(registerReference), source));

                         return std::make_unique<PRValue>(pointerType, std::move(decayNode), wasConstexpr);
                    }

                    auto arrayAddress = this->ParseAddressOfExpression(std::move(expression), source);
                    if (arrayAddress == nullptr) return nullptr;
                    return std::make_unique<PRValue>(
                         pointerType,
                         std::unique_ptr<high::PointerConversionNode, IRDeleter>{
                              new (*this->GetContext().nodeAllocator)
                                   high::PointerConversionNode(std::move(arrayAddress), pointerType, source)},
                         wasConstexpr);
               }

               throw TracedException(std::logic_error("Unsupported conversion"));
          }
          if (conversion == typeSystem::ConversionSequence::ConversionKind::FunctionToPointer)
          {
               [[maybe_unused]] const auto* pointerType = toType->CastTo<typeSystem::PointerType>();
               runtime_assert(pointerType != nullptr &&
                                   pointerType->BaseType()->CastTo<typeSystem::FunctionType>() != nullptr,
                              "Function-to-pointer conversion requires a pointer to a function type");

               auto* const dereference = dynamic_cast<high::DereferenceNode*>(expression->Value().get());
               runtime_assert(dereference != nullptr, "Function lvalues must be represented by an indirection node");
               return ConvertTo(std::move(*dereference).Operand(), toType);
          }
          if (conversion == typeSystem::ConversionSequence::ConversionKind::FunctionPointerConversion ||
              conversion == typeSystem::ConversionSequence::ConversionKind::PointerConversion ||
              conversion == typeSystem::ConversionSequence::ConversionKind::QualifierConversion)
          {
               const auto wasConstexpr = expression->IsConstantExpression();
               const auto source = expression->Value()->Source();
               const bool isPRValue =
                    expression->IsPRValue() || expression->Type()->CastTo<typeSystem::NullptrType>() != nullptr;
               const bool isXValue = expression->IsXValue();
               const bool isLValue = expression->IsLValue();

               auto castNode = std::unique_ptr<high::PointerConversionNode, IRDeleter>(
                    new (*this->GetContext().nodeAllocator)
                         high::PointerConversionNode(std::move(expression), toType, source));

               if (isPRValue) return std::make_unique<PRValue>(toType, std::move(castNode), wasConstexpr);
               if (isXValue) return std::make_unique<XValue>(toType, std::move(castNode), wasConstexpr);
               if (isLValue) return std::make_unique<LValue>(toType, std::move(castNode), wasConstexpr);

               throw TracedException(std::logic_error("Unknown value category"));
          }
     }

     throw TracedException(std::logic_error("Unsupported conversion"));
}

bool ecpps::ir::IR::IsEligibleForStringLiteralInitialisation(typeSystem::NonowningTypePointer type) const
{
     return IsCharacter(type);
}

Expression ecpps::ir::IR::ConvertIntegral(Expression expression, const typeSystem::IntegralType* type) const
{
     const auto& expressionType = expression->Type();
     const auto& source = expression->Value()->Source();

     if (auto* const integralNode = dynamic_cast<IntegralNode*>(expression->Value().get()); integralNode != nullptr)
     {
          const auto normalise = [](std::uint64_t value, const typeSystem::IntegralType& integer)
          {
               const auto width = integer.Width();
               if (width == 0 || width >= std::numeric_limits<std::uint64_t>::digits) return value;
               const auto mask = (std::uint64_t{1} << width) - 1;
               value &= mask;
               if (integer.Sign() == typeSystem::Signedness::Signed && (value & (std::uint64_t{1} << (width - 1))) != 0)
                    value |= ~mask;
               return value;
          };
          auto value = integralNode->Value();
          if (const auto* from = expressionType->CastTo<typeSystem::IntegralType>()) value = normalise(value, *from);
          integralNode->Value(normalise(value, *type));
          return std::make_unique<PRValue>(type, std::move(std::move(*expression).Value()),
                                           expression->IsConstantExpression());
     }
     if (IsArithmetic(expressionType))
          return std::make_unique<PRValue>(type,
                                           std::unique_ptr<high::ConvertNode, IRDeleter>{
                                                new (*this->GetContext().nodeAllocator)
                                                     high::ConvertNode(std::move(expression), type, source)},
                                           false);
     return nullptr;
}

Expression ecpps::ir::IR::MakeNonZeroTest(Expression operand, const Location& source) const
{
     auto& allocator = *this->GetContext().nodeAllocator;
     const auto* operandType = operand->Type();
     const bool wasConstexpr = operand->IsConstantExpression();

     TypeRequest boolRequest{.kind = TypeKind::Fundamental, .data = BooleanRequest{}};
     const auto* boolType = GetTypeContext().Get(boolRequest);

     if (IsBoolean(operandType)) return operand;
     if (const auto* integer = dynamic_cast<const IntegralNode*>(operand->Value().get()))
          return std::make_unique<PRValue>(
               boolType,
               std::unique_ptr<IntegralNode, IRDeleter>{new (allocator) IntegralNode(integer->Value() != 0, source)},
               wasConstexpr);

     auto zero = std::make_unique<PRValue>(operandType,
                                           operandType->CastTo<typeSystem::PointerType>() != nullptr
                                                ? NodePointer{new (allocator) high::NullptrNode(source)}
                                                : NodePointer{new (allocator) IntegralNode(0, source)},
                                           true);

     auto compare = std::unique_ptr<high::CompareNode, IRDeleter>{new (allocator) high::CompareNode(
          std::move(operand), std::move(zero), ComparisonPredicate::NotEqual, source)};

     return std::make_unique<PRValue>(boolType, std::move(compare), wasConstexpr);
}

std::optional<ecpps::ir::IR::CommonOperands> ecpps::ir::IR::UsualArithmeticConversions(Expression left,
                                                                                       Expression right) const
{
     const auto* leftIntegral = left->Type()->CastTo<typeSystem::IntegralType>();
     const auto* rightIntegral = right->Type()->CastTo<typeSystem::IntegralType>();

     if (leftIntegral == nullptr || rightIntegral == nullptr)
     {
          const auto selection = detail::SelectBuiltinArithmeticType(this->GetContext(), left, right);
          if (selection.has_value() && selection->ambiguous)
          {
               DiagnosticSink::Report(this->GetContext(),
                                      diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                                           "The built-in arithmetic operator has ambiguous user-defined "
                                           "conversions",
                                           left->Value()->Source()));
               return std::nullopt;
          }
          if (!selection.has_value() || selection->type == nullptr)
          {
               DiagnosticSink::Report(this->GetContext(),
                                      diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                                           "Cannot perform this binary operation on " + left->Type()->Name() + " and " +
                                                right->Type()->Name(),
                                           left->Value()->Source()));
               return std::nullopt;
          }
          left = ConvertTo(std::move(left), selection->type);
          right = ConvertTo(std::move(right), selection->type);
          if (left == nullptr || right == nullptr) return std::nullopt;
          return CommonOperands{.left = std::move(left), .right = std::move(right), .type = selection->type};
     }

     leftIntegral = typeSystem::PromoteInteger(leftIntegral);
     rightIntegral = typeSystem::PromoteInteger(rightIntegral);

     const auto* commonType = leftIntegral->CommonWith(rightIntegral)->CastTo<typeSystem::IntegralType>();
     if (commonType == nullptr)
     {
          DiagnosticSink::Report(this->GetContext(), diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                                                          "Cannot find a common integral type between " +
                                                               left->Type()->Name() + " and " + right->Type()->Name(),
                                                          left->Value()->Source()));
          return std::nullopt;
     }

     const auto convert = [&](Expression operand) -> Expression
     {
          if (operand->Type() == commonType) return operand;

          const auto innerSource = operand->Value()->Source();
          const auto wasConstexpr = operand->IsConstantExpression();
          return std::make_unique<PRValue>(commonType,
                                           std::unique_ptr<high::ConvertNode, IRDeleter>{
                                                new (*this->GetContext().nodeAllocator)
                                                     high::ConvertNode(std::move(operand), commonType, innerSource)},
                                           wasConstexpr);
     };

     return CommonOperands{.left = convert(std::move(left)), .right = convert(std::move(right)), .type = commonType};
}

Expression ecpps::ir::IR::ParseRelationalExpression(Expression left, const ast::Operator operator_, Expression right,
                                                    const Location& source) const
{
     const auto decayFunction = [this](Expression& expression)
     {
          const auto* functionType = expression->Type()->CastTo<typeSystem::FunctionType>();
          if (functionType == nullptr) return true;
          const auto* pointerType = PointerTo(functionType);
          expression = ConvertTo(std::move(expression), pointerType);
          return expression != nullptr;
     };
     if (!decayFunction(left) || !decayFunction(right)) return nullptr;

     bool isPointerConversion = operator_ == ast::Operator::EqualsSign || operator_ == ast::Operator::NotEqual;
     const auto* leftPointer = left->Type()->CastTo<typeSystem::PointerType>();
     const auto* rightPointer = right->Type()->CastTo<typeSystem::PointerType>();
     const auto* leftNullptrType = isPointerConversion ? left->Type()->CastTo<typeSystem::NullptrType>() : nullptr;
     const auto* rightNullptrType = isPointerConversion ? right->Type()->CastTo<typeSystem::NullptrType>() : nullptr;

     bool isSigned = false;
     if ((leftPointer != nullptr || leftNullptrType != nullptr) &&
         (rightPointer != nullptr || rightNullptrType != nullptr))
     {
          const auto* commonPointerType = leftPointer != nullptr ? left->Type() : right->Type();
          if (!commonPointerType->CompareTo(right->Type()).IsValid())
          {
               if (rightPointer == nullptr || !rightPointer->CompareTo(left->Type()).IsValid())
               {
                    DiagnosticSink::Report(this->GetContext(),
                                           diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                                                "Cannot compare pointers to incompatible types (" +
                                                     left->Type()->Name() + " and " + right->Type()->Name() + ")",
                                                source));
                    return nullptr;
               }
               commonPointerType = rightPointer;
          }

          left = ConvertTo(std::move(left), commonPointerType);
          right = ConvertTo(std::move(right), commonPointerType);
          if (left == nullptr || right == nullptr) return nullptr;
     }
     else
     {
          auto operands = UsualArithmeticConversions(std::move(left), std::move(right));
          if (!operands) return nullptr;

          isSigned = operands->type->Sign() == typeSystem::Signedness::Signed;
          left = std::move(operands->left);
          right = std::move(operands->right);
     }

     TypeRequest boolRequest{.kind = TypeKind::Fundamental, .data = BooleanRequest{}};
     const auto* boolType = GetTypeContext().Get(boolRequest);

     return std::make_unique<PRValue>(
          boolType,
          std::unique_ptr<high::CompareNode, IRDeleter>{new (*this->GetContext().nodeAllocator) high::CompareNode(
               std::move(left), std::move(right), SelectPredicate(operator_, isSigned), source)},
          false);
}

ecpps::ir::IR::TypeNameLookup ecpps::ir::IR::LookupTypeName(const std::string& name) const
{
     for (const auto& context : this->GetContext().contextSequence | std::views::reverse)
     {
          const auto& scope = context->GetScope();
          if (DeclaresNonType(scope, name)) return {.kind = TypeNameLookup::Kind::NonType};
          const auto aliases = scope.Lookup<ScopeNameKind::TypeAlias>(name);
          if (!aliases.empty()) return {.kind = TypeNameLookup::Kind::Alias, .alias = aliases.front()};
          const auto classes = scope.Lookup<ScopeNameKind::Class>(name);
          if (!classes.empty()) return {.kind = TypeNameLookup::Kind::Class, .classId = classes.front()};
     }
     return {};
}

std::optional<ecpps::typeSystem::ClassId> ecpps::ir::IR::LookupClassForElaboration(const std::string& name,
                                                                                   const Location& source)
{
     for (const auto& context : this->GetContext().contextSequence | std::views::reverse)
     {
          const auto& scope = context->GetScope();
          const auto classes = scope.Lookup<ScopeNameKind::Class>(name);
          if (!classes.empty()) return classes.front();
          if (!scope.Lookup<ScopeNameKind::TypeAlias>(name).empty())
          {
               DiagnosticSink::Report(
                    this->GetContext(),
                    diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                         std::format("'{}' names a typedef, not a class; it cannot be used in an elaborated "
                                     "type specifier",
                                     name),
                         source));
               return typeSystem::InvalidClassId;
          }
     }
     return std::nullopt;
}

ecpps::ir::Scope& ecpps::ir::IR::NearestNamespaceOrBlockScope(void) const
{
     for (const auto& context : this->GetContext().contextSequence | std::views::reverse)
          if (dynamic_cast<const ClassContext*>(context.get()) == nullptr) return context->GetScope();
     throw TracedException("No enclosing namespace scope");
}

std::vector<ecpps::typeSystem::ScopeSegment> ecpps::ir::IR::EnclosingPathUpTo(const Scope& target) const
{
     std::vector<typeSystem::ScopeSegment> path{};
     for (const auto& context : this->GetContext().contextSequence)
     {
          const auto& scope = context->GetScope();
          if (const auto* ns = dynamic_cast<const NamespaceScope*>(&scope);
              ns != nullptr && (ns->Name().has_value() || ns->parentScope != nullptr))
          {
               path.push_back(
                    {.kind = typeSystem::ScopeKind::Namespace, .name = ns->Name().value_or("<anonymous namespace>")});
          }
          else if (const auto* cs = dynamic_cast<const ClassScope*>(&scope))
          {
               path.push_back({
                    .kind = typeSystem::ScopeKind::Class,
                    .name = cs->name.empty() ? std::format("<unnamed class {}>", std::to_underlying(cs->id)) : cs->name,
               });
          }
          else if (const auto* fn = dynamic_cast<const FunctionScope*>(&scope))
          {
               std::string functionKey = fn->Name().value_or("<anonymous function>") + "(";
               for (const auto& parameter : fn->parameters)
                    functionKey += (parameter.type == nullptr ? "<unknown>" : parameter.type->RawName()) + ";";
               if (fn->isVariadic) functionKey += "...";
               functionKey += ')';
               if (fn->memberFunctionInfo.isConst) functionKey += " const";
               if (fn->memberFunctionInfo.isVolatile) functionKey += " volatile";
               switch (fn->memberFunctionInfo.refQualifier)
               {
               case abi::MemberRefQualifier::None: break;
               case abi::MemberRefQualifier::LValue: functionKey += " &"; break;
               case abi::MemberRefQualifier::RValue: functionKey += " &&"; break;
               }
               path.push_back({.kind = typeSystem::ScopeKind::Function, .name = std::move(functionKey)});
          }
          if (&scope == &target) break;
     }
     return path;
}

bool ecpps::ir::IR::RequireComplete(const typeSystem::NonowningTypePointer type, const Location& source,
                                    const std::string_view what) const
{
     if (type == nullptr || type->IsComplete()) return true;
     if (const auto* classType = type->CastTo<typeSystem::ClassType>())
     {
          this->GetContext().CompleteTemplateClass(classType->Info().id);
          if (type->IsComplete()) return true;
     }
     DiagnosticSink::Report(this->GetContext(),
                            diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                                 std::format("Invalid use of incomplete type '{}' in {}", type->Name(), what), source));
     return false;
}

std::optional<bool> ecpps::ir::IR::EvaluateNoexceptSpecifier(const ast::NoexceptSpecifier& specifier)
{
     if (!specifier.isPresent) return false;
     if (specifier.condition == nullptr) return true;

     auto expression = ParseExpression(specifier.condition);
     if (expression == nullptr) return std::nullopt;
     const auto* booleanType =
          GetTypeContext().Get(TypeRequest{.kind = TypeKind::Fundamental, .data = BooleanRequest{}});
     expression = ConvertTo(std::move(expression), booleanType);
     if (expression == nullptr) return std::nullopt;

     auto constant = expression->Value()->TryConstantEvaluate(EvaluationContext{.currentDepth = 0});
     if (!constant.has_value() || !std::holds_alternative<std::uint64_t>(constant->variant))
     {
          auto& diagnosticsList = DiagnosticSink::List(this->GetContext());
          diagnosticsList.push_back(std::make_unique<diagnostics::TypeError>(
               "The condition of a noexcept specification must be a constant expression convertible to bool",
               specifier.condition->Source()));
          if (!constant.has_value())
          {
               auto& nested = constant.error();
               while (!nested.empty())
               {
                    diagnosticsList.push_back(std::move(nested.top()));
                    nested.pop();
               }
          }
          return std::nullopt;
     }
     return std::get<std::uint64_t>(constant->variant) != 0;
}

std::optional<std::uint64_t> ecpps::ir::IR::EvaluateArrayBound(const ast::NodePointer& bound, const std::string& name)
{
     auto& list = DiagnosticSink::List(this->GetContext());

     const auto expression = ParseExpression(bound);
     if (expression == nullptr) return std::nullopt;

     auto constant = expression->Value()->TryConstantEvaluate(EvaluationContext{.currentDepth = 0});
     if (!constant.has_value())
     {
          list.push_back(std::make_unique<diagnostics::TypeError>(
               std::format("The bound of array '{}' must be a constant expression", name), bound->Source()));
          auto& nested = constant.error();
          while (!nested.empty())
          {
               list.push_back(std::move(nested.top()));
               nested.pop();
          }
          return std::nullopt;
     }
     if (!std::holds_alternative<std::uint64_t>(constant->variant))
     {
          list.push_back(std::make_unique<diagnostics::TypeError>(
               std::format("The bound of array '{}' must be an integer", name), bound->Source()));
          return std::nullopt;
     }
     const auto length = std::get<std::uint64_t>(constant->variant);
     if (length == 0)
     {
          list.push_back(std::make_unique<diagnostics::TypeError>(
               std::format("The bound of array '{}' must be greater than zero", name), bound->Source()));
          return std::nullopt;
     }
     return length;
}

ecpps::ir::IR::DeclaratorTypeResult ecpps::ir::IR::ResolveDeclaratorType(
     const ast::Declarator& declarator, typeSystem::NonowningTypePointer base, const std::string& name,
     const bool allowUnboundedOutermost, const std::optional<std::size_t> ignoredFunctionSuffix,
     const typeSystem::LanguageLinkage languageLinkage)
{
     const DeclaratorTypeResult failure{.type = nullptr, .unboundedArray = false, .failed = true};
     auto& list = DiagnosticSink::List(this->GetContext());
     const auto* idNode = DeclaratorIdentifier(declarator);
     const Location idSource = idNode != nullptr ? idNode->Source() : Location{0, 0, 0};
     const auto* current = base;

     for (const auto& op : declarator.ptrOperators)
     {
          if (op.kind == ast::PtrOperator::Kind::Pointer)
          {
               TypeRequest request{};
               request.kind = TypeKind::Compound;
               request.qualifiers = QualifiersFrom(op.isConst, op.isVolatile);
               request.data = PointerRequest{.elementType = current};
               current = GetTypeContext().Get(request);
          }
          else if (op.kind == ast::PtrOperator::Kind::LValueReference ||
                   op.kind == ast::PtrOperator::Kind::RValueReference)
          {
               auto referenceKind = op.kind == ast::PtrOperator::Kind::LValueReference
                                         ? typeSystem::ReferenceType::Kind::LValue
                                         : typeSystem::ReferenceType::Kind::RValue;
               if (const auto* existingReference = current->CastTo<typeSystem::ReferenceType>())
               {
                    referenceKind = existingReference->GetKind() == typeSystem::ReferenceType::Kind::LValue ||
                                              referenceKind == typeSystem::ReferenceType::Kind::LValue
                                         ? typeSystem::ReferenceType::Kind::LValue
                                         : typeSystem::ReferenceType::Kind::RValue;
                    current = existingReference->BaseType();
               }

               TypeRequest request{};
               request.kind = TypeKind::Compound;
               request.data = ReferenceRequest{.elementType = current, .kind = referenceKind};
               current = GetTypeContext().Get(request);
          }
          else
          {
               throw TracedException("TODO: pointers to members are not implemented yet");
          }
     }

     bool unbounded = false;
     for (std::size_t index = declarator.suffixes.size(); index-- > 0;)
     {
          if (ignoredFunctionSuffix.has_value() && *ignoredFunctionSuffix == index) continue;
          if (const auto* function = std::get_if<ast::ParametersAndQualifiers>(&declarator.suffixes[index]))
          {
               if (current->CastTo<typeSystem::ArrayType>() != nullptr ||
                   current->CastTo<typeSystem::FunctionType>() != nullptr)
               {
                    list.push_back(std::make_unique<diagnostics::TypeError>(
                         std::format("Declaration of '{}' has an invalid function return type", name),
                         function->location));
                    return failure;
               }
               const auto isNoexcept = EvaluateNoexceptSpecifier(function->noexceptSpecifier);
               if (!isNoexcept.has_value()) return failure;
               const auto parameters =
                    ParseFunctionParameters(function->parameters, languageLinkage, function->isVariadic);
               if (!parameters.has_value()) return failure;

               FunctionRequest request{};
               request.returnType = current;
               request.isVariadic = function->isVariadic;
               request.isNoexcept = *isNoexcept;
               request.languageLinkage = languageLinkage;
               request.isConst = function->isConst;
               request.isVolatile = function->isVolatile;
               switch (function->refQualifier)
               {
               case ast::RefQualifier::None: request.refQualifier = typeSystem::FunctionRefQualifier::None; break;
               case ast::RefQualifier::LValue: request.refQualifier = typeSystem::FunctionRefQualifier::LValue; break;
               case ast::RefQualifier::RValue: request.refQualifier = typeSystem::FunctionRefQualifier::RValue; break;
               }
               request.parameterTypes.reserve(parameters->size());
               for (const auto& parameter : *parameters)
               {
                    if (parameter.type == nullptr) return failure;
                    const auto* parameterType = parameter.type;
                    if (const auto* qualified = parameterType->CastTo<typeSystem::QualifiedType>();
                        qualified != nullptr && qualified->qualifiers() != typeSystem::Qualifiers::None)
                    {
                         auto unqualified = ResolvedTypeToRequest(parameterType, false, false);
                         unqualified.qualifiers = typeSystem::Qualifiers::None;
                         parameterType = GetTypeContext().Get(unqualified);
                    }
                    request.parameterTypes.push_back(parameterType);
               }
               TypeRequest typeRequest{};
               typeRequest.kind = TypeKind::Compound;
               typeRequest.data = std::move(request);
               current = GetTypeContext().Get(typeRequest);
               continue;
          }
          const auto* array = std::get_if<ast::ArrayBound>(&declarator.suffixes[index]);
          runtime_assert(array != nullptr, "Declarator suffix must be an array or function");

          if (array->size == nullptr)
          {
               if (current->CastTo<typeSystem::ReferenceType>() != nullptr)
               {
                    list.push_back(std::make_unique<diagnostics::TypeError>(
                         std::format("Declaration of '{}' introduces an array of references, which is not allowed",
                                     name),
                         idSource));
                    return failure;
               }
               if (index != 0) // only the outermost array (applied last) may omit its bound
               {
                    list.push_back(std::make_unique<diagnostics::TypeError>(
                         std::format("Declaration of '{}' introduces an array of unbounded arrays which is not "
                                     "allowed, only the outermost array might be unbounded",
                                     name),
                         idSource));
                    return failure;
               }
               if (!RequireComplete(current, idSource, "an array element type")) return failure;
               unbounded = true;
               continue;
          }

          const auto length = EvaluateArrayBound(array->size, name);
          if (!length.has_value()) return failure;
          if (current->CastTo<typeSystem::ReferenceType>() != nullptr)
          {
               list.push_back(std::make_unique<diagnostics::TypeError>(
                    std::format("Declaration of '{}' introduces an array of references, which is not allowed", name),
                    array->size->Source()));
               return failure;
          }
          if (!RequireComplete(current, array->size->Source(), "an array element type")) return failure;

          TypeRequest request{};
          request.kind = TypeKind::Compound;
          request.data = BoundedArrayRequest{.elementType = current, .size = static_cast<std::size_t>(*length)};
          current = GetTypeContext().Get(request);
     }

     const auto rejectUnbounded = [&]
     {
          list.push_back(std::make_unique<diagnostics::TypeError>(
               std::format("The declaration of '{}' requires an array bound", name), idSource));
          return failure;
     };

     if (declarator.nested != nullptr)
     {
          if (unbounded && LastDerivation(*declarator.nested) != Derivation::None)
               throw TracedException("TODO: pointers to arrays of unknown bound are not implemented yet");
          auto inner = ResolveDeclaratorType(*declarator.nested, current, name, allowUnboundedOutermost, std::nullopt,
                                             languageLinkage);
          if (!inner.failed && HasMisplacedFunctionQualifiers(inner.type, true))
          {
               list.push_back(std::make_unique<diagnostics::TypeError>(
                    "A cv- or ref-qualified function type cannot be nested in this declarator", idSource));
               return failure;
          }
          if (unbounded && !inner.failed)
          {
               if (!allowUnboundedOutermost) return rejectUnbounded();
               inner.unboundedArray = true;
          }
          return inner;
     }

     if (unbounded && !allowUnboundedOutermost) return rejectUnbounded();
     if (HasMisplacedFunctionQualifiers(current, true))
     {
          list.push_back(std::make_unique<diagnostics::TypeError>(
               "A cv- or ref-qualified function type cannot be nested in this declarator", idSource));
          return failure;
     }
     return {.type = current, .unboundedArray = unbounded, .failed = false};
}

bool ecpps::ir::IR::RejectClassByValue(const typeSystem::NonowningTypePointer type, const Location& source,
                                       const std::string_view what) const
{
     if (!typeSystem::IsClass(type)) return false;
     DiagnosticSink::Report(
          this->GetContext(),
          diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
               std::format("Class type '{}' is not supported as {} yet", type->Name(), what), source));
     return true;
}
