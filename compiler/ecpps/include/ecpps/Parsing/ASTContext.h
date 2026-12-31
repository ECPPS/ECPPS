#pragma once

#include <ecpps/Parsing/StringPool.h>

namespace ecpps::ast
{
     struct ASTContext : StringPool
     {
          using StringPool::StringPool;
     };
} // namespace ecpps::ast
