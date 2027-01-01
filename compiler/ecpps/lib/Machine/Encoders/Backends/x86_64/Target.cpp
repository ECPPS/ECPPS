#include <Diagnostics/Diagnostics.h>
#include <Machine/Encoders/API/Target.h>
#include <Machine/Encoders/Context.h>
#include <Machine/Encoders/X8664Factories.h>
#include <Machine/Machine.h>
#include <ecpps/utilitieslib/RuntimeAssert.h>
#include <format>
#include <memory>
#include <unordered_map>
#include <utility>
#include "Backends/x86_64/Core/encoder.h"
#include "Backends/x86_64/Platforms/Linux/Linux.h"
#include "Backends/x86_64/Platforms/Linux/SDK/7/SDK7.0.14.h"
#include "Backends/x86_64/Platforms/Linux/SDK/7/SDK7x.h"
#include "Backends/x86_64/Platforms/Windows/SDK/10/SDK10.h"
#include "Backends/x86_64/Platforms/Windows/Windows.h"

namespace ecpps::abi
{
     std::unique_ptr<api::Target> CreateX8664Target(encoding::CompilationContext context)
     {
          auto target = std::make_unique<ecpps::abi::api::Target>();
          if (context.isa == ecpps::abi::ISA::x86_64)
          {
               target->encoder = std::make_unique<ecpps::abi::encoders::x8664::X8664VirtualInstructionEncoder>(*target);

               switch (context.platform)
               {
               case ecpps::abi::encoding::Platform::Windows:
               {
                    switch (context.sdk)
                    {
                    case ecpps::abi::encoding::SDK::Unknown: break;
                    case ecpps::abi::encoding::SDK::WindowsSDK10:
                         target->sdk = std::make_unique<ecpps::abi::encoders::x8664::WindowsSDK10>();
                         break;
                    default:
                         throw ecpps::TracedException(
                              std::format("Invalid target.sdk: {}", std::to_underlying(context.sdk)));
                    }
                    target->platform =
                         std::make_unique<ecpps::abi::encoders::x8664::WindowsPlatform>(target->sdk.get());
               }
               break;
               case ecpps::abi::encoding::Platform::Linux:
               {
                    switch (context.sdk)
                    {
                    case ecpps::abi::encoding::SDK::Unknown: break;
                    case ecpps::abi::encoding::SDK::LinuxKernel7x:
                         target->sdk = std::make_unique<ecpps::abi::encoders::x8664::LinuxSDK7x>();
                         break;
                    case ecpps::abi::encoding::SDK::LinuxKernel7014:
                         target->sdk = std::make_unique<ecpps::abi::encoders::x8664::LinuxSDK7014>();
                         break;
                    default:
                         throw ecpps::TracedException(
                              std::format("Invalid target.sdk: {}", std::to_underlying(context.sdk)));
                    }
                    target->platform = std::make_unique<ecpps::abi::encoders::x8664::LinuxPlatform>(target->sdk.get());
               }
               break;
               default:
                    throw ecpps::TracedException(
                         std::format("Invalid target.platform: {}", std::to_underlying(context.platform)));
               }
          }
          else
          {
               throw ecpps::TracedException(std::format("Invalid target.isa: {}", std::to_underlying(context.isa)));
          }
          runtime_assert(target->encoder != nullptr, "Encoder was null");
          runtime_assert(target->platform != nullptr, "Platform was null");
          return target;
     }
} // namespace ecpps::abi
