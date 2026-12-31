#pragma once
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace ecpps
{
     struct Location;
     struct PreprocessingToken;
     class StringPool;

     enum struct MacroReplacementType : bool
     {
          FunctionLike = true,
          ObjectLike = false,
     };

     struct MacroReplacement
     {
          std::string name;
          std::optional<std::vector<std::string>> parameters;
          std::string contents;
          bool isVariadic;

          [[nodiscard]] MacroReplacementType Type(void) const noexcept
          {
               return static_cast<MacroReplacementType>(this->parameters != std::nullopt);
          }

          [[nodiscard]] std::vector<PreprocessingToken> ProcessObjectLike(
               const Location& location, const std::vector<ecpps::MacroReplacement>& macros,
               StringPool& stringPool) const;
          [[nodiscard]] std::vector<PreprocessingToken> ProcessFunctionLike(
               const std::vector<std::vector<PreprocessingToken>>& arguments, const std::vector<std::string>& rawArgs,
               const Location& location, const std::vector<ecpps::MacroReplacement>& macros,
               StringPool& stringPool) const;

          explicit MacroReplacement(std::string name, std::optional<std::vector<std::string>> parameters,
                                    std::string contents, const bool isVariadic)
              : name(std::move(name)), parameters(std::move(parameters)), contents(std::move(contents)),
                isVariadic(isVariadic)
          {
          }
     };
} // namespace ecpps
