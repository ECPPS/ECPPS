#include "IR.h"
#include <RuntimeAssert.h>
#include <TypeSystem/TypeBase.h>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <format>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <variant>
#include <vector>
#include "../TypeSystem/ArithmeticTypes.h"
#include "../TypeSystem/CompoundTypes.h"
#include "Constexpr.h"
#include "Context.h"
#include "Execution/Diagnostics.h"
#include "Execution/Entities.h"
#include "Execution/IR.Internal.h"
#include "Expressions.h"
#include "NodeBase.h"
#include "Operations.h"
#include "Parsing/AST.h"
#include "Parsing/ASTs/Type.h"
#include "Shared/BumpAllocator.h"
#include "Shared/Diagnostics.h"
#include "Shared/Error.h"
#include "TypeSystem/ClassType.h"

namespace
{
     [[nodiscard]] bool HasTopLevelQualifier(ecpps::typeSystem::NonowningTypePointer type,
                                             const ecpps::typeSystem::Qualifiers qualifier)
     {
          if (type == nullptr || type->CastTo<ecpps::typeSystem::ReferenceType>() != nullptr) return false;

          while (const auto* array = type->CastTo<ecpps::typeSystem::ArrayType>()) type = array->ElementType();

          const auto* qualified = type->CastTo<ecpps::typeSystem::QualifiedType>();
          return qualified != nullptr &&
                 (std::to_underlying(qualified->qualifiers()) & std::to_underlying(qualifier)) != 0;
     }

     [[nodiscard]] bool NamespaceHasInternalLinkage(const ecpps::ir::NamespaceScope& scope)
     {
          if (scope.parentScope == nullptr) return false;
          if (!scope.Name().has_value()) return true;

          const auto* parent = dynamic_cast<const ecpps::ir::NamespaceScope*>(scope.parentScope);
          return parent != nullptr && NamespaceHasInternalLinkage(*parent);
     }

     [[nodiscard]] bool AreCompatibleNamespaceVariableTypes(ecpps::typeSystem::NonowningTypePointer left,
                                                            const bool leftHasUnknownBound,
                                                            ecpps::typeSystem::NonowningTypePointer right,
                                                            const bool rightHasUnknownBound)
     {
          if (left == nullptr || right == nullptr) return false;
          if (leftHasUnknownBound && rightHasUnknownBound) return left == right;
          if (leftHasUnknownBound)
          {
               const auto* rightArray = right->CastTo<ecpps::typeSystem::ArrayType>();
               return rightArray != nullptr && left == rightArray->ElementType();
          }
          if (rightHasUnknownBound)
          {
               const auto* leftArray = left->CastTo<ecpps::typeSystem::ArrayType>();
               return leftArray != nullptr && leftArray->ElementType() == right;
          }
          return left == right;
     }

     [[nodiscard]] bool HasDynamicNamespaceVariableInitialisation(
          const std::span<const ecpps::ir::NodePointer> operations)
     {
          return std::ranges::any_of(operations,
                                     [](const auto& operation)
                                     {
                                          switch (operation->Kind())
                                          {
                                          case ecpps::ir::NodeKind::Call:
                                          case ecpps::ir::NodeKind::CompareExchange:
                                          case ecpps::ir::NodeKind::Dereference:
                                          case ecpps::ir::NodeKind::Load: return true;
                                          default: return false;
                                          }
                                     });
     }

     [[nodiscard]] bool NamespaceVariableRequiresDestruction(ecpps::typeSystem::NonowningTypePointer type)
     {
          if (type == nullptr || type->CastTo<ecpps::typeSystem::ReferenceType>() != nullptr) return false;
          while (const auto* array = type->CastTo<ecpps::typeSystem::ArrayType>()) type = array->ElementType();
          const auto* classType = type->CastTo<ecpps::typeSystem::ClassType>();
          return classType != nullptr &&
                 classType->Info().Has(ecpps::typeSystem::ClassInfo::Property::NontrivialDestructor);
     }
} // namespace

static bool IsExplicitlyConstObjectType(const ecpps::ast::Node* type)
{
     if (const auto* basicType = dynamic_cast<const ecpps::ast::BasicType*>(type); basicType != nullptr)
          return basicType->IsConst();
     if (const auto* classType = dynamic_cast<const ecpps::ast::ClassType*>(type); classType != nullptr)
          return classType->IsConst();
     if (const auto* qualifiedType = dynamic_cast<const ecpps::ast::QualifiedType*>(type); qualifiedType != nullptr)
          return IsExplicitlyConstObjectType(qualifiedType->UnqualifiedType().get());
     return false;
}

std::optional<std::uint64_t> ecpps::ir::IR::InferArrayLength(const ast::NodePointer& initialiser,
                                                             typeSystem::NonowningTypePointer elementType,
                                                             const std::string& name, const Location& source)
{
     if (initialiser == nullptr)
     {
          DiagnosticSink::Report(this->GetContext(),
                                 diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                                      std::format("Unbounded array '{}' must have an initialiser", name), source));
          return std::nullopt;
     }

     if (const auto* const stringInitialiser = dynamic_cast<const ast::StringLiteralNode*>(initialiser.get());
         stringInitialiser != nullptr && IsEligibleForStringLiteralInitialisation(elementType))
     {
          return static_cast<std::uint64_t>(stringInitialiser->Value().View().length() + 1);
     }

     if (const auto* const listInitialiser = dynamic_cast<const ast::InitialiserListNode*>(initialiser.get());
         listInitialiser != nullptr)
     {
          std::uint64_t count{};
          for ([[maybe_unused]] const auto& element : listInitialiser->Initialisers()) count++;

          if (count == 0)
          {
               DiagnosticSink::Report(
                    this->GetContext(),
                    diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                         std::format("Cannot deduce the bound of array '{}' from an empty initialiser list", name),
                         initialiser->Source()));
               return std::nullopt;
          }
          return count;
     }

     DiagnosticSink::Report(
          this->GetContext(),
          diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
               std::format("Array '{}' must be initialised with initialiser-lists", name), initialiser->Source()));
     return std::nullopt;
}

