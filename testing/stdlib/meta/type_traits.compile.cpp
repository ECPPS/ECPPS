#include <type_traits>

static_assert(__is_same(std::remove_reference_t<int>, int));
static_assert(__is_same(std::remove_reference_t<int&>, int));
static_assert(__is_same(std::remove_reference_t<int&&>, int));
static_assert(__is_same(std::remove_reference_t<const int&>, const int));
static_assert(__is_same(std::remove_reference_t<volatile int&>, volatile int));
static_assert(__is_same(std::remove_reference_t<const volatile int&&>, const volatile int));
static_assert(__is_same(std::remove_reference_t<int*>, int*));
static_assert(__is_same(std::remove_reference_t<int (&)[3]>, int[3])); // NOLINT

static_assert(__is_same(std::remove_const_t<int>, int));
static_assert(__is_same(std::remove_const_t<const int>, int));
static_assert(__is_same(std::remove_const_t<volatile int>, volatile int));
static_assert(__is_same(std::remove_const_t<const volatile int>, volatile int));
static_assert(__is_same(std::remove_const_t<int*>, int*));
static_assert(__is_same(std::remove_const_t<const int*>, const int*));
static_assert(__is_same(std::remove_const_t<int* const>, int*));
static_assert(__is_same(std::remove_const_t<const int* const>, const int*));
static_assert(__is_same(std::remove_const_t<const int&>, const int&));
static_assert(__is_same(std::remove_const_t<const int&&>, const int&&));

static_assert(__is_same(std::remove_volatile_t<int>, int));
static_assert(__is_same(std::remove_volatile_t<volatile int>, int));
static_assert(__is_same(std::remove_volatile_t<const int>, const int));
static_assert(__is_same(std::remove_volatile_t<const volatile int>, const int));
static_assert(__is_same(std::remove_volatile_t<int*>, int*));
static_assert(__is_same(std::remove_volatile_t<volatile int*>, volatile int*));
static_assert(__is_same(std::remove_volatile_t<int* volatile>, int*));
static_assert(__is_same(std::remove_volatile_t<const int* volatile>, const int*));
static_assert(__is_same(std::remove_volatile_t<volatile int&>, volatile int&));

static_assert(__is_same(std::remove_cv_t<int>, int));
static_assert(__is_same(std::remove_cv_t<const int>, int));
static_assert(__is_same(std::remove_cv_t<volatile int>, int));
static_assert(__is_same(std::remove_cv_t<const volatile int>, int));
static_assert(__is_same(std::remove_cv_t<int*>, int*));
static_assert(__is_same(std::remove_cv_t<const int*>, const int*));
static_assert(__is_same(std::remove_cv_t<int* const>, int*));
static_assert(__is_same(std::remove_cv_t<int* volatile>, int*));
static_assert(__is_same(std::remove_cv_t<int* const volatile>, int*));
static_assert(__is_same(std::remove_cv_t<const int&>, const int&));

static_assert(__is_same(std::add_const_t<int>, const int));
static_assert(__is_same(std::add_const_t<const int>, const int));
static_assert(__is_same(std::add_const_t<volatile int>, const volatile int));
static_assert(__is_same(std::add_const_t<const volatile int>, const volatile int));
static_assert(__is_same(std::add_const_t<int&>, int&));
static_assert(__is_same(std::add_const_t<int&&>, int&&));
static_assert(__is_same(std::add_const_t<int*>, int* const));
static_assert(__is_same(std::add_const_t<const int*>, const int* const));
static_assert(__is_same(std::add_const_t<int(int)>, int(int)));

static_assert(__is_same(std::add_volatile_t<int>, volatile int));
static_assert(__is_same(std::add_volatile_t<const int>, const volatile int));
static_assert(__is_same(std::add_volatile_t<volatile int>, volatile int));
static_assert(__is_same(std::add_volatile_t<const volatile int>, const volatile int));
static_assert(__is_same(std::add_volatile_t<int&>, int&));
static_assert(__is_same(std::add_volatile_t<int&&>, int&&));
static_assert(__is_same(std::add_volatile_t<int*>, int* volatile));
static_assert(__is_same(std::add_volatile_t<const int*>, const int* volatile));
static_assert(__is_same(std::add_volatile_t<int(int)>, int(int)));

static_assert(__is_same(std::add_cv_t<int>, const volatile int));
static_assert(__is_same(std::add_cv_t<const int>, const volatile int));
static_assert(__is_same(std::add_cv_t<volatile int>, const volatile int));
static_assert(__is_same(std::add_cv_t<const volatile int>, const volatile int));
static_assert(__is_same(std::add_cv_t<int&>, int&));
static_assert(__is_same(std::add_cv_t<int&&>, int&&));
static_assert(__is_same(std::add_cv_t<int*>, int* const volatile));
static_assert(__is_same(std::add_cv_t<int(int)>, int(int)));

