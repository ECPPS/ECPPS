#include <Windows.h>
#include <ecpps/platformlib/StackTrace.h>

#include <DbgHelp.h>
#include <algorithm>
#include <array>
#include <format>
#include <mutex>
#include <ranges>
#include <utility>

namespace ecpps::platformlib
{
     static std::mutex symbolMutex;
     static CrashHandler reportCrash;

     static HANDLE GetCurrentProcessHandle(void) noexcept
     {
          return ::GetCurrentProcess();
     }

     static bool InitialiseSymbols(void)
     {
          static const bool isInitialised = []
          {
               const HANDLE process = GetCurrentProcessHandle();

               ::SymSetOptions(SYMOPT_UNDNAME | SYMOPT_LOAD_LINES | SYMOPT_DEFERRED_LOADS |
                               SYMOPT_FAIL_CRITICAL_ERRORS | SYMOPT_NO_PROMPTS);

               return ::SymInitialize(process, nullptr, TRUE) != FALSE;
          }();

          return isInitialised;
     }

     constexpr DWORD GetMachineType(void) noexcept
     {
#if defined(_M_X64) || defined(__x86_64__)
          return IMAGE_FILE_MACHINE_AMD64;
#elifdef _M_IX86
          return IMAGE_FILE_MACHINE_I386;
#elifdef _M_ARM64
          return IMAGE_FILE_MACHINE_ARM64;
#else
#error Unsupported Windows architecture
#endif
     }

     static void InitialiseStackFrame(STACKFRAME64& frame, const CONTEXT& context) noexcept
     {
          frame = {};

#if defined(_M_X64) || defined(__x86_64__)

          frame.AddrPC.Offset = context.Rip;
          frame.AddrPC.Mode = AddrModeFlat;
          frame.AddrStack.Offset = context.Rsp;
          frame.AddrStack.Mode = AddrModeFlat;
          frame.AddrFrame.Offset = context.Rbp;
          frame.AddrFrame.Mode = AddrModeFlat;

#elifdef _M_IX86

          frame.AddrPC.Offset = context.Eip;
          frame.AddrPC.Mode = AddrModeFlat;
          frame.AddrStack.Offset = context.Esp;
          frame.AddrStack.Mode = AddrModeFlat;
          frame.AddrFrame.Offset = context.Ebp;
          frame.AddrFrame.Mode = AddrModeFlat;

#elifdef _M_ARM64

          frame.AddrPC.Offset = context.Pc;
          frame.AddrPC.Mode = AddrModeFlat;
          frame.AddrStack.Offset = context.Sp;
          frame.AddrStack.Mode = AddrModeFlat;
          frame.AddrFrame.Offset = context.Fp;
          frame.AddrFrame.Mode = AddrModeFlat;

#endif
     }

     static NativeStackFrame ResolveSymbol(HANDLE process, DWORD64 address)
     {
          NativeStackFrame frame{};

          frame.instruction = static_cast<std::uintptr_t>(address);

          alignas(SYMBOL_INFO) std::array<std::byte, sizeof(SYMBOL_INFO) + MAX_SYM_NAME> storage{};

          auto* symbol = reinterpret_cast<PSYMBOL_INFO>(storage.data());

          symbol->SizeOfStruct = sizeof(SYMBOL_INFO);
          symbol->MaxNameLen = MAX_SYM_NAME;

          DWORD64 displacement = 0;

          if (::SymFromAddr(process, address, &displacement, symbol))
          {
               frame.function = symbol->Name;
               frame.displacement = displacement;
               frame.moduleBase = static_cast<std::uintptr_t>(symbol->ModBase);
          }

          IMAGEHLP_LINE64 line{};
          line.SizeOfStruct = sizeof(line);

          DWORD lineDisplacement = 0;

          if (::SymGetLineFromAddr64(process, address, &lineDisplacement, &line))
          {
               if (line.FileName) frame.sourceFile = line.FileName;

               frame.sourceLine = line.LineNumber;
          }

          IMAGEHLP_MODULE64 module{};
          module.SizeOfStruct = sizeof(module);

          if (::SymGetModuleInfo64(process, address, &module))
          {
               frame.module = module.ImageName;

               if (frame.moduleBase == 0) frame.moduleBase = static_cast<std::uintptr_t>(module.BaseOfImage);
          }

          return frame;
     }

     static NativeStackTrace WalkContext(CONTEXT context)
     {
          NativeStackTrace trace{};
          trace.reserve(64);

          const std::unique_lock lock(symbolMutex, std::try_to_lock);
          const bool symbols = lock && InitialiseSymbols();

          const HANDLE process = GetCurrentProcessHandle();

          STACKFRAME64 frame{};
          InitialiseStackFrame(frame, context);

          const auto fault = frame.AddrPC.Offset;
          if (!symbols)
          {
               trace.emplace_back().instruction = fault;
               return trace;
          }

          trace.emplace_back(ResolveSymbol(process, fault));
          const auto walkStep = [&](int step)
          {
               if (!::StackWalk64(GetMachineType(), process, ::GetCurrentThread(), &frame, &context, nullptr,
                                  ::SymFunctionTableAccess64, ::SymGetModuleBase64, nullptr))
                    return false;

               const auto address = frame.AddrPC.Offset;
               if (!address) return false;
               if (step != 0 || address != fault) trace.emplace_back(ResolveSymbol(process, address));
               return true;
          };

          bool walking = true;
          std::ranges::for_each(std::views::iota(0, 127),
                                [&](int step)
                                {
                                     if (walking) walking = walkStep(step);
                                });

          return trace;
     }

     NativeStackTrace CaptureNativeStack(void)
     {
          std::array<void*, 128> addresses{};
          const auto count =
               ::CaptureStackBackTrace(2, static_cast<ULONG>(addresses.size()), addresses.data(), nullptr);
          NativeStackTrace trace;
          trace.reserve(count);
          const std::scoped_lock lock(symbolMutex);
          const bool symbols = InitialiseSymbols();
          std::ranges::for_each(addresses | std::views::take(count),
                                [&trace, symbols](void* address)
                                {
                                     const auto instruction = reinterpret_cast<std::uintptr_t>(address);
                                     if (symbols)
                                          trace.emplace_back(ResolveSymbol(GetCurrentProcessHandle(), instruction));
                                     else
                                          trace.emplace_back().instruction = instruction;
                                });
          return trace;
     }

     static LONG WINAPI WinExceptionHandler(EXCEPTION_POINTERS* info) noexcept
     {
          try
          {
               const auto& record = *info->ExceptionRecord;
               auto message = std::format("Unhandled Windows exception {:#x}", record.ExceptionCode);
               if (record.ExceptionCode == EXCEPTION_ACCESS_VIOLATION && record.NumberParameters >= 2)
               {
                    const auto operation = record.ExceptionInformation[0];
                    message = std::format("Access violation {} {:#x}",
                                          operation == 1   ? "writing to"
                                          : operation == 8 ? "executing"
                                                           : "reading",
                                          record.ExceptionInformation[1]);
               }
               else if (record.ExceptionCode == EXCEPTION_INT_DIVIDE_BY_ZERO)
                    message = "Integer division by zero";
               if (reportCrash) reportCrash(message, WalkContext(*info->ContextRecord));
          }
          catch (...)
          {
               return EXCEPTION_CONTINUE_SEARCH;
          }
          return EXCEPTION_CONTINUE_SEARCH;
     }

     void InstallCrashHandler(CrashHandler handler)
     {
          reportCrash = std::move(handler);
          SetUnhandledExceptionFilter(WinExceptionHandler);
     }
} // namespace ecpps::platformlib
