#include <Shared/Config.h>

#include <catch_amalgamated.hpp>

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

TEST_CASE("Compiler config selects named inline and instruction-cache policies", "[unit][config][optimiser]")
{
     const auto preset = MakeConfig({"ecpps", "/Os", "source.cpp"});
     CHECK((preset.optimisations.inlinePolicy == ecpps::InlinePolicy::Size));
     CHECK(preset.optimisations.IsEnabled(ecpps::Optimisation::InlineRegularFunctions));
     CHECK(preset.optimisations.IsEnabled(ecpps::Optimisation::DeadCodeElimination));

     const auto size = MakeConfig({"ecpps", "/O2", "/inline-policy:size", "/icache-size:32768", "source.cpp"});

     CHECK((size.optimisations.inlinePolicy == ecpps::InlinePolicy::Size));
     CHECK((size.optimisations.IsEnabled(ecpps::Optimisation::InlineRegularFunctions)));
     CHECK((size.l1InstructionCacheBytes == 32768));

     const auto speed = MakeConfig({"ecpps", "/inline-policy:speed", "source.cpp"});
     CHECK((speed.optimisations.inlinePolicy == ecpps::InlinePolicy::Speed));
     CHECK_FALSE(speed.l1InstructionCacheBytes.has_value());
}
