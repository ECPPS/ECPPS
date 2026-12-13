#include <utility>

static_assert(__is_same(decltype(std::move(*static_cast<int*>(nullptr))), int&&));
static_assert(__is_same(decltype(std::move(*static_cast<const int*>(nullptr))), const int&&));
static_assert(__is_same(decltype(std::forward<int&>(*static_cast<int*>(nullptr))), int&));
static_assert(__is_same(decltype(std::forward<int>(*static_cast<int*>(nullptr))), int&&));
static_assert(__is_same(decltype(std::exchange(*static_cast<int*>(nullptr), 1)), int));
static_assert(noexcept(std::exchange(*static_cast<int*>(nullptr), 1)));
