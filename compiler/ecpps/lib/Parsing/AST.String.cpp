#include <Machine/ABI.h>
#include <Parsing/AST.h>
#include <Parsing/StringPool.h>
#include <format>
#include <ranges>
#include <string>

namespace ecpps::ast
{
     std::string ToString(const Operator op) noexcept
     {
          switch (op)
          {
          case Operator::Function: return "()";
          case Operator::Subscript: return "[]";
          case Operator::Ellipsis: return "...";
          case Operator::QuestionMark: return "?";
          case Operator::FullStop: return ".";
          case Operator::PointerToMemberObject: return ".*";
          case Operator::Arrow: return "->";
          case Operator::PointerToMember: return "->*";
          case Operator::Tilde: return "~";
          case Operator::Exclamation: return "!";
          case Operator::Plus: return "+";
          case Operator::Minus: return "-";
          case Operator::Asterisk: return "*";
          case Operator::Solidus: return "/";
          case Operator::Percent: return "%";
          case Operator::CircumflexAccent: return "^";
          case Operator::Ampersand: return "&";
          case Operator::VerticalLine: return "|";
          case Operator::Assignment: return "=";
          case Operator::PlusAssign: return "+=";
          case Operator::MinusAssign: return "-=";
          case Operator::MultiplyAssign: return "*=";
          case Operator::DivideAssign: return "/=";
          case Operator::ModuloAssign: return "%=";
          case Operator::XorAssign: return "^=";
          case Operator::AndAssign: return "&=";
          case Operator::OrAssign: return "|=";
          case Operator::EqualsSign: return "==";
          case Operator::NotEqual: return "!=";
          case Operator::Less: return "<";
          case Operator::Greater: return ">";
          case Operator::LessEqual: return "<=";
          case Operator::GreaterEqual: return ">=";
          case Operator::Spaceship: return "<=>";
          case Operator::LogicalAnd: return "&&";
          case Operator::LogicalOr: return "||";
          case Operator::LeftShift: return "<<";
          case Operator::RightShift: return ">>";
          case Operator::LeftShiftAssign: return "<<=";
          case Operator::RightShiftAssign: return ">>=";
          case Operator::Increment: return "++";
          case Operator::Decrement: return "--";
          case Operator::Comma: return ",";
          case Operator::New: return "new";
          case Operator::Delete: return "delete";
          default: return "";
          }
     }

     std::string AttributeNode::ToString([[maybe_unused]] std::size_t indent) const
     {
          std::string built = "[[" + std::string(this->_name.View());
          if (this->_arguments.Size() != 0)
          {
               built += '(';

               for (const auto& arg : this->_arguments)
                    built += (std::holds_alternative<InternedString>(arg.value)
                                   ? std::string(std::get<InternedString>(arg.value).View())
                                   : "") +
                             ", ";

               built.pop_back();
               built.pop_back();
               built += ')';
          }
          return built + "]]";
     }

     std::string FunctionParameterList::ToString(void) const
     {
          using std::string_literals::operator""s;
          std::string built{};
          for (const auto& param : this->parameters)
          {
               for (const auto& attr : param.attributes)
                    built += attr == nullptr ? "[[__unknown]] " : "[["s + attr->ToString(0) + "]] ";
               if (param.explicitThis == ExplicitThisSpecifier::Yes) built += "this ";
               if (param.type != nullptr) built += param.type->ToString(0) + (param.isParameterPack ? "... " : " ");
               if (param.name != nullptr) built += param.name->ToString(0);
               if (param.defaultInitialiser != nullptr) built += " = "s + param.defaultInitialiser->ToString(0);
               built += ", ";
          }

          if (!built.empty()) // trailing comma
          {
               built.pop_back();
               built.pop_back();
          }
          return built;
     }

