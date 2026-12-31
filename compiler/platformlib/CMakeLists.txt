add_library(platformlib)

target_sources(platformlib PUBLIC src/identify.cpp src/platformlib.cpp)

target_include_directories(platformlib PUBLIC include)
target_link_libraries(platformlib PRIVATE utilitieslib)

include(CheckCXXSourceCompiles)
check_cxx_source_compiles("
    #include <version>
    #ifndef _LIBCPP_VERSION
    #error Not libc++
    #endif
    int main() {}
" usesLibCpp)

target_compile_definitions(platformlib
    PUBLIC ECPPS_VERSION="${PROJECT_VERSION}"
           ECPPS_HAS_STD_STACKTRACE=$<NOT:$<BOOL:${usesLibCpp}>>
    PRIVATE ECPPS_HOST_PLATFORM="${CMAKE_SYSTEM_NAME} ${CMAKE_SYSTEM_PROCESSOR}")
target_sources(platformlib PRIVATE src/Console.cpp src/StackTrace.cpp)
if(WIN32)
    target_sources(platformlib PRIVATE src/StackTraceWindows.cpp)
    target_link_libraries(platformlib PRIVATE dbghelp)
elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    target_sources(platformlib PRIVATE src/StackTraceLinux.cpp)
    target_link_libraries(platformlib PRIVATE ${CMAKE_DL_LIBS})
    if(NOT usesLibCpp)
        target_link_libraries(platformlib PUBLIC stdc++exp)
    endif()
endif()
