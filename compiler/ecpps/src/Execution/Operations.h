#pragma once

#include <RuntimeAssert.h>
#include <cstdint>
#include <exception>
#include <optional>
#include "../Parsing/AST.h"
#include "Context.h"
#include "Execution/MemoryAccess.h"
#include "Expressions.h"
#include "NodeBase.h"

namespace ecpps::ir
{
     struct FunctionScope;

     enum struct BinaryOperationLevel : std::uint_fast8_t
     {
          None,
          Atomic,
          Assign,
          AtomicAssign,
     };

     class SSARegisterReferenceNode final : public NodeBase
     {
     public:
          explicit SSARegisterReferenceNode(const SingleAssignRegisterNode* reg, Location source)
              : NodeBase(NodeKind::Load, source), _reg(reg)
          {
               runtime_assert(this->_reg != nullptr, "Register reference cannot be null");

               if (this->_reg != nullptr) this->_reg->Use();
          }

          [[nodiscard]] const SingleAssignRegisterNode& Reg() const noexcept
          {
               return *this->_reg;
          }

          [[nodiscard]] std::string ToString(std::size_t indent) const override
          {
               return std::string(indent * ast::PrettyIndent, ' ') + this->_reg->ToString(0);
          }

          [[nodiscard]] std::expected<ConstantEvaluatedResult, std::stack<diagnostics::DiagnosticsMessage>>
          TryConstantEvaluate(const EvaluationContext& evaluationContext) const override
          {
               return NodeBase::TryConstantEvaluate(evaluationContext);
          }

     private:
          const SingleAssignRegisterNode* _reg;
     };

     class LoadNode final : public NodeBase
     {
     public:
          explicit LoadNode(std::string address, Location source)
              : NodeBase(NodeKind::Load, source), _address(std::move(address))
          {
          }

          [[nodiscard]] const std::string& Address(void) const noexcept
          {
               return this->_address;
          }

          [[nodiscard]] std::string ToString(const std::size_t indent) const override
          {
               return std::string(indent * ast::PrettyIndent, ' ') + this->_address;
          }

     private:
          std::string _address;
     };
     class ReferenceNode final : public NodeBase
     {
     public:
          explicit ReferenceNode(std::string address, Location source)
              : NodeBase(NodeKind::Reference, source), _address(std::move(address))
          {
          }

          [[nodiscard]] const std::string& Address(void) const noexcept
          {
               return this->_address;
          }

          [[nodiscard]] std::string ToString(const std::size_t indent) const override
          {
               return std::string(indent * ast::PrettyIndent, ' ') + "&" + this->_address;
          }

     private:
          std::string _address;
     };

     class SSALoadNode final : public NodeBase
     {
     public:
          explicit SSALoadNode(SSAPointer result, const SingleAssignRegisterNode* address, MemoryAccess access,
                               Location source)
              : NodeBase(NodeKind::Load, source), _result(std::move(result)), _address(address), _access(access)
          {
               runtime_assert(this->_result != nullptr, "Invalid SSA result");
               runtime_assert(this->_address != nullptr, "Invalid SSA address");

               if (this->_address != nullptr) this->_address->Use();
               this->_access.Verify();
          }
          [[nodiscard]] const MemoryAccess& Access(void) const noexcept
          {
               return this->_access;
          }

          [[nodiscard]] const SingleAssignRegisterNode& Result() const noexcept
          {
               return *this->_result;
          }
          [[nodiscard]] const SingleAssignRegisterNode& Address() const noexcept
          {
               return *this->_address;
          }

          [[nodiscard]] std::string ToString(std::size_t indent) const override
          {
               return std::format("{: <{}}{} = {} __load({})", ' ', indent * ast::PrettyIndent,
                                  this->_result->ToString(0), this->_access.ToString(), this->_address->ToString(0));
          }

     private:
          SSAPointer _result;
          const SingleAssignRegisterNode* _address;
          MemoryAccess _access;
     };

     class SSALabelNode final : public NodeBase
     {
     public:
          explicit SSALabelNode(std::string name, Location source)
              : NodeBase(NodeKind::Label, source), _name(std::move(name))
          {
          }

          [[nodiscard]] const std::string& Name(void) const noexcept
          {
               return this->_name;
          }

          [[nodiscard]] std::string ToString(std::size_t indent) const override
          {
               return std::format("{: <{}}{}:", ' ', indent * ast::PrettyIndent, this->_name);
          }

     private:
          std::string _name;
     };
     class SSAGotoNode final : public NodeBase
     {
     public:
          explicit SSAGotoNode(std::string name, Location source)
              : NodeBase(NodeKind::Label, source), _name(std::move(name))
          {
          }

          [[nodiscard]] const std::string& Name(void) const noexcept
          {
               return this->_name;
          }

          [[nodiscard]] std::string ToString(std::size_t indent) const override
          {
               return std::format("{: <{}}{} {}", ' ', indent * ast::PrettyIndent, "goto", this->_name);
          }

     private:
          std::string _name;
     };

     class SSACompareNode final : public NodeBase
     {
     public:
          explicit SSACompareNode(SSAPointer result, const SingleAssignRegisterNode* left,
                                  const SingleAssignRegisterNode* right, ComparisonPredicate predicate, Location source)
              : NodeBase(NodeKind::Compare, source), _result(std::move(result)), _left(left), _right(right),
                _predicate(predicate)
          {
               runtime_assert(this->_result != nullptr, "Invalid SSA result");
               runtime_assert(this->_left != nullptr, "Invalid SSA left operand");
               runtime_assert(this->_right != nullptr, "Invalid SSA right operand");

               if (this->_left != nullptr) this->_left->Use();
               if (this->_right != nullptr) this->_right->Use();
          }

          [[nodiscard]] const SingleAssignRegisterNode& Result(void) const noexcept
          {
               return *this->_result;
          }
          [[nodiscard]] const SingleAssignRegisterNode& Left(void) const noexcept
          {
               return *this->_left;
          }
          [[nodiscard]] const SingleAssignRegisterNode& Right(void) const noexcept
          {
               return *this->_right;
          }
          [[nodiscard]] ComparisonPredicate Predicate(void) const noexcept
          {
               return this->_predicate;
          }

          [[nodiscard]] std::string ToString(std::size_t indent) const override
          {
               return std::format("{: <{}}{} = __cmp_{} {}, {}", ' ', indent * ast::PrettyIndent,
                                  this->_result->ToString(0), ecpps::ir::ToString(this->_predicate),
                                  this->_left->ToString(0), this->_right->ToString(0));
          }

     private:
          SSAPointer _result;
          const SingleAssignRegisterNode* _left;
          const SingleAssignRegisterNode* _right;
          ComparisonPredicate _predicate;
     };

