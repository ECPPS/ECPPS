#pragma once

#include <ecpps/Machine/Encoders/Context.h>
#include <memory>

namespace ecpps::abi
{
     namespace api
     {
          struct Target;
     }
     std::unique_ptr<api::Target> CreateX8664Target(encoding::CompilationContext context);
} // namespace ecpps::abi

namespace ecpps::codegen
{
     class CodeEmitter;
     std::unique_ptr<CodeEmitter> CreateX8664Emitter(void);
} // namespace ecpps::codegen
