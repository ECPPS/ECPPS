#include <ecpps/platformlib/StackTrace.h>
#include <algorithm>
#include <iterator>
#include <type_traits>

namespace ecpps::platformlib
{
     std::string_view HostPlatform(void) noexcept
     {
          return ECPPS_HOST_PLATFORM;
     }

#if ECPPS_HAS_STD_STACKTRACE
     template <typename Address> static std::uintptr_t InstructionAddress(Address address) noexcept
     {
          if constexpr (std::is_pointer_v<Address>) return reinterpret_cast<std::uintptr_t>(address);
          else if constexpr (std::is_integral_v<Address>)
               return static_cast<std::uintptr_t>(address);
          else
               return 0;
     }

     static NativeStackFrame ResolveFrame(const std::stacktrace_entry& entry)
     {
          NativeStackFrame frame;
          frame.instruction = InstructionAddress(entry.native_handle());
          frame.function = entry.description();
          frame.sourceFile = entry.source_file();
          frame.sourceLine = entry.source_line();
          return frame;
     }

     NativeStackTrace ResolveStack(const std::stacktrace& stack) noexcept
     try
     {
          NativeStackTrace result;
          result.reserve(stack.size());
          std::ranges::transform(stack, std::back_inserter(result), ResolveFrame);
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
