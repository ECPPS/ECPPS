#pragma once
#include <Queue.h>
#include <SBOVector.h>
#include <algorithm>
#include <atomic>
#include <cstddef>
#include <deque>
#include <functional>
#include <limits>
#include <memory>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <variant>
#include <vector>
#include "../Machine/ABI.h"
#include "../Parsing/AST.h"
#include "../Shared/Diagnostics.h"
#include "../TypeSystem/TypeBase.h"
#include "Entities.h"
#include "Execution/NodeBase.h"
#include "Parsing/ASTs/General.h"
#include "Shared/BumpAllocator.h"
#include "Shared/Config.h"
#include "Shared/RangeCompat.h"
#include "TypeSystem/ArithmeticTypes.h"
#include "TypeSystem/ClassInfo.h"
#include "TypeSystem/ClassType.h"
#include "TypeSystem/CompoundTypes.h"
#include "TypeSystem/TemplateInfo.h"

namespace ecpps::ir
{
     struct FunctionScope;

     enum struct TypeKind : std::uint_fast8_t
     {
          Compound,
          Fundamental,
          Error,
     };
     enum struct PlatformIntegerKind : std::uint_fast8_t
     {
          Size,    // size_t
          PtrDiff, // ptrdiff_t
          UIntPtr, // uintptr_t
          IntPtr,  // intptr_t
     };
     struct PlatformIntegerRequest
     {
          PlatformIntegerKind kind{};
     };
     struct StandardSignedIntegerRequest
     {
          typeSystem::TypeKind size{};
          typeSystem::Signedness signedness{};
          bool isCharWithoutSign{};
     };
     struct BoundedArrayRequest
     {
          typeSystem::NonowningTypePointer elementType{};
          std::size_t size{};
     };
     struct PointerRequest
     {
          typeSystem::NonowningTypePointer elementType{};
     };
     struct FunctionRequest
     {
          typeSystem::NonowningTypePointer returnType{};
          std::vector<typeSystem::NonowningTypePointer> parameterTypes{};
          bool isVariadic{};
          bool isNoexcept{};
          typeSystem::LanguageLinkage languageLinkage{typeSystem::LanguageLinkage::Cpp};
          bool isConst{};
          bool isVolatile{};
          typeSystem::FunctionRefQualifier refQualifier{typeSystem::FunctionRefQualifier::None};
     };
     struct ReferenceRequest
     {
          typeSystem::NonowningTypePointer elementType{};
          typeSystem::ReferenceType::Kind kind{typeSystem::ReferenceType::Kind::LValue};
     };
     struct BooleanRequest
     {
     };
     struct NullptrRequest
     {
     };
     struct ClassRequest
     {
          typeSystem::ClassId id{typeSystem::InvalidClassId};
     };
     using VoidRequest = std::monostate;
     struct TypeRequest;
     struct InvalidRequest
     {
          std::unique_ptr<ecpps::ir::TypeRequest> suggestedRequest{};
          std::vector<diagnostics::DiagnosticsMessage> diagnostics{};

          InvalidRequest(const InvalidRequest& other);

          InvalidRequest(InvalidRequest&&) noexcept = default;

          InvalidRequest& operator=(const InvalidRequest& other);
          InvalidRequest& operator=(InvalidRequest&&) noexcept = default;

          explicit InvalidRequest(std::unique_ptr<ecpps::ir::TypeRequest> suggestedRequest,
                                  std::vector<diagnostics::DiagnosticsMessage> diagnostics);
     };

     struct TypeRequest
     {
          using VarRequest = std::variant<VoidRequest, StandardSignedIntegerRequest, BoundedArrayRequest,
                                          PointerRequest, ReferenceRequest, FunctionRequest, PlatformIntegerRequest,
                                          BooleanRequest, ClassRequest, NullptrRequest, InvalidRequest>;

          TypeKind kind{};
          typeSystem::Qualifiers qualifiers{};
          VarRequest data{};

          [[nodiscard]] constexpr bool operator==(const TypeRequest& other) const
          {
               if (this->kind != other.kind) return false;
               if (this->qualifiers != other.qualifiers) return false;

               if (std::holds_alternative<StandardSignedIntegerRequest>(this->data))
               {
                    if (!std::holds_alternative<StandardSignedIntegerRequest>(other.data)) return false;
                    const auto& thisData = std::get<StandardSignedIntegerRequest>(this->data);
                    const auto& otherData = std::get<StandardSignedIntegerRequest>(other.data);
                    if (thisData.isCharWithoutSign != otherData.isCharWithoutSign) return false;

                    if (thisData.signedness != otherData.signedness) return false;
                    if (thisData.size != otherData.size) return false;

                    return true;
               }

               if (std::holds_alternative<BoundedArrayRequest>(this->data))
               {
                    if (!std::holds_alternative<BoundedArrayRequest>(other.data)) return false;
                    const auto& thisData = std::get<BoundedArrayRequest>(this->data);
                    const auto& otherData = std::get<BoundedArrayRequest>(other.data);

                    if (thisData.elementType != otherData.elementType) return false;
                    if (thisData.size != otherData.size) return false;

                    return true;
               }

               if (std::holds_alternative<PointerRequest>(this->data))
               {
                    if (!std::holds_alternative<PointerRequest>(other.data)) return false;
                    const auto& thisData = std::get<PointerRequest>(this->data);
                    const auto& otherData = std::get<PointerRequest>(other.data);

                    return thisData.elementType == otherData.elementType;
               }

               if (std::holds_alternative<ReferenceRequest>(this->data))
               {
                    if (!std::holds_alternative<ReferenceRequest>(other.data)) return false;
                    const auto& thisData = std::get<ReferenceRequest>(this->data);
                    const auto& otherData = std::get<ReferenceRequest>(other.data);
                    return thisData.elementType == otherData.elementType && thisData.kind == otherData.kind;
               }

               if (std::holds_alternative<FunctionRequest>(this->data))
               {
                    if (!std::holds_alternative<FunctionRequest>(other.data)) return false;
                    const auto& thisData = std::get<FunctionRequest>(this->data);
                    const auto& otherData = std::get<FunctionRequest>(other.data);
                    return thisData.returnType == otherData.returnType &&
                           thisData.parameterTypes == otherData.parameterTypes &&
                           thisData.isVariadic == otherData.isVariadic && thisData.isNoexcept == otherData.isNoexcept &&
                           thisData.languageLinkage == otherData.languageLinkage &&
                           thisData.isConst == otherData.isConst && thisData.isVolatile == otherData.isVolatile &&
                           thisData.refQualifier == otherData.refQualifier;
               }

               if (std::holds_alternative<VoidRequest>(this->data))
               {
                    return std::holds_alternative<VoidRequest>(other.data);
               }

               if (std::holds_alternative<BooleanRequest>(this->data))
               {
                    return std::holds_alternative<BooleanRequest>(other.data);
               }

               if (std::holds_alternative<NullptrRequest>(this->data))
               {
                    return std::holds_alternative<NullptrRequest>(other.data);
               }

               if (std::holds_alternative<PlatformIntegerRequest>(this->data))
               {
                    if (!std::holds_alternative<PlatformIntegerRequest>(other.data)) return false;

                    const auto& thisData = std::get<PlatformIntegerRequest>(this->data);
                    const auto& otherData = std::get<PlatformIntegerRequest>(other.data);

                    return thisData.kind == otherData.kind;
               }

               if (std::holds_alternative<ClassRequest>(this->data))
               {
                    return std::holds_alternative<ClassRequest>(other.data) &&
                           std::get<ClassRequest>(this->data).id == std::get<ClassRequest>(other.data).id;
               }
               if (std::holds_alternative<InvalidRequest>(this->data)) return this == &other;

               throw TracedException("Not implemented");
          }
     };
     inline InvalidRequest::InvalidRequest(const InvalidRequest& other)
     {
          this->suggestedRequest =
               other.suggestedRequest ? std::make_unique<TypeRequest>(*other.suggestedRequest) : nullptr;
     }
     inline InvalidRequest::InvalidRequest(std::unique_ptr<TypeRequest> suggestedRequest,
                                           std::vector<diagnostics::DiagnosticsMessage> diagnostics)
         : suggestedRequest(std::move(suggestedRequest)), diagnostics(std::move(diagnostics))
     {
     }
     inline InvalidRequest& InvalidRequest::operator=(const InvalidRequest& other)
     {
          if (this != &other)
          {
               this->suggestedRequest =
                    other.suggestedRequest ? std::make_unique<TypeRequest>(*other.suggestedRequest) : nullptr;
          }
          return *this;
     }

