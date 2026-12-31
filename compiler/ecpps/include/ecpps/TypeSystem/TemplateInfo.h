#pragma once

#include <ecpps/Diagnostics/Error.h>
#include <cstdint>
#include <limits>
#include <memory>
#include <string>
#include <variant>
#include <vector>

namespace ecpps::ast
{
     class TemplateNode;
}

namespace ecpps::typeSystem
{
     enum struct TemplateId : std::uint32_t;
     constexpr TemplateId InvalidTemplateId = static_cast<TemplateId>(std::numeric_limits<std::uint32_t>::max());

     struct TemplateTypeParameter
     {
          std::string name;
          bool isVariadic = false;
     };
     struct TemplateNonTypeParameter
     {
          bool isVariadic = false;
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
