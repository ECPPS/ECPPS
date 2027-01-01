#include <Execution/Context.h>
#include <Machine/ABI.h>
#include <Machine/Encoders/API/Target.h>
#include <Machine/Encoders/Context.h>
#include <Machine/Encoders/InstructionEncoder.h>
#include <Optimiser/selector.h>
#include <Shared/RangeCompat.h>
#include <TypeSystem/TypeBase.h>
#include <ecpps/platformlib/Console.h>
#include <ecpps/utilitieslib/Trace.h>

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <format>
#include <fstream>
#include <memory>
#include <print>
#include <ranges>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#include <CodeGeneration/CodeEmitter.h>
#include <CodeGeneration/PseudoAssembly.h>
#include <Debugger/Debugger.h>
#include <Diagnostics/Diagnostics.h>
#include <Execution/IR.h>
#include <FileSystem/IncludeDirectory.h>
#include <FileSystem/SourceScanner.h>
#include <Linker/Linker.h>
#include <Parsing/AST.h>
#include <Parsing/ASTContext.h>
#include <Parsing/Preprocessor.h>
#include <Parsing/SourceMap.h>
#include <Parsing/Tokeniser.h>
#include <Shared/Config.h>
#include <ecpps/platformlib/Runtime.h>

namespace ecpps::cli
{
     struct FileCloser
     {
          void operator()(std::FILE* file) const noexcept
          {
               if (file != nullptr) std::fclose(file);
          }
     };

     enum struct FileIterationStatus : bool
     {
          Success = true,
          Failure = false,
     };

     struct DiagnosticOutputState
     {
          std::string lastFileName{};
          bool hasPrinted{};
     };

     class StageOutput
     {
     public:
          StageOutput(const CompilerConfig& config, std::string_view header, bool headerInDump = false)
          {
               if (!config.dumpToFile)
               {
                    if (!header.empty())
                    {
                         std::println();
                         std::println("{}", header);
                    }

                    return;
               }

               _redirect = platformlib::RedirectStandardOutput(config.dumpFile);
               if (headerInDump && !header.empty()) std::println("{}", header);
          }

     private:
          std::unique_ptr<platformlib::OutputRedirect> _redirect;
     };

     [[nodiscard]] static bool IsDiagnosticsCritical(const diagnostics::DiagnosticsMessage& diagnostic,
                                                     const CompilerConfig& config)
     {
          return diagnostic->Level() == diagnostics::DiagnosticsLevel::Error ||
                 (config.warningsAreErrors && diagnostic->Level() == diagnostics::DiagnosticsLevel::Warning);
     }

     [[nodiscard]] static bool HasFatalDiagnostics(const SourceFile& source, const CompilerConfig& config)
     {
          return std::ranges::any_of(source.diagnostics.diagnosticsList,
                                     [&config](const auto& diagnostic)
                                     {
                                          return IsDiagnosticsCritical(diagnostic, config);
                                     });
     }

     static void PrintDiagnostics(SourceFile& source, DiagnosticOutputState& outputState)
     {
          for (const auto& diagnostic : source.diagnostics.diagnosticsList)
          {
               if (outputState.hasPrinted && outputState.lastFileName != source.name) std::println(stderr, "");
               diagnostics::PrintDiagnostic(source.name, diagnostic);
               outputState.lastFileName = source.name;
               outputState.hasPrinted = true;
          }
     }

     [[nodiscard]] static FileIterationStatus FinishDump(SourceFile& source, const CompilerConfig& config,
                                                         DiagnosticOutputState& outputState)
     {
          PrintDiagnostics(source, outputState);

          return HasFatalDiagnostics(source, config) ? FileIterationStatus::Failure : FileIterationStatus::Success;
     }

     static void PrintHexDump(std::span<const std::byte> bytes, std::size_t rowSize = 8)
     {
          if (bytes.empty()) return;

          const auto rows = (bytes.size() + rowSize - 1) / rowSize;

          for (std::size_t row = 0; row < rows; row++)
          {
               std::print("| ");

               const auto offset = row * rowSize;

               for (std::size_t column = 0; column < rowSize; column++)
               {
                    const auto byteOffset = offset + column;

                    if (byteOffset >= bytes.size()) std::print("   ");
                    else
                         std::print("{:02x} ", std::to_integer<unsigned int>(bytes[byteOffset]));
               }

               std::println("|");
          }
     }

