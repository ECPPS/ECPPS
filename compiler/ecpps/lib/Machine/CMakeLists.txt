ecppsComponent(Machine
    ABI.cpp
    Machine.cpp
    Mangling.cpp
    Vendor/aARM/ISA.cpp
    Vendor/ax86/ISA.cpp
)
ecppsHeaders(ecppsMachine Machine TypeSystem Execution Parsing Shared Diagnostics CodeGeneration)
target_link_libraries(ecppsMachine PUBLIC ECPPS::Shared ECPPS::Diagnostics)

if(NOT BUILD_SHARED_LIBS)
    target_link_libraries(ecppsMachine PRIVATE ECPPS::TypeSystem)
endif()
