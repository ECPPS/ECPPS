#pragma once

#include <format>
#include <memory>
#include "Execution/Expressions.h"
namespace ecpps::ir
{
     struct FunctionScope;
}
namespace ecpps::ir::high
{
     class FunctionAddressNode final : public NodeBase
     {
     public:
          explicit FunctionAddressNode(std::shared_ptr<FunctionScope> function, Location source)
              : NodeBase(NodeKind::FunctionAddress, source), _function(std::move(function))
          {
          }

          [[nodiscard]] const std::shared_ptr<FunctionScope>& Function(void) const noexcept
          {
               return this->_function;
          }
          [[nodiscard]] std::string ToString(std::size_t indent) const override
          {
               return std::string(indent * ast::PrettyIndent, ' ') + "&<function>";
          }

     private:
          std::shared_ptr<FunctionScope> _function;
     };

     class AdditionNode final : public NodeBase
     {
     public:
          explicit AdditionNode(Expression left, Expression right, Location source)
              : NodeBase(NodeKind::Addition, source), _left(std::move(left)), _right(std::move(right))
          {
          }
          [[nodiscard]] const Expression& Left(void) const& noexcept
          {
               return this->_left;
          }
          [[nodiscard]] const Expression& Right(void) const& noexcept
          {
               return this->_right;
          }

          [[nodiscard]] Expression Left(void) && noexcept
          {
               return std::move(this->_left);
          }
          [[nodiscard]] Expression Right(void) && noexcept
          {
               return std::move(this->_right);
          }

          [[nodiscard]] std::string ToString(const std::size_t indent) const override
          {
               return std::string(indent * ast::PrettyIndent, ' ') + this->_left->Value()->ToString(0) + " + " +
                      this->_right->Value()->ToString(0);
          }

     private:
          Expression _left;
          Expression _right;
     };

     class SubtractionNode final : public NodeBase
     {
     public:
          explicit SubtractionNode(Expression left, Expression right, Location source)
              : NodeBase(NodeKind::Addition, source), _left(std::move(left)), _right(std::move(right))
          {
          }
          [[nodiscard]] const Expression& Left(void) const& noexcept
          {
               return this->_left;
          }
          [[nodiscard]] const Expression& Right(void) const& noexcept
          {
               return this->_right;
          }

          [[nodiscard]] Expression Left(void) && noexcept
          {
               return std::move(this->_left);
          }
          [[nodiscard]] Expression Right(void) && noexcept
          {
               return std::move(this->_right);
          }

          [[nodiscard]] std::string ToString(const std::size_t indent) const override
          {
               return std::string(indent * ast::PrettyIndent, ' ') + this->_left->Value()->ToString(0) + " - " +
                      this->_right->Value()->ToString(0);
          }

     private:
          Expression _left;
          Expression _right;
     };

     class MultiplicationNode final : public NodeBase
     {
     public:
          explicit MultiplicationNode(Expression left, Expression right, Location source)
              : NodeBase(NodeKind::Addition, source), _left(std::move(left)), _right(std::move(right))
          {
          }
          [[nodiscard]] const Expression& Left(void) const& noexcept
          {
               return this->_left;
          }
          [[nodiscard]] const Expression& Right(void) const& noexcept
          {
               return this->_right;
          }

          [[nodiscard]] Expression Left(void) && noexcept
          {
               return std::move(this->_left);
          }
          [[nodiscard]] Expression Right(void) && noexcept
          {
               return std::move(this->_right);
          }

          [[nodiscard]] std::string ToString(const std::size_t indent) const override
          {
               return std::string(indent * ast::PrettyIndent, ' ') + this->_left->Value()->ToString(0) + " * " +
                      this->_right->Value()->ToString(0);
          }

