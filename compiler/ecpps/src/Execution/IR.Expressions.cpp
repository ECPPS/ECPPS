#include "IR.h"
#include <RuntimeAssert.h>
#include <TypeSystem/TypeBase.h>
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <format>
#include <functional>
#include <iterator>
#include <limits>
#include <memory>
#include <optional>
#include <ranges>
#include <span>
#include <stdexcept>
#include <string>
#include <tuple>
#include <type_traits>
#include <unordered_set>
#include <utility>
#include <variant>
#include <vector>
#include "../Machine/Mangling.h"
#include "../Parsing/ASTs/General.h"
#include "../Parsing/ASTs/Type.h"
#include "../TypeSystem/ArithmeticTypes.h"
#include "../TypeSystem/ClassType.h"
#include "../TypeSystem/CompoundTypes.h"
#include "ClassInheritance.h"
#include "Constexpr.h"
#include "Context.h"
#include "Execution/Diagnostics.h"
#include "Expressions.h"
#include "HighLevel.h"
#include "NodeBase.h"
#include "Operations.h"
#include "OverloadDiagnostics.h"
#include "Parsing/AST.h"
#include "Procedural.h"
#include "Shared/BumpAllocator.h"
#include "Shared/Diagnostics.h"
#include "Shared/Error.h"
#include "Shared/RangeCompat.h"
#include "TypeSystem/ClassInfo.h"

#include "IR.Internal.h"

using IRNodePointer = ecpps::ir::NodePointer;
using ASTNodePointer = ecpps::ast::NodePointer;
using ecpps::Expression;

using ecpps::ir::detail::AnalyseCandidateFailure;
using ecpps::ir::detail::CollectExactMatches;
using ecpps::ir::detail::CollectSimilarIdentifierNames;
using ecpps::ir::detail::CompareByPriority;
using ecpps::ir::detail::ConvertConstant;
using ecpps::ir::detail::FormatFunctionSignature;
using ecpps::ir::detail::IsIndirectLValue;
using ecpps::ir::detail::LevenshteinDistance;
using OverloadCandidateDiagnostic = ecpps::ir::overloadDiagnostics::Candidate;
using OverloadCandidateDetail = ecpps::ir::overloadDiagnostics::CandidateDetail;
using OverloadSimilarName = ecpps::ir::overloadDiagnostics::SimilarName;
using ecpps::ir::overloadDiagnostics::SimilarNamesKind;

namespace
{
     struct InheritedMemberLookup
     {
          const ecpps::typeSystem::ClassInfo* owner{};
          const ecpps::ir::ClassScope* scope{};
          std::size_t offset{};
          ecpps::typeSystem::Access inheritedAccess{ecpps::typeSystem::Access::Public};
     };

     struct InheritedFunctionReceiver
     {
          const ecpps::ir::FunctionScope* function{};
          ecpps::typeSystem::ClassId baseId{ecpps::typeSystem::InvalidClassId};
          std::size_t offset{};
          ecpps::typeSystem::Access effectiveAccess{ecpps::typeSystem::Access::Public};
     };
} // namespace

static std::string_view FunctionTemplateName(const ecpps::ast::TemplateNode& node)
{
     const ecpps::ast::Node* name = nullptr;
     if (const auto* definition = dynamic_cast<const ecpps::ast::FunctionDefinitionNode*>(node.Declaration().get()))
          name = definition->Signature().name.get();
     else if (const auto* declaration =
                   dynamic_cast<const ecpps::ast::FunctionDeclarationNode*>(node.Declaration().get()))
          name = declaration->Signature().name.get();
     else if (const auto* member = dynamic_cast<const ecpps::ast::MemberDeclarationNode*>(node.Declaration().get());
              member != nullptr && member->Declarators().size() == 1)
          name = ecpps::ir::detail::DeclaratorIdentifier(member->Declarators().front());

     const auto* identifier = dynamic_cast<const ecpps::ast::IdentifierNode*>(name);
     return identifier != nullptr ? identifier->Value().View() : std::string_view{};
}

static const std::vector<ecpps::ast::FunctionParameter>* FunctionTemplateParameters(
     const ecpps::ast::TemplateNode& node)
{
     if (const auto* definition = dynamic_cast<const ecpps::ast::FunctionDefinitionNode*>(node.Declaration().get()))
          return &definition->Signature().parameters.parameters;
     if (const auto* declaration = dynamic_cast<const ecpps::ast::FunctionDeclarationNode*>(node.Declaration().get()))
          return &declaration->Signature().parameters.parameters;
     const auto* member = dynamic_cast<const ecpps::ast::MemberDeclarationNode*>(node.Declaration().get());
     if (member == nullptr || member->Declarators().size() != 1) return nullptr;
     for (const ecpps::ast::Declarator* declarator = &member->Declarators().front(); declarator != nullptr;
          declarator = declarator->nested.get())
          for (const auto& suffix : declarator->suffixes)
               if (const auto* function = std::get_if<ecpps::ast::ParametersAndQualifiers>(&suffix))
                    return &function->parameters;
     return nullptr;
}

struct StringHash : std::hash<std::string_view>
{
     using is_transparent = void;
};
struct StringEqual : std::equal_to<>
{
     using is_transparent = void;
};

struct TemplateParameterNames
{
     std::unordered_set<std::string, StringHash, StringEqual> types{};
     std::unordered_set<std::string, StringHash, StringEqual> values{};
};

static TemplateParameterNames FunctionTemplateParameterNames(const ecpps::ast::TemplateNode& node)
{
     TemplateParameterNames names{};
     for (const auto& parameter : node.Head().parameters)
          std::visit(
               [&names](const auto& value)
               {
                    if (value.name == nullptr) return;
                    const auto name = value.name->ToString(0);
                    if constexpr (std::is_same_v<std::decay_t<decltype(value)>, ecpps::ast::TemplateTypeParameter>)
                         names.types.insert(name);
                    else
                         names.values.insert(name);
               },
               parameter);
     return names;
}

static std::pair<bool, bool> TypeQualifiers(const ecpps::ast::Node& node)
{
     if (const auto* basic = dynamic_cast<const ecpps::ast::BasicType*>(&node))
          return {basic->IsConst(), basic->IsVolatile()};
     if (const auto* classType = dynamic_cast<const ecpps::ast::ClassType*>(&node))
          return {classType->IsConst(), classType->IsVolatile()};
     if (const auto* pointer = dynamic_cast<const ecpps::ast::PointerType*>(&node))
          return {pointer->IsConst(), pointer->IsVolatile()};
     if (const auto* templateId = dynamic_cast<const ecpps::ast::SimpleTemplateIdNode*>(&node))
          return {templateId->isConst, templateId->isVolatile};
     return {false, false};
}

static bool IsTemplateTypeArgument(const ecpps::ast::Node& argument)
{
     using namespace ecpps::ast;
     return dynamic_cast<const BasicType*>(&argument) != nullptr ||
            dynamic_cast<const ClassType*>(&argument) != nullptr ||
            dynamic_cast<const PointerType*>(&argument) != nullptr ||
            dynamic_cast<const ReferenceType*>(&argument) != nullptr ||
            dynamic_cast<const QualifiedType*>(&argument) != nullptr ||
            dynamic_cast<const SimpleTemplateIdNode*>(&argument) != nullptr;
}

static bool DeducePartialOrderingType(const ecpps::ast::Node& pattern, const ecpps::ast::Node& argument,
                                      const TemplateParameterNames& parameters, const bool topLevel = false)
{
     const auto [patternConst, patternVolatile] = TypeQualifiers(pattern);
     const auto [argumentConst, argumentVolatile] = TypeQualifiers(argument);
     const bool requiresConst = !topLevel && patternConst;
     const bool requiresVolatile = !topLevel && patternVolatile;
     if ((requiresConst && !argumentConst) || (requiresVolatile && !argumentVolatile)) return false;

     if (const auto* basic = dynamic_cast<const ecpps::ast::BasicType*>(&pattern))
     {
          if (parameters.types.contains(std::string{basic->Value().View()})) return true;
          const auto* actual = dynamic_cast<const ecpps::ast::BasicType*>(&argument);
          return actual != nullptr && basic->Value() == actual->Value() &&
                 (topLevel || std::pair{patternConst, patternVolatile} == std::pair{argumentConst, argumentVolatile});
     }
     if (const auto* classType = dynamic_cast<const ecpps::ast::ClassType*>(&pattern))
     {
          if (parameters.types.contains(std::string{classType->Value().View()})) return true;
          const auto* actual = dynamic_cast<const ecpps::ast::ClassType*>(&argument);
          return actual != nullptr && classType->Value() == actual->Value() &&
                 (topLevel || std::pair{patternConst, patternVolatile} == std::pair{argumentConst, argumentVolatile});
     }
     if (const auto* pointer = dynamic_cast<const ecpps::ast::PointerType*>(&pattern))
     {
          const auto* actual = dynamic_cast<const ecpps::ast::PointerType*>(&argument);
          return actual != nullptr &&
                 (topLevel || std::pair{patternConst, patternVolatile} == std::pair{argumentConst, argumentVolatile}) &&
                 DeducePartialOrderingType(*pointer->BaseType(), *actual->BaseType(), parameters);
     }
     if (const auto* reference = dynamic_cast<const ecpps::ast::ReferenceType*>(&pattern))
     {
          const auto* actual = dynamic_cast<const ecpps::ast::ReferenceType*>(&argument);
          return actual != nullptr && reference->GetKind() == actual->GetKind() &&
                 DeducePartialOrderingType(*reference->BaseType(), *actual->BaseType(), parameters);
     }
     if (const auto* templateId = dynamic_cast<const ecpps::ast::SimpleTemplateIdNode*>(&pattern))
     {
          const auto* actual = dynamic_cast<const ecpps::ast::SimpleTemplateIdNode*>(&argument);
          if (actual == nullptr || templateId->Value() != actual->Value() ||
              templateId->Arguments().size() != actual->Arguments().size() ||
              (!topLevel && std::pair{patternConst, patternVolatile} != std::pair{argumentConst, argumentVolatile}))
               return false;

          return std::ranges::all_of(
               std::views::zip(templateId->Arguments(), actual->Arguments()),
               [&parameters](const auto& node)
               {
                    const auto& [patternArgument, actualArgument] = node;
                    if (patternArgument == nullptr || actualArgument == nullptr) return false;
                    if (const auto* identifier = dynamic_cast<const ecpps::ast::IdentifierNode*>(patternArgument.get());
                        identifier != nullptr && parameters.values.contains(identifier->Value().View()))
                         return true;
                    if (IsTemplateTypeArgument(*patternArgument))
                         return DeducePartialOrderingType(*patternArgument, *actualArgument, parameters);
                    return patternArgument->ToString(0) != actualArgument->ToString(0);
               });
     }
     if (dynamic_cast<const ecpps::ast::QualifiedType*>(&pattern) != nullptr)
          return pattern.ToString(0) == argument.ToString(0);
     return pattern.ToString(0) == argument.ToString(0);
}

bool ecpps::ir::detail::FunctionTemplateAccepts(const ecpps::ast::TemplateNode& patternTemplate,
                                                const ecpps::ast::TemplateNode& argumentTemplate)
{
     const auto* patternParameters = FunctionTemplateParameters(patternTemplate);
     const auto* argumentParameters = FunctionTemplateParameters(argumentTemplate);
     if (patternParameters == nullptr || argumentParameters == nullptr ||
         patternParameters->size() != argumentParameters->size())
          return false;
     if (std::ranges::any_of(*patternParameters, &ecpps::ast::FunctionParameter::isParameterPack) ||
         std::ranges::any_of(*argumentParameters, &ecpps::ast::FunctionParameter::isParameterPack))
          return false;

     const auto names = FunctionTemplateParameterNames(patternTemplate);
     return std::ranges::all_of(std::views::iota(0uz, patternParameters->size()),
                                [&](const auto index)
                                {
                                     const auto& pattern = (*patternParameters)[index].type;
                                     const auto& argument = (*argumentParameters)[index].type;
                                     return pattern != nullptr && argument != nullptr &&
                                            DeducePartialOrderingType(*pattern, *argument, names, true);
                                });
}

static bool IsMoreSpecialisedFunctionTemplate(const std::shared_ptr<ecpps::ir::FunctionScope>& left,
                                              const std::shared_ptr<ecpps::ir::FunctionScope>& right)
{
     if (left == nullptr || right == nullptr || left->templateId == ecpps::typeSystem::InvalidTemplateId ||
         right->templateId == ecpps::typeSystem::InvalidTemplateId || left->templateId == right->templateId)
          return false;
     const auto& leftInfo = ecpps::ir::GetTypeContext().Template(left->templateId);
     const auto& rightInfo = ecpps::ir::GetTypeContext().Template(right->templateId);
     if (leftInfo.syntax == nullptr || rightInfo.syntax == nullptr) return false;
     const bool leftAcceptsRight = ecpps::ir::detail::FunctionTemplateAccepts(*leftInfo.syntax, *rightInfo.syntax);
     const bool rightAcceptsLeft = ecpps::ir::detail::FunctionTemplateAccepts(*rightInfo.syntax, *leftInfo.syntax);
     return rightAcceptsLeft && !leftAcceptsRight;
}

static bool IsBetterFunctionCandidate(const CompareByPriority::Candidate& left,
                                      const CompareByPriority::Candidate& right)
{
     if (left.argumentCosts.size() != right.argumentCosts.size()) return left.argumentScore > right.argumentScore;

     const auto argumentIndices = std::views::iota(0uz, left.argumentCosts.size());
     if (std::ranges::any_of(argumentIndices,
                             [&](const auto index)
                             {
                                  return left.argumentCosts[index] > right.argumentCosts[index];
                             }))
          return false;
     if (std::ranges::any_of(argumentIndices,
                             [&](const auto index)
                             {
                                  return left.argumentCosts[index] < right.argumentCosts[index];
                             }))
          return true;
     if (left.objectQualificationPenalty != right.objectQualificationPenalty)
          return left.objectQualificationPenalty < right.objectQualificationPenalty;

     const bool leftIsTemplate = left.function->templateId != ecpps::typeSystem::InvalidTemplateId;
     const bool rightIsTemplate = right.function->templateId != ecpps::typeSystem::InvalidTemplateId;
     if (leftIsTemplate != rightIsTemplate) return !leftIsTemplate;
     return leftIsTemplate && IsMoreSpecialisedFunctionTemplate(left.function, right.function);
}

static const CompareByPriority::Candidate* SelectBestFunctionCandidate(
     const std::vector<CompareByPriority::Candidate>& candidates)
{
     if (candidates.empty()) return nullptr;

     const CompareByPriority::Candidate* best = &candidates.front();
     for (const auto& candidate : candidates | std::views::drop(1))
          if (IsBetterFunctionCandidate(candidate, *best)) best = &candidate;

     return std::ranges::all_of(candidates,
                                [&](const auto& candidate)
                                {
                                     return best == &candidate || best->function == candidate.function ||
                                            IsBetterFunctionCandidate(*best, candidate);
                                })
                 ? best
                 : nullptr;
}

template <std::ranges::input_range Range, typename Ranker> auto SelectUniqueBest(const Range& candidates, Ranker ranker)
{
     using Candidate = std::ranges::range_value_t<Range>;
     using Projection = std::invoke_result_t<Ranker&, std::ranges::range_reference_t<const Range>>;
     using Rank = Projection::value_type;
     std::optional<std::pair<Candidate, Rank>> best{};
     bool ambiguous = false;
     for (const auto& candidate : candidates)
     {
          const auto rank = ranker(candidate);
          if (!rank.has_value()) continue;
          if (!best.has_value() || *rank > best->second)
          {
               best.emplace(candidate, *rank);
               ambiguous = false;
          }
          else if (*rank == best->second)
          {
               ambiguous = true;
          }
     }
     return std::pair{std::move(best), ambiguous};
}

using ExplicitConstDeclaration = std::pair<std::string, ecpps::Location>;

static std::optional<ExplicitConstDeclaration> ExplicitConstLocalDeclaration(const Expression& expression,
                                                                             const ecpps::ir::Context& context)
{
     if (expression == nullptr) return std::nullopt;
     const auto* reference = dynamic_cast<const ecpps::ir::ReferenceNode*>(expression->Value().get());
     if (reference == nullptr) return std::nullopt;

     for (const auto& nestedContext : context.contextSequence | std::views::reverse)
          if (const auto* function = dynamic_cast<const ecpps::ir::FunctionScope*>(&nestedContext->GetScope()))
               for (const auto& local : function->Locals() | std::views::reverse)
                    if (const auto* variable = std::get_if<ecpps::ir::Variable>(&local.local);
                        variable != nullptr && variable->Name() == reference->Address() && variable->isExplicitlyConst)
                         return ExplicitConstDeclaration{variable->Name().value_or("<anonymous>"),
                                                         variable->declarationSource};
     return std::nullopt;
}

static bool SameLocation(const ecpps::Location& left, const ecpps::Location& right)
{
     return left.line == right.line && left.position == right.position && left.endPosition == right.endPosition;
}

static bool IsExplicitConstLocalReference(const Expression& expression,
                                          const std::optional<ExplicitConstDeclaration>& editedDeclaration,
                                          const ecpps::ir::Context& context)
{
     const auto argumentDeclaration = ExplicitConstLocalDeclaration(expression, context);
     return editedDeclaration.has_value() && argumentDeclaration.has_value() &&
            editedDeclaration->first == argumentDeclaration->first &&
            SameLocation(editedDeclaration->second, argumentDeclaration->second);
}

static Expression MakeExpressionProbe(const ecpps::typeSystem::NonowningTypePointer type, const bool isLValue,
                                      const bool isXValue, const bool isConstantExpression,
                                      const ecpps::Location& source, ecpps::BumpAllocator& allocator)
{
     auto value = ecpps::ir::NodePointer{new (allocator) ecpps::ir::ReferenceNode("__overload_probe", source)};
     if (isLValue) return std::make_unique<ecpps::LValue>(type, std::move(value), isConstantExpression);
     if (isXValue) return std::make_unique<ecpps::XValue>(type, std::move(value), isConstantExpression);
     return std::make_unique<ecpps::PRValue>(type, std::move(value), isConstantExpression);
}

static Expression MakeExpressionProbe(const Expression& expression, const ecpps::typeSystem::NonowningTypePointer type,
                                      ecpps::BumpAllocator& allocator)
{
     if (expression == nullptr) return nullptr;
     return MakeExpressionProbe(type, expression->IsLValue(), expression->IsXValue(),
                                expression->IsConstantExpression(), expression->Value()->Source(), allocator);
}

static ecpps::typeSystem::NonowningTypePointer RemoveConstFromClassType(const ecpps::typeSystem::ClassType* classType,
                                                                        ecpps::ir::TypeContext& typeContext)
{
     if (classType == nullptr) return nullptr;
     const auto qualifiers =
          classType->IsVolatile() ? ecpps::typeSystem::Qualifiers::Volatile : ecpps::typeSystem::Qualifiers::None;
     return typeContext.Get(ecpps::ir::TypeRequest{
          .kind = ecpps::ir::TypeKind::Compound,
          .qualifiers = qualifiers,
          .data = ecpps::ir::ClassRequest{.id = classType->Info().id},
     });
}

static bool CanModelSuggestionArguments(const std::vector<ecpps::ir::FunctionScope::Parameter>& parameters,
                                        const std::vector<Expression>& arguments)
{
     return std::ranges::equal(
          parameters, arguments,
          [](const auto& parameter, const auto& argument)
          {
               if (parameter.type == nullptr || argument == nullptr) return false;
               const auto* reference = parameter.type->template CastTo<ecpps::typeSystem::ReferenceType>();
               const auto* target = reference != nullptr ? reference->BaseType() : parameter.type;
               const auto* targetClass = target->template CastTo<ecpps::typeSystem::ClassType>();
               const auto* argumentClass = argument->Type()->template CastTo<ecpps::typeSystem::ClassType>();
               return targetClass == nullptr && argumentClass == nullptr
                           ? true
                           : reference != nullptr && targetClass != nullptr && argumentClass != nullptr &&
                                  targetClass->Info().id == argumentClass->Info().id;
          });
}

static std::optional<std::vector<Expression>> MakeSuggestionArgumentProbes(
     const std::vector<ecpps::ir::FunctionScope::Parameter>& parameters, const std::vector<Expression>& arguments,
     const std::optional<ExplicitConstDeclaration>& editedDeclaration, const ecpps::ir::Context& context,
     ecpps::ir::TypeContext& typeContext)
{
     if (!CanModelSuggestionArguments(parameters, arguments)) return std::nullopt;
     std::vector<Expression> probes{};
     probes.reserve(arguments.size());
     for (const auto& argument : arguments)
     {
          const auto* argumentType = argument->Type();
          if (IsExplicitConstLocalReference(argument, editedDeclaration, context))
          {
               const auto* classType = argumentType->CastTo<ecpps::typeSystem::ClassType>();
               argumentType = RemoveConstFromClassType(classType, typeContext);
          }
          probes.push_back(MakeExpressionProbe(argument, argumentType, *context.nodeAllocator));
     }
     return probes;
}

Expression ecpps::ir::IR::ParseAdditiveExpression(Expression left, ast::Operator operator_, Expression right,
                                                  const Location& source) const
{
     runtime_assert(operator_ == ast::Operator::Plus || operator_ == ast::Operator::Minus, "Invalid additive operator");

     const auto* leftIntegral = left->Type()->CastTo<typeSystem::IntegralType>();
     const auto* rightIntegral = right->Type()->CastTo<typeSystem::IntegralType>();

     const auto* leftPointer = left->Type()->CastTo<typeSystem::PointerType>();
     const auto* rightPointer = right->Type()->CastTo<typeSystem::PointerType>();

     if ((leftPointer != nullptr && rightIntegral != nullptr) || (leftIntegral != nullptr && rightPointer != nullptr))
     {
          const bool isPlus = operator_ == ast::Operator::Plus;
          if (leftIntegral != nullptr)
          {
               if (!isPlus)
               {
                    DiagnosticSink::Report(
                         this->GetContext(),
                         diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                              std::format("Cannot subtract a pointer of type `{}` from an integer of type `{}`",
                                          rightPointer->RawName(), leftIntegral->RawName()),
                              source));
                    return nullptr;
               }

               std::swap(left, right);
               std::swap(leftIntegral, rightIntegral);
               std::swap(leftPointer, rightPointer);
          }

          const auto* pointee = leftPointer->BaseType();
          if (const auto* classType = pointee->CastTo<typeSystem::ClassType>(); classType && !classType->IsComplete())
               this->GetContext().CompleteTemplateClass(classType->Info().id);
          if (!pointee->IsComplete() || pointee->Size() == 0)
          {
               DiagnosticSink::Report(
                    this->GetContext(),
                    diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                         "Cannot perform pointer arithmetic on a pointer to a void or incomplete type", source));
               return nullptr;
          }
          const auto elementSize = pointee->Size();

          if (elementSize == 0)
          {
               DiagnosticSink::Report(
                    this->GetContext(),
                    diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                         "Cannot perform pointer arithmetic on a pointer to a void or incomplete type", source));
               return nullptr;
          }

          TypeRequest ptrDiffRequest{};
          ptrDiffRequest.kind = TypeKind::Fundamental;
          ptrDiffRequest.data = PlatformIntegerRequest{.kind = PlatformIntegerKind::PtrDiff};
          const auto* ptrDiffType = GetTypeContext().Get(ptrDiffRequest)->CastTo<typeSystem::IntegralType>();
          runtime_assert(ptrDiffType != nullptr, "ptrdiff_t must be an integral type");

          auto offset = std::move(right);
          const auto constant = offset->Value()->TryConstantEvaluate(EvaluationContext{.currentDepth = 0});
          const auto* offsetIntegral = offset->Type()->CastTo<typeSystem::IntegralType>();
          if (constant.has_value() && std::holds_alternative<std::uint64_t>(constant->variant))
          {
               const auto widened =
                    ConvertConstant(std::get<std::uint64_t>(constant->variant), offsetIntegral, ptrDiffType);
               offset = std::make_unique<PRValue>(
                    ptrDiffType,
                    std::unique_ptr<IntegralNode, IRDeleter>{new (*this->GetContext().nodeAllocator)
                                                                  IntegralNode(widened * elementSize, source)},
                    true); // folded scale
          }
          else
          {
               if (offset->Type() != ptrDiffType)
               {
                    const auto innerSource = offset->Value()->Source();
                    const auto wasConstexpr = offset->IsConstantExpression();

                    offset = std::make_unique<PRValue>(ptrDiffType,
                                                       std::unique_ptr<high::ConvertNode, IRDeleter>{
                                                            new (*this->GetContext().nodeAllocator) high::ConvertNode(
                                                                 std::move(offset), ptrDiffType, innerSource)},
                                                       wasConstexpr);
               }

               if (elementSize != 1)
               {
                    auto scale = std::make_unique<PRValue>(
                         ptrDiffType,
                         std::unique_ptr<IntegralNode, IRDeleter>{new (*this->GetContext().nodeAllocator)
                                                                       IntegralNode(elementSize, source)},
                         true);
                    const auto wasConstexpr = offset->IsConstantExpression();
                    offset = std::make_unique<PRValue>(
                         ptrDiffType,
                         std::unique_ptr<high::MultiplicationNode, IRDeleter>{
                              new (*this->GetContext().nodeAllocator)
                                   high::MultiplicationNode(std::move(offset), std::move(scale), source)},
                         wasConstexpr);
               }
          }

          if (!isPlus)
          {
               return std::make_unique<PRValue>(leftPointer,
                                                std::unique_ptr<high::SubtractionNode, IRDeleter>{
                                                     new (*this->GetContext().nodeAllocator) high::SubtractionNode(
                                                          std::move(left), std::move(offset), source)},
                                                false);
          }

          return std::make_unique<PRValue>(leftPointer,
                                           std::unique_ptr<high::AdditionNode, IRDeleter>{
                                                new (*this->GetContext().nodeAllocator)
                                                     high::AdditionNode(std::move(left), std::move(offset), source)},
                                           false);
     }

     if (leftPointer != nullptr && rightPointer != nullptr)
     {
          if (operator_ != ast::Operator::Minus)
          {
               DiagnosticSink::Report(
                    this->GetContext(),
                    diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build("Cannot add two pointers", source));
               return nullptr;
          }

          if (leftPointer->BaseType() != rightPointer->BaseType())
          {
               DiagnosticSink::Report(this->GetContext(),
                                      diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                                           "Cannot subtract pointers to different types (" + left->Type()->Name() +
                                                " and " + right->Type()->Name() + ")",
                                           source));
               return nullptr;
          }

          const auto elementSize = leftPointer->BaseType()->Size();
          if (elementSize == 0)
          {
               DiagnosticSink::Report(this->GetContext(),
                                      diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                                           "Cannot subtract pointers to a void or incomplete type", source));
               return nullptr;
          }

          TypeRequest typeRequest{};
          typeRequest.kind = TypeKind::Fundamental;
          typeRequest.data = PlatformIntegerRequest{.kind = PlatformIntegerKind::PtrDiff};
          const auto* resultType = GetTypeContext().Get(typeRequest);

          Expression difference =
               std::make_unique<PRValue>(resultType,
                                         std::unique_ptr<high::SubtractionNode, IRDeleter>{
                                              new (*this->GetContext().nodeAllocator)
                                                   high::SubtractionNode(std::move(left), std::move(right), source)},
                                         false);
          if (elementSize == 1) return difference;

          auto divisor =
               std::make_unique<PRValue>(resultType,
                                         std::unique_ptr<IntegralNode, IRDeleter>{new (
                                              *this->GetContext().nodeAllocator) IntegralNode(elementSize, source)},
                                         true);
          return std::make_unique<PRValue>(
               resultType,
               std::unique_ptr<high::DivideNode, IRDeleter>{new (*this->GetContext().nodeAllocator) high::DivideNode(
                    std::move(difference), std::move(divisor), source)},
               false);
     }

     if (leftIntegral == nullptr || rightIntegral == nullptr)
     {
          // TODO: Classes
          DiagnosticSink::Report(this->GetContext(), diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                                                          "Cannot perform an additive-expression on " +
                                                               left->Type()->Name() + " and " + right->Type()->Name(),
                                                          left->Value()->Source()));

          return nullptr;
     }
     auto operands = UsualArithmeticConversions(std::move(left), std::move(right));
     if (!operands) return nullptr;

     if (operator_ == ast::Operator::Plus)
          return std::make_unique<PRValue>(operands->type,
                                           std::unique_ptr<high::AdditionNode, IRDeleter>{
                                                new (*this->GetContext().nodeAllocator) high::AdditionNode(
                                                     std::move(operands->left), std::move(operands->right), source)},
                                           false);

     return std::make_unique<PRValue>(operands->type,
                                      std::unique_ptr<high::SubtractionNode, IRDeleter>{
                                           new (*this->GetContext().nodeAllocator) high::SubtractionNode(
                                                std::move(operands->left), std::move(operands->right), source)},
                                      false);
}

