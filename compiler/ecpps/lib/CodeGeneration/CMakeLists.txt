ecppsComponent(CodeGeneration
    AbstractNodes.cpp
    CodeEmitter.cpp
    Nodes.cpp
    PseudoAssembly.cpp
    virtualAllocator.cpp
)
ecppsHeaders(ecppsCodeGeneration CodeGeneration Execution Machine TypeSystem Parsing Shared Diagnostics Optimiser)
target_link_libraries(ecppsCodeGeneration PUBLIC ECPPS::Execution ECPPS::Optimiser)
