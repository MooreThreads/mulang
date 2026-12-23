#pragma once
#include <string>
#include <vector>

namespace mulang_frontend {
// Stable categories, independent of the human-readable message.
enum class DiagnosticCode { Parse, Module, Type, TypeMismatch, Unsupported,
                            Library, Codegen, Internal };
const char* diagnostic_code(DiagnosticCode code);
struct DiagnosticFrame {
  std::string kind; // import, instantiation, definition, library
  std::string name;
  std::string source;
  int line = 0;
  int column = 0;
};
struct Diagnostic {
  DiagnosticCode code = DiagnosticCode::Type;
  std::string message;
  std::string source;
  std::string expected;
  std::string found;
  int line = 0;
  int column = 0;
  std::vector<DiagnosticFrame> origins;
};
// JSON members appended to existing single-error reports.
std::string diagnostic_json(const Diagnostic& diagnostic);
std::string diagnostic_report(const std::string& message, int line, int column,
                              const Diagnostic& diagnostic);
} // namespace mulang_frontend