Expression ecpps::ir::IR::ParseMultiplicativeExpression(Expression left, ast::Operator operator_, Expression right,
                                                        const Location& source) const
{
     runtime_assert(operator_ == ast::Operator::Asterisk || operator_ == ast::Operator::Solidus ||
                         operator_ == ast::Operator::Percent,
                    "Operator was not multiplicative in a multiplicative-expression");

     switch (operator_)
     {
     case ast::Operator::Asterisk:
          return ParseIntegralBinary<high::MultiplicationNode>(std::move(left), std::move(right), source);
     case ast::Operator::Solidus:
          return ParseIntegralBinary<high::DivideNode>(std::move(left), std::move(right), source);
     default: return ParseIntegralBinary<high::ModuloNode>(std::move(left), std::move(right), source);
     }
}

Expression ecpps::ir::IR::ParseShiftExpression(Expression left, ast::Operator operator_, Expression right,
                                               const Location& source)
{
     runtime_assert(operator_ == ast::Operator::LeftShift || operator_ == ast::Operator::RightShift,
                    "Invalid operator for a shift-expression");

     const auto* leftIntegral = left->Type()->CastTo<typeSystem::IntegralType>();
     const auto* rightIntegral = right->Type()->CastTo<typeSystem::IntegralType>();

     if (leftIntegral == nullptr || rightIntegral == nullptr)
     {
          // TODO: Classes
          DiagnosticSink::Report(this->GetContext(), diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                                                          "Cannot perform bitwise-shift on " + left->Type()->Name() +
                                                               " and " + right->Type()->Name(),
                                                          left->Value()->Source()));

          return nullptr;
     }
     leftIntegral = typeSystem::PromoteInteger(leftIntegral);
     rightIntegral = typeSystem::PromoteInteger(rightIntegral);

     const auto* commonType = leftIntegral->CommonWith(rightIntegral);
     if (commonType == nullptr)
     {
          DiagnosticSink::Report(this->GetContext(), diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                                                          "Cannot find a common integral type between " +
                                                               left->Type()->Name() + " and " + left->Type()->Name(),
                                                          left->Value()->Source()));
          return nullptr;
     }

     if (left->Type() != commonType)
     {
          const auto innerSource = left->Value()->Source();
          const auto wasConstexpr = left->IsConstantExpression();

          left = std::make_unique<PRValue>(commonType,
                                           std::unique_ptr<high::ConvertNode, IRDeleter>{
                                                new (*this->GetContext().nodeAllocator)
                                                     high::ConvertNode(std::move(left), commonType, innerSource)},
                                           wasConstexpr);
     }

     if (right->Type() != commonType)
     {
          const auto innerSource = right->Value()->Source();
          const auto wasConstexpr = right->IsConstantExpression();

          right = std::make_unique<PRValue>(commonType,
                                            std::unique_ptr<high::ConvertNode, IRDeleter>{
                                                 new (*this->GetContext().nodeAllocator)
                                                      high::ConvertNode(std::move(right), commonType, innerSource)},
                                            wasConstexpr);
     }

     if (operator_ == ast::Operator::LeftShift)
          return std::make_unique<PRValue>(commonType,
                                           std::unique_ptr<high::LeftShiftNode, IRDeleter>{
                                                new (*this->GetContext().nodeAllocator)
                                                     high::LeftShiftNode(std::move(left), std::move(right), source)},
                                           false);

     return std::make_unique<PRValue>(commonType,
                                      std::unique_ptr<high::RightShiftNode, IRDeleter>{
                                           new (*this->GetContext().nodeAllocator)
                                                high::RightShiftNode(std::move(left), std::move(right), source)},
                                      false);
}

Expression ecpps::ir::IR::ParseDereferenceExpression(Expression operand, const Location& source) const
{
     runtime_assert(operand != nullptr, "Operand was null");
     if (operand->Type() == nullptr) return nullptr;

     if (operand->Type()->CastTo<typeSystem::FunctionType>() != nullptr)
     {
          const auto* functionPointerType = this->PointerTo(operand->Type());
          operand = ConvertTo(std::move(operand), functionPointerType);
          if (operand == nullptr) return nullptr;
     }

     if (IsArray(operand->Type()))
     {
          const auto* arrayType = operand->Type()->CastTo<typeSystem::ArrayType>();
          runtime_assert(arrayType != nullptr, "Expected an array type");

          TypeRequest pointerRequest{};
          pointerRequest.kind = TypeKind::Compound;
          pointerRequest.data = PointerRequest{.elementType = arrayType->ElementType()};

          const auto* variableType = GetTypeContext().Get(pointerRequest);
          operand = ConvertTo(std::move(operand), variableType);

          if (operand == nullptr) return nullptr;
     }
     const auto* pointerType = operand->Type()->CastTo<typeSystem::PointerType>();

     if (pointerType == nullptr)
     {
          // TODO: Classes
          DiagnosticSink::Report(
               this->GetContext(),
               diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                    "Cannot perform this unary operation on " + operand->Type()->Name(), operand->Value()->Source()));

          return nullptr;
     }

     return std::make_unique<LValue>(
          pointerType->BaseType(),
          std::unique_ptr<high::DereferenceNode, IRDeleter>{new (*this->GetContext().nodeAllocator)
                                                                 high::DereferenceNode(std::move(operand), source)},
          false);
}

Expression ecpps::ir::IR::ParseAddressOfExpression(Expression operand, const Location& source) const
{
     runtime_assert(operand != nullptr, "Operand was null");

     if (auto* dereference = dynamic_cast<high::DereferenceNode*>(operand->Value().get()); dereference != nullptr)
          return std::move(*dereference).Operand();

     if (!operand->IsGLValue())
     {
          DiagnosticSink::Report(this->GetContext(),
                                 diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                                      "A glvalue is required for the address-of operator", operand->Value()->Source()));

          return nullptr;
     }

     TypeRequest pointerRequest{};
     pointerRequest.kind = TypeKind::Compound;
     pointerRequest.data = PointerRequest{.elementType = operand->Type()};
     const auto* pointerType = GetTypeContext().Get(pointerRequest);

     return std::make_unique<PRValue>(
          pointerType,
          std::unique_ptr<high::AddressOfNode, IRDeleter>{new (*this->GetContext().nodeAllocator)
                                                               high::AddressOfNode(std::move(operand), source)},
          false);
}

Expression ecpps::ir::IR::ParseSubscriptExpression(Expression left, Expression right, const Location& source) const
{
     runtime_assert(left != nullptr && right != nullptr, "Operands were null");

     const auto* leftPointer = left->Type()->CastTo<typeSystem::PointerType>();
     const auto* rightPointer = right->Type()->CastTo<typeSystem::PointerType>();
     const auto* leftIntegral = left->Type()->CastTo<typeSystem::IntegralType>();
     const auto* rightIntegral = right->Type()->CastTo<typeSystem::IntegralType>();
     const bool leftIsArray = IsArray(left->Type());
     const bool rightIsArray = IsArray(right->Type());

     if (((leftPointer == nullptr && !leftIsArray) || rightIntegral == nullptr) &&
         ((rightPointer == nullptr && !rightIsArray) || leftIntegral == nullptr))
     {
          DiagnosticSink::Report(this->GetContext(), diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                                                          std::format("Cannot subscript types `{}` and `{}`",
                                                                      left->Type()->Name(), right->Type()->Name()),
                                                          source));
          return nullptr;
     }

     if (leftIsArray)
     {
          const auto* arrayType = left->Type()->CastTo<typeSystem::ArrayType>();
          runtime_assert(arrayType != nullptr, "Expected an array type");

          TypeRequest pointerRequest{};
          pointerRequest.kind = TypeKind::Compound;
          pointerRequest.data = PointerRequest{.elementType = arrayType->ElementType()};
          const auto* pointerType = GetTypeContext().Get(pointerRequest);

          left = ConvertTo(std::move(left), pointerType);
          if (left == nullptr) return nullptr;
     }

     if (rightIsArray)
     {
          const auto* arrayType = right->Type()->CastTo<typeSystem::ArrayType>();
          runtime_assert(arrayType != nullptr, "Expected an array type");

          TypeRequest pointerRequest{};
          pointerRequest.kind = TypeKind::Compound;
          pointerRequest.data = PointerRequest{.elementType = arrayType->ElementType()};
          const auto* pointerType = GetTypeContext().Get(pointerRequest);

          right = ConvertTo(std::move(right), pointerType);
          if (right == nullptr) return nullptr;
     }

     bool arrayOperandIsLValue = false;
     if (leftIsArray && left->IsLValue()) arrayOperandIsLValue = true;
     else if (rightIsArray && right->IsLValue())
          arrayOperandIsLValue = true;

     auto additionResult = ParseAdditiveExpression(std::move(left), ast::Operator::Plus, std::move(right), source);
     if (additionResult == nullptr) return nullptr;

     auto dereferenceResult = ParseDereferenceExpression(std::move(additionResult), source);
     if (dereferenceResult == nullptr) return nullptr;

     if (!arrayOperandIsLValue && !dereferenceResult->IsLValue())
     {
          return std::make_unique<XValue>(dereferenceResult->Type(), std::move(*dereferenceResult).Value(),
                                          dereferenceResult->IsConstantExpression());
     }
     return std::make_unique<LValue>(dereferenceResult->Type(), std::move(*dereferenceResult).Value(),
                                     dereferenceResult->IsConstantExpression());
}

Expression ecpps::ir::IR::ParseBinaryOrExpression(Expression left, Expression right, const Location& source) const
{
     return ParseIntegralBinary<high::BinaryOrNode>(std::move(left), std::move(right), source);
}

Expression ecpps::ir::IR::ParseBinaryAndExpression(Expression left, Expression right, const Location& source) const
{
     const auto* leftIntegral = left->Type()->CastTo<typeSystem::IntegralType>();
     const auto* rightIntegral = right->Type()->CastTo<typeSystem::IntegralType>();

     if (leftIntegral == nullptr || rightIntegral == nullptr)
     {
          // TODO: Classes
          DiagnosticSink::Report(this->GetContext(), diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                                                          "Cannot perform bitwise-and on " + left->Type()->Name() +
                                                               " and " + right->Type()->Name(),
                                                          left->Value()->Source()));

          return nullptr;
     }
     leftIntegral = typeSystem::PromoteInteger(leftIntegral);
     rightIntegral = typeSystem::PromoteInteger(rightIntegral);

     const auto* commonType = leftIntegral->CommonWith(rightIntegral);
     if (commonType == nullptr)
     {
          DiagnosticSink::Report(this->GetContext(), diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                                                          "Cannot find a common integral type between " +
                                                               left->Type()->Name() + " and " + left->Type()->Name(),
                                                          left->Value()->Source()));
          return nullptr;
     }

     if (left->Type() != commonType)
     {
          const auto innerSource = left->Value()->Source();
          const auto wasConstexpr = left->IsConstantExpression();

          left = std::make_unique<PRValue>(commonType,
                                           std::unique_ptr<high::ConvertNode, IRDeleter>{
                                                new (*this->GetContext().nodeAllocator)
                                                     high::ConvertNode(std::move(left), commonType, innerSource)},
                                           wasConstexpr);
     }

     if (right->Type() != commonType)
     {
          const auto innerSource = right->Value()->Source();
          const auto wasConstexpr = right->IsConstantExpression();

          right = std::make_unique<PRValue>(commonType,
                                            std::unique_ptr<high::ConvertNode, IRDeleter>{
                                                 new (*this->GetContext().nodeAllocator)
                                                      high::ConvertNode(std::move(right), commonType, innerSource)},
                                            wasConstexpr);
     }

     return std::make_unique<PRValue>(commonType,
                                      std::unique_ptr<high::BinaryAndNode, IRDeleter>{
                                           new (*this->GetContext().nodeAllocator)
                                                high::BinaryAndNode(std::move(left), std::move(right), source)},
                                      false);
}

Expression ecpps::ir::IR::ParseBinaryXorExpression(Expression left, Expression right, const Location& source) const
{
     const auto* leftIntegral = left->Type()->CastTo<typeSystem::IntegralType>();
     const auto* rightIntegral = right->Type()->CastTo<typeSystem::IntegralType>();

     if (leftIntegral == nullptr || rightIntegral == nullptr)
     {
          // TODO: Classes
          DiagnosticSink::Report(this->GetContext(), diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                                                          "Cannot perform bitwise-xor on " + left->Type()->Name() +
                                                               " and " + right->Type()->Name(),
                                                          left->Value()->Source()));

          return nullptr;
     }
     leftIntegral = typeSystem::PromoteInteger(leftIntegral);
     rightIntegral = typeSystem::PromoteInteger(rightIntegral);

     const auto* commonType = leftIntegral->CommonWith(rightIntegral);
     if (commonType == nullptr)
     {
          DiagnosticSink::Report(this->GetContext(), diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                                                          "Cannot find a common integral type between " +
                                                               left->Type()->Name() + " and " + left->Type()->Name(),
                                                          left->Value()->Source()));
          return nullptr;
     }

     if (left->Type() != commonType)
     {
          const auto innerSource = left->Value()->Source();
          const auto wasConstexpr = left->IsConstantExpression();

          left = std::make_unique<PRValue>(commonType,
                                           std::unique_ptr<high::ConvertNode, IRDeleter>{
                                                new (*this->GetContext().nodeAllocator)
                                                     high::ConvertNode(std::move(left), commonType, innerSource)},
                                           wasConstexpr);
     }

     if (right->Type() != commonType)
     {
          const auto innerSource = right->Value()->Source();
          const auto wasConstexpr = right->IsConstantExpression();

          right = std::make_unique<PRValue>(commonType,
                                            std::unique_ptr<high::ConvertNode, IRDeleter>{
                                                 new (*this->GetContext().nodeAllocator)
                                                      high::ConvertNode(std::move(right), commonType, innerSource)},
                                            wasConstexpr);
     }

     return std::make_unique<PRValue>(commonType,
                                      std::unique_ptr<high::BinaryXorNode, IRDeleter>{
                                           new (*this->GetContext().nodeAllocator)
                                                high::BinaryXorNode(std::move(left), std::move(right), source)},
                                      false);
}

Expression ecpps::ir::IR::ParsePreIncrementExpression(Expression operand, const Location& source) const
{
     runtime_assert(operand != nullptr, "Operand was null");
     bool isIndirect = IsIndirectLValue(operand);
     const auto* pointerType = isIndirect ? operand->Type()->CastTo<typeSystem::PointerType>() : nullptr;

     const auto* operandType = pointerType != nullptr ? pointerType->BaseType() : operand->Type();

     if (IsScalar(operandType))
     {
          const auto* qualifiedType = operandType->CastTo<typeSystem::QualifiedType>();
          if (!operand->IsLValue() || (qualifiedType != nullptr && qualifiedType->IsConst()))
          {
               DiagnosticSink::Report(this->GetContext(),
                                      diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                                           "A modifiable lvalue is required for the builtin pre-increment operator",
                                           operand->Value()->Source()));
               return nullptr;
          }

          return std::make_unique<LValue>(
               operandType,
               std::unique_ptr<high::AdditionAssignNode, IRDeleter>{
                    new (*this->GetContext().nodeAllocator) high::AdditionAssignNode(
                         std::move(operand),
                         std::make_unique<PRValue>(operandType,
                                                   std::unique_ptr<IntegralNode, IRDeleter>{new (
                                                        *this->GetContext().nodeAllocator) IntegralNode(1, source)},
                                                   true),
                         source)},
               false);
     }

     throw TracedException("Not implemented");
}

Expression ecpps::ir::IR::ParsePostIncrementExpression(Expression operand, const Location& source) const
{
     runtime_assert(operand != nullptr, "Operand was null");
     bool isIndirect = IsIndirectLValue(operand);
     const auto* pointerType = isIndirect ? operand->Type()->CastTo<typeSystem::PointerType>() : nullptr;

     const auto* operandType = pointerType != nullptr ? pointerType->BaseType() : operand->Type();
     if (IsScalar(operandType))
     {
          const auto* qualifiedType = operandType->CastTo<typeSystem::QualifiedType>();
          if (!operand->IsLValue() || (qualifiedType != nullptr && qualifiedType->IsConst()))
          {
               DiagnosticSink::Report(this->GetContext(),
                                      diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                                           "A modifiable lvalue is required for the builtin post-increment operator",
                                           operand->Value()->Source()));
               return nullptr;
          }

          return std::make_unique<PRValue>(operandType,
                                           std::unique_ptr<high::PostIncrementNode, IRDeleter>{
                                                new (*this->GetContext().nodeAllocator)
                                                     high::PostIncrementNode(std::move(operand), 1, source)},
                                           false);
     }

     throw TracedException("Not implemented");
}

Expression ecpps::ir::IR::ParsePreDecrementExpression(Expression operand, const Location& source) const
{
     runtime_assert(operand != nullptr, "Operand was null");
     bool isIndirect = IsIndirectLValue(operand);
     const auto* pointerType = isIndirect ? operand->Type()->CastTo<typeSystem::PointerType>() : nullptr;

     const auto* operandType = pointerType != nullptr ? pointerType->BaseType() : operand->Type();
     if (IsScalar(operandType))
     {
          const auto* qualifiedType = operandType->CastTo<typeSystem::QualifiedType>();
          if (!operand->IsLValue() || (qualifiedType != nullptr && qualifiedType->IsConst()))
          {
               DiagnosticSink::Report(this->GetContext(),
                                      diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                                           "A modifiable lvalue is required for the builtin pre-decrement operator",
                                           operand->Value()->Source()));
               return nullptr;
          }

          return std::make_unique<LValue>(
               operandType,
               std::unique_ptr<high::SubtractionAssignNode, IRDeleter>{
                    new (*this->GetContext().nodeAllocator) high::SubtractionAssignNode(
                         std::move(operand),
                         std::make_unique<PRValue>(operandType,
                                                   std::unique_ptr<IntegralNode, IRDeleter>{new (
                                                        *this->GetContext().nodeAllocator) IntegralNode(1, source)},
                                                   true),
                         source)},
               false);
     }

     throw TracedException("Not implemented");
}

Expression ecpps::ir::IR::ParsePostDecrementExpression(Expression operand, const Location& source) const
{
     runtime_assert(operand != nullptr, "Operand was null");
     bool isIndirect = IsIndirectLValue(operand);
     const auto* pointerType = isIndirect ? operand->Type()->CastTo<typeSystem::PointerType>() : nullptr;

     const auto* operandType = pointerType != nullptr ? pointerType->BaseType() : operand->Type();
     if (IsScalar(operandType))
     {
          const auto* qualifiedType = operandType->CastTo<typeSystem::QualifiedType>();
          if (!operand->IsLValue() || (qualifiedType != nullptr && qualifiedType->IsConst()))
          {
               DiagnosticSink::Report(this->GetContext(),
                                      diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                                           "A modifiable lvalue is required for the builtin post-decrement operator",
                                           operand->Value()->Source()));
               return nullptr;
          }

          return std::make_unique<PRValue>(operandType,
                                           std::unique_ptr<high::PostDecrementNode, IRDeleter>{
                                                new (*this->GetContext().nodeAllocator)
                                                     high::PostDecrementNode(std::move(operand), 1, source)},
                                           false);
     }

     throw TracedException("Not implemented");
}

Expression ecpps::ir::IR::ParseBitwiseNotExpression(Expression operand, const Location& source) const
{
     runtime_assert(operand != nullptr, "Operand was null");

     const auto& operandType = operand->Type();
     if (IsIntegral(operandType))
     {
          const auto* integralType = operandType->CastTo<typeSystem::IntegralType>();

          runtime_assert(integralType != nullptr, "Integral is required here");
          integralType = typeSystem::PromoteInteger(integralType);

          if (operandType != integralType)
          {
               const auto innerSource = operand->Value()->Source();
               const auto wasConstexpr = operand->IsConstantExpression();

               operand = std::make_unique<PRValue>(integralType,
                                                   std::unique_ptr<high::ConvertNode, IRDeleter>{
                                                        new (*this->GetContext().nodeAllocator) high::ConvertNode(
                                                             std::move(operand), integralType, innerSource)},
                                                   wasConstexpr);
          }

          return std::make_unique<PRValue>(
               operandType,
               std::unique_ptr<high::BitwiseNotNode, IRDeleter>{new (*this->GetContext().nodeAllocator)
                                                                     high::BitwiseNotNode(std::move(operand), source)},
               false);
     }

     throw TracedException("Not implemented");
}

