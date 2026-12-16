#include <TypeSystem/TypeBase.h>
#include <algorithm>
#include <cstddef>
#include <format>
#include <functional>
#include <iterator>
#include <limits>
#include <memory>
#include <optional>
#include <ranges>
#include <string>
#include <tuple>
#include <utility>
#include <variant>
#include <vector>
#include "Execution/ClassInheritance.h"
#include "Execution/Context.h"
#include "Execution/Diagnostics.h"
#include "Execution/Expressions.h"
#include "Execution/HighLevel.h"
#include "Execution/IR.h"
#include "Execution/NodeBase.h"
#include "Execution/Operations.h"
#include "Execution/OverloadDiagnostics.h"
#include "Parsing/ASTs/General.h"
#include "Shared/BumpAllocator.h"
#include "Shared/RangeCompat.h"
#include "TypeSystem/ArithmeticTypes.h"
#include "TypeSystem/ClassInfo.h"
#include "TypeSystem/ClassType.h"

#include "Execution/IR.Internal.h"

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

struct ExplicitConstDeclaration
{
     std::string name;
     ecpps::Location source;
};

static std::optional<ExplicitConstDeclaration> ExplicitConstLocalDeclaration(const ecpps::Expression& expression,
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
                         return ExplicitConstDeclaration{
                              .name = variable->Name().value_or("<anonymous>"),
                              .source = variable->declarationSource,
                         };
     return std::nullopt;
}

static bool SameLocation(const ecpps::Location& left, const ecpps::Location& right)
{
     return left.line == right.line && left.position == right.position && left.endPosition == right.endPosition;
}

static bool IsExplicitConstLocalReference(const ecpps::Expression& expression,
                                          const std::optional<ExplicitConstDeclaration>& editedDeclaration,
                                          const ecpps::ir::Context& context)
{
     const auto argumentDeclaration = ExplicitConstLocalDeclaration(expression, context);
     return editedDeclaration.has_value() && argumentDeclaration.has_value() &&
            editedDeclaration->name == argumentDeclaration->name &&
            SameLocation(editedDeclaration->source, argumentDeclaration->source);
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
                                        const std::vector<ecpps::Expression>& arguments)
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

static std::optional<std::vector<ecpps::Expression>> MakeSuggestionArgumentProbes(
     const std::vector<ecpps::ir::FunctionScope::Parameter>& parameters,
     const std::vector<ecpps::Expression>& arguments, const std::optional<ExplicitConstDeclaration>& editedDeclaration,
     const ecpps::ir::Context& context, ecpps::ir::TypeContext& typeContext)
{
     if (!CanModelSuggestionArguments(parameters, arguments)) return std::nullopt;
     std::vector<ecpps::Expression> probes{};
     probes.reserve(arguments.size());
     for (const auto& argument : arguments)
     {
          const auto* argumentType = argument->Type();
          if (IsExplicitConstLocalReference(argument, editedDeclaration, context))
          {
               const auto* classType = argumentType->CastTo<ecpps::typeSystem::ClassType>();
               argumentType = RemoveConstFromClassType(classType, typeContext);
          }
          probes.push_back(ecpps::ir::detail::MakeExpressionProbe(argument, argumentType, *context.nodeAllocator));
     }
     return probes;
}