ecpps::Expression ecpps::ir::IR::ParseArrayInitialiser(const ast::NodePointer& initialiser,
                                                       typeSystem::NonowningTypePointer arrayTypeBase,
                                                       const std::string& name)
{
     const auto* arrayType = arrayTypeBase->CastTo<typeSystem::ArrayType>();
     runtime_assert(arrayType != nullptr, "Expected an array type for array initialisers");

     if (const auto* const stringInitialiser = dynamic_cast<const ast::StringLiteralNode*>(initialiser.get());
         stringInitialiser != nullptr && IsEligibleForStringLiteralInitialisation(arrayType->ElementType()))
     {
          auto& allocator = *this->GetContext().nodeAllocator;
          const auto string = stringInitialiser->Value().View();
          const auto stringLength = string.length() + 1;
          const auto* elementType = arrayType->ElementType()->CastTo<typeSystem::IntegralType>();
          runtime_assert(elementType != nullptr, "Expected a character type for string-literal initialisation");

          if (stringLength > arrayType->ElementCount())
          {
               DiagnosticSink::Report(
                    this->GetContext(),
                    diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                         std::format("Cannot initialise an array with more elements than it can "
                                     "hold. Provided {} elements for an array of `{}` `{}`s",
                                     stringLength, arrayType->ElementCount(), arrayType->ElementType()->RawName()),
                         initialiser->Source()));
               return nullptr;
          }

          std::vector<std::uint32_t> arrayValues{};
          arrayValues.reserve(arrayType->ElementCount());
          for (const auto character : string) arrayValues.emplace_back(character);
          arrayValues.emplace_back(0u);
          arrayValues.resize(arrayType->ElementCount(), 0u); // the rest is zero-initialised

          std::unique_ptr<IntegerArrayNode, IRDeleter> arrayNode{
               new (allocator) IntegerArrayNode(std::move(arrayValues), elementType, initialiser->Source())};
          return std::make_unique<PRValue>(arrayTypeBase, std::move(arrayNode), true);
     }

     if (dynamic_cast<const ast::InitialiserListNode*>(initialiser.get()) != nullptr)
          return ParseListInitialisation(initialiser, arrayTypeBase);

     DiagnosticSink::Report(
          this->GetContext(),
          diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
               std::format("Array '{}' must be initialised with initialiser-lists", name), initialiser->Source()));
     return nullptr;
}

bool ecpps::ir::IR::CheckUnsupportedVariableSpecifier(const ast::VariableDeclarationNode& node)
{
     const auto specifier = node.GetFlags().constexprSpecifier;
     if (specifier != ast::ConstantExpressionSpecifier::Constexpr &&
         specifier != ast::ConstantExpressionSpecifier::Constinit)
          return false;

     const auto source = node.GetFlags().constexprSpecifierLocation.value_or(node.Source());
     DiagnosticSink::Report(this->GetContext(), diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                                                     "constexpr/constinit not supported yet", source));
     return true;
}

bool ecpps::ir::IR::CheckNamespaceVariableConflict(const NamespaceScope& scope, const std::string& name,
                                                   const std::string_view declarationKind, const Location& source)
{
     if (!scope.variables.contains(name)) return false;
     DiagnosticSink::Report(
          this->GetContext(),
          diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
               std::format("Conflicting declaration of '{}' as both a namespace-scope variable and a {}", name,
                           declarationKind),
               source));
     return true;
}

void ecpps::ir::IR::BuildNamespaceVariableInitialisation(NamespaceVariable& variable,
                                                         const ast::VariableDeclarationNode::Declarator& declarator)
{
     if (variable.initialisation.has_value()) return;

     const auto* initialiser = declarator.initialiser != nullptr ? &declarator.initialiser : nullptr;
     const bool hasInitialiser = initialiser != nullptr;
     const auto source = hasInitialiser ? declarator.initialiser->Source() : declarator.name->Source();
     NamespaceVariableInitialisation result{.source = source,
                                            .kind = hasInitialiser ? declarator.initialiserType
                                                                   : ast::InitialisationType::Default,
                                            .hasInitialiser = hasInitialiser,
                                            .isValid = true};
     const auto* elementType = detail::StripArrayLayers(variable.type);
     if (!hasInitialiser && typeSystem::IsReference(variable.type))
     {
          DiagnosticSink::Report(this->GetContext(),
                                 diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                                      "A reference variable requires an initialiser", declarator.name->Source()));
          result.isValid = false;
          variable.initialisation = std::move(result);
          return;
     }
     const auto* qualifiedElementType = elementType->CastTo<typeSystem::QualifiedType>();
     if (!hasInitialiser && qualifiedElementType != nullptr && qualifiedElementType->IsConst() && IsScalar(elementType))
     {
          DiagnosticSink::Report(
               this->GetContext(),
               diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                    "A const-qualified scalar object requires an initialiser during default-initialisation",
                    declarator.name->Source()));
          result.isValid = false;
          variable.initialisation = std::move(result);
          return;
     }
     const bool needsInitialisation =
          hasInitialiser || typeSystem::IsReference(variable.type) || typeSystem::IsClass(elementType);
     if (!needsInitialisation)
     {
          variable.initialisation = std::move(result);
          return;
     }

     auto functionScope = std::make_shared<FunctionScope>();
     auto locals = std::make_shared<std::vector<FunctionScope::LocalEntity>>();
     functionScope->SetLocals(locals);
     auto functionContext = std::make_shared<FunctionContext>(functionScope.get(), typeSystem::g_void.get());
     auto& contextSequence = this->GetContext().contextSequence;
     contextSequence.push_back(std::move(functionContext));
     const auto firstOperation = this->_built.size();
     const auto diagnosticsBefore = DiagnosticSink::List(this->GetContext()).size();

     auto& allocator = *this->GetContext().nodeAllocator;
     auto* currentFunction = dynamic_cast<FunctionContext*>(contextSequence.back().get());
     runtime_assert(currentFunction != nullptr, "Namespace variable initialisation requires a function context");
     const auto* addressType = PointerTo(variable.type);
     RegisterPriorityInfo info{.regClass = RegisterClass::AddressTemporary};
     auto address = std::unique_ptr<SingleAssignRegisterNode, IRDeleter>{
          new (allocator) SingleAssignRegisterNode(currentFunction->GetNextRegisterIndex(), info, addressType->Width(),
                                                   addressType->Alignment(), source, addressType->Size())};
     const auto* addressPointer = address.get();
     this->_built.push_back(std::unique_ptr<NamespaceVariableAddressNode, IRDeleter>{
          new (allocator) NamespaceVariableAddressNode(std::move(address), &variable, source)});

     const auto previousVariableUseKind = this->_namespaceVariableUseKind;
     const bool directIdentifier =
          hasInitialiser && (dynamic_cast<const ast::IdentifierNode*>(initialiser->get()) != nullptr ||
                             dynamic_cast<const ast::QualifiedIdNode*>(initialiser->get()) != nullptr);
     if (typeSystem::IsReference(variable.type) && directIdentifier &&
         previousVariableUseKind != NamespaceVariableUseKind::Unevaluated)
          this->_namespaceVariableUseKind = NamespaceVariableUseKind::ReferenceBinding;
     InitialiseAtAddress(variable.type, addressPointer, initialiser,
                         hasInitialiser ? declarator.initialiserType : ast::InitialisationType::Default,
                         hasInitialiser ? ObjectInitialisationMode::Explicit : ObjectInitialisationMode::Default,
                         source);
     this->_namespaceVariableUseKind = previousVariableUseKind;
     contextSequence.pop_back();

     std::ranges::move(this->_built | std::views::drop(firstOperation), std::back_inserter(result.operations));
     this->_built.resize(firstOperation);
     const bool hasDynamicWork = HasDynamicNamespaceVariableInitialisation(result.operations);
     const bool hasInitialisationWork =
          std::ranges::any_of(result.operations,
                              [](const auto& operation)
                              {
                                   return operation->Kind() != NodeKind::NamespaceVariableAddress;
                              });
     result.classification = hasDynamicWork          ? NamespaceVariableInitialisationClass::Dynamic
                             : hasInitialisationWork ? NamespaceVariableInitialisationClass::Constant
                                                     : NamespaceVariableInitialisationClass::Zero;

     result.requiresDestruction = NamespaceVariableRequiresDestruction(variable.type);
     result.isValid =
          !std::ranges::any_of(DiagnosticSink::List(this->GetContext()) | std::views::drop(diagnosticsBefore),
                               [](const auto& diagnostic)
                               {
                                    return diagnostic->Level() == diagnostics::DiagnosticsLevel::Error;
                               });
     variable.initialisation = std::move(result);
}