     static void PrintStringTable(const CompilerConfig& config)
     {
          std::println();
          std::println("String Table Dump:");
          std::println("Size: {} bytes", config.stringArray.size());

          if (config.stringArray.empty()) return;

          constexpr std::size_t rowSize = 16;
          const auto rows = (config.stringArray.size() + rowSize - 1) / rowSize;

          for (std::size_t row = 0; row < rows; row++)
          {
               const auto offset = row * rowSize;

               std::print("{:08x}: ", offset);

               for (std::size_t column = 0; column < rowSize; column++)
               {
                    const auto byteOffset = offset + column;

                    if (byteOffset >= config.stringArray.size()) std::print("   ");
                    else
                         std::print("{:02x} ", static_cast<unsigned int>(config.stringArray[byteOffset]));

                    if (column == 7) std::print(" ");
               }

               std::print(" |");

               for (std::size_t column = 0; column < rowSize; column++)
               {
                    const auto byteOffset = offset + column;

                    if (byteOffset >= config.stringArray.size())
                    {
                         std::print(" ");
                         continue;
                    }

                    const auto byte = static_cast<unsigned char>(config.stringArray[byteOffset]);

                    if (byte >= 32 && byte < 127) std::print("{}", static_cast<char>(byte));
                    else
                         std::print(".");
               }

               std::println("|");
          }

          std::println();
     }

     static void PrintVirtualInstructions(const SourceFile& source)
     {
          for (const auto& routine : source.compiledRoutines)
          {
               std::println("  {}", routine.name);

               for (const auto& instruction : routine.virtualInstructions)
               {
                    std::string operands;

                    for (const auto operand : instruction.operands) operands += std::format("{}, ", operand.index);

                    if (!operands.empty())
                    {
                         operands.pop_back();
                         operands.pop_back();
                    }

                    std::println("    {} {}", ToString(instruction.type), operands);
               }
          }
     }

     static void PrintPhysicalInstructions(const SourceFile& source, const abi::api::Target& target)
     {
          for (const auto& routine : source.compiledRoutines)
          {
               std::println("  {}", routine.name);

               for (const auto& instruction : routine.physicalInstructions)
                    std::println("    {}", target.encoder->Stringify(instruction));
          }
     }

     static void PrintEmittedRoutines(const std::vector<std::byte>& generatedMachineCode,
                                      const std::vector<std::pair<std::string, std::size_t>>& functions)
     {
          if (functions.empty()) return;

          std::vector<std::pair<std::string, std::size_t>> ordered = functions;

          std::ranges::sort(ordered, {}, &std::pair<std::string, std::size_t>::second);

          std::println();

          for (std::size_t i = 0; i < ordered.size(); i++)
          {
               const auto& [routineName, routineOffset] = ordered[i];

               std::println("{}:", routineName);

               const auto start = std::min(routineOffset, generatedMachineCode.size());

               const auto end = i + 1 < ordered.size() ? std::min(ordered[i + 1].second, generatedMachineCode.size())
                                                       : generatedMachineCode.size();

               if (start >= end) continue;

               const auto bytes = std::span{generatedMachineCode}.subspan(start, end - start);

               std::println("Emitted {} bytes:", bytes.size());
               PrintHexDump(bytes);
          }
     }

     static void PrintTypeStatistics(void)
     {
          std::println("Instantiated \x1b[92m{}\x1b[0m types:", ir::GetTypeContext().Count());

          for (const auto& type : ir::GetTypeContext().List())
          {
               std::println("     \x1b[35m{}\x1b[0m "
                            "\x1b[94m=> \x1b[92m{} "
                            "\x1b[33mreference{}\x1b[0m",
                            type.typePointer->RawName(), type.hitCount, type.hitCount == 1 ? "" : "s");
          }

          std::println("Created \x1b[92m{}\x1b[0m entities:", ir::GetEntityStatistics().Count());

          for (const auto& [kind, entries] : ir::GetEntityStatistics().Entries())
          {
               std::println("     \x1b[35m{}\x1b[0m:", ir::EntityKindToString(kind));

               for (const auto& entry : entries)
               {
                    std::println("       \x1b[35m{}\x1b[0m", entry.has_value() ? entry.value() : "<unnamed>");
               }
          }
     }

     static void PrintTemplates(void)
     {
          const auto& templates = ir::GetTypeContext().Templates();
          std::println("Registered \x1b[92m{}\x1b[0m templates:", templates.size());
          for (const auto& info : templates)
               if (info.syntax != nullptr) std::println("\x1b[35m{}\x1b[0m", info.syntax->ToString(1));
     }