struct ecpps::ir::IR::MemberReceiver
{
     IR* ir;
     const ecpps::typeSystem::ClassType* classType;
     bool receiverIsLvalue;
     [[nodiscard]] std::vector<std::string> Failures(const std::shared_ptr<FunctionScope>& function) const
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
          if (function->memberFunctionInfo.refQualifier == ecpps::abi::MemberRefQualifier::LValue && !receiverIsLvalue)
               failures.emplace_back(
                    "The implied object argument is an rvalue, but the implicit object parameter is an lvalue "
                    "reference");
          if (function->memberFunctionInfo.refQualifier == ecpps::abi::MemberRefQualifier::RValue && receiverIsLvalue)
               failures.emplace_back(
                    "The implied object argument is an lvalue, but the implicit object parameter is an rvalue "
                    "reference");
          return failures;
     }

     [[nodiscard]] CallCandidates Rank(const std::vector<std::shared_ptr<FunctionScope>>& sameNameCandidates,
                                       const std::vector<Expression>& arguments) const
     {
          CallCandidates ranked;
          for (const auto& candidate : sameNameCandidates)
          {
               std::size_t objectQualificationPenalty{};
               const auto receiverFailures = Failures(candidate);
               if (!candidate->isStatic)
               {
                    if (!receiverFailures.empty()) continue;
                    if (!classType->IsConst() && candidate->memberFunctionInfo.isConst) objectQualificationPenalty++;
                    if (!classType->IsVolatile() && candidate->memberFunctionInfo.isVolatile)
                         objectQualificationPenalty++;
               }
               ranked.Consider(*ir, candidate, arguments, objectQualificationPenalty);
          }
          return ranked;
     }

     [[nodiscard]] auto RankWithoutConst(const std::vector<std::shared_ptr<FunctionScope>>& sameNameCandidates,
                                         const std::vector<Expression>& arguments,
                                         const std::optional<ExplicitConstDeclaration>& constObjectDeclaration) const
     {
          return SelectUniqueBest(
               sameNameCandidates,
               [&](const std::shared_ptr<FunctionScope>& candidate)
                    -> std::optional<std::tuple<MatchingScore, std::size_t>>
               {
                    const auto editedArguments = MakeSuggestionArgumentProbes(
                         candidate->parameters, arguments, constObjectDeclaration, ir->GetContext(), GetTypeContext());
                    if (!editedArguments.has_value()) return std::nullopt;
                    const auto& member = candidate->memberFunctionInfo;
                    if (!candidate->isStatic &&
                        ((classType->IsVolatile() && !member.isVolatile) ||
                         (member.refQualifier == abi::MemberRefQualifier::LValue && !receiverIsLvalue) ||
                         (member.refQualifier == abi::MemberRefQualifier::RValue && receiverIsLvalue)))
                         return std::nullopt;

                    const auto score = ir->MatchFunction(candidate, *editedArguments);
                    if (score == MatchingScore::NotMatching) return std::nullopt;
                    const std::size_t qualificationPenalty =
                         candidate->isStatic
                              ? 0
                              : static_cast<std::size_t>(member.isConst) +
                                     static_cast<std::size_t>(!classType->IsVolatile() && member.isVolatile);
                    return std::tuple{score, std::numeric_limits<std::size_t>::max() - qualificationPenalty};
               });
     }
};

static bool HasCompleteSignature(const ecpps::ir::FunctionScope& function)
{
     if (function.returnType == nullptr || !function.returnType->IsComplete()) return false;

     return std::ranges::all_of(function.parameters,
                                [](const ecpps::ir::FunctionScope::Parameter& parameter)
                                {
                                     return parameter.type != nullptr && parameter.type->IsComplete();
                                });
}

struct ecpps::ir::IR::MemberLookup
{
     const ClassScope* classScope;
     const typeSystem::ClassType* classType;
     const ast::SimpleTemplateIdNode* templateId;
     InternedString memberName;
     Location memberSource;
     Location receiverSource;
     bool receiverIsLvalue;
     std::optional<ExplicitConstDeclaration> constObjectDeclaration;
     std::vector<std::shared_ptr<FunctionScope>> functions{};
     std::vector<InheritedFunctionReceiver> receivers{};

     [[nodiscard]] auto InheritedReceiverFor(const FunctionScope* function) const
     {
          return std::ranges::find(receivers, function, &InheritedFunctionReceiver::function);
     }

     [[nodiscard]] std::optional<typeSystem::Access> DeniedAccess(IR& ir,
                                                                  const std::shared_ptr<FunctionScope>& function) const
     {
          if (!ir.CanAccess(function->memberClassInfo->id, function->memberAccess)) return function->memberAccess;
          const auto inherited = InheritedReceiverFor(function.get());
          if (inherited != receivers.end() && !ir.CanAccess(classType->Info().id, inherited->effectiveAccess))
               return inherited->effectiveAccess;
          return std::nullopt;
     }

