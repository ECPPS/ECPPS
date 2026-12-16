#include <TypeSystem/TypeBase.h>
#include <algorithm>
#include <memory>
#include <string>
#include <utility>
#include <vector>
#include "Execution/Constexpr.h"
#include "Execution/Context.h"
#include "Execution/Diagnostics.h"
#include "Execution/Expressions.h"
#include "Execution/IR.h"
#include "Execution/NodeBase.h"
#include "Execution/Operations.h"
#include "Execution/OverloadDiagnostics.h"
#include "Parsing/AST.h"
#include "Shared/BumpAllocator.h"
#include "TypeSystem/ArithmeticTypes.h"
#include "TypeSystem/ClassType.h"

#include "Execution/IR.Internal.h"

ecpps::Expression ecpps::ir::IR::ParseNewExpression(const ast::NewExpressionNode& expression)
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

     CallCandidates ranked;
     for (const auto& function : functions) ranked.Consider(*this, function, arguments);

     if (ranked.viable.empty())
     {
          DiagnosticSink::Report(
               context, overloadDiagnostics::NoMatchingOverload("operator new", source, {}, {},
                                                                overloadDiagnostics::SimilarNamesKind::Functions));
          return nullptr;
     }

     const auto* best = ranked.Best();
     if (best == nullptr)
     {
          DiagnosticSink::Report(context, overloadDiagnostics::AmbiguousOverload("operator new", source));
          return nullptr;
     }

     const auto& function = best->function;
     if (function->isDeleted)
     {
          DiagnosticSink::Report(context, overloadDiagnostics::SelectedOverloadFailure(
                                               detail::FormatFunctionSignature(function), source, false, true));
          return nullptr;
     }
     auto result = BuildSelectedCall(function, std::move(arguments), source);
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
