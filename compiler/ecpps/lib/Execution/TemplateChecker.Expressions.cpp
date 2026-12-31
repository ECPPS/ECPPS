#include <Execution/Context.h>
#include <Execution/Diagnostics.h>
#include <Execution/Expressions.h>
#include <Execution/IR.h>
#include <Execution/TemplateChecker.h>
#include <TypeSystem/ArithmeticTypes.h>
#include <algorithm>
#include <format>

namespace ecpps::ir
{
     TemplateChecker::Type TemplateChecker::CheckConcrete(const ast::NodePointer& expression, Type target,
                                                          bool condition)
     {
          Context context = this->_ir->GetContext();
          FunctionScope scope;
          scope.parentScope = &context.contextSequence.back()->GetScope();
          scope.returnType = typeSystem::g_void.get();
          auto locals = std::make_shared<std::vector<FunctionScope::LocalEntity>>();
          scope.SetLocals(locals);
          for (const auto& binding : this->_bindings)
          {
               if (binding.type == nullptr) continue;
               const auto* bindingType = IsDependent(binding.type) ? &this->_unknown : binding.type;
               if (binding.typeName) scope.typeAliases.insert_or_assign(binding.name, bindingType);
               else
                    locals->push_back({.local = Variable{binding.name, bindingType, StorageDuration::Automatic}});
          }
          context.contextSequence.push_back(std::make_shared<FunctionContext>(&scope, scope.returnType));
          IR scratch{&context};
          if (IsDependent(target)) target = nullptr;
          auto result = scratch.ParseExpression(expression, target);
          if (result == nullptr) return nullptr;
          if (target == nullptr) return result->Type();
          if (typeSystem::IsClass(target) || target->CastTo<typeSystem::ReferenceType>() != nullptr)
          {
               if (!scratch.ConstructorArgumentCost(target, result).has_value())
                    DiagnosticSink::Report<diagnostics::TypeError>(
                         context, std::format("Cannot bind '{}' to '{}'", result->Type()->Name(), target->Name()),
                         expression->Source());
               return target;
          }
          auto converted = scratch.ConvertTo(std::move(result), target, condition);
          return converted ? converted->Type() : nullptr;
     }

     void TemplateChecker::CheckCondition(const ast::NodePointer& expression)
     {
          if (expression == nullptr || Dependency(expression) != nullptr) return;
          const auto* boolean = GetTypeContext().Get({.kind = TypeKind::Fundamental, .data = BooleanRequest{}});
          CheckConcrete(expression, boolean, true);
     }

     TemplateChecker::Type TemplateChecker::CheckExpression(const ast::NodePointer& expression, Type target)
     {
          if (expression == nullptr) return nullptr;
          if (const auto* list = dynamic_cast<const ast::InitialiserListNode*>(expression.get()); list != nullptr)
          {
               for (const auto& item : list->Initialisers())
                    CheckExpression(item, list->Initialisers().size() == 1 ? target : nullptr);
               return target;
          }
          if (const auto* designated = dynamic_cast<const ast::DesignatedInitialiserNode*>(expression.get());
              designated != nullptr)
               return CheckExpression(designated->Initialiser());
          if (const auto* dependent = Dependency(expression); dependent != nullptr) return dependent;
          return CheckConcrete(expression, target);
     }

     TemplateChecker::Type TemplateChecker::MemberType(Type object, const ast::BinaryOperatorNode& access)
     {
          if (object == nullptr) return nullptr;
          if (access.Value() == ast::Operator::FullStop && typeSystem::IsPointer(object))
               DiagnosticSink::Report<diagnostics::TypeError>(
                    this->_ir->GetContext(), "Member access on a pointer requires '->'", access.Source());

          return &this->_unknown;
     }

     template <typename Node> TemplateChecker::Type TemplateChecker::Inspect(const Node& node)
     {
          if constexpr (requires {
                             node.Left();
                             node.Right();
                        })
          {
               const auto* left = Dependency(node.Left());
               if (node.Value() == ast::Operator::FullStop || node.Value() == ast::Operator::Arrow)
                    return MemberType(left, node);
               const auto* right = Dependency(node.Right());
               if (left == nullptr && right == nullptr) return nullptr;
               if (left == nullptr) CheckConcrete(node.Left(), nullptr);
               if (right == nullptr) CheckConcrete(node.Right(), nullptr);
               return &this->_unknown;
          }
          else if constexpr (requires { node.Arguments(); })
          {
               const auto& object = [&] -> const ast::NodePointer&
               {
                    if constexpr (requires { node.Object(); }) return node.Object();
                    else
                         return node.Function();
               }();
               const auto* base = Dependency(object);
               bool dependent = base != nullptr;
               std::vector<const ast::NodePointer*> concrete;
               for (const auto& argument : node.Arguments())
               {
                    if (Dependency(argument)) dependent = true;
                    else
                         concrete.push_back(&argument);
               }
               if (!dependent) return nullptr;
               if constexpr (requires { node.Object(); })
                    if (base == nullptr) CheckConcrete(object, nullptr);
               for (const auto* argument : concrete) CheckExpression(*argument);
               return &this->_unknown;
          }
          else if constexpr (requires { node.CanBeTypeId(); })
          {
               if (!node.CanBeTypeId()) return Dependency(node.Value());
               if (const auto* basic = dynamic_cast<const ast::BasicType*>(node.Value().get()); basic != nullptr)
                    if (const auto* value = Lookup(basic->Value().View(), false); value != nullptr)
                         return IsDependent(value) ? value : nullptr;
               const auto* type = CheckType(node.Value());
               return !type || IsDependent(type) ? &this->_unknown : nullptr;
          }
          else if constexpr (requires { node.TypeId(); })
          {
               const auto* type = CheckType(node.TypeId());
               if (type == nullptr || IsDependent(type))
               {
                    CheckExpression(node.Initialiser());
                    return Pointer(type ? type : &this->_unknown);
               }
               return Dependency(node.Initialiser());
          }
          else
          {
               const auto* operand = Dependency(node.Operand());
               if constexpr (requires { node.Category(); })
               {
                    const auto* type = CheckType(node.Type());
                    if (type == nullptr || IsDependent(type))
                    {
                         if (operand == nullptr) CheckConcrete(node.Operand(), nullptr);
                         return type ? type : &this->_unknown;
                    }
               }
               if (operand == nullptr) return nullptr;
               if constexpr (requires { node.UnaryType(); })
               {
                    if (node.Value() == ast::Operator::Asterisk)
                         if (const auto* pointer = operand->template CastTo<typeSystem::PointerType>();
                             pointer != nullptr)
                              return pointer->BaseType();
                    if (node.Value() == ast::Operator::Ampersand) return Pointer(operand);
               }
               return &this->_unknown;
          }
     }

