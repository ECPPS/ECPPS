#include <TypeSystem/TypeBase.h>
#include <algorithm>
#include <cstddef>
#include <deque>
#include <format>
#include <functional>
#include <iterator>
#include <limits>
#include <memory>
#include <optional>
#include <ranges>
#include <span>
#include <string>
#include <type_traits>
#include <unordered_set>
#include <utility>
#include <variant>
#include <vector>
#include "Execution/Constexpr.h"
#include "Execution/Context.h"
#include "Execution/Diagnostics.h"
#include "Execution/Expressions.h"
#include "Execution/HighLevel.h"
#include "Execution/IR.h"
#include "Execution/NodeBase.h"
#include "Execution/Operations.h"
#include "Execution/OverloadDiagnostics.h"
#include "Execution/Procedural.h"
#include "Parsing/AST.h"
#include "Parsing/ASTs/General.h"
#include "Parsing/ASTs/Type.h"
#include "Shared/BumpAllocator.h"
#include "Shared/Diagnostics.h"
#include "Shared/RangeCompat.h"
#include "TypeSystem/ArithmeticTypes.h"
#include "TypeSystem/ClassInfo.h"
#include "TypeSystem/ClassType.h"
#include "TypeSystem/CompoundTypes.h"

#include "Execution/IR.Internal.h"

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

bool ecpps::ir::detail::InstantiateSelectedFunction(Context& context, const std::shared_ptr<FunctionScope>& candidate,
                                                    const Location& source)
{
     const auto specialisation = std::ranges::find_if(
          context.templateTable->specialisations,
          [&](const auto& entry)
          {
               const auto* function = std::get_if<std::shared_ptr<FunctionScope>>(&entry.result);
               return entry.templateId == candidate->templateId && function != nullptr && *function == candidate;
          });
     if (specialisation == context.templateTable->specialisations.end()) return false;
     const auto result =
          context.TryInstantiate(GetTypeContext().Template(candidate->templateId), specialisation->arguments,
                                 Context::InstantiationMode::Definition, source);
     return !std::holds_alternative<std::monostate>(result);
}