     class SSABranchNode final : public NodeBase
     {
     public:
          explicit SSABranchNode(const SingleAssignRegisterNode* condition, std::string trueLabel,
                                 std::string falseLabel, Location source)
              : NodeBase(NodeKind::Branch, source), _condition(condition), _trueLabel(std::move(trueLabel)),
                _falseLabel(std::move(falseLabel))
          {
               runtime_assert(this->_condition != nullptr, "Invalid SSA condition");
               if (this->_condition != nullptr) this->_condition->Use();
          }

          [[nodiscard]] const SingleAssignRegisterNode& Condition(void) const noexcept
          {
               return *this->_condition;
          }
          [[nodiscard]] const std::string& TrueLabel(void) const noexcept
          {
               return this->_trueLabel;
          }
          [[nodiscard]] const std::string& FalseLabel(void) const noexcept
          {
               return this->_falseLabel;
          }

          [[nodiscard]] std::string ToString(std::size_t indent) const override
          {
               return std::format("{: <{}}__branch {}, {}, {}", ' ', indent * ast::PrettyIndent,
                                  this->_condition->ToString(0), this->_trueLabel, this->_falseLabel);
          }

     private:
          const SingleAssignRegisterNode* _condition;
          std::string _trueLabel;
          std::string _falseLabel;
     };

     class SSAAddNode final : public NodeBase
     {
     public:
          explicit SSAAddNode(SSAPointer result, const SingleAssignRegisterNode* left,
                              const SingleAssignRegisterNode* right, Location source)
              : NodeBase(NodeKind::Addition, source), _result(std::move(result)), _left(left), _right(right)
          {
               runtime_assert(this->_result != nullptr, "Invalid SSA result");
               runtime_assert(this->_left != nullptr, "Invalid SSA left operand");
               runtime_assert(this->_right != nullptr, "Invalid SSA right operand");

               if (this->_left != nullptr) this->_left->Use();
               if (this->_right != nullptr) this->_right->Use();
          }

          [[nodiscard]] const SingleAssignRegisterNode& Result() const noexcept
          {
               return *this->_result;
          }
          [[nodiscard]] const SingleAssignRegisterNode& Left() const noexcept
          {
               return *this->_left;
          }
          [[nodiscard]] const SingleAssignRegisterNode& Right() const noexcept
          {
               return *this->_right;
          }

          [[nodiscard]] std::string ToString(std::size_t indent) const override
          {
               return std::format("{: <{}}{} = {} + {}", ' ', indent * ast::PrettyIndent, this->_result->ToString(0),
                                  this->_left->ToString(0), this->_right->ToString(0));
          }

     private:
          SSAPointer _result;
          const SingleAssignRegisterNode* _left;
          const SingleAssignRegisterNode* _right;
     };

     class SSASubNode final : public NodeBase
     {
     public:
          explicit SSASubNode(SSAPointer result, const SingleAssignRegisterNode* left,
                              const SingleAssignRegisterNode* right, Location source)
              : NodeBase(NodeKind::Subtraction, source), _result(std::move(result)), _left(left), _right(right)
          {
               runtime_assert(this->_result != nullptr, "Invalid SSA result");
               runtime_assert(this->_left != nullptr, "Invalid SSA left operand");
               runtime_assert(this->_right != nullptr, "Invalid SSA right operand");

               if (this->_left != nullptr) this->_left->Use();
               if (this->_right != nullptr) this->_right->Use();
          }

          [[nodiscard]] const SingleAssignRegisterNode& Result() const noexcept
          {
               return *this->_result;
          }
          [[nodiscard]] const SingleAssignRegisterNode& Left() const noexcept
          {
               return *this->_left;
          }
          [[nodiscard]] const SingleAssignRegisterNode& Right() const noexcept
          {
               return *this->_right;
          }

          [[nodiscard]] std::string ToString(std::size_t indent) const override
          {
               return std::format("{: <{}}{} = {} - {}", ' ', indent * ast::PrettyIndent, this->_result->ToString(0),
                                  this->_left->ToString(0), this->_right->ToString(0));
          }

     private:
          SSAPointer _result;
          const SingleAssignRegisterNode* _left;
          const SingleAssignRegisterNode* _right;
     };

     class SSAMulNode final : public NodeBase
     {
     public:
          explicit SSAMulNode(SSAPointer result, const SingleAssignRegisterNode* left,
                              const SingleAssignRegisterNode* right, Location source)
              : NodeBase(NodeKind::Multiplication, source), _result(std::move(result)), _left(left), _right(right)
          {
               runtime_assert(this->_result != nullptr, "Invalid SSA result");
               runtime_assert(this->_left != nullptr, "Invalid SSA left operand");
               runtime_assert(this->_right != nullptr, "Invalid SSA right operand");

               if (this->_left != nullptr) this->_left->Use();
               if (this->_right != nullptr) this->_right->Use();
          }

          [[nodiscard]] const SingleAssignRegisterNode& Result() const noexcept
          {
               return *this->_result;
          }
          [[nodiscard]] const SingleAssignRegisterNode& Left() const noexcept
          {
               return *this->_left;
          }
          [[nodiscard]] const SingleAssignRegisterNode& Right() const noexcept
          {
               return *this->_right;
          }

          [[nodiscard]] std::string ToString(std::size_t indent) const override
          {
               return std::format("{: <{}}{} = {} * {}", ' ', indent * ast::PrettyIndent, this->_result->ToString(0),
                                  this->_left->ToString(0), this->_right->ToString(0));
          }

     private:
          SSAPointer _result;
          const SingleAssignRegisterNode* _left;
          const SingleAssignRegisterNode* _right;
     };
     class SSALeftShiftNode final : public NodeBase
     {
     public:
          explicit SSALeftShiftNode(SSAPointer result, const SingleAssignRegisterNode* left,
                                    const SingleAssignRegisterNode* right, Location source)
              : NodeBase(NodeKind::LeftBitShift, source), _result(std::move(result)), _left(left), _right(right)
          {
               runtime_assert(this->_result != nullptr, "Invalid SSA result");
               runtime_assert(this->_left != nullptr, "Invalid SSA left operand");
               runtime_assert(this->_right != nullptr, "Invalid SSA right operand");

               if (this->_left != nullptr) this->_left->Use();
               if (this->_right != nullptr) this->_right->Use();
          }

          [[nodiscard]] const SingleAssignRegisterNode& Result() const noexcept
          {
               return *this->_result;
          }
          [[nodiscard]] const SingleAssignRegisterNode& Left() const noexcept
          {
               return *this->_left;
          }
          [[nodiscard]] const SingleAssignRegisterNode& Right() const noexcept
          {
               return *this->_right;
          }

          [[nodiscard]] std::string ToString(std::size_t indent) const override
          {
               return std::format("{: <{}}{} = {} << {}", ' ', indent * ast::PrettyIndent, this->_result->ToString(0),
                                  this->_left->ToString(0), this->_right->ToString(0));
          }

