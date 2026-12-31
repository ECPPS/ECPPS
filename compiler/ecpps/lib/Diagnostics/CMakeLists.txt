ecppsComponent(Diagnostics
    Diagnostics.cpp
    Error.cpp
)
ecppsHeaders(ecppsDiagnostics Diagnostics)
target_link_libraries(ecppsDiagnostics PUBLIC ECPPS::Platform)