     struct TypeRequestHash
     {
          using is_transparent = void;

          std::size_t operator()(const TypeRequest& value) const noexcept
          {
               auto HashCombine = [](std::size_t seed, const auto& v) constexpr noexcept
               {
                    const std::size_t h = std::hash<std::decay_t<decltype(v)>>{}(v);
                    // 64-bit friendly mix
                    seed ^= h + 0x9e3779b97f4a7c15ull + (seed << 6uz) + (seed >> 2uz);
                    return seed;
               };

               std::size_t seed = 0;

               seed = HashCombine(seed, value.kind);
               seed = HashCombine(seed, value.qualifiers);
               seed = HashCombine(seed, value.data.index());

               std::visit(
                    [&](const auto& data)
                    {
                         using T = std::decay_t<decltype(data)>;

                         if constexpr (std::is_same_v<T, StandardSignedIntegerRequest>)
                         {
                              seed = HashCombine(seed, data.size);
                              seed = HashCombine(seed, data.signedness);
                              seed = HashCombine(seed, data.isCharWithoutSign);
                         }
                         else if constexpr (std::is_same_v<T, BoundedArrayRequest>)
                         {
                              seed = HashCombine(seed, data.elementType);
                              seed = HashCombine(seed, data.size);
                         }
                         else if constexpr (std::is_same_v<T, PlatformIntegerRequest>)
                         {
                              seed = HashCombine(seed, data.kind);
                         }
                         else if constexpr (std::is_same_v<T, PointerRequest>)
                         {
                              seed = HashCombine(seed, data.elementType);
                         }
                         else if constexpr (std::is_same_v<T, ReferenceRequest>)
                         {
                              seed = HashCombine(seed, data.elementType);
                              seed = HashCombine(seed, data.kind);
                         }
                         else if constexpr (std::is_same_v<T, FunctionRequest>)
                         {
                              seed = HashCombine(seed, data.returnType);
                              for (const auto* parameter : data.parameterTypes) seed = HashCombine(seed, parameter);
                              seed = HashCombine(seed, data.isVariadic);
                              seed = HashCombine(seed, data.isNoexcept);
                              seed = HashCombine(seed, data.languageLinkage);
                              seed = HashCombine(seed, data.isConst);
                              seed = HashCombine(seed, data.isVolatile);
                              seed = HashCombine(seed, data.refQualifier);
                         }
                         else if constexpr (std::is_same_v<T, VoidRequest>)
                         {
                         }
                         else if constexpr (std::is_same_v<T, BooleanRequest>)
                         {
                         }
                         else if constexpr (std::is_same_v<T, NullptrRequest>)
                         {
                         }
                         else if constexpr (std::is_same_v<T, ClassRequest>)
                         {
                              seed = HashCombine(seed, data.id);
                         }
                         else if constexpr (std::is_same_v<T, InvalidRequest>)
                         {
                              seed = HashCombine(seed, &data);
                         }
                         else
                         {
                              std::terminate();
                         }
                    },
                    value.data);

               return seed;
          }
     };

     struct TypeContext
     {
     private:
          struct Node
          {
               typeSystem::OwningTypePointer typePointer{};
               std::size_t hitCount{};
          };
          struct NonownedNode
          {
               typeSystem::NonowningTypePointer typePointer{};
               std::size_t hitCount{};
          };

          [[nodiscard]] static bool IsTriviallyDestructibleType(typeSystem::NonowningTypePointer type)
          {
               if (const auto* array = type->CastTo<typeSystem::ArrayType>())
                    return IsTriviallyDestructibleType(array->ElementType());
               const auto* classType = type->CastTo<typeSystem::ClassType>();
               if (classType == nullptr) return true;
               if (classType->Info().Has(typeSystem::ClassInfo::Property::NontrivialDestructor)) return false;
               return std::ranges::all_of(classType->Info().fields,
                                          [](const auto& member)
                                          {
                                               return IsTriviallyDestructibleType(member.type);
                                          });
          }

          void CollectClassSubobjects(const typeSystem::ClassInfo& classInfo, const std::size_t baseOffset,
                                      std::vector<abi::ClassSubobjectLayoutInput>& result) const
          {
               result.push_back({.id = classInfo.id, .offset = baseOffset});
               std::ranges::for_each(classInfo.bases,
                                     [&](const typeSystem::ClassBase& base)
                                     {
                                          this->CollectClassSubobjects(this->Class(base.id), baseOffset + base.offset,
                                                                       result);
                                     });
               std::ranges::for_each(classInfo.fields,
                                     [&](const typeSystem::ClassField& field)
                                     {
                                          this->CollectTypeSubobjects(field.type, baseOffset + field.offset, result);
                                     });
          }

          void CollectTypeSubobjects(typeSystem::NonowningTypePointer type, const std::size_t baseOffset,
                                     std::vector<abi::ClassSubobjectLayoutInput>& result) const
          {
               if (type == nullptr) return;
               if (const auto* classType = type->CastTo<typeSystem::ClassType>())
               {
                    this->CollectClassSubobjects(classType->Info(), baseOffset, result);
                    return;
               }
               const auto* array = type->CastTo<typeSystem::ArrayType>();
               if (array == nullptr) return;
               std::ranges::for_each(std::views::iota(0uz, array->ElementCount()),
                                     [&](const std::size_t index)
                                     {
                                          this->CollectTypeSubobjects(
                                               array->ElementType(),
                                               baseOffset + (index * array->ElementType()->Size()), result);
                                     });
          }

     public:
          explicit TypeContext(void) = default;
          // typeSystem::TypeId PushType(typeSystem::OwningTypePointer type)
          // {
          //      typeSystem::TypeId id{static_cast<std::uint32_t>(this->_typeDatabase.size())};
          //      this->_typeDatabase.push_back(std::move(type));
          //      return id;
          // }

          typeSystem::NonowningTypePointer Get(const TypeRequest& request)
          {
               if (request.kind == TypeKind::Error)
               {
                    const auto* invalid = std::get_if<InvalidRequest>(&request.data);
                    return invalid != nullptr && invalid->suggestedRequest ? this->Get(*invalid->suggestedRequest)
                                                                           : nullptr;
               }

               // TODO: Atomic? or not?
               if (this->_typeDatabase.contains(request))
               {
                    auto& node = this->_typeDatabase.at(request);
                    std::atomic_ref(node.hitCount).fetch_add(1, std::memory_order::relaxed);
                    return node.typePointer.get();
               }

               auto created = CreateType(request);
               return this->_typeDatabase.emplace(request, Node{.typePointer = std::move(created), .hitCount = 1})
                    .first->second.typePointer.get();
          }