     private:
          SSAPointer _result;
          const SingleAssignRegisterNode* _left;
          const SingleAssignRegisterNode* _right;
     };
     class SSARightShiftNode final : public NodeBase
     {
     public:
          explicit SSARightShiftNode(SSAPointer result, const SingleAssignRegisterNode* left,
                                     const SingleAssignRegisterNode* right, Location source)
              : NodeBase(NodeKind::RightBitShift, source), _result(std::move(result)), _left(left), _right(right)
          {
               runtime_assert(this->_result != nullptr, "Invalid SSA result");
               runtime_assert(this->_left != nullptr, "Invalid SSA left operand");
               runtime_assert(this->_right != nullptr, "Invalid SSA right operand");

               if (this->_left != nullptr) this->_left->Use();
               if (this->_right != nullptr) this->_right->Use();
          }

          [[nodiscard]] const SingleAssignRegisterNode& Result() const noexcept
          {
               return *this->_result;
          }
          [[nodiscard]] const SingleAssignRegisterNode& Left() const noexcept
          {
               return *this->_left;
          }
          [[nodiscard]] const SingleAssignRegisterNode& Right() const noexcept
          {
               return *this->_right;
          }

          [[nodiscard]] std::string ToString(std::size_t indent) const override
          {
               return std::format("{: <{}}{} = {} >> {}", ' ', indent * ast::PrettyIndent, this->_result->ToString(0),
                                  this->_left->ToString(0), this->_right->ToString(0));
          }

     private:
          SSAPointer _result;
          const SingleAssignRegisterNode* _left;
          const SingleAssignRegisterNode* _right;
     };

     class SSADivNode final : public NodeBase
     {
     public:
          explicit SSADivNode(SSAPointer result, const SingleAssignRegisterNode* left,
                              const SingleAssignRegisterNode* right, Location source)
              : NodeBase(NodeKind::Division, source), _result(std::move(result)), _left(left), _right(right)
          {
               runtime_assert(this->_result != nullptr, "Invalid SSA result");
               runtime_assert(this->_left != nullptr, "Invalid SSA left operand");
               runtime_assert(this->_right != nullptr, "Invalid SSA right operand");

               if (this->_left != nullptr) this->_left->Use();
               if (this->_right != nullptr) this->_right->Use();
          }

          [[nodiscard]] const SingleAssignRegisterNode& Result() const noexcept
          {
               return *this->_result;
          }
          [[nodiscard]] const SingleAssignRegisterNode& Left() const noexcept
          {
               return *this->_left;
          }
          [[nodiscard]] const SingleAssignRegisterNode& Right() const noexcept
          {
               return *this->_right;
          }

          [[nodiscard]] std::string ToString(std::size_t indent) const override
          {
               return std::format("{: <{}}{} = {} / {}", ' ', indent * ast::PrettyIndent, this->_result->ToString(0),
                                  this->_left->ToString(0), this->_right->ToString(0));
          }

     private:
          SSAPointer _result;
          const SingleAssignRegisterNode* _left;
          const SingleAssignRegisterNode* _right;
     };
     class SSABinOrNode final : public NodeBase
     {
     public:
          explicit SSABinOrNode(SSAPointer result, const SingleAssignRegisterNode* left,
                                const SingleAssignRegisterNode* right, Location source)
              : NodeBase(NodeKind::Or, source), _result(std::move(result)), _left(left), _right(right)
          {
               runtime_assert(this->_result != nullptr, "Invalid SSA result");
               runtime_assert(this->_left != nullptr, "Invalid SSA left operand");
               runtime_assert(this->_right != nullptr, "Invalid SSA right operand");

               if (this->_left != nullptr) this->_left->Use();
               if (this->_right != nullptr) this->_right->Use();
          }

          [[nodiscard]] const SingleAssignRegisterNode& Result() const noexcept
          {
               return *this->_result;
          }
          [[nodiscard]] const SingleAssignRegisterNode& Left() const noexcept
          {
               return *this->_left;
          }
          [[nodiscard]] const SingleAssignRegisterNode& Right() const noexcept
          {
               return *this->_right;
          }

          [[nodiscard]] std::string ToString(std::size_t indent) const override
          {
               return std::format("{: <{}}{} = {} | {}", ' ', indent * ast::PrettyIndent, this->_result->ToString(0),
                                  this->_left->ToString(0), this->_right->ToString(0));
          }

     private:
          SSAPointer _result;
          const SingleAssignRegisterNode* _left;
          const SingleAssignRegisterNode* _right;
     };
     class SSABinAndNode final : public NodeBase
     {
     public:
          explicit SSABinAndNode(SSAPointer result, const SingleAssignRegisterNode* left,
                                 const SingleAssignRegisterNode* right, Location source)
              : NodeBase(NodeKind::And, source), _result(std::move(result)), _left(left), _right(right)
          {
               runtime_assert(this->_result != nullptr, "Invalid SSA result");
               runtime_assert(this->_left != nullptr, "Invalid SSA left operand");
               runtime_assert(this->_right != nullptr, "Invalid SSA right operand");

               if (this->_left != nullptr) this->_left->Use();
               if (this->_right != nullptr) this->_right->Use();
          }

          [[nodiscard]] const SingleAssignRegisterNode& Result() const noexcept
          {
               return *this->_result;
          }
          [[nodiscard]] const SingleAssignRegisterNode& Left() const noexcept
          {
               return *this->_left;
          }
          [[nodiscard]] const SingleAssignRegisterNode& Right() const noexcept
          {
               return *this->_right;
          }

          [[nodiscard]] std::string ToString(std::size_t indent) const override
          {
               return std::format("{: <{}}{} = {} & {}", ' ', indent * ast::PrettyIndent, this->_result->ToString(0),
                                  this->_left->ToString(0), this->_right->ToString(0));
          }

     private:
          SSAPointer _result;
          const SingleAssignRegisterNode* _left;
          const SingleAssignRegisterNode* _right;
     };
     class SSABinXorNode final : public NodeBase
     {
     public:
          explicit SSABinXorNode(SSAPointer result, const SingleAssignRegisterNode* left,
                                 const SingleAssignRegisterNode* right, Location source)
              : NodeBase(NodeKind::Xor, source), _result(std::move(result)), _left(left), _right(right)
          {
               runtime_assert(this->_result != nullptr, "Invalid SSA result");
               runtime_assert(this->_left != nullptr, "Invalid SSA left operand");
               runtime_assert(this->_right != nullptr, "Invalid SSA right operand");

               if (this->_left != nullptr) this->_left->Use();
               if (this->_right != nullptr) this->_right->Use();
          }

          [[nodiscard]] const SingleAssignRegisterNode& Result() const noexcept
          {
               return *this->_result;
          }
          [[nodiscard]] const SingleAssignRegisterNode& Left() const noexcept
          {
               return *this->_left;
          }
          [[nodiscard]] const SingleAssignRegisterNode& Right() const noexcept
          {
               return *this->_right;
          }