     std::string FunctionSignature::ToString(void) const
     {
          using std::string_literals::operator""s;
          std::string built{};
          for (const auto& attr : this->attributes)
               built += (attr == nullptr ? "[[__unknown]]" : attr->ToString(0)) + " ";

          if (this->isFriend) built += "friend ";
          if (this->isInline) built += "inline ";
          if (this->storageClassSpecifier & StorageClassSpecifier::Static) built += "static ";
          const auto m = this->externOptional.has_value();
          if (this->isExtern)
               built += "extern " + (m ? ("\""s + std::string(this->externOptional->View()) + "\" ") : "");
          switch (this->constexprSpecifier)
          {
          case ConstantExpressionSpecifier::Constexpr: built += "constexpr "; break;
          case ConstantExpressionSpecifier::Consteval: built += "consteval "; break;
          case ConstantExpressionSpecifier::Constinit: built += "constinit "; break;
          case ConstantExpressionSpecifier::None:
          default: break;
          }

          built += this->type == nullptr ? "__unknown" : this->type->ToString(0) + " ";
          built += ::ToString(this->callingConvention) + " ";
          built += this->name == nullptr ? "__unknown" : this->name->ToString(0);
          built += '(';
          built += this->parameters.ToString();
          if (this->isVariadic) built += this->parameters.parameters.empty() ? "..." : ", ...";
          built += ')';

          return built;
     }

     std::string FunctionDeclarationNode::ToString(const std::size_t indent) const
     {
          const std::string built = std::string(indent * PrettyIndent, ' ') + this->_signature.ToString();
          return built + ";";
     }

     static std::string FormatCtorInitialisers(const std::vector<MemberInitialiser>& initialisers)
     {
          std::string result;
          for (const auto& initialiser : initialisers)
          {
               result += result.empty() ? " : " : ", ";
               result += initialiser.target->ToString(0);
               if (initialiser.isBraced)
               {
                    result += initialiser.arguments->ToString(0);
               }
               else
               {
                    result += '(';
                    const auto& arguments = initialiser.arguments->Initialisers();
                    for (const auto& argument : arguments)
                    {
                         result += argument == nullptr ? "__unknown, " : (argument->ToString(0) + ", ");
                    }
                    if (result.ends_with(", "))
                    {
                         result.pop_back();
                         result.pop_back();
                    }
                    result += ')';
               }
               if (initialiser.isPackExpansion) result += "...";
          }
          return result;
     }

     std::string FunctionDefinitionNode::ToString(const std::size_t indent) const
     {
          std::string built = std::string(indent * PrettyIndent, ' ') + this->_signature.ToString();
          if (this->_bodyKind == FunctionBodyKind::Defaulted) return built + " = default;";
          if (this->_bodyKind == FunctionBodyKind::Deleted) return built + " = delete;";
          built += FormatCtorInitialisers(this->_memberInitialisers);
          built += "\n" + std::string(indent * PrettyIndent, ' ') + "{";

          for (const auto& line : this->_body)
          {
               if (line == nullptr) continue;
               built += "\n" + line->ToString(indent + 1) + ";";
          }

          return built + "\n" + std::string(indent * PrettyIndent, ' ') + "}";
     }

     std::string TemplateNode::ToString(const std::size_t indent) const
     {
          std::string built = std::string(indent * PrettyIndent, ' ') + "template <";
          for (const auto& param : this->_head.parameters)
          {
               built += std::visit(
                             OverloadedVisitor{
                                  [](const FunctionParameter& param) -> std::string
                                  {
                                       using std::operator""s;
                                       std::string built{};
                                       for (const auto& attr : param.attributes)
                                            built +=
                                                 attr == nullptr ? "[[__unknown]] " : "[["s + attr->ToString(0) + "]] ";
                                       if (param.explicitThis == ExplicitThisSpecifier::Yes) built += "this ";
                                       if (param.type != nullptr)
                                            built += param.type->ToString(0) + (param.isParameterPack ? "... " : " ");
                                       if (param.name != nullptr) built += param.name->ToString(0);
                                       if (param.defaultInitialiser != nullptr)
                                            built += " = "s + param.defaultInitialiser->ToString(0);

                                       return built;
                                  },
                                  [](const TemplateTypeParameter& typeParam) -> std::string
                                  {
                                       return std::format("typename {}{}", typeParam.isVariadic ? "... " : "",
                                                          typeParam.name == nullptr ? "__unknown"
                                                                                    : typeParam.name->ToString(0));
                                  },
                             },
                             param) +
                        ", ";
          }
          if (built.ends_with(", "))
          {
               built.pop_back();
               built.pop_back();
          }
          built += '>';
          return built + "\n" +
                 (this->_declarationNode == nullptr ? "__unknown" : this->_declarationNode->ToString(indent));
     }

