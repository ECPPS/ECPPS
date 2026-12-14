#include "IR.Internal.h"
#include <RuntimeAssert.h>
#include <algorithm>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <format>
#include <limits>
#include <memory>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>
#include "Context.h"
#include "Execution/MemoryAccess.h"
#include "Expressions.h"
#include "HighLevel.h"
#include "Machine/Mangling.h"
#include "Parsing/AST.h"
#include "Parsing/ASTs/General.h"
#include "Parsing/ASTs/Type.h"
#include "Shared/Error.h"
#include "TypeSystem/ArithmeticTypes.h"
#include "TypeSystem/ClassInfo.h"
#include "TypeSystem/ClassType.h"
#include "TypeSystem/TypeBase.h"

namespace ecpps::ir::detail
{
     void InitialiseBuiltinTypes(Context& context)
     {
          auto& types = context.globalScope->types;
          auto& typeContext = GetTypeContext();
          const auto addIntegerType = [&](const typeSystem::TypeKind size, const typeSystem::Signedness signedness,
                                          const bool isCharWithoutSign = false)
          {
               TypeRequest request{
                    .kind = TypeKind::Fundamental,
                    .data =
                         StandardSignedIntegerRequest{
                              .size = size,
                              .signedness = signedness,
                              .isCharWithoutSign = isCharWithoutSign,
                         },
               };
               types.insert(typeContext.Get(request));
          };

          TypeRequest voidRequest{.kind = TypeKind::Fundamental, .data = VoidRequest{}};
          types.insert(typeContext.Get(voidRequest));
          addIntegerType(typeSystem::TypeKind::Int, typeSystem::Signedness::Signed, true);
          addIntegerType(typeSystem::TypeKind::Char, typeSystem::Signedness::Signed);
          addIntegerType(typeSystem::TypeKind::Char, typeSystem::Signedness::Unsigned);
          addIntegerType(typeSystem::TypeKind::Short, typeSystem::Signedness::Signed);
          addIntegerType(typeSystem::TypeKind::Int, typeSystem::Signedness::Signed);
          addIntegerType(typeSystem::TypeKind::Long, typeSystem::Signedness::Signed);
          addIntegerType(typeSystem::TypeKind::LongLong, typeSystem::Signedness::Signed);
          addIntegerType(typeSystem::TypeKind::Short, typeSystem::Signedness::Unsigned);
          addIntegerType(typeSystem::TypeKind::Int, typeSystem::Signedness::Unsigned);
          addIntegerType(typeSystem::TypeKind::Long, typeSystem::Signedness::Unsigned);
          addIntegerType(typeSystem::TypeKind::LongLong, typeSystem::Signedness::Unsigned);

          TypeRequest boolRequest{.kind = TypeKind::Fundamental, .data = BooleanRequest{}};
          types.insert(typeContext.Get(boolRequest));
     }

     [[nodiscard]] std::string FormatTypeName(const ecpps::typeSystem::NonowningTypePointer type)
     {
          if (type == nullptr) return "__unknown";
          std::string name = type->Name();
          while (!name.empty() && std::isspace(static_cast<unsigned char>(name.back())) != 0) name.pop_back();
          return name;
     }

     [[nodiscard, maybe_unused]] ecpps::ir::MemoryAccess AccessFor(const ecpps::typeSystem::NonowningTypePointer type)
     {
          ecpps::ir::MemoryAccess access{};
          access.alignment = static_cast<std::uint32_t>(type->Alignment());
          access.isAggregate = type->Traits().Has(ecpps::typeSystem::TypeTraitEnum::Class) ||
                               type->Traits().Has(ecpps::typeSystem::TypeTraitEnum::Array);
          if (const auto* qualified = type->CastTo<ecpps::typeSystem::QualifiedType>())
               access.isVolatile = qualified->IsVolatile();
          return access;
     }
     [[nodiscard]] std::size_t ConversionCost(const ecpps::typeSystem::ConversionSequence::ConversionKind kind) noexcept
     {
          using Kind = ecpps::typeSystem::ConversionSequence::ConversionKind;
          switch (kind)
          {
          case Kind::LvalueToRValue:
          case Kind::ArrayToPointer:
          case Kind::FunctionToPointer:
          case Kind::Materialisation:
          case Kind::QualifierConversion: return 0;
          case Kind::IntegralPromotion:
          case Kind::FloatingPointPromotion: return 1;
          case Kind::IntegralConversion:
          case Kind::FloatingPointConversion:
          case Kind::FloatingIntegralConversion:
          case Kind::PointerConversion:
          case Kind::MemberFunctionConversion:
          case Kind::FunctionPointerConversion: return 2;
          case Kind::BooleanConversion: return 3;
          case Kind::UserDefined: return 4;
          case Kind::Ellipsis: return 5;
          }
          return 5;
     }