void ecpps::ir::IR::ParseNamespaceVariableDeclaration(const ast::VariableDeclarationNode& node, NamespaceScope& scope,
                                                      const bool isBlockExtern)
{
     std::optional<typeSystem::LanguageLinkage> declaredLanguageLinkage = this->_languageLinkage;
     if (node.GetFlags().languageLinkage.has_value())
     {
          const auto languageLinkage = LanguageLinkageAdapter::FromSpelling(node.GetFlags().languageLinkage->View());
          if (!languageLinkage.has_value())
          {
               DiagnosticSink::Report(this->GetContext(),
                                      diagnostics::DiagnosticsBuilder<diagnostics::SyntaxError>{}.Build(
                                           "Invalid language linkage specification", node.Source()));
               return;
          }
          declaredLanguageLinkage = languageLinkage;
     }

     const bool hasThreadStorage = node.GetFlags().storageClassSpecifier & ast::StorageClassSpecifier::ThreadLocal;
     if (hasThreadStorage)
          DiagnosticSink::Report(this->GetContext(), diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                                                          "thread_local storage is not supported yet", node.Source()));

     const auto* declaredType = ParseType(node.Type());
     if (declaredType == nullptr)
     {
          DiagnosticSink::Report(
               this->GetContext(),
               diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                    std::format("Unknown type {} in variable declaration", node.Type()->ToString(0)), node.Source()));
          return;
     }

     for (const auto& declarator : node.Declarators())
     {
          const auto* identifier = dynamic_cast<const ast::IdentifierNode*>(declarator.name.get());
          if (identifier == nullptr)
          {
               DiagnosticSink::Report(
                    this->GetContext(),
                    diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                         "Qualified namespace variable declarations are not supported yet", declarator.name->Source()));
               continue;
          }

          const std::string name{identifier->Value().View()};
          const bool conflictsWithFunction =
               std::ranges::any_of(scope.functions,
                                   [&name](const auto& function)
                                   {
                                        return function != nullptr && function->Name() == name;
                                   });
          const bool conflictsWithTypeAlias = scope.typeAliases.contains(name) || scope.typeAliasPacks.contains(name) ||
                                              scope.usingDeclarations.contains(name);
          const bool conflictsWithNamespace = std::ranges::any_of(scope.subNamespaces,
                                                                  [&name](const auto& nested)
                                                                  {
                                                                       return nested->Name() == name;
                                                                  });
          if (conflictsWithFunction || conflictsWithTypeAlias || conflictsWithNamespace)
          {
               DiagnosticSink::Report(
                    this->GetContext(),
                    diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                         std::format("Conflicting declaration of '{}' with an existing namespace-scope name", name),
                         declarator.name->Source()));
               continue;
          }

          const auto* variableType = declaredType;
          bool hasUnknownArrayBound{};
          if (declarator.syntax != nullptr)
          {
               const auto resolved = ResolveDeclaratorType(*declarator.syntax, declaredType, name, true);
               if (resolved.failed || resolved.type == nullptr) continue;
               variableType = resolved.type;
               hasUnknownArrayBound = resolved.unboundedArray;
          }
          else
               std::ranges::for_each(
                    std::views::iota(0uz, declarator.arrayLevels.size()) | std::views::reverse,
                    [this, &declarator, &variableType, &hasUnknownArrayBound, &name](const std::size_t levelIndex)
                    {
                         if (variableType == nullptr) return;
                         const auto& arrayLevel = declarator.arrayLevels[levelIndex];
                         if (arrayLevel == nullptr)
                         {
                              if (levelIndex != 0)
                              {
                                   DiagnosticSink::Report(
                                        this->GetContext(),
                                        diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                                             std::format("Declaration of '{}' introduces an array of unbounded arrays, "
                                                         "which is not allowed",
                                                         name),
                                             declarator.name->Source()));
                                   hasUnknownArrayBound = false;
                                   variableType = nullptr;
                                   return;
                              }
                              hasUnknownArrayBound = true;
                              return;
                         }
                         if (typeSystem::IsReference(variableType) || !variableType->IsComplete())
                         {
                              DiagnosticSink::Report(
                                   this->GetContext(),
                                   diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                                        std::format(
                                             "Declaration of '{}' introduces an array with an invalid element type",
                                             name),
                                        arrayLevel->Source()));
                              variableType = nullptr;
                              return;
                         }
                         const auto length = EvaluateArrayBound(arrayLevel, name);
                         if (!length.has_value())
                         {
                              variableType = nullptr;
                              return;
                         }
                         TypeRequest arrayRequest{};
                         arrayRequest.kind = TypeKind::Compound;
                         arrayRequest.data = BoundedArrayRequest{
                              .elementType = variableType,
                              .size = static_cast<std::size_t>(*length),
                         };
                         variableType = GetTypeContext().Get(arrayRequest);
                    });
          if (variableType == nullptr) continue;

          const bool hasDefinition =
               !isBlockExtern && (declarator.initialiser != nullptr ||
                                  !(node.GetFlags().storageClassSpecifier & ast::StorageClassSpecifier::Extern));
          if (hasUnknownArrayBound && declarator.initialiser != nullptr)
          {
               const auto inferredLength =
                    InferArrayLength(declarator.initialiser, variableType, name, declarator.name->Source());
               if (!inferredLength.has_value()) continue;
               TypeRequest arrayRequest{};
               arrayRequest.kind = TypeKind::Compound;
               arrayRequest.data =
                    BoundedArrayRequest{.elementType = variableType, .size = static_cast<std::size_t>(*inferredLength)};
               variableType = GetTypeContext().Get(arrayRequest);
               hasUnknownArrayBound = false;
          }
          else if (hasUnknownArrayBound && hasDefinition &&
                   !InferArrayLength(nullptr, variableType, name, declarator.name->Source()).has_value())
               continue;

          if (!typeSystem::IsObject(variableType) && !typeSystem::IsArray(variableType) &&
              !typeSystem::IsReference(variableType))
          {
               DiagnosticSink::Report(this->GetContext(),
                                      diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                                           std::format("Namespace-scope variable '{}' does not have object type", name),
                                           declarator.name->Source()));
               continue;
          }
          if (hasDefinition && !variableType->IsComplete())
          {
               DiagnosticSink::Report(
                    this->GetContext(),
                    diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                         std::format("Definition of namespace-scope variable '{}' requires a complete type", name),
                         declarator.name->Source()));
               continue;
          }

          auto position = scope.variables.find(name);
          std::shared_ptr<NamespaceVariable> variable = position == scope.variables.end() ? nullptr : position->second;
          if (variable == nullptr)
          {
               const auto hiddenPosition = scope.blockExternVariables.find(name);
               if (hiddenPosition != scope.blockExternVariables.end()) variable = hiddenPosition->second;
          }
          if (variable == nullptr && !isBlockExtern && declaredLanguageLinkage.has_value() &&
              LanguageLinkageAdapter::SharesEntityAcrossNamespaces(*declaredLanguageLinkage))
          {
               const auto globalScope = std::dynamic_pointer_cast<NamespaceScope>(this->GetContext().globalScope);
               if (globalScope != nullptr && globalScope.get() != &scope)
               {
                    const auto globalPosition = globalScope->variables.find(name);
                    if (globalPosition != globalScope->variables.end()) variable = globalPosition->second;
               }
               if (variable == nullptr)
               {
                    const auto cPosition = this->GetContext().cLinkageNamespaceVariables.find(name);
                    if (cPosition != this->GetContext().cLinkageNamespaceVariables.end()) variable = cPosition->second;
               }
          }

          if (variable != nullptr &&
              !AreCompatibleNamespaceVariableTypes(variable->type, variable->hasUnknownArrayBound, variableType,
                                                   hasUnknownArrayBound))
          {
               DiagnosticSink::Report(
                    this->GetContext(),
                    diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                         std::format("Conflicting types in declarations of namespace-scope variable '{}'", name),
                         declarator.name->Source()));
               continue;
          }

          const bool hasStaticSpecifier = node.GetFlags().storageClassSpecifier & ast::StorageClassSpecifier::Static;
          const bool hasExternSpecifier = isBlockExtern || declaredLanguageLinkage.has_value() ||
                                          node.GetFlags().isDirectLinkageSpecification ||
                                          (node.GetFlags().storageClassSpecifier & ast::StorageClassSpecifier::Extern);
          abi::Linkage linkage = abi::Linkage::External;
          if (variable != nullptr)
          {
               if (hasStaticSpecifier && variable->linkage != abi::Linkage::Internal)
               {
                    DiagnosticSink::Report(
                         this->GetContext(),
                         diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                              std::format("Conflicting linkage for namespace-scope variable '{}'", name),
                              declarator.name->Source()));
                    continue;
               }
               linkage = variable->linkage;
          }
          else if (hasStaticSpecifier || NamespaceHasInternalLinkage(scope) ||
                   (HasTopLevelQualifier(variableType, typeSystem::Qualifiers::Const) &&
                    !HasTopLevelQualifier(variableType, typeSystem::Qualifiers::Volatile) && !hasExternSpecifier &&
                    !node.GetFlags().isInline))
               linkage = abi::Linkage::Internal;

          const auto storageDuration = hasThreadStorage ? StorageDuration::ThreadLocal : StorageDuration::Static;
          if (variable != nullptr && variable->storageDuration != storageDuration)
          {
               DiagnosticSink::Report(
                    this->GetContext(),
                    diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                         std::format("Conflicting storage duration for namespace-scope variable '{}'", name),
                         declarator.name->Source()));
               continue;
          }

          std::optional<typeSystem::LanguageLinkage> languageLinkage = declaredLanguageLinkage;
          if (variable != nullptr)
          {
               if (!declaredLanguageLinkage.has_value()) languageLinkage = variable->languageLinkage;
               else if (variable->languageLinkage.has_value() && variable->languageLinkage != declaredLanguageLinkage)
               {
                    DiagnosticSink::Report(
                         this->GetContext(),
                         diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                              std::format("Conflicting language linkage for namespace-scope variable '{}'", name),
                              declarator.name->Source()));
                    continue;
               }
          }
          if (linkage == abi::Linkage::Internal) languageLinkage = std::nullopt;
          else if (!languageLinkage.has_value())
               languageLinkage = typeSystem::LanguageLinkage::Cpp;

          const auto reportWithPreviousDefinition =
               [this, &declarator](std::string message, const Location& previousDefinition)
          {
               auto diagnostic = diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                    std::move(message), declarator.name->Source());
               diagnostic->SubDiagnostics().push_back(std::make_unique<diagnostics::Information>(
                    "note", "previous definition is here", previousDefinition));
               DiagnosticSink::Report(this->GetContext(), std::move(diagnostic));
          };

          auto previousDefinition = variable != nullptr ? variable->definitionSource : std::nullopt;
          std::optional<std::string> definitionError{};
          if (previousDefinition.has_value() && node.GetFlags().isInline &&
              std::ranges::none_of(variable->declarations,
                                   [](const auto& declaration)
                                   {
                                        return declaration.flags.isInline;
                                   }))
          {
               definitionError = std::format(
                    "The first inline declaration of namespace-scope variable '{}' follows a definition", name);
          }
          else if (hasDefinition && previousDefinition.has_value())
          {
               definitionError = std::format("Redefinition of namespace-scope variable '{}'", name);
          }

          if (variable == nullptr)
          {
               variable = std::make_shared<NamespaceVariable>();
               variable->id = VariableId{
                    .translationUnit = this->GetContext().translationUnitId,
                    .value = (*this->GetContext().nextNamespaceVariableId)++,
               };
               variable->type = variableType;
               variable->hasUnknownArrayBound = hasUnknownArrayBound;
               variable->linkage = linkage;
               variable->languageLinkage = languageLinkage;
               variable->storageDuration = storageDuration;
               variable->targetScope = &scope;
               if (isBlockExtern) scope.blockExternVariables.emplace(name, variable);
               else
                    position = scope.variables.emplace(name, variable).first;
          }
          else if (variable->languageLinkage != languageLinkage && linkage != abi::Linkage::Internal)
          {
               variable->languageLinkage = languageLinkage;
          }

          if (!isBlockExtern && position == scope.variables.end())
               position = scope.variables.emplace(name, variable).first;

          if (linkage == abi::Linkage::External && languageLinkage.has_value() &&
              LanguageLinkageAdapter::SharesEntityAcrossNamespaces(*languageLinkage))
               this->GetContext().cLinkageNamespaceVariables.try_emplace(name, variable);

          if (variable->hasUnknownArrayBound && !hasUnknownArrayBound)
          {
               variable->type = variableType;
               variable->hasUnknownArrayBound = false;
          }
          const auto declaratorSource = declarator.source.line != 0 ? declarator.source : declarator.name->Source();
          const auto declarationPoint = Location{declaratorSource.line, declaratorSource.endPosition,
                                                 declaratorSource.endPosition, declaratorSource.fileName};
          variable->declarations.push_back({
               .source = declarator.name->Source(),
               .point = declarationPoint,
               .targetScope = &scope,
               .flags = node.GetFlags(),
               .isDefinition = hasDefinition,
          });
          if (hasDefinition && !variable->definitionSource.has_value())
               variable->definitionSource = declarator.name->Source();
          if (definitionError.has_value())
          {
               reportWithPreviousDefinition(std::move(*definitionError), *previousDefinition);
               continue;
          }

          if (hasDefinition) BuildNamespaceVariableInitialisation(*variable, declarator);

          if (isBlockExtern)
          {
               const auto functionContext =
                    std::ranges::find_if(this->GetContext().contextSequence | std::views::reverse,
                                         [](const auto& context)
                                         {
                                              return dynamic_cast<FunctionContext*>(context.get()) != nullptr;
                                         });
               if (functionContext != this->GetContext().contextSequence.rend())
               {
                    if (auto* functionScope = dynamic_cast<FunctionScope*>(&(*functionContext)->GetScope());
                        functionScope != nullptr)
                         functionScope->blockExternDeclarations.push_back({
                              .name = name,
                              .variableId = variable->id,
                              .type = variableType,
                              .targetScope = &scope,
                              .source = declarator.name->Source(),
                         });
               }
          }
     }

     DiagnosticSink::Report(this->GetContext(),
                            diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                                 "Namespace-scope variable code generation is not supported yet", node.Source()));
}

