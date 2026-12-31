ecppsComponent(Parser
    AST.String.cpp
    AST.cpp
    ASTContext.cpp
    Preprocessor.cpp
    SourceMap.cpp
    Tokeniser.cpp
)
ecppsHeaders(ecppsParser Parsing FileSystem Machine TypeSystem Execution Shared Diagnostics CodeGeneration)
target_link_libraries(ecppsParser PUBLIC ECPPS::Machine ECPPS::FileSystem ECPPS::Shared ECPPS::Diagnostics)