     std::string CallOperatorNode::ToString(const std::size_t indent) const
     {
          std::string arguments{};
          for (const auto& arg : this->_arguments)
               arguments += (arg == nullptr ? "__unknown" : arg->ToString(0)) + ", ";
          if (!arguments.empty()) // trailing comma
          {
               arguments.pop_back();
               arguments.pop_back();
          }

          return std::string(indent * PrettyIndent, ' ') + "(" +
                 (this->_function == nullptr ? "__unknown" : this->_function->ToString(0)) + ")(" + arguments + ")";
     }

     std::string SubscriptOperatorNode::ToString(const std::size_t indent) const
     {
          std::string arguments{};
          for (const auto& argument : this->_arguments)
               arguments += (argument == nullptr ? "__unknown" : argument->ToString(0)) + ", ";
          if (!arguments.empty())
          {
               arguments.pop_back();
               arguments.pop_back();
          }
          return std::string(indent * PrettyIndent, ' ') +
                 (this->_object == nullptr ? "__unknown" : this->_object->ToString(0)) + "[" + arguments + "]";
     }

     std::string ThisNode::ToString(const std::size_t indent) const
     {
          return std::string(indent * PrettyIndent, ' ') + "this";
     }

     std::string UnaryOperatorNode::ToString([[maybe_unused]] const std::size_t indent) const
     {
          const std::string operand = this->_operand == nullptr ? "__unknown" : this->_operand->ToString(0);
          return this->_type == UnaryOperatorType::Postfix ? (operand + ecpps::ast::ToString(this->_value))
                                                           : (ecpps::ast::ToString(this->_value) + operand);
     }

     std::string BinaryOperatorNode::ToString(const std::size_t indent) const
     {
          return std::string(indent * PrettyIndent, ' ') + "(" +
                 (this->_left == nullptr ? "__unknown" : this->_left->ToString(0)) + " " +
                 ecpps::ast::ToString(this->_value) + " " +
                 (this->_right == nullptr ? "__unknown" : this->_right->ToString(0)) + ")";
     }

     std::string IfStatementNode::ToString(const std::size_t indent) const
     {
          std::string built{};
          for (const auto& node : this->_body)
               built += (node == nullptr ? "__unknown" : node->ToString(indent + 1)) + ";\n";
          built = std::string(indent * PrettyIndent, ' ') + "if (" +
                  (this->_condition == nullptr ? "__unknown" : this->_condition->ToString(0)) + ")\n" +
                  std::string(indent * PrettyIndent, ' ') + "{\n" + built + std::string(indent * PrettyIndent, ' ') +
                  "}";
          if (this->_elseBody.empty()) return built;

          std::string elseBuilt{};
          for (const auto& node : this->_elseBody)
               elseBuilt += (node == nullptr ? "__unknown" : node->ToString(indent + 1)) + ";\n";
          return built + " else {\n" + elseBuilt + std::string(indent * PrettyIndent, ' ') + "}";
     }

     std::string WhileStatementNode::ToString(const std::size_t indent) const
     {
          std::string built{};
          for (const auto& node : this->_body)
               built += (node == nullptr ? "__unknown" : node->ToString(indent + 1)) + ";\n";
          built = std::string(indent * PrettyIndent, ' ') + "while (" +
                  (this->_condition == nullptr ? "__unknown" : this->_condition->ToString(0)) + ")\n" +
                  std::string(indent * PrettyIndent, ' ') + "{\n" + built + std::string(indent * PrettyIndent, ' ') +
                  "}";
          return built;
     }