          [[nodiscard]] std::size_t Count(void) const noexcept
          {
               return this->_typeDatabase.size();
          }
          [[nodiscard]] std::vector<NonownedNode> List(void) const noexcept
          {
               return this->_typeDatabase | std::views::values |
                      std::views::transform(
                           [](const Node& node)
                           {
                                return NonownedNode{.typePointer = node.typePointer.get(), .hitCount = node.hitCount};
                           }) |
                      ecpps::detail::ToVector;
          }

          typeSystem::ClassId DeclareClass(typeSystem::ClassDeclaration declaration)
          {
               const auto id = static_cast<typeSystem::ClassId>(this->_classes.size());
               auto& info = this->_classes.emplace_back();
               info.id = id;
               info.kind = declaration.kind;
               info.name = std::move(declaration.name);
               info.enclosingPath = std::move(declaration.enclosingPath);
               info.isLocal = declaration.isLocal;
               info.source = declaration.source;
               return id;
          }

          typeSystem::ClassId DeclareInstantiation(std::string key, typeSystem::ClassDeclaration declaration)
          {
               if (const auto it = this->_instantiations.find(key); it != this->_instantiations.end())
                    return it->second;
               const auto id = this->DeclareClass(std::move(declaration));
               this->_classes[std::to_underlying(id)].instantiationKey = key;
               this->_instantiations.emplace(std::move(key), id);
               return id;
          }
          [[nodiscard]] const typeSystem::ClassInfo& Class(typeSystem::ClassId id) const
          {
               return this->_classes.at(std::to_underlying(id));
          }
          [[nodiscard]] typeSystem::ClassInfo& Class(typeSystem::ClassId id)
          {
               return this->_classes.at(std::to_underlying(id));
          }
          typeSystem::TemplateId DeclareTemplate(typeSystem::TemplateInfo info)
          {
               info.id = static_cast<typeSystem::TemplateId>(this->_templates.size());
               return this->_templates.emplace_back(std::move(info)).id;
          }
          [[nodiscard]] const typeSystem::TemplateInfo& Template(typeSystem::TemplateId id) const
          {
               return this->_templates.at(std::to_underlying(id));
          }
          [[nodiscard]] typeSystem::TemplateInfo& Template(typeSystem::TemplateId id)
          {
               return this->_templates.at(std::to_underlying(id));
          }
          [[nodiscard]] const std::deque<typeSystem::TemplateInfo>& Templates(void) const noexcept
          {
               return this->_templates;
          }
          void BeginDefinition(typeSystem::ClassId id)
          {
               auto& info = this->_classes.at(std::to_underlying(id));
               runtime_assert(info.state == typeSystem::ClassState::Declared, "Class defined twice");
               info.state = typeSystem::ClassState::Defining;
          }
          void Complete(typeSystem::ClassId id, std::vector<typeSystem::ClassField> fields,
                        std::vector<typeSystem::ClassBase> bases = {})
          {
               auto& info = this->_classes.at(std::to_underlying(id));
               runtime_assert(info.state == typeSystem::ClassState::Defining, "Complete() without BeginDefinition()");

               std::vector<abi::MemberLayoutInput> inputs;
               const auto subobjectInputCount = bases.size() + fields.size();
               inputs.reserve(subobjectInputCount);
               std::vector<std::vector<abi::ClassSubobjectLayoutInput>> classSubobjects{};
               classSubobjects.reserve(subobjectInputCount);
               bool triviallyCopyable = true;
               bool triviallyDestructible = !info.Has(typeSystem::ClassInfo::Property::NontrivialDestructor);
               std::ranges::for_each(bases,
                                     [&](const typeSystem::ClassBase& base)
                                     {
                                          const auto& baseInfo = this->Class(base.id);
                                          runtime_assert(baseInfo.IsComplete(), "Incomplete base reached layout");
                                          classSubobjects.emplace_back();
                                          this->CollectClassSubobjects(baseInfo, 0, classSubobjects.back());
                                          inputs.push_back({
                                               .size = baseInfo.size,
                                               .alignment = baseInfo.alignment,
                                               .isEmptyBaseSubobject = baseInfo.isEmpty && !base.isVirtual,
                                               .classSubobjects = classSubobjects.back(),
                                          });
                                          triviallyCopyable = triviallyCopyable && baseInfo.triviallyCopyable;
                                          triviallyDestructible =
                                               triviallyDestructible &&
                                               !baseInfo.Has(typeSystem::ClassInfo::Property::NontrivialDestructor);
                                     });
               std::ranges::for_each(fields,
                                     [&](const typeSystem::ClassField& field)
                                     {
                                          runtime_assert(field.type != nullptr && field.type->IsComplete(),
                                                         "Incomplete member reached layout");
                                          triviallyCopyable = triviallyCopyable && IsTriviallyCopyable(field.type);
                                          triviallyDestructible =
                                               triviallyDestructible && IsTriviallyDestructibleType(field.type);
                                          classSubobjects.emplace_back();
                                          this->CollectTypeSubobjects(field.type, 0, classSubobjects.back());
                                          inputs.push_back({
                                               .size = field.type->Size(),
                                               .alignment = field.type->Alignment(),
                                               .classSubobjects = classSubobjects.back(),
                                          });
                                     });
               const auto layout = abi::ABI::Current().LayoutClass(info.kind == typeSystem::ClassKind::Union, inputs);
               std::ranges::for_each(std::views::zip(bases, layout.offsets),
                                     [](auto&& baseOffset)
                                     {
                                          std::get<0>(baseOffset).offset = std::get<1>(baseOffset);
                                     });
               std::ranges::for_each(std::views::zip(fields, layout.offsets | std::views::drop(bases.size())),
                                     [](auto&& fieldOffset)
                                     {
                                          std::get<0>(fieldOffset).offset = std::get<1>(fieldOffset);
                                     });

               info.bases = std::move(bases);
               info.fields = std::move(fields);
               info.size = layout.size;
               info.alignment = layout.alignment;
               info.isEmpty = info.kind != typeSystem::ClassKind::Union && info.fields.empty() &&
                              std::ranges::none_of(info.bases,
                                                   [&](const typeSystem::ClassBase& base)
                                                   {
                                                        return base.isVirtual || !this->Class(base.id).isEmpty;
                                                   });
               info.Set(typeSystem::ClassInfo::Property::NontrivialDestructor, !triviallyDestructible);
               info.triviallyCopyable = triviallyCopyable &&
                                        !info.Has(typeSystem::ClassInfo::Property::NontrivialCopyOrMoveConstructor) &&
                                        !info.Has(typeSystem::ClassInfo::Property::NontrivialCopyOrMoveAssignment) &&
                                        !info.Has(typeSystem::ClassInfo::Property::NontrivialDestructor);
               info.state = typeSystem::ClassState::Complete;
          }

          OptimisationFeatureSets optimisations{};

