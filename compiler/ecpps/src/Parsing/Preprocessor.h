#pragma once
#include <cctype>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>
#include "../Shared/Error.h"
#include "StringPool.h"

namespace ecpps
{
     enum struct PreprocessingTokenType : std::uint_fast8_t
     {
          Identifier,
          Number,
          CharacterLiteral,
          StringLiteral,
          OperatorOrPunctuator,
     };
     struct PreprocessingToken
     {
          PreprocessingTokenType type;
          InternedString value;
          Location source;

          explicit PreprocessingToken(const PreprocessingTokenType type, InternedString value, const Location source)
              : type(type), value(value), source(source)
          {
          }
     };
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
     class Tokeniser;
     class Preprocessor
     {
     public:
          explicit Preprocessor(StringPool& stringPool) : _stringPool(stringPool)
          {
          }

          [[nodiscard]] std::vector<PreprocessingToken> Parse(const std::string& source,
                                                              std::vector<MacroReplacement>& macros,
                                                              const std::string& fileName,
                                                              std::set<std::filesystem::path>& includedFiles,
                                                              const std::vector<std::string>& includeDirectories = {},
                                                              Location location = {});
          [[nodiscard]] std::vector<PreprocessingToken> Parse(const std::string& source,
                                                              std::vector<MacroReplacement>& macros,
                                                              const std::string& fileName,
                                                              const std::vector<std::string>& includeDirectories = {})
          {
               // primarily used for tests
               std::set<std::filesystem::path> includedFiles;
               return Parse(source, macros, fileName, includedFiles, includeDirectories);
          }
          static void Print(const std::vector<PreprocessingToken>& ppTokens);

          std::vector<diagnostics::DiagnosticsMessage> diagnostics{};

     private:
          StringPool& _stringPool; // NOLINT(cppcoreguidelines-avoid-const-or-ref-data-members)

          static bool IsDigit(const char ch)
          {
               return std::isdigit(ch) != 0;
          }
          static bool IsCharacterBeginning(const char ch)
          {
               return std::isalpha(ch) != 0 || ch == '_';
          }
          static bool IsCharacterContinuation(const char ch)
          {
               return std::isalnum(ch) != 0 || ch == '_';
          }
          static bool IsOperatorOrPunctuator(const std::string& string);
          static bool IsOperatorOrPunctuatorBeginning(char ch);

          friend class Tokeniser;
     };

     constexpr std::size_t DigitCount(std::uint64_t value)
     {
          std::size_t count = 1;
          while (value >= 10)
          {
               value /= 10;
               ++count;
          }
          return count;
     }
} // namespace ecpps