     struct SourceAST
     {
          ast::ASTContext context;
          std::vector<ast::NodePointer> nodes;
     };

     struct PendingLinkICE
     {
          std::string message;
          std::string program;
     };

     [[nodiscard]] static FileIterationStatus DoFileIteration(
          SourceFile& source, CompilerConfig& config, std::vector<std::byte>& generatedMachineCode,
          std::vector<std::pair<std::string, std::size_t>>& functions, codegen::CodeEmitter& emitter,
          std::size_t& mainOffset, abi::api::Target& target, DiagnosticOutputState& outputState,
          PendingLinkICE& linkTrigger)
     {
          trace::ClearFailure();
          CurrentICEContext() = {.source = source.name, .stage = "Preprocessing"};
          const trace::Scope fileScope{"source file", {.label = source.name}};

          try
          {
               if (config.IsVerbose()) std::println("Compiling {}...", source.name);

               auto sourceAST = std::make_shared<SourceAST>();
               auto& astContext = sourceAST->context;

               std::vector<MacroReplacement> macros;
               macros.reserve(16);

               macros.emplace_back("__cplusplus", std::nullopt, "202302", false);
               macros.emplace_back("__LINE__", std::nullopt, "1", false);
               macros.emplace_back("__FILE__", std::nullopt, "\"" + source.name + "\"", false);

               const auto now = std::chrono::system_clock::now();

               const std::chrono::year_month_day ymd{std::chrono::floor<std::chrono::days>(now)};
               detail::AppendRange(macros, config.predefinedMacros);

               macros.emplace_back("__DATE__", std::nullopt, std::format("\"{:%b %e %Y}\"", ymd), false);

               const std::chrono::hh_mm_ss hms{
                    std::chrono::floor<std::chrono::seconds>(now - std::chrono::floor<std::chrono::days>(now))};

               macros.emplace_back("__TIME__", std::nullopt, std::format("\"{:%T}\"", hms), false);
               macros.emplace_back("__ecpps_stl_version", std::nullopt, "0", false);
               macros.emplace_back("__ecpps_stl_version_minor", std::nullopt, "0", false);
               macros.emplace_back("__ecpps_stl_version_patch", std::nullopt, "1", false);
               macros.emplace_back("__ecpps_version", std::nullopt, "000001", false);
               macros.emplace_back("__ecpps_version_minor", std::nullopt, "0", false);
               macros.emplace_back("__ecpps_version_patch", std::nullopt, "1", false);

               std::set<std::filesystem::path> includedFiles;

               Preprocessor preprocessor{astContext};

               const auto ppTokens =
                    preprocessor.Parse(source.contents, macros, source.name, includedFiles, config.includeDirectories);

               std::ranges::move(preprocessor.diagnostics, std::back_inserter(source.diagnostics.diagnosticsList));

               if (config.IsVerbose(ecpps::VerboseFeature::Preprocessor))
               {
                    const StageOutput output{config, "Preprocessor output:"};
                    ecpps::Preprocessor::Print(ppTokens);
               }

               if (config.StopsAfter(VerboseFeature::Preprocessor)) return FinishDump(source, config, outputState);

               CurrentICEContext().stage = "Tokenization";
               const auto tokens = Tokeniser::Tokenise(ppTokens, astContext);

               if (config.IsVerbose(VerboseFeature::Tokens))
               {
                    const StageOutput output{config, "Tokens:"};
                    Tokeniser::Print(tokens);
               }

               if (config.StopsAfter(VerboseFeature::Tokens)) return FinishDump(source, config, outputState);

               CurrentICEContext().stage = "Parsing";
               ast::AST astParser{tokens, source.diagnostics};
               auto& ast = sourceAST->nodes;
               ast = astParser.Parse(astContext);
               if (linkTrigger.message.empty())
                    linkTrigger = {
                         .message = astParser.TriggerMessage(ast::ICEStage::Linking),
                         .program = astParser.TriggerTrace(ast::ICEStage::Linking),
                    };

               if (config.IsVerbose(VerboseFeature::AST))
               {
                    const StageOutput output{config, "AST:"};

                    for (const auto& node : ast) std::println("{}", node->ToString(0));
               }

               if (config.StopsAfter(VerboseFeature::AST)) return FinishDump(source, config, outputState);

               CurrentICEContext().stage = "IR generation";
               astParser.CheckTrigger(ast::ICEStage::IR);
               BumpAllocator irAllocator;
               ir::Context context{source.diagnostics, irAllocator};
               context.astOwner = {sourceAST, &ast};

               auto ir = ir::IR::Parse(context, ast);

               if (config.IsVerbose(VerboseFeature::IR))
               {
                    const StageOutput output{config, "IR:"};

                    for (const auto& node : ir) std::println("{}", node->ToString(0));
               }
               CurrentICEContext().stage = "Optimisation";
               astParser.CheckTrigger(ast::ICEStage::Optimisation);
               const auto selectedPasses = optimisations::SelectPasses(config.optimisations, irAllocator);
               for (const auto& pass : selectedPasses) ir = pass.Run(std::move(ir));
               if (config.IsVerbose(VerboseFeature::OptimisedIR))
               {
                    const StageOutput output{config, "optimised IR:"};

                    for (const auto& node : ir) std::println("{}", node->ToString(0));
               }

               if (config.StopsAfter(VerboseFeature::IR)) return FinishDump(source, config, outputState);

               context.astOwner.reset();
               sourceAST.reset();

               CurrentICEContext().stage = "Code generation";
               astParser.CheckTrigger(ast::ICEStage::CodeGeneration);
               codegen::AssemblyContext asmContext{config};
               codegen::Compile(asmContext, config, source, ir, &target);

               if (config.IsVerbose(VerboseFeature::VInst))
               {
                    const StageOutput output{config, "Virtual Instructions:"};
                    PrintVirtualInstructions(source);
               }

               if (config.StopsAfter(VerboseFeature::VInst)) return FinishDump(source, config, outputState);

               CurrentICEContext().stage = "Assembly";
               astParser.CheckTrigger(ast::ICEStage::Assembly);
               for (auto& routine : source.compiledRoutines)
               {
                    const trace::Scope routineScope{"Assembling", {.label = routine.name}};
                    target.encoder->SetFunctionCallTable(routine.copyOfUsageTable);
                    *target.registerMap = routine.registerState;
                    routine.physicalInstructions = target.encoder->Encode(routine.virtualInstructions);

                    if (config.IsVerbose(VerboseFeature::IInst))
                    {
                         const StageOutput output{config, std::format("Intermediate Instructions: {}", routine.name),
                                                  true};

                         for (const auto& instruction : routine.physicalInstructions)
                         {
                              std::println("  {}", target.encoder->Stringify(instruction));
                         }
                    }

                    if (config.StopsAfter(VerboseFeature::IInst)) continue;

                    target.encoder->Finalise(routine.physicalInstructions);
               }

               if (config.StopsAfter(VerboseFeature::IInst)) return FinishDump(source, config, outputState);

               if (config.IsVerbose(VerboseFeature::PInst))
               {
                    const StageOutput output{config, "Physical Instructions:"};
                    PrintPhysicalInstructions(source, target);
               }

               if (config.StopsAfter(VerboseFeature::PInst)) return FinishDump(source, config, outputState);

               std::unordered_map<std::string, std::size_t> routines;
               routines.reserve(source.compiledRoutines.size());

               for (auto& routine : source.compiledRoutines)
               {
                    routine.emittedOffset = generatedMachineCode.size();

                    auto machineCode = emitter.EmitRoutine(routine);
                    routine.currentScope->emittedOffset = routine.emittedOffset;
                    emitter.PatchCalls(machineCode, routine);
                    emitter.PatchStrings(machineCode, std::exchange(emitter.patches, {}), asmContext, routine);

                    routines.emplace(routine.name, generatedMachineCode.size());

                    ecpps::detail::AppendRange(generatedMachineCode, machineCode);
               }

               emitter.PatchFunctionAddresses(generatedMachineCode);

               for (const auto& [procedureName, procedureOffset] : routines)
               {
                    if (procedureName == "_EntryPoint") mainOffset = procedureOffset;

                    functions.emplace_back(procedureName, procedureOffset);
               }

               if (config.IsVerbose(VerboseFeature::Emit))
               {
                    const StageOutput output{config, {}};
                    PrintEmittedRoutines(generatedMachineCode, functions);
               }

               if (config.StopsAfter(VerboseFeature::Emit)) return FinishDump(source, config, outputState);

               PrintDiagnostics(source, outputState);

               if (HasFatalDiagnostics(source, config)) return FileIterationStatus::Failure;
          }
          catch (...)
          {
               try
               {
                    PrintDiagnostics(source, outputState);
               }
               catch (...)
               {
                    std::fputs("ecpps: failed to print diagnostics\n", stderr);
               }
               throw;
          }

          return FileIterationStatus::Success;
     }