     std::optional<ConversionFunctionSelection> FindConversionFunction(
          const Context& context, const Expression& expression, const typeSystem::NonowningTypePointer targetType,
          const bool allowExplicit)
     {
          if (expression == nullptr || targetType == nullptr) return std::nullopt;
          const auto* sourceClass = expression->Type()->CastTo<typeSystem::ClassType>();
          if (sourceClass == nullptr) return std::nullopt;
          const auto classRecord = context.classTable->classes.find(sourceClass->Info().id);
          if (classRecord == context.classTable->classes.end() || classRecord->second.scope == nullptr)
               return std::nullopt;

          std::optional<ConversionFunctionSelection> best{};
          for (const auto& candidate : classRecord->second.scope->functions)
          {
               if (!candidate->isConversionFunction || candidate->isStatic ||
                   (candidate->isExplicit && !allowExplicit) || candidate->returnType == nullptr ||
                   !candidate->parameters.empty())
                    continue;
               if ((sourceClass->IsConst() && !candidate->memberFunctionInfo.isConst) ||
                   (sourceClass->IsVolatile() && !candidate->memberFunctionInfo.isVolatile) ||
                   (candidate->memberFunctionInfo.refQualifier == abi::MemberRefQualifier::LValue &&
                    !expression->IsLValue()) ||
                   (candidate->memberFunctionInfo.refQualifier == abi::MemberRefQualifier::RValue &&
                    !expression->IsRValue()))
                    continue;

               const auto* conversionType = candidate->returnType;
               if (const auto* reference = conversionType->CastTo<typeSystem::ReferenceType>())
                    conversionType = reference->BaseType();
               if (candidate->isExplicit && IsBoolean(targetType) && !IsBoolean(conversionType)) continue;
               const auto conversion = targetType->CompareTo(conversionType);
               if (!conversion.IsValid()) continue;

               std::size_t cost = 4;
               for (const auto kind : conversion.Sequence()) cost += ConversionCost(kind);
               if (!sourceClass->IsConst() && candidate->memberFunctionInfo.isConst) ++cost;
               if (!sourceClass->IsVolatile() && candidate->memberFunctionInfo.isVolatile) ++cost;
               if (!best.has_value() || cost < best->cost)
               {
                    best = ConversionFunctionSelection{.function = candidate, .cost = cost, .ambiguous = false};
               }
               else if (cost == best->cost)
               {
                    best->function.reset();
                    best->ambiguous = true;
               }
          }
          return best;
     }