     std::string ForStatementNode::ToString(const std::size_t indent) const
     {
          std::string built{};
          for (const auto& node : this->_body)
               built += (node == nullptr ? "__unknown" : node->ToString(indent + 1)) + ";\n";
          built = std::string(indent * PrettyIndent, ' ') + "for (" +
                  (this->_init == nullptr ? ";" : this->_init->ToString(0)) + "; " +
                  (this->_condition == nullptr ? "" : this->_condition->ToString(0)) + "; " +
                  (this->_expression == nullptr ? "" : this->_expression->ToString(0)) + ")\n" +
                  std::string(indent * PrettyIndent, ' ') + "{\n" + built + std::string(indent * PrettyIndent, ' ') +
                  "}";
          return built;
     }

     std::string DoWhileStatementNode::ToString(const std::size_t indent) const
     {
          std::string built{};
          for (const auto& node : this->_body)
               built += (node == nullptr ? "__unknown" : node->ToString(indent + 1)) + ";\n";
          built = std::string(indent * PrettyIndent, ' ') + "do \n" + std::string(indent * PrettyIndent, ' ') + "{\n" +
                  built + std::string(indent * PrettyIndent, ' ') + "} while (" +
                  (this->_condition == nullptr ? "__unknown" : this->_condition->ToString(0)) + ")\n";
          return built;
     }

     std::string LabelNode::ToString(const std::size_t indent) const
     {
          return std::string(indent * PrettyIndent, ' ') + std::string(this->_name.View()) + ":";
     }

     std::string GotoNode::ToString(const std::size_t indent) const
     {
          return std::string(indent * PrettyIndent, ' ') + "goto " + std::string(this->_name.View());
     }

     std::string ReturnNode::ToString(const std::size_t indent) const
     {
          if (this->_expression == nullptr) return std::string(indent * PrettyIndent, ' ') + "return";
          return std::string(indent * PrettyIndent, ' ') + "return " + this->_expression->ToString(0);
     }

     std::string BreakNode::ToString(const std::size_t indent) const
     {
          return std::string(indent * PrettyIndent, ' ') + "break";
     }

     std::string ContinueNode::ToString(const std::size_t indent) const
     {
          return std::string(indent * PrettyIndent, ' ') + "continue";
     }

     std::string TypeAliasNode::ToString(const std::size_t indent) const
     {
          return std::string(indent * PrettyIndent, ' ') + "using " +
                 (this->_aliasName == nullptr ? "__unknown" : this->_aliasName->ToString(0)) + " = " +
                 (this->_targetType == nullptr ? "__unknown" : this->_targetType->ToString(0));
     }

     std::string VariableDeclarationNode::ToString(const std::size_t indent) const
     {
          std::string built(indent * PrettyIndent, ' ');
          // add flags
          if (this->_flags.isTypedef) built += "typedef ";
          if (this->_flags.constexprSpecifier == ConstantExpressionSpecifier::Constexpr) built += "constexpr ";
          else if (this->_flags.constexprSpecifier == ConstantExpressionSpecifier::Consteval)
               built += "consteval ";
          else if (this->_flags.constexprSpecifier == ConstantExpressionSpecifier::Constinit)
               built += "constinit ";
          if (this->_flags.languageLinkage.has_value())
               built += "extern \"" + std::string(this->_flags.languageLinkage->View()) + "\" ";
          if (this->_flags.isInline) built += "inline ";
          if (this->_flags.storageClassSpecifier & StorageClassSpecifier::Static) built += "static ";
          if (this->_flags.storageClassSpecifier & StorageClassSpecifier::ThreadLocal) built += "thread_local ";
          if ((this->_flags.storageClassSpecifier & StorageClassSpecifier::Extern) &&
              !this->_flags.languageLinkage.has_value())
               built += "extern ";
          if (this->_flags.storageClassSpecifier & StorageClassSpecifier::Mutable) built += "mutable ";
          if (this->_flags.isFriend) built += "friend ";
          if (this->_explicitSpecifier) built += "explicit ";

          built += (this->_type == nullptr ? "__unknown" : this->_type->ToString(0)) + " ";

          for (size_t i = 0; i < _declarators.size(); i++)
          {
               const auto& declarator = this->_declarators[i];
               built += declarator.name == nullptr ? "__unknown" : declarator.name->ToString(0);
               for (const auto& level : declarator.arrayLevels)
                    built += std::format("[{}]", level == nullptr ? "" : level->ToString(0));
               if (declarator.initialiser) built += " = " + declarator.initialiser->ToString(0);
               if (i + 1 < this->_declarators.size()) built += ", ";
          }

          return built;
     }

