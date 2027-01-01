#pragma once

#include <ecpps/Diagnostics/Diagnostics.h>
#include <format>
#include <string_view>

namespace ecpps::trace
{
     struct ProgressGuard
     {
          std::size_t previous = static_cast<std::size_t>(-1);
          void Check(std::size_t position, std::string_view routine)
          {
               if (!ecpps::trace::Settings().stalls) return;
               if (position == previous)
                    ecpps::IssueICE(std::format("{} made no progress at token {}", routine, position));
               previous = position;
          }
     };

     struct ProductionGuard
     {
          static inline thread_local const ProductionGuard* top{};
          const ProductionGuard* parent = top;
          const void* parser;
          std::string_view name;
          std::size_t position;

          ProductionGuard(const void* owner, std::string_view routine, std::size_t cursor)
              : parser(owner), name(routine), position(cursor)
          {
               if (!ecpps::trace::Settings().stalls) return;
               const auto* ancestor = parent;
               while (ancestor && ancestor->parser == parser && ancestor->position == cursor)
               {
                    if (ancestor->name == name)
                         ecpps::IssueICE(std::format("recursive {} made no progress at token {}", name, cursor));
                    ancestor = ancestor->parent;
               }

               top = this;
          }
          ~ProductionGuard(void)
          {
               top = parent;
          }
          ProductionGuard(const ProductionGuard&) = delete;
          ProductionGuard& operator=(const ProductionGuard&) = delete;
     };
} // namespace ecpps::trace