     private:
          Expression _left;
          Expression _right;
     };
     class LeftShiftNode final : public NodeBase
     {
     public:
          explicit LeftShiftNode(Expression left, Expression right, Location source)
              : NodeBase(NodeKind::LeftBitShift, source), _left(std::move(left)), _right(std::move(right))
          {
          }
          [[nodiscard]] const Expression& Left(void) const& noexcept
          {
               return this->_left;
          }
          [[nodiscard]] const Expression& Right(void) const& noexcept
          {
               return this->_right;
          }

          [[nodiscard]] Expression Left(void) && noexcept
          {
               return std::move(this->_left);
          }
          [[nodiscard]] Expression Right(void) && noexcept
          {
               return std::move(this->_right);
          }

          [[nodiscard]] std::string ToString(const std::size_t indent) const override
          {
               return std::string(indent * ast::PrettyIndent, ' ') + this->_left->Value()->ToString(0) + " << " +
                      this->_right->Value()->ToString(0);
          }

     private:
          Expression _left;
          Expression _right;
     };
     class RightShiftNode final : public NodeBase
     {
     public:
          explicit RightShiftNode(Expression left, Expression right, Location source)
              : NodeBase(NodeKind::RightBitShift, source), _left(std::move(left)), _right(std::move(right))
          {
          }
          [[nodiscard]] const Expression& Left(void) const& noexcept
          {
               return this->_left;
          }
          [[nodiscard]] const Expression& Right(void) const& noexcept
          {
               return this->_right;
          }

          [[nodiscard]] Expression Left(void) && noexcept
          {
               return std::move(this->_left);
          }
          [[nodiscard]] Expression Right(void) && noexcept
          {
               return std::move(this->_right);
          }

          [[nodiscard]] std::string ToString(const std::size_t indent) const override
          {
               return std::string(indent * ast::PrettyIndent, ' ') + this->_left->Value()->ToString(0) + " >> " +
                      this->_right->Value()->ToString(0);
          }

     private:
          Expression _left;
          Expression _right;
     };
     class DivideNode final : public NodeBase
     {
     public:
          explicit DivideNode(Expression left, Expression right, Location source)
              : NodeBase(NodeKind::Addition, source), _left(std::move(left)), _right(std::move(right))
          {
          }
          [[nodiscard]] const Expression& Left(void) const& noexcept
          {
               return this->_left;
          }
          [[nodiscard]] const Expression& Right(void) const& noexcept
          {
               return this->_right;
          }

          [[nodiscard]] Expression Left(void) && noexcept
          {
               return std::move(this->_left);
          }
          [[nodiscard]] Expression Right(void) && noexcept
          {
               return std::move(this->_right);
          }

          [[nodiscard]] std::string ToString(const std::size_t indent) const override
          {
               return std::string(indent * ast::PrettyIndent, ' ') + this->_left->Value()->ToString(0) + " / " +
                      this->_right->Value()->ToString(0);
          }

     private:
          Expression _left;
          Expression _right;
     };
     class ModuloNode final : public NodeBase
     {
     public:
          explicit ModuloNode(Expression left, Expression right, Location source)
              : NodeBase(NodeKind::Addition, source), _left(std::move(left)), _right(std::move(right))
          {
          }
          [[nodiscard]] const Expression& Left(void) const& noexcept
          {
               return this->_left;
          }
          [[nodiscard]] const Expression& Right(void) const& noexcept
          {
               return this->_right;
          }

          [[nodiscard]] Expression Left(void) && noexcept
          {
               return std::move(this->_left);
          }
          [[nodiscard]] Expression Right(void) && noexcept
          {
               return std::move(this->_right);
          }

          [[nodiscard]] std::string ToString(const std::size_t indent) const override
          {
               return std::string(indent * ast::PrettyIndent, ' ') + this->_left->Value()->ToString(0) + " % " +
                      this->_right->Value()->ToString(0);
          }

