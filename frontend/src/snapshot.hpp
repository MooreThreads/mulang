#pragma once

#include <cstdint>
#include <cstring>
#include <limits>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include "mulang_frontend/checker.hpp"

namespace mulang_frontend::snapshot {
// Private compiler checkpoint format. It is versioned independently of MLBC.
struct Writer {
  std::string bytes;
  void integer(int value) {
    const auto bits = static_cast<std::uint32_t>(value);
    for (int i = 0; i < 4; ++i)
      bytes.push_back(static_cast<char>(bits >> (8 * i)));
  }
  void count(std::size_t value, const char* context = "collection") {
    if (value > 1000000)
      throw std::runtime_error(std::string("Compiler snapshot ") + context + " is too large: " + std::to_string(value));
    integer(static_cast<int>(value));
  }
  void text(std::string_view value) {
    if (value.size() > INT32_MAX)
      throw std::runtime_error("Compiler snapshot string is too large");
    integer(static_cast<int>(value.size()));
    bytes.append(value);
  }
  void integers(const std::vector<int>& values) {
    count(values.size());
    for (const int value : values) integer(value);
  }
};
struct Reader {
  std::string_view bytes;
  std::size_t offset = 0;
  explicit Reader(std::string_view value) : bytes(value) {}
  [[noreturn]] void fail() const {
    throw std::runtime_error("Invalid C++ compiler snapshot; rebuild the library");
  }
  std::string_view take(std::size_t size) {
    if (size > bytes.size() - offset) fail();
    const auto value = bytes.substr(offset, size);
    offset += size;
    return value;
  }
  int integer() {
    const auto data = take(4);
    std::uint32_t bits = 0;
    for (int i = 0; i < 4; ++i)
      bits |= static_cast<std::uint32_t>(static_cast<unsigned char>(data[i]))
              << (8 * i);
    std::int32_t value;
    std::memcpy(&value, &bits, 4);
    return value;
  }
  int count() {
    const int value = integer();
    if (value < 0 || value > 1000000 ||
        static_cast<std::size_t>(value) > bytes.size() - offset)
      fail();
    return value;
  }
  std::string text() {
    const int size = integer();
    if (size < 0) fail();
    return std::string(take(size));
  }
  std::vector<int> integers() {
    const int size = count();
    std::vector<int> values;
    values.reserve(size);
    for (int i = 0; i < size; ++i) values.push_back(integer());
    return values;
  }
  void end() const {
    if (offset != bytes.size()) fail();
  }
};
inline void write_bindings(Writer& out, const Bindings& bindings) {
  out.count(bindings.count());
  for (const auto& binding : bindings.items()) {
    out.text(binding.name);
    out.integer(binding.type);
    out.integer(binding.mutable_binding);
    out.integer(binding.initialized);
    out.integer(binding.named_function);
  }
}
inline Bindings read_bindings(Reader& in, const TypeArena& types) {
  Bindings result;
  const int size = in.count();
  for (int i = 0; i < size; ++i) {
    Binding b;
    b.name = in.text();
    b.type = in.integer();
    b.mutable_binding = in.integer();
    b.initialized = in.integer();
    b.named_function = in.integer();
    if (b.type < 0 || static_cast<std::size_t>(b.type) >= types.size() ||
        result.find(b.name) >= 0)
      in.fail();
    result.put(std::move(b));
  }
  return result;
}
inline void write_origin(Writer& out, const SourceSpan& span) {
  out.text(span.source);
  out.count(span.origins.size());
  for (const auto& f : span.origins) {
    out.text(f.kind); out.text(f.name); out.text(f.source);
    out.integer(f.line); out.integer(f.column);
  }
}
inline void read_origin(Reader& in, SourceSpan& span) {
  span.source = in.text();
  const auto count = in.count();
  for (int i = 0; i < count; ++i) {
    DiagnosticFrame f;
    f.kind = in.text(); f.name = in.text(); f.source = in.text();
    f.line = in.integer(); f.column = in.integer();
    span.origins.push_back(std::move(f));
  }
}
inline void write_arena(Writer& out, const Arena& arena) {
  out.count(arena.size());
  for (const auto& node : arena.nodes()) {
    out.text(tag_name(node.tag));
    out.text(node.text);
    out.integers(node.children);
    out.integer(node.span.line);
    out.integer(node.span.column);
    out.integer(node.span.offset);
    out.integer(node.span.end_line);
    out.integer(node.span.end_column);
    out.integer(node.span.end_offset);
    write_origin(out, node.span);
  }
}
inline Arena read_arena(Reader& in) {
  Arena arena;
  arena.nodes().clear();
  const int size = in.count();
  if (size == 0) in.fail();
  for (int i = 0; i < size; ++i) {
    Node node;
    if (!tag_from_name(in.text(), node.tag)) in.fail();
    node.text = in.text();
    node.children = in.integers();
    node.span.line = in.integer();
    node.span.column = in.integer();
    node.span.offset = in.integer();
    node.span.end_line = in.integer();
    node.span.end_column = in.integer();
    node.span.end_offset = in.integer();
    read_origin(in, node.span);
    arena.nodes().push_back(std::move(node));
  }
  return arena;
}
}  // namespace mulang_frontend::snapshot
