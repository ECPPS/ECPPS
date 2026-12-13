add_executable(ecpps src/cli/main.cpp)

# Libraries
add_library(parserlib)
add_library(typesystemlib)
add_library(backendlib)
add_library(libecpps)

# Dependencies
target_link_libraries(parserlib PRIVATE platformlib utilitieslib)
target_link_libraries(typesystemlib PRIVATE platformlib utilitieslib backendlib)
target_link_libraries(backendlib PRIVATE platformlib utilitieslib typesystemlib)
target_link_libraries(libecpps PRIVATE platformlib utilitieslib)

target_link_libraries(libecpps PUBLIC platformlib utilitieslib parserlib
		typesystemlib backendlib)

target_include_directories(parserlib PUBLIC src) # what?
target_include_directories(typesystemlib PUBLIC src)
target_include_directories(backendlib PUBLIC src)

target_include_directories(libecpps
		PUBLIC
		src
		../platformlib/include # this is dangerous af
		../utilitieslib/include/utilitieslib
)

# Sources
target_sources(parserlib PRIVATE
		src/Parsing/AST.cpp
		src/Parsing/AST.String.cpp
		src/Parsing/ASTContext.cpp
		src/Parsing/Preprocessor.cpp
		src/Parsing/SourceMap.cpp
		src/Parsing/Tokeniser.cpp
)