void ecpps::ir::IR::ParseVariableDeclaration(const ast::VariableDeclarationNode& node)
{
     auto& allocator = *this->GetContext().nodeAllocator;

     const auto typeDiagnosticsBefore = DiagnosticSink::Count(this->GetContext());
     if (node.GetFlags().isTypedef)
     {
          const auto* declaredType = ParseType(node.Type());
          if (declaredType == nullptr)
          {
               if (DiagnosticSink::Count(this->GetContext()) != typeDiagnosticsBefore) return;
               DiagnosticSink::Report(
                    this->GetContext(),
                    diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                         std::format("Unknown type {} in typedef declaration", node.Type()->ToString(0)),
                         node.Source()));
               return;
          }

          auto& currentScope = this->GetContext().contextSequence.back()->GetScope();
          for (const auto& decl : node.Declarators())
          {
               const auto* idNodePtr = decl.name.get();
               const auto* idExpr = dynamic_cast<const ast::IdentifierNode*>(idNodePtr);
               if (idExpr == nullptr)
               {
                    DiagnosticSink::Report(this->GetContext(),
                                           diagnostics::DiagnosticsBuilder<diagnostics::SyntaxError>{}.Build(
                                                "Expected identifier in typedef declarator", decl.name->Source()));
                    continue;
               }

               const std::string typedefName{idExpr->Value().View()};
               const auto* aliasType = declaredType;
               if (decl.syntax != nullptr)
               {
                    const auto resolved = ResolveDeclaratorType(*decl.syntax, declaredType, typedefName, false);
                    if (resolved.failed || resolved.type == nullptr) continue;
                    aliasType = resolved.type;
               }
               if (auto* namespaceScope = dynamic_cast<NamespaceScope*>(&currentScope);
                   namespaceScope != nullptr &&
                   CheckNamespaceVariableConflict(*namespaceScope, typedefName, "type alias", decl.name->Source()))
                    continue;
               currentScope.typeAliases[typedefName] = aliasType;
          }

          return;
     }

     if (CheckUnsupportedVariableSpecifier(node)) return;

     const auto storageSpecifier = node.GetFlags().storageClassSpecifier;
     if (node.GetFlags().isDirectLinkageSpecification && node.GetFlags().hasExplicitStorageClassSpecifier)
     {
          DiagnosticSink::Report(
               this->GetContext(),
               diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                    "A declaration directly contained in a linkage specification cannot specify a storage class",
                    node.Source()));
          return;
     }
     if ((storageSpecifier & ast::StorageClassSpecifier::Static) &&
         (storageSpecifier & ast::StorageClassSpecifier::Extern))
     {
          DiagnosticSink::Report(
               this->GetContext(),
               diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                    "A variable declaration cannot specify both 'static' and 'extern'", node.Source()));
          return;
     }
     if (storageSpecifier & ast::StorageClassSpecifier::Mutable)
     {
          DiagnosticSink::Report(
               this->GetContext(),
               diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                    "The 'mutable' specifier can only be used on a non-static data member", node.Source()));
          return;
     }

     auto* const context = this->GetContext().contextSequence.back().get();
     if (auto* const namespaceContext = dynamic_cast<NamespaceContext*>(context); namespaceContext != nullptr)
     {
          auto* const namespaceScope = dynamic_cast<NamespaceScope*>(&namespaceContext->GetScope());
          runtime_assert(namespaceScope != nullptr, "Namespace context does not own a namespace scope");
          if (namespaceScope != nullptr) ParseNamespaceVariableDeclaration(node, *namespaceScope);
          return;
     }

     if (node.GetFlags().isInline)
     {
          DiagnosticSink::Report(
               this->GetContext(),
               diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                    "The 'inline' specifier cannot be used on a block-scope variable declaration", node.Source()));
          return;
     }

     if (node.GetFlags().storageClassSpecifier & ast::StorageClassSpecifier::ThreadLocal)
     {
          DiagnosticSink::Report(this->GetContext(), diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                                                          "thread_local storage is not supported yet", node.Source()));
          return;
     }
     if (node.GetFlags().storageClassSpecifier & ast::StorageClassSpecifier::Extern)
     {
          if (dynamic_cast<FunctionContext*>(context) == nullptr)
          {
               DiagnosticSink::Report(
                    this->GetContext(),
                    diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                         "Block-scope extern variable declarations are not supported in this context", node.Source()));
               return;
          }
          if (node.GetFlags().languageLinkage.has_value())
          {
               DiagnosticSink::Report(this->GetContext(),
                                      diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                                           "A linkage specification must appear at namespace scope", node.Source()));
               return;
          }
          if (std::ranges::any_of(node.Declarators(),
                                  [](const auto& declarator)
                                  {
                                       return declarator.initialiser != nullptr;
                                  }))
          {
               DiagnosticSink::Report(
                    this->GetContext(),
                    diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                         "A block-scope extern variable declaration cannot have an initialiser", node.Source()));
               return;
          }

          const auto namespaceContext =
               std::ranges::find_if(this->GetContext().contextSequence | std::views::reverse,
                                    [](const auto& enclosingContext)
                                    {
                                         return dynamic_cast<NamespaceScope*>(&enclosingContext->GetScope()) != nullptr;
                                    });
          if (namespaceContext == this->GetContext().contextSequence.rend())
          {
               DiagnosticSink::Report(
                    this->GetContext(),
                    diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                         "A block-scope extern declaration has no enclosing namespace", node.Source()));
               return;
          }
          auto* const namespaceScope = dynamic_cast<NamespaceScope*>(&(*namespaceContext)->GetScope());
          runtime_assert(namespaceScope != nullptr, "Namespace context did not own a namespace scope");
          if (namespaceScope != nullptr) ParseNamespaceVariableDeclaration(node, *namespaceScope, true);
          return;
     }
     if (node.GetFlags().storageClassSpecifier & ast::StorageClassSpecifier::Static)
     {
          DiagnosticSink::Report(this->GetContext(),
                                 diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                                      "Block-scope static variables are not supported yet", node.Source()));
          return;
     }

     auto* const functionContext = dynamic_cast<FunctionContext*>(context);
     if (functionContext == nullptr)
     {
          DiagnosticSink::Report(this->GetContext(),
                                 diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                                      "Variable declarations are not supported in this context", node.Source()));
          return;
     }

     auto& fscope = functionContext->GetScope<FunctionScope>(); // NOLINT(clang-analyzer-core.CallAndMessage)

     const auto* declaredType = ParseType(node.Type());
     if (declaredType == nullptr)
     {
          if (DiagnosticSink::Count(this->GetContext()) != typeDiagnosticsBefore) return;
          DiagnosticSink::Report(
               this->GetContext(),
               diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                    std::format("Unknown type {} in variable declaration", node.Type()->ToString(0)), node.Source()));
          return;
     }

     for (const auto& decl : node.Declarators())
     {
          auto* const idNodePtr = decl.name.get();
          const auto* const idExpr = dynamic_cast<const ast::IdentifierNode*>(idNodePtr);
          if (idExpr == nullptr)
          {
               DiagnosticSink::Report(this->GetContext(),
                                      diagnostics::DiagnosticsBuilder<diagnostics::SyntaxError>{}.Build(
                                           "Expected identifier in variable declarator", decl.name->Source()));
               continue;
          }

          const std::string varName{idExpr->Value().View()};
          const auto* variableType = declaredType;
          if (decl.syntax != nullptr)
          {
               const auto resolved = ResolveDeclaratorType(*decl.syntax, declaredType, varName, false);
               if (resolved.failed || resolved.type == nullptr) continue;
               variableType = resolved.type;
          }
          bool inferLastArrayFromInitialiser = false;
          bool arrayBoundsFailed = false;
          const auto isArray = variableType->CastTo<typeSystem::ArrayType>() != nullptr ||
                               (decl.syntax == nullptr && !decl.arrayLevels.empty());

          std::vector<const ast::NodePointer*> arrayLevels{};
          if (decl.syntax == nullptr)
          {
               arrayLevels.reserve(decl.arrayLevels.size());
               for (const auto& arrayLevel : decl.arrayLevels) arrayLevels.push_back(&arrayLevel);
          }

          for (std::size_t levelIndex = arrayLevels.size(); levelIndex-- > 0;)
          {
               const auto& arrayLevel = *arrayLevels[levelIndex];

               if (arrayLevel == nullptr)
               {
                    if (levelIndex != 0)
                    {
                         DiagnosticSink::Report(
                              this->GetContext(),
                              std::make_unique<diagnostics::TypeError>(
                                   std::format("Declaration of '{}' introduces an array of unbounded arrays which is "
                                               "not allowed, only the top-level array might be unbounded",
                                               varName),
                                   node.Source()));
                         arrayBoundsFailed = true;
                         break;
                    }
                    inferLastArrayFromInitialiser = true;
                    continue;
               }

               const auto arrayLevelExpression = ParseExpression(arrayLevel);
               if (arrayLevelExpression == nullptr)
               {
                    arrayBoundsFailed = true;
                    break;
               }

               auto constexprArraySize =
                    arrayLevelExpression->Value()->TryConstantEvaluate(EvaluationContext{.currentDepth = 0});
               if (!constexprArraySize.has_value())
               {
                    DiagnosticSink::Report(
                         this->GetContext(),
                         std::make_unique<diagnostics::TypeError>(
                              std::format("Arrays bounds must be defined by a constant expression", varName),
                              arrayLevel->Source()));

                    auto& nestedDiagnostics = constexprArraySize.error();

                    while (!nestedDiagnostics.empty())
                    {
                         DiagnosticSink::Report(this->GetContext(), std::move(nestedDiagnostics.top()));
                         nestedDiagnostics.pop();
                    }
                    arrayBoundsFailed = true;
                    break;
               }
               const auto& arraySize = *constexprArraySize;
               if (!std::holds_alternative<std::uint64_t>(arraySize.variant))
               {
                    DiagnosticSink::Report(this->GetContext(),
                                           std::make_unique<diagnostics::TypeError>(
                                                std::format("Arrays bounds must be defined by an integer", varName),
                                                arrayLevel->Source()));
                    arrayBoundsFailed = true;
                    break;
               }
               const auto length = std::get<std::uint64_t>(arraySize.variant);

               TypeRequest arrayRequest{};
               arrayRequest.kind = TypeKind::Compound;
               arrayRequest.data = BoundedArrayRequest{.elementType = variableType, .size = length};

               variableType = GetTypeContext().Get(arrayRequest);
          }

          if (arrayBoundsFailed) continue;

          if (inferLastArrayFromInitialiser)
          {
               const auto inferredLength =
                    InferArrayLength(decl.initialiser, variableType, varName, decl.name->Source());
               if (!inferredLength.has_value()) continue;

               TypeRequest arrayRequest{};
               arrayRequest.kind = TypeKind::Compound;
               arrayRequest.data = BoundedArrayRequest{.elementType = variableType, .size = *inferredLength};
               if (!RequireComplete(variableType, decl.name->Source(), "an array element type"))
               {
                    arrayBoundsFailed = true;
                    break;
               }
               variableType = GetTypeContext().Get(arrayRequest);
          }

          bool isDuplicate = false;
          for (const auto& v : fscope.Locals())
          {
               if (v.Name() == varName)
               {
                    isDuplicate = true;
                    break;
               }
          }
          if (!isDuplicate)
          {
               for (const auto& p : fscope.parameters)
               {
                    if (p.name == varName)
                    {
                         isDuplicate = true;
                         break;
                    }
               }
          }
          if (isDuplicate)
          {
               DiagnosticSink::Report(this->GetContext(),
                                      diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                                           "Redefinition of variable '" + varName + "'", decl.name->Source()));
               continue;
          }
          if (!RequireComplete(variableType, decl.name->Source(), "an object definition")) continue;

          auto* const function = dynamic_cast<FunctionContext*>(this->GetContext().contextSequence.back().get());
          runtime_assert(function != nullptr, "Function was null when parsing the function");

          const bool isExplicitlyConst = IsExplicitlyConstObjectType(node.Type().get());
          Variable varEntry{varName, variableType, StorageDuration::Automatic, node.Source(), isExplicitlyConst};
          const auto ssaIndex = function->GetNextRegisterIndex();

          fscope.Locals().emplace_back(FunctionScope::LocalEntity{std::move(varEntry)});
          RegisterPriorityInfo info{.regClass = RegisterClass::LocalVariable};
          auto ssaNodeUnique = std::unique_ptr<ir::SingleAssignRegisterNode, IRDeleter>{new (
               allocator) ir::SingleAssignRegisterNode(ssaIndex, info, variableType->Width(), variableType->Alignment(),
                                                       decl.name->Source(), variableType->Size())};
          auto* ssaNode = ssaNodeUnique.get();

          function->RegisterAllocReg(varName, ssaNode);

          this->_built.push_back(std::unique_ptr<ir::AllocationNode, IRDeleter>{
               new (allocator) ir::AllocationNode(std::move(ssaNodeUnique), decl.name->Source())});

          InitialiseLocal(decl, variableType, varName, ssaNode, isArray);
     }
}

