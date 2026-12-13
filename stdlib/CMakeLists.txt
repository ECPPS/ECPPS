add_library(stdlib-rt runtime/dllmain.cpp)

add_library(stdlib-crtStartup crtStartup/crtmain.cpp)
target_include_directories(stdlib-rt SYSTEM PUBLIC include)
target_include_directories(stdlib-crtStartup SYSTEM PUBLIC include)