     std::optional<BuiltinArithmeticSelection> SelectBuiltinArithmeticType(const Context& context,
                                                                           const Expression& left,
                                                                           const Expression& right)
     {
          const auto arithmeticTargets = [&](const Expression& expression)
          {
               std::vector<const typeSystem::IntegralType*> targets{};
               const auto addTarget = [&](const typeSystem::IntegralType* target)
               {
                    if (target != nullptr && std::ranges::find(targets, target) == targets.end())
                         targets.push_back(target);
               };
               if (const auto* integral = expression->Type()->CastTo<typeSystem::IntegralType>())
               {
                    addTarget(typeSystem::PromoteInteger(integral));
                    return targets;
               }
               if (typeSystem::IsBoolean(expression->Type()))
               {
                    addTarget(typeSystem::g_int.get());
                    return targets;
               }
               const auto* classType = expression->Type()->CastTo<typeSystem::ClassType>();
               if (classType == nullptr || !expression->IsGLValue()) return targets;
               const auto classRecord = context.classTable->classes.find(classType->Info().id);
               if (classRecord == context.classTable->classes.end() || classRecord->second.scope == nullptr)
                    return targets;
               for (const auto& function : classRecord->second.scope->functions)
               {
                    if (!function->isConversionFunction || function->returnType == nullptr) continue;
                    const auto* targetType = function->returnType;
                    if (const auto* reference = targetType->CastTo<typeSystem::ReferenceType>())
                         targetType = reference->BaseType();
                    if (const auto* integral = targetType->CastTo<typeSystem::IntegralType>())
                    {
                         const auto* promoted = typeSystem::PromoteInteger(integral);
                         const auto selection = FindConversionFunction(context, expression, promoted);
                         if (selection.has_value() && !selection->ambiguous && selection->function != nullptr)
                              addTarget(promoted);
                    }
                    else if (typeSystem::IsBoolean(targetType))
                    {
                         const auto* promoted = typeSystem::g_int.get();
                         const auto selection = FindConversionFunction(context, expression, promoted);
                         if (selection.has_value() && !selection->ambiguous && selection->function != nullptr)
                              addTarget(promoted);
                    }
               }
               return targets;
          };

          const auto conversionCost = [&](const Expression& expression,
                                          const typeSystem::IntegralType* target) -> std::optional<std::size_t>
          {
               if (typeSystem::IsClass(expression->Type()))
               {
                    const auto selection = FindConversionFunction(context, expression, target);
                    if (!selection.has_value() || selection->ambiguous || selection->function == nullptr)
                         return std::nullopt;
                    return selection->cost;
               }
               const auto sequence = target->CompareTo(expression->Type());
               if (!sequence.IsValid()) return std::nullopt;
               std::size_t cost{};
               for (const auto kind : sequence.Sequence()) cost += ConversionCost(kind);
               return cost;
          };

          const auto leftTargets = arithmeticTargets(left);
          const auto rightTargets = arithmeticTargets(right);
          std::optional<BuiltinArithmeticSelection> best{};
          for (const auto* leftTarget : leftTargets)
               for (const auto* rightTarget : rightTargets)
               {
                    const auto* commonBase = leftTarget->CommonWith(rightTarget);
                    const auto* commonType =
                         commonBase != nullptr ? commonBase->CastTo<typeSystem::IntegralType>() : nullptr;
                    if (commonType == nullptr || (best.has_value() && best->type == commonType)) continue;
                    const auto leftCost = conversionCost(left, commonType);
                    const auto rightCost = conversionCost(right, commonType);
                    if (!leftCost.has_value() || !rightCost.has_value() ||
                        *rightCost > std::numeric_limits<std::size_t>::max() - *leftCost)
                         continue;
                    const auto cost = *leftCost + *rightCost;
                    if (!best.has_value() || cost < best->cost)
                         best = BuiltinArithmeticSelection{.type = commonType, .cost = cost, .ambiguous = false};
                    else if (cost == best->cost && commonType != best->type)
                         best->ambiguous = true;
               }
          return best;
     }

