#pragma once
#include <ecpps/Diagnostics/Error.h>
#include <ecpps/TypeSystem/TemplateInfo.h>
#include <ecpps/TypeSystem/TypeBase.h>
#include <bitset>
#include <cstddef>
#include <cstdint>
#include <format>
#include <limits>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace ecpps::typeSystem
{
     enum struct ClassId : std::uint32_t;

     constexpr ClassId InvalidClassId = static_cast<ClassId>(std::numeric_limits<std::uint32_t>::max());

     enum struct ScopeKind : std::uint_fast8_t
     {
          Namespace,
          Class,
          Function,
     };
     struct ScopeSegment
     {
          ScopeKind kind{};
          std::string name{};
     };
     enum struct ClassKind : std::uint_fast8_t
     {
          Class,
          Struct,
          Union,
     };
     enum struct Access : std::uint_fast8_t
     {
          Private,
          Protected,
          Public,
     };
     enum struct ClassState : std::uint_fast8_t
     {
          Declared,
          Defining,
          Complete,
     };

     struct ClassField
     {
          std::string name{}; // empty == anon
          NonowningTypePointer type{};
          Access access{Access::Public};
          bool isAnonymousUnion{}; // [class.union.anon]; TODO: name patching
          bool isMutable{};
          bool hasDefaultInitialiser{};
          std::size_t offset{}; // valid once ::Complete
          Location source{0, 0, 0};
     };
     struct ClassBase
     {
          ClassId id{InvalidClassId};
          Access access = Access::Public;
          bool isVirtual{};
          std::size_t offset{};
     };
     struct ClassInfo
     {
          enum struct Property : std::uint32_t // NOLINT
          {
               UserDeclaredConstructors,
               UserDeclaredCopyConstructor,
               UserDeclaredMoveConstructor,
               NontrivialCopyOrMoveConstructor,
               UserDeclaredCopyAssignment,
               UserDeclaredMoveAssignment,
               NontrivialCopyOrMoveAssignment,
               UserDeclaredDestructor,
               NontrivialDestructor,
               Count,
          };

          static constexpr std::size_t PropertyCount = static_cast<std::size_t>(Property::Count);

          ClassId id{InvalidClassId};
          TemplateId templateId{InvalidTemplateId};
          ClassKind kind{ClassKind::Struct};
          std::string name{}; // empty == unnamed
          std::vector<ScopeSegment> enclosingPath{};
          bool isLocal{};
          Location source{0, 0, 0};
          ClassState state{ClassState::Declared};
          std::size_t size{};       // valid once ::Complete
          std::size_t alignment{};  // valid once ::Complete
          bool triviallyCopyable{}; // valid once ::Complete; computed from the member types
          bool isEmpty{};           // valid once ::Complete
          std::bitset<PropertyCount> properties{};
          std::vector<ClassBase> bases{};
          std::vector<ClassField> fields{};

          std::optional<std::string> instantiationKey{};

          [[nodiscard]] bool IsComplete(void) const noexcept
          {
               return this->state == ClassState::Complete;
          }
          [[nodiscard]] bool Has(Property property) const
          {
               return this->properties.test(static_cast<std::size_t>(property));
          }
          void Set(Property property, const bool value = true)
          {
               this->properties.set(static_cast<std::size_t>(property), value);
          }
          [[nodiscard]] std::vector<ScopeSegment> QualifiedScope(void) const
          {
               auto scope = this->enclosingPath;
               scope.push_back({.kind = ScopeKind::Class, .name = this->name});
               return scope;
          }

          [[nodiscard]] std::string_view Keyword(void) const
          {
               switch (this->kind)
               {
               case ClassKind::Class: return "class";
               case ClassKind::Struct: return "struct";
               case ClassKind::Union: return "union";
               }
               return "class";
          }
          [[nodiscard]] std::string DisplayName(void) const
          {
               std::string result;
               for (const auto& part : this->enclosingPath)
                    result += part.name + (part.kind == ScopeKind::Function ? "()::" : "::");
               return result + (this->name.empty() ? std::format("<unnamed {}>", this->Keyword()) : this->name);
          }
          [[nodiscard]] std::string RawName(void) const
          {
               std::string result;
               for (const auto& part : this->enclosingPath)
                    result += part.name + (part.kind == ScopeKind::Function ? "()::" : "::");
               return result +
                      (this->name.empty() ? std::format("{{unnamed:{}}}", std::to_underlying(this->id)) : this->name);
          }
     };

     struct ClassDeclaration
     {
          ClassKind kind{};
          std::string name{};
          std::vector<ScopeSegment> enclosingPath{};
          bool isLocal{};
          Location source{0, 0, 0};
     };
} // namespace ecpps::typeSystem