     private:
          Expression _left;
          Expression _right;
     };
     class BinaryOrNode final : public NodeBase
     {
     public:
          explicit BinaryOrNode(Expression left, Expression right, Location source)
              : NodeBase(NodeKind::Or, source), _left(std::move(left)), _right(std::move(right))
          {
          }
          [[nodiscard]] const Expression& Left(void) const& noexcept
          {
               return this->_left;
          }
          [[nodiscard]] const Expression& Right(void) const& noexcept
          {
               return this->_right;
          }

          [[nodiscard]] Expression Left(void) && noexcept
          {
               return std::move(this->_left);
          }
          [[nodiscard]] Expression Right(void) && noexcept
          {
               return std::move(this->_right);
          }

          [[nodiscard]] std::string ToString(const std::size_t indent) const override
          {
               return std::string(indent * ast::PrettyIndent, ' ') + this->_left->Value()->ToString(0) + " | " +
                      this->_right->Value()->ToString(0);
          }

     private:
          Expression _left;
          Expression _right;
     };
     class BinaryAndNode final : public NodeBase
     {
     public:
          explicit BinaryAndNode(Expression left, Expression right, Location source)
              : NodeBase(NodeKind::And, source), _left(std::move(left)), _right(std::move(right))
          {
          }
          [[nodiscard]] const Expression& Left(void) const& noexcept
          {
               return this->_left;
          }
          [[nodiscard]] const Expression& Right(void) const& noexcept
          {
               return this->_right;
          }

          [[nodiscard]] Expression Left(void) && noexcept
          {
               return std::move(this->_left);
          }
          [[nodiscard]] Expression Right(void) && noexcept
          {
               return std::move(this->_right);
          }

          [[nodiscard]] std::string ToString(const std::size_t indent) const override
          {
               return std::string(indent * ast::PrettyIndent, ' ') + this->_left->Value()->ToString(0) + " & " +
                      this->_right->Value()->ToString(0);
          }

     private:
          Expression _left;
          Expression _right;
     };
     class BinaryXorNode final : public NodeBase
     {
     public:
          explicit BinaryXorNode(Expression left, Expression right, Location source)
              : NodeBase(NodeKind::Xor, source), _left(std::move(left)), _right(std::move(right))
          {
          }
          [[nodiscard]] const Expression& Left(void) const& noexcept
          {
               return this->_left;
          }
          [[nodiscard]] const Expression& Right(void) const& noexcept
          {
               return this->_right;
          }

          [[nodiscard]] Expression Left(void) && noexcept
          {
               return std::move(this->_left);
          }
          [[nodiscard]] Expression Right(void) && noexcept
          {
               return std::move(this->_right);
          }

          [[nodiscard]] std::string ToString(const std::size_t indent) const override
          {
               return std::string(indent * ast::PrettyIndent, ' ') + this->_left->Value()->ToString(0) + " ^ " +
                      this->_right->Value()->ToString(0);
          }

     private:
          Expression _left;
          Expression _right;
     };

     class ConvertNode final : public NodeBase
     {
     public:
          ConvertNode(Expression operand, ecpps::typeSystem::NonowningTypePointer targetType, Location source)
              : NodeBase(NodeKind::Convert, source), _operand(std::move(operand)), _targetType(targetType)
          {
          }

          [[nodiscard]] const Expression& Operand(void) const& noexcept
          {
               return this->_operand;
          }
          [[nodiscard]] Expression Operand(void) && noexcept
          {
               return std::move(this->_operand);
          }
          [[nodiscard]] ecpps::typeSystem::NonowningTypePointer TargetType(void) const noexcept
          {
               return this->_targetType;
          }

          [[nodiscard]] std::string ToString(std::size_t indent) const override
          {
               return std::string(indent * ast::PrettyIndent, ' ') + "__convert<" + _targetType->RawName() + ">(" +
                      _operand->Value()->ToString(0) + ")";
          }

     private:
          Expression _operand;
          ecpps::typeSystem::NonowningTypePointer _targetType;
     };