          [[nodiscard]] std::string ToString(std::size_t indent) const override
          {
               return std::format("{: <{}}{} = {} ^ {}", ' ', indent * ast::PrettyIndent, this->_result->ToString(0),
                                  this->_left->ToString(0), this->_right->ToString(0));
          }

     private:
          SSAPointer _result;
          const SingleAssignRegisterNode* _left;
          const SingleAssignRegisterNode* _right;
     };
     class SSABitwiseNotNode final : public NodeBase
     {
     public:
          explicit SSABitwiseNotNode(SSAPointer result, const SingleAssignRegisterNode* operand, Location source)
              : NodeBase(NodeKind::BitwiseNot, source), _result(std::move(result)), _operand(operand)
          {
               runtime_assert(this->_result != nullptr, "Invalid SSA result");
               runtime_assert(this->_operand != nullptr, "Invalid SSA operand");

               if (this->_operand != nullptr) this->_operand->Use();
          }

          [[nodiscard]] const SingleAssignRegisterNode& Result() const noexcept
          {
               return *this->_result;
          }
          [[nodiscard]] const SingleAssignRegisterNode& Operand() const noexcept
          {
               return *this->_operand;
          }

          [[nodiscard]] std::string ToString(std::size_t indent) const override
          {
               return std::format("{: <{}}{} = ~{}", ' ', indent * ast::PrettyIndent, this->_result->ToString(0),
                                  this->_operand->ToString(0));
          }

     private:
          SSAPointer _result;
          const SingleAssignRegisterNode* _operand;
     };
     class SSAArithmeticNegationNode final : public NodeBase
     {
     public:
          explicit SSAArithmeticNegationNode(SSAPointer result, const SingleAssignRegisterNode* operand,
                                             Location source)
              : NodeBase(NodeKind::ArithmeticNegation, source), _result(std::move(result)), _operand(operand)
          {
               runtime_assert(this->_result != nullptr, "Invalid SSA result");
               runtime_assert(this->_operand != nullptr, "Invalid SSA operand");

               if (this->_operand != nullptr) this->_operand->Use();
          }

          [[nodiscard]] const SingleAssignRegisterNode& Result() const noexcept
          {
               return *this->_result;
          }
          [[nodiscard]] const SingleAssignRegisterNode& Operand() const noexcept
          {
               return *this->_operand;
          }

          [[nodiscard]] std::string ToString(std::size_t indent) const override
          {
               return std::format("{: <{}}{} = -{}", ' ', indent * ast::PrettyIndent, this->_result->ToString(0),
                                  this->_operand->ToString(0));
          }

     private:
          SSAPointer _result;
          const SingleAssignRegisterNode* _operand;
     };

     class SSAModNode final : public NodeBase
     {
     public:
          explicit SSAModNode(SSAPointer result, const SingleAssignRegisterNode* left,
                              const SingleAssignRegisterNode* right, Location source)
              : NodeBase(NodeKind::Modulo, source), _result(std::move(result)), _left(left), _right(right)
          {
               runtime_assert(this->_result != nullptr, "Invalid SSA result");
               runtime_assert(this->_left != nullptr, "Invalid SSA left operand");
               runtime_assert(this->_right != nullptr, "Invalid SSA right operand");

               if (this->_left != nullptr) this->_left->Use();
               if (this->_right != nullptr) this->_right->Use();
          }

          [[nodiscard]] const SingleAssignRegisterNode& Result() const noexcept
          {
               return *this->_result;
          }
          [[nodiscard]] const SingleAssignRegisterNode& Left() const noexcept
          {
               return *this->_left;
          }
          [[nodiscard]] const SingleAssignRegisterNode& Right() const noexcept
          {
               return *this->_right;
          }

          [[nodiscard]] std::string ToString(std::size_t indent) const override
          {
               return std::format("{: <{}}{} = {} % {}", ' ', indent * ast::PrettyIndent, this->_result->ToString(0),
                                  this->_left->ToString(0), this->_right->ToString(0));
          }

     private:
          SSAPointer _result;
          const SingleAssignRegisterNode* _left;
          const SingleAssignRegisterNode* _right;
     };

     class SSAImmNode final : public NodeBase
     {
     public:
          explicit SSAImmNode(SSAPointer result, std::uint64_t value, Location source, bool isBoolean = false)
              : NodeBase(NodeKind::Integer, source), _result(std::move(result)), _value(value), _isBoolean(isBoolean)
          {
               runtime_assert(this->_result != nullptr, "Invalid SSA result");
          }

          [[nodiscard]] const SingleAssignRegisterNode& Result(void) const noexcept
          {
               return *this->_result;
          }
          [[nodiscard]] std::uint64_t Value(void) const noexcept
          {
               return this->_value;
          }

          [[nodiscard]] std::string ToString(std::size_t indent) const override
          {
               return std::format("{: <{}}{} = {}", ' ', indent * ast::PrettyIndent, this->_result->ToString(0),
                                  this->_isBoolean ? (this->_value == 0 ? "false" : "true")
                                                   : std::to_string(this->_value));
          }
          [[nodiscard]] bool IsBoolean(void) const noexcept
          {
               return _isBoolean;
          }

     private:
          SSAPointer _result;
          std::uint64_t _value;
          bool _isBoolean;
     };

     enum struct ConversionType : std::uint8_t
     {
          BooleanToInteger,         // complex
          Reinterpret,              // same width, different sign
          ZeroExtension,            // widening (unsigned)
          SignExtension,            // widening (signed)
          SignExtendAndReinterpret, // widening (unsigned <- signed)
          ZeroExtendAndReinterpret, // widening (signed <- unsigned)
          Truncate,                 // narrowing (signed/unsigned)
     };

     class SSAConvertNode final : public NodeBase
     {
     public:
          explicit SSAConvertNode(SSAPointer result, const SingleAssignRegisterNode* src,
                                  const ConversionType conversionType, Location source)
              : NodeBase(NodeKind::Convert, source), _result(std::move(result)), _src(src),
                _conversionType(conversionType)
          {
               runtime_assert(this->_result != nullptr, "Invalid SSA result");
               runtime_assert(this->_src != nullptr, "Invalid SSA source operand");

               if (this->_src != nullptr) this->_src->Use();
          }

          [[nodiscard]] const SingleAssignRegisterNode& Result() const noexcept
          {
               return *this->_result;
          }
          [[nodiscard]] const SingleAssignRegisterNode& Src(void) const noexcept
          {
               return *this->_src;
          }

