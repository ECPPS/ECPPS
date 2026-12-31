add_library(platformlib)
add_library(ECPPS::Platform ALIAS platformlib)

target_sources(platformlib PRIVATE src/identify.cpp src/platformlib.cpp)

target_include_directories(platformlib PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:include>)
target_link_libraries(platformlib PRIVATE ECPPS::Utilities)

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
