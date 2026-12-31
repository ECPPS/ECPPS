#pragma once

#include <Diagnostics/Diagnostics.h>
#include <Execution/NodeBase.h>
#include <Parsing/AST.h>
#include <Shared/BumpAllocator.h>
#include <catch2/catch_all.hpp>
#include <filesystem>
#include <fstream>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace testHelpers
{

     /// Create a diagnostics instance for testing
     inline auto MakeDiagnostics()
     {
          return ecpps::Diagnostics{};
     }

     /// Create a BumpAllocator with specified initial size
     inline auto MakeAllocator(std::size_t initialSize = 1024uz * 64uz)
     {
          return ecpps::BumpAllocator{initialSize};
     }

     /// Compare two byte sequences and return true if equal
     inline bool CompareBytes(std::span<const std::byte> left, std::span<const std::byte> right)
     {
          if (left.size() != right.size())
          {
               return false;
          }

          return std::equal(left.begin(), left.end(), right.begin());
     }

     /// Enhanced byte comparison with detailed output on mismatch
     inline void RequireEqualBytes(std::span<const std::byte> actual, std::span<const std::byte> expected,
                                   std::string_view context = "")
     {
          INFO("Context: " << context);
          REQUIRE(actual.size() == expected.size());

          for (std::size_t i = 0; i < actual.size(); i++)
          {
               if (actual[i] != expected[i])
               {
                    INFO("Byte mismatch at index " << i);
                    INFO("Expected: 0x" << std::hex << static_cast<int>(expected[i]));
                    INFO("Actual:   0x" << std::hex << static_cast<int>(actual[i]));
                    REQUIRE(actual[i] == expected[i]);
               }
          }
     }

     /// Create a temporary source file with given content, returns path
     inline std::filesystem::path CreateTempSourceFile(std::string_view content, std::string_view extension = ".cpp")
     {
          auto tempPath =
               std::filesystem::temp_directory_path() /
               ("ecpps_test_" + std::to_string(std::hash<std::string_view>{}(content)) + std::string{extension});

          std::ofstream file(tempPath);
          file << content;
          file.close();

          return tempPath;
     }

     /// RAII wrapper to ensure temp file cleanup
     class TempFile
     {
          std::filesystem::path _path;

     public:
          explicit TempFile(std::string_view content, std::string_view extension = ".cpp")
              : _path(CreateTempSourceFile(content, extension))
          {
          }

          ~TempFile()
          {
               std::error_code ec;
               std::filesystem::remove(_path, ec);
          }

          [[nodiscard]] const std::filesystem::path& Path() const
          {
               return _path;
          }
          explicit operator std::filesystem::path() const
          {
               return _path;
          }
     };

     /// Compare two AST nodes recursively (basic implementation)
     template <typename NodeType> bool CompareAST(const NodeType* left, const NodeType* right)
     {
          if (left == right) return true;
          if (!left || !right) return false;

          // Base comparison - extend as needed for specific node types
          return typeid(*left) == typeid(*right);
     }

     /// Compare two IR nodes recursively (basic implementation)
     template <typename NodeType> bool CompareIR(const NodeType* left, const NodeType* right)
     {
          if (left == right) return true;
          if (!left || !right) return false;

          // Base comparison - extend as needed for specific node types
          return typeid(*left) == typeid(*right);
     }

     /// User-defined literal for byte arrays: 0x48_b, 0x89_b, etc.
     constexpr std::byte operator""_b(unsigned long long value)
     {
          return static_cast<std::byte>(value);
     }

     /// Helper to create a vector of bytes from initialiser list
     inline std::vector<std::byte> MakeBytes(std::initializer_list<unsigned char> bytes)
     {
          std::vector<std::byte> result;
          result.reserve(bytes.size());
          for (auto b : bytes)
          {
               result.push_back(static_cast<std::byte>(b));
          }
          return result;
     }

} // namespace testHelpers
