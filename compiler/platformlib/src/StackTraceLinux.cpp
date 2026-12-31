#include <cxxabi.h>
#include <dlfcn.h>
#include <ecpps/platformlib/StackTrace.h>
#include <execinfo.h>
#include <ucontext.h>
#include <unistd.h>
#include <array>
#include <cerrno>
#include <csignal>
#include <cstdlib>
#include <memory>
#include <ranges>
#include <string_view>

namespace ecpps::platformlib
{
     NativeStackTrace CaptureNativeStack(void)
     {
          std::array<void*, 128> addresses{};
          const int count = ::backtrace(addresses.data(), static_cast<int>(addresses.size()));
          NativeStackTrace result;
          for (auto address : addresses | std::views::take(count) | std::views::drop(2))
          {
               auto& frame = result.emplace_back();
               frame.instruction = reinterpret_cast<std::uintptr_t>(address);
               Dl_info info{};
               if (!::dladdr(address, &info)) continue;
               if (info.dli_fname) frame.module = info.dli_fname;
               if (!info.dli_sname) continue;
               std::unique_ptr<char, decltype(&std::free)> name{
                    ::abi::__cxa_demangle(info.dli_sname, nullptr, nullptr, nullptr), &std::free};
               frame.function = name ? name.get() : info.dli_sname;
          }
          return result;
     }

     static void WriteSignalText(std::string_view text) noexcept
     {
          while (!text.empty())
          {
               const auto written = ::write(STDERR_FILENO, text.data(), text.size());
               if (written < 0 && errno == EINTR) continue;
               if (written <= 0) return;
               text.remove_prefix(static_cast<std::size_t>(written));
          }
     }

     static std::uintptr_t FaultingInstruction([[maybe_unused]] const ucontext_t& context) noexcept
     {
#if defined(__x86_64__)
          return static_cast<std::uintptr_t>(context.uc_mcontext.gregs[REG_RIP]);
#elif defined(__i386__)
          return static_cast<std::uintptr_t>(context.uc_mcontext.gregs[REG_EIP]);
#elif defined(__aarch64__)
          return context.uc_mcontext.pc;
#else
          return 0;
#endif
     }

     static void FatalSignal(int number, siginfo_t*, void* context) noexcept
     {
          const std::array digits{static_cast<char>('0' + number / 10), static_cast<char>('0' + number % 10)};
          WriteSignalText("Internal Compiler Error: signal ");
          WriteSignalText({digits.data(), digits.size()});
          WriteSignalText("\nPlease report at https://github.com/ECPPS/ECPPS/issues\n");

          if (auto pc = FaultingInstruction(*static_cast<const ucontext_t*>(context)))
          {
               constexpr std::string_view hex = "0123456789abcdef";
               std::array<char, sizeof(std::uintptr_t) * 2> address{};
               for (auto& digit : address | std::views::reverse)
               {
                    digit = hex[pc & 15];
                    pc >>= 4;
               }
               WriteSignalText("Faulting instruction: 0x");
               WriteSignalText({address.data(), address.size()});
               WriteSignalText("\n");
          }
          ::_exit(128 + number);
     }

     void InstallCrashHandler(CrashHandler)
     {
          struct sigaction action{};
          action.sa_sigaction = FatalSignal;
          ::sigemptyset(&action.sa_mask);
          action.sa_flags = SA_SIGINFO | SA_RESETHAND;
          for (int number : {SIGSEGV, SIGILL, SIGFPE, SIGABRT, SIGTRAP}) ::sigaction(number, &action, nullptr);
     }
} // namespace ecpps::platformlib