     std::string BooleanLiteralNode::ToString(const std::size_t indent) const
     {
          return std::string(indent * PrettyIndent, ' ') + (this->_value ? "true" : "false");
     }

     std::string StringLiteralNode::ToString(const std::size_t indent) const
     {
          return std::string(indent * PrettyIndent, ' ') + "\"" + std::string(this->_value.View()) + "\"";
     }

     std::string IntegerLiteralNode::ToString(const std::size_t indent) const
     {
          return std::string(indent * PrettyIndent, ' ') + std::to_string(this->_value);
     }

     std::string CharacterLiteralNode::ToString(const std::size_t indent) const
     {
          return std::string(indent * PrettyIndent, ' ') + std::to_string(this->_value);
     }

     std::string GlobalScopeNode::ToString(const std::size_t indent) const
     {
          return std::string(indent * PrettyIndent, ' '); // NOLINT
     }

     std::string SizeOfNode::ToString(const std::size_t indent) const
     {
          return std::string(indent * PrettyIndent, ' ') + "sizeof(" +
                 (this->_node == nullptr ? "__unknown" : this->_node->ToString(0)) + ")";
     }

     std::string AlignOfNode::ToString(const std::size_t indent) const
     {
          return std::string(indent * PrettyIndent, ' ') + "alignof(" +
                 (this->_node == nullptr ? "__unknown" : this->_node->ToString(0)) + ")";
     }

     std::string CastNode::ToString(const std::size_t indent) const
     {
          std::string castName{};
          switch (this->_castType)
          {
          case CastType::StaticCast: castName = "static_cast"; break;
          case CastType::DynamicCast: castName = "dynamic_cast"; break;
          case CastType::ReinterpretCast: castName = "reinterpret_cast"; break;
          case CastType::ConstCast: castName = "const_cast"; break;
          }
          return std::string(indent * PrettyIndent, ' ') +
                 std::format("{}<{}>({})", castName,
                             this->_type == nullptr ? "__unknown_type" : this->_type->ToString(0),
                             this->_expression == nullptr ? "__unknown" : this->_expression->ToString(0));
     }

     std::string InitialiserListNode::ToString(const std::size_t indent) const
     {
          std::string built = std::string(indent * PrettyIndent, ' ') + "{";
          for (const auto& init : this->_initialisers)
               built += (init == nullptr ? std::string((indent * PrettyIndent) + PrettyIndent, ' ') + "__unknown"
                                         : init->ToString(indent + 1)) +
                        ",";
          if (!this->_initialisers.empty()) built.pop_back(); // trailing comma
          built += '}';
          return built;
     }

     std::string DesignatedInitialiserNode::ToString(const std::size_t indent) const
     {
          return std::string(indent * PrettyIndent, ' ') + "." + std::string(this->_member.View()) + " = " +
                 (this->_initialiser == nullptr ? "__unknown" : this->_initialiser->ToString(0));
     }

