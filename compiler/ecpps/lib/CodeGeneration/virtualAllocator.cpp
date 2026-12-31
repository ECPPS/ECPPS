#include <unordered_map>
#include <CodeGeneration/Nodes.h>
#include <CodeGeneration/PseudoAssembly.h>
#include <Diagnostics/Diagnostics.h>

using ecpps::codegen::ParsingContext;

ParsingContext::ParsingContext(ecpps::abi::ABI& abi) : abi(&abi)
{
}
