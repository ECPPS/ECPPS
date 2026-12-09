#pragma once
#include <algorithm>
#include <format>
#include <functional>
#include <limits>
#include <ranges>
#include <span>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>
#include "../Execution/NodeBase.h"
#include "../Parsing/SourceMap.h"
#include "AbstractNodes.h"
#include "Execution/Operations.h"
#include "Machine/Encoders/API/Target.h"
#include "Shared/Config.h"
#include "Shared/Diagnostics.h"
#include "Shared/Error.h"

namespace ecpps::codegen
{
     using Byte = char8_t;
     struct ByteView
     {
          std::size_t begin{};
          std::size_t end{};

          [[nodiscard]] constexpr std::size_t Size(void) const noexcept
          {
               return this->end - this->begin;
          }
          [[nodiscard]] constexpr bool operator==(const ByteView& other) const noexcept
          {
               return this->Size() == other.Size() && this->begin == other.begin;
          }
     };
} // namespace ecpps::codegen

template <> struct std::hash<ecpps::codegen::ByteView>
{
     std::size_t operator()(const ecpps::codegen::ByteView& view) const noexcept
     {
          return view.begin ^ (view.end << 1uz);
     }
};

namespace ecpps::ir
{
     struct FunctionScope;
}

namespace ecpps::codegen
{
     extern std::unordered_map<std::string, std::string> g_functionImports;
     enum struct ValueProperty : std::uint8_t
     {
          None = 0,
          Integer = 1u << 0u,
          Floating = 1u << 1u,
          Pointer = 1u << 2u,
          Aggregate = 1u << 3u,
          Array = 1u << 4u,

          Signed = 1u << 5u,
     };
     constexpr bool operator&(const ValueProperty left, const ValueProperty right)
     {
          return (std::to_underlying(left) & std::to_underlying(right)) != 0;
     }
     constexpr ValueProperty operator|(const ValueProperty left, const ValueProperty right)
     {
          return static_cast<ValueProperty>(std::to_underlying(left) | std::to_underlying(right));
     }

     struct AllocationDescriptor
     {
          using Type = ir::abstract::AllocationClass;

          std::size_t width;
          Type type;
     };
     struct VirtualNotFoundError : std::logic_error
     {
          explicit VirtualNotFoundError(std::logic_error error) : logic_error(std::move(error))
          {
          }
     };
     struct AllocationMap
     {
          using Index = std::size_t;
          static constexpr Index InvalidIndex = std::numeric_limits<Index>::max();

          [[nodiscard]] Index EmplaceAllocate(Index ssaIndex, Index width, AllocationDescriptor::Type type)
          {
               const Index virtualIndex = _descriptorArray.size();

               _descriptorArray.emplace_back(AllocationDescriptor{.width = width, .type = type});

               _ssaByVirtual.push_back(InvalidIndex);
               _isSyntheticVirtual.push_back(false);

               if (ssaIndex >= _descriptorArrayWindow.size()) _descriptorArrayWindow.resize(ssaIndex + 1, InvalidIndex);

               runtime_assert(_descriptorArrayWindow[ssaIndex] == InvalidIndex, "SSA register is already allocated");

               _descriptorArrayWindow[ssaIndex] = virtualIndex;
               _ssaByVirtual[virtualIndex] = ssaIndex;

               return virtualIndex;
          }

          [[nodiscard]] Index EmplaceAllocateSynthetic(Index width, AllocationDescriptor::Type type)
          {
               const Index virtualIndex = _descriptorArray.size();
               _descriptorArray.emplace_back(AllocationDescriptor{.width = width, .type = type});
               _ssaByVirtual.push_back(InvalidIndex);
               _isSyntheticVirtual.push_back(true);
               return virtualIndex;
          }

