#pragma once

#include "Optimiser/selector.h"
namespace ecpps::optimisations
{
     struct InlinePass
     {
          explicit InlinePass(BumpAllocator& allocator, const InlinePolicy policy = InlinePolicy::Speed) noexcept
              : _allocator(&allocator), _policy(policy)
          {
          }

          [[nodiscard]] PassInput Execute(PassInput input) const;
          constexpr static PassType Type(void) noexcept
          {
               return PassType::Mutating;
          }

     private:
          BumpAllocator* _allocator;
          InlinePolicy _policy;
     };

} // namespace ecpps::optimisations