     class PointerConversionNode final : public NodeBase
     {
     public:
          PointerConversionNode(Expression operand, ecpps::typeSystem::NonowningTypePointer targetType, Location source)
              : NodeBase(NodeKind::PointerConversion, source), _operand(std::move(operand)), _targetType(targetType)
          {
          }

          [[nodiscard]] const Expression& Operand(void) const& noexcept
          {
               return this->_operand;
          }
          [[nodiscard]] Expression Operand(void) && noexcept
          {
               return std::move(this->_operand);
          }
          [[nodiscard]] ecpps::typeSystem::NonowningTypePointer TargetType(void) const noexcept
          {
               return this->_targetType;
          }

          [[nodiscard]] std::string ToString(std::size_t indent) const override
          {
               return std::string(indent * ast::PrettyIndent, ' ') + "__pointer_cast<" + _targetType->RawName() + ">(" +
                      _operand->Value()->ToString(0) + ")";
          }

     private:
          Expression _operand;
          ecpps::typeSystem::NonowningTypePointer _targetType;
     };

     class AddressOfNode final : public NodeBase
     {
     public:
          explicit AddressOfNode(Expression operand, Location source)
              : NodeBase(NodeKind::AddressOf, source), _operand(std::move(operand))
          {
          }

          [[nodiscard]] const Expression& Operand(void) const& noexcept
          {
               return this->_operand;
          }
          [[nodiscard]] Expression Operand(void) && noexcept
          {
               return std::move(this->_operand);
          }

          [[nodiscard]] std::string ToString(const std::size_t indent) const override
          {
               return std::string(indent * ast::PrettyIndent, ' ') + "__address_of(" +
                      this->_operand->Value()->ToString(0) + ")";
          }

     private:
          Expression _operand;
     };

     class CompareNode final : public NodeBase
     {
     public:
          explicit CompareNode(Expression left, Expression right, ComparisonPredicate predicate, Location source,
                               bool materialise = false)
              : NodeBase(NodeKind::Compare, source), _left(std::move(left)), _right(std::move(right)),
                _predicate(predicate), _materialise(materialise)
          {
          }

          [[nodiscard]] ComparisonPredicate Predicate(void) const noexcept
          {
               return this->_predicate;
          }
          [[nodiscard]] bool Materialises(void) const noexcept
          {
               return this->_materialise;
          }
          [[nodiscard]] Expression Left(void) &&
          {
               return std::move(this->_left);
          }
          [[nodiscard]] Expression Right(void) &&
          {
               return std::move(this->_right);
          }

          [[nodiscard]] std::string ToString(const std::size_t indent) const override
          {
               return std::string(indent * ast::PrettyIndent, ' ') + "(" + this->_left->Value()->ToString(0) + " " +
                      std::string(ecpps::ir::ToString(this->_predicate)) + " " + this->_right->Value()->ToString(0) +
                      ")";
          }

     private:
          Expression _left;
          Expression _right;
          ComparisonPredicate _predicate;
          bool _materialise;
     };

     class DereferenceNode final : public NodeBase
     {
     public:
          explicit DereferenceNode(Expression operand, Location source)
              : NodeBase(NodeKind::Dereference, source), _operand(std::move(operand))
          {
          }

          [[nodiscard]] const Expression& Operand(void) const& noexcept
          {
               return this->_operand;
          }
          [[nodiscard]] Expression Operand(void) && noexcept
          {
               return std::move(this->_operand);
          }

          [[nodiscard]] std::string ToString(const std::size_t indent) const override
          {
               return std::string(indent * ast::PrettyIndent, ' ') + "__dereference(" +
                      this->_operand->Value()->ToString(0) + ")";
          }

     private:
          Expression _operand;
     };
     class AdditionAssignNode final : public NodeBase
     {
     public:
          explicit AdditionAssignNode(Expression left, Expression right, Location source)
              : NodeBase(NodeKind::Addition, source), _left(std::move(left)), _right(std::move(right))
          {
          }
          [[nodiscard]] const Expression& Left(void) const& noexcept
          {
               return this->_left;
          }
          [[nodiscard]] const Expression& Right(void) const& noexcept
          {
               return this->_right;
          }