     bool TemplateChecker::DependentArgument(const ast::NodePointer& argument) const
     {
          if (const auto* pointer = dynamic_cast<const ast::PointerType*>(argument.get()); pointer != nullptr)
               return DependentArgument(pointer->BaseType());
          if (const auto* reference = dynamic_cast<const ast::ReferenceType*>(argument.get()); reference != nullptr)
               return DependentArgument(reference->BaseType());
          if (const auto* id = dynamic_cast<const ast::SimpleTemplateIdNode*>(argument.get()); id != nullptr)
          {
               if (Lookup(id->Value().View(), false) != nullptr) return true;
               return std::ranges::any_of(id->Arguments(),
                                          [this](const auto& item)
                                          {
                                               return DependentArgument(item);
                                          });
          }
          if (const auto* basic = dynamic_cast<const ast::BasicType*>(argument.get()); basic != nullptr)
               return IsDependent(Lookup(basic->Value().View(), true)) ||
                      Lookup(basic->Value().View(), false) != nullptr;
          if (const auto* identifier = dynamic_cast<const ast::IdentifierNode*>(argument.get()); identifier != nullptr)
               return Lookup(identifier->Value().View(), false) != nullptr;
          return dynamic_cast<const ast::IntegerLiteralNode*>(argument.get()) == nullptr;
     }

     TemplateChecker::Type TemplateChecker::Dependency(const ast::NodePointer& expression)
     {
          if (expression == nullptr) return nullptr;
          if (const auto* identifier = dynamic_cast<const ast::IdentifierNode*>(expression.get());
              identifier != nullptr)
          {
               const auto* type = Lookup(identifier->Value().View(), false);
               if (!IsDependent(type)) return nullptr;
               if (const auto* reference = type->CastTo<typeSystem::ReferenceType>(); reference != nullptr)
                    return reference->BaseType();
               return type;
          }
          if (dynamic_cast<const ast::ThisNode*>(expression.get()) != nullptr) return Pointer(&this->_unknown);
          if (dynamic_cast<const ast::SimpleTemplateIdNode*>(expression.get()) != nullptr)
               return DependentArgument(expression) ? &this->_unknown : nullptr;
          if (const auto* qualified = dynamic_cast<const ast::QualifiedIdNode*>(expression.get()); qualified != nullptr)
          {
               for (const auto& part : qualified->Path())
                    if ((dynamic_cast<const ast::SimpleTemplateIdNode*>(part.get()) != nullptr &&
                         DependentArgument(part)) ||
                        Lookup(part->ToString(0), true) != nullptr)
                         return &this->_unknown;
               return nullptr;
          }
          if (const auto* list = dynamic_cast<const ast::InitialiserListNode*>(expression.get()); list != nullptr)
          {
               bool dependent = false;
               std::vector<const ast::NodePointer*> concrete;
               for (const auto& item : list->Initialisers())
                    if (Dependency(item)) dependent = true;
                    else
                         concrete.push_back(&item);
               if (dependent)
                    for (const auto* item : concrete) CheckExpression(*item);
               return dependent ? &this->_unknown : nullptr;
          }

          return VisitOperands<ast::BinaryOperatorNode, ast::UnaryOperatorNode, ast::CallOperatorNode,
                               ast::SubscriptOperatorNode, ast::CastNode, ast::SizeOfNode, ast::AlignOfNode,
                               ast::NewExpressionNode, ast::DeleteExpressionNode>(*expression);
     }

     template <typename... Nodes> TemplateChecker::Type TemplateChecker::VisitOperands(const ast::Node& node)
     {
          Type result{};
          const auto visit = [this, &node, &result]<typename Node>
          {
               const auto* expression = dynamic_cast<const Node*>(&node);
               if (expression == nullptr) return false;
               result = this->Inspect(*expression);
               return true;
          };
          if ((visit.template operator()<Nodes>() || ...)) return result;
          return nullptr;
     }

} // namespace ecpps::ir