     std::string FormatFunctionSignature(const std::shared_ptr<ecpps::ir::FunctionScope>& func)
     {
          const bool isConstructor = func->memberClassInfo != nullptr && func->Name().has_value() &&
                                     *func->Name() == func->memberClassInfo->name;
          const bool isDestructor = func->memberClassInfo != nullptr && func->Name().has_value() &&
                                    *func->Name() == "~" + func->memberClassInfo->name;
          std::string signature;
          if (func->isExplicit) signature += "explicit ";
          if (func->memberClassInfo != nullptr)
          {
               if (func->isStatic) signature += "static ";
               signature += func->memberClassInfo->DisplayName() + "::";
          }
          if (!func->isConversionFunction && !isConstructor && !isDestructor)
               signature += FormatTypeName(func->returnType) + " ";
          signature += func->Name().value_or("__unknown") + "(";
          bool isFirst = true;
          for (const auto& param : func->parameters)
          {
               if (!isFirst) signature += ", ";
               isFirst = false;
               signature += FormatTypeName(param.type);
               if (!param.name.empty() && param.name != "<unnamed>") signature += " " + param.name;
          }
          if (func->isVariadic)
          {
               if (!isFirst) signature += ", ";
               signature += "...";
          }
          signature += ')';
          if (func->memberClassInfo != nullptr && !func->isStatic)
          {
               if (func->memberFunctionInfo.isConst) signature += " const";
               if (func->memberFunctionInfo.isVolatile) signature += " volatile";
               switch (func->memberFunctionInfo.refQualifier)
               {
               case ecpps::abi::MemberRefQualifier::None: break;
               case ecpps::abi::MemberRefQualifier::LValue: signature += " &"; break;
               case ecpps::abi::MemberRefQualifier::RValue: signature += " &&"; break;
               }
          }
          if (func->returnType && !isConstructor && !isDestructor)
          {
               signature += " -> " + FormatTypeName(func->returnType);
          }
          return signature;
     }
     [[nodiscard]] bool IsIndirectLValue(const ecpps::Expression& expression)
     {
          return expression != nullptr &&
                 dynamic_cast<const ecpps::ir::high::DereferenceNode*>(expression->Value().get()) != nullptr;
     }

     std::size_t LevenshteinDistance(std::string_view string1, std::string_view string2,
                                     const std::size_t maximumDistance)
     {
          const std::size_t lengthDifference =
               string1.size() > string2.size() ? string1.size() - string2.size() : string2.size() - string1.size();
          if (lengthDifference > maximumDistance) return maximumDistance + 1;

          while (!string1.empty() && !string2.empty() && string1.front() == string2.front())
          {
               string1.remove_prefix(1);
               string2.remove_prefix(1);
          }

          while (!string1.empty() && !string2.empty() && string1.back() == string2.back())
          {
               string1.remove_suffix(1);
               string2.remove_suffix(1);
          }

          if (string1.size() < string2.size()) std::swap(string1, string2);

          const std::size_t rowCount = string1.size();
          const std::size_t columnCount = string2.size();
          if (rowCount - columnCount > maximumDistance) return maximumDistance + 1;
          if (rowCount == 0) return 0;

          const std::size_t overLimit = maximumDistance + 1;
          const std::size_t cap = (maximumDistance * 2) + 2;
          const std::size_t width = columnCount + 1;

          std::vector<std::size_t> rows(width * 3, cap);
          auto* previousPrevious = rows.data();
          auto* previous = previousPrevious + width;
          auto* current = previous + width;

          for (std::size_t column = 0; column <= columnCount && column <= maximumDistance; column++)
               previous[column] = column * 2;

          const auto addCapped = [cap](const std::size_t value, const std::size_t cost)
          {
               return value >= cap - cost ? cap : value + cost;
          };
          const auto lower = [](const char value)
          {
               return std::tolower(static_cast<unsigned char>(value));
          };

          for (std::size_t row = 1; row <= rowCount; row++)
          {
               const std::size_t firstColumn = row > maximumDistance ? row - maximumDistance : 0;
               const std::size_t lastColumn =
                    row >= columnCount || maximumDistance >= columnCount - row ? columnCount : row + maximumDistance;
               if (firstColumn != 0) current[firstColumn - 1] = cap;

               for (std::size_t column = firstColumn; column <= lastColumn; column++)
               {
                    if (column == 0)
                    {
                         current[column] = addCapped(previous[column], 2);
                         continue;
                    }

                    const char left = string1[row - 1];
                    const char right = string2[column - 1];
                    const int foldedLeft = lower(left);
                    const int foldedRight = lower(right);
                    const std::size_t substitutionCost = left == right ? 0 : foldedLeft == foldedRight ? 1 : 2;

                    auto distance = std::min(addCapped(previous[column], 2), addCapped(current[column - 1], 2));
                    distance = std::min(distance, addCapped(previous[column - 1], substitutionCost));

                    if (row > 1 && column > 1 && foldedLeft == lower(string2[column - 2]) &&
                        lower(string1[row - 2]) == foldedRight)
                         distance = std::min(distance, addCapped(previousPrevious[column - 2], 2));

                    current[column] = distance;
               }

               auto* const reused = previousPrevious;
               previousPrevious = previous;
               previous = current;
               current = reused;
          }

          return previous[columnCount] >= cap ? overLimit : previous[columnCount] / 2;
     }