Expression ecpps::ir::IR::ParseArithmeticNegationExpression(Expression operand, const Location& source) const
{
     runtime_assert(operand != nullptr, "Operand was null");

     const auto& operandType = operand->Type();
     if (IsIntegral(operandType))
     {
          const auto* integralType = operandType->CastTo<typeSystem::IntegralType>();

          runtime_assert(integralType != nullptr, "Integral is required here");
          integralType = typeSystem::PromoteInteger(integralType);

          if (operandType != integralType)
          {
               const auto innerSource = operand->Value()->Source();
               const auto wasConstexpr = operand->IsConstantExpression();

               operand = std::make_unique<PRValue>(integralType,
                                                   std::unique_ptr<high::ConvertNode, IRDeleter>{
                                                        new (*this->GetContext().nodeAllocator) high::ConvertNode(
                                                             std::move(operand), integralType, innerSource)},
                                                   wasConstexpr);
          }

          const bool isConstantExpression = operand->IsConstantExpression();
          if (isConstantExpression)
          {
               const auto constant = operand->Value()->TryConstantEvaluate(EvaluationContext{.currentDepth = 0});
               if (constant.has_value() && std::holds_alternative<std::uint64_t>(constant->variant))
               {
                    const auto width = integralType->Width();
                    auto value = std::uint64_t{} - std::get<std::uint64_t>(constant->variant);
                    if (width < std::numeric_limits<std::uint64_t>::digits) value &= (std::uint64_t{1} << width) - 1;
                    return std::make_unique<PRValue>(
                         integralType,
                         std::unique_ptr<IntegralNode, IRDeleter>{new (*this->GetContext().nodeAllocator)
                                                                       IntegralNode(value, source)},
                         true);
               }
          }

          return std::make_unique<PRValue>(operandType,
                                           std::unique_ptr<high::ArithmeticNegationNode, IRDeleter>{
                                                new (*this->GetContext().nodeAllocator)
                                                     high::ArithmeticNegationNode(std::move(operand), source)},
                                           isConstantExpression);
     }

     throw TracedException("Not implemented");
}

Expression ecpps::ir::IR::ParseAssignmentExpression(Expression left, Expression right, const Location& source)
{
     if (left == nullptr || right == nullptr) return nullptr;

     if (const auto* classType = left->Type()->CastTo<typeSystem::ClassType>())
     {
          const auto* rightClass = right->Type()->CastTo<typeSystem::ClassType>();
          if (!left->IsLValue() || classType->IsConst())
          {
               DiagnosticSink::Report(this->GetContext(),
                                      diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                                           "Class assignment requires a modifiable lvalue", source));
               return nullptr;
          }
          if (rightClass == nullptr || rightClass->Info().id != classType->Info().id)
          {
               DiagnosticSink::Report(this->GetContext(),
                                      diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                                           "Class assignment requires an operand of the same class type", source));
               return nullptr;
          }
          const auto* type = left->Type();
          return std::make_unique<LValue>(type,
                                          std::unique_ptr<high::AssignNode, IRDeleter>{
                                               new (*this->GetContext().nodeAllocator)
                                                    high::AssignNode(std::move(left), std::move(right), source)},
                                          false);
     }

     const auto* leftQualifiedType = left->Type()->CastTo<typeSystem::QualifiedType>();

     if (leftQualifiedType == nullptr)
     {
          // TODO: Classes, floating point etc
          DiagnosticSink::Report(this->GetContext(), diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                                                          "Cannot perform assignment on " + left->Type()->Name() +
                                                               " and " + right->Type()->Name(),
                                                          left->Value()->Source()));

          return nullptr;
     }
     if (!left->IsLValue())
     {
          DiagnosticSink::Report(this->GetContext(),
                                 diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                                      "Cannot perform assignment on an rvalue", left->Value()->Source()));
          return nullptr;
     }
     if (leftQualifiedType->IsConst())
     {
          DiagnosticSink::Report(
               this->GetContext(),
               diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                    "Assignment expressions require modifiable lvalues. Cannot perform this binary operation on " +
                         left->Type()->Name() + " and " + right->Type()->Name(),
                    left->Value()->Source()));
     }

     if (right->Type() != left->Type())
     {
          right = ConvertTo(std::move(right), left->Type());
          if (right == nullptr) return nullptr;
     }

     const auto* resultType = left->Type();

     return std::make_unique<LValue>(resultType,
                                     std::unique_ptr<high::AssignNode, IRDeleter>{
                                          new (*this->GetContext().nodeAllocator)
                                               high::AssignNode(std::move(left), std::move(right), source)},
                                     false);
}

Expression ecpps::ir::IR::ParseCompoundAssignmentExpression(Expression left, Expression right,
                                                            const ast::Operator operator_, const Location& source) const
{
     if (RejectClassByValue(left->Type(), source, "a compound assignment operand")) return nullptr;

     const auto* leftQualifiedType = left->Type()->CastTo<typeSystem::QualifiedType>();
     if (leftQualifiedType == nullptr)
     {
          DiagnosticSink::Report(
               this->GetContext(),
               diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                    "Cannot perform compound assignment on " + left->Type()->Name(), left->Value()->Source()));
          return nullptr;
     }

     if (!left->IsLValue())
     {
          DiagnosticSink::Report(this->GetContext(), diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                                                          "A modifiable lvalue is required for compound assignment",
                                                          left->Value()->Source()));
          return nullptr;
     }
     if (leftQualifiedType->IsConst())
     {
          DiagnosticSink::Report(this->GetContext(),
                                 diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                                      "Assignment expressions require modifiable lvalues", left->Value()->Source()));
          return nullptr;
     }

     if (right->Type() != left->Type())
     {
          right = ConvertTo(std::move(right), left->Type());
          if (right == nullptr) return nullptr;
     }

     const auto* resultType = left->Type();
     switch (operator_)
     {
     case ast::Operator::PlusAssign:
     case ast::Operator::MinusAssign:
     case ast::Operator::MultiplyAssign:
     case ast::Operator::DivideAssign:
     case ast::Operator::ModuloAssign:
     case ast::Operator::XorAssign:
     case ast::Operator::AndAssign:
     case ast::Operator::OrAssign:
     case ast::Operator::LeftShiftAssign:
     case ast::Operator::RightShiftAssign:
          return std::make_unique<LValue>(resultType,
                                          std::unique_ptr<high::CompoundAssignmentNode, IRDeleter>{
                                               new (*this->GetContext().nodeAllocator) high::CompoundAssignmentNode(
                                                    std::move(left), std::move(right), operator_, source)},
                                          false);
     default:
          DiagnosticSink::Report(
               this->GetContext(),
               diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                    "Compound assignment operator '" + ast::ToString(operator_) + "' is not supported yet", source));
          return nullptr;
     }
}

Expression ecpps::ir::IR::ParseUnaryExpression(const ast::UnaryOperatorNode& node)
{
     const auto operator_ = node.Value();
     auto operand = ParseExpression(node.Operand());
     if (operand == nullptr) return nullptr;

     bool hasMemberOperator = typeSystem::IsClass(operand->Type());
     if (hasMemberOperator && (operator_ == ast::Operator::Ampersand || operator_ == ast::Operator::Exclamation))
     {
          const auto* classType = operand->Type()->CastTo<typeSystem::ClassType>();
          const auto classRecord = classType != nullptr
                                        ? this->GetContext().classTable->classes.find(classType->Info().id)
                                        : this->GetContext().classTable->classes.end();
          hasMemberOperator =
               classRecord != this->GetContext().classTable->classes.end() && classRecord->second.scope != nullptr &&
               std::ranges::any_of(classRecord->second.scope->functions,
                                   [operator_](const auto& function)
                                   {
                                        return function->Name() ==
                                               (operator_ == ast::Operator::Ampersand ? "operator&" : "operator!");
                                   });
     }
     if (hasMemberOperator)
     {
          std::vector<Expression> arguments{};
          if ((operator_ == ast::Operator::Increment || operator_ == ast::Operator::Decrement) &&
              node.UnaryType() == ast::UnaryOperatorType::Postfix)
               arguments.push_back(std::make_unique<PRValue>(
                    typeSystem::g_int.get(),
                    std::unique_ptr<IntegralNode, IRDeleter>{new (*this->GetContext().nodeAllocator)
                                                                  IntegralNode(0, node.Source())},
                    true));
          return ParseMemberOperatorCall("operator" + ast::ToString(operator_), std::move(operand),
                                         std::move(arguments), node.Source());
     }

     if (IsBoolean(operand->Type()) && (operator_ == ast::Operator::Increment || operator_ == ast::Operator::Decrement))
     {
          DiagnosticSink::Report(
               this->GetContext(),
               diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                    "Increment and decrement require a non-boolean arithmetic or pointer operand", node.Source()));
          return nullptr;
     }
     switch (operator_)
     {
     case ast::Operator::Plus:
          if (const auto* integral = operand->Type()->CastTo<typeSystem::IntegralType>(); integral != nullptr)
          {
               const auto* promoted = typeSystem::PromoteInteger(integral);
               if (operand->Type() == promoted) return operand;
               return ConvertTo(std::move(operand), promoted);
          }
          DiagnosticSink::Report(this->GetContext(),
                                 diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                                      "The built-in unary + operator requires an integral operand", node.Source()));
          return nullptr;
     case ast::Operator::Minus: return this->ParseArithmeticNegationExpression(std::move(operand), node.Source());
     case ast::Operator::Asterisk: return this->ParseDereferenceExpression(std::move(operand), node.Source());
     case ast::Operator::Ampersand: return this->ParseAddressOfExpression(std::move(operand), node.Source());
     case ast::Operator::Tilde: return this->ParseBitwiseNotExpression(std::move(operand), node.Source());
     case ast::Operator::Exclamation:
     {
          const auto* boolType =
               GetTypeContext().Get(TypeRequest{.kind = TypeKind::Fundamental, .data = BooleanRequest{}});
          auto nonZero = ConvertTo(std::move(operand), boolType, true);
          if (!nonZero) return nullptr;
          auto falseValue =
               std::make_unique<PRValue>(boolType,
                                         std::unique_ptr<IntegralNode, IRDeleter>{
                                              new (*this->GetContext().nodeAllocator) IntegralNode(0, node.Source())},
                                         true);
          return std::make_unique<PRValue>(
               boolType,
               std::unique_ptr<high::CompareNode, IRDeleter>{new (*this->GetContext().nodeAllocator) high::CompareNode(
                    std::move(nonZero), std::move(falseValue), ComparisonPredicate::Equal, node.Source())},
               false);
     }
     case ast::Operator::Increment:
          return node.UnaryType() == ast::UnaryOperatorType::Prefix
                      ? this->ParsePreIncrementExpression(std::move(operand), node.Source())
                      : this->ParsePostIncrementExpression(std::move(operand), node.Source());
     case ast::Operator::Decrement:
          return node.UnaryType() == ast::UnaryOperatorType::Prefix
                      ? this->ParsePreDecrementExpression(std::move(operand), node.Source())
                      : this->ParsePostDecrementExpression(std::move(operand), node.Source());
     default: throw TracedException(std::logic_error("Invalid unary operator"));
     }
}

Expression ecpps::ir::IR::ParseBinaryExpression(const ast::BinaryOperatorNode& node)
{
     const auto operator_ = node.Value();
     auto left = ParseExpression(node.Left());
     if (left == nullptr) return nullptr;

     if (operator_ == ast::Operator::FullStop || operator_ == ast::Operator::Arrow)
     {
          const auto* memberName = dynamic_cast<const ast::IdentifierNode*>(node.Right().get());
          if (memberName == nullptr)
          {
               DiagnosticSink::Report(
                    this->GetContext(),
                    diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                         "Expected a data member name after the member access operator", node.Source()));
               return nullptr;
          }

          std::vector<std::tuple<typeSystem::ClassId, bool, bool, bool, bool>> visitedArrowReceivers{};
          while (operator_ == ast::Operator::Arrow && typeSystem::IsClass(left->Type()))
          {
               const auto* receiverClass = left->Type()->CastTo<typeSystem::ClassType>();
               const auto receiverState = std::tuple{receiverClass->Info().id, receiverClass->IsConst(),
                                                     receiverClass->IsVolatile(), left->IsLValue(), left->IsXValue()};
               if (std::ranges::find(visitedArrowReceivers, receiverState) != visitedArrowReceivers.end())
               {
                    DiagnosticSink::Report(
                         this->GetContext(),
                         diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                              "Recursive operator-> did not produce a pointer to a class", node.Source()));
                    return nullptr;
               }
               visitedArrowReceivers.push_back(receiverState);
               left = ParseMemberOperatorCall("operator->", std::move(left), {}, node.Source());
               if (left == nullptr) return nullptr;
          }

          typeSystem::NonowningTypePointer objectType = left->Type();
          Expression objectPointer{};
          if (operator_ == ast::Operator::Arrow)
          {
               const auto* pointerType = objectType->CastTo<typeSystem::PointerType>();
               if (pointerType == nullptr)
               {
                    DiagnosticSink::Report(this->GetContext(),
                                           diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                                                "The '->' operator requires a pointer to a class type", node.Source()));
                    return nullptr;
               }
               objectType = pointerType->BaseType();
               objectPointer = std::move(left);
          }
          else
          {
               if (!typeSystem::IsClass(objectType) || !left->IsLValue())
               {
                    DiagnosticSink::Report(this->GetContext(),
                                           diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                                                "The '.' operator requires a class lvalue", node.Source()));
                    return nullptr;
               }
               objectPointer = ParseAddressOfExpression(std::move(left), node.Source());
          }

          const auto* classType = objectType->CastTo<typeSystem::ClassType>();
          if (classType == nullptr)
          {
               DiagnosticSink::Report(this->GetContext(),
                                      diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                                           "Member access requires a class type", node.Source()));
               return nullptr;
          }
          if (!RequireComplete(classType, node.Source(), "member access")) return nullptr;
          for (const auto& field : classType->Info().fields)
               if (!field.name.empty() && field.name == memberName->Value())
                    return this->BuildMemberAccess(std::move(objectPointer), classType->Info(), field, node.Source());

          std::optional<typeSystem::ClassField> inheritedField{};
          typeSystem::ClassId declaringClass = typeSystem::InvalidClassId;
          typeSystem::Access declaringAccess = typeSystem::Access::Public;
          std::size_t inheritedMatchCount{};

          detail::ForEachInheritedField(
               classType->Info(),
               [](const typeSystem::ClassId baseId) -> const typeSystem::ClassInfo&
               {
                    return GetTypeContext().Class(baseId);
               },
               [&](const typeSystem::ClassField& field)
               {
                    return field.name == memberName->Value();
               },
               [&](const typeSystem::ClassInfo& owner, const typeSystem::ClassField& field, const std::size_t offset,
                   const typeSystem::Access inheritedAccess)
               {
                    inheritedMatchCount++;
                    if (inheritedMatchCount != 1) return;
                    declaringClass = owner.id;
                    declaringAccess = field.access;
                    inheritedField = field;
                    inheritedField->offset = offset;
                    inheritedField->access = inheritedAccess;
               });

          if (inheritedMatchCount == 1 && inheritedField.has_value())
          {
               if (!this->CanAccess(declaringClass, declaringAccess) ||
                   !this->CanAccess(classType->Info().id, inheritedField->access))
               {
                    DiagnosticSink::Report(
                         this->GetContext(),
                         diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                              std::format("Member '{}' is not accessible", inheritedField->name), node.Source()));
                    return nullptr;
               }
               return this->BuildMemberAccess(std::move(objectPointer), classType->Info(), *inheritedField,
                                              node.Source());
          }
          if (inheritedMatchCount > 1)
          {
               DiagnosticSink::Report(
                    this->GetContext(),
                    diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                         std::format("Inherited member '{}' is ambiguous", memberName->Value()), memberName->Source()));
               return nullptr;
          }

          DiagnosticSink::Report(this->GetContext(),
                                 diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                                      std::format("Class '{}' has no data member named '{}'",
                                                  classType->Info().DisplayName(), memberName->Value()),
                                      memberName->Source()));
          return nullptr;
     }

     const auto* assignmentPointerType =
          operator_ == ast::Operator::Assignment ? left->Type()->CastTo<typeSystem::PointerType>() : nullptr;
     auto right = ParseExpression(node.Right(), assignmentPointerType != nullptr ? left->Type() : nullptr);
     if (left == nullptr || right == nullptr) return nullptr;

     if ((operator_ == ast::Operator::Plus || operator_ == ast::Operator::Minus) &&
         (typeSystem::IsClass(left->Type()) || typeSystem::IsClass(right->Type())))
     {
          std::optional<CompareByPriority::Candidate> bestMember{};
          bool memberAmbiguous = false;
          if (const auto* leftClass = left->Type()->CastTo<typeSystem::ClassType>())
          {
               const auto classRecord = this->GetContext().classTable->classes.find(leftClass->Info().id);
               if (classRecord != this->GetContext().classTable->classes.end() && classRecord->second.scope != nullptr)
               {
                    std::vector<Expression> arguments{};
                    arguments.push_back(MakeExpressionProbe(right, right->Type(), *this->GetContext().nodeAllocator));
                    for (const auto& candidate : classRecord->second.scope->functions)
                    {
                         if (candidate->Name() != "operator" + ast::ToString(operator_) ||
                             candidate->memberClassInfo == nullptr || candidate->isStatic)
                              continue;
                         const auto& member = candidate->memberFunctionInfo;
                         if ((leftClass->IsConst() && !member.isConst) ||
                             (leftClass->IsVolatile() && !member.isVolatile) ||
                             (member.refQualifier == abi::MemberRefQualifier::LValue && !left->IsLValue()) ||
                             (member.refQualifier == abi::MemberRefQualifier::RValue && left->IsLValue()))
                              continue;
                         const auto score = MatchFunction(candidate, arguments);
                         if (score == MatchingScore::NotMatching) continue;
                         std::size_t objectQualificationPenalty{};
                         if (!leftClass->IsConst() && member.isConst) ++objectQualificationPenalty;
                         if (!leftClass->IsVolatile() && member.isVolatile) ++objectQualificationPenalty;
                         if (!bestMember.has_value() || score > bestMember->argumentScore ||
                             (score == bestMember->argumentScore &&
                              objectQualificationPenalty < bestMember->objectQualificationPenalty))
                         {
                              bestMember = CompareByPriority::Candidate{
                                   .argumentScore = score,
                                   .objectQualificationPenalty = objectQualificationPenalty,
                                   .function = candidate,
                              };
                              memberAmbiguous = false;
                         }
                         else if (score == bestMember->argumentScore &&
                                  objectQualificationPenalty == bestMember->objectQualificationPenalty)
                         {
                              memberAmbiguous = true;
                         }
                    }
               }
          }

          const auto builtin = detail::SelectBuiltinArithmeticType(this->GetContext(), left, right);
          const auto memberCost = bestMember.has_value()
                                       ? std::optional<std::size_t>{std::numeric_limits<std::size_t>::max() -
                                                                    std::to_underlying(bestMember->argumentScore)}
                                       : std::nullopt;
          if (memberCost.has_value() && (!builtin.has_value() || *memberCost < builtin->cost))
          {
               if (memberAmbiguous)
               {
                    DiagnosticSink::Report(this->GetContext(),
                                           overloadDiagnostics::AmbiguousOverload(
                                                left->Type()->CastTo<typeSystem::ClassType>()->Info().DisplayName() +
                                                     "::operator" + ast::ToString(operator_),
                                                node.Source()));
                    return nullptr;
               }
               std::vector<Expression> arguments{};
               arguments.push_back(std::move(right));
               return ParseMemberOperatorCall("operator" + ast::ToString(operator_), std::move(left),
                                              std::move(arguments), node.Source());
          }
          if (builtin.has_value() && (!memberCost.has_value() || builtin->cost < *memberCost))
          {
               if (builtin->ambiguous)
               {
                    DiagnosticSink::Report(this->GetContext(),
                                           diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                                                "The built-in arithmetic operator has ambiguous user-defined "
                                                "conversions",
                                                node.Source()));
                    return nullptr;
               }
               auto operands = UsualArithmeticConversions(std::move(left), std::move(right));
               if (!operands.has_value()) return nullptr;
               if (operator_ == ast::Operator::Plus)
                    return std::make_unique<PRValue>(
                         operands->type,
                         std::unique_ptr<high::AdditionNode, IRDeleter>{
                              new (*this->GetContext().nodeAllocator) high::AdditionNode(
                                   std::move(operands->left), std::move(operands->right), node.Source())},
                         false);
               return std::make_unique<PRValue>(
                    operands->type,
                    std::unique_ptr<high::SubtractionNode, IRDeleter>{
                         new (*this->GetContext().nodeAllocator) high::SubtractionNode(
                              std::move(operands->left), std::move(operands->right), node.Source())},
                    false);
          }
          if (builtin.has_value() && memberCost.has_value() && builtin->cost == *memberCost)
          {
               DiagnosticSink::Report(
                    this->GetContext(),
                    diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                         "The overloaded and built-in arithmetic operators are ambiguous", node.Source()));
               return nullptr;
          }
     }

     if (typeSystem::IsClass(left->Type()))
     {
          if (operator_ == ast::Operator::Assignment)
          {
               const auto* classType = left->Type()->CastTo<typeSystem::ClassType>();
               const auto classRecord = this->GetContext().classTable->classes.find(classType->Info().id);
               if (classRecord != this->GetContext().classTable->classes.end() && classRecord->second.scope != nullptr)
               {
                    std::vector<Expression> arguments{};
                    arguments.push_back(std::move(right));
                    const bool hasViableMemberOverload = std::ranges::any_of(
                         classRecord->second.scope->functions,
                         [&](const std::shared_ptr<FunctionScope>& candidate)
                         {
                              if (candidate->Name() != "operator=" || candidate->memberClassInfo == nullptr ||
                                  candidate->isStatic ||
                                  MatchFunction(candidate, arguments) == MatchingScore::NotMatching)
                                   return false;
                              if ((classType->IsConst() && !candidate->memberFunctionInfo.isConst) ||
                                  (classType->IsVolatile() && !candidate->memberFunctionInfo.isVolatile) ||
                                  (candidate->memberFunctionInfo.refQualifier == abi::MemberRefQualifier::LValue &&
                                   !left->IsLValue()) ||
                                  (candidate->memberFunctionInfo.refQualifier == abi::MemberRefQualifier::RValue &&
                                   left->IsLValue()))
                                   return false;
                              return true;
                         });
                    if (hasViableMemberOverload)
                         return ParseMemberOperatorCall("operator=", std::move(left), std::move(arguments),
                                                        node.Source());
                    right = std::move(arguments.front());
               }
          }
          else
          {
               std::vector<Expression> arguments{};
               arguments.push_back(std::move(right));
               return ParseMemberOperatorCall("operator" + ast::ToString(operator_), std::move(left),
                                              std::move(arguments), node.Source());
          }
     }

     switch (operator_)
     {
     case ast::Operator::Plus:
     case ast::Operator::Minus:
          return this->ParseAdditiveExpression(std::move(left), operator_, std::move(right), node.Source());
     case ast::Operator::Asterisk:
     case ast::Operator::Percent:
     case ast::Operator::Solidus:
          return this->ParseMultiplicativeExpression(std::move(left), operator_, std::move(right), node.Source());
     case ast::Operator::LeftShift:
     case ast::Operator::RightShift:
          return ecpps::ir::IR::ParseShiftExpression(std::move(left), operator_, std::move(right), node.Source());
     case ast::Operator::Subscript:
          return this->ParseSubscriptExpression(std::move(left), std::move(right), node.Source());
     case ast::Operator::VerticalLine:
          return this->ParseBinaryOrExpression(std::move(left), std::move(right), node.Source());
     case ast::Operator::Ampersand:
          return this->ParseBinaryAndExpression(std::move(left), std::move(right), node.Source());
     case ast::Operator::CircumflexAccent:
          return this->ParseBinaryXorExpression(std::move(left), std::move(right), node.Source());
     case ast::Operator::Assignment:
          return this->ParseAssignmentExpression(std::move(left), std::move(right), node.Source());
     case ast::Operator::PlusAssign:
     case ast::Operator::MinusAssign:
     case ast::Operator::MultiplyAssign:
     case ast::Operator::DivideAssign:
     case ast::Operator::ModuloAssign:
     case ast::Operator::XorAssign:
     case ast::Operator::AndAssign:
     case ast::Operator::OrAssign:
     case ast::Operator::LeftShiftAssign:
     case ast::Operator::RightShiftAssign:
          return this->ParseCompoundAssignmentExpression(std::move(left), std::move(right), operator_, node.Source());
     case ast::Operator::EqualsSign:
     case ast::Operator::NotEqual:
     case ast::Operator::Less:
     case ast::Operator::LessEqual:
     case ast::Operator::Greater:
     case ast::Operator::GreaterEqual:
          return this->ParseRelationalExpression(std::move(left), operator_, std::move(right), node.Source());
     case ast::Operator::Comma:
     {
          [[maybe_unused]] const auto* discardedValue = LowerExpression(std::move(left), this->_built);
          return right;
     }
     default: throw TracedException(std::logic_error("Invalid binary operator"));
     }
}

