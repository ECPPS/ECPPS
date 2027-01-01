#include <Diagnostics/Diagnostics.h>
#include <Diagnostics/Error.h>
#include <Parsing/Preprocessor.h>

#include <catch2/catch_all.hpp>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

#ifdef _WIN32
#include <io.h>
#else
#include <unistd.h>
#endif

namespace
{
     [[nodiscard]] int FileDescriptor(std::FILE* file)
     {
#ifdef _WIN32
          return _fileno(file);
#else
          return ::fileno(file);
#endif
     }

     [[nodiscard]] int DuplicateDescriptor(const int descriptor)
     {
#ifdef _WIN32
          return _dup(descriptor);
#else
          return ::dup(descriptor);
#endif
     }

     [[nodiscard]] int DuplicateDescriptorTo(const int source, const int destination)
     {
#ifdef _WIN32
          return _dup2(source, destination);
#else
          return ::dup2(source, destination);
#endif
     }

     void CloseDescriptor(const int descriptor)
     {
#ifdef _WIN32
          _close(descriptor);
#else
          ::close(descriptor);
#endif
     }

     class StderrCapture
     {
     public:
          StderrCapture(void) : _capture{std::tmpfile()}
          {
               if (this->_capture == nullptr) throw std::runtime_error{"Could not create a temporary output file"};

               std::fflush(stderr);
               this->_stderrDescriptor = FileDescriptor(stderr);
               this->_savedDescriptor = DuplicateDescriptor(this->_stderrDescriptor);
               if (this->_savedDescriptor < 0)
               {
                    std::fclose(this->_capture);
                    this->_capture = nullptr;
                    throw std::runtime_error{"Could not duplicate stderr"};
               }

               if (DuplicateDescriptorTo(FileDescriptor(this->_capture), this->_stderrDescriptor) < 0)
               {
                    CloseDescriptor(this->_savedDescriptor);
                    this->_savedDescriptor = -1;
                    std::fclose(this->_capture);
                    this->_capture = nullptr;
                    throw std::runtime_error{"Could not capture stderr"};
               }
          }

          StderrCapture(const StderrCapture&) = delete;
          StderrCapture& operator=(const StderrCapture&) = delete;

          ~StderrCapture(void)
          {
               this->Restore();
               if (this->_capture != nullptr) std::fclose(this->_capture);
          }

          [[nodiscard]] std::string Read(void)
          {
               std::fflush(stderr);
               if (std::fseek(this->_capture, 0, SEEK_END) != 0)
                    throw std::runtime_error{"Could not seek captured stderr"};

               const auto size = std::ftell(this->_capture);
               if (size < 0 || std::fseek(this->_capture, 0, SEEK_SET) != 0)
                    throw std::runtime_error{"Could not read captured stderr"};

               std::string output(static_cast<std::size_t>(size), '\0');
               if (!output.empty() && std::fread(output.data(), 1, output.size(), this->_capture) != output.size())
                    throw std::runtime_error{"Could not read captured stderr"};
               return output;
          }

     private:
          void Restore(void) noexcept
          {
               if (this->_savedDescriptor < 0) return;

               std::fflush(stderr);
               [[maybe_unused]] const auto duplicateResult =
                    DuplicateDescriptorTo(this->_savedDescriptor, this->_stderrDescriptor);
               CloseDescriptor(this->_savedDescriptor);
               this->_savedDescriptor = -1;
          }

          std::FILE* _capture{};
          int _stderrDescriptor{-1};
          int _savedDescriptor{-1};
     };

     class TemporarySourceFile
     {
     public:
          explicit TemporarySourceFile(const std::string_view contents)
          {
               static std::atomic_uint64_t sequence{};
               const auto timestamp = std::chrono::steady_clock::now().time_since_epoch().count();
               this->_path =
                    std::filesystem::temp_directory_path() / ("ecpps-diagnostics-" + std::to_string(timestamp) + "-" +
                                                              std::to_string(sequence.fetch_add(1)) + ".cpp");

               std::ofstream file{this->_path, std::ios::binary};
               if (!file.is_open()) throw std::runtime_error{"Could not create a temporary source file"};
               file.write(contents.data(), static_cast<std::streamsize>(contents.size()));
               if (!file) throw std::runtime_error{"Could not write a temporary source file"};
          }

          TemporarySourceFile(const TemporarySourceFile&) = delete;
          TemporarySourceFile& operator=(const TemporarySourceFile&) = delete;

          ~TemporarySourceFile(void)
          {
               std::error_code error;
               std::filesystem::remove(this->_path, error);
          }

