#pragma once
#include <optional>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <ecpps/Execution/Context.h>

namespace ecpps::ir
{
     class IR;

     using SpecialisationPattern = TemplateSideTable::Pattern;
     using SpecialisationPatterns = std::vector<SpecialisationPattern>;
     using SpecialisationBindings = std::vector<std::optional<SpecialisationPattern>>;

     class SpecialisationPatternBuilder
     {
     public:
          using Pattern = SpecialisationPattern;
          using Kind = Pattern::Kind;
          using Patterns = SpecialisationPatterns;
          using Parameters = std::vector<ast::TemplateParameter>;
          using Type = typeSystem::NonowningTypePointer;

          SpecialisationPatternBuilder(Context& context, TemplateSideTable& table);

          [[nodiscard]] static std::string Name(const ast::Node* name);
          [[nodiscard]] static Pattern Canonical(Type type);
          [[nodiscard]] static Type TryGetType(const Pattern& pattern);
          [[nodiscard]] static std::optional<Pattern> PatternForArgument(const TemplateSideTable::Argument& argument);
          [[nodiscard]] bool TryBindParameters(const ast::TemplateNode& specialisation,
                                               const SpecialisationPatterns& specialisationArguments,
                                               const SpecialisationPatterns& actualArguments,
                                               NamespaceScope& scope) const;
          [[nodiscard]] std::optional<Patterns> Arguments(const typeSystem::TemplateInfo& primary,
                                                          const ast::SimpleTemplateIdNode& id,
                                                          const Parameters& parameters, IR& ir,
                                                          bool allowTrailing) const;
          [[nodiscard]] std::optional<Patterns> Signature(const ast::NodePointer* type,
                                                          std::span<const ast::FunctionParameter> parameters,
                                                          const ast::Declarator* declarator,
                                                          const Parameters& templateParameters, IR& ir) const;

     private:
          Context* _context{};
          TemplateSideTable* _table{};

          [[nodiscard]] static const ast::NodePointer& ParameterName(const ast::TemplateParameter& parameter);
          [[nodiscard]] const typeSystem::TemplateInfo* FindClassTemplate(const Scope* scope, std::string_view name,
                                                                          bool requireBody) const;
          [[nodiscard]] std::optional<Pattern> PatternFor(const ast::NodePointer& syntax, const Parameters& parameters,
                                                          IR& ir, Type expectedValue = nullptr) const;
     };

     struct SpecialisationCandidate
     {
          typeSystem::TemplateId id{};
          const ast::Node* member{};
          SpecialisationPatterns arguments{};
          SpecialisationPatterns signature{};
     };

     class SpecialisationPatternMatcher
     {
     public:
          [[nodiscard]] static bool IsParameter(const SpecialisationPattern& pattern);
          [[nodiscard]] static bool IsValue(const SpecialisationPattern& pattern);
          [[nodiscard]] static bool CanDeduce(const SpecialisationPattern& pattern, const SpecialisationPattern& actual,
                                              SpecialisationBindings& bindings, bool isArrayBound = false);
          [[nodiscard]] static bool IsMatch(const SpecialisationPatterns& pattern, const SpecialisationPatterns& actual,
                                            SpecialisationBindings& bindings);
          static void MarkParameters(const SpecialisationPattern& pattern, std::vector<bool>& used);
          [[nodiscard]] static bool IsUndeduced(const std::vector<bool>& used);
          [[nodiscard]] static bool IsPrimaryPattern(const SpecialisationPatterns& arguments);
     };

     struct ClassTemplateCandidate
     {
     };
     struct FunctionTemplateCandidate
     {
     };
     struct VariableTemplateCandidate
     {
     };

     template <typename Entity> struct SpecialisationCandidatePolicy;

     template <> struct SpecialisationCandidatePolicy<ClassTemplateCandidate>
     {
          [[nodiscard]] static bool IsEquivalent(const SpecialisationCandidate& left,
                                                 const SpecialisationCandidate& right)
          {
               return left.arguments == right.arguments;
          }

          [[nodiscard]] static bool IsMoreSpecialised([[maybe_unused]] const SpecialisationCandidate& left,
                                                      [[maybe_unused]] const SpecialisationCandidate& right)
          {
               return false;
          }
     };

     template <>
     struct SpecialisationCandidatePolicy<VariableTemplateCandidate>
         : SpecialisationCandidatePolicy<ClassTemplateCandidate>
     {
     };

     template <> struct SpecialisationCandidatePolicy<FunctionTemplateCandidate>
     {
          [[nodiscard]] static bool IsEquivalent(const SpecialisationCandidate& left,
                                                 const SpecialisationCandidate& right);

          [[nodiscard]] static bool IsMoreSpecialised(const SpecialisationCandidate& left,
                                                      const SpecialisationCandidate& right);
     };

     template <typename Entity>
     void AddSpecialisationCandidate(std::vector<SpecialisationCandidate>& candidates,
                                     SpecialisationCandidate candidate)
     {
          for (const auto& previous : candidates)
               if (SpecialisationCandidatePolicy<Entity>::IsEquivalent(previous, candidate)) return;
          candidates.push_back(std::move(candidate));
     }

     template <typename Entity>
     [[nodiscard]] const SpecialisationCandidate* FindMostSpecialisedCandidate(
          const std::vector<SpecialisationCandidate>& candidates)
     {
          for (const auto candidateIndex : std::views::iota(0uz, candidates.size()))
          {
               bool isBest = true;
               for (const auto otherIndex : std::views::iota(0uz, candidates.size()))
                    if (candidateIndex != otherIndex && !SpecialisationCandidatePolicy<Entity>::IsMoreSpecialised(
                                                             candidates[candidateIndex], candidates[otherIndex]))
                    {
                         isBest = false;
                         break;
                    }
               if (isBest) return &candidates[candidateIndex];
          }
          return nullptr;
     }
} // namespace ecpps::ir
