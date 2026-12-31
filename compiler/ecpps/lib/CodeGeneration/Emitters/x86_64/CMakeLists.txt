ecppsComponent(Emitter::x86_64
    Factory.cpp
    Opcodes.cpp
    operations/arithmeticNegation.cpp
    operations/arithmetics.cpp
    operations/bitwiseMath.cpp
    operations/call.cpp
    operations/cmp.cpp
    operations/controlFlow.cpp
    operations/copy.cpp
    operations/div.cpp
    operations/functionAddress.cpp
    operations/jmp.cpp
    operations/lea.cpp
    operations/movsx.cpp
    operations/movzx.cpp
    operations/mul.cpp
    operations/shifts.cpp
    operations/stack.cpp
    operations/xchg.cpp
    x86_64.cpp
)
ecppsHeaders(ecppsEmitterx86_64 Machine Execution CodeGeneration TypeSystem Parsing Shared Diagnostics)
target_link_libraries(ecppsEmitterx86_64 PUBLIC ECPPS::CodeGeneration ECPPS::Encoder::x86_64)
ecppsPrivateHeaders(ecppsEmitterx86_64 "${CMAKE_CURRENT_SOURCE_DIR}/../.."
    Emitters/x86_64/Opcodes.h
    Emitters/x86_64/operations/operations.h
    Emitters/x86_64/x86_64.h
)
target_include_directories(ecppsEmitterx86_64 PRIVATE "$<TARGET_PROPERTY:ecppsEncoderx86_64,ECPPS_PRIVATE_HEADERS>")
