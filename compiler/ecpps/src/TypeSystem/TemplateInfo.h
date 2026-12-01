#pragma once

#include <string>
#include <vector>
#include "Shared/Error.h"
#include "TypeSystem/TypeBase.h"

namespace ecpps::typeSystem
{
     using TemplateId = std::uint32_t;
     constexpr TemplateId InvalidTemplateId = std::numeric_limits<TemplateId>::max();

     struct TemplateTypeParameter
     {
          NonowningTypePointer type;
          std::string name;
     };
     struct TemplateNonTypeParameter
     {
     };
     using TemplateParameter = std::variant<TemplateNonTypeParameter,
                                            TemplateTypeParameter>; // TODO: [C++ed8] type-tt-parameter,
                                                                    // variable-tt-parameter, concept-tt-parameter

     struct TemplateInfo
     {
          TemplateId id{InvalidTemplateId};
          Location source{0, 0, 0};
          std::vector<TemplateParameter> parameters{};
     };
} // namespace ecpps::typeSystem
