#include "mulang_frontend/diagnostic.hpp"
#include "mulang_frontend/types.hpp"
namespace mulang_frontend {
const char* diagnostic_code(DiagnosticCode code) {
  switch (code) {
  case DiagnosticCode::Parse: return "E_PARSE";
  case DiagnosticCode::Module: return "E_MODULE";
  case DiagnosticCode::Type: return "E_TYPE";
  case DiagnosticCode::TypeMismatch: return "E_TYPE_MISMATCH";
  case DiagnosticCode::Unsupported: return "E_UNSUPPORTED";
  case DiagnosticCode::Library: return "E_LIBRARY";
  case DiagnosticCode::Codegen: return "E_CODEGEN";
  case DiagnosticCode::Internal: return "E_INTERNAL";
  }
  return "E_INTERNAL";
}
std::string diagnostic_json(const Diagnostic& d) {
  std::string out = ",\"code\":" + quote_json(diagnostic_code(d.code));
  out += ",\"source\":" + quote_json(d.source);
  if (!d.expected.empty()) out += ",\"expected\":" + quote_json(d.expected);
  if (!d.found.empty()) out += ",\"found\":" + quote_json(d.found);
  out += ",\"origins\":[";
  bool first = true;
  for (const auto& f : d.origins) {
    if (!first) out += ',';
    first = false;
    out += "{\"kind\":" + quote_json(f.kind) + ",\"name\":" + quote_json(f.name)
      + ",\"source\":" + quote_json(f.source) + ",\"line\":" + std::to_string(f.line)
      + ",\"column\":" + std::to_string(f.column) + "}";
  }
  return out + "]";
}
std::string diagnostic_report(const std::string& message, int line, int column,
                              const Diagnostic& d) {
  return "{\"error\":" + quote_json(message) + ",\"line\":" + std::to_string(line)
    + ",\"column\":" + std::to_string(column) + diagnostic_json(d) + "}";
}
}
