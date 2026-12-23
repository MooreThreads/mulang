#include "mulang_frontend/interfaces.hpp"

#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace mulang_frontend {
namespace {

constexpr const char* kMagic = "MLMI";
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
      result |= static_cast<std::uint32_t>(static_cast<unsigned char>(
                    value[static_cast<std::size_t>(i)]))
                << (i * 8);
    }
    return result;
  }
  std::uint64_t u64() {
    const std::string value = take(8);
    std::uint64_t result = 0;
    for (int i = 0; i < 8; ++i) {
      result |= static_cast<std::uint64_t>(static_cast<unsigned char>(
                    value[static_cast<std::size_t>(i)]))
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

bool read_table(Reader& input, StringTable& table) {
  const std::uint64_t count = input.u64();
  if (!input.ok() || count > kMaxItems) { return false; }
  for (std::uint64_t i = 0; i < count; ++i) {
    const std::string key = input.text();
    const std::string value = input.text();
    if (!input.ok()) { return false; }
    table.put(key, value);
  }
  return true;
}

void write_table(std::string& out, const StringTable& table) {
  append_u64(out, table.keys.size());
  for (std::size_t i = 0; i < table.keys.size(); ++i) {
    write_text(out, table.keys[i]);
    write_text(out, table.values[i]);
  }
}

bool read_strings(Reader& input, std::vector<std::string>& values) {
  const std::uint64_t count = input.u64();
  if (!input.ok() || count > kMaxItems) { return false; }
  for (std::uint64_t i = 0; i < count; ++i) {
    std::string value = input.text();
    if (!input.ok()) { return false; }
    values.push_back(std::move(value));
  }
  return true;
}

void write_strings(std::string& out, const std::vector<std::string>& values) {
  append_u64(out, values.size());
  for (const std::string& value : values) { write_text(out, value); }
}

}  // namespace

InterfacesReadResult read_interfaces(std::string_view data) {
  InterfacesReadResult result;
  Reader input(data);
  if (input.take(4) != kMagic || input.u32() != kVersion) {
    result.error = "invalid MLMI header";
    return result;
  }
  const std::uint64_t count = input.u64();
  if (!input.ok() || count > kMaxItems) {
    result.error = "invalid MLMI module count";
    return result;
  }
  for (std::uint64_t i = 0; i < count; ++i) {
    ModuleInterface module;
    module.name = input.text();
    if (!input.ok() || !read_table(input, module.exprs) ||
        !read_table(input, module.types) || !read_table(input, module.ctors) ||
        !read_table(input, module.expr_exports) ||
        !read_table(input, module.type_exports) ||
        !read_table(input, module.ctor_exports) ||
        !read_strings(input, module.subscriptables) ||
        !read_strings(input, module.exported_subscriptables)) {
      result.error = "truncated or invalid MLMI module";
      return result;
    }
    result.modules.push_back(std::move(module));
  }
  if (!input.ok() || !input.at_end()) {
    result.error = "trailing or truncated MLMI data";
    return result;
  }
  result.ok = true;
  return result;
}

std::string write_interfaces(const std::vector<ModuleInterface>& modules) {
  std::string out;
  out += kMagic;
  append_u32(out, kVersion);
  append_u64(out, modules.size());
  for (const ModuleInterface& module : modules) {
    write_text(out, module.name);
    write_table(out, module.exprs);
    write_table(out, module.types);
    write_table(out, module.ctors);
    write_table(out, module.expr_exports);
    write_table(out, module.type_exports);
    write_table(out, module.ctor_exports);
    write_strings(out, module.subscriptables);
    write_strings(out, module.exported_subscriptables);
  }
  return out;
}

}  // namespace mulang_frontend
