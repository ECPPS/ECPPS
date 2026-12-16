#include <TypeSystem/TypeBase.h>
#include <algorithm>
#include <memory>
#include <ranges>
#include <string>
#include <utility>
#include <variant>
#include <vector>
#include "Execution/Context.h"
#include "Execution/Diagnostics.h"
#include "Execution/Expressions.h"
#include "Execution/HighLevel.h"
#include "Execution/IR.h"
#include "Execution/NodeBase.h"
#include "Execution/Operations.h"
#include "Parsing/AST.h"
#include "Parsing/ASTs/General.h"
#include "TypeSystem/ArithmeticTypes.h"

ecpps::Expression ecpps::ir::IR::ParseFunctionAddress(const ast::IdentifierNode& expression)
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

ecpps::Expression ecpps::ir::IR::ParseFunctionAddress(const ast::IdentifierNode& expression,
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

ecpps::Expression ecpps::ir::IR::ParseFunctionAddress(const ast::SimpleTemplateIdNode& expression,
                                                      const Scope* lookupScope)
{
     const auto result = this->GetContext().FindAndInstantiate(expression, lookupScope);
     const auto* function = std::get_if<std::shared_ptr<FunctionScope>>(&result);
     if (function == nullptr || *function == nullptr) return nullptr;
     return ParseFunctionAddress(*function, expression.Source());
}

ecpps::Expression ecpps::ir::IR::ParseFunctionAddress(const ast::QualifiedIdNode& expression)
{
     const auto& path = expression.Path();
     if (path.size() != 2 || dynamic_cast<const ast::GlobalScopeNode*>(path.front().get()) == nullptr) return nullptr;
     const auto* templateId = dynamic_cast<const ast::SimpleTemplateIdNode*>(path.back().get());
     if (templateId == nullptr) return nullptr;
     return ParseFunctionAddress(*templateId, this->GetContext().globalScope.get());
}

ecpps::Expression ecpps::ir::IR::ParseFunctionAddress(std::shared_ptr<FunctionScope> found, const Location& source)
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
