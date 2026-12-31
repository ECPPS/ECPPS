#pragma once

#include <algorithm>
#include <concepts>
#include <cstddef>
#include <functional>
#include <iterator>
#include <memory>
#include <ranges>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vector>
#include <version>

namespace ecpps::detail
{
     template <typename F, typename... A>
     concept LValueInvocable = std::invocable<F&, A...>;

     void ForEachIndexed(std::ranges::sized_range auto&& range,
                         LValueInvocable<std::ranges::range_size_t<decltype(range)>,
                                         std::ranges::range_reference_t<decltype(range)>> auto&& callable)
     {
          std::ranges::for_each(std::forward<decltype(range)>(range) | std::views::enumerate,
                                [&](auto&& indexedValue)
                                {
                                     std::apply(callable, std::forward<decltype(indexedValue)>(indexedValue));
                                });
     }

     template <std::ranges::input_range Range> void AppendRange(auto& container, Range&& range)
     {
#if !defined(__cpp_lib_containers_ranges) || __cpp_lib_containers_ranges < 202202L
          container.insert(container.end(), std::ranges::begin(range), std::ranges::end(range));
#else
          container.append_range(std::forward<Range>(range));
#endif
     }

     template <std::ranges::input_range Range> [[nodiscard]] auto MaterialiseVector(Range&& range)
     {
#if !defined(__cpp_lib_ranges_to_container) || __cpp_lib_ranges_to_container < 202202L ||                              \
     (defined(__clang__) && defined(_GLIBCXX_RELEASE) && _GLIBCXX_RELEASE < 15)
          using Value = std::ranges::range_value_t<Range>;
          std::vector<Value> values;
          if constexpr (std::ranges::sized_range<Range>) values.reserve(std::ranges::size(range));
          for (auto&& value : range) values.emplace_back(std::forward<decltype(value)>(value));
          return values;
#else
          return std::ranges::to<std::vector>(std::forward<Range>(range));
#endif
     }

     struct ToVectorAdaptor
     {
          template <std::ranges::input_range Range> friend auto operator|(Range&& range, ToVectorAdaptor /*unused*/)
          {
               return MaterialiseVector(std::forward<Range>(range));
          }
     };

     inline constexpr ToVectorAdaptor ToVector{};

     constexpr void ForEachWhile(LValueInvocable auto condition, LValueInvocable auto step)
          requires std::convertible_to<std::invoke_result_t<decltype(condition)&>, bool>
     {
          struct Iterator
          {
               using difference_type [[maybe_unused]] = std::ptrdiff_t;

               decltype(condition)* conditionPointer{};
               decltype(step)* stepPointer{};
               bool isActive{};

               constexpr bool operator*() const noexcept
               {
                    return isActive;
               }

               constexpr Iterator& operator++()
               {
                    std::invoke(*stepPointer);
                    isActive = static_cast<bool>(std::invoke(*conditionPointer));
                    return *this;
               }

               constexpr void operator++(int)
               {
                    ++*this;
               }

               constexpr bool operator==([[maybe_unused]] std::default_sentinel_t sentinel) const noexcept
               {
                    return !isActive;
               }
          };

          auto iterator =
               Iterator{std::addressof(condition), std::addressof(step), static_cast<bool>(std::invoke(condition))};
          std::ranges::advance(iterator, std::default_sentinel);
     }
} // namespace ecpps::detail