          [[nodiscard]] std::string ToString(std::size_t indent) const override
          {
               std::string_view nodeName = "__unknown_conversion";
               switch (this->_conversionType)
               {
               case ecpps::ir::ConversionType::BooleanToInteger: nodeName = "__bool_to_integer"; break;
               case ecpps::ir::ConversionType::Reinterpret: nodeName = "__reinterpret"; break;
               case ecpps::ir::ConversionType::SignExtendAndReinterpret:
                    nodeName = "__sign_extend_and_reinterpret";
                    break;
               case ecpps::ir::ConversionType::ZeroExtendAndReinterpret:
                    nodeName = "__zero_extend_and_reinterpret";
                    break;
               case ecpps::ir::ConversionType::SignExtension: nodeName = "__sign_extend"; break;
               case ecpps::ir::ConversionType::ZeroExtension: nodeName = "__zero_extend"; break;
               case ecpps::ir::ConversionType::Truncate: nodeName = "__truncate"; break;
               }
               return std::format("{: <{}}{} = {}<{}>({}) ", ' ', indent * ast::PrettyIndent,
                                  this->_result->ToString(0), nodeName, this->_result->Width(),
                                  this->_src->ToString(0));
          }
          [[nodiscard]] ConversionType Type(void) const noexcept
          {
               return this->_conversionType;
          }

     private:
          SSAPointer _result;
          const SingleAssignRegisterNode* _src;
          ConversionType _conversionType;
     };

     class SSAPointerConvertNode final : public NodeBase
     {
     public:
          explicit SSAPointerConvertNode(SSAPointer result, const SingleAssignRegisterNode* src,
                                         ecpps::typeSystem::NonowningTypePointer targetType, Location source)
              : NodeBase(NodeKind::PointerConversion, source), _result(std::move(result)), _src(src),
                _targetType(targetType)
          {
               runtime_assert(this->_result != nullptr, "Invalid SSA result");
               runtime_assert(this->_src != nullptr, "Invalid SSA source operand");

               if (this->_src != nullptr) this->_src->Use();
          }

          [[nodiscard]] const SingleAssignRegisterNode& Result() const noexcept
          {
               return *this->_result;
          }
          [[nodiscard]] const SingleAssignRegisterNode& Src(void) const noexcept
          {
               return *this->_src;
          }
          [[nodiscard]] ecpps::typeSystem::NonowningTypePointer TargetType() const noexcept
          {
               return this->_targetType;
          }

          [[nodiscard]] std::string ToString(std::size_t indent) const override
          {
               return std::format("{: <{}}{} = __pointer_cast<{}>({}) ", ' ', indent * ast::PrettyIndent,
                                  this->_result->ToString(0), this->_targetType->RawName(), this->_src->ToString(0));
          }

     private:
          SSAPointer _result;
          const SingleAssignRegisterNode* _src;
          ecpps::typeSystem::NonowningTypePointer _targetType;
     };

     class SSAPointerConvertFromDecayNode final : public NodeBase
     {
     public:
          explicit SSAPointerConvertFromDecayNode(SSAPointer result, NodePointer decayNode,
                                                  ecpps::typeSystem::NonowningTypePointer targetType, Location source)
              : NodeBase(NodeKind::PointerConversion, source), _result(std::move(result)),
                _decayNode(std::move(decayNode)), _targetType(targetType)
          {
               runtime_assert(this->_result != nullptr, "Invalid SSA result");
               runtime_assert(this->_decayNode != nullptr, "Invalid decay node");
          }

          [[nodiscard]] const SingleAssignRegisterNode& Result() const noexcept
          {
               return *this->_result;
          }
          [[nodiscard]] const NodeBase& DecayNode() const noexcept
          {
               return *this->_decayNode;
          }
          [[nodiscard]] ecpps::typeSystem::NonowningTypePointer TargetType() const noexcept
          {
               return this->_targetType;
          }

          [[nodiscard]] std::string ToString(std::size_t indent) const override
          {
               return std::format("{: <{}}{} = __pointer_cast<{}>({}) ", ' ', indent * ast::PrettyIndent,
                                  this->_result->ToString(0), this->_targetType->RawName(),
                                  this->_decayNode->ToString(0));
          }

     private:
          SSAPointer _result;
          NodePointer _decayNode;
          ecpps::typeSystem::NonowningTypePointer _targetType;
     };

     class SSAStoreNode final : public NodeBase
     {
     public:
          explicit SSAStoreNode(const SingleAssignRegisterNode* target, const SingleAssignRegisterNode* src,
                                MemoryAccess access, Location source)
              : NodeBase(NodeKind::Store, source), _target(target), _src(src), _access(access)
          {
               runtime_assert(this->_target != nullptr, "Invalid SSA target");
               runtime_assert(this->_src != nullptr, "Invalid SSA source");

               if (this->_target != nullptr) this->_target->Use();
               if (this->_src != nullptr) this->_src->Use();
               this->_access.Verify();
          }

          [[nodiscard]] const MemoryAccess& Access(void) const noexcept
          {
               return this->_access;
          }

          [[nodiscard]] const SingleAssignRegisterNode& Target() const noexcept
          {
               return *this->_target;
          }
          [[nodiscard]] const SingleAssignRegisterNode& Src(void) const noexcept
          {
               return *this->_src;
          }

          [[nodiscard]] std::string ToString(std::size_t indent) const override
          {
               return std::format("{: <{}}store {} {} = {}", ' ', indent * ast::PrettyIndent, this->_access.ToString(),
                                  this->_target->ToString(0), this->_src->ToString(0));
          }

     private:
          const SingleAssignRegisterNode* _target;
          const SingleAssignRegisterNode* _src;
          MemoryAccess _access;
     };
     class SSAIndirectStoreNode final : public NodeBase
     {
     public:
          explicit SSAIndirectStoreNode(const SingleAssignRegisterNode* target, const SingleAssignRegisterNode* src,
                                        MemoryAccess access, Location source)
              : NodeBase(NodeKind::Store, source), _target(target), _src(src), _access(access)
          {
               runtime_assert(this->_target != nullptr, "Invalid SSA target");
               runtime_assert(this->_src != nullptr, "Invalid SSA source");

               if (this->_target != nullptr) this->_target->Use();
               if (this->_src != nullptr) this->_src->Use();
               this->_access.Verify();
          }
          [[nodiscard]] const MemoryAccess& Access() const noexcept
          {
               return this->_access;
          }

          [[nodiscard]] const SingleAssignRegisterNode& Target() const noexcept
          {
               return *this->_target;
          }
          [[nodiscard]] const SingleAssignRegisterNode& Src(void) const noexcept
          {
               return *this->_src;
          }

          [[nodiscard]] std::string ToString(std::size_t indent) const override
          {
               return std::format("{: <{}}store {} *{} = {}", ' ', indent * ast::PrettyIndent, this->_access.ToString(),
                                  this->_target->ToString(0), this->_src->ToString(0));
          }

