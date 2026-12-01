#include "IR.h"
#include <RuntimeAssert.h>
#include <TypeSystem/TypeBase.h>
#include <format>
#include <ranges>
#include <string_view>
#include <variant>
#include <vector>
#include "Constexpr.h"
#include "Diagnostics.h"
#include "Execution/Context.h"
#include "Expressions.h"
#include "NodeBase.h"
#include "Parsing/AST.h"
#include "Parsing/ASTs/Type.h"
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

std::string_view ecpps::ir::Context::TemplateName(const ecpps::ast::Node* declaration)
{
     using namespace ecpps::ast;
     const Node* name = nullptr;
     if (const auto* prototype = dynamic_cast<const FunctionDeclarationNode*>(declaration))
          name = prototype->Signature().name.get();
     else if (const auto* definition = dynamic_cast<const FunctionDefinitionNode*>(declaration))
          name = definition->Signature().name.get();
     else if (const auto* classType = dynamic_cast<const ClassType*>(declaration))
          return classType->Value().View();
     else if (const auto* alias = dynamic_cast<const TypeAliasNode*>(declaration))
          name = alias->AliasName().get();
     else if (const auto* variable = dynamic_cast<const VariableDeclarationNode*>(declaration);
              variable != nullptr && variable->Declarators().size() == 1)
          name = variable->Declarators().front().name.get();

     const auto* identifier = dynamic_cast<const IdentifierNode*>(name);
     return identifier != nullptr ? identifier->Value().View() : std::string_view{};
}

bool ecpps::ir::Context::IsTypeArgument(const ecpps::ast::Node& argument)
{
     using namespace ecpps::ast;
     return dynamic_cast<const BasicType*>(&argument) != nullptr ||
            dynamic_cast<const ClassType*>(&argument) != nullptr ||
            dynamic_cast<const PointerType*>(&argument) != nullptr ||
            dynamic_cast<const ReferenceType*>(&argument) != nullptr ||
            dynamic_cast<const QualifiedType*>(&argument) != nullptr;
}

ecpps::ir::Context::Instantiation ecpps::ir::Context::FindAndInstantiate(const ast::SimpleTemplateIdNode& node)
{
     bool foundName = false;
     const auto& arguments = node.Arguments();
     for (const auto& info : GetTypeContext().Templates())
     {
          if (info.syntax == nullptr || TemplateName(info.syntax->Declaration().get()) != node.Value().View()) continue;
          foundName = true;

          // TODO: default values
          if (arguments.size() != info.parameters.size()) continue;

          if (!std::ranges::equal(arguments, info.parameters,
                                  [](const ast::NodePointer& argument, const typeSystem::TemplateParameter& parameter)
                                  {
                                       return argument != nullptr &&
                                              IsTypeArgument(*argument) ==
                                                   std::holds_alternative<typeSystem::TemplateTypeParameter>(parameter);
                                  }))
               continue;

          // TODO: check constant-expressions & instantiate
          return {};
     }
     DiagnosticSink::Report<diagnostics::TypeError>(
          *this,
          foundName ? std::format("Template arguments do not match the parameters of '{}'", node.Value().View())
                    : std::format("Template '{}' not found", node.Value().View()),
          node.Source());
     return {};
}
