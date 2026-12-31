#pragma once
#include <cstdio>
#include <memory>

namespace ecpps::platformlib
{
     void EnableTerminalColours(void) noexcept;

     [[nodiscard]] bool StandardErrorSupportsColour(void) noexcept;
     [[nodiscard]] bool StandardErrorSupportsUnicode(void) noexcept;

     struct OutputRedirect
     {
          virtual ~OutputRedirect(void) = default;
     };

     [[nodiscard]] std::unique_ptr<OutputRedirect> RedirectStandardOutput(std::FILE* destination);
} // namespace ecpps::platformlib
