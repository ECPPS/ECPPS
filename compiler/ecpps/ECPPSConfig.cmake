include("${CMAKE_CURRENT_LIST_DIR}/ECPPSLibraries.cmake")
if(NOT TARGET ECPPS::ECPPS)
    add_library(ECPPS::ECPPS ALIAS ECPPSPrivate::ecppsCore)
endif()
