#include <CodeGeneration/CodeEmitter.h>
#include <Diagnostics/Diagnostics.h>
#include <Machine/Encoders/InstructionEncoder.h>

#ifdef ECPPS_TARGET_X86_64
namespace ecpps::abi
{
     std::unique_ptr<api::Target> CreateX8664Target(encoding::CompilationContext context);
}
namespace ecpps::codegen
{
     std::unique_ptr<CodeEmitter> CreateX8664Emitter(void);
}
#endif

std::unordered_map<ecpps::abi::encoding::CompilationId, std::unique_ptr<ecpps::abi::api::Target>>
     ecpps::abi::BackendRegistry::_backends{};

void ecpps::abi::BackendRegistry::Register(encoding::CompilationContext name, std::unique_ptr<api::Target> backend)
{
     _backends.emplace(name.MakeId(), std::move(backend));
}

ecpps::abi::api::Target& ecpps::abi::BackendRegistry::Get(encoding::CompilationId identifier)
{
     auto& target = *_backends.at(identifier);
     target.EnsureVRM();
     return target;
}

ecpps::abi::api::Target& ecpps::abi::BackendRegistry::Get(const encoding::CompilationContext& context)
{
     const auto id = context.MakeId();
     if (!_backends.contains(id))
     {
#ifdef ECPPS_TARGET_X86_64
          if (context.isa == ISA::x86_64) Register(context, CreateX8664Target(context));
          else
#endif
               throw TracedException(std::format("Unsupported target ISA: {}", std::to_underlying(context.isa)));
     }
     return Get(id);
}

std::unique_ptr<ecpps::codegen::CodeEmitter> ecpps::codegen::CodeEmitter::New(abi::ISA isa)
{
#ifdef ECPPS_TARGET_X86_64
     if (isa == abi::ISA::x86_64) return CreateX8664Emitter();
#endif
     throw TracedException(std::format("Emitter unavailable for ISA: {}", std::to_underlying(isa)));
}
