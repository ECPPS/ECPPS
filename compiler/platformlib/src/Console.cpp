#include <ecpps/platformlib/Console.h>

#ifdef _WIN32
#include <io.h>
#include <windows.h>
#else
#include <unistd.h>
#endif

namespace ecpps::platformlib
{
     void EnableTerminalColours(void) noexcept
     {
#ifdef _WIN32
          for (const auto stream : {STD_OUTPUT_HANDLE, STD_ERROR_HANDLE})
          {
               const auto handle = ::GetStdHandle(stream);
               DWORD mode{};
               if (::GetConsoleMode(handle, &mode)) ::SetConsoleMode(handle, mode | ENABLE_VIRTUAL_TERMINAL_PROCESSING);
          }
#endif
     }

     bool StandardErrorSupportsColour(void) noexcept
     {
#ifdef _WIN32
          DWORD mode{};
          return ::GetConsoleMode(::GetStdHandle(STD_ERROR_HANDLE), &mode) &&
                 (mode & ENABLE_VIRTUAL_TERMINAL_PROCESSING) != 0;
#else
          return ::isatty(STDERR_FILENO) == 1;
#endif
     }

     bool StandardErrorSupportsUnicode(void) noexcept
     {
#ifdef _WIN32
          return ::GetConsoleOutputCP() == CP_UTF8;
#else
          return ::isatty(STDERR_FILENO) == 1;
#endif
     }

     class StandardOutputRedirect final : public OutputRedirect
     {
#ifdef _WIN32
          inline static const auto Descriptor = ::_fileno;
          inline static const auto Duplicate = ::_dup;
          inline static const auto Replace = ::_dup2;
          inline static const auto Close = ::_close;
#else
          inline static const auto Descriptor = ::fileno;
          inline static const auto Duplicate = ::dup;
          inline static const auto Replace = ::dup2;
          inline static const auto Close = ::close;
#endif

     public:
          explicit StandardOutputRedirect(std::FILE* destination)
          {
               std::fflush(stdout);
               _saved = Duplicate(Descriptor(stdout));
               if (_saved >= 0) Replace(Descriptor(destination), Descriptor(stdout));
          }

          StandardOutputRedirect(const StandardOutputRedirect&) = delete;
          StandardOutputRedirect& operator=(const StandardOutputRedirect&) = delete;

          ~StandardOutputRedirect(void) override
          {
               if (_saved < 0) return;
               std::fflush(stdout);
               Replace(_saved, Descriptor(stdout));
               Close(_saved);
          }

     private:
          int _saved = -1;
     };

     std::unique_ptr<OutputRedirect> RedirectStandardOutput(std::FILE* destination)
     {
          return std::make_unique<StandardOutputRedirect>(destination);
     }
} // namespace ecpps::platformlib