          [[nodiscard]] Index FindVirtualBySSA(Index ssaIndex) const
          {
               if (ssaIndex >= _descriptorArrayWindow.size())
                    throw VirtualNotFoundError(std::logic_error(std::format("Invalid SSA index: {}", ssaIndex)));

               const auto virtualIndex = _descriptorArrayWindow[ssaIndex];

               if (virtualIndex == InvalidIndex)
                    throw VirtualNotFoundError(
                         std::logic_error(std::format("SSA index {} is not allocated", ssaIndex)));

               return virtualIndex;
          }

          [[nodiscard]] Index FindSSAByVirtual(Index virtualIndex) const
          {
               if (virtualIndex >= _ssaByVirtual.size() || _ssaByVirtual[virtualIndex] == InvalidIndex)
                    throw VirtualNotFoundError(
                         std::logic_error(std::format("Virtual index {} is not allocated", virtualIndex)));

               return _ssaByVirtual[virtualIndex];
          }

          [[nodiscard]] AllocationDescriptor& GetDescriptorFromSSA(Index ssaIndex)
          {
               return GetDescriptorFromVirtual(FindVirtualBySSA(ssaIndex));
          }

          [[nodiscard]] const AllocationDescriptor& GetDescriptorFromSSA(Index ssaIndex) const
          {
               return GetDescriptorFromVirtual(FindVirtualBySSA(ssaIndex));
          }

          [[nodiscard]] AllocationDescriptor& GetDescriptorFromVirtual(Index virtualIndex)
          {
               if (virtualIndex >= _descriptorArray.size() ||
                   (_ssaByVirtual[virtualIndex] == InvalidIndex && !_isSyntheticVirtual[virtualIndex]))
                    throw TracedException(std::format("Invalid virtual index {}", virtualIndex));

               return _descriptorArray[virtualIndex];
          }

          [[nodiscard]] const AllocationDescriptor& GetDescriptorFromVirtual(Index virtualIndex) const
          {
               if (virtualIndex >= _descriptorArray.size() ||
                   (_ssaByVirtual[virtualIndex] == InvalidIndex && !_isSyntheticVirtual[virtualIndex]))
                    throw TracedException(std::format("Invalid virtual index {}", virtualIndex));

               return _descriptorArray[virtualIndex];
          }

          void ReleaseSSA(Index ssaIndex)
          {
               runtime_assert(ssaIndex < _descriptorArrayWindow.size(), "invalid ssa register");

               const auto virtualIndex = std::exchange(_descriptorArrayWindow[ssaIndex], InvalidIndex);

               if (virtualIndex == InvalidIndex) return;

               runtime_assert(virtualIndex < _descriptorArray.size(), "invalid virtual index");

               _ssaByVirtual[virtualIndex] = InvalidIndex;
          }

     private:
          std::vector<Index> _descriptorArrayWindow{};
          std::vector<AllocationDescriptor> _descriptorArray{};
          std::vector<Index> _ssaByVirtual{};
          std::vector<bool> _isSyntheticVirtual{};
     };

     struct AssemblyContext;
     struct ParsingContext
     {
          std::vector<ir::abstract::VirtualInstruction> instructions;
          ecpps::abi::ABI* abi{};
          std::vector<ecpps::diagnostics::DiagnosticsMessage> diagnostics{};
          abi::api::Target* target{};
          AllocationMap virtualRegisterAllocationMap;
          std::vector<const ir::FunctionScope*> functionUsageTable{};
          AssemblyContext* assembly{};
          const ir::FunctionScope* currentScope{};
          std::optional<std::size_t> aggregateReturnBufferVirtual{};
          std::size_t CallFunctionIndex(const ir::FunctionScope* contextPointer);

          void ParseNode(const ir::NodeBase* node);

