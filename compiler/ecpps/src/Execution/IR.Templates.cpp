#include "IR.h"
#include <RuntimeAssert.h>
#include <TypeSystem/TypeBase.h>
#include "Constexpr.h"
#include "Expressions.h"
#include "NodeBase.h"
#include "Parsing/AST.h"

using IRNodePointer = ecpps::ir::NodePointer;
using ASTNodePointer = ecpps::ast::NodePointer;
using ecpps::Expression;

void ecpps::ir::IR::ParseTemplateNode([[maybe_unused]] const ast::TemplateNode& node)
{
}
