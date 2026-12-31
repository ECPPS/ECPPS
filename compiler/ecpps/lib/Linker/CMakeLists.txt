ecppsComponent(Linker
    CoffLinker.cpp
    ELFObjectLinker.cpp
    Linker.cpp
    PE.cpp
    WindowsLinker.cpp
    dllHelp.cpp
)
ecppsHeaders(ecppsLinker Linker CodeGeneration Execution Machine TypeSystem Parsing Shared Diagnostics)
target_link_libraries(ecppsLinker PUBLIC ECPPS::CodeGeneration)
