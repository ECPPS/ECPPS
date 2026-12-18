#include "TemplateChecker.h"
#include <algorithm>
#include <format>
#include <ranges>
#include "Context.h"
#include "Diagnostics.h"
#include "IR.h"
#include "Parsing/ASTs/Type.h"
#include "TypeSystem/ArithmeticTypes.h"

namespace ecpps::ir
{
     bool IsVisibleTemplate(const Context& context, typeSystem::TemplateId id, const Scope* lookupScope)
     {
          const auto& definitions = context.templateTable->definitionScopes;
          const auto definition = definitions.find(id);
          if (definition == definitions.end() || definition->second.empty()) return false;

          const auto* scope = &definition->second.back()->GetScope();
          if (lookupScope) return scope == lookupScope;

          return scope == context.globalScope.get() || std::ranges::any_of(context.contextSequence,
                                                                           [scope](const auto& current)
                                                                           {
                                                                                return &current->GetScope() == scope;
                                                                           });
     }

     std::string_view TypeTemplateName(const ast::Node* declaration)
     {
          if (const auto* classType = dynamic_cast<const ast::ClassType*>(declaration))
               return classType->Value().View();

          if (const auto* alias = dynamic_cast<const ast::TypeAliasNode*>(declaration))
               if (const auto* name = dynamic_cast<const ast::IdentifierNode*>(alias->AliasName().get()))
                    return name->Value().View();

          return {};
     }
