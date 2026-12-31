#include <ecpps/platformlib/StackTrace.h>
#include <type_traits>

namespace ecpps::platformlib
{
     std::string_view HostPlatform(void) noexcept
     {
          return ECPPS_HOST_PLATFORM;
     }

#if ECPPS_HAS_STD_STACKTRACE
     NativeStackTrace ResolveStack(const std::stacktrace& stack) noexcept
     try
     {
          NativeStackTrace result;
          result.reserve(stack.size());
          for (auto entry : stack)
          {
               auto& frame = result.emplace_back();
               frame.instruction = [](auto address) -> std::uintptr_t
               {
                    if constexpr (std::is_pointer_v<decltype(address)>)
                         return reinterpret_cast<std::uintptr_t>(address);
                    else if constexpr (std::is_integral_v<decltype(address)>)
                         return static_cast<std::uintptr_t>(address);
                    else
                         return 0;
               }(entry.native_handle());
               frame.function = entry.description();
               frame.sourceFile = entry.source_file();
               frame.sourceLine = entry.source_line();
          }
          return result;
     }
     catch (...)
     {
          return {};
     }
#endif

     NativeStackTrace CaptureNativeStack(void);

     NativeStackTrace CaptureStack(void) noexcept
     try
     {
#if ECPPS_HAS_STD_STACKTRACE
          auto stack = ResolveStack(std::stacktrace::current(1));
          if (!stack.empty()) return stack;
#endif
          return CaptureNativeStack();
     }
     catch (...)
     {
          return {};
     }
} // namespace ecpps::platformlib