Expression ecpps::ir::IR::ParseMemberCallExpression(const ast::CallOperatorNode& node,
                                                    const ast::BinaryOperatorNode& memberAccess)
{
     const auto* operatorId = dynamic_cast<const ast::OperatorFunctionId*>(memberAccess.Right().get());
     const auto* conversionId = dynamic_cast<const ast::ConversionFunctionId*>(memberAccess.Right().get());
     if (operatorId != nullptr || conversionId != nullptr)
     {
          auto object = ParseExpression(memberAccess.Left());
          if (object == nullptr) return nullptr;
          if (memberAccess.Value() == ast::Operator::Arrow)
          {
               const auto* pointerType = object->Type()->CastTo<typeSystem::PointerType>();
               if (pointerType == nullptr || !typeSystem::IsClass(pointerType->BaseType()))
               {
                    DiagnosticSink::Report(
                         this->GetContext(),
                         diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                              "The '->' member access requires a pointer to a class type", memberAccess.Source()));
                    return nullptr;
               }
               object = ParseDereferenceExpression(std::move(object), memberAccess.Source());
          }
          else if (memberAccess.Value() != ast::Operator::FullStop || !typeSystem::IsClass(object->Type()))
          {
               DiagnosticSink::Report(this->GetContext(),
                                      diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                                           "Explicit operator calls require a class object", memberAccess.Source()));
               return nullptr;
          }
          if (object == nullptr) return nullptr;

          std::vector<Expression> arguments = node.Arguments() |
                                              std::views::transform(
                                                   [this](const ast::NodePointer& argument)
                                                   {
                                                        return this->ParseExpression(argument);
                                                   }) |
                                              ecpps::detail::ToVector;
          if (std::ranges::any_of(arguments,
                                  [](const Expression& argument)
                                  {
                                       return argument == nullptr;
                                  }))
               return nullptr;
          const std::string name = conversionId != nullptr ? conversionId->ToString(0)
                                                           : "operator" + ast::ToString(operatorId->GetOperator());
          return ParseMemberOperatorCall(name, std::move(object), std::move(arguments), node.Source());
     }

     const auto* identifier = dynamic_cast<const ast::IdentifierNode*>(memberAccess.Right().get());
     const auto* templateId = dynamic_cast<const ast::SimpleTemplateIdNode*>(memberAccess.Right().get());
     const auto report = [&](std::string message, const Location& source) -> Expression
     {
          DiagnosticSink::Report(this->GetContext(), diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                                                          std::move(message), source));
          return nullptr;
     };
     if (identifier == nullptr && templateId == nullptr)
          return report("Expected a member function name after the member access operator", memberAccess.Source());
     const auto memberName = templateId != nullptr ? templateId->Value() : identifier->Value();
     const std::string memberNameString = memberName.Copy();
     const auto memberSource = memberAccess.Right()->Source();

     auto receiver = ParseExpression(memberAccess.Left());
     if (receiver == nullptr) return nullptr;
     const auto constObjectDeclaration = ExplicitConstLocalDeclaration(receiver, this->GetContext());

     typeSystem::NonowningTypePointer objectType = receiver->Type();
     Expression receiverPointer{};
     bool receiverIsLvalue = memberAccess.Value() == ast::Operator::Arrow;
     if (memberAccess.Value() == ast::Operator::Arrow)
     {
          const auto* pointerType = objectType->CastTo<typeSystem::PointerType>();
          if (pointerType == nullptr)
               return report("The '->' operator requires a pointer to a class type", memberAccess.Source());
          objectType = pointerType->BaseType();
          receiverPointer = std::move(receiver);
     }
     else if (memberAccess.Value() == ast::Operator::FullStop)
     {
          if (!typeSystem::IsClass(objectType))
               return report("Member function access requires a class object", memberAccess.Source());
          receiverIsLvalue = receiver->IsLValue();
          if (!receiver->IsGLValue())
               return report("A glvalue object is required to call a member function", memberAccess.Source());
          receiverPointer = ParseAddressOfExpression(std::move(receiver), memberAccess.Source());
          if (receiverPointer == nullptr) return nullptr;
     }
     else
     {
          return report("Expected '.' or '->' for member function access", memberAccess.Source());
     }

     const auto* pointerType = receiverPointer->Type()->CastTo<typeSystem::PointerType>();
     const auto* classType =
          pointerType != nullptr ? pointerType->BaseType()->CastTo<typeSystem::ClassType>() : nullptr;
     if (classType == nullptr)
          return report("Member function access requires a pointer to a class", memberAccess.Source());
     if (!RequireComplete(classType, memberAccess.Source(), "member function access")) return nullptr;

     for (const auto& field : classType->Info().fields)
          if (field.name == memberName)
          {
               const auto* fieldPointer = field.type->CastTo<typeSystem::PointerType>();
               if (fieldPointer == nullptr || fieldPointer->BaseType()->CastTo<typeSystem::FunctionType>() == nullptr)
                    break;
               auto callee = BuildMemberAccess(std::move(receiverPointer), classType->Info(), field, memberSource);
               if (callee == nullptr) return nullptr;
               return ParseIndirectCall(node, std::move(callee));
          }

     const auto classRecord = this->GetContext().classTable->classes.find(classType->Info().id);
     if (classRecord == this->GetContext().classTable->classes.end() || classRecord->second.scope == nullptr)
          return report(std::format("Member functions of '{}' are unavailable", classType->Info().DisplayName()),
                        memberSource);

     std::vector<Expression> arguments = node.Arguments() |
                                         std::views::transform(
                                              [this](const ast::NodePointer& argument)
                                              {
                                                   return this->ParseExpression(argument);
                                              }) |
                                         ecpps::detail::ToVector;
     if (std::ranges::any_of(arguments,
                             [](const Expression& argument)
                             {
                                  return argument == nullptr;
                             }))
          return nullptr;

     const auto* classScope = classRecord->second.scope;
     const auto& memberFunctions = classScope->functions;
     std::vector<std::shared_ptr<FunctionScope>> sameNameCandidates{};
     if (templateId == nullptr)
     {
          for (const auto& function : memberFunctions)
               if (function->Name() == memberName && function->memberClassInfo != nullptr)
                    sameNameCandidates.push_back(function);

          Context probe = this->GetContext();
          Diagnostics probeDiagnostics;
          probe.diagnostics = std::ref(probeDiagnostics);
          for (const auto& info : GetTypeContext().Templates())
          {
               const auto definition = probe.templateTable->definitionScopes.find(info.id);
               if (info.syntax == nullptr || definition == probe.templateTable->definitionScopes.end() ||
                   definition->second.empty() || &definition->second.back()->GetScope() != classScope)
                    continue;

               const auto* member = dynamic_cast<const ast::MemberDeclarationNode*>(info.syntax->Declaration().get());
               if (member == nullptr || member->Declarators().size() != 1) continue;
               const auto* name = detail::DeclaratorIdentifier(member->Declarators().front());
               if (name == nullptr || name->ToString(0) != memberName.View()) continue;

               const std::vector<ast::FunctionParameter>* parameters = nullptr;
               for (const ast::Declarator* declarator = &member->Declarators().front(); declarator != nullptr;
                    declarator = declarator->nested.get())
                    for (const auto& suffix : declarator->suffixes)
                         if (const auto* function = std::get_if<ast::ParametersAndQualifiers>(&suffix))
                         {
                              parameters = &function->parameters;
                              break;
                         }
               if (parameters == nullptr) continue;

               const auto deduced = this->DeduceFunctionTemplateArguments(info, *parameters, arguments);
               if (!deduced.has_value()) continue;
               const auto result = probe.TryInstantiate(info, *deduced, Context::InstantiationMode::DeclarationOnly);
               if (const auto* function = std::get_if<std::shared_ptr<FunctionScope>>(&result);
                   function != nullptr && *function != nullptr)
                    sameNameCandidates.push_back(*function);
          }
     }
     else
     {
          Context probe = this->GetContext();
          Diagnostics probeDiagnostics;
          probe.diagnostics = std::ref(probeDiagnostics);
          const auto& templates = GetTypeContext().Templates();
          for (const auto& info : templates)
          {
               const auto definition = probe.templateTable->definitionScopes.find(info.id);
               if (info.syntax == nullptr || definition == probe.templateTable->definitionScopes.end() ||
                   definition->second.empty() || &definition->second.back()->GetScope() != classScope)
                    continue;

               const auto* member = dynamic_cast<const ast::MemberDeclarationNode*>(info.syntax->Declaration().get());
               if (member == nullptr || member->Declarators().size() != 1) continue;

               const auto* name = detail::DeclaratorIdentifier(member->Declarators().front());
               if (name == nullptr || name->Value() != memberName) continue;

               const auto result =
                    probe.TryInstantiate(*templateId, info, true, Context::InstantiationMode::DeclarationOnly);

               if (const auto* function = std::get_if<std::shared_ptr<FunctionScope>>(&result);
                   function != nullptr && *function != nullptr)
                    sameNameCandidates.push_back(*function);
          }
     }

     std::vector<InheritedMemberLookup> inheritedMemberLookups{};
     std::vector<InheritedFunctionReceiver> inheritedFunctionReceivers{};

     if (!classScope->memberAccess.contains(memberNameString))
     {
          auto visitInheritedMembers = [&, this](const auto& self, const typeSystem::ClassInfo& current,
                                                 const std::size_t offset, const typeSystem::Access inheritedAccess)
          {
               const auto record = this->GetContext().classTable->classes.find(current.id);
               const auto* currentScope =
                    record != this->GetContext().classTable->classes.end() ? record->second.scope : nullptr;
               if (currentScope != nullptr && currentScope->memberAccess.contains(memberNameString))
               {
                    inheritedMemberLookups.push_back({
                         .owner = &current,
                         .scope = currentScope,
                         .offset = offset,
                         .inheritedAccess = inheritedAccess,
                    });
                    return;
               }
               std::ranges::for_each(current.bases,
                                     [&](const typeSystem::ClassBase& base)
                                     {
                                          self(self, GetTypeContext().Class(base.id), offset + base.offset,
                                               detail::EffectiveInheritedAccess(inheritedAccess, base.access));
                                     });
          };
          std::ranges::for_each(classType->Info().bases,
                                [&](const typeSystem::ClassBase& base)
                                {
                                     visitInheritedMembers(visitInheritedMembers, GetTypeContext().Class(base.id),
                                                           base.offset, base.access);
                                });

          if (inheritedMemberLookups.size() > 1)
               return report(std::format("Inherited member '{}' is ambiguous", memberNameString), memberSource);

          if (!inheritedMemberLookups.empty())
          {
               const auto& inheritedMember = inheritedMemberLookups.front();
               const auto inheritedField =
                    std::ranges::find(inheritedMember.owner->fields, memberNameString, &typeSystem::ClassField::name);
               if (inheritedField != inheritedMember.owner->fields.end())
               {
                    const auto* fieldPointer = inheritedField->type->CastTo<typeSystem::PointerType>();
                    if (fieldPointer != nullptr &&
                        fieldPointer->BaseType()->CastTo<typeSystem::FunctionType>() != nullptr)
                    {
                         const auto effectiveAccess =
                              detail::EffectiveInheritedAccess(inheritedMember.inheritedAccess, inheritedField->access);
                         if (!this->CanAccess(inheritedMember.owner->id, inheritedField->access) ||
                             !this->CanAccess(classType->Info().id, effectiveAccess))
                              return report(std::format("Member '{}' is not accessible", memberNameString),
                                            memberSource);

                         const auto* baseType = GetTypeContext().Get(TypeRequest{
                              .kind = TypeKind::Compound,
                              .data = ClassRequest{.id = inheritedMember.owner->id},
                         });
                         const auto* qualifiedBaseType = AddQualifiers(baseType, classType->qualifiers());
                         const auto* sizeType = GetTypeContext().Get(TypeRequest{
                              .kind = TypeKind::Fundamental,
                              .data = PlatformIntegerRequest{.kind = PlatformIntegerKind::Size},
                         });
                         auto offsetValue =
                              std::make_unique<PRValue>(sizeType,
                                                        std::unique_ptr<IntegralNode, IRDeleter>{
                                                             new (*this->GetContext().nodeAllocator)
                                                                  IntegralNode(inheritedMember.offset, memberSource)},
                                                        true);
                         auto adjustedReceiver = std::make_unique<PRValue>(
                              PointerTo(qualifiedBaseType),
                              std::unique_ptr<high::AdditionNode, IRDeleter>{
                                   new (*this->GetContext().nodeAllocator) high::AdditionNode(
                                        std::move(receiverPointer), std::move(offsetValue), memberSource)},
                              false);
                         auto callee = BuildMemberAccess(std::move(adjustedReceiver), *inheritedMember.owner,
                                                         *inheritedField, memberSource);
                         if (callee == nullptr) return nullptr;
                         return ParseIndirectCall(node, std::move(callee));
                    }
               }

               const auto addInheritedCandidate = [&](const std::shared_ptr<FunctionScope>& function)
               {
                    if (function == nullptr || function->memberClassInfo == nullptr) return;
                    sameNameCandidates.push_back(function);
                    inheritedFunctionReceivers.push_back({
                         .function = function.get(),
                         .baseId = inheritedMember.owner->id,
                         .offset = inheritedMember.offset,
                         .effectiveAccess =
                              detail::EffectiveInheritedAccess(inheritedMember.inheritedAccess, function->memberAccess),
                    });
               };
               std::ranges::for_each(inheritedMember.scope->functions |
                                          std::views::filter(
                                               [&](const std::shared_ptr<FunctionScope>& function)
                                               {
                                                    return function->Name() == memberName;
                                               }),
                                     addInheritedCandidate);

               Context probe = this->GetContext();
               Diagnostics probeDiagnostics;
               probe.diagnostics = std::ref(probeDiagnostics);
               auto inheritedFunctionTemplates =
                    GetTypeContext().Templates() |
                    std::views::filter(
                         [&](const typeSystem::TemplateInfo& info)
                         {
                              const auto definition = probe.templateTable->definitionScopes.find(info.id);
                              return info.syntax != nullptr &&
                                     definition != probe.templateTable->definitionScopes.end() &&
                                     !definition->second.empty() &&
                                     &definition->second.back()->GetScope() == inheritedMember.scope;
                         });

               std::ranges::for_each(
                    inheritedFunctionTemplates,
                    [&](const typeSystem::TemplateInfo& info)
                    {
                         const auto* member =
                              dynamic_cast<const ast::MemberDeclarationNode*>(info.syntax->Declaration().get());
                         if (member == nullptr || member->Declarators().size() != 1) return;
                         const auto* name = detail::DeclaratorIdentifier(member->Declarators().front());
                         if (name == nullptr || name->ToString(0) != memberName.View()) return;

                         if (templateId != nullptr)
                         {
                              const auto result = probe.TryInstantiate(*templateId, info, true,
                                                                       Context::InstantiationMode::DeclarationOnly);
                              if (const auto* function = std::get_if<std::shared_ptr<FunctionScope>>(&result);
                                  function != nullptr && *function != nullptr)
                                   addInheritedCandidate(*function);
                              return;
                         }

                         const auto findFunctionParameters =
                              [&](const auto& self,
                                  const ast::Declarator* declarator) -> const std::vector<ast::FunctionParameter>*
                         {
                              if (declarator == nullptr) return nullptr;
                              const auto suffix = std::ranges::find_if(
                                   declarator->suffixes,
                                   [](const ast::DeclaratorSuffix& candidate)
                                   {
                                        return std::holds_alternative<ast::ParametersAndQualifiers>(candidate);
                                   });
                              if (suffix != declarator->suffixes.end())
                                   return &std::get<ast::ParametersAndQualifiers>(*suffix).parameters;
                              return self(self, declarator->nested.get());
                         };
                         const auto* parameters =
                              findFunctionParameters(findFunctionParameters, &member->Declarators().front());
                         if (parameters == nullptr) return;

                         const auto deduced = this->DeduceFunctionTemplateArguments(info, *parameters, arguments);
                         if (!deduced.has_value()) return;

                         const auto result =
                              probe.TryInstantiate(info, *deduced, Context::InstantiationMode::DeclarationOnly);

                         if (const auto* function = std::get_if<std::shared_ptr<FunctionScope>>(&result);
                             function != nullptr && *function != nullptr)
                              addInheritedCandidate(*function);
                    });
          }
     }

     const auto inheritedReceiverFor = [&](const std::shared_ptr<FunctionScope>& function)
     {
          return std::ranges::find(inheritedFunctionReceivers, function.get(), &InheritedFunctionReceiver::function);
     };
     const auto isCandidateAccessible = [&](const std::shared_ptr<FunctionScope>& function)
     {
          if (!this->CanAccess(function->memberClassInfo->id, function->memberAccess)) return false;
          const auto inherited = inheritedReceiverFor(function);
          return inherited == inheritedFunctionReceivers.end() ||
                 this->CanAccess(classType->Info().id, inherited->effectiveAccess);
     };

     const auto receiverFailuresFor = [&](const std::shared_ptr<FunctionScope>& function)
     {
          std::vector<std::string> failures{};
          if (function->isStatic) return failures;

          if (classType->IsConst() && !function->memberFunctionInfo.isConst)
               failures.emplace_back(
                    "The implied object argument is const-qualified, but the implicit object parameter is not "
                    "const-qualified");
          if (classType->IsVolatile() && !function->memberFunctionInfo.isVolatile)
               failures.emplace_back(
                    "The implied object argument is volatile-qualified, but the implicit object parameter is not "
                    "volatile-qualified");
          if (function->memberFunctionInfo.refQualifier == abi::MemberRefQualifier::LValue && !receiverIsLvalue)
               failures.emplace_back(
                    "The implied object argument is an rvalue, but the implicit object parameter is an lvalue "
                    "reference");
          if (function->memberFunctionInfo.refQualifier == abi::MemberRefQualifier::RValue && receiverIsLvalue)
               failures.emplace_back(
                    "The implied object argument is an lvalue, but the implicit object parameter is an rvalue "
                    "reference");
          return failures;
     };

     const auto selectedAfterRemovingConst = [&](const std::shared_ptr<FunctionScope>& expected)
     {
          const auto [best, ambiguous] = SelectUniqueBest(
               sameNameCandidates,
               [&](const std::shared_ptr<FunctionScope>& candidate)
                    -> std::optional<std::tuple<MatchingScore, std::size_t>>
               {
                    const auto editedArguments =
                         MakeSuggestionArgumentProbes(candidate->parameters, arguments, constObjectDeclaration,
                                                      this->GetContext(), GetTypeContext());
                    if (!editedArguments.has_value()) return std::nullopt;
                    const auto& member = candidate->memberFunctionInfo;
                    if (!candidate->isStatic &&
                        ((classType->IsVolatile() && !member.isVolatile) ||
                         (member.refQualifier == abi::MemberRefQualifier::LValue && !receiverIsLvalue) ||
                         (member.refQualifier == abi::MemberRefQualifier::RValue && receiverIsLvalue)))
                         return std::nullopt;

                    const auto score = MatchFunction(candidate, *editedArguments);
                    if (score == MatchingScore::NotMatching) return std::nullopt;
                    const std::size_t qualificationPenalty =
                         candidate->isStatic
                              ? 0
                              : static_cast<std::size_t>(member.isConst) +
                                     static_cast<std::size_t>(!classType->IsVolatile() && member.isVolatile);
                    return std::tuple{score, std::numeric_limits<std::size_t>::max() - qualificationPenalty};
               });
          return best.has_value() && !ambiguous && best->first == expected && !expected->isDeleted &&
                 isCandidateAccessible(expected) && expected->returnType != nullptr &&
                 expected->returnType->IsComplete() &&
                 std::ranges::all_of(expected->parameters,
                                     [](const FunctionScope::Parameter& parameter)
                                     {
                                          return parameter.type != nullptr && parameter.type->IsComplete();
                                     });
     };

     const auto accessName = [](const typeSystem::Access access)
     {
          switch (access)
          {
          case typeSystem::Access::Public: return std::string{"public"};
          case typeSystem::Access::Protected: return std::string{"protected"};
          case typeSystem::Access::Private: return std::string{"private"};
          }
          return std::string{"inaccessible"};
     };

     const auto makeCandidateDiagnostic = [&](const std::shared_ptr<FunctionScope>& function,
                                              const bool includeArgumentFailures, const bool includeReceiverFailures,
                                              const ecpps::ir::detail::CandidateFailureInfo* failureInfo)
     {
          OverloadCandidateDiagnostic candidate{
               .signature = FormatFunctionSignature(function),
               .source = function->source,
          };
          if (includeArgumentFailures)
          {
               const auto calculatedFailureInfo = failureInfo == nullptr ? AnalyseCandidateFailure(function, arguments)
                                                                         : ecpps::ir::detail::CandidateFailureInfo{};
               const auto& parameterFailures =
                    failureInfo == nullptr ? calculatedFailureInfo.parameterFailures : failureInfo->parameterFailures;
               for (const auto& [argumentIndex, failure] : parameterFailures)
               {
                    Location failureSource = memberSource;
                    if (std::cmp_not_equal(argumentIndex, -1) && argumentIndex > 0 &&
                        argumentIndex <= node.Arguments().Size())
                         failureSource = node.Arguments()[argumentIndex - 1]->Source();
                    std::optional<std::string> followup{};
                    if (std::cmp_not_equal(argumentIndex, -1) && argumentIndex > 0 &&
                        argumentIndex <= arguments.size() && argumentIndex <= function->parameters.size())
                    {
                         const auto& argument = arguments[argumentIndex - 1];
                         const auto& parameter = function->parameters[argumentIndex - 1];
                         if (argument != nullptr &&
                             (typeSystem::IsPointer(argument->Type()) || typeSystem::IsArray(argument->Type())) &&
                             !typeSystem::IsPointer(parameter.type) && !typeSystem::IsArray(parameter.type))
                              followup = "Did you mean to dereference the argument?";
                    }
                    candidate.details.push_back(OverloadCandidateDetail{
                         .message = failure,
                         .source = failureSource,
                         .followup = std::move(followup),
                    });
               }
          }
          if (includeReceiverFailures)
               for (const auto& failure : receiverFailuresFor(function))
               {
                    candidate.details.push_back(
                         OverloadCandidateDetail{.message = failure, .source = memberAccess.Left()->Source()});
                    if (failure == "The implied object argument is const-qualified, but the implicit object parameter "
                                   "is not const-qualified" &&
                        constObjectDeclaration.has_value() && selectedAfterRemovingConst(function))
                         candidate.details.push_back(OverloadCandidateDetail{
                              .message = "The implied object argument is declared const here",
                              .source = constObjectDeclaration->second,
                              .followup = "Suggestion: remove const from this declaration",
                         });
               }

          if (!this->CanAccess(function->memberClassInfo->id, function->memberAccess))
               candidate.access = accessName(function->memberAccess);
          else if (const auto inherited = inheritedReceiverFor(function);
                   inherited != inheritedFunctionReceivers.end() &&
                   !this->CanAccess(classType->Info().id, inherited->effectiveAccess))
               candidate.access = accessName(inherited->effectiveAccess);

          candidate.isDeleted = function->isDeleted;
          return candidate;
     };

     using FunctionCandidate = CompareByPriority::Candidate;
     std::vector<FunctionCandidate> candidates{};
     for (const auto& candidate : sameNameCandidates)
     {
          std::size_t objectQualificationPenalty{};
          const auto receiverFailures = receiverFailuresFor(candidate);
          if (!candidate->isStatic)
          {
               if (!receiverFailures.empty()) continue;
               if (!classType->IsConst() && candidate->memberFunctionInfo.isConst) objectQualificationPenalty++;
               if (!classType->IsVolatile() && candidate->memberFunctionInfo.isVolatile) objectQualificationPenalty++;
          }
          std::vector<std::size_t> argumentCosts{};
          const auto matchScore = MatchFunction(candidate, arguments, &argumentCosts);
          if (!matchScore) continue;
          candidates.push_back({
               .argumentScore = matchScore,
               .objectQualificationPenalty = objectQualificationPenalty,
               .argumentCosts = std::move(argumentCosts),
               .function = candidate,
          });
     }

     const auto collectSimilarMembers = [&]
     {
          std::vector<OverloadSimilarName> suggestions{};
          const std::size_t maximumDistance = std::max<std::size_t>(3, memberName.length() / 3);

          for (const auto& function : memberFunctions)
          {
               if (function->Name() == memberName || function->memberClassInfo == nullptr) continue;
               const auto functionName = function->Name().value_or("__unknown");
               const auto distance = LevenshteinDistance(memberName.View(), functionName, maximumDistance);
               if (distance == 0 || distance > maximumDistance) continue;

               auto suggestion = std::ranges::find(suggestions, functionName, &OverloadSimilarName::name);
               if (suggestion == suggestions.end())
               {
                    suggestions.push_back(OverloadSimilarName{
                         .name = functionName,
                         .source = function->source,
                         .distance = distance,
                         .argumentFailureCount = std::numeric_limits<std::size_t>::max(),
                    });
                    suggestion = std::prev(suggestions.end());
               }
               const auto match = MatchFunction(function, arguments);
               const auto failureInfo = AnalyseCandidateFailure(function, arguments);
               const auto failures = failureInfo.parameterFailures.size();
               suggestion->acceptsArguments = suggestion->acceptsArguments || static_cast<bool>(match);
               suggestion->argumentFailureCount = std::min(suggestion->argumentFailureCount, failures);
               suggestion->candidates.push_back(makeCandidateDiagnostic(function, true, true, &failureInfo));
          }

          for (const auto& field : classType->Info().fields)
          {
               if (field.name.empty() || field.name == memberName) continue;
               const auto distance = LevenshteinDistance(memberName.View(), field.name, maximumDistance);
               if (distance == 0 || distance > maximumDistance) continue;

               auto suggestion = std::ranges::find(suggestions, field.name, &OverloadSimilarName::name);
               if (suggestion == suggestions.end())
                    suggestions.push_back(OverloadSimilarName{
                         .name = field.name,
                         .source = field.source,
                         .distance = distance,
                         .argumentFailureCount = std::numeric_limits<std::size_t>::max(),
                         .isDataMember = true,
                    });
               else
                    suggestion->isDataMember = true;
          }

          std::ranges::sort(suggestions,
                            [](const OverloadSimilarName& left, const OverloadSimilarName& right)
                            {
                                 if (left.acceptsArguments != right.acceptsArguments)
                                      return left.acceptsArguments > right.acceptsArguments;
                                 if (left.distance != right.distance) return left.distance < right.distance;
                                 if (left.argumentFailureCount != right.argumentFailureCount)
                                      return left.argumentFailureCount < right.argumentFailureCount;
                                 return left.name < right.name;
                            });
          return suggestions;
     };

     if (candidates.empty())
     {
          auto similarMembers = collectSimilarMembers();
          if (sameNameCandidates.empty())
          {
               const auto dataMember =
                    std::ranges::find(classType->Info().fields, memberName.View(), &typeSystem::ClassField::name);
               std::optional<Location> dataMemberSource{};
               if (dataMember != classType->Info().fields.end()) dataMemberSource = dataMember->source;
               DiagnosticSink::Report(this->GetContext(), ecpps::ir::overloadDiagnostics::MissingMember(
                                                               classType->Info().DisplayName(), memberName.Copy(),
                                                               memberSource, dataMemberSource, similarMembers));
          }
          else
          {
               std::vector<OverloadCandidateDiagnostic> candidateDiagnostics{};
               candidateDiagnostics.reserve(sameNameCandidates.size());
               for (const auto& candidate : sameNameCandidates)
                    candidateDiagnostics.push_back(makeCandidateDiagnostic(candidate, true, true, nullptr));
               DiagnosticSink::Report(this->GetContext(),
                                      ecpps::ir::overloadDiagnostics::NoMatchingOverload(
                                           classType->Info().DisplayName() + "::" + memberName.Copy(), memberSource,
                                           candidateDiagnostics, similarMembers, SimilarNamesKind::Members));
          }
          return nullptr;
     }

     const auto* bestCandidate = SelectBestFunctionCandidate(candidates);
     if (bestCandidate == nullptr)
     {
          std::vector<OverloadCandidateDiagnostic> candidateDiagnostics{};
          candidateDiagnostics.reserve(candidates.size());
          for (const auto& viable : candidates)
               candidateDiagnostics.push_back(makeCandidateDiagnostic(viable.function, false, false, nullptr));
          DiagnosticSink::Report(this->GetContext(), ecpps::ir::overloadDiagnostics::AmbiguousOverload(
                                                          classType->Info().DisplayName() + "::" + memberName.Copy(),
                                                          memberSource, candidateDiagnostics));
          return nullptr;
     }

     const auto& candidate = bestCandidate->function;
     const bool isAccessible = isCandidateAccessible(candidate);
     if (!isAccessible || candidate->isDeleted)
     {
          auto candidateDiagnostic = makeCandidateDiagnostic(candidate, false, false, nullptr);
          DiagnosticSink::Report(this->GetContext(), ecpps::ir::overloadDiagnostics::SelectedOverloadFailure(
                                                          candidateDiagnostic.signature, memberSource, !isAccessible,
                                                          candidate->isDeleted, candidateDiagnostic));
          return nullptr;
     }
     if (!RequireComplete(candidate->returnType, node.Source(), "a member function call")) return nullptr;
     for (const auto& parameter : candidate->parameters)
          if (!RequireComplete(parameter.type, node.Source(), "a member function call")) return nullptr;

     if (candidate->templateId != typeSystem::InvalidTemplateId)
     {
          const auto& info = GetTypeContext().Template(candidate->templateId);
          if (templateId != nullptr)
          {
               const auto result =
                    this->GetContext().TryInstantiate(*templateId, info, true, Context::InstantiationMode::Definition);
               if (std::holds_alternative<std::monostate>(result)) return nullptr;
          }
          else
          {
               const auto specialisation =
                    std::ranges::find_if(this->GetContext().templateTable->specialisations,
                                         [&](const auto& entry)
                                         {
                                              const auto* function =
                                                   std::get_if<std::shared_ptr<FunctionScope>>(&entry.result);
                                              return entry.templateId == candidate->templateId && function != nullptr &&
                                                     *function == candidate;
                                         });
               if (specialisation == this->GetContext().templateTable->specialisations.end()) return nullptr;
               const auto result = this->GetContext().TryInstantiate(
                    GetTypeContext().Template(candidate->templateId), specialisation->arguments,
                    Context::InstantiationMode::Definition, memberSource);
               if (std::holds_alternative<std::monostate>(result)) return nullptr;
          }
     }

     std::vector<Expression> evaluatedArguments{};
     evaluatedArguments.reserve(arguments.size() + static_cast<std::size_t>(!candidate->isStatic));
     if (candidate->isStatic)
     {
          [[maybe_unused]] const auto* evaluatedReceiver = LowerExpression(std::move(receiverPointer), this->_built);
     }
     else
     {
          auto adjustedReceiver = std::move(receiverPointer);
          if (const auto inherited = inheritedReceiverFor(candidate); inherited != inheritedFunctionReceivers.end())
          {
               const auto* baseType = GetTypeContext().Get(TypeRequest{
                    .kind = TypeKind::Compound,
                    .data = ClassRequest{.id = inherited->baseId},
               });
               const auto* qualifiedBaseType = AddQualifiers(baseType, classType->qualifiers());
               const auto* sizeType = GetTypeContext().Get(TypeRequest{
                    .kind = TypeKind::Fundamental,
                    .data = PlatformIntegerRequest{.kind = PlatformIntegerKind::Size},
               });
               auto offsetValue = std::make_unique<PRValue>(
                    sizeType,
                    std::unique_ptr<IntegralNode, IRDeleter>{new (*this->GetContext().nodeAllocator)
                                                                  IntegralNode(inherited->offset, memberSource)},
                    true);
               adjustedReceiver = std::make_unique<PRValue>(
                    PointerTo(qualifiedBaseType),
                    std::unique_ptr<high::AdditionNode, IRDeleter>{
                         new (*this->GetContext().nodeAllocator)
                              high::AdditionNode(std::move(adjustedReceiver), std::move(offsetValue), memberSource)},
                    false);
          }
          evaluatedArguments.push_back(std::move(adjustedReceiver));
     }
     ecpps::detail::ForEachIndexed(
          arguments,
          [&](const std::size_t index, Expression& argument)
          {
               evaluatedArguments.push_back(PrepareByValueArgument(
                    std::move(argument), candidate->parameters[index].type, node.Arguments()[index]->Source()));
          });

     auto call = std::unique_ptr<FunctionCallNode, IRDeleter>{new (*this->GetContext().nodeAllocator) FunctionCallNode(
          candidate, std::move(evaluatedArguments), node.Source())};
     return BuildFunctionCallResult(candidate->returnType, std::move(call), node.Source());
}