     private:
          typeSystem::OwningTypePointer CreateType(const TypeRequest& request)
          {
               std::string cv{};
               switch (request.qualifiers)
               {
               case typeSystem::Qualifiers::ConstVolatile: cv = "const volatile "; break;
               case typeSystem::Qualifiers::Const: cv = "const "; break;
               case typeSystem::Qualifiers::Volatile: cv = "volatile "; break;
               case typeSystem::Qualifiers::None: break;
               }

               if (request.kind == TypeKind::Fundamental)
               {
                    if (std::holds_alternative<VoidRequest>(request.data))
                    {
                         return std::make_unique<typeSystem::VoidType>(std::format("{}void", cv), request.qualifiers);
                    }
                    if (std::holds_alternative<BooleanRequest>(request.data))
                    {
                         return std::make_unique<typeSystem::BooleanType>(std::format("{}bool", cv),
                                                                          request.qualifiers);
                    }
                    if (std::holds_alternative<NullptrRequest>(request.data))
                    {
                         return std::make_unique<typeSystem::NullptrType>(std::format("{}decltype(nullptr)", cv),
                                                                          request.qualifiers);
                    }
                    if (std::holds_alternative<StandardSignedIntegerRequest>(request.data))
                    {
                         const auto& data = std::get<StandardSignedIntegerRequest>(request.data);
                         if (data.isCharWithoutSign)
                              return std::make_unique<typeSystem::CharacterType>(ecpps::typeSystem::CharacterSign::Char,
                                                                                 std::format("{}char", cv),
                                                                                 request.qualifiers);
                         switch (data.size)
                         {
                         case typeSystem::TypeKind::Char:
                              return data.signedness == typeSystem::Signedness::Signed
                                          ? std::make_unique<typeSystem::CharacterType>(
                                                 ecpps::typeSystem::CharacterSign::SignedChar,
                                                 std::format("{}signed char", cv), request.qualifiers)
                                          : std::make_unique<typeSystem::CharacterType>(
                                                 ecpps::typeSystem::CharacterSign::UnsignedChar,
                                                 std::format("{}unsigned char", cv), request.qualifiers);
                         case typeSystem::TypeKind::Short:
                         case typeSystem::TypeKind::Int:
                         case typeSystem::TypeKind::Long:
                         case typeSystem::TypeKind::LongLong:
                              return std::make_unique<typeSystem::IntegralType>(
                                   data.signedness, data.size,
                                   std::format("{}{}{}", cv,
                                               data.signedness == typeSystem::Signedness::Signed ? "" : "unsigned ",
                                               (
                                                    [size = data.size] -> std::string
                                                    {
                                                         switch (size)
                                                         {
                                                         case typeSystem::TypeKind::Char: return "char";
                                                         case typeSystem::TypeKind::Short: return "short";
                                                         case typeSystem::TypeKind::Int: return "int";
                                                         case typeSystem::TypeKind::Long: return "long";
                                                         case typeSystem::TypeKind::LongLong: return "long long";
                                                         }
                                                         return "?";
                                                    })()),
                                   request.qualifiers);
                         }
                    }
                    if (std::holds_alternative<PlatformIntegerRequest>(request.data))
                    {
                         const auto& data = std::get<PlatformIntegerRequest>(request.data);

                         typeSystem::Signedness signedness{};
                         typeSystem::TypeKind size{};

                         switch (data.kind)
                         {
                         case PlatformIntegerKind::Size:
                              signedness = typeSystem::Signedness::Unsigned;
                              size = abi::ABI::Current().SizeSize();
                              break;

                         case PlatformIntegerKind::PtrDiff:
                              signedness = typeSystem::Signedness::Signed;
                              size = abi::ABI::Current().PtrDiffSize();
                              break;

                         case PlatformIntegerKind::UIntPtr:
                              signedness = typeSystem::Signedness::Unsigned;
                              size = abi::ABI::Current().IntPtrSize();
                              break;

                         case PlatformIntegerKind::IntPtr:
                              signedness = typeSystem::Signedness::Signed;
                              size = abi::ABI::Current().IntPtrSize();
                              break;
                         }

                         return std::make_unique<typeSystem::IntegralType>(
                              signedness, size,
                              std::format("{}{}{}", cv, signedness == typeSystem::Signedness::Signed ? "" : "unsigned ",
                                          (
                                               [size] -> std::string
                                               {
                                                    switch (size)
                                                    {
                                                    case typeSystem::TypeKind::Char: return "char";
                                                    case typeSystem::TypeKind::Short: return "short";
                                                    case typeSystem::TypeKind::Int: return "int";
                                                    case typeSystem::TypeKind::Long: return "long";
                                                    case typeSystem::TypeKind::LongLong: return "long long";
                                                    }
                                                    return "?";
                                               })()),
                              request.qualifiers);
                    }
               }
               else if (request.kind == TypeKind::Error)
               {
                    if (std::holds_alternative<InvalidRequest>(request.data))
                    {
                         const auto& data = std::get<InvalidRequest>(request.data);
                         if (data.suggestedRequest) return CreateType(*data.suggestedRequest);
                    }
                    return nullptr;
               }
               else // compound
               {
                    if (std::holds_alternative<BoundedArrayRequest>(request.data))
                    {
                         const auto& arrayData = std::get<BoundedArrayRequest>(request.data);
                         return std::make_unique<typeSystem::ArrayType>(arrayData.size, arrayData.elementType);
                    }
                    if (std::holds_alternative<PointerRequest>(request.data))
                    {
                         const auto& pointerData = std::get<PointerRequest>(request.data);
                         return std::make_unique<typeSystem::PointerType>(
                              pointerData.elementType, std::format("{}* {}", pointerData.elementType->Name(), cv),
                              request.qualifiers);
                    }
                    if (std::holds_alternative<ReferenceRequest>(request.data))
                    {
                         const auto& referenceData = std::get<ReferenceRequest>(request.data);
                         const auto* const suffix =
                              referenceData.kind == typeSystem::ReferenceType::Kind::LValue ? "&" : "&&";
                         return std::make_unique<typeSystem::ReferenceType>(
                              referenceData.elementType, referenceData.kind,
                              std::format("{}{}", referenceData.elementType->Name(), suffix));
                    }
                    if (std::holds_alternative<FunctionRequest>(request.data))
                    {
                         const auto& functionData = std::get<FunctionRequest>(request.data);
                         std::string name = functionData.returnType->Name() + " (";
                         for (std::size_t index = 0; index < functionData.parameterTypes.size(); index++)
                         {
                              if (index != 0) name += ", ";
                              name += functionData.parameterTypes[index]->Name();
                         }
                         if (functionData.isVariadic)
                         {
                              if (!functionData.parameterTypes.empty()) name += ", ";
                              name += "...";
                         }
                         name += ')';
                         if (functionData.isConst) name += " const";
                         if (functionData.isVolatile) name += " volatile";
                         switch (functionData.refQualifier)
                         {
                         case typeSystem::FunctionRefQualifier::None: break;
                         case typeSystem::FunctionRefQualifier::LValue: name += " &"; break;
                         case typeSystem::FunctionRefQualifier::RValue: name += " &&"; break;
                         }
                         if (functionData.isNoexcept) name += " noexcept";
                         if (functionData.languageLinkage == typeSystem::LanguageLinkage::C) name = "extern C " + name;
                         return std::make_unique<typeSystem::FunctionType>(
                              functionData.returnType, functionData.parameterTypes, functionData.isVariadic,
                              functionData.isNoexcept, functionData.languageLinkage, functionData.isConst,
                              functionData.isVolatile, functionData.refQualifier, std::move(name));
                    }
                    if (std::holds_alternative<ClassRequest>(request.data))
                    {
                         if (this->_classes.size() <= std::to_underlying(std::get<ClassRequest>(request.data).id))
                         {
                              return nullptr;
                         }
                         const auto& info =
                              this->_classes.at(std::to_underlying(std::get<ClassRequest>(request.data).id));
                         return std::make_unique<typeSystem::ClassType>(
                              &info, std::format("{}{}", cv, info.DisplayName()), request.qualifiers);
                    }
               }

               throw TracedException("Invalid data type");
          }

          std::unordered_map<TypeRequest, Node, TypeRequestHash> _typeDatabase{};
          std::deque<typeSystem::ClassInfo> _classes{}; // stable bointers
          std::deque<typeSystem::TemplateInfo> _templates{};
          std::unordered_map<std::string, typeSystem::ClassId> _instantiations{};
     };

