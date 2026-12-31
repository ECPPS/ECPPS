set(ECPPS_TARGETS_TO_BUILD "ALL" CACHE STRING "Semicolon-separated target architectures")
set(architectures ${ECPPS_TARGETS_TO_BUILD})
if(architectures STREQUAL "ALL")
    set(architectures x86_64)
endif()
foreach(arch IN LISTS architectures)
    if(NOT arch STREQUAL "x86_64")
        message(FATAL_ERROR "Unsupported ECPPS architecture '${arch}'. Supported: x86_64")
    endif()
endforeach()

set(ecppsInclude "${CMAKE_CURRENT_SOURCE_DIR}/include")
add_subdirectory(lib)
add_subdirectory(tools/ecpps)

install(TARGETS ecpps RUNTIME DESTINATION bin COMPONENT compiler)
# Keep the compiler's standard headers off the host C++ compiler's include path.
install(DIRECTORY "${PROJECT_SOURCE_DIR}/stdlib/include/" DESTINATION lib/ecpps/include COMPONENT compiler
    PATTERN ".clang-tidy" EXCLUDE)
install(DIRECTORY include/ecpps ../platformlib/include/ecpps ../utilitieslib/include/ecpps DESTINATION include)
install(TARGETS ecppsCore ${components} platformlib utilitieslib EXPORT ECPPSLibraries
    RUNTIME DESTINATION bin LIBRARY DESTINATION lib ARCHIVE DESTINATION lib)
install(EXPORT ECPPSLibraries NAMESPACE ECPPSPrivate:: DESTINATION lib/cmake/ECPPS)
install(FILES ECPPSConfig.cmake DESTINATION lib/cmake/ECPPS)