Expression ecpps::ir::IR::ParseMemberOperatorCall(const std::string_view name, Expression object,
                                                  std::vector<Expression> arguments, const Location& source)
{
     const auto report = [&](std::string message) -> Expression
     {
          DiagnosticSink::Report(this->GetContext(), diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                                                          std::move(message), source));
          return nullptr;
     };
     if (object == nullptr) return nullptr;
     const auto constObjectDeclaration = ExplicitConstLocalDeclaration(object, this->GetContext());
     if (!typeSystem::IsClass(object->Type()))
          return report(std::format("Member operator{} requires a class object", name));

     const auto* classType = object->Type()->CastTo<typeSystem::ClassType>();
     if (classType == nullptr) return report(std::format("Member operator{} requires a class object", name));
     if (!RequireComplete(classType, source, "member operator access")) return nullptr;

     const auto classRecord = this->GetContext().classTable->classes.find(classType->Info().id);
     if (classRecord == this->GetContext().classTable->classes.end() || classRecord->second.scope == nullptr)
          return report(std::format("Member operators of '{}' are unavailable", classType->Info().DisplayName()));

     const bool receiverIsLvalue = object->IsLValue();
     using FunctionCandidate = CompareByPriority::Candidate;
     std::vector<FunctionCandidate> candidates{};
     std::vector<std::shared_ptr<FunctionScope>> sameNameCandidates{};
     const auto receiverFailuresFor = [&](const std::shared_ptr<FunctionScope>& candidate)
     {
          std::vector<std::string> failures{};
          if (candidate->isStatic) return failures;
          if (classType->IsConst() && !candidate->memberFunctionInfo.isConst)
               failures.emplace_back(
                    "The implied object argument is const-qualified, but the implicit object parameter is not "
                    "const-qualified");
          if (classType->IsVolatile() && !candidate->memberFunctionInfo.isVolatile)
               failures.emplace_back(
                    "The implied object argument is volatile-qualified, but the implicit object parameter is not "
                    "volatile-qualified");
          if (candidate->memberFunctionInfo.refQualifier == abi::MemberRefQualifier::LValue && !receiverIsLvalue)
               failures.emplace_back(
                    "The implied object argument is an rvalue, but the implicit object parameter is an lvalue "
                    "reference");
          if (candidate->memberFunctionInfo.refQualifier == abi::MemberRefQualifier::RValue && receiverIsLvalue)
               failures.emplace_back(
                    "The implied object argument is an lvalue, but the implicit object parameter is an rvalue "
                    "reference");
          return failures;
     };
     const auto selectedAfterRemovingConst = [&](const std::shared_ptr<FunctionScope>& expected)
     {
          const auto [best, ambiguous] = SelectUniqueBest(
               sameNameCandidates,
               [&](const std::shared_ptr<FunctionScope>& candidate)
                    -> std::optional<std::tuple<MatchingScore, std::size_t>>
               {
                    const auto editedArguments =
                         MakeSuggestionArgumentProbes(candidate->parameters, arguments, constObjectDeclaration,
                                                      this->GetContext(), GetTypeContext());
                    if (!editedArguments.has_value()) return std::nullopt;
                    const auto& member = candidate->memberFunctionInfo;
                    if (!candidate->isStatic &&
                        ((classType->IsVolatile() && !member.isVolatile) ||
                         (member.refQualifier == abi::MemberRefQualifier::LValue && !receiverIsLvalue) ||
                         (member.refQualifier == abi::MemberRefQualifier::RValue && receiverIsLvalue)))
                         return std::nullopt;

                    const auto score = MatchFunction(candidate, *editedArguments);
                    if (score == MatchingScore::NotMatching) return std::nullopt;
                    const std::size_t qualificationPenalty =
                         candidate->isStatic
                              ? 0
                              : static_cast<std::size_t>(member.isConst) +
                                     static_cast<std::size_t>(!classType->IsVolatile() && member.isVolatile);
                    return std::tuple{score, std::numeric_limits<std::size_t>::max() - qualificationPenalty};
               });
          if (!best.has_value() || ambiguous || best->first != expected || expected->isDeleted ||
              !this->CanAccess(expected->memberClassInfo->id, expected->memberAccess) ||
              expected->returnType == nullptr || !expected->returnType->IsComplete() ||
              !std::ranges::all_of(expected->parameters,
                                   [](const FunctionScope::Parameter& parameter)
                                   {
                                        return parameter.type != nullptr && parameter.type->IsComplete();
                                   }))
               return false;

          const auto editedArguments = MakeSuggestionArgumentProbes(
               expected->parameters, arguments, constObjectDeclaration, this->GetContext(), GetTypeContext());
          if (!editedArguments.has_value()) return false;
          if ((name == "operator+" || name == "operator-") && editedArguments->size() == 1)
          {
               const auto* unqualifiedType = RemoveConstFromClassType(classType, GetTypeContext());
               auto objectProbe = MakeExpressionProbe(object, unqualifiedType, *this->GetContext().nodeAllocator);
               if (detail::SelectBuiltinArithmeticType(this->GetContext(), objectProbe, editedArguments->front())
                        .has_value())
                    return false;
          }
          return true;
     };
     const auto makeCandidateDiagnostic = [&](const std::shared_ptr<FunctionScope>& candidate)
     {
          OverloadCandidateDiagnostic diagnostic{
               .signature = FormatFunctionSignature(candidate),
               .source = candidate->source,
               .isDeleted = candidate->isDeleted,
          };
          const auto matchedCount = std::min(arguments.size(), candidate->parameters.size());
          for (std::size_t index = 0; index < matchedCount; index++)
          {
               const auto& argument = arguments[index];
               const auto& parameter = candidate->parameters[index];
               if (argument != nullptr && !ConstructorArgumentCost(parameter.type, argument).has_value())
               {
                    const auto* referenceType = parameter.type->CastTo<typeSystem::ReferenceType>();
                    diagnostic.details.push_back(OverloadCandidateDetail{
                         .message = std::format(
                              "Argument {} of type '{}' cannot {} parameter '{}' of type '{}'", index + 1,
                              argument->Type()->Name(), referenceType != nullptr ? "bind to" : "convert to",
                              parameter.name.empty() ? "<unnamed>" : parameter.name, parameter.type->Name()),
                         .source = argument->Value()->Source(),
                    });
               }
          }
          if (arguments.size() < candidate->parameters.size())
          {
               auto requiredCount = candidate->parameters.size();
               while (requiredCount > 0 && candidate->parameters[requiredCount - 1].hasDefaultArgument) --requiredCount;
               if (arguments.size() < requiredCount)
                    diagnostic.details.push_back(OverloadCandidateDetail{
                         .message = std::format("Expected at least {} argument{}, got {}", requiredCount,
                                                requiredCount == 1 ? "" : "s", arguments.size()),
                         .source = source,
                    });
          }
          if (arguments.size() > candidate->parameters.size() && !candidate->isVariadic)
               for (std::size_t index = candidate->parameters.size(); index < arguments.size(); index++)
                    diagnostic.details.push_back(OverloadCandidateDetail{
                         .message = std::format("Argument {} has no corresponding parameter", index + 1),
                         .source = arguments[index] != nullptr ? arguments[index]->Value()->Source() : source,
                    });
          for (const auto& failure : receiverFailuresFor(candidate))
          {
               diagnostic.details.push_back(OverloadCandidateDetail{.message = failure, .source = source});
               if (failure == "The implied object argument is const-qualified, but the implicit object parameter "
                              "is not const-qualified" &&
                   constObjectDeclaration.has_value() && selectedAfterRemovingConst(candidate))
                    diagnostic.details.push_back(OverloadCandidateDetail{
                         .message = "The implied object argument is declared const here",
                         .source = constObjectDeclaration->second,
                         .followup = "Suggestion: remove const from this declaration",
                    });
          }
          if (!this->CanAccess(candidate->memberClassInfo->id, candidate->memberAccess))
          {
               switch (candidate->memberAccess)
               {
               case typeSystem::Access::Public: diagnostic.access = "public"; break;
               case typeSystem::Access::Protected: diagnostic.access = "protected"; break;
               case typeSystem::Access::Private: diagnostic.access = "private"; break;
               }
          }
          return diagnostic;
     };
     for (const auto& candidate : classRecord->second.scope->functions)
     {
          if (candidate->Name() != name || candidate->memberClassInfo == nullptr) continue;
          sameNameCandidates.push_back(candidate);
          std::size_t objectQualificationPenalty{};
          if (!candidate->isStatic)
          {
               if (!receiverFailuresFor(candidate).empty()) continue;
               if (!classType->IsConst() && candidate->memberFunctionInfo.isConst) objectQualificationPenalty++;
               if (!classType->IsVolatile() && candidate->memberFunctionInfo.isVolatile) objectQualificationPenalty++;
          }
          std::vector<std::size_t> argumentCosts{};
          const auto score = MatchFunction(candidate, arguments, &argumentCosts);
          if (score != MatchingScore::NotMatching)
               candidates.push_back({
                    .argumentScore = score,
                    .objectQualificationPenalty = objectQualificationPenalty,
                    .argumentCosts = std::move(argumentCosts),
                    .function = candidate,
               });
     }

     std::vector<OverloadCandidateDiagnostic> candidateDiagnostics{};
     candidateDiagnostics.reserve(sameNameCandidates.size());
     for (const auto& candidate : sameNameCandidates)
          candidateDiagnostics.push_back(makeCandidateDiagnostic(candidate));
     if (candidates.empty())
     {
          if (sameNameCandidates.empty())
               DiagnosticSink::Report(this->GetContext(), ecpps::ir::overloadDiagnostics::MissingMember(
                                                               classType->Info().DisplayName(), std::string{name},
                                                               source, std::nullopt, {}));
          else
               DiagnosticSink::Report(this->GetContext(),
                                      ecpps::ir::overloadDiagnostics::NoMatchingOverload(
                                           classType->Info().DisplayName() + "::" + std::string{name}, source,
                                           candidateDiagnostics, {}, SimilarNamesKind::Members));
          return nullptr;
     }

     const auto* bestCandidate = SelectBestFunctionCandidate(candidates);
     if (bestCandidate == nullptr)
     {
          candidateDiagnostics.clear();
          for (const auto& viable : candidates)
               candidateDiagnostics.push_back(OverloadCandidateDiagnostic{
                    .signature = FormatFunctionSignature(viable.function),
                    .source = viable.function->source,
               });
          DiagnosticSink::Report(this->GetContext(), ecpps::ir::overloadDiagnostics::AmbiguousOverload(
                                                          classType->Info().DisplayName() + "::" + std::string{name},
                                                          source, candidateDiagnostics));
          return nullptr;
     }

     const auto& candidate = bestCandidate->function;
     const bool isAccessible = this->CanAccess(candidate->memberClassInfo->id, candidate->memberAccess);
     if (!isAccessible || candidate->isDeleted)
     {
          const auto diagnosticCandidate = OverloadCandidateDiagnostic{
               .signature = FormatFunctionSignature(candidate),
               .source = candidate->source,
               .isDeleted = candidate->isDeleted,
          };
          DiagnosticSink::Report(this->GetContext(), ecpps::ir::overloadDiagnostics::SelectedOverloadFailure(
                                                          diagnosticCandidate.signature, source, !isAccessible,
                                                          candidate->isDeleted, diagnosticCandidate));
          return nullptr;
     }
     if (arguments.size() < candidate->parameters.size())
     {
          DiagnosticSink::Report(this->GetContext(),
                                 diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                                      std::format("Default arguments for {} are not supported yet", name), source));
          return nullptr;
     }
     if (arguments.size() > candidate->parameters.size())
     {
          DiagnosticSink::Report(this->GetContext(),
                                 diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                                      std::format("Variadic arguments for {} are not supported yet", name), source));
          return nullptr;
     }
     if (!RequireComplete(candidate->returnType, source, "a member operator call")) return nullptr;
     for (const auto& parameter : candidate->parameters)
          if (!RequireComplete(parameter.type, source, "a member operator call")) return nullptr;

     std::vector<Expression> evaluatedArguments{};
     evaluatedArguments.reserve(arguments.size() + static_cast<std::size_t>(!candidate->isStatic));
     if (candidate->isStatic)
     {
          [[maybe_unused]] const auto* evaluatedObject = LowerExpression(std::move(object), this->_built);
     }
     else
     {
          Expression objectPointer{};
          if (object->IsGLValue())
          {
               objectPointer = ParseAddressOfExpression(std::move(object), source);
          }
          else
          {
               const auto* objectType = object->Type();
               const auto* objectStorage = LowerExpression(std::move(object), this->_built);
               if (objectStorage == nullptr) return nullptr;
               auto materialisedObject = std::make_unique<LValue>(
                    objectType,
                    std::unique_ptr<SSARegisterReferenceNode, IRDeleter>{
                         new (*this->GetContext().nodeAllocator) SSARegisterReferenceNode(objectStorage, source)},
                    false);
               objectPointer = ParseAddressOfExpression(std::move(materialisedObject), source);
          }
          if (objectPointer == nullptr) return nullptr;
          evaluatedArguments.push_back(std::move(objectPointer));
     }
     for (std::size_t index = 0; index < arguments.size(); index++)
          evaluatedArguments.push_back(
               PrepareByValueArgument(std::move(arguments[index]), candidate->parameters[index].type, source));
     if (std::ranges::any_of(evaluatedArguments,
                             [](const Expression& argument)
                             {
                                  return argument == nullptr;
                             }))
          return nullptr;

     auto call = std::unique_ptr<FunctionCallNode, IRDeleter>{
          new (*this->GetContext().nodeAllocator) FunctionCallNode(candidate, std::move(evaluatedArguments), source)};
     return BuildFunctionCallResult(candidate->returnType, std::move(call), source);
}

Expression ecpps::ir::IR::ParseSubscriptOperatorExpression(const ast::SubscriptOperatorNode& node)
{
     auto object = ParseExpression(node.Object());
     if (object == nullptr) return nullptr;

     std::vector<Expression> arguments{};
     arguments.reserve(node.Arguments().Size());
     for (const auto& argument : node.Arguments()) arguments.push_back(ParseExpression(argument));
     if (std::ranges::any_of(arguments,
                             [](const Expression& argument)
                             {
                                  return argument == nullptr;
                             }))
          return nullptr;

     if (typeSystem::IsClass(object->Type()))
          return ParseMemberOperatorCall("operator[]", std::move(object), std::move(arguments), node.Source());

     if (arguments.size() != 1)
     {
          DiagnosticSink::Report(this->GetContext(), diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                                                          "The built-in subscript operator requires exactly one "
                                                          "argument",
                                                          node.Source()));
          return nullptr;
     }
     return ParseSubscriptExpression(std::move(object), std::move(arguments.front()), node.Source());
}

Expression ecpps::ir::IR::BuildFunctionCallResult(typeSystem::NonowningTypePointer returnType,
                                                  std::unique_ptr<FunctionCallNode, IRDeleter> call,
                                                  const Location& source) const
{
     if (const auto* referenceType = returnType->CastTo<typeSystem::ReferenceType>(); referenceType != nullptr)
     {
          auto pointerResult = std::make_unique<PRValue>(PointerTo(referenceType->BaseType()), std::move(call), false);
          auto dereference = std::unique_ptr<high::DereferenceNode, IRDeleter>{
               new (*this->GetContext().nodeAllocator) high::DereferenceNode(std::move(pointerResult), source)};
          if (referenceType->GetKind() == typeSystem::ReferenceType::Kind::LValue ||
              referenceType->BaseType()->CastTo<typeSystem::FunctionType>() != nullptr)
               return std::make_unique<LValue>(referenceType->BaseType(), std::move(dereference), false);
          return std::make_unique<XValue>(referenceType->BaseType(), std::move(dereference), false);
     }
     return std::make_unique<PRValue>(returnType, std::move(call), false);
}

Expression ecpps::ir::IR::PrepareVariadicArgument(Expression argument, const Location& source,
                                                  const bool isFunctionPointer)
{
     if (argument == nullptr) return nullptr;
     if (const auto* array = argument->Type()->CastTo<typeSystem::ArrayType>())
          argument = ConvertTo(std::move(argument), PointerTo(array->ElementType()));
     else if (const auto* functionType = argument->Type()->CastTo<typeSystem::FunctionType>())
          argument = ConvertTo(std::move(argument), PointerTo(functionType));
     else if (const auto* integral = argument->Type()->CastTo<typeSystem::IntegralType>())
     {
          const auto* promoted = typeSystem::PromoteInteger(integral);
          if (promoted != integral) argument = ConvertTo(std::move(argument), promoted);
     }
     else if (typeSystem::IsClass(argument->Type()))
     {
          DiagnosticSink::Report(this->GetContext(),
                                 diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                                      isFunctionPointer
                                           ? "Class arguments through a variadic function pointer are not supported"
                                           : "Class arguments through a variadic function are not supported",
                                      source));
          return nullptr;
     }
     return argument;
}

