#pragma once

#include <memory>
#include <string>
#include <variant>
#include <vector>
#include "Shared/Error.h"

namespace ecpps::ast
{
     class TemplateNode;
}

namespace ecpps::typeSystem
{
     enum struct TemplateId : std::uint32_t;
     constexpr TemplateId InvalidTemplateId = std::numeric_limits<TemplateId>::max();

     struct TemplateTypeParameter
     {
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
          std::shared_ptr<const ast::TemplateNode> syntax{};
     };
} // namespace ecpps::typeSystem