          [[nodiscard]] Expression Left(void) && noexcept
          {
               return std::move(this->_left);
          }
          [[nodiscard]] Expression Right(void) && noexcept
          {
               return std::move(this->_right);
          }

          [[nodiscard]] std::string ToString(const std::size_t indent) const override
          {
               return std::string(indent * ast::PrettyIndent, ' ') + this->_left->Value()->ToString(0) +
                      " += " + this->_right->Value()->ToString(0);
          }

     private:
          Expression _left;
          Expression _right;
     };
     class AssignNode final : public NodeBase
     {
     public:
          explicit AssignNode(Expression left, Expression right, Location source)
              : NodeBase(NodeKind::Store, source), _left(std::move(left)), _right(std::move(right))
          {
          }
          [[nodiscard]] const Expression& Left(void) const& noexcept
          {
               return this->_left;
          }
          [[nodiscard]] const Expression& Right(void) const& noexcept
          {
               return this->_right;
          }

          [[nodiscard]] Expression Left(void) && noexcept
          {
               return std::move(this->_left);
          }
          [[nodiscard]] Expression Right(void) && noexcept
          {
               return std::move(this->_right);
          }

          [[nodiscard]] std::string ToString(const std::size_t indent) const override
          {
               return std::string(indent * ast::PrettyIndent, ' ') + this->_left->Value()->ToString(0) + " = " +
                      this->_right->Value()->ToString(0);
          }

     private:
          Expression _left;
          Expression _right;
     };
     class SubtractionAssignNode final : public NodeBase
     {
     public:
          explicit SubtractionAssignNode(Expression left, Expression right, Location source)
              : NodeBase(NodeKind::Addition, source), _left(std::move(left)), _right(std::move(right))
          {
          }
          [[nodiscard]] const Expression& Left(void) const& noexcept
          {
               return this->_left;
          }
          [[nodiscard]] const Expression& Right(void) const& noexcept
          {
               return this->_right;
          }

          [[nodiscard]] Expression Left(void) && noexcept
          {
               return std::move(this->_left);
          }
          [[nodiscard]] Expression Right(void) && noexcept
          {
               return std::move(this->_right);
          }

          [[nodiscard]] std::string ToString(const std::size_t indent) const override
          {
               return std::string(indent * ast::PrettyIndent, ' ') + this->_left->Value()->ToString(0) +
                      " -= " + this->_right->Value()->ToString(0);
          }

     private:
          Expression _left;
          Expression _right;
     };

     class CompoundAssignmentNode final : public NodeBase
     {
     public:
          explicit CompoundAssignmentNode(Expression left, Expression right, const ast::Operator operator_,
                                          Location source)
              : NodeBase(NodeKind::Store, source), _left(std::move(left)), _right(std::move(right)),
                _operator(operator_)
          {
          }
          [[nodiscard]] const Expression& Left(void) const& noexcept
          {
               return this->_left;
          }
          [[nodiscard]] const Expression& Right(void) const& noexcept
          {
               return this->_right;
          }
          [[nodiscard]] ast::Operator Operation(void) const noexcept
          {
               return this->_operator;
          }

          [[nodiscard]] Expression Left(void) && noexcept
          {
               return std::move(this->_left);
          }
          [[nodiscard]] Expression Right(void) && noexcept
          {
               return std::move(this->_right);
          }

          [[nodiscard]] std::string ToString(const std::size_t indent) const override
          {
               return std::string(indent * ast::PrettyIndent, ' ') + this->_left->Value()->ToString(0) + " " +
                      ast::ToString(this->_operator) + " " + this->_right->Value()->ToString(0);
          }

     private:
          Expression _left;
          Expression _right;
          ast::Operator _operator;
     };

