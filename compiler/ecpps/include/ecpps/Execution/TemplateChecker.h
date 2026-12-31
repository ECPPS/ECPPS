#pragma once
#include <ecpps/Parsing/AST.h>
#include <ecpps/TypeSystem/TemplateInfo.h>
#include <ecpps/TypeSystem/UnresolvedType.h>
#include <memory>
#include <string_view>
#include <vector>

namespace ecpps::ast
{
     class SimpleTemplateIdNode;
}

namespace ecpps::ir
{
     struct Context;
     struct Scope;
     class IR;

     [[nodiscard]] bool IsDependent(typeSystem::NonowningTypePointer type);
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
          void CheckParameters(const std::vector<ast::FunctionParameter>& parameters);
          void CheckFunction(const ast::FunctionSignature& signature, const ast::FunctionDefinitionNode* definition);
          void CheckMember(const ast::MemberDeclarationNode& member);
          void CheckCondition(const ast::NodePointer& expression);
          void CheckInitialisers(const std::vector<ast::MemberInitialiser>& initialisers);
          void CheckBody(const auto& body);
          Type CheckType(const ast::NodePointer& type);
          Type CheckExpression(const ast::NodePointer& expression, Type target = nullptr);

          Type Dependency(const ast::NodePointer& expression);
          Type MemberType(Type object, const ast::BinaryOperatorNode& access);
          Type CheckConcrete(const ast::NodePointer& expression, Type target, bool condition = false);
          [[nodiscard]] Type Lookup(std::string_view name, bool typeName) const;
          Type Unresolved(std::string name);
          Type Reference(Type base, bool lvalue);
          [[nodiscard]] bool DependentArgument(const ast::NodePointer& argument) const;
          Type Pointer(Type base, typeSystem::Qualifiers qualifiers = typeSystem::Qualifiers::None);
          template <typename... Nodes> Type VisitOperands(const ast::Node& node);
          template <typename Node> Type Inspect(const Node& node);

          struct Binding
          {
               std::string name;
               Type type{};
               bool typeName{};
          };

          IR* _ir;
          std::vector<Binding> _bindings;
          std::vector<std::unique_ptr<typeSystem::TypeBase>> _dependentTypes;
          typeSystem::UnresolvedType _unknown{"<dependent>"};
          Type _returnType{};
     };

} // namespace ecpps::ir