     private:
          const SingleAssignRegisterNode* _target;
          const SingleAssignRegisterNode* _src;
          MemoryAccess _access;
     };
     class SSAStoreIntegerNode final : public NodeBase
     {
     public:
          explicit SSAStoreIntegerNode(const SingleAssignRegisterNode* target, std::size_t src, MemoryAccess access,
                                       Location source, bool isBoolean = false)
              : NodeBase(NodeKind::Store, source), _target(target), _src(src), _access(access), _isBoolean(isBoolean)
          {
               runtime_assert(this->_target != nullptr, "Invalid SSA target");

               if (this->_target != nullptr) this->_target->Use();
               this->_access.Verify();
          }

          [[nodiscard]] const MemoryAccess& Access(void) const noexcept
          {
               return this->_access;
          }

          [[nodiscard]] const SingleAssignRegisterNode& Target(void) const noexcept
          {
               return *this->_target;
          }
          [[nodiscard]] std::size_t Src(void) const noexcept
          {
               return this->_src;
          }
          [[nodiscard]] bool IsBoolean(void) const noexcept
          {
               return this->_isBoolean;
          }

          [[nodiscard]] std::string ToString(std::size_t indent) const override
          {
               return std::format("{: <{}}store {} = {}", ' ', indent * ast::PrettyIndent, this->_target->ToString(0),
                                  this->_isBoolean ? (this->_src == 0 ? "false" : "true") : std::to_string(this->_src));
          }

     private:
          const SingleAssignRegisterNode* _target;
          std::size_t _src;
          MemoryAccess _access;
          bool _isBoolean;
     };

     class SSAArrayStoreNode final : public NodeBase
     {
     public:
          explicit SSAArrayStoreNode(const SingleAssignRegisterNode* target, NodePointer arrayNode, Location source)
              : NodeBase(NodeKind::Store, source), _target(target), _arrayNode(std::move(arrayNode))
          {
               runtime_assert(this->_target != nullptr, "Invalid SSA target");
               runtime_assert(this->_arrayNode != nullptr, "Invalid array node");

               if (this->_target != nullptr) this->_target->Use();
          }

          [[nodiscard]] const SingleAssignRegisterNode& Target() const noexcept
          {
               return *this->_target;
          }
          [[nodiscard]] const NodeBase& ArrayNode() const noexcept
          {
               return *this->_arrayNode;
          }

          [[nodiscard]] std::string ToString(std::size_t indent) const override
          {
               return std::format("{: <{}}store {} = {}", ' ', indent * ast::PrettyIndent, this->_target->ToString(0),
                                  this->_arrayNode->ToString(0));
          }

     private:
          const SingleAssignRegisterNode* _target;
          NodePointer _arrayNode;
     };

     class SSAAddressOfNode final : public NodeBase
     {
     public:
          explicit SSAAddressOfNode(SSAPointer result, const SingleAssignRegisterNode* operand, Location source)
              : NodeBase(NodeKind::AddressOf, source), _result(std::move(result)), _operand(operand)
          {
               runtime_assert(this->_result != nullptr, "Invalid SSA result");
               runtime_assert(this->_operand != nullptr, "Invalid SSA operand");

               if (this->_operand != nullptr) this->_operand->Use();
          }

          [[nodiscard]] const SingleAssignRegisterNode& Result() const noexcept
          {
               return *this->_result;
          }
          [[nodiscard]] const SingleAssignRegisterNode& Operand() const noexcept
          {
               return *this->_operand;
          }

          [[nodiscard]] std::string ToString(std::size_t indent) const override
          {
               return std::format("{: <{}}{} = __address_of({})", ' ', indent * ast::PrettyIndent,
                                  this->_result->ToString(0), this->_operand->ToString(0));
          }

     private:
          SSAPointer _result;
          const SingleAssignRegisterNode* _operand;
     };

     class NamespaceVariableAddressNode final : public NodeBase
     {
     public:
          explicit NamespaceVariableAddressNode(SSAPointer result, NamespaceVariable* variable, Location source)
              : NodeBase(NodeKind::NamespaceVariableAddress, source), _result(std::move(result)), _variable(variable)
          {
               runtime_assert(this->_result != nullptr && this->_variable != nullptr,
                              "Invalid namespace variable address");
          }

          [[nodiscard]] const SingleAssignRegisterNode& Result(void) const noexcept
          {
               return *this->_result;
          }
          [[nodiscard]] const NamespaceVariable& Variable(void) const noexcept
          {
               return *this->_variable;
          }

          [[nodiscard]] std::string ToString(const std::size_t indent) const override
          {
               return std::format("{: <{}}{} = __namespace_address({}, {})", ' ', indent * ast::PrettyIndent,
                                  this->_result->ToString(0), this->_variable->id.translationUnit.value,
                                  this->_variable->id.value);
          }

     private:
          SSAPointer _result;
          NamespaceVariable* _variable;
     };

     class SSAFunctionAddressNode final : public NodeBase
     {
     public:
          explicit SSAFunctionAddressNode(SSAPointer result, std::shared_ptr<FunctionScope> function, Location source)
              : NodeBase(NodeKind::FunctionAddress, source), _result(std::move(result)), _function(std::move(function))
          {
               runtime_assert(this->_result != nullptr && this->_function != nullptr, "Invalid function address");
          }

          [[nodiscard]] const SingleAssignRegisterNode& Result(void) const noexcept
          {
               return *this->_result;
          }
          [[nodiscard]] const std::shared_ptr<FunctionScope>& Function(void) const noexcept
          {
               return this->_function;
          }

          [[nodiscard]] std::string ToString(std::size_t indent) const override
          {
               return std::format("{: <{}}{} = __function_address({})", ' ', indent * ast::PrettyIndent,
                                  this->_result->ToString(0), this->_function->Name().value_or("__unknown"));
          }

     private:
          SSAPointer _result;
          std::shared_ptr<FunctionScope> _function;
     };

     class SSADerefNode final : public NodeBase
     {
     public:
          explicit SSADerefNode(SSAPointer result, const SingleAssignRegisterNode* ptr, MemoryAccess access,
                                Location source)
              : NodeBase(NodeKind::Dereference, source), _result(std::move(result)), _ptr(ptr), _access(access)
          {
               runtime_assert(this->_result != nullptr, "Invalid SSA result");
               runtime_assert(this->_ptr != nullptr, "Invalid SSA pointer operand");

               if (this->_ptr != nullptr) this->_ptr->Use();
               this->_access.Verify();
          }

          [[nodiscard]] const MemoryAccess& Access() const noexcept
          {
               return this->_access;
          }
          [[nodiscard]] const SingleAssignRegisterNode& Result() const noexcept
          {
               return *this->_result;
          }
          [[nodiscard]] const SingleAssignRegisterNode& Ptr() const noexcept
          {
               return *this->_ptr;
          }