static_assert(__is_same(std::add_lvalue_reference_t<int>, int&));
static_assert(__is_same(std::add_lvalue_reference_t<const int>, const int&));
static_assert(__is_same(std::add_lvalue_reference_t<volatile int>, volatile int&));
static_assert(__is_same(std::add_lvalue_reference_t<const volatile int>, const volatile int&));
static_assert(__is_same(std::add_lvalue_reference_t<int&>, int&));
static_assert(__is_same(std::add_lvalue_reference_t<int&&>, int&));
static_assert(__is_same(std::add_lvalue_reference_t<void>, void));
static_assert(__is_same(std::add_lvalue_reference_t<const void>, const void));
static_assert(__is_same(std::add_lvalue_reference_t<volatile void>, volatile void));
static_assert(__is_same(std::add_lvalue_reference_t<const volatile void>, const volatile void));
static_assert(__is_same(std::add_lvalue_reference_t<int[3]>, int (&)[3])); // NOLINT
static_assert(__is_same(std::add_lvalue_reference_t<int(int)>, int (&)(int)));

static_assert(__is_same(std::add_rvalue_reference_t<int>, int&&));
static_assert(__is_same(std::add_rvalue_reference_t<const int>, const int&&));
static_assert(__is_same(std::add_rvalue_reference_t<volatile int>, volatile int&&));
static_assert(__is_same(std::add_rvalue_reference_t<const volatile int>, const volatile int&&));
static_assert(__is_same(std::add_rvalue_reference_t<int&>, int&));
static_assert(__is_same(std::add_rvalue_reference_t<int&&>, int&&));
static_assert(__is_same(std::add_rvalue_reference_t<void>, void));
static_assert(__is_same(std::add_rvalue_reference_t<const void>, const void));
static_assert(__is_same(std::add_rvalue_reference_t<volatile void>, volatile void));
static_assert(__is_same(std::add_rvalue_reference_t<const volatile void>, const volatile void));
static_assert(__is_same(std::add_rvalue_reference_t<int[3]>, int (&&)[3])); // NOLINT
static_assert(__is_same(std::add_rvalue_reference_t<int(int)>, int (&&)(int)));

static_assert(__is_same(std::remove_extent_t<int>, int));
static_assert(__is_same(std::remove_extent_t<int[3]>, int));                               // NOLINT
static_assert(__is_same(std::remove_extent_t<int[]>, int));                                // NOLINT
static_assert(__is_same(std::remove_extent_t<int[2][3]>, int[3]));                         // NOLINT
static_assert(__is_same(std::remove_extent_t<int[][3]>, int[3]));                          // NOLINT
static_assert(__is_same(std::remove_extent_t<const int[3]>, const int));                   // NOLINT
static_assert(__is_same(std::remove_extent_t<volatile int[3]>, volatile int));             // NOLINT
static_assert(__is_same(std::remove_extent_t<const volatile int[3]>, const volatile int)); // NOLINT
static_assert(__is_same(std::remove_extent_t<int*>, int*));
static_assert(__is_same(std::remove_extent_t<int (&)[3]>, int (&)[3])); // NOLINT

static_assert(__is_same(std::remove_all_extents_t<int>, int));
static_assert(__is_same(std::remove_all_extents_t<int[3]>, int));                     // NOLINT
static_assert(__is_same(std::remove_all_extents_t<int[]>, int));                      // NOLINT
static_assert(__is_same(std::remove_all_extents_t<int[2][3]>, int));                  // NOLINT
static_assert(__is_same(std::remove_all_extents_t<int[][3]>, int));                   // NOLINT
static_assert(__is_same(std::remove_all_extents_t<int[2][3][4]>, int));               // NOLINT
static_assert(__is_same(std::remove_all_extents_t<const int[2][3]>, const int));      // NOLINT
static_assert(__is_same(std::remove_all_extents_t<volatile int[][3]>, volatile int)); // NOLINT
static_assert(__is_same(std::remove_all_extents_t<int*>, int*));
static_assert(__is_same(std::remove_all_extents_t<int (&)[3]>, int (&)[3])); // NOLINT