     TypeContext& GetTypeContext(void);

     [[nodiscard]] bool HasFunctionScopeName(const FunctionScope& function, std::string_view name) noexcept;
     struct Scope;
     struct ClassScope;
     enum struct ScopeNameKind : std::uint8_t
     {
          Function,
          TypeAlias,
          Class,
     };
     template <ScopeNameKind NameKind> struct ScopeNameTraits;
     template <> struct ScopeNameTraits<ScopeNameKind::Function>
     {
          using Type = std::shared_ptr<FunctionScope>;
          [[nodiscard]] static std::vector<Type> Lookup(const Scope& scope, std::string_view name);
     };
     template <> struct ScopeNameTraits<ScopeNameKind::TypeAlias>
     {
          using Type = typeSystem::NonowningTypePointer;
          [[nodiscard]] static std::vector<Type> Lookup(const Scope& scope, std::string_view name);
     };
     template <> struct ScopeNameTraits<ScopeNameKind::Class>
     {
          using Type = typeSystem::ClassId;
          [[nodiscard]] static std::vector<Type> Lookup(const Scope& scope, std::string_view name);
     };
     using ScopeNameValue =
          std::variant<ScopeNameTraits<ScopeNameKind::Function>::Type, ScopeNameTraits<ScopeNameKind::TypeAlias>::Type,
                       ScopeNameTraits<ScopeNameKind::Class>::Type>;
     using UsingDeclarationBindings = std::unordered_map<ScopeNameKind, std::vector<ScopeNameValue>>;
     struct Scope
     {
          virtual ~Scope(void);

          Scope* parentScope = nullptr;
          std::unordered_set<typeSystem::NonowningTypePointer, typeSystem::TypePointerHash,
                             typeSystem::TypePointerEqual>
               types{};
          std::vector<std::shared_ptr<FunctionScope>> functions{};
          std::unordered_map<std::string, UsingDeclarationBindings> usingDeclarations{};
          std::unordered_map<std::string, typeSystem::NonowningTypePointer> typeAliases{};
          std::unordered_map<std::string, std::vector<typeSystem::NonowningTypePointer>> typeAliasPacks{};
          std::unordered_map<std::string, std::pair<typeSystem::NonowningTypePointer, std::uint64_t>>
               templateConstants{};
          std::unordered_map<std::string, std::vector<std::pair<typeSystem::NonowningTypePointer, std::uint64_t>>>
               templateConstantPacks{};
          std::unordered_map<std::string, typeSystem::ClassId> classes{};
          std::vector<std::unique_ptr<ClassScope>> classScopes{};

          template <ScopeNameKind NameKind>
          [[nodiscard]] std::vector<typename ScopeNameTraits<NameKind>::Type> Lookup(const std::string& name) const
          {
               auto result = ScopeNameTraits<NameKind>::Lookup(*this, name);
               const auto usingDeclaration = this->usingDeclarations.find(name);
               if (usingDeclaration == this->usingDeclarations.end()) return result;

               const auto imported = usingDeclaration->second.find(NameKind);
               if (imported == usingDeclaration->second.end()) return result;
               for (const auto& value : imported->second)
                    if (const auto* declaration = std::get_if<typename ScopeNameTraits<NameKind>::Type>(&value);
                        declaration != nullptr && std::ranges::find(result, *declaration) == result.end())
                         result.push_back(*declaration);
               return result;
          }

          template <ScopeNameKind NameKind>
          void ImportUsingDeclaration(const Scope& source, const std::string& name,
                                      std::vector<ScopeNameKind>& importedKinds)
          {
               const auto declarations = source.Lookup<NameKind>(name);
               if (declarations.empty()) return;

               auto& imported = this->usingDeclarations[name][NameKind];
               for (const auto& declaration : declarations)
               {
                    ScopeNameValue value{declaration};
                    if (std::ranges::find(imported, value) == imported.end()) imported.push_back(std::move(value));
               }
               importedKinds.push_back(NameKind);
          }

          [[nodiscard]] std::vector<ScopeNameKind> ImportUsingDeclaration(const Scope& source, const std::string& name)
          {
               std::vector<ScopeNameKind> importedKinds{};
               this->ImportUsingDeclaration<ScopeNameKind::Function>(source, name, importedKinds);
               this->ImportUsingDeclaration<ScopeNameKind::TypeAlias>(source, name, importedKinds);
               this->ImportUsingDeclaration<ScopeNameKind::Class>(source, name, importedKinds);
               return importedKinds;
          }
     };
     using ScopePtr = std::shared_ptr<Scope>;
     struct ClassScope final : Scope
     {
          std::string name{};
          typeSystem::ClassId id{typeSystem::InvalidClassId};
          std::unordered_map<std::string, typeSystem::Access> memberAccess{}; // all the meows
     };

     struct ContextBase
     {
          virtual ~ContextBase(void);

          [[nodiscard]] const Scope& GetScope(void) const noexcept
          {
               return *this->_vScope;
          }
          [[nodiscard]] Scope& GetScope(void) noexcept
          {
               return *this->_vScope;
          }
          template <typename U> [[nodiscard]] U& GetScope(void) noexcept
          {
               return *static_cast<U*>(this->_vScope);
          }

     protected:
          explicit ContextBase(Scope* vScope) : _vScope(vScope)
          {
          }

     private:
          Scope* _vScope;
     };
     using ContextPointer = std::shared_ptr<ContextBase>;

     enum struct ABICleanupKind : std::uint8_t
     {
          None,
          ByValueParameter,
          ByValueArgument,
     };

     struct AutomaticObject
     {
          typeSystem::NonowningTypePointer type{};
          const ir::SingleAssignRegisterNode* address{};
          Location source{0, 0, 0};
          ABICleanupKind abiCleanupKind = ABICleanupKind::None;
     };

     struct FunctionContext final : ContextBase
     {
          explicit FunctionContext(Scope* vScope, typeSystem::NonowningTypePointer returnType)
              : ContextBase(vScope), returnType(returnType)
          {
          }
          abi::CallingConventionName callingConvention{};
          typeSystem::NonowningTypePointer returnType;
          std::string name;
          std::vector<typeSystem::NonowningTypePointer> parameters;
          std::uint32_t nextRegisterIndex = 0;
          typeSystem::NonowningTypePointer thisType{};
          const ir::SingleAssignRegisterNode* returnBuffer{};
          std::vector<AutomaticObject> automaticObjects{};
          std::vector<AutomaticObject> temporaryObjects{};

          void RegisterThisAllocReg(const ir::SingleAssignRegisterNode* node) noexcept
          {
               this->_thisAllocReg = node;
          }
          [[nodiscard]] const ir::SingleAssignRegisterNode* GetThisRegister(void) const noexcept
          {
               return this->_thisAllocReg;
          }

          explicit FunctionContext(Scope* vScope, abi::CallingConventionName callingConvention,
                                   [[maybe_unused]] typeSystem::NonowningTypePointer returnType, std::string name,
                                   std::vector<typeSystem::NonowningTypePointer> parameters)
              : ContextBase(vScope), callingConvention(callingConvention), returnType(returnType),
                name(std::move(name)), parameters(std::move(parameters))
          {
          }

          void RegisterAllocReg(std::string name, const ir::SingleAssignRegisterNode* node);
          void RegisterParamAllocReg(std::string name, const ir::SingleAssignRegisterNode* node);
          [[nodiscard]] const ir::SingleAssignRegisterNode* GetParameterRegister(std::uint64_t index) const;
          [[nodiscard]] const ir::SingleAssignRegisterNode* GetAllocRegForName(const std::string& name) const;
          [[nodiscard]] std::size_t GetNextRegisterIndex(void) noexcept
          {
               return this->nextRegisterIndex++;
          }