     std::uint64_t ConvertConstant(std::uint64_t value, const ecpps::typeSystem::IntegralType* from,
                                   const ecpps::typeSystem::IntegralType* to)
     {
          const auto fromBits = static_cast<unsigned>(from->Size() * 8); // assumes Size() is bytes
          if (fromBits < 64)
          {
               const std::uint64_t mask = (1ull << fromBits) - 1;
               value &= mask;
               if (from->Sign() == ecpps::typeSystem::Signedness::Signed && ((value >> (fromBits - 1)) & 1u))
                    value |= ~mask;
          }
          const auto toBits = static_cast<unsigned>(to->Size() * 8);
          return toBits < 64 ? value & ((1ull << toBits) - 1) : value;
     }

     std::vector<std::shared_ptr<ecpps::ir::FunctionScope>> CollectExactMatches(
          const std::string& name, std::deque<ecpps::ir::ContextPointer>& contextSequence)
     {
          std::vector<std::shared_ptr<ecpps::ir::FunctionScope>> exactMatches;
          for (const auto& context : contextSequence)
          {
               auto matches = context->GetScope().Lookup<ecpps::ir::ScopeNameKind::Function>(name);
               ecpps::detail::AppendRange(exactMatches, matches);
          }

          return exactMatches;
     }

     std::vector<std::pair<std::string, std::size_t>> CollectSimilarIdentifierNames(
          const std::string& name, std::deque<ecpps::ir::ContextPointer>& contextSequence)
     {
          std::vector<std::pair<std::string, std::size_t>> similar;
          std::set<std::string> seen;

          for (const auto& context : contextSequence)
          {
               const auto& scope = context->GetScope();
               if (const auto* const functionScope = dynamic_cast<const ecpps::ir::FunctionScope*>(&scope))
               {
                    for (const auto& local : functionScope->Locals())
                    {
                         const auto localName = local.Name();
                         if (seen.contains(localName)) continue;
                         seen.insert(localName);

                         const std::size_t maximumDistance = std::max<std::size_t>(3, localName.length() / 3);
                         const auto distance = LevenshteinDistance(name, localName, maximumDistance);
                         if (distance > 0 && distance <= maximumDistance) similar.emplace_back(localName, distance);
                    }
               }

               for (const auto& func : scope.functions)
               {
                    runtime_assert(func != nullptr, "Function pointer cannot be null");
                    runtime_assert(func->Name().has_value(), "Function must have a name");
                    const auto& functionName = func->Name().value(); // NOLINT
                    if (seen.contains(functionName)) continue;
                    seen.insert(functionName);

                    const std::size_t maximumDistance = std::max<std::size_t>(3, functionName.length() / 3);
                    const auto distance = LevenshteinDistance(name, functionName, maximumDistance);
                    if (distance > 0 && distance <= maximumDistance) similar.emplace_back(functionName, distance);
               }
          }

          std::ranges::sort(similar,
                            [](const auto& a, const auto& b)
                            {
                                 return a.second < b.second;
                            });

          return similar;
     }

