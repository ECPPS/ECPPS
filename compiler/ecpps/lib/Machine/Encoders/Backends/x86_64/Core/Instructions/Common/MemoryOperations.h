#pragma once

#include <CodeGeneration/AbstractNodes.h>
#include <Diagnostics/Diagnostics.h>
#include <ecpps/utilitieslib/RuntimeAssert.h>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <unordered_set>
#include <utility>
#include <vector>
#include "Backends/x86_64/Core/encoder.h"

namespace ecpps::abi::encoders::x8664
{
     [[nodiscard]] std::size_t NextSyntheticLabel(void) noexcept;
     [[nodiscard]] ir::abstract::VirtualRegister NextScratchOwner(void) noexcept;

     class ScratchRegister
     {
     public:
          explicit ScratchRegister(PhysicalRegisterAllocator& allocator)
              : _allocator(&allocator), _owner(NextScratchOwner()), _register(allocator.Allocate(_owner))
          {
          }

          [[nodiscard]] static ScratchRegister Take(PhysicalRegisterAllocator& allocator,
                                                    const ir::abstract::VirtualRegister from)
          {
               const auto colour = allocator.ColourOf(from);
               runtime_assert(colour.has_value(), "Cannot take over a register that holds no physical colour");
               if (!colour.has_value())
                    throw TracedException("Cannot take over a register that holds no physical colour");

               const auto owner = NextScratchOwner();
               allocator.Reassign(from, owner);
               return ScratchRegister{allocator, owner, *colour};
          }

          ScratchRegister(const ScratchRegister&) = delete;
          ScratchRegister& operator=(const ScratchRegister&) = delete;
          ScratchRegister& operator=(ScratchRegister&&) = delete;
          ScratchRegister(ScratchRegister&& other) noexcept
              : _allocator(std::exchange(other._allocator, nullptr)), _owner(other._owner), _register(other._register)
          {
          }
          ~ScratchRegister()
          {
               if (this->_allocator != nullptr) this->_allocator->Free(this->_owner);
          }

          [[nodiscard]] RegisterIndex Register(void) const noexcept
          {
               return this->_register;
          }
          [[nodiscard]] RegisterOperand AsOperand(void) const noexcept
          {
               return RegisterOperand{this->_register};
          }

          void Commit(const ir::abstract::VirtualRegister newOwner)
          {
               runtime_assert(this->_allocator != nullptr, "Scratch register was already committed or moved from");
               this->_allocator->Reassign(this->_owner, newOwner);
               this->_allocator = nullptr;
          }

     private:
          ScratchRegister(PhysicalRegisterAllocator& allocator, const ir::abstract::VirtualRegister owner,
                          const RegisterIndex reg)
              : _allocator(&allocator), _owner(owner), _register(reg)
          {
          }

          PhysicalRegisterAllocator* _allocator;
          ir::abstract::VirtualRegister _owner;
          RegisterIndex _register;
     };

     class ScopedRegisterLocks
     {
     public:
          explicit ScopedRegisterLocks(std::unordered_set<RegisterIndex>& lockedRegisters) noexcept
              : _lockedRegisters(&lockedRegisters)
          {
          }

          ScopedRegisterLocks(const ScopedRegisterLocks&) = delete;
          ScopedRegisterLocks& operator=(const ScopedRegisterLocks&) = delete;
          ScopedRegisterLocks(ScopedRegisterLocks&&) = delete;
          ScopedRegisterLocks& operator=(ScopedRegisterLocks&&) = delete;

          ~ScopedRegisterLocks(void)
          {
               if (this->_isSecondInserted) this->_lockedRegisters->erase(this->_second);
               if (this->_isFirstInserted) this->_lockedRegisters->erase(this->_first);
          }

          void Acquire(const RegisterIndex first, const RegisterIndex second)
          {
               this->_first = first;
               this->_isFirstInserted = this->_lockedRegisters->insert(first).second;
               this->_second = second;
               this->_isSecondInserted = this->_lockedRegisters->insert(second).second;
          }

     private:
          std::unordered_set<RegisterIndex>* _lockedRegisters; // TODO: nonnull pointer
          RegisterIndex _first{};
          RegisterIndex _second{};
          bool _isFirstInserted{};
          bool _isSecondInserted{};
     };

     struct MemoryChunk
     {
          std::size_t offset{};
          Width width{}; // NOLINT(bugprone-invalid-enum-default-initialization)
     };

     [[nodiscard]] constexpr Width ChunkWidth(const std::size_t bytes) noexcept
     {
          return bytes >= 8 ? Width::W64 : bytes >= 4 ? Width::W32 : bytes >= 2 ? Width::W16 : Width::W8;
     }

     [[nodiscard]] inline std::vector<MemoryChunk> PlanTail(const std::size_t begin, const std::size_t size)
     {
          runtime_assert(begin <= size, "Tail begins after the end of the block");

          std::vector<MemoryChunk> chunks{};
          auto offset = begin;
          while (size - offset >= 8)
          {
               chunks.push_back({.offset = offset, .width = Width::W64});
               offset += 8;
          }

          const auto remaining = size - offset;
          if (remaining == 0) return chunks;

          if (size >= 8)
          {
               chunks.push_back({.offset = size - 8, .width = Width::W64});
               return chunks;
          }

          runtime_assert(begin == 0, "Blocks smaller than 8 bytes must be planned from offset 0");
          const auto chunk = std::bit_floor(remaining);
          chunks.push_back({.offset = 0, .width = ChunkWidth(chunk)});
          if (chunk != remaining) chunks.push_back({.offset = remaining - chunk, .width = ChunkWidth(chunk)});
          return chunks;
     }

     enum struct BlockStrategy : std::uint8_t
     {
          UnrolledMoves,
          GprLoop,
          RepMovs,    // TODO: Implement at some point
          SimdChunks, // TODO: Implement at some point
     };

     [[nodiscard]] constexpr bool IsStrategyAvailable(const BlockStrategy strategy) noexcept
     {
          // TODO: Decide by the optimiser
          switch (strategy)
          {
          case BlockStrategy::UnrolledMoves:
          case BlockStrategy::GprLoop: return true;
          case BlockStrategy::RepMovs:
          case BlockStrategy::SimdChunks: return false;
          }
          std::unreachable();
     }

     [[nodiscard]] constexpr BlockStrategy SelectBlockStrategy(const std::size_t size,
                                                               const std::size_t inlineLimit) noexcept
     {
          constexpr std::size_t gprLoopMinimum = 16; // loop body is 16 bytes; below this, unrolling is 2 moves anyway
          constexpr std::size_t simdMinimum = 64;
          constexpr std::size_t repMinimum = 256;

          if (size < gprLoopMinimum || size <= inlineLimit) return BlockStrategy::UnrolledMoves;
          if (IsStrategyAvailable(BlockStrategy::SimdChunks) && size >= simdMinimum) return BlockStrategy::SimdChunks;
          if (IsStrategyAvailable(BlockStrategy::RepMovs) && size >= repMinimum) return BlockStrategy::RepMovs;
          return BlockStrategy::GprLoop;
     }
} // namespace ecpps::abi::encoders::x8664