          [[nodiscard]] std::string ToString(std::size_t indent) const override
          {
               return std::format("{: <{}}{} = {} __deref({})", ' ', indent * ast::PrettyIndent,
                                  this->_result->ToString(0), this->_access.ToString(), this->_ptr->ToString(0));
          }

     private:
          SSAPointer _result;
          const SingleAssignRegisterNode* _ptr;
          MemoryAccess _access;
     };

     class SSACallNode final : public NodeBase
     {
     public:
          explicit SSACallNode(std::optional<SSAPointer> result, const FunctionScope* function,
                               std::vector<const SingleAssignRegisterNode*> arguments, Location source,
                               ABICleanupKind abiCleanupKind = ABICleanupKind::None,
                               const SingleAssignRegisterNode* functionPointer = nullptr,
                               std::shared_ptr<FunctionScope> functionOwner = nullptr)
              : NodeBase(NodeKind::Call, source), _result(std::move(result)), _function(function),
                _arguments(std::move(arguments)), _abiCleanupKind(abiCleanupKind), _functionPointer(functionPointer),
                _functionOwner(std::move(functionOwner))
          {
               runtime_assert(this->_function != nullptr, "Invalid function scope");
               runtime_assert((this->_functionPointer != nullptr) == this->_indirect, "Invalid indirect call target");

               for (const auto& argument : this->_arguments) argument->Use();
               if (this->_functionPointer != nullptr) this->_functionPointer->Use();
          }

          [[nodiscard]] bool HasResult() const noexcept
          {
               return this->_result.has_value();
          }
          [[nodiscard]] const SingleAssignRegisterNode& Result() const noexcept
          {
               return *this->_result.value();
          }
          [[nodiscard]] std::optional<SSAPointer> TakeResult(void) noexcept
          {
               return std::move(this->_result);
          }
          void DiscardResult(void) noexcept
          {
               this->_result.reset();
          }
          [[nodiscard]] const FunctionScope& Function() const noexcept
          {
               return *this->_function;
          }
          [[nodiscard]] const std::vector<const SingleAssignRegisterNode*>& Arguments() const noexcept
          {
               return this->_arguments;
          }
          [[nodiscard]] ABICleanupKind AbiCleanupKind(void) const noexcept
          {
               return this->_abiCleanupKind;
          }
          [[nodiscard]] bool IsIndirect(void) const noexcept
          {
               return this->_indirect;
          }
          [[nodiscard]] const SingleAssignRegisterNode& FunctionPointer(void) const noexcept
          {
               if (this->_functionPointer == nullptr)
               {
                    runtime_assert(this->_functionPointer != nullptr, "Call has no indirect target");
                    std::terminate();
               }
               return *this->_functionPointer;
          }
          [[nodiscard]] const std::shared_ptr<FunctionScope>& FunctionOwner(void) const noexcept
          {
               return this->_functionOwner;
          }

          [[nodiscard]] std::string ToString(std::size_t indent) const override
          {
               std::string args;
               bool first = true;
               for (const auto* arg : this->_arguments)
               {
                    if (!first) args += ", ";
                    first = false;
                    args += arg->ToString(0);
               }
               const std::string call = std::format("{}({})", this->_function->Name().value_or("__unknown"), args);
               if (this->_result.has_value())
                    return std::format("{: <{}}{} = {}", ' ', indent * ast::PrettyIndent,
                                       this->_result.value()->ToString(0), call);
               return std::format("{: <{}}{}", ' ', indent * ast::PrettyIndent, call);
          }

     private:
          std::optional<SSAPointer> _result;
          const FunctionScope* _function;
          std::vector<const SingleAssignRegisterNode*> _arguments;
          ABICleanupKind _abiCleanupKind{ABICleanupKind::None};
          const SingleAssignRegisterNode* _functionPointer{};
          bool _indirect = _functionPointer != nullptr;
          std::shared_ptr<FunctionScope> _functionOwner{};
     };

     class SSAReturnNode final : public NodeBase
     {
     public:
          explicit SSAReturnNode(const SingleAssignRegisterNode* operand, Location source)
              : NodeBase(NodeKind::Return, source), _operand(operand)
          {
               if (this->_operand != nullptr) this->_operand->Use();
          }

          [[nodiscard]] bool HasOperand() const noexcept
          {
               return this->_operand != nullptr;
          }
          [[nodiscard]] const SingleAssignRegisterNode* Operand() const noexcept
          {
               return this->_operand;
          }

          [[nodiscard]] std::string ToString(std::size_t indent) const override
          {
               if (this->_operand == nullptr) return std::format("{: <{}}return", ' ', indent * ast::PrettyIndent);
               return std::format("{: <{}}return {}", ' ', indent * ast::PrettyIndent, this->_operand->ToString(0));
          }

     private:
          const SingleAssignRegisterNode* _operand;
     };

     class SSAUnreachableNode final : public NodeBase
     {
     public:
          explicit SSAUnreachableNode(Location source) : NodeBase(NodeKind::Unreachable, source)
          {
          }

          [[nodiscard]] std::string ToString(std::size_t indent) const override
          {
               return std::format("{: <{}}__unreachable", ' ', indent * ast::PrettyIndent);
          }
     };

     class TemporaryIntegerArrayDecayNode final : public NodeBase
     {
     public:
          explicit TemporaryIntegerArrayDecayNode(Expression operand, Location source)
              : NodeBase(NodeKind::IntegerArrayDecay, source), _operand(std::move(operand)),
                _referencedArray(dynamic_cast<IntegerArrayNode*>(this->_operand->Value().get()))
          {
               runtime_assert(this->_referencedArray != nullptr,
                              "array decay conversion was not supplied with an array");
          }

          [[nodiscard]] std::string ToString(std::size_t indent) const override
          {
               return std::string(indent * ast::PrettyIndent, ' ') +
                      std::format("__decay({})", this->_referencedArray->ToString(0));
          }

          [[nodiscard]] const std::vector<std::uint32_t>& Values() const noexcept
          {
               return this->_referencedArray->Values();
          }
          [[nodiscard]] const typeSystem::IntegralType* Type() const noexcept
          {
               return this->_referencedArray->Type();
          }
          [[nodiscard]] const Expression& GetOperand(void) const noexcept
          {
               return this->_operand;
          }
          [[nodiscard]] std::expected<ConstantEvaluatedResult, std::stack<diagnostics::DiagnosticsMessage>>
          TryConstantEvaluate(const EvaluationContext& evaluationContext) const override
          {
               if (ecpps::ir::GetTypeContext().optimisations.maxConstantEvaluationDepth <
                   evaluationContext.currentDepth)
                    return NodeBase::TryConstantEvaluate(evaluationContext);

               return ConstantEvaluatedResult{ConstantAggregateArray{
                                                   this->_referencedArray->Values() |
                                                        std::views::transform(
                                                             [](const std::uint32_t value)
                                                             {
                                                                  return ConstantEvaluatedVariant{
                                                                       static_cast<std::uint64_t>(value)};
                                                             }) |
                                                        ecpps::detail::ToVector,
                                              },
                                              this->Source()};
          }

