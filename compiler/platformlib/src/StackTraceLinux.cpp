#include <cxxabi.h>
#include <dlfcn.h>
#include <ecpps/platformlib/StackTrace.h>
#include <ecpps/utilitieslib/Trace.h>
#include <execinfo.h>
#include <ucontext.h>
#include <unistd.h>
#include <algorithm>
#include <array>
#include <cerrno>
#include <csignal>
#include <cstdlib>
#include <iterator>
#include <limits>
#include <memory>
#include <ranges>
#include <string_view>

namespace ecpps::platformlib
{
     static NativeStackFrame ResolveFrame(void* address)
     {
          NativeStackFrame frame;
          frame.instruction = reinterpret_cast<std::uintptr_t>(address);

          Dl_info information{};
          if (!::dladdr(address, &information)) return frame;
          if (information.dli_fname) frame.module = information.dli_fname;
          if (!information.dli_sname) return frame;

          const std::unique_ptr<char, decltype(&std::free)> name{
               ::abi::__cxa_demangle(information.dli_sname, nullptr, nullptr, nullptr), &std::free};
          frame.function = name ? name.get() : information.dli_sname;
          return frame;
     }

     NativeStackTrace CaptureNativeStack(void)
     {
          std::array<void*, 128> addresses{};
          const int count = ::backtrace(addresses.data(), static_cast<int>(addresses.size()));
          const auto callers = addresses | std::views::take(count) | std::views::drop(2);

          NativeStackTrace result;
          result.reserve(callers.size());
          std::ranges::transform(callers, std::back_inserter(result), ResolveFrame);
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

     static void WriteNumber(std::size_t value) noexcept
     {
          std::array<char, std::numeric_limits<std::size_t>::digits10 + 1> digits{};
          auto firstDigit = digits.size();
          do
          {
               firstDigit--;
               digits[firstDigit] = static_cast<char>('0' + value % 10);
               value /= 10;
          } while (value != 0);

          WriteSignalText({digits.data() + firstDigit, digits.size() - firstDigit});
     }

     static void WriteFrame(const trace::Scope& frame) noexcept
     {
          WriteSignalText("  ");
          WriteSignalText(frame.name);
          if (frame.detail.line != 0)
          {
               WriteSignalText(" ");
               WriteNumber(frame.detail.line);
               WriteSignalText(":");
               WriteNumber(frame.detail.column);
          }
          WriteSignalText("\n");
     }

     static void WriteFrames(const trace::Scope* top, std::size_t depth) noexcept
     {
          const auto distances = std::views::iota(std::size_t{0}, depth) | std::views::reverse;
          std::ranges::for_each(distances,
                                [top](std::size_t distance)
                                {
                                     const auto* frame = top;
                                     while (distance != 0)
                                     {
                                          frame = frame->parent;
                                          distance--;
                                     }
                                     WriteFrame(*frame);
                                });
     }

     static void WriteProgramTrace(void) noexcept
     {
          static_assert(std::atomic<const trace::Scope*>::is_always_lock_free);
          static_assert(std::atomic<trace::Mode>::is_always_lock_free);
          auto& state = trace::Active();
          const auto mode = state.mode.load(std::memory_order::relaxed);
          if (mode == trace::Mode::Off) return;
          const auto* top = state.top.load(std::memory_order::acquire);
          WriteSignalText("Program trace:\n");
          std::size_t depth = 0;
          const auto* frame = top;
          while (frame)
          {
               depth++;
               frame = frame->parent;
          }

          if (mode == trace::Mode::Compact && depth > 3)
          {
               WriteSignalText("  ... ");
               WriteNumber(depth - 3);
               WriteSignalText(" earlier frames omitted\n");
               depth = 3;
          }
          WriteFrames(top, depth);
     }

     static void WriteInstruction(std::uintptr_t instruction) noexcept
     {
          if (instruction == 0) return;

          constexpr std::string_view hexadecimal = "0123456789abcdef";
          std::array<char, sizeof(std::uintptr_t) * 2> address{};
          std::ranges::generate(address | std::views::reverse,
                                [&instruction, hexadecimal]
                                {
                                     const auto digit = hexadecimal[instruction & 0xF];
                                     instruction >>= 4;
                                     return digit;
                                });

          WriteSignalText("Faulting instruction: 0x");
          WriteSignalText({address.data(), address.size()});
          WriteSignalText("\n");
     }

     [[noreturn]] static void FatalSignal(int number, siginfo_t*, void* context) noexcept
     {
          const std::array digits{static_cast<char>('0' + number / 10), static_cast<char>('0' + number % 10)};
          WriteSignalText("Internal Compiler Error: signal ");
          WriteSignalText({digits.data(), digits.size()});
          WriteSignalText("\nPlease report at https://github.com/ECPPS/ECPPS/issues\n");

          WriteProgramTrace();
          WriteInstruction(FaultingInstruction(*static_cast<const ucontext_t*>(context)));
          ::_exit(128 + number);
     }

     void InstallCrashHandler(CrashHandler)
     {
          trace::Active();
          struct sigaction action{};
#ifdef __clang__
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdisabled-macro-expansion"
#endif
          action.sa_sigaction = FatalSignal;
#ifdef __clang__
#pragma clang diagnostic pop
#endif
          ::sigemptyset(&action.sa_mask);
          action.sa_flags = static_cast<int>(SA_SIGINFO | SA_RESETHAND);
          constexpr std::array signals{SIGSEGV, SIGILL, SIGFPE, SIGABRT, SIGTRAP};
          std::ranges::for_each(signals,
                                [&action](int number)
                                {
                                     ::sigaction(number, &action, nullptr);
                                });
     }
} // namespace ecpps::platformlib
