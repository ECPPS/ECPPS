#include <ecpps/utilitieslib/Trace.h>
#include <algorithm>
#include <exception>
#include <format>
#include <ranges>
#include <vector>

namespace ecpps::trace
{
     static thread_local Options options;
#ifdef __linux__
     __attribute__((tls_model("initial-exec")))
#endif
     static constinit thread_local State active;
     static thread_local std::string failure;

     Options& Settings(void) noexcept
     {
          return options;
     }
     State& Active(void) noexcept
     {
          return active;
     }
     void ClearFailure(void) noexcept
     {
          failure.clear();
     }

     void Scope::Enter(std::string_view routine) noexcept
     {
          if (active.reporting || options.mode == Mode::Off) return;
          if (!failure.empty() && !std::uncaught_exceptions() && !std::current_exception()) failure.clear();
          state = &active;
          name = routine;
          exceptions = std::uncaught_exceptions();
          parent = active.top.load(std::memory_order_relaxed);
          active.top.store(this, std::memory_order_release);
     }

     void Scope::Leave(void) const noexcept
     {
          if (std::uncaught_exceptions() > exceptions && failure.empty())
          {
               try
               {
                    failure = Snapshot();
               }
               catch (...)
               {
                    failure.clear();
               }
          }
          state->top.store(parent, std::memory_order_release);
     }

     static void AppendLabel(std::string& result, std::string_view label)
     {
          constexpr std::size_t limit = 64;
          result += "  ";
          std::ranges::for_each(label | std::views::take(limit),
                                [&result](char character)
                                {
                                     const auto code = static_cast<unsigned char>(character);
                                     if (code < 32 || code == 127) result += std::format("\\x{:02x}", code);
                                     else
                                          result += character;
                                });
          if (label.size() > limit) result += "...";
     }

     static void AppendFrame(std::string& result, const Scope& frame, std::ptrdiff_t index)
     {
          result += std::format("  #{}  {}", index, frame.name);
          const auto& detail = frame.detail;
          if (!detail.label.empty()) AppendLabel(result, detail.label);

          if (detail.describe) result += "  " + detail.describe(detail.owner, detail.position, false);
          else
          {
               if (detail.position) result += std::format(" #{}", detail.position);
               if (detail.line) result += std::format("  {}:{}", detail.line, detail.column);
          }
          result += '\n';
     }

     std::string Snapshot(void)
     {
          if (active.reporting || options.mode == Mode::Off) return {};
          struct Reset
          {
               ~Reset(void)
               {
                    active.reporting = false;
               }
          } reset;
          active.reporting = true;
          std::vector<const Scope*> frames;
          const Detail* cursor = nullptr;
          const auto* frame = active.top.load();
          while (frame)
          {
               if (!cursor && frame->detail.describe) cursor = &frame->detail;
               frames.push_back(frame);
               frame = frame->parent;
          }
          if (frames.empty()) return {};
          std::ranges::reverse(frames);
          std::string result = "\nProgram trace:\n";
          const auto start = options.mode == Mode::Compact && frames.size() > 3 ? frames.size() - 3 : 0;
          if (start) result += std::format("  ... {} earlier frames omitted\n", start);
          const auto visible = frames | std::views::enumerate | std::views::drop(start);
          std::ranges::for_each(visible,
                                [&result](const auto& entry)
                                {
                                     const auto& [number, current] = entry;
                                     AppendFrame(result, *current, number);
                                });

          if (cursor) result += "Current token: " + cursor->describe(cursor->owner, 0, true) + "\n";
          return result;
     }

     std::string FailureTrace(void)
     {
          return failure.empty() ? Snapshot() : failure;
     }
} // namespace ecpps::trace
