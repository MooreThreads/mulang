#include "mulang_frontend/library.hpp"

#include <stdexcept>

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

namespace mulang_frontend {
namespace {

constexpr const char* kMagic = "MLLIB";
constexpr std::uint32_t kVersion = 1;
constexpr std::uint64_t kMaxItems = 1000000;

class Reader {
 public:
  explicit Reader(std::string_view data) : data_(data) {}

  bool ok() const { return ok_; }
  bool at_end() const { return position_ == data_.size(); }

  std::string take(std::size_t count) {
    if (!ok_ || count > data_.size() - position_) {
      ok_ = false;
      return "";
    }
    std::string result(data_.substr(position_, count));
    position_ += count;
    return result;
  }

  std::uint32_t u32() {
    const std::string value = take(4);
    std::uint32_t result = 0;
    for (int i = 0; i < 4; ++i) {
      result |= static_cast<std::uint32_t>(
                    static_cast<unsigned char>(value[static_cast<std::size_t>(i)]))
                << (i * 8);
    }
    return result;
  }

  std::uint64_t u64() {
    const std::string value = take(8);
    std::uint64_t result = 0;
    for (int i = 0; i < 8; ++i) {
      result |= static_cast<std::uint64_t>(
                    static_cast<unsigned char>(value[static_cast<std::size_t>(i)]))
                << (i * 8);
    }
    return result;
  }

  std::string text() {
    const std::uint32_t count = u32();
    if (count > data_.size()) {
      ok_ = false;
      return "";
    }
    return take(count);
  }