     [[nodiscard]] bool SelectedWithoutConst(const MemberReceiver& receiver, const std::vector<Expression>& arguments,
                                             const std::shared_ptr<FunctionScope>& expected) const
     {
          const auto [best, ambiguous] = receiver.RankWithoutConst(functions, arguments, constObjectDeclaration);
          return best.has_value() && !ambiguous && best->first == expected && !expected->isDeleted &&
                 !DeniedAccess(*receiver.ir, expected).has_value() && HasCompleteSignature(*expected);
     }

     [[nodiscard]] static std::string AccessName(const typeSystem::Access access)
     {
          switch (access)
          {
          case typeSystem::Access::Public: return std::string{"public"};
          case typeSystem::Access::Protected: return std::string{"protected"};
          case typeSystem::Access::Private: return std::string{"private"};
          }
          return std::string{"inaccessible"};
     }

     [[nodiscard]] overloadDiagnostics::Candidate Describe(IR& ir, const std::shared_ptr<FunctionScope>& function) const
     {
          overloadDiagnostics::Candidate candidate{
               .signature = detail::FormatFunctionSignature(function),
               .source = function->source,
               .isDeleted = function->isDeleted,
          };
          if (const auto access = DeniedAccess(ir, function)) candidate.access = AccessName(*access);
          return candidate;
     }

     [[nodiscard]] overloadDiagnostics::Candidate DescribeFailure(const MemberReceiver& receiver,
                                                                  const ast::CallOperatorNode& node,
                                                                  const std::vector<Expression>& arguments,
                                                                  const std::shared_ptr<FunctionScope>& function,
                                                                  const detail::CandidateFailureInfo& failureInfo) const
     {
          auto candidate = Describe(*receiver.ir, function);
          for (const auto& [argumentIndex, failure] : failureInfo.parameterFailures)
          {
               Location failureSource = memberSource;
               if (std::cmp_not_equal(argumentIndex, -1) && argumentIndex > 0 &&
                   argumentIndex <= node.Arguments().Size())
                    failureSource = node.Arguments()[argumentIndex - 1]->Source();
               std::optional<std::string> followup{};
               if (std::cmp_not_equal(argumentIndex, -1) && argumentIndex > 0 && argumentIndex <= arguments.size() &&
                   argumentIndex <= function->parameters.size())
               {
                    const auto& argument = arguments[argumentIndex - 1];
                    const auto& parameter = function->parameters[argumentIndex - 1];
                    if (argument != nullptr &&
                        (typeSystem::IsPointer(argument->Type()) || typeSystem::IsArray(argument->Type())) &&
                        !typeSystem::IsPointer(parameter.type) && !typeSystem::IsArray(parameter.type))
                         followup = "Did you mean to dereference the argument?";
               }
               candidate.details.push_back(overloadDiagnostics::CandidateDetail{
                    .message = failure,
                    .source = failureSource,
                    .followup = std::move(followup),
               });
          }
          for (const auto& failure : receiver.Failures(function))
          {
               candidate.details.push_back(
                    overloadDiagnostics::CandidateDetail{.message = failure, .source = receiverSource});
               if (failure == "The implied object argument is const-qualified, but the implicit object parameter "
                              "is not const-qualified" &&
                   constObjectDeclaration.has_value() && SelectedWithoutConst(receiver, arguments, function))
                    candidate.details.push_back(overloadDiagnostics::CandidateDetail{
                         .message = "The implied object argument is declared const here",
                         .source = constObjectDeclaration->source,
                         .followup = "Suggestion: remove const from this declaration",
                    });
          }

          return candidate;
     }

     [[nodiscard]] static bool PreferSuggestion(const overloadDiagnostics::SimilarName& left,
                                                const overloadDiagnostics::SimilarName& right)
     {
          if (left.acceptsArguments != right.acceptsArguments) return left.acceptsArguments > right.acceptsArguments;
          if (left.distance != right.distance) return left.distance < right.distance;
          if (left.argumentFailureCount != right.argumentFailureCount)
               return left.argumentFailureCount < right.argumentFailureCount;
          return left.name < right.name;
     }