     static std::optional<std::string> ReferenceBindingFailure(const ecpps::Expression& argument,
                                                               const ecpps::ir::FunctionScope::Parameter& parameter,
                                                               const std::size_t argumentIndex)
     {
          if (argument == nullptr || parameter.type == nullptr) return std::nullopt;

          const auto* target = parameter.type->CastTo<ecpps::typeSystem::ReferenceType>();
          if (target == nullptr) return std::nullopt;

          const auto* sourceType = argument->Type();
          if (sourceType == nullptr) return std::nullopt;
          if (const auto* source = sourceType->CastTo<ecpps::typeSystem::ReferenceType>(); source != nullptr)
               sourceType = source->BaseType();
          if (!ecpps::typeSystem::IsReferenceRelated(target->BaseType(), sourceType)) return std::nullopt;

          if (target->GetKind() == ecpps::typeSystem::ReferenceType::Kind::RValue && argument->IsLValue())
               return std::format("Argument {} is an lvalue and cannot bind to rvalue reference parameter '{}' of "
                                  "type '{}'",
                                  argumentIndex, parameter.name.empty() ? "<unnamed>" : parameter.name,
                                  FormatTypeName(parameter.type));

          if (target->GetKind() == ecpps::typeSystem::ReferenceType::Kind::LValue && argument->IsRValue())
          {
               const auto* qualified = target->BaseType()->CastTo<ecpps::typeSystem::QualifiedType>();
               if (qualified == nullptr || !qualified->IsConst())
                    return std::format("Argument {} is an rvalue and cannot bind to non-const lvalue reference "
                                       "parameter '{}' of type '{}'",
                                       argumentIndex, parameter.name.empty() ? "<unnamed>" : parameter.name,
                                       FormatTypeName(parameter.type));
          }

          return std::nullopt;
     }

     CandidateFailureInfo AnalyseCandidateFailure(const std::shared_ptr<ecpps::ir::FunctionScope>& function,
                                                  const std::vector<ecpps::Expression>& arguments)
     {
          CandidateFailureInfo info{.function = function, .parameterFailures = {}};

          if (arguments.size() != function->parameters.size())
          {
               using std::string_view_literals::operator""sv;
               info.parameterFailures.emplace_back(
                    static_cast<std::size_t>(-1),
                    std::format("Expected {} argument{}, got {}", function->parameters.size(),
                                function->parameters.size() == 1 ? ""sv : "s"sv, arguments.size()));
          }

          const std::size_t matchedCount = std::min(arguments.size(), function->parameters.size());
          for (std::size_t index = 0; index < matchedCount; index++)
          {
               const auto& argument = arguments[index];
               const auto& parameter = function->parameters[index];
               const std::size_t argumentIndex = index + 1;
               if (argument == nullptr)
               {
                    info.parameterFailures.emplace_back(
                         argumentIndex,
                         std::format("Argument {} cannot be checked because its expression is invalid", argumentIndex));
                    continue;
               }

               const auto& fromType = argument->Type();
               const auto& toType = parameter.type;

               if (const auto reason = ReferenceBindingFailure(argument, parameter, argumentIndex); reason.has_value())
               {
                    info.parameterFailures.emplace_back(argumentIndex, *reason);
                    continue;
               }

               ecpps::typeSystem::ConversionSequence sequence = toType->CompareTo(fromType);

               if (!sequence.IsValid())
               {
                    std::string reason =
                         std::format("Argument {} of type '{}' cannot convert to parameter '{}' of type '{}'",
                                     argumentIndex, FormatTypeName(fromType),
                                     parameter.name.empty() ? "<unnamed>" : parameter.name, FormatTypeName(toType));
                    info.parameterFailures.emplace_back(argumentIndex, std::move(reason));
               }
          }

          for (std::size_t index = matchedCount; index < arguments.size(); index++)
               info.parameterFailures.emplace_back(
                    index + 1, std::format("Argument {} has no corresponding parameter", index + 1));

          for (std::size_t index = matchedCount; index < function->parameters.size(); index++)
          {
               const auto& parameter = function->parameters[index];
               info.parameterFailures.emplace_back(
                    index + 1,
                    std::format("Missing argument {} for parameter '{}' of type '{}'", index + 1,
                                parameter.name.empty() ? "<unnamed>" : parameter.name, FormatTypeName(parameter.type)));
          }

          return info;
     }

     bool DeclaresNonType(const ecpps::ir::Scope& scope, const std::string& name)
     {
          if (scope.templateConstants.contains(name)) return true;
          if (!scope.Lookup<ecpps::ir::ScopeNameKind::Function>(name).empty()) return true;
          for (const auto& func : scope.functions)
               if (func->Name() == name) return true;
          if (const auto* fn = dynamic_cast<const ecpps::ir::FunctionScope*>(&scope))
               for (const auto& local : fn->Locals())
                    if (local.Name() == name) return true;
          return false;
     }