static_assert(__is_same(std::remove_cvref_t<int>, int));
static_assert(__is_same(std::remove_cvref_t<const int>, int));
static_assert(__is_same(std::remove_cvref_t<volatile int>, int));
static_assert(__is_same(std::remove_cvref_t<const volatile int>, int));
static_assert(__is_same(std::remove_cvref_t<int&>, int));
static_assert(__is_same(std::remove_cvref_t<const int&>, int));
static_assert(__is_same(std::remove_cvref_t<volatile int&>, int));
static_assert(__is_same(std::remove_cvref_t<const volatile int&>, int));
static_assert(__is_same(std::remove_cvref_t<int&&>, int));
static_assert(__is_same(std::remove_cvref_t<const int&&>, int));
static_assert(__is_same(std::remove_cvref_t<volatile int&&>, int));
static_assert(__is_same(std::remove_cvref_t<const volatile int&&>, int));
static_assert(__is_same(std::remove_cvref_t<const int*>, const int*));
static_assert(__is_same(std::remove_cvref_t<const int* const>, const int*));

static_assert(__is_same(std::type_identity_t<int>, int));
static_assert(__is_same(std::type_identity_t<const int>, const int));
static_assert(__is_same(std::type_identity_t<volatile int>, volatile int));
static_assert(__is_same(std::type_identity_t<const volatile int>, const volatile int));
static_assert(__is_same(std::type_identity_t<int&>, int&));
static_assert(__is_same(std::type_identity_t<int&&>, int&&));
static_assert(__is_same(std::type_identity_t<int[3]>, int[3])); // NOLINT
static_assert(__is_same(std::type_identity_t<int(int)>, int(int)));

static_assert(std::integral_constant<int, 42>::value == 42);
static_assert(__is_same(std::integral_constant<int, 42>::value_type, int));
static_assert(__is_same(std::integral_constant<int, 42>::type, std::integral_constant<int, 42>));
static_assert(std::integral_constant<int, 42>{}() == 42);
static_assert(static_cast<int>(std::integral_constant<int, 42>{}) == 42);
static_assert(std::bool_constant<true>::value);
static_assert(!std::bool_constant<false>::value);
static_assert(std::true_type::value);
static_assert(!std::false_type::value);

static_assert(std::is_same_v<int, int>);
static_assert(!std::is_same_v<int, const int>);
static_assert(!std::is_same_v<int, int&>);
static_assert(!std::is_same_v<int, long>);
static_assert(std::is_same<void, void>::value); // NOLINT

static_assert(__is_same(std::conditional_t<true, int, double>, int));
static_assert(__is_same(std::conditional_t<false, int, double>, double));
static_assert(__is_same(std::conditional_t<true, const int&, void>, const int&));

static_assert(std::conjunction_v<>);
static_assert(std::conjunction_v<std::true_type>);
static_assert(!std::conjunction_v<std::false_type>);
static_assert(std::conjunction_v<std::true_type, std::true_type, std::true_type>);
static_assert(!std::conjunction_v<std::true_type, std::false_type, std::true_type>);

static_assert(!std::disjunction_v<>);
static_assert(std::disjunction_v<std::true_type>);
static_assert(!std::disjunction_v<std::false_type>);
static_assert(std::disjunction_v<std::false_type, std::true_type, std::false_type>);
static_assert(!std::disjunction_v<std::false_type, std::false_type>);

static_assert(std::negation_v<std::false_type>);
static_assert(!std::negation_v<std::true_type>);

static_assert(std::is_void_v<void>);
static_assert(std::is_void_v<const void>);
static_assert(std::is_void_v<volatile void>);
static_assert(std::is_void_v<const volatile void>);
static_assert(!std::is_void_v<void*>);
static_assert(!std::is_void_v<int>);

static_assert(std::is_null_pointer_v<decltype(nullptr)>);
static_assert(std::is_null_pointer_v<const decltype(nullptr)>);
static_assert(std::is_null_pointer_v<volatile decltype(nullptr)>);
static_assert(std::is_null_pointer_v<const volatile decltype(nullptr)>);
static_assert(!std::is_null_pointer_v<void*>);
static_assert(!std::is_null_pointer_v<int>);

static_assert(std::is_integral_v<bool>);
static_assert(std::is_integral_v<char>);
static_assert(std::is_integral_v<signed char>);
static_assert(std::is_integral_v<unsigned char>);
static_assert(std::is_integral_v<wchar_t>);
static_assert(std::is_integral_v<char16_t>);
static_assert(std::is_integral_v<char32_t>);
static_assert(std::is_integral_v<short>);
static_assert(std::is_integral_v<unsigned short>);
static_assert(std::is_integral_v<int>);
static_assert(std::is_integral_v<unsigned int>);
static_assert(std::is_integral_v<long>);
static_assert(std::is_integral_v<unsigned long>);
static_assert(std::is_integral_v<long long>);
static_assert(std::is_integral_v<unsigned long long>);
static_assert(std::is_integral_v<const int>);
static_assert(std::is_integral_v<volatile unsigned long>);
static_assert(!std::is_integral_v<float>);
static_assert(!std::is_integral_v<double>);
static_assert(!std::is_integral_v<int*>);
static_assert(!std::is_integral_v<int&>);
static_assert(!std::is_integral_v<void>);