     [[nodiscard]] std::vector<overloadDiagnostics::SimilarName> SimilarMembers(
          const MemberReceiver& receiver, const ast::CallOperatorNode& node,
          const std::vector<Expression>& arguments) const
     {
          std::vector<overloadDiagnostics::SimilarName> suggestions{};
          const std::size_t maximumDistance = std::max<std::size_t>(3, memberName.length() / 3);

          for (const auto& function : classScope->functions)
          {
               if (function->Name() == memberName || function->memberClassInfo == nullptr) continue;
               const auto functionName = function->Name().value_or("__unknown");
               const auto distance = detail::LevenshteinDistance(memberName.View(), functionName, maximumDistance);
               if (distance == 0 || distance > maximumDistance) continue;

               auto suggestion = std::ranges::find(suggestions, functionName, &overloadDiagnostics::SimilarName::name);
               if (suggestion == suggestions.end())
               {
                    suggestions.push_back(overloadDiagnostics::SimilarName{
                         .name = functionName,
                         .source = function->source,
                         .distance = distance,
                         .argumentFailureCount = std::numeric_limits<std::size_t>::max(),
                    });
                    suggestion = std::prev(suggestions.end());
               }
               const auto match = receiver.ir->MatchFunction(function, arguments);
               const auto failureInfo = detail::AnalyseCandidateFailure(function, arguments);
               const auto failures = failureInfo.parameterFailures.size();
               suggestion->acceptsArguments = suggestion->acceptsArguments || static_cast<bool>(match);
               suggestion->argumentFailureCount = std::min(suggestion->argumentFailureCount, failures);
               suggestion->candidates.push_back(DescribeFailure(receiver, node, arguments, function, failureInfo));
          }

          for (const auto& field : classType->Info().fields)
          {
               if (field.name.empty() || field.name == memberName) continue;
               const auto distance = detail::LevenshteinDistance(memberName.View(), field.name, maximumDistance);
               if (distance == 0 || distance > maximumDistance) continue;

               auto suggestion = std::ranges::find(suggestions, field.name, &overloadDiagnostics::SimilarName::name);
               if (suggestion == suggestions.end())
                    suggestions.push_back(overloadDiagnostics::SimilarName{
                         .name = field.name,
                         .source = field.source,
                         .distance = distance,
                         .argumentFailureCount = std::numeric_limits<std::size_t>::max(),
                         .isDataMember = true,
                    });
               else
                    suggestion->isDataMember = true;
          }

          std::ranges::sort(suggestions, PreferSuggestion);
          return suggestions;
     }