Expression ecpps::ir::IR::ParseIndirectCall(const ast::CallOperatorNode& node, Expression callee)
{
     if (callee == nullptr) return nullptr;

     if (callee->Type()->CastTo<typeSystem::FunctionType>() != nullptr)
     {
          if (auto* dereference = dynamic_cast<high::DereferenceNode*>(callee->Value().get()))
               callee = std::move(*dereference).Operand();
     }
     const auto* pointerType = callee->Type()->CastTo<typeSystem::PointerType>();
     const auto* functionType = pointerType == nullptr ? callee->Type()->CastTo<typeSystem::FunctionType>()
                                                       : pointerType->BaseType()->CastTo<typeSystem::FunctionType>();
     if (functionType == nullptr) return nullptr;

     std::vector<Expression> arguments{};
     arguments.reserve(node.Arguments().Size());
     std::size_t argumentIndex{};
     for (const auto& argument : node.Arguments())
     {
          const auto* targetType = argumentIndex < functionType->ParameterTypes().size()
                                        ? functionType->ParameterTypes()[argumentIndex]
                                        : nullptr;
          arguments.push_back(ParseExpression(argument, targetType));
          if (arguments.back() == nullptr) return nullptr;
          ++argumentIndex;
     }

     auto function = std::make_shared<FunctionScope>();
     function->SetName("__indirect_function");
     function->returnType = functionType->ReturnType();
     function->isVariadic = functionType->IsVariadic();
     function->isNoexcept = functionType->IsNoexcept();
     function->linkage = functionType->GetLanguageLinkage() == typeSystem::LanguageLinkage::C ? abi::Linkage::CLinkage
                                                                                              : abi::Linkage::External;
     function->returnsByPointer = typeSystem::IsClass(function->returnType);
     function->callingConvention = abi::ABI::Current().DefaultCallingConventionName();
     function->parameters.reserve(functionType->ParameterTypes().size());
     for (const auto* parameterType : functionType->ParameterTypes())
          function->parameters.push_back({.name = {}, .type = parameterType});

     if (!MatchFunction(function, arguments))
     {
          DiagnosticSink::Report(this->GetContext(),
                                 diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                                      "Arguments do not match the function pointer type", node.Source()));
          return nullptr;
     }

     std::vector<Expression> convertedArguments{};
     convertedArguments.reserve(arguments.size());
     for (std::size_t index = 0; index < arguments.size(); index++)
     {
          const auto argumentSource = node.Arguments()[index]->Source();
          if (index >= function->parameters.size())
          {
               auto argument = PrepareVariadicArgument(std::move(arguments[index]), argumentSource, true);
               if (argument == nullptr) return nullptr;
               convertedArguments.push_back(std::move(argument));
               continue;
          }
          auto converted =
               PrepareByValueArgument(std::move(arguments[index]), function->parameters[index].type, argumentSource);
          if (converted == nullptr) return nullptr;
          convertedArguments.push_back(std::move(converted));
     }

     auto call = std::unique_ptr<FunctionCallNode, IRDeleter>{new (*this->GetContext().nodeAllocator) FunctionCallNode(
          function, std::move(callee), std::move(convertedArguments), node.Source())};
     return BuildFunctionCallResult(function->returnType, std::move(call), node.Source());
}

Expression ecpps::ir::IR::ParseCallExpression(const ast::CallOperatorNode& node)
{
     if (const auto* memberAccess = dynamic_cast<const ast::BinaryOperatorNode*>(node.Function().get());
         memberAccess != nullptr &&
         (memberAccess->Value() == ast::Operator::FullStop || memberAccess->Value() == ast::Operator::Arrow))
          return this->ParseMemberCallExpression(node, *memberAccess);

     const ast::QualifiedIdNode* qualifiedFunction = dynamic_cast<const ast::QualifiedIdNode*>(node.Function().get());
     if (const auto* addressOf = dynamic_cast<const ast::UnaryOperatorNode*>(node.Function().get());
         addressOf != nullptr && addressOf->Value() == ast::Operator::Ampersand)
          qualifiedFunction = dynamic_cast<const ast::QualifiedIdNode*>(addressOf->Operand().get());

     const auto* nameNode = qualifiedFunction != nullptr && !qualifiedFunction->Path().empty()
                                 ? qualifiedFunction->Path().back().get()
                                 : node.Function().get();
     if (const auto* op = dynamic_cast<const ast::OperatorFunctionId*>(nameNode);
         op != nullptr && (op->GetOperator() == ast::Operator::New || op->GetOperator() == ast::Operator::Delete))
     {
          DiagnosticSink::Report<diagnostics::TypeError>(
               this->GetContext(),
               std::format("Calls to operator {} are not implemented", ast::ToString(op->GetOperator())), op->Source());
          return nullptr;
     }

     const auto* identifier = dynamic_cast<const ast::IdentifierNode*>(node.Function().get());
     if (identifier != nullptr && IsLocalFunctionName(std::string{identifier->Value().View()}))
     {
          auto callee = ParseExpression(node.Function());
          if (callee != nullptr)
               if (const auto* pointer = callee->Type()->CastTo<typeSystem::PointerType>();
                   pointer != nullptr && pointer->BaseType()->CastTo<typeSystem::FunctionType>() != nullptr)
                    return ParseIndirectCall(node, std::move(callee));
     }
     else if (identifier == nullptr &&
              dynamic_cast<const ast::SimpleTemplateIdNode*>(node.Function().get()) == nullptr &&
              qualifiedFunction == nullptr)
     {
          auto callee = ParseExpression(node.Function());
          if (callee != nullptr)
          {
               const auto* pointer = callee->Type()->CastTo<typeSystem::PointerType>();
               if ((pointer != nullptr && pointer->BaseType()->CastTo<typeSystem::FunctionType>() != nullptr) ||
                   callee->Type()->CastTo<typeSystem::FunctionType>() != nullptr)
                    return ParseIndirectCall(node, std::move(callee));
          }
     }

     if (const auto* objectIdentifier = dynamic_cast<const ast::IdentifierNode*>(node.Function().get());
         objectIdentifier != nullptr)
     {
          const auto objectName = objectIdentifier->Value().View();
          bool namesObject = false;
          for (const auto& context : this->GetContext().contextSequence | std::views::reverse)
          {
               const auto* functionScope = dynamic_cast<const FunctionScope*>(&context->GetScope());
               if (functionScope != nullptr &&
                   std::ranges::any_of(functionScope->Locals(),
                                       [objectName](const FunctionScope::LocalEntity& local)
                                       {
                                            const auto* variable = std::get_if<Variable>(&local.local);
                                            return variable != nullptr && variable->Name().value_or("") == objectName;
                                       }))
               {
                    namesObject = true;
                    break;
               }

               const auto* function = dynamic_cast<const FunctionContext*>(context.get());
               const auto* pointerType = function != nullptr && function->thisType != nullptr
                                              ? function->thisType->CastTo<typeSystem::PointerType>()
                                              : nullptr;
               const auto* classType =
                    pointerType != nullptr ? pointerType->BaseType()->CastTo<typeSystem::ClassType>() : nullptr;
               if (classType != nullptr && std::ranges::any_of(classType->Info().fields,
                                                               [objectName](const typeSystem::ClassField& field)
                                                               {
                                                                    return field.name == objectName;
                                                               }))
               {
                    namesObject = true;
                    break;
               }
          }
          if (!this->_objectInitialisationStack.empty())
          {
               const auto* classType = this->_objectInitialisationStack.back().type->CastTo<typeSystem::ClassType>();
               namesObject = namesObject || (classType != nullptr &&
                                             std::ranges::any_of(classType->Info().fields,
                                                                 [objectName](const typeSystem::ClassField& field)
                                                                 {
                                                                      return field.name == objectName;
                                                                 }));
          }

          if (namesObject)
          {
               auto object = ParseExpression(node.Function());
               if (object != nullptr && typeSystem::IsClass(object->Type()))
               {
                    std::vector<Expression> arguments = node.Arguments() |
                                                        std::views::transform(
                                                             [this](const ast::NodePointer& argument)
                                                             {
                                                                  return this->ParseExpression(argument);
                                                             }) |
                                                        ecpps::detail::ToVector;
                    if (std::ranges::any_of(arguments,
                                            [](const Expression& argument)
                                            {
                                                 return argument == nullptr;
                                            }))
                         return nullptr;
                    return ParseMemberOperatorCall("operator()", std::move(object), std::move(arguments),
                                                   node.Source());
               }
          }
     }

     const auto* templateId = dynamic_cast<const ast::SimpleTemplateIdNode*>(node.Function().get());
     std::shared_ptr<FunctionScope> instantiatedFunction;
     if (templateId != nullptr)
     {
          auto instantiation = this->GetContext().FindAndInstantiate(*templateId);
          // TODO: overloaded classes.. classes in general lol
          const auto* function = std::get_if<std::shared_ptr<FunctionScope>>(&instantiation);
          if (function == nullptr || *function == nullptr) return nullptr;
          instantiatedFunction = *function;
     }

     const ast::IdentifierNode* identifierFunction = nullptr;
     std::vector<std::string> qualifiers;
     bool isFromGlobalNamespace = false;

     if (auto* id = dynamic_cast<ast::IdentifierNode*>(node.Function().get()))
     {
          identifierFunction = id;
     }
     else if (const auto* qid = qualifiedFunction)
     {
          const auto& parts = qid->Path();

          if (parts.empty()) return nullptr;
          if (typeid(*parts.front()) == typeid(ast::GlobalScopeNode)) isFromGlobalNamespace = true;

          for (std::size_t i = +isFromGlobalNamespace; i + 1 < parts.size(); i++)
          {
               auto* part = dynamic_cast<ast::IdentifierNode*>(parts[i].get());
               if (part == nullptr) return nullptr;
               qualifiers.emplace_back(part->Value().View());
          }
          if (isFromGlobalNamespace && parts.size() == 1)
          {
               DiagnosticSink::Report(
                    this->GetContext(),
                    diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                         "Expected a function name in a call expression, found global scope specifier",
                         node.Function()->Source()));
               return nullptr;
          }
          identifierFunction = dynamic_cast<ast::IdentifierNode*>(parts.back().get());
          templateId = dynamic_cast<const ast::SimpleTemplateIdNode*>(parts.back().get());
     }

     if (identifierFunction == nullptr && templateId == nullptr)
     {
          DiagnosticSink::Report(this->GetContext(),
                                 diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                                      std::format("Expected a function name in a call expression, found: {}",
                                                  node.Function()->ToString(0)),
                                      node.Function()->Source()));
          return nullptr;
     }

     const std::string name{templateId != nullptr ? templateId->Value().View() : identifierFunction->Value().View()};
     const auto calleeSource = templateId != nullptr ? templateId->Source() : identifierFunction->Source();
     using FunctionCandidate = CompareByPriority::Candidate;
     std::vector<FunctionCandidate> candidates{};
     std::vector<std::shared_ptr<FunctionScope>> rejectedTemplateCandidates{};
     std::vector<Expression> argumentsForAnalysis{};

     bool didMatchName = false;
     for (const auto& context : (isFromGlobalNamespace ? std::deque{this->GetContext().contextSequence.front()}
                                                       : this->GetContext().contextSequence) |
                                     std::views::reverse)
     {
          if (didMatchName) break;

          auto* scope = &context->GetScope();
          if (!qualifiers.empty())
          {
               bool matchesQualifiers = true;
               auto* currentScope = scope;
               for (const auto& qualifier : qualifiers)
               {
                    if (const auto className = currentScope->classes.find(qualifier);
                        className != currentScope->classes.end())
                    {
                         const auto classRecord = this->GetContext().classTable->classes.find(className->second);
                         if (classRecord == this->GetContext().classTable->classes.end() ||
                             classRecord->second.scope == nullptr)
                         {
                              matchesQualifiers = false;
                              break;
                         }
                         currentScope = classRecord->second.scope;
                         continue;
                    }
                    const auto* namespaceScope = dynamic_cast<ecpps::ir::NamespaceScope*>(currentScope);
                    if (!namespaceScope)
                    {
                         matchesQualifiers = false;
                         break;
                    }

                    auto it = std::ranges::find_if(namespaceScope->subNamespaces,
                                                   [&qualifier](const std::unique_ptr<ecpps::ir::NamespaceScope>& ns)
                                                   {
                                                        return ns->Name() == qualifier;
                                                   });
                    if (it == namespaceScope->subNamespaces.end())
                    {
                         matchesQualifiers = false;
                         break;
                    }
                    currentScope = it->get();
               }
               if (!matchesQualifiers) continue;
               scope = currentScope;
          }

          if (templateId != nullptr && instantiatedFunction == nullptr)
          {
               const auto instantiation = this->GetContext().FindAndInstantiate(*templateId, scope);
               const auto* function = std::get_if<std::shared_ptr<FunctionScope>>(&instantiation);
               if (function == nullptr || *function == nullptr) return nullptr;
               instantiatedFunction = *function;
          }

          std::vector<std::shared_ptr<FunctionScope>> argumentTargetCandidates{};
          if (instantiatedFunction != nullptr) argumentTargetCandidates.push_back(instantiatedFunction);
          else
               argumentTargetCandidates = scope->Lookup<ScopeNameKind::Function>(name);

          const auto& definitions = this->GetContext().templateTable->definitionScopes;
          auto templates = GetTypeContext().Templates() |
                           std::views::filter(
                                [&](const auto& info)
                                {
                                     if (info.syntax == nullptr || FunctionTemplateName(*info.syntax) != name)
                                          return false;
                                     const auto definition = definitions.find(info.id);
                                     return definition != definitions.end() && !definition->second.empty() &&
                                            &definition->second.back()->GetScope() == scope;
                                });
          if (argumentTargetCandidates.empty() && templates.empty() &&
              context != this->GetContext().contextSequence.front())
               continue;

          std::vector<Expression> arguments{};
          std::vector<bool> deferredTargetArguments{};
          arguments.reserve(node.Arguments().Size());
          deferredTargetArguments.reserve(node.Arguments().Size());
          std::size_t argumentIndex{};
          for (const auto& argument : node.Arguments())
          {
               if (dynamic_cast<const ast::InitialiserListNode*>(argument.get()) != nullptr)
               {
                    arguments.emplace_back();
                    deferredTargetArguments.push_back(false);
                    ++argumentIndex;
                    continue;
               }
               const auto* targetType = argumentTargetCandidates.size() == 1 &&
                                                  argumentIndex < argumentTargetCandidates.front()->parameters.size()
                                             ? argumentTargetCandidates.front()->parameters[argumentIndex].type
                                             : nullptr;
               if (targetType == nullptr && argumentTargetCandidates.size() > 1)
               {
                    Context argumentProbeContext = this->GetContext();
                    Diagnostics argumentProbeDiagnostics;
                    argumentProbeContext.diagnostics = std::ref(argumentProbeDiagnostics);
                    IR argumentProbe{&argumentProbeContext};
                    if (argumentProbe.ParseExpression(argument) == nullptr)
                    {
                         arguments.emplace_back();
                         deferredTargetArguments.push_back(true);
                    }
                    else
                    {
                         arguments.push_back(this->ParseExpression(argument));
                         deferredTargetArguments.push_back(false);
                    }
               }
               else
               {
                    arguments.push_back(this->ParseExpression(argument, targetType));
                    deferredTargetArguments.push_back(false);
               }
               argumentIndex++;
          }

          argumentsForAnalysis =
               arguments |
               std::views::transform(
                    [this](const Expression& argument)
                    {
                         return MakeExpressionProbe(argument, argument != nullptr ? argument->Type() : nullptr,
                                                    *this->GetContext().nodeAllocator);
                    }) |
               ecpps::detail::ToVector;

          std::vector<std::shared_ptr<FunctionScope>> functions{};
          if (instantiatedFunction != nullptr) functions.push_back(instantiatedFunction);
          else
          {
               functions = std::move(argumentTargetCandidates);
               didMatchName = !functions.empty();

               Context probe = this->GetContext();
               Diagnostics probeDiagnostics;
               probe.diagnostics = std::ref(probeDiagnostics);
               for (const auto& info : templates)
               {
                    didMatchName = true;
                    const auto* parameters = FunctionTemplateParameters(*info.syntax);
                    if (parameters == nullptr) continue;
                    const auto deduced = this->DeduceFunctionTemplateArguments(info, *parameters, arguments);
                    if (!deduced.has_value()) continue;
                    const auto result =
                         probe.TryInstantiate(info, *deduced, Context::InstantiationMode::DeclarationOnly);
                    if (const auto* function = std::get_if<std::shared_ptr<FunctionScope>>(&result);
                        function != nullptr && *function != nullptr)
                         functions.push_back(*function);
               }
          }
          for (const auto& candidate : functions)
          {
               std::size_t objectQualificationPenalty{};
               if ((candidate->memberClassInfo != nullptr) && (!candidate->isStatic))

               {
                    typeSystem::NonowningTypePointer receiverType{};
                    if (!this->_objectInitialisationStack.empty())
                    {
                         const auto* activeClass =
                              this->_objectInitialisationStack.back().type->CastTo<typeSystem::ClassType>();
                         if (activeClass != nullptr && activeClass->Info().id == candidate->memberClassInfo->id)
                              receiverType = this->PointerTo(this->_objectInitialisationStack.back().type);
                    }
                    if (receiverType == nullptr)
                         for (const auto& activeContext : this->GetContext().contextSequence | std::views::reverse)
                         {
                              const auto* activeFunction = dynamic_cast<const FunctionContext*>(activeContext.get());
                              if (activeFunction == nullptr || activeFunction->thisType == nullptr) continue;
                              const auto* activePointer = activeFunction->thisType->CastTo<typeSystem::PointerType>();
                              const auto* activeClass =
                                   activePointer != nullptr ? activePointer->BaseType()->CastTo<typeSystem::ClassType>()
                                                            : nullptr;
                              if (activeClass != nullptr && activeClass->Info().id == candidate->memberClassInfo->id)
                                   receiverType = activeFunction->thisType;
                              break;
                         }
                    if (receiverType == nullptr) continue;
                    const auto* receiverPointer = receiverType->CastTo<typeSystem::PointerType>();
                    const auto* receiverClass = receiverPointer != nullptr
                                                     ? receiverPointer->BaseType()->CastTo<typeSystem::ClassType>()
                                                     : nullptr;
                    if (receiverClass == nullptr ||
                        (receiverClass->IsConst() && !candidate->memberFunctionInfo.isConst) ||
                        (receiverClass->IsVolatile() && !candidate->memberFunctionInfo.isVolatile) ||
                        candidate->memberFunctionInfo.refQualifier == abi::MemberRefQualifier::RValue)
                         continue;
                    if (!receiverClass->IsConst() && candidate->memberFunctionInfo.isConst)
                         objectQualificationPenalty++;
                    if (!receiverClass->IsVolatile() && candidate->memberFunctionInfo.isVolatile)
                         objectQualificationPenalty++;
               }

               std::vector<Expression> candidateArguments{};
               candidateArguments.reserve(arguments.size());
               Context argumentProbeContext = this->GetContext();
               Diagnostics argumentProbeDiagnostics;
               argumentProbeContext.diagnostics = std::ref(argumentProbeDiagnostics);
               IR argumentProbe{&argumentProbeContext};
               bool argumentParsingFailed = false;
               for (std::size_t index = 0; index < arguments.size(); index++)
               {
                    if (!deferredTargetArguments[index])
                    {
                         const auto* argumentType = arguments[index] != nullptr ? arguments[index]->Type() : nullptr;
                         candidateArguments.push_back(
                              MakeExpressionProbe(arguments[index], argumentType, *this->GetContext().nodeAllocator));
                         continue;
                    }

                    const auto* targetType =
                         index < candidate->parameters.size() ? candidate->parameters[index].type : nullptr;
                    auto argument = argumentProbe.ParseExpression(node.Arguments()[index], targetType);
                    if (argument == nullptr)
                    {
                         argumentParsingFailed = true;
                         break;
                    }
                    candidateArguments.push_back(std::move(argument));
               }
               if (argumentParsingFailed) continue;

               std::vector<std::size_t> argumentCosts{};
               const auto matchScore = ecpps::ir::IR::MatchFunction(candidate, candidateArguments, &argumentCosts);
               if (!matchScore)
               {
                    if (candidate->templateId != typeSystem::InvalidTemplateId &&
                        !std::ranges::contains(rejectedTemplateCandidates, candidate))
                         rejectedTemplateCandidates.push_back(candidate);
                    continue;
               }
               candidates.push_back({
                    .argumentScore = matchScore,
                    .objectQualificationPenalty = objectQualificationPenalty,
                    .argumentCosts = std::move(argumentCosts),
                    .function = candidate,
               });
          }

          if (candidates.empty()) continue;

          const auto* bestCandidate = SelectBestFunctionCandidate(candidates);
          if (bestCandidate == nullptr)
          {
               const auto& selectedFunction = candidates.front().function;
               const std::string displayName = selectedFunction->memberClassInfo != nullptr
                                                    ? selectedFunction->memberClassInfo->DisplayName() + "::" + name
                                                    : name;
               DiagnosticSink::Report(this->GetContext(),
                                      ecpps::ir::overloadDiagnostics::AmbiguousOverload(displayName, calleeSource));
               return nullptr;
          }

          const auto& candidate = bestCandidate->function;
          if (candidate->memberClassInfo != nullptr &&
              !this->CanAccess(candidate->memberClassInfo->id, candidate->memberAccess))
          {
               const std::string signature = FormatFunctionSignature(candidate);
               DiagnosticSink::Report(this->GetContext(), ecpps::ir::overloadDiagnostics::SelectedOverloadFailure(
                                                               signature, calleeSource, true, false));
               return nullptr;
          }

          if (candidate->isDeleted)
          {
               DiagnosticSink::Report(this->GetContext(),
                                      ecpps::ir::overloadDiagnostics::SelectedOverloadFailure(
                                           FormatFunctionSignature(candidate), calleeSource, false, true));
               return nullptr;
          }

          for (std::size_t index = 0; index < deferredTargetArguments.size(); index++)
               if (deferredTargetArguments[index])
               {
                    const auto* targetType =
                         index < candidate->parameters.size() ? candidate->parameters[index].type : nullptr;
                    arguments[index] = ParseExpression(node.Arguments()[index], targetType);
                    if (arguments[index] == nullptr) return nullptr;
               }

          if (candidate->templateId != typeSystem::InvalidTemplateId && instantiatedFunction == nullptr)
          {
               const auto specialisation =
                    std::ranges::find_if(this->GetContext().templateTable->specialisations,
                                         [&](const auto& entry)
                                         {
                                              const auto* function =
                                                   std::get_if<std::shared_ptr<FunctionScope>>(&entry.result);
                                              return entry.templateId == candidate->templateId && function != nullptr &&
                                                     *function == candidate;
                                         });
               if (specialisation == this->GetContext().templateTable->specialisations.end()) return nullptr;
               const auto result = this->GetContext().TryInstantiate(
                    GetTypeContext().Template(candidate->templateId), specialisation->arguments,
                    Context::InstantiationMode::Definition, node.Source());
               if (std::holds_alternative<std::monostate>(result)) return nullptr;
          }

          for (const auto& param : candidate->parameters)
               if (!RequireComplete(param.type, node.Source(), "a function call")) return nullptr;
          if (candidate->returnType != nullptr && !typeSystem::g_void->CommonWith(candidate->returnType) &&
              !RequireComplete(candidate->returnType, node.Source(), "a function call"))
               return nullptr;

          std::vector<Expression> evaluatedArguments{};
          evaluatedArguments.reserve(
               candidate->parameters.size() +
               static_cast<std::size_t>(candidate->memberClassInfo != nullptr && !candidate->isStatic));
          if (candidate->memberClassInfo != nullptr && !candidate->isStatic)
          {
               Expression receiver{};
               if (!this->_objectInitialisationStack.empty())
               {
                    const auto* activeClass =
                         this->_objectInitialisationStack.back().type->CastTo<typeSystem::ClassType>();
                    if (activeClass != nullptr && activeClass->Info().id == candidate->memberClassInfo->id)
                         receiver = std::make_unique<PRValue>(
                              this->PointerTo(this->_objectInitialisationStack.back().type),
                              std::unique_ptr<high::ThisExpressionNode, IRDeleter>{
                                   new (*this->GetContext().nodeAllocator) high::ThisExpressionNode(calleeSource)},
                              false);
               }
               if (receiver == nullptr)
                    for (const auto& activeContext : this->GetContext().contextSequence | std::views::reverse)
                    {
                         const auto* activeFunction = dynamic_cast<const FunctionContext*>(activeContext.get());
                         if (activeFunction == nullptr || activeFunction->thisType == nullptr) continue;
                         const auto* activePointer = activeFunction->thisType->CastTo<typeSystem::PointerType>();
                         const auto* activeClass = activePointer != nullptr
                                                        ? activePointer->BaseType()->CastTo<typeSystem::ClassType>()
                                                        : nullptr;
                         if (activeClass != nullptr && activeClass->Info().id == candidate->memberClassInfo->id)
                              receiver = std::make_unique<PRValue>(activeFunction->thisType,
                                                                   std::unique_ptr<high::ThisExpressionNode, IRDeleter>{
                                                                        new (*this->GetContext().nodeAllocator)
                                                                             high::ThisExpressionNode(calleeSource)},
                                                                   false);
                         break;
                    }
               if (receiver == nullptr)
               {
                    DiagnosticSink::Report(this->GetContext(),
                                           diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                                                "A non-static member function requires an object", calleeSource));
                    return nullptr;
               }
               evaluatedArguments.push_back(std::move(receiver));
          }
          for (std::size_t index = 0; index < candidate->parameters.size(); index++)
          {
               const auto& parameter = candidate->parameters[index];
               Expression argument{};
               Location argumentSource = node.Source();
               if (index < arguments.size())
               {
                    argument = std::move(arguments[index]);
                    argumentSource = node.Arguments()[index]->Source();
               }
               else if (parameter.defaultArgument != nullptr && *parameter.defaultArgument != nullptr)
               {
                    argument = ParseExpression(*parameter.defaultArgument);
                    argumentSource = (*parameter.defaultArgument)->Source();
               }
               if (argument == nullptr) return nullptr;
               evaluatedArguments.push_back(
                    PrepareByValueArgument(std::move(argument), parameter.type, argumentSource));
          }
          for (std::size_t index = candidate->parameters.size(); index < arguments.size(); index++)
          {
               const auto argumentSource = node.Arguments()[index]->Source();
               auto argument = PrepareVariadicArgument(std::move(arguments[index]), argumentSource, false);
               if (argument == nullptr) return nullptr;
               evaluatedArguments.push_back(std::move(argument));
          }

          auto call = std::unique_ptr<FunctionCallNode, IRDeleter>{
               new (*this->GetContext().nodeAllocator)
                    FunctionCallNode(candidate, std::move(evaluatedArguments), node.Source())};

          return BuildFunctionCallResult(candidate->returnType, std::move(call), node.Source());
     }

     auto exactMatches = instantiatedFunction != nullptr
                              ? std::vector{instantiatedFunction}
                              : CollectExactMatches(name, this->GetContext().contextSequence);
     std::ranges::copy(rejectedTemplateCandidates | std::views::filter(
                                                         [&exactMatches](const auto& candidate)
                                                         {
                                                              return !std::ranges::contains(exactMatches, candidate);
                                                         }),
                       std::back_inserter(exactMatches));
     const auto makeCandidateDiagnostic = [&](const std::shared_ptr<FunctionScope>& function)
     {
          OverloadCandidateDiagnostic candidate{
               .signature = FormatFunctionSignature(function),
               .source = function->source,
          };
          const auto failureInfo = AnalyseCandidateFailure(function, argumentsForAnalysis);
          for (const auto& [parameterIndex, failure] : failureInfo.parameterFailures)
          {
               const bool hasArgument = std::cmp_not_equal(parameterIndex, -1) && parameterIndex > 0 &&
                                        parameterIndex <= node.Arguments().Size();
               const Location argumentSource =
                    hasArgument ? node.Arguments()[parameterIndex - 1]->Source() : calleeSource;
               std::optional<std::string> followup{};
               if (std::cmp_not_equal(parameterIndex, -1) && parameterIndex > 0 &&
                   parameterIndex <= argumentsForAnalysis.size() && parameterIndex <= function->parameters.size())
               {
                    const auto& argument = argumentsForAnalysis[parameterIndex - 1];
                    const auto& parameter = function->parameters[parameterIndex - 1];
                    if (argument != nullptr &&
                        (typeSystem::IsPointer(argument->Type()) || typeSystem::IsArray(argument->Type())) &&
                        !typeSystem::IsPointer(parameter.type) && !typeSystem::IsArray(parameter.type))
                         followup = "Did you mean to dereference the argument?";
               }
               candidate.details.push_back(OverloadCandidateDetail{
                    .message = failure,
                    .source = argumentSource,
                    .followup = std::move(followup),
               });
          }
          return candidate;
     };
     const auto collectSimilarFunctions = [&]
     {
          std::vector<OverloadSimilarName> similarNames{};
          const std::size_t maximumDistance = std::max<std::size_t>(3, name.length() / 3);
          for (const auto& context : this->GetContext().contextSequence)
               for (const auto& function : context->GetScope().functions)
               {
                    if (function == nullptr || !function->Name().has_value()) continue;
                    const auto& functionName = *function->Name();
                    if (functionName == name) continue;
                    const auto distance = LevenshteinDistance(name, functionName, maximumDistance);
                    if (distance == 0 || distance > maximumDistance) continue;

                    auto suggestion = std::ranges::find(similarNames, functionName, &OverloadSimilarName::name);
                    if (suggestion == similarNames.end())
                    {
                         similarNames.push_back(OverloadSimilarName{
                              .name = functionName,
                              .source = calleeSource,
                              .distance = distance,
                              .argumentFailureCount = std::numeric_limits<std::size_t>::max(),
                         });
                         suggestion = std::prev(similarNames.end());
                    }
                    const bool acceptsArguments = static_cast<bool>(MatchFunction(function, argumentsForAnalysis));
                    const std::size_t failureCount =
                         AnalyseCandidateFailure(function, argumentsForAnalysis).parameterFailures.size();
                    suggestion->acceptsArguments = suggestion->acceptsArguments || acceptsArguments;
                    suggestion->argumentFailureCount = std::min(suggestion->argumentFailureCount, failureCount);
               }

          std::ranges::sort(similarNames,
                            [](const OverloadSimilarName& left, const OverloadSimilarName& right)
                            {
                                 if (left.acceptsArguments != right.acceptsArguments)
                                      return left.acceptsArguments > right.acceptsArguments;
                                 if (left.distance != right.distance) return left.distance < right.distance;
                                 if (left.argumentFailureCount != right.argumentFailureCount)
                                      return left.argumentFailureCount < right.argumentFailureCount;
                                 return left.name < right.name;
                            });
          return similarNames;
     };

     auto similarNames = collectSimilarFunctions();
     if (!exactMatches.empty())
     {
          std::vector<OverloadCandidateDiagnostic> candidateDiagnostics{};
          candidateDiagnostics.reserve(exactMatches.size());
          for (const auto& func : exactMatches) candidateDiagnostics.push_back(makeCandidateDiagnostic(func));
          std::string displayName = name;
          if (!qualifiers.empty())
          {
               displayName.clear();
               for (const auto& qualifier : qualifiers) displayName += (displayName.empty() ? "" : "::") + qualifier;
               displayName += (displayName.empty() ? "" : "::") + name;
          }
          else if (exactMatches.front()->memberClassInfo != nullptr)
          {
               displayName = exactMatches.front()->memberClassInfo->DisplayName() + "::" + name;
          }
          DiagnosticSink::Report(this->GetContext(), ecpps::ir::overloadDiagnostics::NoMatchingOverload(
                                                          displayName, calleeSource, candidateDiagnostics, similarNames,
                                                          SimilarNamesKind::Functions));
     }
     else if (didMatchName)
     {
          DiagnosticSink::Report(this->GetContext(),
                                 ecpps::ir::overloadDiagnostics::NoMatchingOverload(
                                      name, calleeSource, {}, similarNames, SimilarNamesKind::Functions));
     }
     else
     {
          DiagnosticSink::Report(this->GetContext(),
                                 ecpps::ir::overloadDiagnostics::UnresolvedFunction(name, calleeSource, similarNames));
     }

     return nullptr;
}

