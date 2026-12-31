#include <Diagnostics/DamerauLevenshtein.h>
#include <Diagnostics/Error.h>
#include <ecpps/platformlib/Console.h>
#include <ecpps/platformlib/Runtime.h>
#include <algorithm>
#include <cctype>
#include <fstream>
#include <mutex>
#include <optional>
#include <print>
#include <ranges>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace
{
     constexpr std::string_view ResetColour = "\x1b[0m";

     [[nodiscard]] std::string_view ColourFor(const ecpps::diagnostics::DiagnosticsLevel level) noexcept
     {
          using ecpps::diagnostics::DiagnosticsLevel;
          switch (level)
          {
          case DiagnosticsLevel::Error: return "\x1b[31m";
          case DiagnosticsLevel::Warning: return "\x1b[33m";
          case DiagnosticsLevel::Information: return "\x1b[36m";
          }
          return {};
     }

     [[nodiscard]] std::string_view LabelFor(const ecpps::diagnostics::DiagnosticsLevel level) noexcept
     {
          using ecpps::diagnostics::DiagnosticsLevel;
          switch (level)
          {
          case DiagnosticsLevel::Error: return "error";
          case DiagnosticsLevel::Warning: return "warning";
          case DiagnosticsLevel::Information: return "note";
          }
          return "diagnostic";
     }

     [[nodiscard]] bool IsUtf8Locale(void)
     {
          std::string locale;
          for (const auto* name : {"LC_ALL", "LC_CTYPE", "LANG"})
          {
               locale = ecpps::platformlib::EnvironmentVariable(name);
               if (!locale.empty()) break;
          }

          std::string normalised;
          for (const auto character : locale)
               normalised.push_back(character >= 'A' && character <= 'Z' ? static_cast<char>(character - 'A' + 'a')
                                                                         : static_cast<char>(character));

           if (locale.empty()) return ecpps::platformlib::StandardErrorSupportsUnicode();
           return normalised.contains("utf-8") || normalised.contains("utf8");
     }

     [[nodiscard]] bool InRange(const std::uint32_t value, const std::uint32_t first, const std::uint32_t last) noexcept
     {
          return first <= value && value <= last;
     }

     struct DecodedCharacter
     {
          std::uint32_t value{};
          std::size_t byteCount{1};
     };

     [[nodiscard]] DecodedCharacter DecodeUtf8(const std::string_view text, const std::size_t offset) noexcept
     {
          const auto first = static_cast<unsigned char>(text[offset]);
          if (first < 0x80) return {.value = first, .byteCount = 1};

          std::size_t byteCount{};
          std::uint32_t value{};
          if ((first & 0xe0uz) == 0xc0uz)
          {
               byteCount = 2;
               value = first & 0x1fuz;
          }
          else if ((first & 0xf0uz) == 0xe0uz)
          {
               byteCount = 3;
               value = first & 0x0fuz;
          }
          else if ((first & 0xf8uz) == 0xf0uz)
          {
               byteCount = 4;
               value = first & 0x07uz;
          }
          else
          {
               return {.value = 0xfffd, .byteCount = 1};
          }

          if (offset + byteCount > text.size()) return {.value = 0xfffd, .byteCount = 1};
          for (std::size_t index = 1; index < byteCount; index++)
          {
               const auto continuation = static_cast<unsigned char>(text[offset + index]);
               if ((continuation & 0xc0uz) != 0x80uz) return {.value = 0xfffduz, .byteCount = 1uz};
               value = (value << 6uz) | (continuation & 0x3fuz);
          }

          if ((byteCount == 2 && value < 0x80) || (byteCount == 3 && value < 0x800) ||
              (byteCount == 4 && value < 0x10000) || value > 0x10ffff || InRange(value, 0xd800, 0xdfff))
               return {.value = 0xfffd, .byteCount = 1};

          return {.value = value, .byteCount = byteCount};
     }

     [[nodiscard]] bool IsCombiningCharacter(const std::uint32_t value) noexcept
     {
          return InRange(value, 0x0300, 0x036f) || InRange(value, 0x0483, 0x0489) || InRange(value, 0x0591, 0x05bd) ||
                 value == 0x05bf || InRange(value, 0x05c1, 0x05c2) || InRange(value, 0x0610, 0x061a) ||
                 InRange(value, 0x064b, 0x065f) || value == 0x0670 || InRange(value, 0x06d6, 0x06ed) ||
                 InRange(value, 0x1ab0, 0x1aff) || InRange(value, 0x1dc0, 0x1dff) || value == 0x200d ||
                 InRange(value, 0x20d0, 0x20ff) || InRange(value, 0xfe00, 0xfe0f) || InRange(value, 0xfe20, 0xfe2f) ||
                 InRange(value, 0x1f3fb, 0x1f3ff) || InRange(value, 0xe0100, 0xe01ef);
     }

     [[nodiscard]] bool IsWideCharacter(const std::uint32_t value) noexcept
     {
          return InRange(value, 0x1100, 0x115f) || value == 0x2329 || value == 0x232a ||
                 (InRange(value, 0x2e80, 0xa4cf) && value != 0x303f) || InRange(value, 0xac00, 0xd7a3) ||
                 InRange(value, 0xf900, 0xfaff) || InRange(value, 0xfe10, 0xfe19) || InRange(value, 0xfe30, 0xfe6f) ||
                 InRange(value, 0xff00, 0xff60) || InRange(value, 0xffe0, 0xffe6) || InRange(value, 0x1f300, 0x1faff) ||
                 InRange(value, 0x20000, 0x3fffd);
     }

     [[nodiscard]] std::size_t DisplayWidth(const std::uint32_t value) noexcept
     {
          if (IsCombiningCharacter(value) || value < 0x20 || InRange(value, 0x7f, 0x9f)) return 0;
          return IsWideCharacter(value) ? 2 : 1;
     }

     struct ExpandedSourceLine
     {
          std::string text;
          std::vector<std::size_t> displayColumnAtByte{};

          [[nodiscard]] std::size_t DisplayColumn(const std::size_t byteOffset) const noexcept
          {
               return this->displayColumnAtByte[std::min(byteOffset, this->displayColumnAtByte.size() - 1)];
          }
     };

     [[nodiscard]] ExpandedSourceLine ExpandSourceLine(const std::string_view line)
     {
          ExpandedSourceLine expanded{};
          expanded.text.reserve(line.size());
          expanded.displayColumnAtByte.resize(line.size() + 1);

          std::size_t displayColumn = 0;
          for (std::size_t byteOffset = 0; byteOffset < line.size();)
          {
               expanded.displayColumnAtByte[byteOffset] = displayColumn;
               if (line[byteOffset] == '\t')
               {
                    const auto tabWidth = 8 - (displayColumn % 8);
                    expanded.text.append(tabWidth, ' ');
                    displayColumn += tabWidth;
                    byteOffset++;
                    expanded.displayColumnAtByte[byteOffset] = displayColumn;
                    continue;
               }

               const auto character = DecodeUtf8(line, byteOffset);
               for (std::size_t index = 1; index < character.byteCount; index++)
                    expanded.displayColumnAtByte[byteOffset + index] = displayColumn;

               expanded.text.append(line.substr(byteOffset, character.byteCount));
               displayColumn += DisplayWidth(character.value);
               byteOffset += character.byteCount;
               expanded.displayColumnAtByte[byteOffset] = displayColumn;
          }

          return expanded;
     }

     class SourceLineCache
     {
     public:
          explicit SourceLineCache(const std::string_view fileName)
          {
               if (!fileName.empty()) this->_file.open(std::string{fileName});
          }

          [[nodiscard]] const std::string* Get(const std::size_t line)
          {
               if (line == 0 || !this->_file.is_open()) return nullptr;

               while (this->_lines.size() < line && !this->_finished)
               {
                    std::string sourceLine;
                    if (!std::getline(this->_file, sourceLine))
                    {
                         this->_finished = true;
                         break;
                    }
                    if (!sourceLine.empty() && sourceLine.back() == '\r') sourceLine.pop_back();
                    this->_lines.push_back(std::move(sourceLine));
               }

               return line <= this->_lines.size() ? &this->_lines[line - 1] : nullptr;
          }

     private:
          std::ifstream _file{};
          std::vector<std::string> _lines{};
          bool _finished{};
     };

     struct FileRenderState
     {
          explicit FileRenderState(const std::string_view fileName) : sourceLines(fileName)
          {
          }

          SourceLineCache sourceLines;
          std::unordered_map<std::size_t, ExpandedSourceLine> expandedLines{};
          std::unordered_map<std::size_t, std::size_t> sourceLineCounts{};
          std::unordered_set<std::size_t> printedLines{};
          std::size_t caretSuppressedLine{};
     };

     class RendererContext
     {
     public:
          explicit RendererContext(const std::string_view fileName) : _fileName(fileName), _useUnicode(IsUtf8Locale())
          {
          }

          [[nodiscard]] std::string_view FileName(const ecpps::Location& source) const noexcept
          {
               return source.fileName != nullptr && !source.fileName->empty() ? *source.fileName : this->_fileName;
          }

          [[nodiscard]] bool UseUnicode(void) const noexcept
          {
               return this->_useUnicode;
          }

          [[nodiscard]] const ExpandedSourceLine* GetExpandedLine(const ecpps::Location& source)
          {
               auto& state = this->StateFor(source);
               if (const auto found = state.expandedLines.find(source.line); found != state.expandedLines.end())
                    return &found->second;

               const auto* sourceLine = state.sourceLines.Get(source.line);
               if (sourceLine == nullptr) return nullptr;

               const auto insertedLine =
                    state.expandedLines.try_emplace(source.line, ExpandSourceLine(*sourceLine)).first;
               return &insertedLine->second;
          }

          [[nodiscard]] bool HasPrintedLine(const ecpps::Location& source)
          {
               return this->StateFor(source).printedLines.contains(source.line);
          }

          [[nodiscard]] bool IsRepeatedSourceLine(const ecpps::Location& source)
          {
               const auto& sourceLineCounts = this->StateFor(source).sourceLineCounts;
               if (const auto found = sourceLineCounts.find(source.line); found != sourceLineCounts.end())
                    return found->second > 1;
               return false;
          }

          void SuppressCaretLine(const ecpps::Location& source)
          {
               this->StateFor(source).caretSuppressedLine = source.line;
          }

          [[nodiscard]] bool IsCaretSuppressed(const ecpps::Location& source)
          {
               return source.line != 0 && source.line == this->StateFor(source).caretSuppressedLine;
          }

          void CountSourceLine(const ecpps::Location& source)
          {
               if (source.line != 0) this->StateFor(source).sourceLineCounts[source.line]++;
          }

          void MarkLinePrinted(const ecpps::Location& source)
          {
               this->StateFor(source).printedLines.insert(source.line);
          }

     private:
          [[nodiscard]] FileRenderState& StateFor(const ecpps::Location& source)
          {
               const auto fileName = this->FileName(source);
               auto [state, inserted] = this->_files.try_emplace(std::string{fileName});
               if (inserted) state->second = std::make_unique<FileRenderState>(fileName);
               return *state->second;
          }

          std::string _fileName;
          std::unordered_map<std::string, std::unique_ptr<FileRenderState>> _files{};
          bool _useUnicode{};
     };

     using TreePath = std::vector<bool>;

     [[nodiscard]] std::string_view RailGlyph(const bool useUnicode) noexcept
     {
          return useUnicode ? "┃" : "|";
     }

     void PrintFramePrefix(const TreePath& path, const std::size_t depth, const bool useUnicode)
     {
          const auto rail = RailGlyph(useUnicode);
          for (std::size_t index = 0; index < depth; index++)
          {
               const auto continues = index < path.size() && path[index];
               if (continues) std::print(stderr, "{}    ", rail);
               else
                    std::print(stderr, "     ");
          }

          std::print(stderr, "{} ", rail);
     }

     void PrintBranchPrefix(const TreePath& path, const std::size_t depth, const bool isLastSibling,
                            const bool useUnicode)
     {
          const auto rail = RailGlyph(useUnicode);
          for (std::size_t index = 0; index + 1 < depth; index++)
          {
               const auto continues = index < path.size() && path[index];
               if (continues) std::print(stderr, "{}    ", rail);
               else
                    std::print(stderr, "     ");
          }

          if (useUnicode) std::print(stderr, "{}━━━━┓ ", isLastSibling ? "┗" : "┣");
          else
               std::print(stderr, "{}--- ", isLastSibling ? "+" : "|");
     }

     [[nodiscard]] std::size_t ColumnForPosition(const ExpandedSourceLine& line, const std::size_t position) noexcept
     {
          if (position == 0) return 0;
          return line.DisplayColumn(position - 1) + 1;
     }

     [[nodiscard]] std::string FormatLocation(const std::string_view fileName, const ecpps::Location& source,
                                              const ExpandedSourceLine* expandedLine)
     {
          std::string location{fileName};
          if (source.line == 0) return location;

          if (!location.empty()) location.push_back(':');
          location += std::to_string(source.line);
          if (source.position != 0)
          {
               location.push_back(':');
               location += std::to_string(expandedLine == nullptr ? source.position
                                                                  : ColumnForPosition(*expandedLine, source.position));
          }
          return location;
     }

     struct CaretRange
     {
          std::size_t startColumn{};
          std::size_t width{};
     };

     [[nodiscard]] std::optional<CaretRange> MakeCaretRange(const ExpandedSourceLine& line,
                                                            const ecpps::Location& source) noexcept
     {
          if (source.position == 0 || source.position - 1 > line.displayColumnAtByte.size() - 1) return std::nullopt;

          const auto startByte = source.position - 1;
          const auto startColumn = line.DisplayColumn(startByte);
          if (source.endPosition < source.position) return CaretRange{.startColumn = startColumn, .width = 1};

          const auto endColumn = line.DisplayColumn(source.endPosition);
          return CaretRange{.startColumn = startColumn, .width = std::max<std::size_t>(1, endColumn - startColumn)};
     }

     [[nodiscard]] std::string_view TrimHorizontalWhitespace(const std::string_view line) noexcept
     {
          constexpr std::string_view whitespace{" \t\r"};
          const auto first = line.find_first_not_of(whitespace);
          if (first == std::string_view::npos) return {};
          return line.substr(first, line.find_last_not_of(whitespace) - first + 1);
     }

     void HideTemplateImplementationScopes(std::string& message)
     {
          constexpr std::string_view implementationScope{"__ecpps_template_"};
          std::size_t position{};
          while ((position = message.find(implementationScope, position)) != std::string::npos)
          {
               const auto separator = message.find("::", position + implementationScope.size());
               if (separator == std::string::npos) break;
               message.erase(position, separator + 2 - position);
          }
     }

     void PrintMessage(const std::string_view message, const std::size_t depth, const TreePath& path,
                       const bool useUnicode)
     {
          std::size_t start = 0;
          bool firstLine = true;
          while (start <= message.size())
          {
               const auto end = message.find('\n', start);
               const auto line =
                    message.substr(start, end == std::string_view::npos ? message.size() - start : end - start);
               if (!firstLine)
               {
                    PrintFramePrefix(path, depth, useUnicode);
               }
               std::print(stderr, "{}", TrimHorizontalWhitespace(line));

               if (end == std::string_view::npos) break;
               std::print(stderr, "\n");
               start = end + 1;
               firstLine = false;
          }
          std::print(stderr, "\n");
     }

     void PrintSourceFrame(const ExpandedSourceLine& line, const ecpps::Location& source,
                           const ecpps::diagnostics::DiagnosticsLevel level, const std::size_t depth,
                           const TreePath& path, RendererContext& context)
     {
          const auto lineNumber = std::to_string(source.line);
          const auto alreadyPrinted = context.HasPrintedLine(source);
          if (!alreadyPrinted)
          {
               PrintFramePrefix(path, depth, context.UseUnicode());
               std::print(stderr, "{}| {}\n", lineNumber, line.text);
               context.MarkLinePrinted(source);
          }

          if (alreadyPrinted || context.IsRepeatedSourceLine(source) || context.IsCaretSuppressed(source)) return;

          const auto range = MakeCaretRange(line, source);
          if (!range) return;

          PrintFramePrefix(path, depth, context.UseUnicode());
          std::print(stderr, "{}| {}{}{}{}\n", std::string(lineNumber.size(), ' '),
                     std::string(range->startColumn, ' '), ColourFor(level), std::string(range->width, '^'),
                     ResetColour);
     }

     void CountSourceLines(const ecpps::diagnostics::DiagnosticsMessage& diagnostic, RendererContext& context)
     {
          context.CountSourceLine(diagnostic->Source());
          for (const auto& subDiagnostic : diagnostic->SubDiagnostics()) CountSourceLines(subDiagnostic, context);
     }

     [[nodiscard]] bool ShareSourceLine(const std::vector<ecpps::diagnostics::DiagnosticsMessage>& diagnostics,
                                        const RendererContext& context)
     {
          if (diagnostics.size() < 2) return false;
          const auto& source = diagnostics.front()->Source();
          if (source.line == 0) return false;
          return std::ranges::all_of(diagnostics,
                                     [&context, &source](const auto& diagnostic)
                                     {
                                          const auto& candidate = diagnostic->Source();
                                          return candidate.line == source.line &&
                                                 context.FileName(candidate) == context.FileName(source);
                                     });
     }

     enum struct PrefixKind : std::uint8_t
     {
          Root,
          Branch,
          Continuation,
     };

     struct SourceFiles
     {
          std::mutex mutex;
          std::unordered_multimap<std::string, ecpps::Location> entries;
     };

     SourceFiles& GetSourceFiles(void)
     {
          static SourceFiles files{};
          return files;
     }

     [[nodiscard]] ecpps::Location IncludedFrom(const std::string* fileName)
     {
          if (fileName == nullptr) return {};
          auto& files = GetSourceFiles();
          const std::scoped_lock lock{files.mutex};
          const auto [first, last] = files.entries.equal_range(*fileName);
          for (const auto& [name, parent] : std::ranges::subrange(first, last))
               if (&name == fileName) return parent;
          return {};
     }

     void PrintDiagnosticNode(const ecpps::diagnostics::DiagnosticsMessage& diagnostic, const std::size_t depth,
                              const TreePath& path, const PrefixKind prefixKind, const bool isLastSibling,
                              RendererContext& context)
     {
          const auto level = diagnostic->Level();
          const auto source = diagnostic->Source();
          const auto* expandedLine = source.line == 0 ? nullptr : context.GetExpandedLine(source);
          const auto location = FormatLocation(context.FileName(source), source, expandedLine);
          const auto colour = ColourFor(level);

          if (prefixKind == PrefixKind::Root) std::print(stderr, "{} ", RailGlyph(context.UseUnicode()));
          else if (prefixKind == PrefixKind::Branch)
               PrintBranchPrefix(path, depth, isLastSibling, context.UseUnicode());
          else
               PrintFramePrefix(path, depth, context.UseUnicode());

          if (location.empty()) std::print(stderr, "{}{}: {}", colour, LabelFor(level), ResetColour);
          else
               std::print(stderr, "{}{} {}: {}", colour, location, LabelFor(level), ResetColour);

          auto message = diagnostic->Message();
          HideTemplateImplementationScopes(message);
          PrintMessage(message, depth, path, context.UseUnicode());

          if (expandedLine != nullptr) PrintSourceFrame(*expandedLine, source, level, depth, path, context);

          const auto& subDiagnostics = diagnostic->SubDiagnostics();
          if (ShareSourceLine(subDiagnostics, context))
          {
               for (std::size_t index = 0; index < subDiagnostics.size(); index++)
               {
                    auto subPath = path;
                    if (index == 0)
                    {
                         subPath.push_back(true);
                         PrintDiagnosticNode(subDiagnostics[index], depth + 1, subPath, PrefixKind::Branch, true,
                                             context);
                    }
                    else
                    {
                         subPath.push_back(false);
                         PrintDiagnosticNode(subDiagnostics[index], depth + 1, subPath, PrefixKind::Continuation,
                                             index + 1 == subDiagnostics.size(), context);
                    }
               }
               return;
          }

          for (std::size_t index = 0; index < subDiagnostics.size(); index++)
          {
               if (prefixKind == PrefixKind::Root && subDiagnostics.size() > 1 && index + 1 == subDiagnostics.size())
                    std::print(stderr, "{}\n", RailGlyph(context.UseUnicode()));

               auto subPath = path;
               subPath.push_back(index + 1 < subDiagnostics.size());
               PrintDiagnosticNode(subDiagnostics[index], depth + 1, subPath, PrefixKind::Branch,
                                   index + 1 == subDiagnostics.size(), context);
          }
     }
} // namespace