     ecpps::typeSystem::ClassKind ToClassKind(const ecpps::ast::ClassKey key)
     {
          switch (key)
          {
          case ecpps::ast::ClassKey::Class: return ecpps::typeSystem::ClassKind::Class;
          case ecpps::ast::ClassKey::Struct: return ecpps::typeSystem::ClassKind::Struct;
          case ecpps::ast::ClassKey::Union: return ecpps::typeSystem::ClassKind::Union;
          }
          return ecpps::typeSystem::ClassKind::Struct;
     }

     ecpps::typeSystem::Access ToAccess(const ecpps::ast::AccessSpecifier spec)
     {
          switch (spec)
          {
          case ecpps::ast::AccessSpecifier::Public: return ecpps::typeSystem::Access::Public;
          case ecpps::ast::AccessSpecifier::Protected: return ecpps::typeSystem::Access::Protected;
          case ecpps::ast::AccessSpecifier::Private: return ecpps::typeSystem::Access::Private;
          }
          return ecpps::typeSystem::Access::Private;
     }

     ecpps::typeSystem::Qualifiers QualifiersFrom(const bool isConst, const bool isVolatile)
     {
          using ecpps::typeSystem::Qualifiers;
          if (isConst && isVolatile) return Qualifiers::ConstVolatile;
          return isConst ? Qualifiers::Const : isVolatile ? Qualifiers::Volatile : Qualifiers::None;
     }

     ecpps::ir::TypeRequest ErrorRequest(std::vector<ecpps::diagnostics::DiagnosticsMessage> diagnostics)
     {
          ecpps::ir::TypeRequest request{};
          request.kind = ecpps::ir::TypeKind::Error;
          request.data = ecpps::ir::InvalidRequest(nullptr, std::move(diagnostics));
          return request;
     }
     [[nodiscard]] bool IsValidIntegerSpecifierCombination(const std::vector<std::string_view>& tokens)
     {
          const auto count = [&](const std::string_view keyword)
          {
               return std::ranges::count(tokens, keyword);
          };
          const auto chars = count("char");
          const auto shorts = count("short");
          const auto ints = count("int");
          const auto longs = count("long");
          const auto isSigned = count("signed");
          const auto isUnsigned = count("unsigned");
          if (chars > 1 || shorts > 1 || ints > 1 || isSigned > 1 || isUnsigned > 1 || longs > 2) return false;
          if (isSigned != 0 && isUnsigned != 0) return false;
          if (chars != 0 && (shorts != 0 || ints != 0 || longs != 0)) return false;
          if (shorts != 0 && longs != 0) return false;
          return true;
     }

     Derivation LastDerivation(const ecpps::ast::Declarator& declarator)
     {
          if (declarator.nested != nullptr)
               if (const auto inner = LastDerivation(*declarator.nested); inner != Derivation::None) return inner;
          if (!declarator.suffixes.empty())
               return std::holds_alternative<ecpps::ast::ArrayBound>(declarator.suffixes.front())
                           ? Derivation::Array
                           : Derivation::Function;
          if (!declarator.ptrOperators.empty())
               return declarator.ptrOperators.back().kind == ecpps::ast::PtrOperator::Kind::Pointer ||
                                declarator.ptrOperators.back().kind == ecpps::ast::PtrOperator::Kind::PointerToMember
                           ? Derivation::Pointer
                           : Derivation::Reference;
          return Derivation::None;
     }
     const ecpps::ast::IdentifierNode* DeclaratorIdentifier(const ecpps::ast::Declarator& declarator)
     {
          const auto* level = &declarator;
          while (level->nested != nullptr) level = level->nested.get();
          return dynamic_cast<const ecpps::ast::IdentifierNode*>(level->declaredIdExpression.get());
     }

} // namespace ecpps::ir::detail

ecpps::ir::MemoryAccess ecpps::ir::detail::AccessForStorage(const typeSystem::NonowningTypePointer type)
{
     if (const auto* reference = type->CastTo<typeSystem::ReferenceType>())
     {
          TypeRequest request{};
          request.kind = TypeKind::Compound;
          request.data = PointerRequest{.elementType = reference->BaseType()};
          return AccessFor(GetTypeContext().Get(request));
     }
     return AccessFor(type);
}