target_sources(backendlib PRIVATE
		src/CodeGeneration/Emitters/x86_64/operations/copy.cpp
		src/CodeGeneration/Emitters/x86_64/operations/arithmetics.cpp
		src/CodeGeneration/Emitters/x86_64/operations/controlFlow.cpp
		src/CodeGeneration/Emitters/x86_64/operations/stack.cpp
		src/CodeGeneration/Emitters/x86_64/operations/xchg.cpp
		src/CodeGeneration/Emitters/x86_64/operations/shifts.cpp
		src/CodeGeneration/Emitters/x86_64/operations/bitwiseMath.cpp
		src/CodeGeneration/Emitters/x86_64/operations/arithmeticNegation.cpp
		src/CodeGeneration/Emitters/x86_64/operations/movsx.cpp
		src/CodeGeneration/Emitters/x86_64/operations/movzx.cpp
		src/CodeGeneration/Emitters/x86_64/operations/call.cpp
		src/CodeGeneration/Emitters/x86_64/operations/functionAddress.cpp
		src/CodeGeneration/Emitters/x86_64/operations/lea.cpp
		src/CodeGeneration/Emitters/x86_64/operations/jmp.cpp
		src/CodeGeneration/Emitters/x86_64/operations/cmp.cpp
		src/CodeGeneration/Emitters/x86_64/operations/mul.cpp
		src/CodeGeneration/Emitters/x86_64/operations/div.cpp
		src/CodeGeneration/Emitters/x86_64/Opcodes.cpp
		src/CodeGeneration/Emitters/x86_64/x86_64.cpp
		src/CodeGeneration/CodeEmitter.cpp
		src/CodeGeneration/Nodes.cpp
		src/CodeGeneration/PseudoAssembly.cpp
		src/CodeGeneration/virtualAllocator.cpp
		src/CodeGeneration/AbstractNodes.cpp
		src/Machine/Vendor/aARM/ISA.cpp
		src/Machine/Vendor/ax86/ISA.cpp
		src/Machine/ABI.cpp
		src/Machine/Machine.cpp
		src/Machine/Mangling.cpp
		src/Machine/Encoders/InstructionEncoder.cpp
		src/Linker/CoffLinker.cpp
		src/Linker/ELFObjectLinker.cpp
		src/Linker/dllHelp.cpp
		src/Linker/Linker.cpp
		src/Linker/PE.cpp
		src/Linker/WindowsLinker.cpp
		src/Execution/IR.cpp
		src/Execution/IR.Expressions.cpp
		src/Execution/Diagnostics.cpp
		src/Execution/OverloadDiagnostics.cpp
		src/Execution/IR.Initialisation.cpp
		src/Execution/IR.Statements.cpp
		src/Execution/IR.Types.cpp
		src/Execution/IR.Classes.cpp
		src/Execution/IR.Lowering.cpp
		src/Execution/IR.Internal.cpp
		src/Execution/IR.Templates.cpp
		src/Execution/IR.Specialisations.cpp
		src/Execution/ClassInitialisation.cpp
		src/Execution/NodeBase.cpp
		src/Execution/Entities.cpp
		src/Execution/Context.cpp
		src/Execution/MemoryAccess.cpp
		src/Optimiser/selector.cpp
		src/Optimiser/passes/inline.cpp
		src/Optimiser/passes/deadCode.cpp

		src/Machine/Encoders/Backends/x86_64/Core/encoder.cpp
		src/Machine/Encoders/Backends/x86_64/Core/Instructions/Common/CommonOperations.cpp
		src/Machine/Encoders/Backends/x86_64/Core/Instructions/Common/MemoryOperations.cpp
		src/Machine/Encoders/Backends/x86_64/Core/Instructions/Fundamental/Copy.cpp
		src/Machine/Encoders/Backends/x86_64/Core/Instructions/Fundamental/CopyInteger.cpp
		src/Machine/Encoders/Backends/x86_64/Core/Instructions/Fundamental/SignExtend.cpp
		src/Machine/Encoders/Backends/x86_64/Core/Instructions/Fundamental/ZeroExtend.cpp
		src/Machine/Encoders/Backends/x86_64/Core/Instructions/Fundamental/CopyParameter.cpp
		src/Machine/Encoders/Backends/x86_64/Core/Instructions/Fundamental/PassArgument.cpp
		src/Machine/Encoders/Backends/x86_64/Core/Instructions/Fundamental/AddressOf.cpp
		src/Machine/Encoders/Backends/x86_64/Core/Instructions/Fundamental/LoadStringAddress.cpp
		src/Machine/Encoders/Backends/x86_64/Core/Instructions/Fundamental/LoadFunctionAddress.cpp
		src/Machine/Encoders/Backends/x86_64/Core/Instructions/Fundamental/Zero.cpp
		src/Machine/Encoders/Backends/x86_64/Core/Instructions/Fundamental/Indirect.cpp
		src/Machine/Encoders/Backends/x86_64/Core/Instructions/Arithmetic/Add.cpp
		src/Machine/Encoders/Backends/x86_64/Core/Instructions/Arithmetic/Sub.cpp
		src/Machine/Encoders/Backends/x86_64/Core/Instructions/Arithmetic/Shifts.cpp
		src/Machine/Encoders/Backends/x86_64/Core/Instructions/Arithmetic/BinaryOr.cpp
		src/Machine/Encoders/Backends/x86_64/Core/Instructions/Arithmetic/BinaryAnd.cpp
		src/Machine/Encoders/Backends/x86_64/Core/Instructions/Arithmetic/BinaryXor.cpp
		src/Machine/Encoders/Backends/x86_64/Core/Instructions/Arithmetic/BinaryComplement.cpp
		src/Machine/Encoders/Backends/x86_64/Core/Instructions/Arithmetic/ArithmeticNegation.cpp
		src/Machine/Encoders/Backends/x86_64/Core/Instructions/Arithmetic/Multiply.cpp
		src/Machine/Encoders/Backends/x86_64/Core/Instructions/Arithmetic/Divide.cpp
		src/Machine/Encoders/Backends/x86_64/Core/Instructions/ControlFlow/Return.cpp
		src/Machine/Encoders/Backends/x86_64/Core/Instructions/ControlFlow/Call.cpp
		src/Machine/Encoders/Backends/x86_64/Core/Instructions/ControlFlow/CallPlus.cpp
		src/Machine/Encoders/Backends/x86_64/Core/Instructions/ControlFlow/Jump.cpp
		src/Machine/Encoders/Backends/x86_64/Core/Instructions/ControlFlow/Label.cpp
		src/Machine/Encoders/Backends/x86_64/Core/Instructions/ControlFlow/Jcc.cpp
)

target_sources(typesystemlib PRIVATE
		src/TypeSystem/ArithmeticTypes.cpp
		src/TypeSystem/CompoundTypes.cpp
		src/TypeSystem/TypeBase.cpp
)

target_sources(libecpps PUBLIC
		src/Shared/BumpAllocator.cpp
		src/Shared/Config.cpp
		src/Shared/Diagnostics.cpp
		src/Shared/Error.cpp
		src/Shared/mimalloc.cpp
		src/Debugger/Debuggers/Win64.cpp
		src/Debugger/Debugger.cpp
		src/FileSystem/IncludeDirectory.cpp
		src/FileSystem/SourceScanner.cpp
)

target_link_libraries(ecpps PRIVATE libecpps) # no, we don't name libraries that way

# FIXME: this seems wrong
install(TARGETS ecpps RUNTIME DESTINATION bin COMPONENT compiler)
install(
    DIRECTORY "${PROJECT_SOURCE_DIR}/stdlib/include/"
    DESTINATION include
    COMPONENT compiler
    PATTERN ".clang-tidy" EXCLUDE
)