Expression ecpps::ir::IR::ParseStringLiteral(const ast::StringLiteralNode& expression) const
{
     const auto length = expression.Value().length();
     const auto* elementType = GetTypeContext().Get(TypeRequest{
          .kind = TypeKind::Fundamental,
          .qualifiers = typeSystem::Qualifiers::Const,
          .data = StandardSignedIntegerRequest{.isCharWithoutSign = true},
     });
     std::vector<std::uint32_t> values{};
     values.reserve(length + 1);
     for (const auto character : expression.Value()) values.emplace_back(character);
     values.emplace_back(0u);

     TypeRequest arrayRequest{};
     arrayRequest.kind = TypeKind::Compound;
     arrayRequest.data = BoundedArrayRequest{.elementType = elementType, .size = length + 1};

     const auto* arrayType = GetTypeContext().Get(arrayRequest);

     auto node = std::unique_ptr<IntegerArrayNode, IRDeleter>(new (*this->GetContext().nodeAllocator) IntegerArrayNode(
          std::move(values), elementType->CastTo<typeSystem::IntegralType>(), expression.Source()));
     return std::make_unique<PRValue>(arrayType, std::move(node), true);
}

Expression ecpps::ir::IR::ParseSizeofExpression(const ast::SizeOfNode& expression)
{
     if (expression.CanBeTypeId())
     {
          auto typeRequest = TypeASTToRequest(expression.Value());
          if (typeRequest.kind != TypeKind::Error)
          {
               const auto* type = GetTypeContext().Get(typeRequest);
               if (type == nullptr)
               {
                    DiagnosticSink::Report(
                         this->GetContext(),
                         diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                              std::format("Unknown type `{}` in sizeof expression", expression.Value()->ToString(0)),
                              expression.Value()->Source()));
                    return nullptr;
               }

               const auto size = RequireComplete(type, expression.Source(), "a sizeof expression") ? type->Size() : 1;

               TypeRequest sizeTypeRequest{};
               sizeTypeRequest.kind = TypeKind::Fundamental;
               sizeTypeRequest.data = PlatformIntegerRequest{.kind = PlatformIntegerKind::Size};
               const auto* sizeType = GetTypeContext().Get(sizeTypeRequest);
               auto node = std::unique_ptr<IntegralNode, IRDeleter>(new (*this->GetContext().nodeAllocator)
                                                                         IntegralNode(size, expression.Source()));
               return std::make_unique<PRValue>(sizeType, std::move(node), true);
          }
     }
     Expression operand{};
     if (auto* basicTypeNode = dynamic_cast<ast::BasicType*>(expression.Value().get()); basicTypeNode != nullptr)
     {
          const auto& identifierName = basicTypeNode->ToString(0);
          ast::IdentifierNode identifierNode{basicTypeNode->Value().Pool().Intern(identifierName),
                                             basicTypeNode->Source()};
          operand = ParseIdExpression(identifierNode);
     }
     else
     {
          operand = ParseExpression(expression.Value());
     }

     if (operand == nullptr) return nullptr;

     const auto& operandType = operand->Type();
     if (operandType == nullptr)
     {
          DiagnosticSink::Report(
               this->GetContext(),
               diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                    "Cannot determine the type of the operand in a sizeof expression", expression.Value()->Source()));
          return nullptr;
     }
     const auto size =
          RequireComplete(operandType, expression.Source(), "a sizeof expression") ? operandType->Size() : 1;
     TypeRequest sizeTypeRequest{};
     sizeTypeRequest.kind = TypeKind::Fundamental;
     sizeTypeRequest.data = PlatformIntegerRequest{.kind = PlatformIntegerKind::Size};
     const auto* sizeType = GetTypeContext().Get(sizeTypeRequest);
     auto node = std::unique_ptr<IntegralNode, IRDeleter>{new (*this->GetContext().nodeAllocator)
                                                               IntegralNode(size, expression.Value()->Source())};
     return std::make_unique<PRValue>(sizeType, std::move(node), true);
}

Expression ecpps::ir::IR::ParseAlignofExpression(const ast::AlignOfNode& expression)
{
     if (expression.CanBeTypeId())
     {
          auto typeRequest = TypeASTToRequest(expression.Value());
          if (typeRequest.kind != TypeKind::Error)
          {
               const auto* type = GetTypeContext().Get(typeRequest);
               if (type == nullptr)
               {
                    DiagnosticSink::Report(
                         this->GetContext(),
                         diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                              std::format("Unknown type `{}` in alignof expression", expression.Value()->ToString(0)),
                              expression.Value()->Source()));
                    return nullptr;
               }
               if (!RequireComplete(type, expression.Source(), "an alignof expression")) return nullptr;
               const auto size = type->Alignment();

               TypeRequest sizeTypeRequest{};
               sizeTypeRequest.kind = TypeKind::Fundamental;
               sizeTypeRequest.data = PlatformIntegerRequest{.kind = PlatformIntegerKind::Size};
               const auto* sizeType = GetTypeContext().Get(sizeTypeRequest);
               auto node = std::unique_ptr<IntegralNode, IRDeleter>(new (*this->GetContext().nodeAllocator)
                                                                         IntegralNode(size, expression.Source()));
               return std::make_unique<PRValue>(sizeType, std::move(node), true);
          }
     }
     Expression operand{};
     if (auto* basicTypeNode = dynamic_cast<ast::BasicType*>(expression.Value().get()); basicTypeNode != nullptr)
     {
          const auto& identifierName = basicTypeNode->ToString(0);
          ast::IdentifierNode identifierNode{basicTypeNode->Value().Pool().Intern(identifierName),
                                             basicTypeNode->Source()};
          operand = ParseIdExpression(identifierNode);
     }
     else
     {
          operand = ParseExpression(expression.Value());
     }

     if (operand == nullptr) return nullptr;

     const auto& operandType = operand->Type();
     if (operandType == nullptr)
     {
          DiagnosticSink::Report(
               this->GetContext(),
               diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                    "Cannot determine the type of the operand in an alignof expression", expression.Value()->Source()));
          return nullptr;
     }
     const auto size = operandType->Alignment();
     TypeRequest sizeTypeRequest{};
     sizeTypeRequest.kind = TypeKind::Fundamental;
     sizeTypeRequest.data = PlatformIntegerRequest{.kind = PlatformIntegerKind::Size};
     const auto* sizeType = GetTypeContext().Get(sizeTypeRequest);
     auto node = std::unique_ptr<IntegralNode, IRDeleter>{new (*this->GetContext().nodeAllocator)
                                                               IntegralNode(size, expression.Value()->Source())};
     return std::make_unique<PRValue>(sizeType, std::move(node), true);
}

Expression ecpps::ir::IR::ParseCastExpression(const ast::CastNode& expression)
{
     if (expression.Type() == nullptr) return nullptr;
     const auto* target = ParseType(expression.Type());
     if (target == nullptr) return nullptr;
     auto operand = ParseExpression(expression.Operand());
     if (operand == nullptr) return nullptr;

     const auto& source = expression.Source();
     using enum ast::CastNode::CastType;
     std::string_view name;
     CastAttempt attempt = std::unexpected(CastFailure::Invalid);
     switch (expression.Category())
     {
     case StaticCast:
          name = "static_cast";
          attempt = TryStaticCast(operand, target, source);
          break;
     case DynamicCast:
          name = "dynamic_cast";
          attempt = TryDynamicCast(operand, target, source);
          break;
     case ConstCast:
          name = "const_cast";
          attempt = TryConstCast(operand, target, source);
          break;
     case ReinterpretCast:
          name = "reinterpret_cast";
          attempt = TryReinterpretCast(operand, target, source);
          break;
     }
     if (attempt) return std::move(*attempt);
     if (attempt.error() == CastFailure::CastsAwayQualifiers)
     {
          const auto* sourceType = operand->Type()->CastTo<typeSystem::QualifiedType>();
          const auto* targetReference = target->CastTo<typeSystem::ReferenceType>();
          const auto* targetType = targetReference->BaseType()->CastTo<typeSystem::QualifiedType>();
          std::string removedQualifiers{};
          if (sourceType->IsConst() && (targetType == nullptr || !targetType->IsConst())) removedQualifiers = "const";
          if (sourceType->IsVolatile() && (targetType == nullptr || !targetType->IsVolatile()))
               removedQualifiers += removedQualifiers.empty() ? "volatile" : " and volatile";
          const auto* valueCategory = operand->IsLValue() ? "lvalue" : operand->IsXValue() ? "xvalue" : "prvalue";
          const auto* referenceCategory =
               targetReference->GetKind() == typeSystem::ReferenceType::Kind::LValue ? "lvalue" : "rvalue";
          auto diagnostic = diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
               std::format("{} from '{}' to '{}' cannot bind source {} to target {} reference: this would discard {} "
                           "qualification",
                           name, operand->Type()->Name(), target->Name(), valueCategory, referenceCategory,
                           removedQualifiers),
               source);
          diagnostic->SubDiagnostics().push_back(std::make_unique<diagnostics::Information>(
               "cast-expression", std::format("{} to a {} reference", expression.ToString(0), referenceCategory),
               source));
          DiagnosticSink::Report(this->GetContext(), std::move(diagnostic));
          return nullptr;
     }

     DiagnosticSink::Report<diagnostics::TypeError>(
          this->GetContext(),
          std::format("{} from '{}' to '{}' is {}", name, operand->Type()->Name(), target->Name(),
                      attempt.error() == CastFailure::Unsupported ? "not supported" : "invalid"),
          source);
     return nullptr;
}

Expression ecpps::ir::IR::ParseNullptrLiteral(const ast::NullptrNode& expression)
{
     TypeRequest nullptrRequest{
          .kind = TypeKind::Fundamental,
          .data = NullptrRequest{},
     };
     const auto* nullptrType = GetTypeContext().Get(nullptrRequest);
     return std::make_unique<PRValue>(nullptrType,
                                      std::unique_ptr<high::NullptrNode, IRDeleter>{new (
                                           *this->GetContext().nodeAllocator) high::NullptrNode(expression.Source())},
                                      true);
}
Expression ecpps::ir::IR::ParseNewExpression(const ast::NewExpressionNode& expression)
{
     // TODO: Resolve operator new[] for array allocation.
     // TODO: Supply alignment and placement arguments after the allocation size.
     // TODO: Search the allocated class first when class-specific lookup applies.

     auto& context = this->GetContext();
     const auto source = expression.Source();
     const auto* type = ParseType(expression.TypeId());
     if (type == nullptr) return nullptr;

     if (IsArray(type) || !IsObject(type))
     {
          DiagnosticSink::Report<diagnostics::TypeError>(context,
                                                         IsArray(type) ? "Array allocation is not implemented"
                                                                       : "A new-expression requires an object type",
                                                         source);
          return nullptr;
     }

     if (!RequireComplete(type, source, "a new-expression")) return nullptr;

     const auto* sizeType = GetTypeContext().Get(
          {.kind = TypeKind::Fundamental, .data = PlatformIntegerRequest{PlatformIntegerKind::Size}});
     std::vector<Expression> arguments;
     arguments.push_back(std::make_unique<PRValue>(
          sizeType,
          std::unique_ptr<IntegralNode, IRDeleter>{new (*context.nodeAllocator) IntegralNode(type->Size(), source)},
          true));

     const std::string name = "operator new";
     auto functions = context.globalScope->Lookup<ScopeNameKind::Function>(name);
     if (std::ranges::none_of(functions,
                              [sizeType](const auto& function)
                              {
                                   return !function->isVariadic && function->parameters.size() == 1 &&
                                          *function->parameters.front().type == sizeType;
                              }))
     {
          auto allocation = MakeFunctionScope()
                                 .Name(name)
                                 .ReturnType(PointerTo(typeSystem::g_void.get()))
                                 .CallingConvention(abi::ABI::Current().DefaultCallingConventionName())
                                 .Linkage(abi::Linkage::External)
                                 .IsInline(false)
                                 .IsStatic(false)
                                 .IsFriend(false)
                                 .IsExtern(true)
                                 .ConstexprSpecifier(ConstexprType::None)
                                 .IsDllImportExport(false)
                                 .Parameters({{.name = "size", .type = sizeType}})
                                 .Source(source)
                                 .NamespacePath({})
                                 .Build();
          functions.emplace_back(std::move(allocation));
          context.globalScope->functions.push_back(functions.back());
     }

     std::vector<CompareByPriority::Candidate> candidates;
     for (const auto& function : functions)
     {
          std::vector<std::size_t> costs;
          const auto score = MatchFunction(function, arguments, &costs);
          if (score != MatchingScore::NotMatching)
               candidates.push_back({.argumentScore = score, .argumentCosts = std::move(costs), .function = function});
     }

     if (candidates.empty())
     {
          DiagnosticSink::Report(context, overloadDiagnostics::NoMatchingOverload("operator new", source, {}, {},
                                                                                  SimilarNamesKind::Functions));
          return nullptr;
     }

     const auto* best = SelectBestFunctionCandidate(candidates);
     if (best == nullptr)
     {
          DiagnosticSink::Report(context, overloadDiagnostics::AmbiguousOverload("operator new", source));
          return nullptr;
     }

     const auto& function = best->function;
     if (function->isDeleted)
     {
          DiagnosticSink::Report(context, overloadDiagnostics::SelectedOverloadFailure(
                                               FormatFunctionSignature(function), source, false, true));
          return nullptr;
     }

     auto call = std::unique_ptr<FunctionCallNode, IRDeleter>{
          new (*context.nodeAllocator) FunctionCallNode(function, std::move(arguments), source)};
     auto result = BuildFunctionCallResult(function->returnType, std::move(call), source);
     const auto* pointer = PointerTo(type);
     auto converted = TryStaticCast(result, pointer, source);
     if (!converted) return nullptr;

     if (!expression.Initialiser() && !IsClass(type)) return std::move(*converted);

     const auto* address = LowerExpressionLoaded(std::move(*converted), this->_built);
     if (address == nullptr) return nullptr;
     const bool braced = dynamic_cast<const ast::InitialiserListNode*>(expression.Initialiser().get()) != nullptr;

     InitialiseAtAddress(
          type, address, expression.Initialiser() ? &expression.Initialiser() : nullptr,
          braced ? ast::InitialisationType::BracedInitialiser : ast::InitialisationType::ParenthesisedExpressionList,
          expression.Initialiser() ? ObjectInitialisationMode::Explicit : ObjectInitialisationMode::Default, source);

     return std::make_unique<PRValue>(pointer,
                                      std::unique_ptr<SSARegisterReferenceNode, IRDeleter>{
                                           new (*context.nodeAllocator) SSARegisterReferenceNode(address, source)},
                                      false);
}

ecpps::ir::IR::CastAttempt ecpps::ir::IR::TryStaticCast(Expression& operand, typeSystem::NonowningTypePointer target,
                                                        const Location& source) const
{
     if (operand == nullptr || target == nullptr) return std::unexpected(CastFailure::Invalid);

     if (IsReference(target))
     {
          const auto* toReference = target->CastTo<typeSystem::ReferenceType>();
          const auto* referencee = toReference->BaseType();
          const auto* targetQualified = referencee->CastTo<typeSystem::QualifiedType>();
          const auto* sourceQualified = operand->Type()->CastTo<typeSystem::QualifiedType>();
          const bool castsAwayQualifiers = (sourceQualified != nullptr && sourceQualified->IsConst() &&
                                            (targetQualified == nullptr || !targetQualified->IsConst())) ||
                                           (sourceQualified != nullptr && sourceQualified->IsVolatile() &&
                                            (targetQualified == nullptr || !targetQualified->IsVolatile()));

          const bool isReferenceRelated = typeSystem::IsReferenceRelated(referencee, operand->Type());
          if (isReferenceRelated && castsAwayQualifiers) return std::unexpected(CastFailure::CastsAwayQualifiers);
          if (isReferenceRelated)
          {
               if (!typeSystem::IsReferenceCompatible(referencee, operand->Type()))
                    return std::unexpected(CastFailure::Invalid);
               const auto wasConstexpr = operand->IsConstantExpression();
               if (toReference->GetKind() == typeSystem::ReferenceType::Kind::LValue && operand->IsLValue())
                    return std::make_unique<LValue>(referencee, std::move(*operand).Value(), wasConstexpr);
               if (toReference->GetKind() == typeSystem::ReferenceType::Kind::RValue)
                    return std::make_unique<XValue>(referencee, std::move(*operand).Value(), wasConstexpr);
               return std::unexpected(CastFailure::Invalid);
          }
     }

     const auto* toPointer = target->CastTo<typeSystem::PointerType>();
     const auto* fromPointer = operand->Type()->CastTo<typeSystem::PointerType>();

     if (toPointer != nullptr && fromPointer != nullptr)
     {
          const auto* to = toPointer->BaseType();
          const auto* from = fromPointer->BaseType();
          if ((to->CastTo<typeSystem::VoidType>() != nullptr && IsObject(from)) ||
              (from->CastTo<typeSystem::VoidType>() != nullptr && IsObject(to)))
          {
               while (const auto* array = from->CastTo<typeSystem::ArrayType>()) from = array->ElementType();
               while (const auto* array = to->CastTo<typeSystem::ArrayType>()) to = array->ElementType();
               const auto* fromQualified = from->CastTo<typeSystem::QualifiedType>();
               const auto* toQualified = to->CastTo<typeSystem::QualifiedType>();
               if (fromQualified != nullptr &&
                   ((fromQualified->IsConst() && (toQualified == nullptr || !toQualified->IsConst())) ||
                    (fromQualified->IsVolatile() && (toQualified == nullptr || !toQualified->IsVolatile()))))
                    return std::unexpected(CastFailure::Invalid);
          }
          else if (!toPointer->CompareTo(fromPointer).IsValid())
               return std::unexpected(CastFailure::Invalid);

          const auto wasConstexpr = operand->IsConstantExpression();
          return std::make_unique<PRValue>(target,
                                           std::unique_ptr<high::PointerConversionNode, IRDeleter>(
                                                new (*this->GetContext().nodeAllocator)
                                                     high::PointerConversionNode(std::move(operand), target, source)),
                                           wasConstexpr);
     }
     if (IsBoolean(target)) return ConvertTo(std::move(operand), target, true);
     const auto* integer = target->CastTo<typeSystem::IntegralType>();
     if (integer == nullptr || operand->Type()->CastTo<typeSystem::IntegralType>() == nullptr)
          return std::unexpected(CastFailure::Unsupported);
     if (integer->IsConst() || integer->IsVolatile())
     {
          auto request = ResolvedTypeToRequest(integer, false, false);
          request.qualifiers = typeSystem::Qualifiers::None;
          integer = GetTypeContext().Get(request)->CastTo<typeSystem::IntegralType>();
     }
     return ConvertIntegral(std::move(operand), integer);
}

ecpps::ir::IR::CastAttempt ecpps::ir::IR::TryDynamicCast([[maybe_unused]] Expression& operand,
                                                         [[maybe_unused]] typeSystem::NonowningTypePointer target,
                                                         [[maybe_unused]] const Location& source) const
{
     return std::unexpected(CastFailure::Unsupported);
}

