add_custom_target(test_stdlib)

function(add_stdlib_test kind source)
    string(MAKE_C_IDENTIFIER "test_stdlib_${source}" target)
    if(kind STREQUAL "STATIC")
        add_library(${target} OBJECT EXCLUDE_FROM_ALL "${source}")
    elseif(kind STREQUAL "RUNTIME")
        add_executable(${target} EXCLUDE_FROM_ALL "${source}")
    else()
        message(FATAL_ERROR "Unknown stdlib test kind: ${kind}")
    endif()

    target_link_libraries(${target} PRIVATE stdlib-rt stdlib-crtStartup)
    if(MSVC)
        set_property(SOURCE "${source}" APPEND PROPERTY COMPILE_OPTIONS /X)
    elseif(CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
        set_property(SOURCE "${source}" APPEND PROPERTY COMPILE_OPTIONS -nostdinc++)
    endif()
    add_dependencies(test_stdlib ${target})
    set_property(TARGET test_stdlib APPEND_STRING PROPERTY TEST_MANIFEST "${kind} ${source}\n")
endfunction()

# well-known
add_stdlib_test(STATIC test.config.cpp)
add_stdlib_test(RUNTIME test.runtime.cpp)

# meta
add_stdlib_test(STATIC meta/type_traits.compile.cpp)

# utility
add_stdlib_test(STATIC utility/as_const.compile.cpp)
add_stdlib_test(STATIC utility/forward_move_exchange.compile.cpp)
add_stdlib_test(RUNTIME utility/utility.runtime.cpp)

file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/tests.txt"
    CONTENT "$<TARGET_PROPERTY:test_stdlib,TEST_MANIFEST>")
