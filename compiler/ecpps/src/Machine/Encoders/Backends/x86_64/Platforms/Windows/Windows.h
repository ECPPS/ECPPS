#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <utility>
#include "Machine/ABI.h"
#include "Machine/Encoders/API/Platform.h"
#include "Machine/Encoders/API/SDK.h"
#include "Machine/Encoders/Backends/Shared/Windows.h"
#include "Machine/Encoders/Backends/x86_64/Core/encoder.h"
#include "Shared/Diagnostics.h"

namespace ecpps::abi::encoders::x8664
{
     struct WindowsPlatform : shared::WindowsPlatformBase
     {
          [[nodiscard]] std::span<const std::string_view> AbiMacroNames(void) const noexcept final
          {
               static constexpr std::array macros =
                    std::to_array({std::string_view{"_WIN64"}, std::string_view{"_M_X64"}});
               return macros;
          }

          explicit WindowsPlatform(api::SDKBase* currentSdk) : WindowsPlatformBase(currentSdk)
          {
          }
          [[nodiscard]] std::size_t StackAlignment(void) const noexcept final
          {
               return 16;
          }
          [[nodiscard]] std::size_t InitialStackReserve(void) const noexcept final
          {
               return 32;
          }
          [[nodiscard]] std::size_t IntegerParameterRegisterCount(void) const noexcept final
          {
               return 4;
          }
          [[nodiscard]] std::size_t IntegerParameterRegisterIndex(std::size_t reg) const final
          {
               switch (reg)
               {
               case 0: return std::to_underlying(RegisterIndex::Rcx);
               case 1: return std::to_underlying(RegisterIndex::Rdx);
               case 2: return std::to_underlying(RegisterIndex::R8);
               case 3: return std::to_underlying(RegisterIndex::R9);
               default: break;
               }
               throw TracedException(std::format("Invalid parameter register: passed {}", reg));
          }
          [[nodiscard]] std::uint32_t CalleeSavedRegisterMask(void) const noexcept final
          {
               return MaskOf(RegisterIndex::Rbx) | MaskOf(RegisterIndex::Rbp) | MaskOf(RegisterIndex::Rsi) |
                      MaskOf(RegisterIndex::Rdi) | MaskOf(RegisterIndex::R12) | MaskOf(RegisterIndex::R13) |
                      MaskOf(RegisterIndex::R14) | MaskOf(RegisterIndex::R15);
          }
          void PrepareABI(void) final
          {
               ecpps::abi::ABI::Current().importPrefix = "__imp_";
          }
          [[nodiscard]] std::uint8_t ThisPointerRegisterIndex(void) const noexcept final
          {
               return std::to_underlying(RegisterIndex::Rcx);
          }

          [[nodiscard]] bool HasSharedParameterRegisterAllocation(void) const noexcept final
          {
               return true;
          }

          [[nodiscard]] std::size_t MaxStructRegisterPassingSize(void) const noexcept final
          {
               return 8;
          }

          [[nodiscard]] bool CanSplitStructAcrossRegisters(void) const noexcept final
          {
               return false;
          }

          [[nodiscard]] api::AggregatePassingPlan ClassArgumentPassing(api::AggregateValueInfo info) const final
          {
               return ClassPassing(info);
          }

          [[nodiscard]] api::AggregatePassingPlan ClassReturnPassing(api::AggregateValueInfo info) const final
          {
               return ClassPassing(info);
          }

          [[nodiscard]] api::AggregateResultAddressPlan IndirectClassResultAddress(void) const noexcept final
          {
               return {
                    .location = api::AggregateResultAddressLocation::FirstIntegerArgument,
                    .addressEchoedInIntegerReturnRegister = true,
               };
          }

          [[nodiscard]] api::ClassArgumentCleanupOwner ClassArgumentCleanup(void) const noexcept final
          {
               return api::ClassArgumentCleanupOwner::Callee;
          }

          [[nodiscard]] std::size_t ParameterStackSlotWidth(void) const noexcept final
          {
               return 64;
          }

          [[nodiscard]] api::ExtensionRuling SubWordExtensionPolicy(void) const noexcept final
          {
               return api::ExtensionRuling::CallerExtendsZero;
          }
          [[nodiscard]] api::StackParameterOrdering StackParameterOrder(void) const noexcept final
          {
               return api::StackParameterOrdering::Forward;
          }

     private:
          [[nodiscard]] static api::AggregatePassingPlan ClassPassing(api::AggregateValueInfo info)
          {
               if (!info.triviallyCopyable) return {};
               if (info.hasUserDeclaredSpecialMembers) return {};
               switch (info.size)
               {
               case 1:
               case 2:
               case 4:
               case 8:
                    return {
                         .kind = api::AggregatePassingKind::Direct,
                         .pieces =
                              {
                                   {
                                        .offset = 0,
                                        .size = info.size,
                                        .registerClass = api::AggregateRegisterClass::Integer,
                                   },
                              },
                    };
               default: return {};
               }
          }

          [[nodiscard]] static constexpr std::uint32_t MaskOf(const RegisterIndex index) noexcept
          {
               return 1u << std::to_underlying(index);
          }
     };
} // namespace ecpps::abi::encoders::x8664