const std::string* ecpps::InternSourceFileName(const std::string_view fileName)
{
     return InternSourceFileName(fileName, {});
}

const std::string* ecpps::InternSourceFileName(const std::string_view fileName, const Location includedFrom)
{
     auto& files = GetSourceFiles();
     const std::scoped_lock lock{files.mutex};
     const std::string name{fileName};
     const auto [first, last] = files.entries.equal_range(name);
     for (const auto& [path, parent] : std::ranges::subrange(first, last))
     {
          if (parent.fileName == includedFrom.fileName && parent.line == includedFrom.line &&
              parent.position == includedFrom.position)
               return &path;
     }
     return &files.entries.emplace(name, includedFrom)->first;
}

ecpps::diagnostics::IDiagnosticsBase::~IDiagnosticsBase(void) = default;

std::string ecpps::diagnostics::InternalCompilerError::Message(void) const noexcept
{
     std::string built = this->_message;
     for (const auto& function : this->_trace) built += "\n" + function;
     return built;
}

std::string ecpps::diagnostics::TypeError::Message(void) const noexcept
{
     return this->_message;
}
std::string ecpps::diagnostics::ConstantEvaluationError::Message(void) const noexcept
{
     return this->_message;
}
std::string ecpps::diagnostics::ConstantEvaluationWarning::Message(void) const noexcept
{
     return this->_message;
}

