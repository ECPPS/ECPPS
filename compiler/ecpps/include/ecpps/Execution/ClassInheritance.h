#pragma once

#include <ecpps/TypeSystem/ClassInfo.h>
#include <algorithm>
#include <concepts>
#include <cstddef>

namespace ecpps::ir::detail
{
     [[nodiscard]] inline typeSystem::Access EffectiveInheritedAccess(const typeSystem::Access inheritance,
                                                                      const typeSystem::Access member) noexcept
     {
          if (inheritance == typeSystem::Access::Public) return member;
          if (member == typeSystem::Access::Private) return typeSystem::Access::Private;
          return inheritance == typeSystem::Access::Protected ? typeSystem::Access::Protected
                                                              : typeSystem::Access::Private;
     }

     void ForEachInheritedField(const typeSystem::ClassInfo& derived,
                                std::invocable<typeSystem::ClassId> auto&& classLookup,
                                std::predicate<const typeSystem::ClassField&> auto&& matches,
                                std::invocable<const typeSystem::ClassInfo&, const typeSystem::ClassField&, std::size_t,
                                               typeSystem::Access> auto&& visit,
                                const std::size_t baseOffset = 0,
                                const typeSystem::Access inheritedAccess = typeSystem::Access::Public)
     {
          std::ranges::for_each(
               derived.bases,
               [&](const typeSystem::ClassBase& base)
               {
                    const typeSystem::ClassInfo& baseInfo = classLookup(base.id);
                    const auto subobjectOffset = baseOffset + base.offset;
                    const auto baseAccess = EffectiveInheritedAccess(inheritedAccess, base.access);
                    bool foundInBase = false;
                    std::ranges::for_each(baseInfo.fields,
                                          [&](const typeSystem::ClassField& field)
                                          {
                                               if (!matches(field)) return;

                                               foundInBase = true;
                                               visit(baseInfo, field, subobjectOffset + field.offset,
                                                     EffectiveInheritedAccess(baseAccess, field.access));
                                          });
                    if (!foundInBase)
                         ForEachInheritedField(baseInfo, classLookup, matches, visit, subobjectOffset, baseAccess);
               });
     }
} // namespace ecpps::ir::detail