     private:
          Expression _operand;
          IntegerArrayNode* _referencedArray;
     };

     class LoadArrayDecayNode final : public NodeBase
     {
     public:
          explicit LoadArrayDecayNode(Expression operand, Location source)
              : NodeBase(NodeKind::LoadArrayDecay, source), _operand(std::move(operand))
          {
               if (const auto* ref = dynamic_cast<const SSARegisterReferenceNode*>(this->_operand->Value().get()))
                    _allocReg = &ref->Reg();
               runtime_assert(this->_allocReg != nullptr, "load array decay supplied with a non-register operand");
          }

          [[nodiscard]] std::string ToString(std::size_t indent) const override
          {
               return std::string(indent * ast::PrettyIndent, ' ') +
                      std::format("__decay({})", this->_allocReg->ToString(0));
          }

          [[nodiscard]] const SingleAssignRegisterNode* GetAllocReg() const noexcept
          {
               return this->_allocReg;
          }
          [[nodiscard]] const Expression& GetOperand() const noexcept
          {
               return this->_operand;
          }

     private:
          Expression _operand;
          const SingleAssignRegisterNode* _allocReg{nullptr};
     };

     class CompareExchangeNode final : public NodeBase
     {
     public:
          explicit CompareExchangeNode(Expression address, Expression expected, Expression replacement, bool isWeak,
                                       MemoryOrdering ordering, Location source)
              : NodeBase(NodeKind::CompareExchange, source), _address(std::move(address)),
                _expected(std::move(expected)), _replacement(std::move(replacement)), _isWeak(isWeak),
                _ordering(ordering)
          {
          }

          [[nodiscard]] const Expression& Address() const noexcept
          {
               return _address;
          }
          [[nodiscard]] const Expression& Expected() const noexcept
          {
               return _expected;
          }
          [[nodiscard]] const Expression& Replacement() const noexcept
          {
               return _replacement;
          }
          [[nodiscard]] bool IsWeak() const noexcept
          {
               return _isWeak;
          }
          [[nodiscard]] MemoryOrdering OrderingMode() const noexcept
          {
               return _ordering;
          }

          [[nodiscard]] std::string ToString(const std::size_t indent) const override
          {
               return std::string(indent * ast::PrettyIndent, ' ') + "__cmpxchg(...)";
          }

     private:
          Expression _address;
          Expression _expected;
          Expression _replacement;
          bool _isWeak;
          MemoryOrdering _ordering;
     };

     class AllocationNode final : public NodeBase
     {
     public:
          explicit AllocationNode(std::unique_ptr<SingleAssignRegisterNode, IRDeleter> ssa, Location source)
              : NodeBase(NodeKind::Allocate, source), _ssa(std::move(ssa))
          {
               runtime_assert(this->_ssa != nullptr, "Invalid SSA node");
          }

          [[nodiscard]] std::string ToString(std::size_t indent) const override
          {
               return std::format("{} = alloc[width={}]", this->_ssa->ToString(indent), this->_ssa->Width());
          }
          [[nodiscard]] const SingleAssignRegisterNode& Node() const noexcept
          {
               return *this->_ssa;
          }

     private:
          std::unique_ptr<SingleAssignRegisterNode, IRDeleter> _ssa;
     };
     class ThisNode final : public NodeBase
     {
     public:
          explicit ThisNode(const FunctionScope* function, typeSystem::NonowningTypePointer thisType,
                            const SingleAssignRegisterNode* allocReg, Location source)
              : NodeBase(NodeKind::IncomingThis, source), _function(function), _thisType(thisType), _allocReg(allocReg)
          {
               runtime_assert(this->_function != nullptr, "Invalid function scope");
               runtime_assert(this->_thisType != nullptr && typeSystem::IsPointer(this->_thisType),
                              "`this` must be a pointer");
               runtime_assert(this->_allocReg != nullptr, "Invalid alloc register");
          }

          [[nodiscard]] const FunctionScope& Function(void) const noexcept
          {
               return *this->_function;
          }
          [[nodiscard]] typeSystem::NonowningTypePointer ThisType(void) const noexcept
          {
               return this->_thisType;
          }
          [[nodiscard]] const SingleAssignRegisterNode& AllocReg(void) const noexcept
          {
               return *this->_allocReg;
          }

          [[nodiscard]] std::string ToString(const std::size_t indent) const override
          {
               return std::string(indent * ast::PrettyIndent, ' ') +
                      std::format("store {}, __this", this->_allocReg->ToString(0));
          }

     private:
          const FunctionScope* _function;
          typeSystem::NonowningTypePointer _thisType;
          const SingleAssignRegisterNode* _allocReg;
     };
     class SSAStoreThisNode final : public NodeBase
     {
     public:
          explicit SSAStoreThisNode(const SingleAssignRegisterNode* pointer, Location source)
              : NodeBase(NodeKind::StoreThis, source), _pointer(pointer)
          {
               runtime_assert(this->_pointer != nullptr, "Invalid `this` pointer register");
               if (this->_pointer != nullptr) this->_pointer->Use();
          }

          [[nodiscard]] const SingleAssignRegisterNode& Pointer(void) const noexcept
          {
               return *this->_pointer;
          }

          [[nodiscard]] std::string ToString(const std::size_t indent) const override
          {
               return std::string(indent * ast::PrettyIndent, ' ') +
                      std::format("__store_this {}", this->_pointer->ToString(0));
          }

     private:
          const SingleAssignRegisterNode* _pointer;
     };
     class ParameterNode final : public NodeBase
     {
     public:
          explicit ParameterNode(const FunctionScope* functionScope, std::uint64_t index,
                                 const SingleAssignRegisterNode* result, Location source)
              : NodeBase(NodeKind::IncomingParameter, source), _functionScope(functionScope), _index(index),
                _result(result)
          {
          }

          [[nodiscard]] std::uint64_t Index(void) const noexcept
          {
               return this->_index;
          }
          [[nodiscard]] const FunctionScope* GetFunctionScope(void) const noexcept
          {
               return this->_functionScope;
          }

          [[nodiscard]] std::string ToString(const std::size_t indent) const override
          {
               return std::string(indent * ast::PrettyIndent, ' ') +
                      std::format("store {}, __param#{}", this->_result->ToString(0), this->_index);
          }
          [[nodiscard]] const SingleAssignRegisterNode* Result(void) const noexcept
          {
               return this->_result;
          }

     private:
          const FunctionScope* _functionScope;
          std::uint64_t _index;
          const SingleAssignRegisterNode* _result;
     };
} // namespace ecpps::ir