std::string ecpps::diagnostics::UnresolvedSymbolError::Message(void) const noexcept
{
     return "Unresolved symbol " + this->_symbol + ": " + this->_message;
}

std::string ecpps::diagnostics::SyntaxError::Message(void) const noexcept
{
     return this->_message;
}

ecpps::diagnostics::DiagnosticsMessage ecpps::diagnostics::MakeIncludeNote(const Location source)
{
     const auto parent = IncludedFrom(source.fileName);
     if (parent.line == 0) return nullptr;
     return std::make_unique<Information>("include", "included in this file", parent);
}

void ecpps::diagnostics::PrintDiagnostic(const std::string& fileName, const DiagnosticsMessage& diagnostic,
                                         const std::size_t indent, const std::size_t lastPrintedLine)
{
     RendererContext context{fileName};
     if (!diagnostic->SubDiagnostics().empty()) context.SuppressCaretLine(diagnostic->Source());
     CountSourceLines(diagnostic, context);
     if (lastPrintedLine != 0) context.MarkLinePrinted(Location{lastPrintedLine, 0, 0});

     const TreePath path(indent, false);
     PrintDiagnosticNode(diagnostic, indent, path, indent == 0 ? PrefixKind::Root : PrefixKind::Branch, true, context);
}

namespace ecpps::detail
{
     [[nodiscard]] std::size_t DamerauLevenshteinDistance(std::string_view string1, std::string_view string2,
                                                          const std::size_t maximumDistance)
     {
          const std::size_t lengthDifference =
               string1.size() > string2.size() ? string1.size() - string2.size() : string2.size() - string1.size();
          if (lengthDifference > maximumDistance) return maximumDistance + 1;

          while (!string1.empty() && !string2.empty() && string1.front() == string2.front())
          {
               string1.remove_prefix(1);
               string2.remove_prefix(1);
          }

          while (!string1.empty() && !string2.empty() && string1.back() == string2.back())
          {
               string1.remove_suffix(1);
               string2.remove_suffix(1);
          }

          if (string1.size() < string2.size()) std::swap(string1, string2);

          const std::size_t rowCount = string1.size();
          const std::size_t columnCount = string2.size();
          if (rowCount - columnCount > maximumDistance) return maximumDistance + 1;
          if (rowCount == 0) return 0;

          const std::size_t overLimit = maximumDistance + 1;
          const std::size_t cap = (maximumDistance * 2) + 2;
          const std::size_t width = columnCount + 1;

          std::vector<std::size_t> rows(width * 3, cap);
          auto* previousPrevious = rows.data();
          auto* previous = previousPrevious + width;
          auto* current = previous + width;

          for (std::size_t column = 0; column <= columnCount && column <= maximumDistance; column++)
               previous[column] = column * 2;

          const auto addCapped = [cap](const std::size_t value, const std::size_t cost)
          {
               return value >= cap - cost ? cap : value + cost;
          };
          const auto lower = [](const char value)
          {
               return std::tolower(static_cast<unsigned char>(value));
          };

          for (std::size_t row = 1; row <= rowCount; row++)
          {
               const std::size_t firstColumn = row > maximumDistance ? row - maximumDistance : 0;
               const std::size_t lastColumn =
                    row >= columnCount || maximumDistance >= columnCount - row ? columnCount : row + maximumDistance;
               if (firstColumn != 0) current[firstColumn - 1] = cap;

               for (std::size_t column = firstColumn; column <= lastColumn; column++)
               {
                    if (column == 0)
                    {
                         current[column] = addCapped(previous[column], 2);
                         continue;
                    }

                    const char left = string1[row - 1];
                    const char right = string2[column - 1];
                    const int foldedLeft = lower(left);
                    const int foldedRight = lower(right);
                    const std::size_t substitutionCost = left == right ? 0 : foldedLeft == foldedRight ? 1 : 2;

                    auto distance = std::min(addCapped(previous[column], 2), addCapped(current[column - 1], 2));
                    distance = std::min(distance, addCapped(previous[column - 1], substitutionCost));

                    if (row > 1 && column > 1 && foldedLeft == lower(string2[column - 2]) &&
                        lower(string1[row - 2]) == foldedRight)
                         distance = std::min(distance, addCapped(previousPrevious[column - 2], 2));

                    current[column] = distance;
               }

               auto* const reused = previousPrevious;
               previousPrevious = previous;
               previous = current;
               current = reused;
          }

          return previous[columnCount] >= cap ? overLimit : previous[columnCount] / 2;
     }
} // namespace ecpps::detail
