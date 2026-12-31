#include <Machine/ABI.h>
#include <ecpps/utilitieslib/RuntimeAssert.h>
#include <algorithm>
#include <concepts>
#include <cstddef>
#include <functional>
#include <ranges>
#include <set>
#include <vector>
#include <Diagnostics/Diagnostics.h>
#include <Shared/RangeCompat.h>
#include <Machine/Machine.h>
#include <Machine/Mangling.h>
#include <Machine/Vendor/Shared/ISA.h>

using ecpps::abi::ABI;

[[nodiscard]] constexpr std::size_t AlignUp(const std::size_t value, const std::size_t alignment) noexcept
{
     return (value + alignment - 1) / alignment * alignment;
}

namespace
{
     void ForEachClassSubobjectAt(
          const ecpps::abi::MemberLayoutInput& member, const std::size_t memberOffset,
          std::invocable<const ecpps::abi::ClassSubobjectLayoutInput&, std::size_t> auto&& visit)
     {
          std::ranges::for_each(member.classSubobjects,
                                [&](const ecpps::abi::ClassSubobjectLayoutInput& subobject)
                                {
                                     std::invoke(visit, subobject, memberOffset + subobject.offset);
                                });
     }
} // namespace

extern template ecpps::abi::ISA ecpps::abi::Platform::CurrentISA<ecpps::abi::Platform::CurrentVendor()>(void);

#ifdef __clang__
__attribute__((no_sanitize("address")))
#endif
ABI ABI::_current{Platform::CurrentISA<Platform::CurrentVendor()>()}; // NOLINT(bugprone-throwing-static-initialization)

ecpps::abi::ABI::ABI(ISA isa) : _isa(isa)
{
}

ABI& ecpps::abi::ABI::Current(void)
{
     return ABI::_current;
}

std::string ecpps::abi::ABI::MangleName(Linkage linkage, const std::string& name,
                                        const CallingConventionName callingConvention,
                                        typeSystem::NonowningTypePointer returnType,
                                        const std::vector<typeSystem::NonowningTypePointer>& parameters,
                                        const std::vector<std::string>& namespacePath)
{
     if (name == "main") return "main";

     return Mangling::MangleName(linkage, name, callingConvention, returnType, parameters, namespacePath);
}

ecpps::abi::CallingConventionName ecpps::abi::ABI::DefaultCallingConventionName(void) const
{
     if (this->_isa == abi::ISA::x86_64) return abi::CallingConventionName::Microsoftx64;
     throw TracedException("ISA not handled yet");
}

[[nodiscard]] ecpps::abi::ClassLayoutResult ecpps::abi::ABI::LayoutClass(
     bool isUnion, std::span<const MemberLayoutInput> members) const
{
     // TODO: Consult ABI. This is missing many meowy features
     ClassLayoutResult result{};
     result.alignment = 1;
     result.offsets.resize(members.size());

     std::size_t offset = 0;
     ecpps::detail::ForEachIndexed(members,
                                   [&](const std::size_t index, const MemberLayoutInput& member)
                                   {
                                        runtime_assert(member.alignment != 0,
                                                       "A complete type cannot have zero alignment");
                                        result.alignment = std::max(result.alignment, member.alignment);

                                        if (isUnion)
                                        {
                                             result.offsets[index] = 0;
                                             offset = std::max(offset, member.size);
                                             return;
                                        }
                                        if (member.isEmptyBaseSubobject) return;

                                        offset = AlignUp(offset, member.alignment);
                                        result.offsets[index] = offset;
                                        offset += member.size;
                                   });

     result.size = members.empty() ? 1 : AlignUp(offset, result.alignment);
     if (result.size == 0) result.size = 1;

     if (isUnion) return result;

     std::set<std::pair<typeSystem::ClassId, std::size_t>> occupiedSubobjects{};
     ecpps::detail::ForEachIndexed(members,
                                   [&](const std::size_t index, const MemberLayoutInput& member)
                                   {
                                        if (member.isEmptyBaseSubobject) return;
                                        ForEachClassSubobjectAt(
                                             member, result.offsets[index],
                                             [&](const ClassSubobjectLayoutInput& subobject, const std::size_t offset)
                                             {
                                                  occupiedSubobjects.emplace(subobject.id, offset);
                                             });
                                   });

     ecpps::detail::ForEachIndexed(
          members,
          [&](const std::size_t index, const MemberLayoutInput& member)
          {
               if (!member.isEmptyBaseSubobject) return;

               const auto candidate = std::ranges::find_if(
                    std::views::iota(0uz),
                    [&](const std::size_t offsetCandidate)
                    {
                         const auto baseOffset = AlignUp(offsetCandidate, member.alignment);
                         return std::ranges::none_of(member.classSubobjects,
                                                     [&](const ClassSubobjectLayoutInput& subobject)
                                                     {
                                                          return occupiedSubobjects.contains(
                                                               {subobject.id, baseOffset + subobject.offset});
                                                     });
                    });
               const auto baseOffset = AlignUp(*candidate, member.alignment);
               result.offsets[index] = baseOffset;
               ForEachClassSubobjectAt(member, baseOffset,
                                       [&](const ClassSubobjectLayoutInput& subobject, const std::size_t offset)
                                       {
                                            occupiedSubobjects.emplace(subobject.id, offset);
                                       });
               result.size = std::max(result.size, AlignUp(baseOffset + 1, result.alignment));
          });

     return result;
}
// TODO: Okay tired of writing TODOs but basically everything below needs to consult ABI.
ecpps::abi::SpecialMemberAbi ecpps::abi::ABI::SpecialMembers(void) const noexcept
{
     return SpecialMemberAbi{.constructorsReturnThis = true};
}
ecpps::abi::CallingConventionName ecpps::abi::ABI::ImplicitMemberCallingConvention(void) const noexcept
{
     return CallingConventionName{};
}
ecpps::abi::Linkage ecpps::abi::ABI::ImplicitMemberLinkage(void) const noexcept
{
     return Linkage::Internal;
}

std::string ecpps::abi::ABI::MangleMemberName(Linkage linkage, const std::string& name,
                                              const CallingConventionName callingConvention,
                                              typeSystem::NonowningTypePointer returnType,
                                              const std::vector<typeSystem::NonowningTypePointer>& parameters,
                                              const std::vector<typeSystem::ScopeSegment>& scope,
                                              const MemberFunctionInfo& member)
{
     return Mangling::MangleMemberName(linkage, name, callingConvention, returnType, parameters, scope, member);
}

std::string ecpps::abi::ABI::MangleSpecialMember(const typeSystem::ClassInfo& info, const SpecialMemberKind kind,
                                                 const std::vector<typeSystem::NonowningTypePointer>& parameters) const
{
     return Mangling::MangleMemberName(
          this->ImplicitMemberLinkage(), kind == SpecialMemberKind::Constructor ? ".ctor" : ".dtor",
          this->ImplicitMemberCallingConvention(), nullptr, parameters, info.QualifiedScope(), MemberFunctionInfo{});
}