     std::string MemberDeclarationNode::ToString(std::size_t indent) const
     {
          std::string result;

          for (const auto& attribute : _attributes)
               result += (attribute == nullptr ? "__unknown" : attribute->ToString(indent)) + " ";

          if (_specifiers.isFriend) result += "friend ";
          if (_specifiers.isTypedef) result += "typedef ";

          switch (_specifiers.constexprSpecifier)
          {
          case ConstantExpressionSpecifier::Constexpr: result += "constexpr "; break;
          case ConstantExpressionSpecifier::Consteval: result += "consteval "; break;
          case ConstantExpressionSpecifier::Constinit: result += "constinit "; break;
          default: break;
          }

          if (_specifiers.isInline) result += "inline ";
          if (_specifiers.storageSpecifier & StorageClassSpecifier::Static) result += "static ";
          if (_specifiers.storageSpecifier & StorageClassSpecifier::ThreadLocal) result += "thread_local ";
          if (_specifiers.storageSpecifier & StorageClassSpecifier::Extern) result += "extern ";
          if (_specifiers.storageSpecifier & StorageClassSpecifier::Mutable) result += "mutable ";
          if (_specifiers.functionSpecifier.isVirtual) result += "virtual ";

          if (_specifiers.functionSpecifier.explicitSpecifier.has_value())
          {
               const auto& condition = *_specifiers.functionSpecifier.explicitSpecifier;
               result += condition == nullptr ? "explicit " : "explicit(" + condition->ToString(indent) + ") ";
          }

          if (_specifiers.definingTypeSpecifier != nullptr)
               result += _specifiers.definingTypeSpecifier->ToString(indent) + " ";

          if (_declarators.empty() && !result.empty() && result.back() == ' ') result.pop_back();

          for (std::size_t index = 0; index < _declarators.size(); index++)
          {
               const auto& member = _declarators[index];
               if (index != 0) result += ", ";

               std::vector<const Declarator*> chain{};
               for (const Declarator* level = &member; level != nullptr; level = level->nested.get())
                    chain.push_back(level);

               std::string text;
               for (auto& it : std::ranges::reverse_view(chain))
               {
                    const Declarator& level = *it;
                    std::string current;

                    for (const auto& op : level.ptrOperators)
                    {
                         switch (op.kind)
                         {
                         case PtrOperator::Kind::Pointer: current += '*'; break;
                         case PtrOperator::Kind::LValueReference: current += '&'; break;
                         case PtrOperator::Kind::RValueReference: current += "&&"; break;
                         case PtrOperator::Kind::PointerToMember:
                              current +=
                                   (op.nestedNameSpecifier == nullptr ? "__unknown"
                                                                      : op.nestedNameSpecifier->ToString(indent)) +
                                   "::*";
                              break;
                         }
                         for (const auto& attribute : op.attributes)
                              current += " " + (attribute == nullptr ? "__unknown" : attribute->ToString(indent));
                         if (op.isConst) current += " const";
                         if (op.isVolatile) current += " volatile";
                         if (op.isConst || op.isVolatile || !op.attributes.empty()) current += ' ';
                    }

                    if (level.nested != nullptr)
                    {
                         current += "(" + text + ")";
                    }
                    else
                    {
                         if (level.isParameterPack) current += "...";
                         current +=
                              level.declaredIdExpression ? level.declaredIdExpression->ToString(indent) : "__unknown";
                    }

                    for (const auto& attribute : level.attributes)
                         current += " " + (attribute == nullptr ? "__unknown" : attribute->ToString(indent));

                    for (const auto& suffix : level.suffixes)
                    {
                         if (const auto* array = std::get_if<ArrayBound>(&suffix))
                         {
                              current += '[';
                              if (array->size != nullptr) current += array->size->ToString(indent);
                              current += ']';
                              for (const auto& attribute : array->attributes)
                                   current += " " + (attribute == nullptr ? "__unknown" : attribute->ToString(indent));
                              continue;
                         }

                         const auto& function = std::get<ParametersAndQualifiers>(suffix);
                         current += '(';
                         for (std::size_t parameterIndex = 0; parameterIndex < function.parameters.size();
                              ++parameterIndex)
                         {
                              const auto& parameter = function.parameters[parameterIndex];
                              if (parameterIndex != 0) current += ", ";
                              if (parameter.type != nullptr) current += parameter.type->ToString(indent);
                              if (parameter.name != nullptr) current += " " + parameter.name->ToString(indent);
                              if (parameter.defaultInitialiser != nullptr)
                                   current += " = " + parameter.defaultInitialiser->ToString(indent);
                         }
                         if (function.isVariadic) current += function.parameters.empty() ? "..." : ", ...";
                         current += ')';

                         if (function.isConst) current += " const";
                         if (function.isVolatile) current += " volatile";
                         if (function.refQualifier == RefQualifier::LValue) current += " &";
                         if (function.refQualifier == RefQualifier::RValue) current += " &&";
                         if (function.noexceptSpecifier.isPresent)
                         {
                              current += " noexcept";
                              if (function.noexceptSpecifier.condition != nullptr)
                                   current += "(" + function.noexceptSpecifier.condition->ToString(indent) + ")";
                         }
                         for (const auto& attribute : function.attributes)
                              current += " " + (attribute == nullptr ? "__unknown" : attribute->ToString(indent));
                         if (function.trailingReturnType != nullptr)
                              current += " -> " + function.trailingReturnType->ToString(indent);
                    }

                    text = std::move(current);
               }

               if (member.isBitField)
               {
                    if (!text.empty()) text += ' ';
                    text += ": " +
                            (member.bitFieldWidth == nullptr ? "__unknown" : member.bitFieldWidth->ToString(indent));
               }
               if (member.isOverride) text += " override";
               if (member.isFinal) text += " final";
               if (member.isPure) text += " = 0";
               if (member.functionBody == FunctionBodyKind::Defaulted) text += " = default";
               if (member.functionBody == FunctionBodyKind::Deleted) text += " = delete";
               if (member.functionBody == FunctionBodyKind::Block)
               {
                    text += FormatCtorInitialisers(member.memberInitialisers);
                    text += " {";
                    for (const auto& statement : member.body)
                         if (statement != nullptr) text += " " + statement->ToString(indent);
                    text += member.body.empty() ? "}" : " }";
               }
               if (member.initialiser != nullptr)
               {
                    if (member.initialisationType == InitialisationType::EqualInitialiser) text += " = ";
                    else
                         text += ' ';
                    text += member.initialiser->ToString(indent);
               }

               result += text;
          }

          const bool endsWithFunctionBody =
               _declarators.size() == 1 && _declarators.front().functionBody == FunctionBodyKind::Block;
          if (!endsWithFunctionBody) result += ';';

          return result;
     }