void ecpps::ir::IR::InitialiseLocal(const ast::VariableDeclarationNode::Declarator& decl,
                                    typeSystem::NonowningTypePointer variableType, const std::string& varName,
                                    SingleAssignRegisterNode* ssaNode, bool isArray)
{
     auto& allocator = *this->GetContext().nodeAllocator;
     const auto* elementType = detail::StripArrayLayers(variableType);
     const auto diagnoseConstScalarDefaultInitialisation = [&](typeSystem::NonowningTypePointer type)
     {
          const auto* qualifiedType = type->CastTo<typeSystem::QualifiedType>();
          if (qualifiedType == nullptr || !qualifiedType->IsConst()) return;
          DiagnosticSink::Report(
               this->GetContext(),
               diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                    "A const-qualified scalar object requires an initialiser during default-initialisation",
                    decl.name->Source()));
     };

     if (typeSystem::IsClass(variableType))
     {
          const auto* objectAddress = AddressOfAllocation(ssaNode, variableType, decl.name->Source());
          if (decl.initialiser == nullptr)
               InitialiseAtAddress(variableType, objectAddress, nullptr, ast::InitialisationType::Default,
                                   ObjectInitialisationMode::Default, decl.name->Source());
          else
               InitialiseAtAddress(variableType, objectAddress, &decl.initialiser, decl.initialiserType,
                                   ObjectInitialisationMode::Explicit, decl.initialiser->Source());
          RegisterObjectForDestruction(variableType, objectAddress, decl.name->Source());
          return;
     }

     if (variableType->CastTo<typeSystem::ReferenceType>() != nullptr)
     {
          if (decl.initialiser == nullptr)
          {
               DiagnosticSink::Report(this->GetContext(),
                                      diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                                           "A reference variable requires an initialiser", decl.name->Source()));
               return;
          }
          const auto* referenceStorage = AddressOfAllocation(ssaNode, variableType, decl.name->Source());
          InitialiseReferenceAtAddress(variableType, referenceStorage, &decl.initialiser, decl.initialiserType,
                                       decl.initialiser->Source());
          return;
     }

     if (decl.initialiser == nullptr)
     {
          if (isArray && typeSystem::IsClass(elementType))
          {
               const auto* objectAddress = AddressOfAllocation(ssaNode, variableType, decl.name->Source());
               InitialiseAtAddress(variableType, objectAddress, nullptr, ast::InitialisationType::Default,
                                   ObjectInitialisationMode::Default, decl.name->Source());
               RegisterObjectForDestruction(variableType, objectAddress, decl.name->Source());
          }
          else
               diagnoseConstScalarDefaultInitialisation(elementType);
          return;
     }

     if (isArray)
     {
          if (typeSystem::IsClass(elementType))
          {
               const auto* objectAddress = AddressOfAllocation(ssaNode, variableType, decl.name->Source());
               if (dynamic_cast<const ast::InitialiserListNode*>(decl.initialiser.get()) != nullptr)
               {
                    InitialiseAtAddress(variableType, objectAddress, &decl.initialiser, decl.initialiserType,
                                        ObjectInitialisationMode::Explicit, decl.initialiser->Source());
                    RegisterObjectForDestruction(variableType, objectAddress, decl.name->Source());
               }
               else
               {
                    DiagnosticSink::Report(
                         this->GetContext(),
                         diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                              "An array of class objects requires a braced initialiser", decl.initialiser->Source()));
               }
               return;
          }

          auto arrayInitialiser = ParseArrayInitialiser(decl.initialiser, variableType, varName);
          if (arrayInitialiser == nullptr) return;

          auto ownedArrayNode = std::move(*arrayInitialiser).Value();
          this->_built.push_back(std::unique_ptr<ir::SSAArrayStoreNode, IRDeleter>{
               new (allocator) ir::SSAArrayStoreNode(ssaNode, std::move(ownedArrayNode), decl.initialiser->Source())});
          return;
     }

     const auto diagnosticsBefore = DiagnosticSink::List(this->GetContext()).size();
     auto initExpr = PickInitialiser(decl.initialiser, variableType, decl.initialiserType);
     if (initExpr == nullptr)
     {
          if (std::ranges::any_of(DiagnosticSink::List(this->GetContext()) | std::views::drop(diagnosticsBefore),
                                  [](const auto& diagnostic)
                                  {
                                       return diagnostic->Level() == diagnostics::DiagnosticsLevel::Error;
                                  }))
               return;
          DiagnosticSink::Report(this->GetContext(), diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                                                          "Invalid initialiser for variable '" + varName + "'",
                                                          decl.initialiser->Source()));
          return;
     }

     if (const auto* integralInitExpr = dynamic_cast<IntegralNode*>(initExpr->Value().get());
         integralInitExpr != nullptr && !IsBoolean(variableType))
     {
          this->_built.push_back(std::unique_ptr<ir::SSAStoreIntegerNode, IRDeleter>{
               new (allocator)
                    ir::SSAStoreIntegerNode(ssaNode, integralInitExpr->Value(), detail::AccessForStorage(variableType),
                                            decl.initialiser->Source(), IsBoolean(variableType))});
     }
     else
     {
          const auto* initReg = LowerExpressionLoaded(std::move(initExpr), this->_built);
          if (initReg != nullptr)
          {
               this->_built.push_back(std::unique_ptr<ir::SSAStoreNode, IRDeleter>{new (allocator) ir::SSAStoreNode(
                    ssaNode, initReg, detail::AccessForStorage(variableType), decl.initialiser->Source())});
          }
     }
}

