# Source sets
set(PARSING_SOURCES
    "${CMAKE_CURRENT_SOURCE_DIR}/src/Parsing/AST.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/Parsing/AST.String.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/Parsing/ASTContext.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/Parsing/Preprocessor.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/Parsing/SourceMap.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/Parsing/Tokeniser.cpp"
)

set(TYPESYSTEM_SOURCES
    "${CMAKE_CURRENT_SOURCE_DIR}/src/TypeSystem/ArithmeticTypes.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/TypeSystem/CompoundTypes.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/TypeSystem/TypeBase.cpp"
)

set(BACKEND_SOURCES
    "${CMAKE_CURRENT_SOURCE_DIR}/src/CodeGeneration/Emitters/x86_64/operations/copy.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/CodeGeneration/Emitters/x86_64/operations/arithmetics.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/CodeGeneration/Emitters/x86_64/operations/controlFlow.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/CodeGeneration/Emitters/x86_64/operations/stack.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/CodeGeneration/Emitters/x86_64/operations/xchg.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/CodeGeneration/Emitters/x86_64/operations/shifts.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/CodeGeneration/Emitters/x86_64/operations/bitwiseMath.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/CodeGeneration/Emitters/x86_64/operations/arithmeticNegation.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/CodeGeneration/Emitters/x86_64/operations/movsx.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/CodeGeneration/Emitters/x86_64/operations/movzx.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/CodeGeneration/Emitters/x86_64/operations/call.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/CodeGeneration/Emitters/x86_64/operations/functionAddress.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/CodeGeneration/Emitters/x86_64/operations/lea.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/CodeGeneration/Emitters/x86_64/operations/jmp.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/CodeGeneration/Emitters/x86_64/operations/cmp.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/CodeGeneration/Emitters/x86_64/operations/mul.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/CodeGeneration/Emitters/x86_64/operations/div.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/CodeGeneration/Emitters/x86_64/Opcodes.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/CodeGeneration/Emitters/x86_64/x86_64.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/CodeGeneration/CodeEmitter.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/CodeGeneration/Nodes.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/CodeGeneration/PseudoAssembly.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/CodeGeneration/virtualAllocator.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/CodeGeneration/AbstractNodes.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/Machine/Vendor/aARM/ISA.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/Machine/Vendor/ax86/ISA.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/Machine/ABI.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/Machine/Machine.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/Machine/Mangling.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/Machine/Encoders/InstructionEncoder.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/Linker/CoffLinker.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/Linker/ELFObjectLinker.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/Linker/dllHelp.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/Linker/Linker.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/Linker/PE.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/Linker/WindowsLinker.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/Execution/IR.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/Execution/IR.Expressions.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/Execution/Calls/Direct.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/Execution/Calls/FunctionAddress.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/Execution/Calls/Members.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/Execution/Expressions/Allocation.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/Execution/Expressions/Operators.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/Execution/Diagnostics.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/Execution/OverloadDiagnostics.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/Execution/IR.Initialisation.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/Execution/IR.Statements.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/Execution/IR.Types.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/Execution/IR.Classes.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/Execution/IR.Lowering.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/Execution/IR.Internal.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/Execution/IR.Templates.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/Execution/TemplateChecker.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/Execution/TemplateChecker.Expressions.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/Execution/IR.Specialisations.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/Execution/ClassInitialisation.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/Execution/NodeBase.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/Execution/Entities.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/Execution/Context.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/Execution/MemoryAccess.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/Optimiser/selector.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/Optimiser/passes/inline.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/Optimiser/passes/deadCode.cpp"
)
include(src/Machine/Encoders/Backends/sources.cmake)

set(SHARED_SOURCES
    "${CMAKE_CURRENT_SOURCE_DIR}/src/Shared/BumpAllocator.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/Shared/Config.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/Shared/Diagnostics.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/Shared/Error.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/Shared/mimalloc.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/Debugger/Debuggers/Win64.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/Debugger/Debugger.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/FileSystem/IncludeDirectory.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/FileSystem/SourceScanner.cpp"
)

# Libraries

add_library(parserlib STATIC)
add_library(typesystemlib STATIC)
add_library(backendlib STATIC)
add_library(libecpps STATIC)

set_target_properties(parserlib PROPERTIES CXX_STANDARD 23)
set_target_properties(typesystemlib PROPERTIES CXX_STANDARD 23)
set_target_properties(backendlib PROPERTIES CXX_STANDARD 23)
set_target_properties(libecpps PROPERTIES CXX_STANDARD 23)

# Dependencies

target_link_libraries(parserlib PRIVATE ecpps_defaults platformlib utilitieslib)
target_link_libraries(typesystemlib PRIVATE ecpps_defaults platformlib utilitieslib backendlib)
target_link_libraries(backendlib PRIVATE ecpps_defaults platformlib utilitieslib typesystemlib)
target_link_libraries(libecpps PRIVATE ecpps_defaults platformlib utilitieslib)
if(MSVC)
    target_compile_options(backendlib PRIVATE /bigobj)
elseif(WIN32 AND CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(backendlib PRIVATE -Wa,-mbig-obj)
endif()
if (LINUX)
    target_link_libraries(libecpps PRIVATE stdc++exp)
endif()

target_link_libraries(libecpps PUBLIC platformlib utilitieslib parserlib
                      typesystemlib backendlib)

target_include_directories(parserlib PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src")

target_include_directories(typesystemlib PUBLIC
                           "${CMAKE_CURRENT_SOURCE_DIR}/src")

target_include_directories(backendlib PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src")

target_include_directories(libecpps
    PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}/src"
        "../platformlib/include"
        "../utilitieslib/include/utilitieslib"
)

# PCH
target_precompile_headers(parserlib PRIVATE
                          "${CMAKE_CURRENT_SOURCE_DIR}/src/Shared/pch.h"
)
target_precompile_headers(backendlib PRIVATE
                          "${CMAKE_CURRENT_SOURCE_DIR}/src/Shared/pch.h"
)
target_precompile_headers(typesystemlib PRIVATE
                          "${CMAKE_CURRENT_SOURCE_DIR}/src/Shared/pch.h"
)
target_precompile_headers(libecpps PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src/Shared/pch.h"
)

# Sources

target_sources(parserlib PRIVATE ${PARSING_SOURCES})
target_sources(backendlib PRIVATE ${BACKEND_SOURCES})
target_sources(typesystemlib PRIVATE ${TYPESYSTEM_SOURCES})
target_sources(libecpps PUBLIC ${SHARED_SOURCES})