     [[nodiscard]] static bool ConfigureABI(const CompilerConfig& config)
     {
          using typeSystem::TypeKind;

          constexpr auto TranslateSize = [](const Size size) constexpr
          {
               using enum Size;

               return size == Short  ? TypeKind::Short
                      : size == Int  ? TypeKind::Int
                      : size == Long ? TypeKind::Long
                                     : TypeKind::LongLong;
          };

          auto& abi = abi::ABI::Current();

          abi.sizeSize = TranslateSize(config.sizeSize);

          abi.ptrdiffSize = TranslateSize(config.ptrdiffSize);

          abi.intptrSize = TranslateSize(config.intptrSize);

          return true;
     }

     [[nodiscard]] static std::unique_ptr<codegen::CodeEmitter> CreateEmitter(const CompilerConfig& config)
     {
          auto emitter = codegen::CodeEmitter::New(abi::ABI::Current().Isa());

          if (emitter == nullptr)
          {
               std::println("\x1b[31mUnsupported architecture for code generation\x1b[0m");

               return nullptr;
          }

          if (config.IsVerbose()) std::println("Code generator: {}", emitter->Name());

          return emitter;
     }

     [[nodiscard]] static int WriteOutput(const CompilerConfig& config, const std::vector<std::byte>& imageBytes)
     {
          std::ofstream output(config.outputImage, std::ios::binary);

          if (!output.is_open())
          {
               std::println("\x1b[31mFailed to open output file: {}\x1b[0m", config.outputImage);

               return -1;
          }

          output.write(reinterpret_cast<const char*>(imageBytes.data()),
                       static_cast<std::streamsize>(imageBytes.size()));

          if (!output)
          {
               std::println("\x1b[31mFailed while writing output file: {}\x1b[0m", config.outputImage);

               return -1;
          }

          return 0;
     }