ecpps::Expression ecpps::ir::IR::PickInitialiser(const ast::NodePointer& expression,
                                                 typeSystem::NonowningTypePointer desiredType,
                                                 ast::InitialisationType type)
{
     switch (type)
     {
     case ast::InitialisationType::ParenthesisedExpressionList:
          return this->ParseDirectInitialisation(expression, desiredType);
     case ast::InitialisationType::BracedInitialiser: return this->ParseListInitialisation(expression, desiredType);
     case ast::InitialisationType::EqualInitialiser:
     {
          return this->ParseCopyInitialisation(expression, desiredType);
     }
     case ast::InitialisationType::Default:
     {
          // TODO: Implement
     }
     break;
     default:
          DiagnosticSink::Report(this->GetContext(), diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                                                          "Unknown initialisation type", expression->Source()));
          break;
     }
     throw TracedException(std::logic_error("Unknown initialisation type"));
}

ecpps::Expression ecpps::ir::IR::ParseDirectInitialisation(const ecpps::ast::NodePointer& expression,
                                                           ecpps::typeSystem::NonowningTypePointer desiredType)
{
     auto operand = ParseExpression(expression, desiredType);
     if (operand == nullptr) return nullptr;
     if (IsBoolean(desiredType) && IsBoolean(operand->Type())) return operand;

     auto converted = ConvertTo(std::move(operand), desiredType, true);
     if (converted == nullptr)
     {
          DiagnosticSink::Report(this->GetContext(),
                                 diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                                      "Cannot convert initialiser to variable type of '" + desiredType->Name() + "'",
                                      expression->Source()));
     }
     return converted;
}

