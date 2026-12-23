#include <iostream>
#include <stdexcept>
#include "mulang_frontend/checker.hpp"
#include "mulang_frontend/library.hpp"
#include "mulang_frontend/parser.hpp"

using namespace mulang_frontend;

int main() {
  Library library;
  library.abi = "cache-test";
  library.source_hash = "abc";
  library.types.items().clear();
  TypeArena& types = library.types;
  types.add(TypeTag::Unknown, "", {});
  types.add(TypeTag::Int, "Int", {});
  const TypeId record = types.add(TypeTag::Record, "Box", {});
  types.add(TypeTag::Array, "", {record});
  LibrarySymbol symbol;
  symbol.module_name = "dep";
  symbol.name = "value";
  symbol.kind = "value";
  symbol.type_id = 1;
  symbol.declaration_offset = 0;
  symbol.global_slot = 2;
  symbol.code_id = 3;
  library.symbols.push_back(symbol);
  LibraryDescriptor descriptor;
  descriptor.kind = "record";
  descriptor.name = "Box";
  descriptor.type_id = record;
  descriptor.parameter_count = 1;
  descriptor.field_types = {1};
  descriptor.member_names = {"value"};
  descriptor.member_types = {1};
  descriptor.member_arities = {0};
  descriptor.flags = 1;
  library.descriptors.push_back(descriptor);

  const std::string bytes = write_library(library);
  const LibraryReadResult read = read_library(bytes);
  if (!read.ok) {
    std::cerr << "library roundtrip failed: " << read.error << "\n";
    return 1;
  }
  if (read.library.abi != "cache-test" ||
      read.library.symbols.size() != 1 ||
      read.library.descriptors.size() != 1 ||
      read.library.types.size() != 4 ||
      read.library.descriptors[0].member_names[0] != "value" ||
      read.library.symbols[0].code_id != 3) {
    std::cerr << "library roundtrip content mismatch\n";
    return 1;
  }
  const LibraryReadResult bad = read_library("not a library");
  if (bad.ok || bad.error.empty()) {
    std::cerr << "malformed library accepted\n";
    return 1;
  }
  {
    Library identified;
    identified.types.parameter(TypeTag::TypeParam, "T", 0, 0);
    bool rejected = false;
    try {
      write_library(identified);
    } catch (const std::runtime_error& error) {
      rejected = std::string(error.what()).find("cannot preserve BinderId") !=
                 std::string::npos;
    }
    if (!rejected) {
      std::cerr << "legacy MLLIB writer silently erased binder identity\n";
      return 1;
    }
  }

  {
    Library identified;
    identified.types.nominal(TypeTag::Record, "Box", {});
    bool rejected = false;
    try {
      write_library(identified);
    } catch (const std::runtime_error& error) {
      rejected = std::string(error.what()).find("cannot preserve DeclId") !=
                 std::string::npos;
    }
    if (!rejected) {
      std::cerr << "legacy MLLIB writer silently erased declaration identity\n";
      return 1;
    }
  }

  // Descriptor metadata must be usable as a CheckerBase: the record, its
  // method and a precompiled function are visible without source modules.
  Library base_library;
  base_library.abi = "cache-test";
  base_library.types.items().clear();
  TypeArena& base_types = base_library.types;
  base_types.add(TypeTag::Unknown, "", {});
  base_types.add(TypeTag::Int, "Int", {});
  const TypeId box_type = base_types.add(TypeTag::Record, "Box", {});
  const TypeId func_type = base_types.add(TypeTag::Func, "", {1, 1});
  LibraryDescriptor record_descriptor;
  record_descriptor.kind = "record";
  record_descriptor.name = "Box";
  record_descriptor.type_id = box_type;
  record_descriptor.parameter_count = 0;
  record_descriptor.member_names = {"value"};
  record_descriptor.member_types = {1};
  base_library.descriptors.push_back(record_descriptor);
  LibraryDescriptor method_descriptor;
  method_descriptor.kind = "method";
  method_descriptor.name = "get";
  method_descriptor.owner = "Box";
  method_descriptor.type_id = 1;
  method_descriptor.parameter_count = 0;
  base_library.descriptors.push_back(method_descriptor);
  LibrarySymbol inc_symbol;
  inc_symbol.module_name = "dep";
  inc_symbol.name = "inc";
  inc_symbol.kind = "function";
  inc_symbol.type_id = func_type;
  base_library.symbols.push_back(inc_symbol);

  const CheckerBase checker_base = base_from_library(base_library);
  const CheckResult extended = check_with_base(
      parse("val b = Box(1); val value = b.value; val got = b.get(); val x = inc(1);"),
      checker_base);
  if (!extended.ok()) {
    std::cerr << "library base extension failed: " << extended.error << "\n";
    return 1;
  }
  if (extended.globals.find("value") < 0 || extended.globals.find("got") < 0 ||
      extended.globals.find("x") < 0) {
    std::cerr << "library base extension missed a binding\n";
    return 1;
  }

  std::cout << "library tests: all checks passed\n";
  return 0;
}
