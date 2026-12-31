#pragma once

#include <ecpps/Shared/Config.h>
#include <filesystem>

namespace ecpps::debugging
{
     struct Debugger
     {
          virtual ~Debugger(void) = default;
          [[nodiscard]] static int SelectAndDebug(CompilerConfig& configuration, std::filesystem::path program);

          [[nodiscard]] virtual int Debug(CompilerConfig& configuration, std::filesystem::path program) const = 0;
     };
} // namespace ecpps::debugging