          [[nodiscard]] const std::filesystem::path& Path(void) const noexcept
          {
               return this->_path;
          }

     private:
          std::filesystem::path _path{};
     };

     class ScopedEnvironmentVariable
     {
     public:
          ScopedEnvironmentVariable(std::string name, const std::string& value) : _name(std::move(name))
          {
               if (const char* existing = std::getenv(this->_name.c_str()); existing != nullptr)
                    this->_previous = existing;
               this->Set(value.c_str());
          }

          ScopedEnvironmentVariable(const ScopedEnvironmentVariable&) = delete;
          ScopedEnvironmentVariable& operator=(const ScopedEnvironmentVariable&) = delete;

          ~ScopedEnvironmentVariable(void)
          {
               this->Set(this->_previous ? this->_previous->c_str() : nullptr);
          }

     private:
          void Set(const char* value) const noexcept
          {
#ifdef _WIN32
               _putenv_s(this->_name.c_str(), value == nullptr ? "" : value);
#else
               if (value == nullptr) unsetenv(this->_name.c_str());
               else
                    setenv(this->_name.c_str(), value, 1);
#endif
          }

          std::string _name;
          std::optional<std::string> _previous{};
     };

     [[nodiscard]] std::string Render(const std::filesystem::path& path,
                                      const ecpps::diagnostics::DiagnosticsMessage& diagnostic)
     {
          StderrCapture capture;
          ecpps::diagnostics::PrintDiagnostic(path.string(), diagnostic);
          return capture.Read();
     }

     [[nodiscard]] std::size_t CountOccurrences(const std::string_view text, const std::string_view needle)
     {
          std::size_t count = 0;
          std::size_t position = 0;
          while ((position = text.find(needle, position)) != std::string_view::npos)
          {
               ++count;
               position += needle.size();
          }
          return count;
     }

     [[nodiscard]] std::string StripAnsi(const std::string_view text)
     {
          std::string output;
          output.reserve(text.size());
          bool inEscapeSequence = false;
          bool sawControlSequenceIntroducer = false;
          for (const char character : text)
          {
               if (!inEscapeSequence && character == '\x1b')
               {
                    inEscapeSequence = true;
                    sawControlSequenceIntroducer = false;
                    continue;
               }
               if (inEscapeSequence)
               {
                    if (!sawControlSequenceIntroducer) sawControlSequenceIntroducer = character == '[';
                    else if (character >= '@' && character <= '~')
                         inEscapeSequence = false;
                    continue;
               }
               output.push_back(character);
          }
          return output;
     }
} // namespace

TEST_CASE("Diagnostics show nested include sites", "[unit][diagnostics]")
{
     TemporarySourceFile leaf{"bad\n"};
     TemporarySourceFile header{"\n#include \"" + leaf.Path().filename().string() + "\"\n"};
     const auto contents = "\n\n#include \"" + header.Path().filename().string() + "\"\n";
     TemporarySourceFile source{contents};
     ecpps::StringPool pool{};
     std::vector<ecpps::MacroReplacement> macros{};
     const auto tokens = ecpps::Preprocessor{pool}.Parse(contents, macros, source.Path().string());
     REQUIRE_FALSE(tokens.empty());
     ecpps::diagnostics::DiagnosticsMessage diagnostic{
          std::make_unique<ecpps::diagnostics::TypeError>("bad type", tokens.front().source)};
     REQUIRE(diagnostic->SubDiagnostics().size() == 1);
     const auto& headerNote = diagnostic->SubDiagnostics().front();
     CHECK(headerNote->Level() == ecpps::diagnostics::DiagnosticsLevel::Information);
     REQUIRE(headerNote->SubDiagnostics().size() == 1);
     const auto& sourceNote = headerNote->SubDiagnostics().front();
     CHECK(sourceNote->Level() == ecpps::diagnostics::DiagnosticsLevel::Information);
     CHECK(sourceNote->SubDiagnostics().empty());

     const auto output = StripAnsi(Render(source.Path(), diagnostic));
     CHECK(output.contains(canonical(leaf.Path()).string() + ":1:1 error: bad type"));
     CHECK(output.contains(canonical(header.Path()).string() + ":2:1 note: included in this file"));
     CHECK(output.contains(source.Path().string() + ":3:1 note: included in this file"));
}