ecpps::ir::IR::CastAttempt ecpps::ir::IR::TryConstCast(Expression& operand, typeSystem::NonowningTypePointer target,
                                                       const Location& source) const
{
     if (operand == nullptr || target == nullptr) return std::unexpected(CastFailure::Invalid);

     const auto* from = operand->Type();
     const auto wasConstexpr = operand->IsConstantExpression();
     if (const auto* reference = target->CastTo<typeSystem::ReferenceType>())
     {
          const auto* to = reference->BaseType();
          if ((!IsObject(to) && !IsArray(to)) || !typeSystem::IsSimilar(from, to))
               return std::unexpected(CastFailure::Invalid);
          if (reference->GetKind() == typeSystem::ReferenceType::Kind::LValue)
          {
               if (!operand->IsLValue()) return std::unexpected(CastFailure::Invalid);
               return std::make_unique<LValue>(to, std::move(*operand).Value(), wasConstexpr);
          }
          if (!operand->IsGLValue() && !IsClass(from)) return std::unexpected(CastFailure::Invalid);
          return std::make_unique<XValue>(to, std::move(*operand).Value(), wasConstexpr);
     }

     const auto* pointer = target->CastTo<typeSystem::PointerType>();
     if (pointer == nullptr)
     {
          if (!typeSystem::IsSimilar(from, target)) return std::unexpected(CastFailure::Invalid);
          if (operand->IsGLValue())
               operand = std::make_unique<PRValue>(from, std::move(*operand).Value(), wasConstexpr);
          return std::make_unique<PRValue>(target, std::move(*operand).Value(), wasConstexpr);
     }
     if (pointer->BaseType()->CastTo<typeSystem::FunctionType>() != nullptr)
          return std::unexpected(CastFailure::Invalid);

     if (const auto* array = from->CastTo<typeSystem::ArrayType>()) from = this->PointerTo(array->ElementType());

     const bool isNullptr = from->CastTo<typeSystem::NullptrType>() != nullptr;
     if (!isNullptr && !typeSystem::IsSimilar(from, target)) return std::unexpected(CastFailure::Invalid);

     if (IsArray(operand->Type())) operand = this->ConvertTo(std::move(operand), from);

     return std::make_unique<PRValue>(target,
                                      std::unique_ptr<high::PointerConversionNode, IRDeleter>(
                                           new (*this->GetContext().nodeAllocator)
                                                high::PointerConversionNode(std::move(operand), target, source)),
                                      wasConstexpr);
}

ecpps::ir::IR::CastAttempt ecpps::ir::IR::TryReinterpretCast([[maybe_unused]] Expression& operand,
                                                             [[maybe_unused]] typeSystem::NonowningTypePointer target,
                                                             [[maybe_unused]] const Location& source) const
{
     return std::unexpected(CastFailure::Unsupported);
}

Expression ecpps::ir::IR::ParseThisExpression(const Location& source)
{
     if (!this->_objectInitialisationStack.empty())
     {
          const auto* objectType = this->_objectInitialisationStack.back().type;
          return std::make_unique<PRValue>(this->PointerTo(objectType),
                                           std::unique_ptr<high::ThisExpressionNode, IRDeleter>{new (
                                                *this->GetContext().nodeAllocator) high::ThisExpressionNode(source)},
                                           false);
     }

     for (const auto& context : this->GetContext().contextSequence | std::views::reverse)
     {
          const auto* function = dynamic_cast<const FunctionContext*>(context.get());
          if (function == nullptr || function->thisType == nullptr) continue;
          return std::make_unique<PRValue>(function->thisType,
                                           std::unique_ptr<high::ThisExpressionNode, IRDeleter>{new (
                                                *this->GetContext().nodeAllocator) high::ThisExpressionNode(source)},
                                           false);
     }

     DiagnosticSink::Report(
          this->GetContext(),
          diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
               "'this' is only available in a non-static member function or member initialiser", source));
     return nullptr;
}

Expression ecpps::ir::IR::ParseFunctionAddress(const ast::IdentifierNode& expression)
{
     return ParseFunctionAddress(expression, nullptr);
}

bool ecpps::ir::IR::IsLocalFunctionName(const std::string& name) const
{
     for (const auto& context : this->GetContext().contextSequence | std::views::reverse)
     {
          const auto* function = dynamic_cast<const FunctionScope*>(&context->GetScope());
          if (function == nullptr) continue;
          if (std::ranges::any_of(function->Locals(),
                                  [&name](const FunctionScope::LocalEntity& local)
                                  {
                                       return std::holds_alternative<Variable>(local.local) &&
                                              std::get<Variable>(local.local).Name().value_or("") == name;
                                  }) ||
              std::ranges::any_of(function->parameters,
                                  [&name](const FunctionScope::Parameter& parameter)
                                  {
                                       return parameter.name == name;
                                  }))
               return true;
     }
     return false;
}

Expression ecpps::ir::IR::ParseFunctionAddress(const ast::IdentifierNode& expression,
                                               typeSystem::NonowningTypePointer targetType)
{
     const std::string name{expression.Value().View()};
     if (IsLocalFunctionName(name)) return nullptr;

     std::vector<std::shared_ptr<FunctionScope>> candidates{};
     for (const auto& context : this->GetContext().contextSequence | std::views::reverse)
     {
          candidates = context->GetScope().Lookup<ScopeNameKind::Function>(name);
          if (!candidates.empty()) break;
     }
     if (candidates.empty()) return nullptr;

     if (targetType != nullptr)
     {
          if (const auto* reference = targetType->CastTo<typeSystem::ReferenceType>())
               targetType = reference->BaseType();
          const auto* targetPointer = targetType->CastTo<typeSystem::PointerType>();
          const auto* targetFunction = targetPointer != nullptr
                                            ? targetPointer->BaseType()->CastTo<typeSystem::FunctionType>()
                                            : targetType->CastTo<typeSystem::FunctionType>();
          if (targetFunction != nullptr)
          {
               std::vector<Expression> matches{};
               for (auto& candidate : candidates)
               {
                    auto function = ParseFunctionAddress(candidate, expression.Source());
                    if (function == nullptr || !targetType->CompareTo(function->Type()).IsValid()) continue;
                    matches.push_back(std::move(function));
               }
               if (matches.size() == 1) return std::move(matches.front());
               if (matches.size() > 1)
               {
                    DiagnosticSink::Report(
                         this->GetContext(),
                         diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                              "Ambiguous overloaded function for target type '" + targetType->RawName() + "'",
                              expression.Source()));
                    return nullptr;
               }
               if (candidates.size() > 1)
               {
                    DiagnosticSink::Report(
                         this->GetContext(),
                         diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                              "No overloaded function matches target type '" + targetType->RawName() + "'",
                              expression.Source()));
                    return nullptr;
               }
          }
     }

     if (candidates.size() > 1)
     {
          DiagnosticSink::Report(
               this->GetContext(),
               diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                    "Cannot take the address of an overloaded function without a target type", expression.Source()));
          return nullptr;
     }

     return ParseFunctionAddress(std::move(candidates.front()), expression.Source());
}

Expression ecpps::ir::IR::ParseFunctionAddress(const ast::SimpleTemplateIdNode& expression, const Scope* lookupScope)
{
     const auto result = this->GetContext().FindAndInstantiate(expression, lookupScope);
     const auto* function = std::get_if<std::shared_ptr<FunctionScope>>(&result);
     if (function == nullptr || *function == nullptr) return nullptr;
     return ParseFunctionAddress(*function, expression.Source());
}

Expression ecpps::ir::IR::ParseFunctionAddress(const ast::QualifiedIdNode& expression)
{
     const auto& path = expression.Path();
     if (path.size() != 2 || dynamic_cast<const ast::GlobalScopeNode*>(path.front().get()) == nullptr) return nullptr;
     const auto* templateId = dynamic_cast<const ast::SimpleTemplateIdNode*>(path.back().get());
     if (templateId == nullptr) return nullptr;
     return ParseFunctionAddress(*templateId, this->GetContext().globalScope.get());
}

Expression ecpps::ir::IR::ParseFunctionAddress(std::shared_ptr<FunctionScope> found, const Location& source)
{
     if (found->memberClassInfo != nullptr && !found->isStatic) return nullptr;

     FunctionRequest functionRequest{};
     functionRequest.returnType = found->returnType;
     functionRequest.isVariadic = found->isVariadic;
     functionRequest.isNoexcept = found->isNoexcept;
     functionRequest.languageLinkage =
          found->linkage == abi::Linkage::CLinkage ? typeSystem::LanguageLinkage::C : typeSystem::LanguageLinkage::Cpp;
     functionRequest.parameterTypes.reserve(found->parameters.size());
     for (const auto& parameter : found->parameters)
     {
          const auto* parameterType = parameter.type;
          if (const auto* qualified = parameterType->CastTo<typeSystem::QualifiedType>();
              qualified != nullptr && qualified->qualifiers() != typeSystem::Qualifiers::None)
          {
               auto unqualified = ResolvedTypeToRequest(parameterType, false, false);
               unqualified.qualifiers = typeSystem::Qualifiers::None;
               parameterType = GetTypeContext().Get(unqualified);
          }
          functionRequest.parameterTypes.push_back(parameterType);
     }

     TypeRequest typeRequest{};
     typeRequest.kind = TypeKind::Compound;
     typeRequest.data = std::move(functionRequest);
     const auto* functionType = GetTypeContext().Get(typeRequest);
     TypeRequest pointerRequest{};
     pointerRequest.kind = TypeKind::Compound;
     pointerRequest.data = PointerRequest{.elementType = functionType};
     const auto* pointerType = GetTypeContext().Get(pointerRequest);

     auto functionAddress = std::make_unique<PRValue>(pointerType,
                                                      std::unique_ptr<high::FunctionAddressNode, IRDeleter>{
                                                           new (*this->GetContext().nodeAllocator)
                                                                high::FunctionAddressNode(std::move(found), source)},
                                                      false);
     auto functionDesignator = std::unique_ptr<high::DereferenceNode, IRDeleter>{
          new (*this->GetContext().nodeAllocator) high::DereferenceNode(std::move(functionAddress), source)};
     return std::make_unique<LValue>(functionType, std::move(functionDesignator), false);
}

Expression ecpps::ir::IR::ParseIdExpression(const ast::IdentifierNode& expression)
{
     const std::string name{expression.Value().View()};

     if (name == "this") return this->ParseThisExpression(expression.Source());

     const auto lookupLocal = [&] -> Expression
     {
          bool isInnermostContext = true;
          for (const auto& context : this->GetContext().contextSequence | std::views::reverse)
          {
               if (!isInnermostContext && !this->_objectInitialisationStack.empty() &&
                   this->_objectInitialisationStack.back().allowLocalLookup)
                    break;
               isInnermostContext = false;
               const auto* functionScope = dynamic_cast<const FunctionScope*>(&context->GetScope());
               if (functionScope == nullptr) continue;
               for (const auto& local : functionScope->Locals() | std::views::reverse)
               {
                    if (!std::holds_alternative<Variable>(local.local)) continue;
                    const auto& variable = std::get<Variable>(local.local);
                    if (variable.Name().value_or("__unknown_local") != name) continue;
                    if (const auto* referenceType = variable.type->CastTo<typeSystem::ReferenceType>())
                    {
                         auto referenceStorage = std::make_unique<LValue>(
                              PointerTo(referenceType->BaseType()),
                              std::unique_ptr<ReferenceNode, IRDeleter>{
                                   new (*this->GetContext().nodeAllocator) ReferenceNode(
                                        variable.Name().value_or("__unknown_local"), expression.Source())},
                              false);
                         return std::make_unique<LValue>(
                              referenceType->BaseType(),
                              std::unique_ptr<high::DereferenceNode, IRDeleter>{
                                   new (*this->GetContext().nodeAllocator)
                                        high::DereferenceNode(std::move(referenceStorage), expression.Source())},
                              false);
                    }
                    return std::make_unique<LValue>(
                         variable.type,
                         std::unique_ptr<ReferenceNode, IRDeleter>{
                              new (*this->GetContext().nodeAllocator)
                                   ReferenceNode(variable.Name().value_or("__unknown_local"), expression.Source())},
                         false);
               }
          }
          return nullptr;
     };

     if (!this->_objectInitialisationStack.empty() && this->_objectInitialisationStack.back().allowLocalLookup)
          if (auto local = lookupLocal(); local != nullptr) return local;

     if (!this->_objectInitialisationStack.empty())
     {
          const auto& active = this->_objectInitialisationStack.back();
          const auto* classType = active.type->CastTo<typeSystem::ClassType>();
          if (classType != nullptr)
               for (const auto& field : classType->Info().fields)
                    if (!field.name.empty() && field.name == name)
                    {
                         auto objectPointer = std::make_unique<PRValue>(
                              this->PointerTo(active.type),
                              std::unique_ptr<high::ThisExpressionNode, IRDeleter>{new (
                                   *this->GetContext().nodeAllocator) high::ThisExpressionNode(expression.Source())},
                              false);
                         return this->BuildMemberAccess(std::move(objectPointer), classType->Info(), field,
                                                        expression.Source());
                    }
     }
     else
     {
          for (const auto& context : this->GetContext().contextSequence | std::views::reverse)
          {
               const auto* function = dynamic_cast<const FunctionContext*>(context.get());
               if (function == nullptr || function->thisType == nullptr) continue;
               const auto* thisPointer = function->thisType->CastTo<typeSystem::PointerType>();
               const auto* classType =
                    thisPointer != nullptr ? thisPointer->BaseType()->CastTo<typeSystem::ClassType>() : nullptr;
               if (classType == nullptr) break;
               for (const auto& field : classType->Info().fields)
                    if (!field.name.empty() && field.name == name)
                    {
                         auto objectPointer = std::make_unique<PRValue>(
                              function->thisType,
                              std::unique_ptr<high::ThisExpressionNode, IRDeleter>{new (
                                   *this->GetContext().nodeAllocator) high::ThisExpressionNode(expression.Source())},
                              false);
                         return this->BuildMemberAccess(std::move(objectPointer), classType->Info(), field,
                                                        expression.Source());
                    }
               break;
          }
     }

     if (this->_objectInitialisationStack.empty())
          if (auto local = lookupLocal(); local != nullptr) return local;

     for (const auto& context : this->GetContext().contextSequence | std::views::reverse)
     {
          const auto& constants = context->GetScope().templateConstants;
          if (const auto it = constants.find(name); it != constants.end())
          {
               const auto& [type, value] = it->second;
               return std::make_unique<PRValue>(
                    type,
                    std::unique_ptr<IntegralNode, IRDeleter>{new (*this->GetContext().nodeAllocator)
                                                                  IntegralNode(value, expression.Source())},
                    true);
          }
     }

     if (auto function = ParseFunctionAddress(expression); function != nullptr) return function;

     std::string errorMessage = "Unresolved identifier " + name;

     auto mainError = std::make_unique<diagnostics::UnresolvedSymbolError>(name, errorMessage, expression.Source());

     auto similarNames = CollectSimilarIdentifierNames(name, this->GetContext().contextSequence);
     if (!similarNames.empty())
     {
          auto didYouMeanNote =
               std::make_unique<diagnostics::Information>("note", "Did you mean:", expression.Source());

          for (const auto& [similarName, distance] : similarNames)
          {
               didYouMeanNote->SubDiagnostics().push_back(
                    std::make_unique<diagnostics::Information>("", "    " + similarName, expression.Source()));
          }

          mainError->SubDiagnostics().push_back(std::move(didYouMeanNote));
     }

     DiagnosticSink::Report(this->GetContext(), std::move(mainError));

     return nullptr;
}

Expression ecpps::ir::IR::ParseExpression(const ast::NodePointer& expression)
{
     if (expression == nullptr) return nullptr;

     if (const auto* boolean = dynamic_cast<const ast::BooleanLiteralNode*>(expression.get()))
     {
          const auto* type = GetTypeContext().Get(TypeRequest{.kind = TypeKind::Fundamental, .data = BooleanRequest{}});
          return std::make_unique<PRValue>(
               type,
               std::unique_ptr<IntegralNode, IRDeleter>{new (*this->GetContext().nodeAllocator)
                                                             IntegralNode(boolean->Value(), boolean->Source())},
               true);
     }

     if (auto* const integerLiteral = dynamic_cast<ast::IntegerLiteralNode*>(expression.get());
         integerLiteral != nullptr)
          return std::make_unique<PRValue>(typeSystem::g_int.get(),
                                           std::unique_ptr<ir::IntegralNode, IRDeleter>{
                                                new (*this->GetContext().nodeAllocator)
                                                     ir::IntegralNode(integerLiteral->Value(), expression->Source())},
                                           true);

     if (auto* const characterLiteral = dynamic_cast<ast::CharacterLiteralNode*>(expression.get());
         characterLiteral != nullptr)
          return std::make_unique<PRValue>(
               typeSystem::g_char.get(),
               std::unique_ptr<ir::IntegralNode, IRDeleter>{new (*this->GetContext().nodeAllocator) ir::IntegralNode(
                    static_cast<std::uint64_t>(characterLiteral->Value()), expression->Source())},
               true);
     if (auto* const binaryExpression = dynamic_cast<ast::BinaryOperatorNode*>(expression.get());
         binaryExpression != nullptr)
          return this->ParseBinaryExpression(*binaryExpression);
     if (auto* const subscriptExpression = dynamic_cast<ast::SubscriptOperatorNode*>(expression.get());
         subscriptExpression != nullptr)
          return this->ParseSubscriptOperatorExpression(*subscriptExpression);
     if (auto* const unaryExpression = dynamic_cast<ast::UnaryOperatorNode*>(expression.get());
         unaryExpression != nullptr)
          return this->ParseUnaryExpression(*unaryExpression);
     if (auto* const functionCall = dynamic_cast<ast::CallOperatorNode*>(expression.get()); functionCall != nullptr)
          return this->ParseCallExpression(*functionCall);
     if (dynamic_cast<ast::ThisNode*>(expression.get()) != nullptr)
          return this->ParseThisExpression(expression->Source());
     if (auto* const identifier = dynamic_cast<ast::IdentifierNode*>(expression.get()); identifier != nullptr)
          return this->ParseIdExpression(*identifier);
     if (auto* const templateId = dynamic_cast<ast::SimpleTemplateIdNode*>(expression.get()); templateId != nullptr)
          return this->ParseFunctionAddress(*templateId);
     if (auto* const qualifiedId = dynamic_cast<ast::QualifiedIdNode*>(expression.get()); qualifiedId != nullptr)
          if (auto function = this->ParseFunctionAddress(*qualifiedId); function != nullptr) return function;
     if (auto* const stringLiteral = dynamic_cast<ast::StringLiteralNode*>(expression.get()); stringLiteral != nullptr)
          return this->ParseStringLiteral(*stringLiteral);
     if (auto* const sizeofNode = dynamic_cast<ast::SizeOfNode*>(expression.get()); sizeofNode != nullptr)
          return this->ParseSizeofExpression(*sizeofNode);
     if (auto* const alignofNode = dynamic_cast<ast::AlignOfNode*>(expression.get()); alignofNode != nullptr)
          return this->ParseAlignofExpression(*alignofNode);
     if (auto* const castNode = dynamic_cast<ast::CastNode*>(expression.get()); castNode != nullptr)
          return this->ParseCastExpression(*castNode);
     if (auto* const nullptrNode = dynamic_cast<ast::NullptrNode*>(expression.get()); nullptrNode != nullptr)
          return this->ParseNullptrLiteral(*nullptrNode);
     if (auto* const newNode = dynamic_cast<ast::NewExpressionNode*>(expression.get()); newNode != nullptr)
          return this->ParseNewExpression(*newNode);

     DiagnosticSink::Report(this->GetContext(),
                            diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                                 expression->ToString(0) + " cannot appear in this context.", expression->Source()));

     return nullptr;
}

Expression ecpps::ir::IR::ParseExpression(const ast::NodePointer& expression,
                                          typeSystem::NonowningTypePointer targetType)
{
     if (expression == nullptr) return nullptr;
     const auto diagnosticsBefore = DiagnosticSink::List(this->GetContext()).size();
     if (const auto* identifier = dynamic_cast<const ast::IdentifierNode*>(expression.get()))
     {
          if (auto function = ParseFunctionAddress(*identifier, targetType); function != nullptr) return function;
          if (DiagnosticSink::List(this->GetContext()).size() != diagnosticsBefore) return nullptr;
     }
     if (const auto* unary = dynamic_cast<const ast::UnaryOperatorNode*>(expression.get());
         unary != nullptr && unary->Value() == ast::Operator::Asterisk)
     {
          auto operand = ParseExpression(unary->Operand(), targetType);
          if (operand == nullptr) return nullptr;
          return ParseDereferenceExpression(std::move(operand), unary->Source());
     }
     if (const auto* unary = dynamic_cast<const ast::UnaryOperatorNode*>(expression.get());
         unary != nullptr && unary->Value() == ast::Operator::Ampersand)
     {
          Expression function{};
          if (const auto* identifier = dynamic_cast<const ast::IdentifierNode*>(unary->Operand().get()))
               function = ParseFunctionAddress(*identifier, targetType);
          else if (const auto* templateId = dynamic_cast<const ast::SimpleTemplateIdNode*>(unary->Operand().get()))
               function = ParseFunctionAddress(*templateId);
          else if (const auto* qualifiedId = dynamic_cast<const ast::QualifiedIdNode*>(unary->Operand().get()))
               function = ParseFunctionAddress(*qualifiedId);
          if (function != nullptr) return ParseAddressOfExpression(std::move(function), unary->Source());
          if (DiagnosticSink::List(this->GetContext()).size() != diagnosticsBefore) return nullptr;
     }
     return ParseExpression(expression);
}

ecpps::ir::MatchingScore ecpps::ir::IR::MatchFunction(const std::shared_ptr<FunctionScope>& function,
                                                      const std::vector<Expression>& arguments,
                                                      std::vector<std::size_t>* argumentCosts)
{
     if (argumentCosts != nullptr)
     {
          argumentCosts->clear();
          argumentCosts->reserve(arguments.size());
     }
     const auto fixedArgumentCount = std::min(arguments.size(), function->parameters.size());
     if (arguments.size() < function->parameters.size())
          for (std::size_t index = arguments.size(); index < function->parameters.size(); index++)
               if (!function->parameters[index].hasDefaultArgument) return MatchingScore::NotMatching;
     if (arguments.size() > function->parameters.size() && !function->isVariadic) return MatchingScore::NotMatching;

     std::size_t totalCost{};

     for (std::size_t index = 0; index < fixedArgumentCount; index++)
     {
          const auto& argument = arguments[index];
          const auto& parameter = function->parameters[index];
          if (argument == nullptr) return MatchingScore::NotMatching;
          const auto cost = ConstructorArgumentCost(parameter.type, argument);
          if (!cost.has_value() || *cost > std::numeric_limits<std::size_t>::max() - totalCost)
               return MatchingScore::NotMatching;
          totalCost += *cost;
          if (argumentCosts != nullptr) argumentCosts->push_back(*cost);
     }
     if (arguments.size() > fixedArgumentCount)
     {
          const auto ellipsisCost = std::numeric_limits<std::size_t>::max() / 2;
          if (ellipsisCost > std::numeric_limits<std::size_t>::max() - totalCost) return MatchingScore::NotMatching;
          totalCost += ellipsisCost;
          if (argumentCosts != nullptr)
               argumentCosts->insert(argumentCosts->end(), arguments.size() - fixedArgumentCount, ellipsisCost);
     }

     if (totalCost >= std::to_underlying(MatchingScore::MaxScore)) return MatchingScore::NotMatching;
     return static_cast<MatchingScore>(std::to_underlying(MatchingScore::MaxScore) - totalCost);
}

ecpps::ir::MatchingScore ecpps::ir::ImplicitConversion::Rank(void) const noexcept
{
     if (!this->isValid || !this->typeSequence.IsValid()) return MatchingScore::MaxScore;

     MatchingScore cost = MatchingScore::NotMatching;

     for (const auto kind : this->typeSequence.Sequence()) cost += std::to_underlying(kind);

     switch (this->refKind)
     {
     case RefBindingKind::None: break;
     case RefBindingKind::LValueRef: cost += 2; break;
     case RefBindingKind::ConstLValueRef: cost += 3; break;
     case RefBindingKind::RValueRef: cost += 4; break;
     case RefBindingKind::ConstRValueRef: cost += 5; break;
     case RefBindingKind::BindToTemporary: cost += 6; break;
     case RefBindingKind::IllFormed: return MatchingScore::MaxScore;
     }

     return cost;
}

ecpps::ir::ImplicitConversion ecpps::ir::MatchImplicitConversion(const Expression& expression,
                                                                 typeSystem::NonowningTypePointer type)
{
     ImplicitConversion::RefBindingKind referenceKind{};
     referenceKind = expression->IsPRValue() ? ImplicitConversion::RefBindingKind::BindToTemporary
                                             : ImplicitConversion::RefBindingKind::None;

     return ImplicitConversion{type->CompareTo(expression->Type()), referenceKind, true};
}
