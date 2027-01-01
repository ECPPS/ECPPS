#pragma once
#include <ecpps/utilitieslib/Trace.h>

#include <ecpps/Diagnostics/Error.h>
#include <ecpps/platformlib/StackTrace.h>
#include <ecpps/platformlib/platformlib.h>
#include <concepts>
#include <exception>
#include <span>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace ecpps
{
     struct Diagnostics
     {
          explicit Diagnostics(void) = default;
          Diagnostics(const Diagnostics&) = delete;
          Diagnostics(Diagnostics&&) = default;

          std::vector<diagnostics::DiagnosticsMessage> diagnosticsList{};
     };

     using platformlib::NativeStackFrame;
     using platformlib::NativeStackTrace;

     struct ICEContext
     {
          std::string source;
          std::string stage;
     };

     [[nodiscard]] ICEContext& CurrentICEContext(void);
     void SetICECommandLine(std::span<const char* const> arguments);

     class TracedException final : public std::exception
     {
     public:
          explicit TracedException(std::string message);
          explicit TracedException(std::string message, const std::exception_ptr& inner);
          template <std::derived_from<std::exception> Exception>
          explicit TracedException(const Exception& exception)
              : _message(exception.what()), _inner(std::make_exception_ptr(exception))
          {
          }

          [[nodiscard]] const char* what(void) const noexcept override
          {
               return this->_message.c_str();
          }
          [[nodiscard]] const NativeStackTrace& Trace(void) const noexcept
          {
               return _trace;
          }
          [[nodiscard]] const std::exception_ptr& Inner(void) const noexcept
          {
               return this->_inner;
          }

          [[nodiscard]] const std::string& ProgramTrace(void) const noexcept
          {
               return _programTrace;
          }

     private:
          std::string _message;
          std::string _programTrace = trace::Snapshot();
          NativeStackTrace _trace = platformlib::CaptureStack();
          std::exception_ptr _inner;
     };

     [[noreturn]] void IssueICEWithTrace(std::string_view message, const std::string& program);
     [[noreturn]] void IssueICE(const TracedException& exception);
     [[noreturn]] void IssueICE(std::string_view message);
     [[noreturn]] void IssueICE(std::string_view message, const NativeStackTrace& trace);
#if ECPPS_HAS_STD_STACKTRACE
     [[noreturn]] void IssueICE(std::string_view message, const std::stacktrace& trace);
#endif
     [[noreturn]] void IssueICE(const std::exception& exception);

     void RegisterErrorCallbacks(void);
} // namespace ecpps

using ecpps::TracedException;
