#include <Diagnostics/Progress.h>
#include <csignal>
#ifdef _WIN32
#include <windows.h>
#endif

int main(int argc, char** argv)
{
     if (argc != 2) return 2;
     ecpps::RegisterErrorCallbacks();
     const ecpps::trace::Scope scope{"ICE probe", {.line = 42, .column = 5}};
     const std::string_view mode = argv[1];
     if (mode == "crash")
     {
#ifdef _WIN32
          RaiseException(EXCEPTION_INT_DIVIDE_BY_ZERO, 0, 0, nullptr);
#else
          std::raise(SIGABRT);
#endif
     }
     ecpps::trace::Settings().stalls = mode != "disabled";
     ecpps::trace::ProgressGuard progress;
     progress.Check(42, "probe");
     if (mode == "loop" || mode == "disabled") progress.Check(42, "probe");
     const ecpps::trace::ProductionGuard outer{&progress, "probe", 42};
     const ecpps::trace::ProductionGuard inner{&progress, "probe", 42};
}
