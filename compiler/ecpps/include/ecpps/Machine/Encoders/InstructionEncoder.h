#pragma once

#include <ecpps/Machine/Encoders/API/Target.h>
#include <ecpps/Machine/Encoders/Context.h>
#include <unordered_map>

namespace ecpps::abi
{
     class BackendRegistry
     {
     public:
          static void Register(encoding::CompilationContext name, std::unique_ptr<api::Target> backend);
          static api::Target& Get(const encoding::CompilationContext& context);
          static api::Target& Get(encoding::CompilationId identifier);

     private:
          static std::unordered_map<encoding::CompilationId, std::unique_ptr<api::Target>> _backends;
     };
} // namespace ecpps::abi