TEST_CASE("Diagnostics omit carets for shared source lines", "[unit][diagnostics]")
{
     TemporarySourceFile source{"    return add(1);\n"};
     auto error = std::make_unique<ecpps::diagnostics::TypeError>("  bad call  ", ecpps::Location{1, 12, 14});
     error->SubDiagnostics().push_back(std::make_unique<ecpps::diagnostics::Information>(
          "candidate", "  Candidate: add(int)  ", ecpps::Location{1, 12, 14}));
     ecpps::diagnostics::DiagnosticsMessage diagnostic{std::move(error)};

     const auto output = Render(source.Path(), diagnostic);
     const auto readable = StripAnsi(output);

     CHECK((readable.contains(source.Path().string() + ":1:12 error: bad call")));
     CHECK((readable.contains(source.Path().string() + ":1:12 note: Candidate: add(int)")));
     CHECK((!(readable.contains("type-error"))));
     CHECK((!(readable.contains("candidate :"))));
     CHECK((CountOccurrences(output, "1| ") == 1));
     CHECK((CountOccurrences(output, "^") == 0));
     CHECK((output.contains("\x1b[31m" + source.Path().string() + ":1:12 error: \x1b[0m")));
     CHECK((output.contains("\x1b[36m" + source.Path().string() + ":1:12 note: \x1b[0m")));
}

TEST_CASE("Diagnostics omit root call-site carets and retain candidate carets", "[unit][diagnostics]")
{
     ScopedEnvironmentVariable locale{"LC_ALL", "C.UTF-8"};
     TemporarySourceFile source{"int f();\n"
                                "void g() { f(1); }\n"};
     auto error = std::make_unique<ecpps::diagnostics::TypeError>("No matching overload", ecpps::Location{2, 12, 16});
     error->SubDiagnostics().push_back(std::make_unique<ecpps::diagnostics::Information>(
          "candidate", "Candidate: f(int)", ecpps::Location{1, 5, 5}));

     const auto output = StripAnsi(Render(source.Path(), ecpps::diagnostics::DiagnosticsMessage{std::move(error)}));

     CHECK((output.contains("┃ 2| void g() { f(1); }\n")));
     CHECK((CountOccurrences(output, "^") == 1));
}

TEST_CASE("Diagnostics merge sibling branches and preserve declaration carets", "[unit][diagnostics]")
{
     ScopedEnvironmentVariable locale{"LC_ALL", "C.UTF-8"};
     TemporarySourceFile source{"// Example\n"
                                "int add(int);\n"
                                "int add(int, int);\n"
                                "int add(int, int, int*);\n"
                                "\n"
                                "int square(int num)\n"
                                "{\n"
                                "     return add(1, 2, 3);\n"
                                "}\n"};

     auto error = std::make_unique<ecpps::diagnostics::UnresolvedSymbolError>("add", "Unresolved function add",
                                                                              ecpps::Location{8, 13, 16});

     auto oneArgument = std::make_unique<ecpps::diagnostics::Information>("candidate", "Candidate: add(int) -> int",
                                                                          ecpps::Location{2, 2, 14});
     oneArgument->SubDiagnostics().push_back(std::make_unique<ecpps::diagnostics::Information>(
          "note", "Expected 1 argument, got 3", ecpps::Location{8, 13, 16}));
     oneArgument->SubDiagnostics().push_back(std::make_unique<ecpps::diagnostics::Information>(
          "note", "Argument 2 has no corresponding parameter", ecpps::Location{8, 20, 21}));
     oneArgument->SubDiagnostics().push_back(std::make_unique<ecpps::diagnostics::Information>(
          "note", "Argument 3 has no corresponding parameter", ecpps::Location{8, 23, 24}));
     error->SubDiagnostics().push_back(std::move(oneArgument));

     auto twoArguments = std::make_unique<ecpps::diagnostics::Information>(
          "candidate", "Candidate: add(int, int) -> int", ecpps::Location{3, 1, 19});
     twoArguments->SubDiagnostics().push_back(std::make_unique<ecpps::diagnostics::Information>(
          "note", "Expected 2 arguments, got 3", ecpps::Location{8, 13, 16}));
     twoArguments->SubDiagnostics().push_back(std::make_unique<ecpps::diagnostics::Information>(
          "note", "Argument 3 has no corresponding parameter", ecpps::Location{8, 23, 24}));
     error->SubDiagnostics().push_back(std::move(twoArguments));

     auto threeArguments = std::make_unique<ecpps::diagnostics::Information>(
          "candidate", "Candidate: add(int, int, int*) -> int", ecpps::Location{4, 1, 25});
     threeArguments->SubDiagnostics().push_back(std::make_unique<ecpps::diagnostics::Information>(
          "note", "Argument 3 of type 'int' cannot convert to parameter '<unnamed>' of type 'int*'",
          ecpps::Location{8, 23, 26}));
     error->SubDiagnostics().push_back(std::move(threeArguments));

     const auto output = StripAnsi(Render(source.Path(), ecpps::diagnostics::DiagnosticsMessage{std::move(error)}));
     const auto path = source.Path().string();
     const std::string expected =
          "┃ " + path +
          ":8:13 error: Unresolved symbol add: Unresolved function add\n"
          "┃ 8|      return add(1, 2, 3);\n"
          "┣━━━━┓ " +
          path +
          ":2:2 note: Candidate: add(int) -> int\n"
          "┃    ┃ 2| int add(int);\n"
          "┃    ┃  |  ^^^^^^^^^^^^\n"
          "┃    ┗━━━━┓ " +
          path +
          ":8:13 note: Expected 1 argument, got 3\n"
          "┃         ┃ " +
          path +
          ":8:20 note: Argument 2 has no corresponding parameter\n"
          "┃         ┃ " +
          path +
          ":8:23 note: Argument 3 has no corresponding parameter\n"
          "┣━━━━┓ " +
          path +
          ":3:1 note: Candidate: add(int, int) -> int\n"
          "┃    ┃ 3| int add(int, int);\n"
          "┃    ┃  | ^^^^^^^^^^^^^^^^^^\n"
          "┃    ┗━━━━┓ " +
          path +
          ":8:13 note: Expected 2 arguments, got 3\n"
          "┃         ┃ " +
          path +
          ":8:23 note: Argument 3 has no corresponding parameter\n"
          "┃\n"
          "┗━━━━┓ " +
          path +
          ":4:1 note: Candidate: add(int, int, int*) -> int\n"
          "     ┃ 4| int add(int, int, int*);\n"
          "     ┃  | ^^^^^^^^^^^^^^^^^^^^^^^^\n"
          "     ┗━━━━┓ " +
          path + ":8:23 note: Argument 3 of type 'int' cannot convert to parameter '<unnamed>' of type 'int*'\n";

     CHECK((output == expected));
}

