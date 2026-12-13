add_library(platformlib)

target_sources(platformlib PUBLIC src/identify.cpp src/platformlib.cpp)

target_include_directories(platformlib PUBLIC include)
target_link_libraries(platformlib PRIVATE utilitieslib)