 private:
  std::string_view data_;
  std::size_t position_ = 0;
  bool ok_ = true;
};

void append_u32(std::string& out, std::uint32_t value) {
  for (int i = 0; i < 4; ++i) {
    out.push_back(static_cast<char>((value >> (i * 8)) & 0xffu));
  }
}

void append_u64(std::string& out, std::uint64_t value) {
  for (int i = 0; i < 8; ++i) {
    out.push_back(static_cast<char>((value >> (i * 8)) & 0xffu));
  }
}

void write_text(std::string& out, const std::string& value) {
  append_u32(out, static_cast<std::uint32_t>(value.size()));
  out += value;
}

bool read_arena(Reader& input, TypeArena& arena) {
  const std::uint64_t count = input.u64();
  if (!input.ok() || count < 1 || count > kMaxItems) { return false; }
  std::deque<Type> items;
  for (std::uint64_t i = 0; i < count; ++i) {
    const std::string tag_name = input.text();
    const std::string text = input.text();
    const std::uint64_t child_count = input.u64();
    if (!input.ok() || child_count > kMaxItems) { return false; }
    TypeTag tag = TypeTag::Unknown;
    if (!type_tag_from_name(tag_name, tag)) { return false; }
    Type node;
    node.tag = tag;
    node.text = text;
    for (std::uint64_t j = 0; j < child_count; ++j) {
      const std::uint64_t child = input.u64();
      if (!input.ok() || child >= count) { return false; }
      node.children.push_back(static_cast<TypeId>(child));
    }
    items.push_back(std::move(node));
  }
  arena.items() = std::move(items);
  return true;
}

void write_arena(std::string& out, const TypeArena& arena) {
  append_u64(out, arena.size());
  for (const Type& node : arena.items()) {
    if (node.binder != kNoBinder || node.parameter_index != -1)
      throw std::runtime_error(
          "MLLIB v1 cannot preserve BinderId; use a compiled MLBC library");
    if (node.declaration != kNoDecl)
      throw std::runtime_error(
          "MLLIB v1 cannot preserve DeclId; use a compiled MLBC library");
    write_text(out, type_tag_name(node.tag));
    write_text(out, node.text);
    append_u64(out, node.children.size());
    for (const TypeId child : node.children) {
      append_u64(out, static_cast<std::uint64_t>(child));
    }
  }
}

}  // namespace

LibraryReadResult read_library(std::string_view data) {
  LibraryReadResult result;
  Reader input(data);
  if (input.take(5) != kMagic || input.u32() != kVersion) {
    result.error = "invalid MLLIB header";
    return result;
  }
  Library library;
  library.abi = input.text();
  library.source_hash = input.text();
  if (!input.ok() || !read_arena(input, library.types)) {
    result.error = "invalid MLLIB type arena";
    return result;
  }
  const std::uint64_t symbol_count = input.u64();
  if (!input.ok() || symbol_count > kMaxItems) {
    result.error = "invalid MLLIB symbol count";
    return result;
  }
  for (std::uint64_t i = 0; i < symbol_count; ++i) {
    LibrarySymbol symbol;
    symbol.module_name = input.text();
    symbol.name = input.text();
    symbol.kind = input.text();
    symbol.type_id = static_cast<int>(input.u64());
    symbol.declaration_offset = static_cast<int>(input.u64());
    symbol.global_slot = static_cast<int>(input.u64());
    symbol.code_id = static_cast<int>(input.u64());
    if (!input.ok()) {
      result.error = "truncated MLLIB symbol";
      return result;
    }
    library.symbols.push_back(std::move(symbol));
  }
  const std::uint64_t descriptor_count = input.u64();
  if (!input.ok() || descriptor_count > kMaxItems) {
    result.error = "invalid MLLIB descriptor count";
    return result;
  }
  for (std::uint64_t i = 0; i < descriptor_count; ++i) {
    LibraryDescriptor descriptor;
    descriptor.kind = input.text();
    descriptor.name = input.text();
    descriptor.owner = input.text();
    descriptor.type_id = static_cast<int>(input.u64());
    descriptor.parameter_count = static_cast<int>(input.u64());
    const std::uint64_t field_count = input.u64();
    if (!input.ok() || field_count > kMaxItems) {
      result.error = "invalid MLLIB descriptor fields";
      return result;
    }
    for (std::uint64_t j = 0; j < field_count; ++j) {
      descriptor.field_types.push_back(static_cast<int>(input.u64()));
    }
    const std::uint64_t member_count = input.u64();
    if (!input.ok() || member_count > kMaxItems) {
      result.error = "invalid MLLIB descriptor members";
      return result;
    }
    for (std::uint64_t j = 0; j < member_count; ++j) {
      descriptor.member_names.push_back(input.text());
    }
    const std::uint64_t member_type_count = input.u64();
    if (!input.ok() || member_type_count > kMaxItems) {
      result.error = "invalid MLLIB descriptor member types";
      return result;
    }
    for (std::uint64_t j = 0; j < member_type_count; ++j) {
      descriptor.member_types.push_back(static_cast<int>(input.u64()));
    }
    const std::uint64_t arity_count = input.u64();
    if (!input.ok() || arity_count > kMaxItems) {
      result.error = "invalid MLLIB descriptor arities";
      return result;
    }
    for (std::uint64_t j = 0; j < arity_count; ++j) {
      descriptor.member_arities.push_back(static_cast<int>(input.u64()));
    }
    descriptor.flags = static_cast<int>(input.u64());
    if (!input.ok()) {
      result.error = "truncated MLLIB descriptor";
      return result;
    }
    library.descriptors.push_back(std::move(descriptor));
  }
  if (!input.ok() || !input.at_end()) {
    result.error = "trailing or truncated MLLIB data";
    return result;
  }
  result.ok = true;
  result.library = std::move(library);
  return result;
}

std::string write_library(const Library& library) {
  std::string out;
  out += kMagic;
  append_u32(out, kVersion);
  write_text(out, library.abi);
  write_text(out, library.source_hash);
  write_arena(out, library.types);
  append_u64(out, library.symbols.size());
  for (const LibrarySymbol& symbol : library.symbols) {
    write_text(out, symbol.module_name);
    write_text(out, symbol.name);
    write_text(out, symbol.kind);
    append_u64(out, static_cast<std::uint64_t>(symbol.type_id));
    append_u64(out, static_cast<std::uint64_t>(symbol.declaration_offset));
    append_u64(out, static_cast<std::uint64_t>(symbol.global_slot));
    append_u64(out, static_cast<std::uint64_t>(symbol.code_id));
  }
  append_u64(out, library.descriptors.size());
  for (const LibraryDescriptor& descriptor : library.descriptors) {
    write_text(out, descriptor.kind);
    write_text(out, descriptor.name);
    write_text(out, descriptor.owner);
    append_u64(out, static_cast<std::uint64_t>(descriptor.type_id));
    append_u64(out, static_cast<std::uint64_t>(descriptor.parameter_count));
    append_u64(out, descriptor.field_types.size());
    for (const int field : descriptor.field_types) {
      append_u64(out, static_cast<std::uint64_t>(field));
    }
    append_u64(out, descriptor.member_names.size());
    for (const std::string& name : descriptor.member_names) {
      write_text(out, name);
    }
    append_u64(out, descriptor.member_types.size());
    for (const int type : descriptor.member_types) {
      append_u64(out, static_cast<std::uint64_t>(type));
    }
    append_u64(out, descriptor.member_arities.size());
    for (const int arity : descriptor.member_arities) {
      append_u64(out, static_cast<std::uint64_t>(arity));
    }
    append_u64(out, static_cast<std::uint64_t>(descriptor.flags));
  }
  return out;
}

}  // namespace mulang_frontend