          void ParseAllocateNode(const ir::AllocationNode& node);
          void ParseReturnNode(const ir::SSAReturnNode& node);
          void ParseStoreNode(const ir::SSAStoreNode& node);
          void ParseIndirectStoreNode(const ir::SSAIndirectStoreNode& node);
          void ParseStoreIntNode(const ir::SSAStoreIntegerNode& node);
          void ParseArrayStoreNode(const ir::SSAArrayStoreNode& node);
          void ParseAddNode(const ir::SSAAddNode& node);
          void ParseSubNode(const ir::SSASubNode& node);
          void ParseLeftShiftNode(const ir::SSALeftShiftNode& node);
          void ParseRightShiftNode(const ir::SSARightShiftNode& node);
          void ParseBinOrNode(const ir::SSABinOrNode& node);
          void ParseBinAndNode(const ir::SSABinAndNode& node);
          void ParseBinXorNode(const ir::SSABinXorNode& node);
          void ParseBitwiseNotNode(const ir::SSABitwiseNotNode& node);
          void ParseMultiplicationNode(const ir::SSAMulNode& node);
          void ParseDivisionNode(const ir::SSADivNode& node);
          void ParseArithmeticNegationNode(const ir::SSAArithmeticNegationNode& node);
          void ParseConvertNode(const ir::SSAConvertNode& node);
          void ParseLoadNode(const ir::SSALoadNode& node);
          void ParseIntNode(const ir::SSAImmNode& node);
          void ParseCallNode(const ir::SSACallNode& node);
          void ParseParameterStoreNode(const ir::ParameterNode& node);
          void ParsePointerConvertNode(const ir::SSAPointerConvertNode& node);
          void ParsePointerConvertNode(const ir::SSAPointerConvertFromDecayNode& node);
          void ParseAddressOfNode(const ir::SSAAddressOfNode& node);
          void ParseFunctionAddressNode(const ir::SSAFunctionAddressNode& node);
          void ParseLabelNode(const ir::SSALabelNode& node);
          void ParseGotoNode(const ir::SSAGotoNode& node);
          void ParseDereferenceNode(const ir::SSADerefNode& node);

          std::unordered_map<std::string, std::size_t> labelIds{};
          std::unordered_map<std::size_t, const ir::SSAGotoNode*> gotoReferences{};
          std::unordered_set<std::size_t> definedLabels{};
          std::size_t nextLabelId{};

          [[nodiscard]] std::size_t NewLabel(void) noexcept
          {
               return this->nextLabelId++;
          }
          [[nodiscard]] std::size_t LabelId(const std::string& name);
          void PlaceLabel(std::size_t id);
          void EmitJump(std::size_t id);
          void EmitCompareAndJump(ir::abstract::ConditionCode cc, ir::abstract::VirtualRegister lhs,
                                  ir::abstract::VirtualRegister rhs, std::size_t id);
          void FinaliseControlFlow(bool optimiseDeadJumps);

          explicit ParsingContext(ecpps::abi::ABI& abi);

     private:
          void DereferenceSSA(std::size_t ssaIndex);
          [[nodiscard]] std::size_t AllocateVirtual(std::size_t ssaIndex, std::size_t width,
                                                    AllocationDescriptor::Type type);
          [[nodiscard]] std::size_t AllocateSyntheticVirtual(std::size_t width, std::size_t alignment,
                                                             AllocationDescriptor::Type type);

          void ParseCompareNode(const ir::SSACompareNode& node);
          void ParseBranchNode(const ir::SSABranchNode& node);

          struct PendingCompare
          {
               std::size_t resultSsa{};
               std::size_t lhsSsa{};
               std::size_t rhsSsa{};
               std::size_t lhsVirtual{};
               std::size_t rhsVirtual{};
               ir::abstract::ConditionCode cc{};
          };
          std::optional<PendingCompare> _pendingCompare{};
     };

     struct AssemblyContext
     {
          struct alignas(std::uint64_t) StringEntry
          {
               std::uint32_t length{};
               std::uint32_t offset{};
          };