     private:
          enum struct NodeType : std::uint_fast8_t
          {
               Local,
               Parameter,
          };
          struct SSANode
          {
               const ir::SingleAssignRegisterNode* pointer;
               NodeType type;
               std::uint64_t key;
          };

          std::unordered_map<std::string, SSANode> _nameToSSAMapping{};
          std::unordered_map<std::uint64_t, const ir::SingleAssignRegisterNode*> _indexToSSAMapping{};
          const ir::SingleAssignRegisterNode* _thisAllocReg{};
     };

     struct ClassContext final : ContextBase
     {
          explicit ClassContext(Scope* vScope, typeSystem::ClassId classId) : ContextBase(vScope), classId(classId)
          {
          }
          typeSystem::ClassId classId;
     };
     struct NamespaceContext final : ContextBase
     {
          explicit NamespaceContext(Scope* vScope) : ContextBase(vScope)
          {
          }
     };

     enum struct ConstexprType : std::uint_fast8_t
     {
          None,
          Constexpr,
          Consteval,
     };
     struct Variable final : ir::Entity
     {
          typeSystem::NonowningTypePointer type;
          StorageDuration storageDuration;
          Location declarationSource{};
          bool isExplicitlyConst{};

          [[nodiscard]] std::string ToString(void) const override
          {
               return std::format("{} {}", this->type ? this->type->Name() : "__unknown",
                                  this->Name().value_or("<anonymous>"));
          }

          explicit Variable(std::string name, typeSystem::NonowningTypePointer type, StorageDuration storageDuration,
                            Location declarationSource = {}, bool isExplicitlyConst = false)
              : ir::Entity(IsReference(type) ? ir::EntityKind::Reference : ir::EntityKind::Object, std::move(name)),
                type(type), storageDuration(storageDuration), declarationSource(declarationSource),
                isExplicitlyConst(isExplicitlyConst)
          {
          }
     };
     struct TranslationUnitId
     {
          std::uint64_t value{};
          constexpr bool operator==(const TranslationUnitId&) const = default;
     };

     [[nodiscard]] TranslationUnitId NextTranslationUnitId(void) noexcept;

     struct VariableId
     {
          TranslationUnitId translationUnit{};
          std::uint64_t value{};
          constexpr bool operator==(const VariableId&) const = default;
     };
     struct NamespaceScope;
     struct NamespaceVariableDeclaration
     {
          Location source{};
          Location point{};
          NamespaceScope* targetScope{};
          ast::VariableDeclarationNode::Flags flags{};
          bool isDefinition{};
     };
     enum struct NamespaceVariableUseKind : std::uint8_t
     {
          PotentiallyEvaluated,
          Address,
          ReferenceBinding,
          DiscardedValue,
          Unevaluated,
     };
     enum struct NamespaceVariableDefinitionRequirement : std::uint8_t
     {
          PendingInitialisation,
          NotRequired,
          Required,
     };
     struct NamespaceVariableUse
     {
          Location source{};
          NamespaceVariableUseKind kind = NamespaceVariableUseKind::PotentiallyEvaluated;
          NamespaceVariableDefinitionRequirement definitionRequirement =
               NamespaceVariableDefinitionRequirement::PendingInitialisation;
          bool wasInitialisationKnownAtUse{};
     };
     enum struct NamespaceVariableInitialisationClass : std::uint8_t
     {
          Zero,
          Constant,
          Dynamic,
     };
     struct NamespaceVariableInitialisation
     {
          Location source{};
          ast::InitialisationType kind = ast::InitialisationType::Default;
          NamespaceVariableInitialisationClass classification = NamespaceVariableInitialisationClass::Zero;
          bool hasInitialiser{};
          bool isValid{};
          bool requiresDestruction{};
          std::vector<NodePointer> operations{};
     };
     struct NamespaceVariable
     {
          VariableId id{};
          typeSystem::NonowningTypePointer type{};
          bool hasUnknownArrayBound{};
          abi::Linkage linkage = abi::Linkage::External;
          std::optional<typeSystem::LanguageLinkage> languageLinkage{};
          StorageDuration storageDuration = StorageDuration::Static;
          NamespaceScope* targetScope{};
          std::vector<NamespaceVariableDeclaration> declarations{};
          std::vector<NamespaceVariableUse> uses{};
          std::optional<NamespaceVariableInitialisation> initialisation{};
          std::optional<Location> definitionSource{};
     };

     struct FunctionScope final : Scope, ir::Entity
     {
          typeSystem::NonowningTypePointer returnType{};
          bool isStatic = false;
          bool isVariadic = false;
          bool isConversionFunction = false;
          bool isExplicit = false;
          bool isMemberFunctionDefined = false;
          bool isDeleted = false;
          bool isDefaulted = false;
          bool isInline = false;
          bool isFriend = false;
          bool isExtern = false;
          bool returnsByPointer = false;
          bool isNoexcept = false;
          ConstexprType constexprSpecifier = ConstexprType::None;
          abi::CallingConventionName callingConvention{};
          abi::Linkage linkage{};
          bool isDllImportExport = false;
          std::string dllImportName{};
          Location source{0, 0, 0};
          std::size_t emittedOffset = std::numeric_limits<std::size_t>::max();
          const typeSystem::ClassInfo* memberClassInfo{};
          abi::MemberFunctionInfo memberFunctionInfo{};
          typeSystem::Access memberAccess{typeSystem::Access::Public};

          struct Parameter
          {
               std::string name{};
               typeSystem::NonowningTypePointer type{};
               bool isVariadic = false;
               bool hasDefaultArgument = false;
               std::shared_ptr<const ast::NodePointer> defaultArgument{};
          };
          std::vector<Parameter> parameters{};

          [[nodiscard]] std::size_t CallingConventionParameterCount(void) const noexcept
          {
               return this->parameters.size() +
                      static_cast<std::size_t>(this->memberClassInfo != nullptr && !this->isStatic) +
                      static_cast<std::size_t>(this->returnsByPointer);
          }

          ///
          /// A local entity is a variable with automatic storage duration, a structured binding whose corresponding
          /// variable is such an entity, or the *this object.
          ///
          struct LocalEntity
          {
               struct ThisTag
               {
               };
               using LocalType = std::variant<Variable, ThisTag>; // TODO: Structured bindings
               LocalType local;

               [[nodiscard]] std::string Name(void) const
               {
                    if (std::holds_alternative<Variable>(this->local))
                    {
                         return std::get<Variable>(this->local).Name().value_or("<anonymous>");
                    }
                    if (std::holds_alternative<ThisTag>(this->local))
                    {
                         return "*this";
                    }
                    return "__unknown_local";
               }
          };

          typeSystem::TemplateId templateId{typeSystem::InvalidTemplateId};
          std::vector<std::string> namespacePath{};
          typeSystem::LanguageLinkage languageLinkage = typeSystem::LanguageLinkage::Cpp;

          struct BlockExternDeclaration
          {
               std::string name{};
               VariableId variableId{};
               typeSystem::NonowningTypePointer type{};
               NamespaceScope* targetScope{};
               Location source{};
          };
          std::vector<BlockExternDeclaration> blockExternDeclarations{};

          explicit FunctionScope(void) : ir::Entity(ir::EntityKind::Function, std::nullopt)
          {
          }

          using ir::Entity::SetName;

