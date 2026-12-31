#pragma once
#include <ecpps/Diagnostics/Error.h>
#include <ecpps/Parsing/StringPool.h>
#include <ecpps/Shared/MacroReplacement.h>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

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
               return ch >= '0' && ch <= '9';
          }
          static bool IsCharacterBeginning(const char ch)
          {
               return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || ch == '_';
          }
          static bool IsCharacterContinuation(const char ch)
          {
               return IsCharacterBeginning(ch) || IsDigit(ch);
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
