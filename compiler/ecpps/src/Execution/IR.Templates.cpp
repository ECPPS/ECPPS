#include "IR.h"
#include <RuntimeAssert.h>
#include <TypeSystem/TypeBase.h>
#include <ranges>
#include <vector>
#include "Constexpr.h"
#include "Execution/Context.h"
#include "Expressions.h"
#include "NodeBase.h"
#include "Parsing/AST.h"
#include "Parsing/Tokeniser.h"
#include "Shared/RangeCompat.h"
#include "TypeSystem/TemplateInfo.h"

using IRNodePointer = ecpps::ir::NodePointer;
using ASTNodePointer = ecpps::ast::NodePointer;
using ecpps::Expression;

void ecpps::ir::IR::ParseTemplateNode(const ast::TemplateNode& node)
{
     const auto& head = node.Head();
     std::vector<typeSystem::TemplateParameter> parameters =
          head.parameters |
          std::views::transform(
               [](const ast::TemplateParameter& param)
               {
                    return std::visit(
                         OverloadedVisitor{
                              [](const ast::TemplateTypeParameter& typeParam) -> typeSystem::TemplateParameter
                              {
                                   return typeSystem::TemplateTypeParameter{
                                        .name = typeParam.name == nullptr ? "" : typeParam.name->ToString(0),
                                   };
                              },
                              []([[maybe_unused]] const ast::FunctionParameter& typeParam)
                                   -> typeSystem::TemplateParameter
                              {
                                   return typeSystem::TemplateNonTypeParameter{}; // TODO: meow
                              },
                         },
                         param);
               }) |
          detail::ToVector;
     typeSystem::TemplateInfo info{.source = node.Source(), .parameters = std::move(parameters)};
     if (const auto& owner = this->GetContext().astOwner; owner != nullptr)
          info.syntax = std::shared_ptr<const ast::TemplateNode>{owner, &node};
     GetTypeContext().DeclareTemplate(std::move(info));
}
