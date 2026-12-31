#pragma once
#include <cstddef>
#include <string_view>

namespace ecpps::detail
{
     [[nodiscard]] std::size_t DamerauLevenshteinDistance(std::string_view string1, std::string_view string2,
                                                          std::size_t maximumDistance);
}
