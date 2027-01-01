#include <Diagnostics/Diagnostics.h>
#include <Machine/Encoders/InstructionEncoder.h>
#include <Shared/Config.h>

#include <catch2/catch_all.hpp>

#include <initializer_list>
#include <string>
#include <string_view>
#include <vector>

namespace
{
     [[nodiscard]] ecpps::CompilerConfig MakeConfig(std::initializer_list<std::string_view> arguments)
     {
          std::vector<std::string> storage;
          storage.reserve(arguments.size());

          for (const auto argument : arguments) storage.emplace_back(argument);

          std::vector<char*> argv;
          argv.reserve(storage.size());

          for (auto& argument : storage) argv.push_back(argument.data());

          return ecpps::CompilerConfig{static_cast<int>(argv.size()), argv.data()};
     }
} // namespace

TEST_CASE("Compiler config accepts absolute input paths and recognised options", "[unit][config]")
{
     const auto config = MakeConfig({"ecpps", "/out:result.bin", "/tmp/input.cpp"});

     CHECK((config.outputImage == "result.bin"));
     REQUIRE((config.sourceFiles.size() == 1));
     CHECK((config.sourceFiles.front() == "/tmp/input.cpp"));
}

TEST_CASE("Compiler config selects IR optimisation passes", "[unit][config]")
{
     const auto preset = MakeConfig({"ecpps", "/O2", "source.cpp"});
     CHECK((preset.optimisations.IsEnabled(ecpps::Optimisation::InlineRegularFunctions)));
     CHECK((preset.optimisations.IsEnabled(ecpps::Optimisation::DeadCodeElimination)));

     const auto individual = MakeConfig({"ecpps", "/O:dce", "source.cpp"});
     CHECK((individual.optimisations.IsEnabled(ecpps::Optimisation::DeadCodeElimination)));
}

TEST_CASE("Backend registry creates only requested target combinations", "[unit][targets]")
{
     using ecpps::abi::BackendRegistry;
     ecpps::abi::encoding::CompilationContext context{};
     context.isa = ecpps::abi::ISA::x86_64;
     context.platform = ecpps::abi::encoding::Platform::Linux;
     context.sdk = ecpps::abi::encoding::SDK::LinuxKernel7x;

     REQUIRE_THROWS_AS(BackendRegistry::Get(context.MakeId()), std::out_of_range);
     auto& target = BackendRegistry::Get(context);
     REQUIRE(target.encoder);
     REQUIRE(target.platform);
     REQUIRE(target.sdk);
     REQUIRE(target.registerMap);
     CHECK(&BackendRegistry::Get(context) == &target);
     CHECK(&BackendRegistry::Get(context.MakeId()) == &target);

     context.cpu = ecpps::abi::encoding::MicroArch::Skylake;
     CHECK_THROWS_AS(BackendRegistry::Get(context.MakeId()), std::out_of_range);
     CHECK(&BackendRegistry::Get(context) != &target);
     context.isa = ecpps::abi::ISA::ARM64;
     CHECK_THROWS_AS(BackendRegistry::Get(context), ecpps::TracedException);
}

TEST_CASE("ICE switches are independent and case insensitive", "[unit][config]")
{
     const auto defaults = MakeConfig({"ecpps", "test.cpp"});
     CHECK(defaults.ice.mode == ecpps::trace::Mode::Compact);
     CHECK(defaults.ice.stalls);
     CHECK(defaults.ice.nodes);
     const auto config = MakeConfig({"ecpps", "/ICE-TRACE:full", "/ice-stalls:off", "/ice-nodes:off", "test.cpp"});
     CHECK(config.ice.mode == ecpps::trace::Mode::Full);
     CHECK_FALSE(config.ice.stalls);
     CHECK_FALSE(config.ice.nodes);
}