     static int RunCompiler(std::span<char*> arguments)
     {
          platformlib::EnableTerminalColours();
          RegisterErrorCallbacks();

          try
          {
               CurrentICEContext().stage = "Initialisation";
               SetICECommandLine(arguments);
               const auto startTime = std::chrono::steady_clock::now();

               CompilerConfig config{static_cast<int>(arguments.size()), arguments.data()};
               trace::Settings() = config.ice;
               trace::Active().mode.store(config.ice.mode);

               const auto includeDirectory = fs::DetectIncludeDirectory();
               if (includeDirectory) config.includeDirectories.emplace_back(includeDirectory.path.string());
               else
                    std::println(stderr, "ecpps: warning: {}", includeDirectory.error);

               fs::GetSourceScanner().configuration = &config;

               SourceMap sources{config};

               if (sources.files.empty())
               {
                    std::println("\x1b[31mNo input files\x1b[0m");

                    return -1;
               }

               const auto targetContext = config.target;

               if (config.IsVerbose())
               {
                    std::println("ISA: {}", targetContext.isa);
                    std::println("Platform: {}", targetContext.platform);
                    std::println("SDK: {}", targetContext.sdk);
                    std::println("CPU: {}", targetContext.cpu);
               }

               ir::GetTypeContext().optimisations = config.optimisations;

               if (!ConfigureABI(config)) return -1;

               auto& target = abi::BackendRegistry::Get(targetContext);

               if (target.encoder == nullptr)
               {
                    std::println("\x1b[31mNo instruction encoder is available "
                                 "for the selected target\x1b[0m");

                    return -1;
               }

               if (target.platform == nullptr)
               {
                    std::println("\x1b[31mNo platform backend is available "
                                 "for the selected target\x1b[0m");

                    return -1;
               }

               if (target.sdk == nullptr)
               {
                    std::println("\x1b[31mNo SDK backend is available "
                                 "for the selected target\x1b[0m");

                    return -1;
               }

               const auto macroNames = target.encoder->PredefinedMacroNames();
               const auto macros =
                    macroNames | std::views::transform(
                                      [](const std::string_view name)
                                      {
                                           return MacroReplacement{std::string{name}, std::nullopt, "", false};
                                      });
               detail::AppendRange(config.predefinedMacros, macros);

               target.encoder->ApplyOptimisations(config.optimisations);
               target.platform->PrepareABI();
               abi::ABI::Current().booleanLayout = target.encoder->BooleanLayout();
               abi::ABI::Current().booleanValueWidth = target.encoder->BooleanValueWidth();
               abi::ABI::Current().pointerLayout = target.encoder->PointerLayout();
               abi::ABI::Current().nullPointer = target.encoder->NullPointerRepresentation();

               auto emitter = CreateEmitter(config);

               if (emitter == nullptr) return -1;

               std::unique_ptr<std::FILE, FileCloser> dumpFile{nullptr};

               if (config.dumpToFile)
               {
                    dumpFile.reset(platformlib::OpenBinaryOutput(config.outputImage.c_str()));

                    if (!dumpFile)
                    {
                         std::println("\x1b[31mFailed to open dump file: {}\x1b[0m", config.outputImage);

                         return -1;
                    }

                    config.dumpFile = dumpFile.get();
               }

               std::vector<std::byte> generatedMachineCode;
               std::vector<std::pair<std::string, std::size_t>> functions;

               std::size_t mainOffset{};

               generatedMachineCode.reserve(4096);
               functions.reserve(128);

               PendingLinkICE linkTrigger;
               bool hadErrors = false;
               DiagnosticOutputState diagnosticOutputState{};

               for (auto& source : sources.files)
               {
                    const auto result = DoFileIteration(source, config, generatedMachineCode, functions, *emitter,
                                                        mainOffset, target, diagnosticOutputState, linkTrigger);

                    CurrentICEContext() = {};
                    hadErrors |= result == FileIterationStatus::Failure;
               }

               if (hadErrors)
               {
                    const auto endTime = std::chrono::steady_clock::now();

                    std::println("Compilation failed. {} elapsed", endTime - startTime);

                    return -1;
               }

               if (config.dumpToFile)
               {
                    dumpFile.reset();
                    config.dumpFile = nullptr;

                    std::println("Wrote {}", std::filesystem::absolute(config.outputImage).string());

                    return 0;
               }

               if (config.IsVerbose(VerboseFeature::Templates) || config.IsVerbose(VerboseFeature::FinalEmit))
                    PrintTemplates();
               if (config.IsVerbose(VerboseFeature::FinalEmit)) PrintStringTable(config);

               CurrentICEContext().stage = "Linking";
               if (!linkTrigger.message.empty()) IssueICEWithTrace(linkTrigger.message, linkTrigger.program);
               if (config.IsVerbose()) std::println("Linking objects...");

               std::vector<std::byte> codeSection;

               config.stringArray.emplace_back(u8'\0');

               const auto stringBytes = config.stringArray |
                                        std::views::transform(
                                             [](const char8_t character)
                                             {
                                                  return static_cast<std::byte>(character);
                                             }) |
                                        detail::ToVector;

               const auto imageBytes = linker::Linker::SelectAndLink(
                    config, generatedMachineCode, functions, mainOffset, emitter->linkerForwardedRelocations,
                    codeSection, emitter->stringRelocation, 4, stringBytes);

               if (imageBytes.empty())
               {
                    std::println("\x1b[31mNo linker was selected or "
                                 "the linker produced no output.\x1b[0m");

                    return -1;
               }

               if (config.IsVerbose(VerboseFeature::FinalEmit))
               {
                    std::println();
                    std::println("Emitted {} bytes, of which {} are code:", imageBytes.size(), codeSection.size());

                    PrintHexDump(codeSection);
               }

               if (WriteOutput(config, imageBytes) != 0) return -1;

               const auto outputPath = std::filesystem::absolute(config.outputImage);

               const auto endTime = std::chrono::steady_clock::now();

               if (config.IsVerbose())
               {
                    std::println("Fully linked {}", outputPath.string());

                    std::println(
                         "Compilation successful. {}ms elapsed",
                         static_cast<double>(
                              std::chrono::duration_cast<std::chrono::microseconds>(endTime - startTime).count()) /
                              1000.0);
               }

               if (config.IsVerbose(VerboseFeature::FinalEmit)) PrintTypeStatistics();

               if (config.useDebugger) return debugging::Debugger::SelectAndDebug(config, outputPath);

               return 0;
          }
          catch (const std::exception& exception)
          {
               IssueICE(exception);
          }
          catch (...)
          {
               IssueICE("unknown");
          }
     }
} // namespace ecpps::cli

int main(int argc, char* argv[])
{
     return ecpps::cli::RunCompiler({argv, static_cast<std::size_t>(argc)});
}
