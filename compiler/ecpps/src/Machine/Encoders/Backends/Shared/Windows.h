#pragma once
#include "Machine/Encoders/API/Platform.h"

namespace ecpps::abi::encoders::shared
{
     struct WindowsPlatformBase : api::PlatformBase
     {
          using PlatformBase::PlatformBase;

          [[nodiscard]] std::span<const std::string_view> PlatformMacroNames(void) const noexcept final
          {
               static constexpr std::array macros{std::string_view{"_WIN32"}};
               return macros;
          }
     };
} // namespace ecpps::abi::encoders::shared
