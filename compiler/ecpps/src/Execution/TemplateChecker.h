#pragma once
#include <string_view>
#include "Parsing/AST.h"
#include "TypeSystem/TemplateInfo.h"
#include "TypeSystem/UnresolvedType.h"

namespace ecpps::ir
{
     struct Context;
     struct Scope;
     class IR;

     [[nodiscard]] bool IsVisibleTemplate(const Context& context, typeSystem::TemplateId id, const Scope* lookupScope);
     [[nodiscard]] std::string_view TypeTemplateName(const ast::Node* declaration);

     class TemplateChecker
     {
     public:
          static void Check(Context& context, const ast::TemplateNode& syntax);

     private:
          using Type = typeSystem::NonowningTypePointer;
          explicit TemplateChecker(IR* ir) : _ir(ir)
          {
          }

          void CheckTemplate(const ast::TemplateNode& syntax);
          void CheckTemplateId(const ast::SimpleTemplateIdNode& id);
          void CheckDeclaration(const ast::NodePointer& declaration);
          void CheckSignature(const ast::FunctionSignature& signature);
          void CheckBody(const auto& body);
          Type CheckType(const ast::NodePointer& type);
          Type CheckExpression(const ast::NodePointer& expression, Type target = nullptr);

          IR* _ir;
     };
} // namespace ecpps::ir
