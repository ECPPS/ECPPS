include(FetchContent)
FetchContent_Declare(Catch2
    GIT_REPOSITORY https://github.com/catchorg/Catch2.git
    GIT_TAG 2b60af89e23d28eefc081bc930831ee9d45ea58b # v3.8.1
    EXCLUDE_FROM_ALL)
FetchContent_MakeAvailable(Catch2)

get_target_property(compilerRoot ecppsCore SOURCE_DIR)
function(addCompilerTest target source label)
    add_executable(${target} ${source})
    target_link_libraries(${target} PRIVATE ECPPS::ECPPS Catch2::Catch2WithMain)
    target_include_directories(${target} PRIVATE
        "${compilerRoot}/../include/ecpps" "${CMAKE_CURRENT_SOURCE_DIR}/fixtures")
    target_precompile_headers(${target} PRIVATE "${compilerRoot}/Shared/pch.h")
    add_test(NAME ${target} COMMAND ${target})
    set_tests_properties(${target} PROPERTIES LABELS ${label} TIMEOUT 180)
    if(ECPPS_ENABLE_COVERAGE)
        set_tests_properties(${target} PROPERTIES
            ENVIRONMENT "LLVM_PROFILE_FILE=${CMAKE_BINARY_DIR}/profiles/%p.profraw")
    endif()
endfunction()

if(ECPPS_ENABLE_COVERAGE)
    file(MAKE_DIRECTORY "${CMAKE_BINARY_DIR}/profiles")
endif()

addCompilerTest(test_bump_allocator                tests/unit/utilities/test_bump_allocator.cpp    unit)
addCompilerTest(test_include_directory             tests/unit/test_include_directory.cpp            unit)
addCompilerTest(test_config                        tests/unit/test_config.cpp                       unit)
addCompilerTest(test_diagnostics                   tests/unit/test_diagnostics.cpp                  unit)
addCompilerTest(test_type_comparison               tests/unit/typesystem/test_type_comparison.cpp  unit)
addCompilerTest(test_arithmetic_types              tests/unit/typesystem/test_arithmetic_types.cpp unit)
addCompilerTest(test_x86_64_opcodes                tests/unit/test_x86_64_opcodes.cpp              unit)
addCompilerTest(test_elf_object_linker             tests/unit/test_elf_object_linker.cpp           unit)
addCompilerTest(test_range_compat                  tests/unit/test_range_compat.cpp                unit)
addCompilerTest(test_unit_preprocessing_tokens     tests/unit/parsing/test_pp_tokens.cpp           unit)
addCompilerTest(test_unit_tokens                   tests/unit/parsing/test_tokens.cpp              unit)
addCompilerTest(test_unit_ast                      tests/unit/parsing/test_ast.cpp                 unit)
addCompilerTest(test_unit_sbo_vector               tests/unit/utilities/test_sbo_vector.cpp       unit)
addCompilerTest(test_unit_ir_overload_resolution   tests/unit/execution/test_ir_overload_resolution.cpp unit)
addCompilerTest(test_unit_ir_classes               tests/unit/execution/test_ir_classes.cpp       unit)
addCompilerTest(test_unit_ir_codegen               tests/unit/execution/test_ir_codegen.cpp       unit)
addCompilerTest(test_unit_ir_control_flow          tests/unit/execution/test_ir_control_flow.cpp  unit)

addCompilerTest(test_tokeniser_to_ast              tests/integration/test_tokeniser_to_ast.cpp     integration)
addCompilerTest(test_integration_tokens            tests/integration/test_tokeniser.cpp            integration)

addCompilerTest(test_e2e_comprehensive             tests/e2e/test_comprehensive.cpp                e2e)

addCompilerTest(test_pointer_arithmetic_regression tests/regression/test_pointer_arithmetic.cpp    regression)

foreach(target IN ITEMS test_unit_ir_codegen test_unit_ir_classes test_unit_ir_overload_resolution test_x86_64_opcodes)
    target_include_directories(${target} PRIVATE "$<TARGET_PROPERTY:ecppsEncoderx86_64,ECPPS_PRIVATE_HEADERS>")
endforeach()
foreach(target IN ITEMS test_unit_ir_codegen test_x86_64_opcodes)
    target_include_directories(${target} PRIVATE "$<TARGET_PROPERTY:ecppsEmitterx86_64,ECPPS_PRIVATE_HEADERS>")
endforeach()
target_include_directories(test_unit_ir_overload_resolution PRIVATE "$<TARGET_PROPERTY:ecppsExecution,ECPPS_PRIVATE_HEADERS>")

find_package(Python3 COMPONENTS Interpreter REQUIRED)
add_executable(ice_probe tests/ice_probe.cpp)
target_link_libraries(ice_probe PRIVATE ECPPS::ECPPS)
target_include_directories(ice_probe PRIVATE "${compilerRoot}/../include/ecpps")
add_test(NAME test_ice COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_ice.py"
         "$<TARGET_FILE:ecpps>" "$<TARGET_FILE:ice_probe>")
set_tests_properties(test_ice PROPERTIES LABELS integration TIMEOUT 180)
add_test(NAME test_ice_scopes COMMAND "${Python3_EXECUTABLE}" "${PROJECT_SOURCE_DIR}/scripts/check-trace.py"
         "$<TARGET_FILE:ecpps>")
set_tests_properties(test_ice_scopes PROPERTIES LABELS integration TIMEOUT 180)