          explicit AssemblyContext(CompilerConfig& config) : _config(std::ref(config))
          {
          }
          AssemblyContext(const AssemblyContext&) = delete;
          AssemblyContext(AssemblyContext&&) = delete;
          AssemblyContext& operator=(const AssemblyContext&) = delete;
          AssemblyContext& operator=(AssemblyContext&&) = delete;

          [[nodiscard]] StringIndex AddString(std::span<const Byte> value)
          {
               switch (_config.get().stringPooling)
               {
               case StringPooling::None: return AppendNew(value);

               case StringPooling::Exact:
               {
                    const auto [first, last] = this->_contentLookup.equal_range(HashBytes(value));
                    for (auto iterator = first; iterator != last; ++iterator)
                    {
                         const auto& entry = this->_stringTable[iterator->second];
                         if (entry.length != value.size()) continue;
                         if (std::equal(value.begin(), value.end(), this->_arena.begin() + entry.offset))
                              return {.indexInTable = iterator->second, .offset = 0};
                    }

                    return AppendNew(value);
               }

               case StringPooling::Substring:
               {
                    std::basic_string_view<Byte> probe{value.data(), value.size()};

                    for (const auto& [view, index] : _exactLookup)
                    {
                         if (view.Size() >= probe.size())
                         {
                              if (const auto position =
                                       std::basic_string_view<Byte>{this->_arena.data() + view.begin, view.Size()}.find(
                                            probe);
                                  position != std::basic_string_view<Byte>::npos)
                              {
                                   return {.indexInTable = index, .offset = static_cast<std::uint32_t>(position)};
                              }
                         }
                    }

                    return AppendNew(value);
               }
               }

               std::unreachable();
          }

          [[nodiscard]] std::basic_string_view<Byte> GetString(StringIndex index) const noexcept
          {
               const auto& entry = _stringTable[index.indexInTable];
               return {this->_arena.data() + entry.offset + index.offset, entry.length};
          }

          [[nodiscard]] std::size_t GetStringOffset(StringIndex index) const noexcept
          {
               const auto& entry = _stringTable[index.indexInTable];
               return entry.offset + index.offset;
          }
          [[nodiscard]] const auto& GetStringSection(void) const noexcept
          {
               return this->_arena;
          }

     private:
          static std::uint32_t ReserveNextStringEntry(void) noexcept;

          [[nodiscard]] static std::size_t HashBytes(std::span<const Byte> value) noexcept
          {
               std::size_t hash = value.size();
               for (const Byte byte : value)
                    hash ^= static_cast<std::size_t>(byte) + 0x9e3779b9U + (hash << 6U) + (hash >> 2U);
               return hash;
          }

          [[nodiscard]] StringIndex AppendNew(std::span<const Byte> value)
          {
               const std::size_t contentHash = HashBytes(value);
               const std::uint32_t offset = static_cast<std::uint32_t>(_arena.size());

               _arena.insert(_arena.end(), value.begin(), value.end());
               _arena.push_back(Byte{0});

               const std::uint32_t index = static_cast<std::uint32_t>(_stringTable.size());

               _stringTable.emplace_back(static_cast<std::uint32_t>(value.size()), offset);

               ByteView view{.begin = offset, .end = value.size()};
               _exactLookup.emplace(view, index);
               _contentLookup.emplace(contentHash, index);

               return {.indexInTable = index, .offset = 0};
          }

          std::vector<Byte> _arena;
          std::vector<StringEntry> _stringTable;

          std::unordered_map<ByteView, std::uint32_t, std::hash<ByteView>, std::equal_to<>> _exactLookup;
          std::unordered_multimap<std::size_t, std::uint32_t> _contentLookup;

          std::reference_wrapper<CompilerConfig> _config;
     };

     void Compile(AssemblyContext& context, CompilerConfig& config, SourceFile& source,
                  const std::vector<ir::NodePointer>& intermediateRepresentation, ecpps::abi::api::Target* target);
} // namespace ecpps::codegen
