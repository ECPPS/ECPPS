#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <utility>

namespace ecpps::trace
{
     enum struct Mode : std::uint8_t
     {
          Off,
          Compact,
          Full,
     };
     struct Options
     {
          Mode mode = Mode::Compact;
          bool stalls = true;
          bool nodes = true;
     };
     Options& Settings(void) noexcept;

     struct Detail
     {
          const void* owner{};
          std::size_t position{};
          std::size_t line{};
          std::size_t column{};
          std::move_only_function<std::string(const void*, std::size_t, bool) const> describe{};
          std::string_view label{};
     };

     struct Scope;
     struct State
     {
          std::atomic<const Scope*> top{};
          std::atomic<Mode> mode = Mode::Compact;
          bool reporting{};
     };
     State& Active(void) noexcept;
     std::string Snapshot(void);
     std::string FailureTrace(void);
     void ClearFailure(void) noexcept;

     struct Scope
     {
          const Scope* parent{};
          std::string_view name{};
          Detail detail{};
          State* state{};
          int exceptions{};

          explicit Scope(std::string_view routine, Detail context = {}) noexcept : detail(std::move(context))
          {
               Enter(routine);
          }
          ~Scope(void)
          {
               if (state) Leave();
          }
          Scope(const Scope&) = delete;
          Scope& operator=(const Scope&) = delete;

     private:
          void Enter(std::string_view routine) noexcept;
          void Leave(void) const noexcept;
     };
} // namespace ecpps::trace