     std::string NullptrNode::ToString(std::size_t indent) const
     {
          return std::string(indent * PrettyIndent, ' ') + "nullptr";
     }

     std::string StaticAssertNode::ToString(std::size_t indent) const
     {
          auto condition = this->_condition == nullptr ? "__unknown" : this->_condition->ToString(0);
          if (this->_message == nullptr)
               return std::string(indent * PrettyIndent, ' ') + std::format("static_assert({})", condition);

          return std::string(indent * PrettyIndent, ' ') +
                 std::format("static_assert({}, {})", condition, this->_message->ToString(0));
     }

     std::string NewExpressionNode::ToString(std::size_t indent) const
     {
          if (this->_initialiser == nullptr)
               return std::string(indent * PrettyIndent, ' ') +
                      std::format("new {}", this->_typeId == nullptr ? "__unknown_type" : this->_typeId->ToString(0));
          return std::string(indent * PrettyIndent, ' ') +
                 std::format("new {}{}", this->_typeId == nullptr ? "__unknown_type" : this->_typeId->ToString(0),
                             this->_initialiser->ToString(0));
     }

     std::string DeleteExpressionNode::ToString(std::size_t indent) const
     {
          if (this->_type == DeleteType::Single)
               return std::string(indent * PrettyIndent, ' ') +
                      std::format("delete {}", this->_operand == nullptr ? "__unknown" : this->_operand->ToString(0));

          return std::string(indent * PrettyIndent, ' ') +
                 std::format("delete[] {}", this->_operand == nullptr ? "__unknown" : this->_operand->ToString(0));
     }
} // namespace ecpps::ast