     class PostIncrementNode final : public NodeBase
     {
     public:
          explicit PostIncrementNode(Expression operand, std::size_t increment, Location source)
              : NodeBase(NodeKind::Addition, source), _operand(std::move(operand)), _increment(increment)
          {
          }
          [[nodiscard]] const Expression& Operand(void) const& noexcept
          {
               return this->_operand;
          }
          [[nodiscard]] Expression Operand(void) && noexcept
          {
               return std::move(this->_operand);
          }
          [[nodiscard]] std::size_t IncrementValue(void) const noexcept
          {
               return this->_increment;
          }

          [[nodiscard]] std::string ToString(const std::size_t indent) const override
          {
               return std::string(indent * ast::PrettyIndent, ' ') + this->_operand->Value()->ToString(0) + " ++ " +
                      std::to_string(this->_increment);
          }

     private:
          Expression _operand;
          std::size_t _increment;
     };
     class BitwiseNotNode final : public NodeBase
     {
     public:
          explicit BitwiseNotNode(Expression operand, Location source)
              : NodeBase(NodeKind::BitwiseNot, source), _operand(std::move(operand))
          {
          }
          [[nodiscard]] const Expression& Operand(void) const& noexcept
          {
               return this->_operand;
          }
          [[nodiscard]] Expression Operand(void) && noexcept
          {
               return std::move(this->_operand);
          }

          [[nodiscard]] std::string ToString(const std::size_t indent) const override
          {
               return std::format("{}~{}", std::string(indent * ast::PrettyIndent, ' '),
                                  this->_operand->Value()->ToString(0));
          }

     private:
          Expression _operand;
     };
     class ArithmeticNegationNode final : public NodeBase
     {
     public:
          explicit ArithmeticNegationNode(Expression operand, Location source)
              : NodeBase(NodeKind::ArithmeticNegation, source), _operand(std::move(operand))
          {
          }
          [[nodiscard]] const Expression& Operand(void) const& noexcept
          {
               return this->_operand;
          }
          [[nodiscard]] Expression Operand(void) && noexcept
          {
               return std::move(this->_operand);
          }

          [[nodiscard]] std::string ToString(const std::size_t indent) const override
          {
               return std::format("{}-{}", std::string(indent * ast::PrettyIndent, ' '),
                                  this->_operand->Value()->ToString(0));
          }

     private:
          Expression _operand;
     };

     class PostDecrementNode final : public NodeBase
     {
     public:
          explicit PostDecrementNode(Expression operand, std::size_t increment, Location source)
              : NodeBase(NodeKind::Addition, source), _operand(std::move(operand)), _increment(increment)
          {
          }
          [[nodiscard]] const Expression& Operand(void) const& noexcept
          {
               return this->_operand;
          }
          [[nodiscard]] Expression Operand(void) && noexcept
          {
               return std::move(this->_operand);
          }
          [[nodiscard]] std::size_t IncrementValue(void) const noexcept
          {
               return this->_increment;
          }

          [[nodiscard]] std::string ToString(const std::size_t indent) const override
          {
               return std::string(indent * ast::PrettyIndent, ' ') + this->_operand->Value()->ToString(0) + " -- " +
                      std::to_string(this->_increment);
          }

     private:
          Expression _operand;
          std::size_t _increment;
     };
     class ThisExpressionNode final : public NodeBase
     {
     public:
          explicit ThisExpressionNode(Location source) : NodeBase(NodeKind::ThisExpression, source)
          {
          }
          [[nodiscard]] std::string ToString(const std::size_t indent) const override
          {
               return std::string(indent * ast::PrettyIndent, ' ') + "this";
          }
     };
     class NullptrNode final : public NodeBase
     {
     public:
          explicit NullptrNode(Location source) : NodeBase(NodeKind::Nullptr, source)
          {
          }
          [[nodiscard]] std::string ToString(const std::size_t indent) const override
          {
               return std::string(indent * ast::PrettyIndent, ' ') + "nullptr";
          }
     };
} // namespace ecpps::ir::high
