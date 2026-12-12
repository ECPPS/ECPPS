add_custom_target(test_stdlib)

function(add_stdlib_test kind source)
    string(MAKE_C_IDENTIFIER "test_stdlib_${source}" target)
    if(kind STREQUAL "STATIC")
        add_library(${target} OBJECT "${source}")
    elseif(kind STREQUAL "RUNTIME")
        add_executable(${target} "${source}")
    else()
        message(FATAL_ERROR "Unknown stdlib test kind: ${kind}")
    endif()

    target_link_libraries(${target} PRIVATE stdlib-rt stdlib-crtStartup)
    if(MSVC)
        target_compile_options(${target} PRIVATE /X)
    elseif(CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
        target_compile_options(${target} PRIVATE -nostdinc++)
    endif()
    add_dependencies(test_stdlib ${target})
    set_property(TARGET test_stdlib APPEND_STRING PROPERTY TEST_MANIFEST "${kind} ${source}\n")
endfunction()

add_stdlib_test(STATIC test.config.cpp)
add_stdlib_test(RUNTIME test.runtime.cpp)

file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/tests.txt"
    CONTENT "$<TARGET_PROPERTY:test_stdlib,TEST_MANIFEST>")