     [[nodiscard]] std::shared_ptr<FunctionScope> Select(IR& ir, const ast::CallOperatorNode& node,
                                                         const std::vector<Expression>& arguments) const
     {
          const MemberReceiver receiverInfo{
               .ir = &ir,
               .classType = classType,
               .receiverIsLvalue = receiverIsLvalue,
          };
          const auto ranked = receiverInfo.Rank(functions, arguments);
          const auto& candidates = ranked.viable;
          if (candidates.empty())
          {
               auto similarMembers = SimilarMembers(receiverInfo, node, arguments);
               if (functions.empty())
               {
                    const auto dataMember =
                         std::ranges::find(classType->Info().fields, memberName.View(), &typeSystem::ClassField::name);
                    std::optional<Location> dataMemberSource{};
                    if (dataMember != classType->Info().fields.end()) dataMemberSource = dataMember->source;
                    DiagnosticSink::Report(ir.GetContext(), ecpps::ir::overloadDiagnostics::MissingMember(
                                                                 classType->Info().DisplayName(), memberName.Copy(),
                                                                 memberSource, dataMemberSource, similarMembers));
               }
               else
               {
                    std::vector<overloadDiagnostics::Candidate> candidateDiagnostics{};
                    candidateDiagnostics.reserve(functions.size());
                    for (const auto& candidate : functions)
                         candidateDiagnostics.push_back(
                              DescribeFailure(receiverInfo, node, arguments, candidate,
                                              detail::AnalyseCandidateFailure(candidate, arguments)));
                    DiagnosticSink::Report(ir.GetContext(),
                                           ecpps::ir::overloadDiagnostics::NoMatchingOverload(
                                                classType->Info().DisplayName() + "::" + memberName.Copy(),
                                                memberSource, candidateDiagnostics, similarMembers,
                                                overloadDiagnostics::SimilarNamesKind::Members));
               }
               return nullptr;
          }

          const auto* bestCandidate = ranked.Best();
          if (bestCandidate == nullptr)
          {
               std::vector<overloadDiagnostics::Candidate> candidateDiagnostics{};
               candidateDiagnostics.reserve(candidates.size());
               for (const auto& viable : candidates) candidateDiagnostics.push_back(Describe(ir, viable.function));
               DiagnosticSink::Report(ir.GetContext(), ecpps::ir::overloadDiagnostics::AmbiguousOverload(
                                                            classType->Info().DisplayName() + "::" + memberName.Copy(),
                                                            memberSource, candidateDiagnostics));
               return nullptr;
          }

          const auto& candidate = bestCandidate->function;
          const bool isAccessible = !DeniedAccess(ir, candidate).has_value();
          if (!isAccessible || candidate->isDeleted)
          {
               auto candidateDiagnostic = Describe(ir, candidate);
               DiagnosticSink::Report(ir.GetContext(), ecpps::ir::overloadDiagnostics::SelectedOverloadFailure(
                                                            candidateDiagnostic.signature, memberSource, !isAccessible,
                                                            candidate->isDeleted, candidateDiagnostic));
               return nullptr;
          }
          return candidate;
     }
};

std::optional<ecpps::Expression> ecpps::ir::IR::LookupMemberFunctions(const ast::CallOperatorNode& node,
                                                                      const std::vector<Expression>& arguments,
                                                                      Expression& receiverPointer, MemberLookup& lookup)
{
     const auto* classScope = lookup.classScope;
     const auto* classType = lookup.classType;
     const auto* templateId = lookup.templateId;
     const auto& memberName = lookup.memberName;
     const auto& memberSource = lookup.memberSource;
     const auto report = [&](std::string message, const Location& source) -> Expression
     {
          DiagnosticSink::Report(this->GetContext(), diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                                                          std::move(message), source));
          return nullptr;
     };
     const std::string memberNameString = memberName.Copy();
     auto& sameNameCandidates = lookup.functions;
     auto& inheritedFunctionReceivers = lookup.receivers;
     const auto& memberFunctions = classScope->functions;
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

                         const auto* parameters = detail::FunctionTemplateParameters(*info.syntax);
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

     return std::nullopt;
}

ecpps::Expression ecpps::ir::IR::ParseMemberCallExpression(const ast::CallOperatorNode& node,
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
     MemberLookup lookup{
          .classScope = classScope,
          .classType = classType,
          .templateId = templateId,
          .memberName = memberName,
          .memberSource = memberSource,
          .receiverSource = memberAccess.Left()->Source(),
          .receiverIsLvalue = receiverIsLvalue,
          .constObjectDeclaration = constObjectDeclaration,
     };
     if (auto result = LookupMemberFunctions(node, arguments, receiverPointer, lookup)) return std::move(*result);
     const auto candidate = lookup.Select(*this, node, arguments);
     if (!candidate) return nullptr;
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
          else if (!detail::InstantiateSelectedFunction(GetContext(), candidate, memberSource))
               return nullptr;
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
          if (const auto inherited = lookup.InheritedReceiverFor(candidate.get()); inherited != lookup.receivers.end())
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

     return BuildSelectedCall(candidate, std::move(evaluatedArguments), node.Source());
}

