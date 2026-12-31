#pragma once

#include <cstdio>
#include <cstdlib>
#include <memory>
#include <string>

namespace ecpps::platformlib
{
     [[nodiscard]] inline std::FILE* OpenBinaryOutput(const char* path) noexcept
     {
#ifdef _MSC_VER
          std::FILE* file = nullptr;
          if (::fopen_s(&file, path, "wb") != 0) return nullptr;
          return file;
#else
          return std::fopen(path, "wb");
#endif
     }

     [[nodiscard]] inline std::string EnvironmentVariable(const char* name)
     {
#ifdef _MSC_VER
          char* value = nullptr;
          if (::_dupenv_s(&value, nullptr, name) != 0 || !value) return {};
          const std::unique_ptr<char, decltype(&std::free)> owner{value, &std::free};
          return owner.get();
#else
          if (const auto* value = std::getenv(name)) return value;
          return {};
#endif
     }
} // namespace ecpps::platformlib
