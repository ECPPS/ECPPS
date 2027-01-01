add_library(utilitieslib src/SBOVector.cpp src/RuntimeAssert.cpp src/Trace.cpp)
add_library(ECPPS::Utilities ALIAS utilitieslib)

target_include_directories(utilitieslib PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:include>)