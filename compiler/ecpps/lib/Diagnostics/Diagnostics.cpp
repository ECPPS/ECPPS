#include <Diagnostics/Diagnostics.h>
#include <ecpps/platformlib/Console.h>
#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <format>
#include <print>
#include <span>

namespace ecpps
{
     ICEContext& CurrentICEContext(void)
     {
          static thread_local ICEContext context;
          return context;
     }

     static std::string commandLine;

     void SetICECommandLine(int argc, char* argv[])
     {
          commandLine.clear();
          for (std::string_view argument : std::span(argv, static_cast<std::size_t>(argc)))
          {
               if (!commandLine.empty()) commandLine += ' ';
               if (argument.empty() || argument.find_first_of(" \t\n\r\"") != std::string_view::npos)
#if defined(__cpp_lib_format) && __cpp_lib_format >= 202207L
                    commandLine += std::format("{:?}", argument);
#else
               {
                    commandLine += '"';
                    for (const char character : argument)
                    {
                         switch (character)
                         {
                         case '\\': commandLine += "\\\\"; break;
                         case '"': commandLine += "\\\""; break;
                         case '\n': commandLine += "\\n"; break;
                         case '\r': commandLine += "\\r"; break;
                         case '\t': commandLine += "\\t"; break;
                         default: commandLine += character; break;
                         }
                    }
                    commandLine += '"';
               }
#endif
               else
                    commandLine += argument;
          }
     }

     TracedException::TracedException(std::string message) : _message(std::move(message))
     {
     }
     TracedException::TracedException(std::string message, std::exception_ptr inner)
         : _message(std::move(message)), _inner(std::move(inner))
     {
     }

     static std::exception_ptr Cause(const std::exception& exception)
     {
          if (auto* traced = dynamic_cast<const TracedException*>(&exception)) return traced->Inner();
          if (auto* nested = dynamic_cast<const std::nested_exception*>(&exception)) return nested->nested_ptr();
          return {};
     }

     struct ICEColours
     {
          std::string_view heading{};
          std::string_view label{};
          std::string_view warning{};
          std::string_view symbol{};
          std::string_view detail{};
          std::string_view link{};
          std::string_view reset{};
     };

     static constexpr ICEColours TerminalColours{.heading = "\x1b[1;97;41m",
                                                 .label = "\x1b[1;36m",
                                                 .warning = "\x1b[33m",
                                                 .symbol = "\x1b[1m",
                                                 .detail = "\x1b[90m",
                                                 .link = "\x1b[4;36m",
                                                 .reset = "\x1b[0m"};

     static void PrintCauses(std::exception_ptr cause, std::string_view outer, const ICEColours& colours)
     {
          std::vector<std::exception_ptr> seen;
          while (cause)
          {
               if (std::ranges::find(seen, cause) != seen.end()) break;
               seen.emplace_back(cause);
               try
               {
                    std::rethrow_exception(cause);
               }
               catch (const std::exception& inner)
               {
                    if (outer != inner.what())
                         std::println(stderr, "  {}Caused by:{} {}", colours.warning, colours.reset, inner.what());
                    outer = inner.what();
                    cause = Cause(inner);
               }
               catch (...)
               {
                    std::println(stderr, "  {}Caused by:{} unknown exception", colours.warning, colours.reset);
                    break;
               }
          }
     }

     static void PrintStack(const NativeStackTrace& trace, const ICEColours& colours)
     {
          std::println(stderr, "\n{}Stack trace:{}", colours.label, colours.reset);
          if (trace.empty()) std::println(stderr, "  {}Stack trace unavailable{}", colours.warning, colours.reset);
          std::size_t index = 0;
          for (const auto& frame : trace)
          {
               std::print(stderr, "  {}#{}{}  ", colours.detail, index++, colours.reset);
               if (!frame.function.empty()) std::print(stderr, "{}{}{}", colours.symbol, frame.function, colours.reset);
               else if (frame.instruction)
                    std::print(stderr, "{}{:#x}{}", colours.warning, frame.instruction, colours.reset);
               else
                    std::print(stderr, "<unknown>");
               if (!frame.sourceFile.empty())
               {
                    std::print(stderr, "  {}{}", colours.label, frame.sourceFile);
                    if (frame.sourceLine) std::print(stderr, ":{}", frame.sourceLine);
                    std::print(stderr, "{}", colours.reset);
               }
               if (!frame.module.empty()) std::print(stderr, "  {}[{}]{}", colours.detail, frame.module, colours.reset);
               std::println(stderr, "");
          }
     }

     // TODO: Allow saving the report to a file.
     [[noreturn]] static void ReportICE(std::string_view message, const NativeStackTrace& trace,
                                        std::exception_ptr cause = {}) noexcept
     {
          static std::atomic_flag reporting;
          if (reporting.test_and_set()) std::_Exit(EXIT_FAILURE);
          const auto colours = platformlib::StandardErrorSupportsColour() ? TerminalColours : ICEColours{};
          try
          {
               std::println(stderr, "{}Internal Compiler Error:{} {}", colours.heading, colours.reset, message);
               std::println(stderr,
                            "\nThis is a bug in ECPPS. Please report it at:"
                            "\n{}https://github.com/ECPPS/ECPPS/issues{}\n",
                            colours.link, colours.reset);
               const auto field = [&colours](std::string_view label, std::string_view value)
               {
                    if (!value.empty())
                         std::println(stderr, "{}{:<14}{}{}", colours.label, label, colours.reset, value);
               };
               field("Compiler:", "ECPPS " ECPPS_VERSION);
               field("Platform:", platformlib::HostPlatform());
               const auto& iceContext = CurrentICEContext();
               field("Source file:", iceContext.source);
               field("Stage:", iceContext.stage);
               field("Command line:", commandLine);
               PrintCauses(cause, message, colours);
               PrintStack(trace, colours);
               std::println(stderr, "\nPlease include this report and a minimal reproduction.");
          }
          catch (...)
          {
               if (!colours.reset.empty()) std::fputs("\x1b[0m", stderr);
               std::fputs("Internal Compiler Error: failed to complete report\n", stderr);
          }
          std::fflush(stderr);
          std::_Exit(EXIT_FAILURE);
     }

     [[noreturn]] void IssueICE(const TracedException& exception)
     {
          ReportICE(exception.what(), exception.Trace(), exception.Inner());
     }

     [[noreturn]] void IssueICE(const std::exception& exception)
     {
          if (auto* traced = dynamic_cast<const TracedException*>(&exception)) IssueICE(*traced);
          ReportICE(exception.what(), platformlib::CaptureStack(), Cause(exception));
     }

     [[noreturn]] void IssueICE(std::string_view message)
     {
          ReportICE(message, platformlib::CaptureStack());
     }

     [[noreturn]] void IssueICE(std::string_view message, const NativeStackTrace& trace)
     {
          ReportICE(message, trace);
     }

#if ECPPS_HAS_STD_STACKTRACE
     [[noreturn]] void IssueICE(std::string_view message, const std::stacktrace& trace)
     {
          ReportICE(message, platformlib::ResolveStack(trace));
     }
#endif

     void RegisterErrorCallbacks(void)
     {
          void (*const report)(std::string_view, const NativeStackTrace&) = IssueICE;
          platformlib::InstallCrashHandler(report);
     }
} // namespace ecpps
