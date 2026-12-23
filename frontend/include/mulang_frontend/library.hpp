// MLLIB precompiled library format (new_parser/library.ms).
#pragma once

#include <string>
#include <string_view>
#include <vector>

#include "mulang_frontend/types.hpp"

namespace mulang_frontend {

struct LibrarySymbol {
  std::string module_name;
  std::string name;
  std::string kind;
  int type_id = 0;
  int declaration_offset = 0;
  int global_slot = 0;
  int code_id = 0;
};

struct LibraryDescriptor {
  std::string kind;
  std::string name;
  std::string owner;
  int type_id = 0;
  int parameter_count = 0;
  std::vector<int> field_types;
  std::vector<std::string> member_names;
  std::vector<int> member_types;
  std::vector<int> member_arities;
  // Populated by the current public metadata importer.
  std::vector<bool> member_mutable;
  int flags = 0;
};

struct Library {
  std::string abi;
  std::string source_hash;
  TypeArena types;
  std::vector<LibrarySymbol> symbols;
  std::vector<LibraryDescriptor> descriptors;
};

struct LibraryReadResult {
  bool ok = false;
  Library library;
  std::string error;
};

// Read/write the frozen length-framed MLLIB v1 artifact. Malformed reads fail
// without throwing; the returned library is empty on failure. Writes reject
// BinderId/DeclId-bearing types rather than silently erasing their identity; use
// compiled MLBC libraries for the current frontend contract.
LibraryReadResult read_library(std::string_view data);
std::string write_library(const Library& library);

}  // namespace mulang_frontend