const std::vector<ecpps::ast::FunctionParameter>* ecpps::ir::detail::FunctionTemplateParameters(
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
     return dynamic_cast<const ecpps::ast::BasicType*>(&argument) != nullptr ||
            dynamic_cast<const ecpps::ast::ClassType*>(&argument) != nullptr ||
            dynamic_cast<const ecpps::ast::PointerType*>(&argument) != nullptr ||
            dynamic_cast<const ecpps::ast::ReferenceType*>(&argument) != nullptr ||
            dynamic_cast<const ecpps::ast::QualifiedType*>(&argument) != nullptr ||
            dynamic_cast<const ecpps::ast::SimpleTemplateIdNode*>(&argument) != nullptr;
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
     const auto* patternParameters = ecpps::ir::detail::FunctionTemplateParameters(patternTemplate);
     const auto* argumentParameters = ecpps::ir::detail::FunctionTemplateParameters(argumentTemplate);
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

static bool IsBetterFunctionCandidate(const ecpps::ir::detail::CompareByPriority::Candidate& left,
                                      const ecpps::ir::detail::CompareByPriority::Candidate& right)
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

bool ecpps::ir::IR::CallCandidates::Consider(IR& ir, const std::shared_ptr<FunctionScope>& function,
                                             const std::vector<Expression>& arguments, std::size_t qualificationPenalty)
{
     std::vector<std::size_t> costs;
     const auto score = ir.MatchFunction(function, arguments, &costs);
     if (score == MatchingScore::NotMatching) return false;
     viable.push_back({
          .argumentScore = score,
          .objectQualificationPenalty = qualificationPenalty,
          .argumentCosts = std::move(costs),
          .function = function,
     });
     return true;
}

const ecpps::ir::detail::CompareByPriority::Candidate* ecpps::ir::IR::CallCandidates::Best() const
{
     const auto& candidates = viable;
     if (candidates.empty()) return nullptr;

     const detail::CompareByPriority::Candidate* best = &candidates.front();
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

static ecpps::Expression MakeValueCategoryProbe(const ecpps::typeSystem::NonowningTypePointer type, const bool isLValue,
                                                const bool isXValue, const bool isConstantExpression,
                                                const ecpps::Location& source, ecpps::BumpAllocator& allocator)
{
     auto value = ecpps::ir::NodePointer{new (allocator) ecpps::ir::ReferenceNode("__overload_probe", source)};
     if (isLValue) return std::make_unique<ecpps::LValue>(type, std::move(value), isConstantExpression);
     if (isXValue) return std::make_unique<ecpps::XValue>(type, std::move(value), isConstantExpression);
     return std::make_unique<ecpps::PRValue>(type, std::move(value), isConstantExpression);
}

ecpps::Expression ecpps::ir::detail::MakeExpressionProbe(const ecpps::Expression& expression,
                                                         const ecpps::typeSystem::NonowningTypePointer type,
                                                         ecpps::BumpAllocator& allocator)
{
     if (expression == nullptr) return nullptr;
     return MakeValueCategoryProbe(type, expression->IsLValue(), expression->IsXValue(),
                                   expression->IsConstantExpression(), expression->Value()->Source(), allocator);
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

ecpps::ir::ImplicitConversion ecpps::ir::MatchImplicitConversion(const ecpps::Expression& expression,
                                                                 typeSystem::NonowningTypePointer type)
{
     ImplicitConversion::RefBindingKind referenceKind{};
     referenceKind = expression->IsPRValue() ? ImplicitConversion::RefBindingKind::BindToTemporary
                                             : ImplicitConversion::RefBindingKind::None;

     return ImplicitConversion{type->CompareTo(expression->Type()), referenceKind, true};
}
ecpps::Expression ecpps::ir::IR::BuildSelectedCall(const std::shared_ptr<FunctionScope>& function,
                                                   std::vector<Expression> arguments, const Location& source)
{
     auto call = std::unique_ptr<FunctionCallNode, IRDeleter>{
          new (*this->GetContext().nodeAllocator) FunctionCallNode(function, std::move(arguments), source)};
     return BuildFunctionCallResult(function->returnType, std::move(call), source);
}

ecpps::Expression ecpps::ir::IR::BuildFunctionCallResult(typeSystem::NonowningTypePointer returnType,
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

ecpps::Expression ecpps::ir::IR::PrepareVariadicArgument(ecpps::Expression argument, const Location& source,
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

ecpps::Expression ecpps::ir::IR::ParseIndirectCall(const ast::CallOperatorNode& node, ecpps::Expression callee)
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
          argumentIndex++;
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

ecpps::Expression ecpps::ir::IR::ParseCallExpression(const ast::CallOperatorNode& node)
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
     return ParseNamedCall(node, qualifiedFunction);
}

static ecpps::ir::Scope* FindCallScope(const ecpps::ir::Context& context, ecpps::ir::Scope* scope,
                                       std::span<const std::string> qualifiers)
{
     for (const auto& qualifier : qualifiers)
     {
          if (const auto name = scope->classes.find(qualifier); name != scope->classes.end())
          {
               const auto record = context.classTable->classes.find(name->second);
               if (record == context.classTable->classes.end() || record->second.scope == nullptr) return nullptr;
               scope = record->second.scope;
               continue;
          }
          const auto* ns = dynamic_cast<const ecpps::ir::NamespaceScope*>(scope);
          if (ns == nullptr) return nullptr;
          const auto nested = std::ranges::find_if(ns->subNamespaces,
                                                   [&](const auto& child)
                                                   {
                                                        return child->Name() == qualifier;
                                                   });
          if (nested == ns->subNamespaces.end()) return nullptr;
          scope = nested->get();
     }
     return scope;
}

struct ecpps::ir::IR::CallLookup
{
     std::string name;
     Location calleeSource;
     std::span<const std::string> qualifiers;
     std::shared_ptr<FunctionScope> instantiatedFunction;
     std::vector<std::shared_ptr<FunctionScope>> rejectedTemplateCandidates{};
     std::vector<Expression> argumentsForAnalysis{};
     bool didMatchName{};

     [[nodiscard]] Expression Diagnose(IR& ir, const ast::CallOperatorNode& node) const;
};

ecpps::Expression ecpps::ir::IR::ParseNamedCall(const ast::CallOperatorNode& node,
                                                const ast::QualifiedIdNode* qualifiedFunction)
{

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
          const auto& firstPart = *parts.front();
          if (typeid(firstPart) == typeid(ast::GlobalScopeNode)) isFromGlobalNamespace = true;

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

     std::string name{templateId != nullptr ? templateId->Value().View() : identifierFunction->Value().View()};
     const auto calleeSource = templateId != nullptr ? templateId->Source() : identifierFunction->Source();
     CallCandidates ranked;
     const auto& candidates = ranked.viable;
     CallLookup lookup{
          .name = std::move(name),
          .calleeSource = calleeSource,
          .qualifiers = qualifiers,
          .instantiatedFunction = std::move(instantiatedFunction),
     };
     auto lookupContexts = this->GetContext().contextSequence;
     if (!isFromGlobalNamespace && !this->_objectInitialisationStack.empty())
          if (const auto* classType = this->_objectInitialisationStack.back().type->CastTo<typeSystem::ClassType>();
              classType != nullptr)
          {
               const auto classRecord = this->GetContext().classTable->classes.find(classType->Info().id);
               if (classRecord != this->GetContext().classTable->classes.end() && classRecord->second.scope != nullptr)
                    lookupContexts.push_back(
                         std::make_shared<ClassContext>(classRecord->second.scope, classType->Info().id));
          }
     if (isFromGlobalNamespace) lookupContexts = {this->GetContext().contextSequence.front()};

     for (const auto& context : lookupContexts | std::views::reverse)
     {
          if (lookup.didMatchName) break;

          auto* scope = FindCallScope(GetContext(), &context->GetScope(), qualifiers);
          if (scope == nullptr) continue;

          if (templateId != nullptr && lookup.instantiatedFunction == nullptr)
          {
               const auto instantiation = this->GetContext().FindAndInstantiate(*templateId, scope);
               const auto* function = std::get_if<std::shared_ptr<FunctionScope>>(&instantiation);
               if (function == nullptr || *function == nullptr) return nullptr;
               lookup.instantiatedFunction = *function;
          }

          std::vector<std::shared_ptr<FunctionScope>> argumentTargetCandidates{};
          if (lookup.instantiatedFunction != nullptr) argumentTargetCandidates.push_back(lookup.instantiatedFunction);
          else
               argumentTargetCandidates = scope->Lookup<ScopeNameKind::Function>(lookup.name);

          const auto& definitions = this->GetContext().templateTable->definitionScopes;
          auto templates = GetTypeContext().Templates() |
                           std::views::filter(
                                [&](const auto& info)
                                {
                                     if (info.syntax == nullptr || FunctionTemplateName(*info.syntax) != lookup.name)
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
                    argumentIndex++;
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

          lookup.argumentsForAnalysis =
               arguments |
               std::views::transform(
                    [this](const Expression& argument)
                    {
                         return detail::MakeExpressionProbe(argument, argument != nullptr ? argument->Type() : nullptr,
                                                            *this->GetContext().nodeAllocator);
                    }) |
               ecpps::detail::ToVector;

          std::vector<std::shared_ptr<FunctionScope>> functions{};
          if (lookup.instantiatedFunction != nullptr) functions.push_back(lookup.instantiatedFunction);
          else
          {
               functions = std::move(argumentTargetCandidates);
               lookup.didMatchName = !functions.empty();

               Context probe = this->GetContext();
               Diagnostics probeDiagnostics;
               probe.diagnostics = std::ref(probeDiagnostics);
               for (const auto& info : templates)
               {
                    lookup.didMatchName = true;
                    const auto* parameters = detail::FunctionTemplateParameters(*info.syntax);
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
                         candidateArguments.push_back(detail::MakeExpressionProbe(arguments[index], argumentType,
                                                                                  *this->GetContext().nodeAllocator));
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

               if (!ranked.Consider(*this, candidate, candidateArguments, objectQualificationPenalty))
               {
                    if (candidate->templateId != typeSystem::InvalidTemplateId &&
                        !std::ranges::contains(lookup.rejectedTemplateCandidates, candidate))
                         lookup.rejectedTemplateCandidates.push_back(candidate);
                    continue;
               }
          }

          if (candidates.empty()) continue;

          const auto* bestCandidate = ranked.Best();
          if (bestCandidate == nullptr)
          {
               const auto& selectedFunction = candidates.front().function;
               const std::string displayName =
                    selectedFunction->memberClassInfo != nullptr
                         ? selectedFunction->memberClassInfo->DisplayName() + "::" + lookup.name
                         : lookup.name;
               DiagnosticSink::Report(this->GetContext(),
                                      ecpps::ir::overloadDiagnostics::AmbiguousOverload(displayName, calleeSource));
               return nullptr;
          }

          const auto& candidate = bestCandidate->function;
          return BuildDirectCall(node, candidate, std::move(arguments), deferredTargetArguments,
                                 lookup.instantiatedFunction != nullptr, calleeSource);
     }
     return lookup.Diagnose(*this, node);
}

ecpps::Expression ecpps::ir::IR::BuildDirectCall(const ast::CallOperatorNode& node,
                                                 const std::shared_ptr<FunctionScope>& candidate,
                                                 std::vector<Expression> arguments,
                                                 const std::vector<bool>& deferredTargetArguments, bool instantiated,
                                                 const Location& calleeSource)
{
     if (candidate->memberClassInfo != nullptr &&
         !this->CanAccess(candidate->memberClassInfo->id, candidate->memberAccess))
     {
          const std::string signature = detail::FormatFunctionSignature(candidate);
          DiagnosticSink::Report(this->GetContext(), ecpps::ir::overloadDiagnostics::SelectedOverloadFailure(
                                                          signature, calleeSource, true, false));
          return nullptr;
     }

     if (candidate->isDeleted)
     {
          DiagnosticSink::Report(this->GetContext(),
                                 ecpps::ir::overloadDiagnostics::SelectedOverloadFailure(
                                      detail::FormatFunctionSignature(candidate), calleeSource, false, true));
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

     if (candidate->templateId != typeSystem::InvalidTemplateId && !instantiated &&
         !detail::InstantiateSelectedFunction(GetContext(), candidate, node.Source()))
          return nullptr;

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
               const auto* activeClass = this->_objectInitialisationStack.back().type->CastTo<typeSystem::ClassType>();
               if (activeClass != nullptr && activeClass->Info().id == candidate->memberClassInfo->id)
                    receiver = std::make_unique<PRValue>(this->PointerTo(this->_objectInitialisationStack.back().type),
                                                         std::unique_ptr<high::ThisExpressionNode, IRDeleter>{
                                                              new (*this->GetContext().nodeAllocator)
                                                                   high::ThisExpressionNode(calleeSource)},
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
          evaluatedArguments.push_back(PrepareByValueArgument(std::move(argument), parameter.type, argumentSource));
     }
     for (std::size_t index = candidate->parameters.size(); index < arguments.size(); index++)
     {
          const auto argumentSource = node.Arguments()[index]->Source();
          auto argument = PrepareVariadicArgument(std::move(arguments[index]), argumentSource, false);
          if (argument == nullptr) return nullptr;
          evaluatedArguments.push_back(std::move(argument));
     }

     return BuildSelectedCall(candidate, std::move(evaluatedArguments), node.Source());
}

ecpps::Expression ecpps::ir::IR::CallLookup::Diagnose(IR& ir, const ast::CallOperatorNode& node) const
{
     auto exactMatches = instantiatedFunction != nullptr
                              ? std::vector{instantiatedFunction}
                              : detail::CollectExactMatches(name, ir.GetContext().contextSequence);
     std::ranges::copy(rejectedTemplateCandidates | std::views::filter(
                                                         [&exactMatches](const auto& candidate)
                                                         {
                                                              return !std::ranges::contains(exactMatches, candidate);
                                                         }),
                       std::back_inserter(exactMatches));
     const auto makeCandidateDiagnostic = [&](const std::shared_ptr<FunctionScope>& function)
     {
          overloadDiagnostics::Candidate candidate{
               .signature = detail::FormatFunctionSignature(function),
               .source = function->source,
          };
          const auto failureInfo = detail::AnalyseCandidateFailure(function, argumentsForAnalysis);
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
               candidate.details.push_back(overloadDiagnostics::CandidateDetail{
                    .message = failure,
                    .source = argumentSource,
                    .followup = std::move(followup),
               });
          }
          return candidate;
     };
     const auto collectSimilarFunctions = [&]
     {
          std::vector<overloadDiagnostics::SimilarName> similarNames{};
          const std::size_t maximumDistance = std::max<std::size_t>(3, name.length() / 3);
          for (const auto& context : ir.GetContext().contextSequence)
               for (const auto& function : context->GetScope().functions)
               {
                    if (function == nullptr || !function->Name().has_value()) continue;
                    const auto& functionName = *function->Name();
                    if (functionName == name) continue;
                    const auto distance = detail::LevenshteinDistance(name, functionName, maximumDistance);
                    if (distance == 0 || distance > maximumDistance) continue;

                    auto suggestion =
                         std::ranges::find(similarNames, functionName, &overloadDiagnostics::SimilarName::name);
                    if (suggestion == similarNames.end())
                    {
                         similarNames.push_back(overloadDiagnostics::SimilarName{
                              .name = functionName,
                              .source = calleeSource,
                              .distance = distance,
                              .argumentFailureCount = std::numeric_limits<std::size_t>::max(),
                         });
                         suggestion = std::prev(similarNames.end());
                    }
                    const bool acceptsArguments = static_cast<bool>(ir.MatchFunction(function, argumentsForAnalysis));
                    const std::size_t failureCount =
                         detail::AnalyseCandidateFailure(function, argumentsForAnalysis).parameterFailures.size();
                    suggestion->acceptsArguments = suggestion->acceptsArguments || acceptsArguments;
                    suggestion->argumentFailureCount = std::min(suggestion->argumentFailureCount, failureCount);
               }

          std::ranges::sort(
               similarNames,
               [](const overloadDiagnostics::SimilarName& left, const overloadDiagnostics::SimilarName& right)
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
          std::vector<overloadDiagnostics::Candidate> candidateDiagnostics{};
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
          DiagnosticSink::Report(ir.GetContext(), ecpps::ir::overloadDiagnostics::NoMatchingOverload(
                                                       displayName, calleeSource, candidateDiagnostics, similarNames,
                                                       overloadDiagnostics::SimilarNamesKind::Functions));
     }
     else if (didMatchName)
     {
          DiagnosticSink::Report(ir.GetContext(), ecpps::ir::overloadDiagnostics::NoMatchingOverload(
                                                       name, calleeSource, {}, similarNames,
                                                       overloadDiagnostics::SimilarNamesKind::Functions));
     }
     else
     {
          DiagnosticSink::Report(ir.GetContext(),
                                 ecpps::ir::overloadDiagnostics::UnresolvedFunction(name, calleeSource, similarNames));
     }

     return nullptr;
}