ecpps::Expression ecpps::ir::IR::ParseCopyInitialisation(const ecpps::ast::NodePointer& expression,
                                                         ecpps::typeSystem::NonowningTypePointer desiredType)
{
     runtime_assert(desiredType != nullptr, "Invalid variable type");

     if (desiredType == nullptr || expression == nullptr) return nullptr;

     if (dynamic_cast<const ast::InitialiserListNode*>(expression.get()) != nullptr)
          return this->ParseListInitialisation(expression, desiredType);

     auto operand = ParseExpression(expression, desiredType);
     if (operand == nullptr) return nullptr;

     auto converted = ConvertTo(std::move(operand), desiredType);
     if (converted == nullptr)
     {
          DiagnosticSink::Report(this->GetContext(),
                                 diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                                      "Cannot convert initialiser to variable type of '" + desiredType->Name() + "'",
                                      expression->Source()));
     }
     return converted;
}

ecpps::Expression ecpps::ir::IR::ParseZeroInitialisation(typeSystem::NonowningTypePointer desiredType,
                                                         const Location& source)
{
     if (desiredType == nullptr) return nullptr;
     if (desiredType->CastTo<typeSystem::PointerType>() != nullptr)
     {
          return std::make_unique<PRValue>(desiredType,
                                           std::unique_ptr<IntegralNode, IRDeleter>{
                                                new (*this->GetContext().nodeAllocator) IntegralNode(0, source)},
                                           true);
     }
     if (IsScalar(desiredType))
     {
          if (IsIntegral(desiredType))
          {
               return std::make_unique<PRValue>(desiredType,
                                                std::unique_ptr<IntegralNode, IRDeleter>{
                                                     new (*this->GetContext().nodeAllocator) IntegralNode(0, source)},
                                                true);
          }
     }
     else if (const auto* const arrayType = desiredType->CastTo<typeSystem::ArrayType>(); arrayType != nullptr)
     {
          const auto* const elementType = arrayType->ElementType()->CastTo<typeSystem::IntegralType>();
          if (elementType != nullptr)
          {
               std::vector<std::uint32_t> values(arrayType->ElementCount(), 0u);
               auto arrayNode = std::unique_ptr<IntegerArrayNode, IRDeleter>{
                    new (*this->GetContext().nodeAllocator) IntegerArrayNode(std::move(values), elementType, source)};
               return std::make_unique<PRValue>(desiredType, std::move(arrayNode), true);
          }
     }
     DiagnosticSink::Report(this->GetContext(), diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                                                     "Zero initialisation is not supported for this type", source));
     return nullptr;
}

