add_executable(ecpps main.cpp)
target_link_libraries(ecpps PRIVATE ECPPS::ECPPS)
target_include_directories(ecpps PRIVATE "${ecppsInclude}/ecpps")
