ecppsComponent(Debugger
    Debugger.cpp
    Debuggers/Win64.cpp
)
ecppsHeaders(ecppsDebugger Debugger Machine Shared)
target_link_libraries(ecppsDebugger PUBLIC ECPPS::Shared)
if(WIN32)
    target_link_libraries(ecppsDebugger PRIVATE dbghelp)
endif()
