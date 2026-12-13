cmake_minimum_required(VERSION 4.5+)
project(ECPPS LANGUAGES C CXX VERSION 0.1.0)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(ECPPS_BUILD_TESTING "Build the testing suite" OFF) #FIXME, updated name
option(ECPPS_USE_MIMALLOC "Use mimalloc allocator" ON) #FIXME, updated name

add_subdirectory(compiler)
add_subdirectory(stdlib)

if(ECPPS_BUILD_TESTING)
    enable_testing()
    add_subdirectory(testing)
endif()