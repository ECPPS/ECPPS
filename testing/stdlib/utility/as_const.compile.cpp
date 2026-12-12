#include <utility>

static_assert(__is_same(decltype(std::as_const(*static_cast<int*>(nullptr))), const int&));
static_assert(__is_same(decltype(std::as_const(*static_cast<const int*>(nullptr))), const int&));
static_assert(__is_same(decltype(std::as_const(*static_cast<volatile int*>(nullptr))), const volatile int&));
static_assert(__is_same(decltype(std::as_const(*static_cast<int (*)[2]>(nullptr))), const int (&)[2])); // NOLINT

struct Noncopyable
{
     Noncopyable(const Noncopyable&) = delete;
};

static_assert(__is_same(decltype(std::as_const(*static_cast<Noncopyable*>(nullptr))), const Noncopyable&));
static_assert(noexcept(std::as_const(*static_cast<int*>(nullptr))));
