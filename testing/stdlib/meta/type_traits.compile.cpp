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
