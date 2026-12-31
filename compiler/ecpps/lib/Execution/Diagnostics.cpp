#include <Execution/Diagnostics.h>
#include <format>
#include <Execution/Context.h>

void ecpps::ir::DiagnosticSink::Report(Context& context, diagnostics::DiagnosticsMessage diagnostic)
{
     if (auto* error = dynamic_cast<diagnostics::Error*>(diagnostic.get()); error != nullptr)
          for (const auto& frame : context.templateInstantiationTrace)
               error->SubDiagnostics().push_back(std::make_unique<diagnostics::Information>(
                    "instantiation", std::format("in instantiation of '{}' required here", frame.name), frame.source));

     context.diagnostics.get().diagnosticsList.push_back(std::move(diagnostic));
}

std::vector<ecpps::diagnostics::DiagnosticsMessage>& ecpps::ir::DiagnosticSink::List(Context& context)
{
     return context.diagnostics.get().diagnosticsList;
}

std::size_t ecpps::ir::DiagnosticSink::Count(const Context& context)
{
     return context.diagnostics.get().diagnosticsList.size();
}
