#pragma once
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>
#if ECPPS_HAS_STD_STACKTRACE
#include <stacktrace>
#endif

namespace ecpps::platformlib
{
     struct NativeStackFrame
     {
          std::uintptr_t instruction{};
          std::uintptr_t moduleBase{};
          std::string module;
          std::string function;
          std::string sourceFile;
          std::uint32_t sourceLine{};
          std::uint64_t displacement{};
     };

     using NativeStackTrace = std::vector<NativeStackFrame>;
     using CrashHandler = std::move_only_function<void(std::string_view, const NativeStackTrace&)>;

     void InstallCrashHandler(CrashHandler handler);
     NativeStackTrace CaptureStack(void) noexcept;
     NativeStackTrace CaptureNativeStack(void);
     std::string_view HostPlatform(void) noexcept;
#if ECPPS_HAS_STD_STACKTRACE
     NativeStackTrace ResolveStack(const std::stacktrace& stack) noexcept;
#endif
} // namespace ecpps::platformlib
