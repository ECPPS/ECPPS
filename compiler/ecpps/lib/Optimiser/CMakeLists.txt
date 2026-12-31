ecppsComponent(Optimiser
    passes/deadCode.cpp
    passes/inline.cpp
    selector.cpp
)
ecppsHeaders(ecppsOptimiser Optimiser Execution Machine TypeSystem Parsing Shared Diagnostics CodeGeneration)
target_link_libraries(ecppsOptimiser PUBLIC ECPPS::Execution)