          [[nodiscard]] std::string ToString(void) const override
          {
               std::string result = this->isInline ? "inline " : "";
               if (this->isExplicit) result += "explicit ";
               if (!this->isConversionFunction)
                    result += std::format("{} ", this->returnType ? this->returnType->Name() : "void");
               result += std::format("{}(", this->Name().has_value() ? this->Name().value() : "<anonymous>");
               for (std::size_t i = 0; i < this->parameters.size(); i++)
               {
                    const auto& param = this->parameters[i];
                    result += std::format("{}{} {}", param.isVariadic ? "..." : "",
                                          param.type ? param.type->Name() : "void", param.name);
                    if (i != this->parameters.size() - 1) result += ", ";
               }
               if (this->isVariadic)
               {
                    if (!this->parameters.empty()) result += ", ";
                    result += "...";
               }
               result += ')';
               return result;
          }

          [[nodiscard]] std::vector<LocalEntity>& Locals(void) noexcept
          {
               runtime_assert(!this->_locals.expired(), "Locals pointer cannot be null");
               return *this->_locals.lock();
          }
          [[nodiscard]] const std::vector<LocalEntity>& Locals(void) const noexcept
          {
               runtime_assert(!this->_locals.expired(), "Locals pointer cannot be null");
               return *this->_locals.lock();
          }

          void SetLocals(std::weak_ptr<std::vector<LocalEntity>> locals) noexcept
          {
               runtime_assert(this->_locals.expired(), "Locals can only be set once");
               this->_locals = std::move(locals);
          }

     private:
          std::weak_ptr<std::vector<LocalEntity>> _locals{};
     };

     [[nodiscard]] inline bool HasFunctionScopeName(const FunctionScope& function, const std::string_view name) noexcept
     {
          const auto& functionName = function.Name();
          return functionName.has_value() && functionName.value() == name;
     }

     inline std::vector<ScopeNameTraits<ScopeNameKind::Function>::Type> ScopeNameTraits<
          ScopeNameKind::Function>::Lookup(const Scope& scope, const std::string_view name)
     {
          std::vector<Type> result{};
          for (const auto& function : scope.functions)
               if (HasFunctionScopeName(*function, name)) result.push_back(function);

          return result;
     }

     inline std::vector<ScopeNameTraits<ScopeNameKind::TypeAlias>::Type> ScopeNameTraits<
          ScopeNameKind::TypeAlias>::Lookup(const Scope& scope, const std::string_view name)
     {
          std::vector<Type> result{};
          if (const auto alias = scope.typeAliases.find(std::string{name}); alias != scope.typeAliases.end())
               result.push_back(alias->second);
          return result;
     }

     inline std::vector<ScopeNameTraits<ScopeNameKind::Class>::Type> ScopeNameTraits<ScopeNameKind::Class>::Lookup(
          const Scope& scope, const std::string_view name)
     {
          std::vector<Type> result{};
          if (const auto class_ = scope.classes.find(std::string{name}); class_ != scope.classes.end())
               result.push_back(class_->second);
          return result;
     }

     enum struct FunctionScopeBuilderState : std::uint16_t
     {
          None = 0,
          Name = 1,
          ReturnType = 2,
          Parameters = 4,
          CallingConvention = 8,
          Linkage = 16,
          IsStatic = 32,
          IsInline = 64,
          IsFriend = 128,
          IsExtern = 256,
          ConstexprSpecifier = 512,
          IsDllImportExport = 1024,
          NamespacePath = 2048,
          All = (1u << 12u) - 1u,
     };
     [[nodiscard]] constexpr FunctionScopeBuilderState operator|(const FunctionScopeBuilderState lhs,
                                                                 const FunctionScopeBuilderState rhs) noexcept
     {
          return static_cast<FunctionScopeBuilderState>(std::to_underlying(lhs) | std::to_underlying(rhs));
     }

     template <FunctionScopeBuilderState TState = FunctionScopeBuilderState::None> struct FunctionScopeBuilder
     {
          FunctionScopeBuilder(const FunctionScopeBuilder&) = delete;
          FunctionScopeBuilder(FunctionScopeBuilder&&) = default;
          FunctionScopeBuilder& operator=(const FunctionScopeBuilder&) = delete;
          FunctionScopeBuilder& operator=(FunctionScopeBuilder&&) = default;
          template <FunctionScopeBuilderState UState>
          // NOLINTNEXTLINE(cppcoreguidelines-explicit-constructor)
          explicit(false) operator FunctionScopeBuilder<UState>(void) &&
          {
               FunctionScopeBuilder<UState> newBuilder{std::exchange(this->_scope, nullptr)};
               return newBuilder;
          }

          [[nodiscard]] FunctionScopeBuilder<TState | FunctionScopeBuilderState::Name> Name(
               std::string value) && noexcept
          {
               this->_scope->SetName(std::forward<std::remove_reference_t<decltype(value)>>(value));
               return std::move(*this);
          }

          [[nodiscard]] FunctionScopeBuilder<TState | FunctionScopeBuilderState::ReturnType> ReturnType(
               typeSystem::NonowningTypePointer value) && noexcept
          {
               return std::move(*this).template PropertySetter<&FunctionScope::returnType>(std::move(value));
          }
          [[nodiscard]] FunctionScopeBuilder<TState | FunctionScopeBuilderState::Parameters> Parameters(
               std::vector<FunctionScope::Parameter> value) && noexcept
          {
               return std::move(*this).template PropertySetter<&FunctionScope::parameters>(std::move(value));
          }
          [[nodiscard]] FunctionScopeBuilder<TState | FunctionScopeBuilderState::CallingConvention> CallingConvention(
               abi::CallingConventionName value) && noexcept
          {
               return std::move(*this).template PropertySetter<&FunctionScope::callingConvention>(value);
          }
          [[nodiscard]] FunctionScopeBuilder<TState | FunctionScopeBuilderState::Linkage> Linkage(
               abi::Linkage value) && noexcept
          {
               return std::move(*this).template PropertySetter<&FunctionScope::linkage>(value);
          }
          [[nodiscard]] FunctionScopeBuilder<TState | FunctionScopeBuilderState::IsStatic> IsStatic(
               bool value = true) && noexcept
          {
               return std::move(*this).template PropertySetter<&FunctionScope::isStatic>(value);
          }
          [[nodiscard]] FunctionScopeBuilder<TState | FunctionScopeBuilderState::IsInline> IsInline(
               bool value = true) && noexcept
          {
               return std::move(*this).template PropertySetter<&FunctionScope::isInline>(value);
          }
          [[nodiscard]] FunctionScopeBuilder<TState | FunctionScopeBuilderState::IsFriend> IsFriend(
               bool value = true) && noexcept
          {
               return std::move(*this).template PropertySetter<&FunctionScope::isFriend>(value);
          }
          [[nodiscard]] FunctionScopeBuilder<TState | FunctionScopeBuilderState::IsExtern> IsExtern(
               bool value = true) && noexcept
          {
               return std::move(*this).template PropertySetter<&FunctionScope::isExtern>(value);
          }
          [[nodiscard]] FunctionScopeBuilder<TState | FunctionScopeBuilderState::ConstexprSpecifier> ConstexprSpecifier(
               ConstexprType value) && noexcept
          {
               return std::move(*this).template PropertySetter<&FunctionScope::constexprSpecifier>(value);
          }
          [[nodiscard]] FunctionScopeBuilder<TState | FunctionScopeBuilderState::IsDllImportExport> IsDllImportExport(
               bool value = true) && noexcept
          {
               return std::move(*this).template PropertySetter<&FunctionScope::isDllImportExport>(value);
          }
          [[nodiscard]] FunctionScopeBuilder<TState> DllImportName(std::string value) && noexcept
          {
               return std::move(*this).template PropertySetter<&FunctionScope::dllImportName>(std::move(value));
          }
          [[nodiscard]] FunctionScopeBuilder<TState> Source(Location value) && noexcept
          {
               return std::move(*this).template PropertySetter<&FunctionScope::source>(std::move(value));
          }
          [[nodiscard]] FunctionScopeBuilder<TState | FunctionScopeBuilderState::NamespacePath> NamespacePath(
               std::vector<std::string> value) && noexcept
          {
               return std::move(*this).template PropertySetter<&FunctionScope::namespacePath>(std::move(value));
          }

          [[nodiscard]] std::unique_ptr<FunctionScope> Build(void) && noexcept
               requires(TState == FunctionScopeBuilderState::All)
          {
               return std::unique_ptr<FunctionScope>(std::exchange(this->_scope, nullptr));
          }

     private:
          template <auto T> [[nodiscard]] FunctionScopeBuilder PropertySetter(auto&& value) &&
          {
               this->_scope->*T = std::forward<std::remove_reference_t<decltype(value)>>(value);
               return std::move(*this);
          }
          explicit FunctionScopeBuilder(FunctionScope* scope) : _scope(scope)
          {
          }
          FunctionScope* _scope;

          template <FunctionScopeBuilderState> friend struct FunctionScopeBuilder;
          friend inline FunctionScopeBuilder<> MakeFunctionScope(void);
     };
     inline FunctionScopeBuilder<> MakeFunctionScope(void)
     {
          return FunctionScopeBuilder{new FunctionScope{}};
     }

