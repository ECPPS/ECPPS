#include <CodeGeneration/Nodes.h>
#include <CodeGeneration/PseudoAssembly.h>
#include <Diagnostics/Diagnostics.h>
#include <unordered_map>

using ecpps::codegen::ParsingContext;

ParsingContext::ParsingContext(ecpps::abi::ABI& abi) : abi(&abi)
{
}