ecpps::Expression ecpps::ir::IR::ParseMemberOperatorCall(const std::string_view name, ecpps::Expression object,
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
     std::vector<std::shared_ptr<FunctionScope>> sameNameCandidates{};
     const MemberReceiver receiverInfo{.ir = this, .classType = classType, .receiverIsLvalue = receiverIsLvalue};
     const auto selectedAfterRemovingConst = [&](const std::shared_ptr<FunctionScope>& expected)
     {
          const auto [best, ambiguous] =
               receiverInfo.RankWithoutConst(sameNameCandidates, arguments, constObjectDeclaration);
          if (!best.has_value() || ambiguous || best->first != expected || expected->isDeleted ||
              !this->CanAccess(expected->memberClassInfo->id, expected->memberAccess) ||
              !HasCompleteSignature(*expected))
               return false;

          const auto editedArguments = MakeSuggestionArgumentProbes(
               expected->parameters, arguments, constObjectDeclaration, this->GetContext(), GetTypeContext());
          if (!editedArguments.has_value()) return false;
          if ((name == "operator+" || name == "operator-") && editedArguments->size() == 1)
          {
               const auto* unqualifiedType = RemoveConstFromClassType(classType, GetTypeContext());
               auto objectProbe =
                    detail::MakeExpressionProbe(object, unqualifiedType, *this->GetContext().nodeAllocator);
               if (detail::SelectBuiltinArithmeticType(this->GetContext(), objectProbe, editedArguments->front())
                        .has_value())
                    return false;
          }
          return true;
     };
     const auto makeCandidateDiagnostic = [&](const std::shared_ptr<FunctionScope>& candidate)
     {
          overloadDiagnostics::Candidate diagnostic{
               .signature = detail::FormatFunctionSignature(candidate),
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
                    diagnostic.details.push_back(overloadDiagnostics::CandidateDetail{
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
               while (requiredCount > 0 && candidate->parameters[requiredCount - 1].hasDefaultArgument) requiredCount--;
               if (arguments.size() < requiredCount)
                    diagnostic.details.push_back(overloadDiagnostics::CandidateDetail{
                         .message = std::format("Expected at least {} argument{}, got {}", requiredCount,
                                                requiredCount == 1 ? "" : "s", arguments.size()),
                         .source = source,
                    });
          }
          if (arguments.size() > candidate->parameters.size() && !candidate->isVariadic)
               for (std::size_t index = candidate->parameters.size(); index < arguments.size(); index++)
                    diagnostic.details.push_back(overloadDiagnostics::CandidateDetail{
                         .message = std::format("Argument {} has no corresponding parameter", index + 1),
                         .source = arguments[index] != nullptr ? arguments[index]->Value()->Source() : source,
                    });
          for (const auto& failure : receiverInfo.Failures(candidate))
          {
               diagnostic.details.push_back(overloadDiagnostics::CandidateDetail{.message = failure, .source = source});
               if (failure == "The implied object argument is const-qualified, but the implicit object parameter "
                              "is not const-qualified" &&
                   constObjectDeclaration.has_value() && selectedAfterRemovingConst(candidate))
                    diagnostic.details.push_back(overloadDiagnostics::CandidateDetail{
                         .message = "The implied object argument is declared const here",
                         .source = constObjectDeclaration->source,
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
     }
     const auto ranked = receiverInfo.Rank(sameNameCandidates, arguments);
     const auto& candidates = ranked.viable;
     std::vector<overloadDiagnostics::Candidate> candidateDiagnostics{};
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
                                           candidateDiagnostics, {}, overloadDiagnostics::SimilarNamesKind::Members));
          return nullptr;
     }

     const auto* bestCandidate = ranked.Best();
     if (bestCandidate == nullptr)
     {
          candidateDiagnostics.clear();
          for (const auto& viable : candidates)
               candidateDiagnostics.push_back(overloadDiagnostics::Candidate{
                    .signature = detail::FormatFunctionSignature(viable.function),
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
          const auto diagnosticCandidate = overloadDiagnostics::Candidate{
               .signature = detail::FormatFunctionSignature(candidate),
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

     return BuildSelectedCall(candidate, std::move(evaluatedArguments), source);
}