     struct NamespaceScope final : Scope, ir::Entity
     {
          bool isInline = false;
          std::vector<std::unique_ptr<NamespaceScope>> subNamespaces{};
          std::unordered_map<std::string, std::shared_ptr<NamespaceVariable>> variables{};
          std::unordered_map<std::string, std::shared_ptr<NamespaceVariable>> blockExternVariables{};
          explicit NamespaceScope(void) : ir::Entity(ir::EntityKind::Namespace, std::nullopt)
          {
          }
          explicit NamespaceScope(std::string name, bool isInline = false)
              : ir::Entity(ir::EntityKind::Namespace, std::move(name)), isInline(isInline)
          {
          }
          [[nodiscard]] std::string ToString(void) const override
          {
               return std::format("namespace {}{}", this->isInline ? "inline " : "",
                                  this->Name().has_value() ? this->Name().value() : "<anonymous>");
          }
     };
     struct DefaultMemberInitialiser
     {
          std::size_t fieldIndex{};
          const ast::NodePointer* initialiser{};
          ast::InitialisationType initialisationType{ast::InitialisationType::Default};
          bool invalid{};
          Location source{0, 0, 0};
     };

     struct ClassConstructor
     {
          std::vector<FunctionScope::Parameter> parameters{};
          std::shared_ptr<FunctionScope> function{};
          typeSystem::Access access{typeSystem::Access::Public};
          ast::FunctionBodyKind bodyKind{ast::FunctionBodyKind::None};
          bool isExplicit{};
          bool isCopyConstructor{};
          bool isMoveConstructor{};
          bool isImplicitlyDeclared{};
     };

     struct ClassIrData
     {
          ClassScope* scope{};
          std::vector<DefaultMemberInitialiser> memberInitialisers{};
          std::vector<ClassConstructor> constructors{};
          std::shared_ptr<FunctionScope> destructor{};
          typeSystem::Access destructorAccess = typeSystem::Access::Public;
          ast::FunctionBodyKind destructorBodyKind = ast::FunctionBodyKind::None;
     };
     struct ClassSideTable
     {
          std::unordered_map<typeSystem::ClassId, ClassIrData> classes{};
     };
     struct TemplateSideTable
     {
          using Instantiation =
               std::variant<std::monostate, std::shared_ptr<FunctionScope>, typeSystem::NonowningTypePointer, Variable>;
          struct Argument
          {
               typeSystem::NonowningTypePointer first{};
               std::optional<std::uint64_t> second{};
               std::vector<Argument> pack{};
               bool isPack = false;
               bool operator==(const Argument&) const = default;
          };

          struct Pattern
          {
               enum struct Kind : std::uint8_t
               {
                    Type,
                    Value,
                    TypeParameter,
                    ValueParameter,
                    Pointer,
                    Array,
                    LValue,
                    RValue,
                    Template,
               };
               Kind kind{};
               typeSystem::NonowningTypePointer type{};
               std::uint64_t indexOrValue{};
               bool isConst{};
               bool isVolatile{};
               std::vector<Pattern> children{};
               bool operator==(const Pattern&) const = default;
          };

          struct DeclaredSpecialisation
          {
               typeSystem::TemplateId primary{};
               const ast::Node* member{};
               std::vector<Pattern> arguments;
               std::shared_ptr<const ast::TemplateNode> declaration;
               std::shared_ptr<const ast::TemplateNode> definition;
               std::deque<ContextPointer> scopes;
          };
          std::deque<DeclaredSpecialisation> declaredSpecialisations{};

          struct Specialisation
          {
               typeSystem::TemplateId templateId;
               std::vector<Argument> arguments;
               std::shared_ptr<NamespaceScope> scope;
               Instantiation result{};
               bool inProgress = true;
               bool deferredClass = false;
          };

          std::unordered_map<typeSystem::TemplateId, std::deque<ContextPointer>> definitionScopes{};
          std::deque<Specialisation> specialisations{};
          std::vector<NodePointer> built{};
     };

     struct TemplateInstantiationFrame
     {
          std::string name{};
          Location source{};
     };

     struct Context
     {
          std::reference_wrapper<Diagnostics> diagnostics;
          BumpAllocator* nodeAllocator;
          std::shared_ptr<ClassSideTable> classTable = std::make_shared<ClassSideTable>();
          std::shared_ptr<TemplateSideTable> templateTable = std::make_shared<TemplateSideTable>();
          std::shared_ptr<const std::vector<ast::NodePointer>> astOwner{};

          ScopePtr globalScope = std::make_unique<NamespaceScope>();
          std::deque<ContextPointer> contextSequence{};
          std::vector<TemplateInstantiationFrame> templateInstantiationTrace{};
          TranslationUnitId translationUnitId = NextTranslationUnitId();
          std::shared_ptr<std::uint64_t> nextNamespaceVariableId = std::make_shared<std::uint64_t>(1);
          std::unordered_map<std::string, std::shared_ptr<NamespaceVariable>> cLinkageNamespaceVariables{};

          using Instantiation = TemplateSideTable::Instantiation;
          enum struct InstantiationMode : bool
          {
               DeclarationOnly = false,
               Definition = true,
          };
          [[nodiscard]] Instantiation FindAndInstantiate(const ast::SimpleTemplateIdNode& node,
                                                         const Scope* lookupScope = nullptr,
                                                         bool requireComplete = true);
          [[nodiscard]] Instantiation TryInstantiate(const ast::SimpleTemplateIdNode& node,
                                                     const typeSystem::TemplateInfo& info, bool requireComplete = true,
                                                     InstantiationMode mode = InstantiationMode::Definition);
          [[nodiscard]] Instantiation TryInstantiate(const typeSystem::TemplateInfo& info,
                                                     std::span<const TemplateSideTable::Argument> arguments,
                                                     InstantiationMode mode, Location source = {});
          void CompleteTemplateClass(typeSystem::ClassId id);

          explicit Context(Diagnostics& diagnostics, BumpAllocator& allocator)
              : diagnostics(std::ref(diagnostics)), nodeAllocator(&allocator)
          {
          }

     private:
          [[nodiscard]] static std::string_view TemplateName(const ast::Node* declaration);
          [[nodiscard]] static bool IsTypeArgument(const ast::Node& argument);
     };
} // namespace ecpps::ir
