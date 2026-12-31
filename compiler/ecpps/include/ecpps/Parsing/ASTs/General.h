#pragma once
#include <ecpps/Parsing/AST.h>
#include <string>
namespace ecpps::ast
{
     class IdentifierNode final : public Node
     {
     public:
          explicit IdentifierNode(InternedString value, Location where) : Node(where), _value(value)
          {
          }
          [[nodiscard]] InternedString Value(void) const noexcept
          {
               return this->_value;
          }
          [[nodiscard]] std::string ToString(const std::size_t indent) const override
          {
               return std::string(indent * PrettyIndent, ' ') + std::string(this->_value.View());
          }

     private:
          InternedString _value;
     };
     class SimpleTemplateIdNode final : public Node
     {
     public:
          explicit SimpleTemplateIdNode(InternedString value, std::vector<NodePointer> arguments, Location where)
              : Node(where), _value(value), _arguments(std::move(arguments))
          {
          }
          [[nodiscard]] InternedString Value(void) const noexcept
          {
               return this->_value;
          }
          [[nodiscard]] const std::vector<NodePointer>& Arguments(void) const noexcept
          {
               return this->_arguments;
          }
          bool isConst{};
          bool isVolatile{};
          [[nodiscard]] std::string ToString(const std::size_t indent) const override
          {
               std::string args = "<";
               for (const auto& arg : this->_arguments) args += arg->ToString(0) + ", ";
               if (args.size() > 1)
               {
                    args.pop_back();
                    args.pop_back();
               }
               return std::string(indent * PrettyIndent, ' ') + std::string(this->_value.View()) + args + '>';
          }

     private:
          InternedString _value;
          std::vector<NodePointer> _arguments;
     };

     class OperatorFunctionId final : public Node
     {
     public:
          explicit OperatorFunctionId(Operator op, Location where) : Node(where), _operator(op)
          {
          }

          [[nodiscard]] Operator GetOperator(void) const noexcept
          {
               return this->_operator;
          }
          [[nodiscard]] std::string ToString(const std::size_t indent) const override
          {
               return std::string(indent * PrettyIndent, ' ') + "operator" + ecpps::ast::ToString(this->_operator);
          }

     private:
          Operator _operator;
     };

     class ConversionFunctionId final : public Node
     {
     public:
          explicit ConversionFunctionId(NodePointer conversionType, Location where)
              : Node(where), _conversionType(std::move(conversionType))
          {
          }

          [[nodiscard]] const NodePointer& ConversionType(void) const noexcept
          {
               return this->_conversionType;
          }
          [[nodiscard]] std::string ToString(const std::size_t indent) const override
          {
               return std::string(indent * PrettyIndent, ' ') + "operator " +
                      (this->_conversionType == nullptr ? "__unknown" : this->_conversionType->ToString(0));
          }

     private:
          NodePointer _conversionType;
     };

     class QualifiedIdNode final : public Node
     {
     public:
          explicit QualifiedIdNode(std::vector<NodePointer> path, Location where) : Node(where), _path(std::move(path))
          {
          }
          [[nodiscard]] std::string ToString(const std::size_t indent) const override
          {
               std::string built{};
               for (const auto& element : this->_path) built += element->ToString(0) + "::";
               if (!built.empty())
               {
                    built.pop_back();
                    built.pop_back();
               }
               return std::string(indent * PrettyIndent, ' ') + built;
          }

          [[nodiscard]] const std::vector<NodePointer>& Path(void) const noexcept
          {
               return this->_path;
          }
          [[nodiscard]] std::vector<NodePointer> TakePath(void) &&
          {
               return std::move(this->_path);
          }

     private:
          std::vector<NodePointer> _path;
     };
} // namespace ecpps::ast