TEST_CASE("Diagnostics trim message lines and preserve continuation lines", "[unit][diagnostics]")
{
     TemporarySourceFile source{"value\n"};
     ecpps::diagnostics::DiagnosticsMessage diagnostic =
          std::make_unique<ecpps::diagnostics::TypeError>("  bad value  \n  trace frame\t ", ecpps::Location{1, 1, 1});

     const auto output = Render(source.Path(), diagnostic);
     const auto readable = StripAnsi(output);

     CHECK((readable.contains("error: bad value\n")));
     CHECK((readable.contains("trace frame\n")));
     CHECK((!(readable.contains("  bad value  "))));
}

TEST_CASE("Diagnostics align visual columns for tabs and wide UTF-8 characters", "[unit][diagnostics]")
{
     TemporarySourceFile source{"\t界x\n"};
     ecpps::diagnostics::DiagnosticsMessage diagnostic =
          std::make_unique<ecpps::diagnostics::TypeError>("wide character", ecpps::Location{1, 5, 5});

     const auto output = Render(source.Path(), diagnostic);
     const auto readable = StripAnsi(output);

     CHECK((readable.contains(source.Path().string() + ":1:11 error: wide character")));
     CHECK((readable.contains("1|         界x")));
}

TEST_CASE("Diagnostics clamp invalid source ranges to one caret", "[unit][diagnostics]")
{
     TemporarySourceFile source{"abcdef\n"};
     ecpps::diagnostics::DiagnosticsMessage diagnostic =
          std::make_unique<ecpps::diagnostics::TypeError>("invalid range", ecpps::Location{1, 3, 0});

     const auto output = Render(source.Path(), diagnostic);
     const auto readable = StripAnsi(output);

     CHECK((readable.contains(source.Path().string() + ":1:3 error: invalid range")));
     CHECK((CountOccurrences(output, "^") == 1));
}

TEST_CASE("Diagnostics use ASCII rails when the locale is not UTF-8", "[unit][diagnostics]")
{
     ScopedEnvironmentVariable locale{"LC_ALL", "C"};
     auto error = std::make_unique<ecpps::diagnostics::TypeError>("root", ecpps::Location{});
     error->SubDiagnostics().push_back(
          std::make_unique<ecpps::diagnostics::Information>("hint", "child", ecpps::Location{}));
     ecpps::diagnostics::DiagnosticsMessage diagnostic{std::move(error)};

     const auto output = Render({}, diagnostic);

     CHECK((output.contains("| \x1b[31merror: \x1b[0mroot")));
     CHECK((output.contains("+--- \x1b[36mnote: \x1b[0mchild")));
}

