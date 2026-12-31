#pragma once
#include <ecpps/utilitieslib/RuntimeAssert.h>
#include <cstddef>
#include <functional>
#include <span>
#include <string>
#include <vector>
#include <ecpps/TypeSystem/TypeBase.h>
#include <ecpps/Execution/NodeBase.h>
#include <ecpps/Machine/Machine.h>
#include <ecpps/Machine/Mangling.h>
#include <ecpps/TypeSystem/ClassInfo.h>

/// <summary>
/// The term "width" is always measured in bits, while "size" in bytes. ECPPS ABI defines one byte to be exactly eight
/// bits, and the ABI is unsupported on any platform that states otherwise.
/// </summary>

namespace ecpps::ir
{
     struct FunctionContext;
}

namespace ecpps::abi
{
     enum struct SpecialMemberKind : std::uint_fast8_t
     {
          Constructor,
          Destructor,
     };
     struct ClassSubobjectLayoutInput
     {
          typeSystem::ClassId id{typeSystem::InvalidClassId};
          std::size_t offset{};
     };
     struct MemberLayoutInput
     {
          std::size_t size{};
          std::size_t alignment{};
          bool isEmptyBaseSubobject{};
          std::span<const ClassSubobjectLayoutInput> classSubobjects{};
     };
     struct ClassLayoutResult
     {
          std::size_t size{};
          std::size_t alignment{};
          std::vector<std::size_t> offsets{};
     };
     struct SpecialMemberAbi
     {
          bool constructorsReturnThis{};
     };
     struct NullPointerAbi
     {
          using Materialiser = std::move_only_function<const ir::SingleAssignRegisterNode*(
               typeSystem::NonowningTypePointer, ir::FunctionContext&, BumpAllocator&, const Location&,
               std::vector<ir::NodePointer>&) const>;

          std::size_t alignment{};
          Materialiser materialise{};
     };
     using PointerLayoutQuery =
          std::move_only_function<MemberLayoutInput(typeSystem::NonowningTypePointer) const noexcept>;

     template <typename T>
     concept NarrowCharArray = std::same_as<unsigned char[], T> || std::same_as<char8_t[], T>; // NOLINT

     class ABI
     {
     public:
          explicit ABI(ISA isa);
          MemberLayoutInput booleanLayout{.size = 1, .alignment = 1};
          std::size_t booleanValueWidth{1};
          PointerLayoutQuery pointerLayout{};
          NullPointerAbi nullPointer{};

          [[nodiscard]] const ir::SingleAssignRegisterNode* MaterialiseNullPointer(
               typeSystem::NonowningTypePointer type, ir::FunctionContext& function, BumpAllocator& allocator,
               const Location& source, std::vector<ir::NodePointer>& instructions) const
          {
               if (!this->nullPointer.materialise)
                    throw TracedException("The selected target did not configure null pointer materialisation");
               return this->nullPointer.materialise(type, function, allocator, source, instructions);
          }

          static ABI& Current(void);

          [[nodiscard]] ISA Isa(void) const noexcept
          {
               return this->_isa;
          }

          [[nodiscard]] static std::string MangleName(Linkage linkage, const std::string& name,
                                                      CallingConventionName callingConvention,
                                                      typeSystem::NonowningTypePointer returnType,
                                                      const std::vector<typeSystem::NonowningTypePointer>& parameters,
                                                      const std::vector<std::string>& namespacePath);

          [[nodiscard]] CallingConventionName DefaultCallingConventionName(void) const;

          [[nodiscard]] std::size_t PointerSize(void) const noexcept
          {
               return this->GetPointerLayout(typeSystem::g_void.get()).size;
          }
          [[nodiscard]] MemberLayoutInput GetPointerLayout(typeSystem::NonowningTypePointer pointee) const noexcept
          {
               if (this->pointerLayout) return this->pointerLayout(pointee);
               return {.size = this->_pointerSize, .alignment = this->_pointerSize};
          }
          void SetPointerSize(std::size_t newSize) noexcept
          {
               this->_pointerSize = newSize;
          }
          [[nodiscard]] typeSystem::TypeKind SizeSize(void) const noexcept
          {
               return this->sizeSize;
          }
          [[nodiscard]] typeSystem::TypeKind PtrDiffSize(void) const noexcept
          {
               return this->ptrdiffSize;
          }
          [[nodiscard]] typeSystem::TypeKind IntPtrSize(void) const noexcept
          {
               return this->intptrSize;
          }
          [[nodiscard]] typeSystem::TypeKind BoolSize(void) const noexcept
          {
               return this->boolSize;
          }

          typeSystem::TypeKind sizeSize{};
          typeSystem::TypeKind ptrdiffSize{};
          typeSystem::TypeKind boolSize{};
          typeSystem::TypeKind intptrSize{};

          std::string importPrefix{};

          [[nodiscard]] ClassLayoutResult LayoutClass(bool isUnion, std::span<const MemberLayoutInput> members) const;
          [[nodiscard]] SpecialMemberAbi SpecialMembers(void) const noexcept;
          [[nodiscard]] CallingConventionName ImplicitMemberCallingConvention(void) const noexcept;
          [[nodiscard]] Linkage ImplicitMemberLinkage(void) const noexcept;
          [[nodiscard]] static std::string MangleMemberName(
               Linkage linkage, const std::string& name, CallingConventionName callingConvention,
               typeSystem::NonowningTypePointer returnType,
               const std::vector<typeSystem::NonowningTypePointer>& parameters,
               const std::vector<typeSystem::ScopeSegment>& scope, const MemberFunctionInfo& member);
          [[nodiscard]] std::string MangleSpecialMember(
               const typeSystem::ClassInfo& info, SpecialMemberKind kind,
               const std::vector<typeSystem::NonowningTypePointer>& parameters) const;

     private:
          static ABI _current;

          ISA _isa;

          std::size_t _pointerSize{};
     };
} // namespace ecpps::abi

namespace
{
     [[maybe_unused]] std::string ToString(const ecpps::abi::CallingConventionName callingConvention) // NOLINT
     {
          if (callingConvention == ecpps::abi::CallingConventionName::Microsoftx64) return "__mscall";
          return "__undefined";
     }
} // namespace
