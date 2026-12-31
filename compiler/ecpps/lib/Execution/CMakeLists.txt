ecppsComponent(Execution
    Calls/Direct.cpp
    Calls/FunctionAddress.cpp
    Calls/Members.cpp
    ClassInitialisation.cpp
    Context.cpp
    Diagnostics.cpp
    Expressions/Allocation.cpp
    Expressions/Operators.cpp
    IR.Classes.cpp
    IR.Expressions.cpp
    IR.Initialisation.cpp
    IR.Internal.cpp
    IR.Lowering.cpp
    IR.Specialisations.cpp
    IR.Statements.cpp
    IR.Templates.cpp
    IR.Types.cpp
    IR.cpp
    MemoryAccess.cpp
    NodeBase.cpp
    OverloadDiagnostics.cpp
    TemplateChecker.Expressions.cpp
    TemplateChecker.cpp
)
ecppsHeaders(ecppsExecution Execution Machine TypeSystem Parsing Shared Diagnostics CodeGeneration)
target_link_libraries(ecppsExecution PUBLIC ECPPS::Parser ECPPS::TypeSystem ECPPS::Machine ECPPS::Shared ECPPS::Diagnostics)
ecppsPrivateHeaders(ecppsExecution "${CMAKE_CURRENT_SOURCE_DIR}" IR.Internal.h)
