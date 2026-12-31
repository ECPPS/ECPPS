add_executable(ecpps src/cli/main.cpp)

# Libraries
add_library(ecppsParser)
add_library(ecppsTypesystem)
add_library(ecppsBackend)
add_library(ecppsCore)
add_library(ECPPS::Parser ALIAS ecppsParser)
add_library(ECPPS::TypeSystem ALIAS ecppsTypesystem)
add_library(ECPPS::Backend ALIAS ecppsBackend)
add_library(ECPPS::ECPPS ALIAS ecppsCore)

# Dependencies
target_link_libraries(ECPPS::Parser PRIVATE platformlib utilitieslib)
target_link_libraries(ECPPS::TypeSystem PRIVATE platformlib utilitieslib ECPPS::Backend)
target_link_libraries(ECPPS::Backend PRIVATE platformlib utilitieslib ECPPS::TypeSystem)
target_link_libraries(ECPPS::ECPPS PRIVATE platformlib utilitieslib)

target_link_libraries(ECPPS::ECPPS PUBLIC platformlib utilitieslib ECPPS::Parser ECPPS::TypeSystem ECPPS::Backend)

target_include_directories(ECPPS::Parser PUBLIC src) # what?
target_include_directories(ECPPS::TypeSystem PUBLIC src)
target_include_directories(ECPPS::Backend PUBLIC src)
target_include_directories(ECPPS::ECPPS PUBLIC src)

# Sources
target_sources(ECPPS::Parser PRIVATE
		src/Parsing/AST.cpp
		src/Parsing/AST.String.cpp
		src/Parsing/ASTContext.cpp
		src/Parsing/Preprocessor.cpp
		src/Parsing/SourceMap.cpp
		src/Parsing/Tokeniser.cpp
)

target_sources(ECPPS::Backend PRIVATE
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
        src/Execution/Calls/Direct.cpp
        src/Execution/Calls/FunctionAddress.cpp
        src/Execution/Calls/Members.cpp
        src/Execution/Expressions/Allocation.cpp
        src/Execution/Expressions/Operators.cpp
		src/Execution/Diagnostics.cpp
		src/Execution/OverloadDiagnostics.cpp
		src/Execution/IR.Initialisation.cpp
		src/Execution/IR.Statements.cpp
		src/Execution/IR.Types.cpp
		src/Execution/IR.Classes.cpp
		src/Execution/IR.Lowering.cpp
		src/Execution/IR.Internal.cpp
		src/Execution/IR.Templates.cpp
        src/Execution/TemplateChecker.cpp
        src/Execution/TemplateChecker.Expressions.cpp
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

target_sources(ECPPS::TypeSystem PRIVATE
		src/TypeSystem/ArithmeticTypes.cpp
		src/TypeSystem/CompoundTypes.cpp
		src/TypeSystem/TypeBase.cpp
)

target_sources(ECPPS::ECPPS PUBLIC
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

target_link_libraries(ecpps PRIVATE ECPPS::ECPPS)

# FIXME: this seems wrong
install(TARGETS ecpps RUNTIME DESTINATION bin COMPONENT compiler)
install(
    DIRECTORY "${PROJECT_SOURCE_DIR}/stdlib/include/"
    DESTINATION include
    COMPONENT compiler
    PATTERN ".clang-tidy" EXCLUDE
)