ecpps::Expression ecpps::ir::IR::ParseValueInitialisation(typeSystem::NonowningTypePointer desiredType,
                                                          const Location& source)
{
     // TODO: Classes
     if (desiredType == nullptr) return nullptr;
     return ParseZeroInitialisation(desiredType, source);
}

ecpps::Expression ecpps::ir::IR::ParseListInitialisation(const ast::NodePointer& expression,
                                                         typeSystem::NonowningTypePointer desiredType)
{
     if (expression == nullptr || desiredType == nullptr) return nullptr;
     const auto* initialiserListNode = dynamic_cast<const ast::InitialiserListNode*>(expression.get());
     if (initialiserListNode == nullptr)
     {
          DiagnosticSink::Report(this->GetContext(),
                                 diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                                      "Expected an initialiser list for list initialisation", expression->Source()));
          return nullptr;
     }

     // TODO: Check if aggregate
     if (IsClass(desiredType) /* && IsAggregate(desiredType) */)
     {
          return ParseAggregateInitialisation(expression, desiredType);
     }
     std::vector<Expression> initialisers{};
     for (const auto& init : initialiserListNode->Initialisers())
     {
          auto parsedInit = ParseExpression(init);
          if (parsedInit == nullptr) return nullptr;
          initialisers.push_back(std::move(parsedInit));
     }
     if (initialisers.empty())
     {
          return ParseValueInitialisation(desiredType, expression->Source());
     }

     if (const auto* const arrayType = desiredType->CastTo<typeSystem::ArrayType>(); arrayType != nullptr)
     {
          const auto* const elementType = arrayType->ElementType()->CastTo<typeSystem::IntegralType>();
          if (elementType == nullptr)
          {
               DiagnosticSink::Report(
                    this->GetContext(),
                    diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                         "List initialisation is only supported for arrays of integral types", expression->Source()));
               return nullptr;
          }

          if (initialisers.size() > arrayType->ElementCount())
          {
               DiagnosticSink::Report(
                    this->GetContext(),
                    diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                         std::format("Cannot initialise an array with more elements than it can hold. Provided {} "
                                     "elements for an array of `{}` `{}`s",
                                     initialisers.size(), arrayType->ElementCount(),
                                     arrayType->ElementType()->RawName()),
                         expression->Source()));
               return nullptr;
          }

          std::vector<std::uint32_t> values{};
          values.reserve(arrayType->ElementCount());
          for (const auto& initialiser : initialisers)
          {
               if (IsNarrowingConversion(initialiser, arrayType->ElementType()))
               {
                    DiagnosticSink::Report(
                         this->GetContext(),
                         diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                              std::format("Narrowing conversion from '{}' to '{}' is not allowed in array "
                                          "aggregate initialisation",
                                          initialiser->Type()->Name(), arrayType->ElementType()->Name()),
                              initialiser->Value()->Source()));
                    return nullptr;
               }
               const auto constant = initialiser->Value()->TryConstantEvaluate(EvaluationContext{.currentDepth = 0});
               if (!constant.has_value() || !std::holds_alternative<std::uint64_t>(constant->variant))
               {
                    DiagnosticSink::Report(this->GetContext(),
                                           diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                                                "Array elements must currently be initialised with constant integers",
                                                initialiser->Value()->Source()));
                    return nullptr;
               }
               values.push_back(static_cast<std::uint32_t>(std::get<std::uint64_t>(constant->variant)));
          }
          values.resize(arrayType->ElementCount(), 0u);

          auto arrayNode = std::unique_ptr<IntegerArrayNode, IRDeleter>{
               new (*this->GetContext().nodeAllocator)
                    IntegerArrayNode(std::move(values), elementType, expression->Source())};
          return std::make_unique<PRValue>(desiredType, std::move(arrayNode), true);
     }

     if (initialisers.size() == 1 && !IsReference(desiredType))
     {
          auto initialiserExpression = std::move(initialisers.front());
          if (IsNarrowingConversion(initialiserExpression, desiredType))
          {
               DiagnosticSink::Report(this->GetContext(),
                                      diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
                                           "Narrowing conversion from '" + initialiserExpression->Type()->Name() +
                                                "' to '" + desiredType->Name() +
                                                "' is not allowed in list initialisation",
                                           expression->Source()));
               return nullptr;
          }
          return ConvertTo(std::move(initialiserExpression), desiredType);
     }
     DiagnosticSink::Report(
          this->GetContext(),
          diagnostics::DiagnosticsBuilder<diagnostics::TypeError>{}.Build(
               "List initialisation with multiple initialisers is not supported yet", expression->Source()));
     return nullptr;
}
