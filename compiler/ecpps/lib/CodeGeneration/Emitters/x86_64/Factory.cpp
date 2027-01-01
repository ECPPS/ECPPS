#include <Machine/Encoders/X8664Factories.h>
#include "Emitters/x86_64/x86_64.h"

namespace ecpps::codegen
{
     std::unique_ptr<CodeEmitter> CreateX8664Emitter(void)
     {
          return std::make_unique<emitters::X8664Emitter>();
     }
} // namespace ecpps::codegen