static_assert(std::is_floating_point_v<float>);
static_assert(std::is_floating_point_v<double>);
static_assert(std::is_floating_point_v<long double>);
static_assert(std::is_floating_point_v<const float>);
static_assert(std::is_floating_point_v<volatile double>);
static_assert(std::is_floating_point_v<const volatile long double>);
static_assert(!std::is_floating_point_v<int>);
static_assert(!std::is_floating_point_v<float*>);
static_assert(!std::is_floating_point_v<double&>);

static_assert(!std::is_array_v<int>);
static_assert(std::is_array_v<int[3]>);            // NOLINT
static_assert(std::is_array_v<int[]>);             // NOLINT
static_assert(std::is_array_v<const int[2][3]>);   // NOLINT
static_assert(std::is_array_v<volatile int[][3]>); // NOLINT
static_assert(!std::is_array_v<int*>);
static_assert(!std::is_array_v<int (&)[3]>); // NOLINT

static_assert(std::is_pointer_v<int*>);
static_assert(std::is_pointer_v<const int*>);
static_assert(std::is_pointer_v<int* const>);
static_assert(std::is_pointer_v<int* volatile>);
static_assert(std::is_pointer_v<const int* const volatile>);
static_assert(std::is_pointer_v<void*>);
static_assert(std::is_pointer_v<int (*)(int)>);
static_assert(!std::is_pointer_v<int>);
static_assert(!std::is_pointer_v<int&>);
static_assert(!std::is_pointer_v<int[3]>); // NOLINT
static_assert(!std::is_pointer_v<decltype(nullptr)>);

static_assert(std::is_lvalue_reference_v<int&>);
static_assert(std::is_lvalue_reference_v<const int&>);
static_assert(!std::is_lvalue_reference_v<int&&>);
static_assert(!std::is_lvalue_reference_v<int>);

static_assert(std::is_rvalue_reference_v<int&&>);
static_assert(std::is_rvalue_reference_v<const int&&>);
static_assert(!std::is_rvalue_reference_v<int&>);
static_assert(!std::is_rvalue_reference_v<int>);

static_assert(std::is_reference_v<int&>);
static_assert(std::is_reference_v<int&&>);
static_assert(std::is_reference_v<const volatile int&>);
static_assert(!std::is_reference_v<int>);
static_assert(!std::is_reference_v<int*>);

static_assert(!std::is_const_v<int>);
static_assert(std::is_const_v<const int>);
static_assert(!std::is_const_v<volatile int>);
static_assert(std::is_const_v<const volatile int>);
static_assert(!std::is_const_v<const int*>);
static_assert(std::is_const_v<int* const>);
static_assert(!std::is_const_v<const int&>);

static_assert(__is_same(std::remove_pointer_t<int>, int));
static_assert(__is_same(std::remove_pointer_t<int*>, int));
static_assert(__is_same(std::remove_pointer_t<const int*>, const int));
static_assert(__is_same(std::remove_pointer_t<int* const>, int));
static_assert(__is_same(std::remove_pointer_t<int* volatile>, int));
static_assert(__is_same(std::remove_pointer_t<const int* const volatile>, const int));
static_assert(__is_same(std::remove_pointer_t<int**>, int*));
static_assert(__is_same(std::remove_pointer_t<int*&>, int*&));

static_assert(__is_same(std::add_pointer_t<int>, int*));
static_assert(__is_same(std::add_pointer_t<const int>, const int*));
static_assert(__is_same(std::add_pointer_t<int&>, int*));
static_assert(__is_same(std::add_pointer_t<int&&>, int*));
static_assert(__is_same(std::add_pointer_t<void>, void*));
static_assert(__is_same(std::add_pointer_t<const void>, const void*));
// TODO: static_assert(__is_same(std::add_pointer_t<int(int) const>, int(int) const));

static_assert(std::is_function_v<int(int)>);
static_assert(std::is_function_v<void(...)>);
static_assert(std::is_function_v<int(int) const>);
static_assert(std::is_function_v<int(int) & noexcept>);
static_assert(!std::is_function_v<int (*)(int)>);
static_assert(!std::is_function_v<int (&)(int)>);
static_assert(!std::is_function_v<int>);
static_assert(!std::is_function_v<void>);