TEST_CASE("Warnings use the warning label and colour", "[unit][diagnostics]")
{
     ecpps::diagnostics::DiagnosticsMessage diagnostic =
          std::make_unique<ecpps::diagnostics::Warning>("unused-variable", "unused value", ecpps::Location{});

     const auto output = Render({}, diagnostic);
     const auto readable = StripAnsi(output);

     CHECK((readable.contains("warning: unused value")));
     CHECK((output.contains("\x1b[33mwarning: \x1b[0m")));
}

TEST_CASE("Diagnostics retain a location when source text is unavailable", "[unit][diagnostics]")
{
     const auto timestamp = std::chrono::steady_clock::now().time_since_epoch().count();
     const auto missingPath =
          std::filesystem::temp_directory_path() / ("ecpps-diagnostics-missing-" + std::to_string(timestamp) + ".cpp");
     ecpps::diagnostics::DiagnosticsMessage diagnostic =
          std::make_unique<ecpps::diagnostics::TypeError>("missing source", ecpps::Location{1, 4, 4});

     const auto output = Render(missingPath, diagnostic);
     const auto readable = StripAnsi(output);

     CHECK((readable.contains(missingPath.string() + ":1:4 error: missing source")));
     CHECK((!(readable.contains("1| "))));
     CHECK((!(output.contains('^'))));
}

TEST_CASE("Diagnostics read source locations from included files", "[unit][diagnostics]")
{
     TemporarySourceFile mainSource{"main source\n"};
     TemporarySourceFile headerSource{"utility header source\n"};
     const auto* headerFileName = ecpps::InternSourceFileName(headerSource.Path().string());

     auto error =
          std::make_unique<ecpps::diagnostics::TypeError>("header error", ecpps::Location{1, 1, 1, headerFileName});
     error->SubDiagnostics().push_back(std::make_unique<ecpps::diagnostics::Information>(
          "instantiation", "required from main", ecpps::Location{1, 1, 1}));

     const auto output = StripAnsi(Render(mainSource.Path(), ecpps::diagnostics::DiagnosticsMessage{std::move(error)}));

     CHECK((output.contains(headerSource.Path().string() + ":1:1 error: header error")));
     CHECK((output.contains("1| utility header source")));
     CHECK((output.contains(mainSource.Path().string() + ":1:1 note: required from main")));
     CHECK((output.contains("1| main source")));
}

TEST_CASE("Traced exceptions preserve the original stack and cause")
{
     const ecpps::TracedException original{std::runtime_error{"original failure"}};
     const auto copy = original; // NOLINT(performance-unnecessary-copy-initialization)
     REQUIRE_FALSE(original.Trace().empty());
     REQUIRE(copy.Trace().size() == original.Trace().size());
     REQUIRE(copy.Trace().front().instruction == original.Trace().front().instruction);
     REQUIRE_THROWS_AS(std::rethrow_exception(copy.Inner()), std::runtime_error);
}

TEST_CASE("Program traces preserve recursion and unwind to their parent", "[unit][trace]")
{
     using namespace ecpps::trace;
     ClearFailure();
     const Scope parent{"parent"};
     const auto before = Snapshot();
     CHECK(before.contains("parent"));
     try
     {
          const Scope child{"child"};
          const Scope recursive{"child"};
          const auto full = Snapshot();
          CHECK(full.find("parent") < full.find("child"));
          CHECK(full.find("child") != full.rfind("child"));
          throw std::runtime_error("unwind");
     }
     catch (const std::exception&)
     {
          CHECK(FailureTrace().contains("child"));
          CHECK(Snapshot() == before);
     }
     const Scope recovered{"recovered"};
     CHECK_FALSE(FailureTrace().contains("child"));
}

TEST_CASE("Trace snapshots own their frames and isolate threads", "[unit][trace]")
{
     const ecpps::trace::Scope parent{"caller"};
     const auto saved = []
     {
          const ecpps::trace::Scope local{"original"};
          return ecpps::TracedException{"nested"};
     }();
     CHECK(saved.ProgramTrace().contains("original"));
     CHECK_FALSE(ecpps::trace::Snapshot().contains("original"));
     std::string other;
     std::thread worker(
          [&]
          {
               const ecpps::trace::Scope local{"worker"};
               other = ecpps::trace::Snapshot();
          });
     worker.join();
     CHECK(other.contains("worker"));
     CHECK_FALSE(other.contains("caller"));
}
