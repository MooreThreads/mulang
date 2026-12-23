#include "mulang_vm/external_abi.h"

#include <atomic>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

namespace {

struct JsonValue;
using JsonPtr = std::shared_ptr<JsonValue>;

struct JsonValue {
  enum class Type { Null, Bool, Int, Double, String, Array, Object };
  Type type = Type::Null;
  bool boolean = false;
  std::int64_t integer = 0;
  double number = 0.0;
  std::string text;
  std::vector<JsonPtr> items;
  std::vector<std::pair<std::string, JsonPtr>> fields;
};

struct Node {
  JsonPtr root;
  JsonPtr value;
};

thread_local std::unordered_map<std::int64_t, Node> nodes;
thread_local std::int64_t next_id = 1;
thread_local std::string storage;
thread_local std::string parse_error;

class Parser {
 public:
  Parser(const char* data, std::size_t size, const std::string& source)
      : data_(data), size_(size), source_(source) {}

  JsonPtr parse() {
    skip_ws();
    JsonPtr value = parse_value(0);
    if (value == nullptr) {
      return nullptr;
    }
    skip_ws();
    if (pos_ != size_) {
      return fail_node("trailing content after the JSON document");
    }
    return value;
  }

  const std::string& error() const { return error_; }

 private:
  static constexpr int kMaxDepth = 200;

  bool fail_here(const std::string& message) {
    error_ = source_ + ":" + std::to_string(line_) + ":" + std::to_string(column_) + ": " + message;
    return false;
  }

  JsonPtr fail_node(const std::string& message) {
    fail_here(message);
    return nullptr;
  }

  void skip_ws() {
    while (pos_ < size_) {
      const char ch = data_[pos_];
      if (ch == ' ' || ch == '\t' || ch == '\r') {
        ++pos_;
        ++column_;
      } else if (ch == '\n') {
        ++pos_;
        ++line_;
        column_ = 1;
      } else {
        break;
      }
    }
  }

  bool peek(char expected) {
    skip_ws();
    if (pos_ < size_ && data_[pos_] == expected) {
      return true;
    }
    return false;
  }

  bool consume(char expected) {
    if (!peek(expected)) {
      fail_here(std::string("expected '") + expected + "'");
      return false;
    }
    ++pos_;
    ++column_;
    return true;
  }

  bool literal(const char* word) {
    for (const char* it = word; *it != '\0'; ++it) {
      if (pos_ >= size_ || data_[pos_] != *it) {
        fail_here(std::string("invalid literal, expected '") + word + "'");
        return false;
      }
      ++pos_;
      ++column_;
    }
    return true;
  }

  JsonPtr parse_value(int depth) {
    if (depth > kMaxDepth) {
      return fail_node("nesting is too deep");
    }
    skip_ws();
    if (pos_ >= size_) {
      return fail_node("unexpected end of JSON input");
    }
    const char ch = data_[pos_];
    switch (ch) {
      case '{': return parse_object(depth);
      case '[': return parse_array(depth);
      case '"': {
        auto value = std::make_shared<JsonValue>();
        value->type = JsonValue::Type::String;
        if (!parse_string_into(value->text)) {
          return nullptr;
        }
        return value;
      }
      case 't': {
        if (!literal("true")) {
          return nullptr;
        }
        auto value = std::make_shared<JsonValue>();
        value->type = JsonValue::Type::Bool;
        value->boolean = true;
        return value;
      }
      case 'f': {
        if (!literal("false")) {
          return nullptr;
        }
        auto value = std::make_shared<JsonValue>();
        value->type = JsonValue::Type::Bool;
        value->boolean = false;
        return value;
      }
      case 'n': {
        if (!literal("null")) {
          return nullptr;
        }
        return std::make_shared<JsonValue>();
      }
      default: return parse_number();
    }
  }

  JsonPtr parse_object(int depth) {
    if (!consume('{')) {
      return nullptr;
    }
    auto value = std::make_shared<JsonValue>();
    value->type = JsonValue::Type::Object;
    if (peek('}')) {
      ++pos_;
      ++column_;
      return value;
    }
    while (true) {
      skip_ws();
      std::string key;
      if (pos_ >= size_ || data_[pos_] != '"') {
        return fail_node("expected a quoted object key");
      }
      if (!parse_string_into(key)) {
        return nullptr;
      }
      if (!consume(':')) {
        return nullptr;
      }
      JsonPtr child = parse_value(depth + 1);
      if (child == nullptr) {
        return nullptr;
      }
      value->fields.emplace_back(std::move(key), std::move(child));
      if (peek(',')) {
        ++pos_;
        ++column_;
        continue;
      }
      if (consume('}')) {
        return value;
      }
      return nullptr;
    }
  }

  JsonPtr parse_array(int depth) {
    if (!consume('[')) {
      return nullptr;
    }
    auto value = std::make_shared<JsonValue>();
    value->type = JsonValue::Type::Array;
    if (peek(']')) {
      ++pos_;
      ++column_;
      return value;
    }
    while (true) {
      JsonPtr child = parse_value(depth + 1);
      if (child == nullptr) {
        return nullptr;
      }
      value->items.push_back(std::move(child));
      if (peek(',')) {
        ++pos_;
        ++column_;
        continue;
      }
      if (consume(']')) {
        return value;
      }
      return nullptr;
    }
  }

  void append_utf8(std::string& out, unsigned long code) {
    if (code < 0x80) {
      out.push_back(static_cast<char>(code));
    } else if (code < 0x800) {
      out.push_back(static_cast<char>(0xC0 | (code >> 6)));
      out.push_back(static_cast<char>(0x80 | (code & 0x3F)));
    } else if (code < 0x10000) {
      out.push_back(static_cast<char>(0xE0 | (code >> 12)));
      out.push_back(static_cast<char>(0x80 | ((code >> 6) & 0x3F)));
      out.push_back(static_cast<char>(0x80 | (code & 0x3F)));
    } else {
      out.push_back(static_cast<char>(0xF0 | (code >> 18)));
      out.push_back(static_cast<char>(0x80 | ((code >> 12) & 0x3F)));
      out.push_back(static_cast<char>(0x80 | ((code >> 6) & 0x3F)));
      out.push_back(static_cast<char>(0x80 | (code & 0x3F)));
    }
  }

  bool parse_hex4(unsigned long* out) {
    if (size_ - pos_ < 4) {
      fail_here("truncated \\u escape");
      return false;
    }
    unsigned long code = 0;
    for (int i = 0; i < 4; ++i) {
      const char ch = data_[pos_ + i];
      unsigned long digit;
      if (ch >= '0' && ch <= '9') {
        digit = static_cast<unsigned long>(ch - '0');
      } else if (ch >= 'a' && ch <= 'f') {
        digit = static_cast<unsigned long>(ch - 'a' + 10);
      } else if (ch >= 'A' && ch <= 'F') {
        digit = static_cast<unsigned long>(ch - 'A' + 10);
      } else {
        fail_here("invalid \\u escape");
        return false;
      }
      code = code * 16 + digit;
    }
    pos_ += 4;
    column_ += 4;
    *out = code;
    return true;
  }

  bool parse_string_into(std::string& out) {
    ++pos_;
    ++column_;
    while (pos_ < size_) {
      const char ch = data_[pos_];
      if (ch == '"') {
        ++pos_;
        ++column_;
        return true;
      }
      if (ch == '\\') {
        ++pos_;
        ++column_;
        if (pos_ >= size_) {
          return fail_here("truncated escape");
        }
        const char escape = data_[pos_];
        switch (escape) {
          case '"': out.push_back('"'); break;
          case '\\': out.push_back('\\'); break;
          case '/': out.push_back('/'); break;
          case 'b': out.push_back('\b'); break;
          case 'f': out.push_back('\f'); break;
          case 'n': out.push_back('\n'); break;
          case 'r': out.push_back('\r'); break;
          case 't': out.push_back('\t'); break;
          case 'u': {
            ++pos_;
            ++column_;
            unsigned long code = 0;
            if (!parse_hex4(&code)) {
              return false;
            }
            if (code >= 0xD800 && code <= 0xDBFF && size_ - pos_ >= 6
                && data_[pos_] == '\\' && data_[pos_ + 1] == 'u') {
              const std::size_t saved = pos_;
              pos_ += 2;
              unsigned long low = 0;
              if (parse_hex4(&low) && low >= 0xDC00 && low <= 0xDFFF) {
                code = 0x10000 + ((code - 0xD800) << 10) + (low - 0xDC00);
              } else {
                pos_ = saved;
              }
            }
            append_utf8(out, code);
            continue;
          }
          default: return fail_here("invalid escape sequence");
        }
        ++pos_;
        ++column_;
        continue;
      }
      if (static_cast<unsigned char>(ch) < 0x20) {
        return fail_here("unescaped control character in string");
      }
      out.push_back(ch);
      ++pos_;
      ++column_;
    }
    return fail_here("unterminated string");
  }

  JsonPtr parse_number() {
    const std::size_t start = pos_;
    if (pos_ < size_ && data_[pos_] == '-') {
      ++pos_;
    }
    while (pos_ < size_ && data_[pos_] >= '0' && data_[pos_] <= '9') {
      ++pos_;
    }
    bool is_float = false;
    if (pos_ < size_ && data_[pos_] == '.') {
      is_float = true;
      ++pos_;
      while (pos_ < size_ && data_[pos_] >= '0' && data_[pos_] <= '9') {
        ++pos_;
      }
    }
    if (pos_ < size_ && (data_[pos_] == 'e' || data_[pos_] == 'E')) {
      is_float = true;
      ++pos_;
      if (pos_ < size_ && (data_[pos_] == '+' || data_[pos_] == '-')) {
        ++pos_;
      }
      while (pos_ < size_ && data_[pos_] >= '0' && data_[pos_] <= '9') {
        ++pos_;
      }
    }
    if (pos_ == start || (pos_ == start + 1 && data_[start] == '-')) {
      return fail_node("invalid number");
    }
    const std::string token(data_ + start, pos_ - start);
    column_ += pos_ - start;
    auto value = std::make_shared<JsonValue>();
    if (!is_float) {
      try {
        std::size_t used = 0;
        const long long parsed = std::stoll(token, &used);
        if (used == token.size()) {
          value->type = JsonValue::Type::Int;
          value->integer = parsed;
          return value;
        }
      } catch (const std::exception&) {
        // Fall through to double for out-of-range integers.
      }
    }
    try {
      value->type = JsonValue::Type::Double;
      value->number = std::stod(token);
    } catch (const std::exception&) {
      return fail_node("invalid number '" + token + "'");
    }
    return value;
  }

  const char* data_;
  std::size_t size_;
  std::size_t pos_ = 0;
  std::size_t line_ = 1;
  std::size_t column_ = 1;
  std::string source_;
  std::string error_;
};

bool fail(MLGExtError* error, const char* message) {
  if (error) {
    error->message = message;
  }
  return false;
}

bool string_result(MLGExtValue* result, std::string value) {
  storage = std::move(value);
  result->tag = MLG_EXT_STRING;
  result->as.string = {storage.data(), static_cast<std::uint32_t>(storage.size())};
  return true;
}

bool int_result(MLGExtValue* result, std::int64_t value) {
  result->tag = MLG_EXT_I64;
  result->as.i64 = value;
  return true;
}

const JsonPtr& lookup(const MLGExtValue* args, std::uint32_t argc, MLGExtError* error) {
  static const JsonPtr kNull;
  if (argc == 0 || args[0].tag != MLG_EXT_I64) {
    fail(error, "JSON node handle expected");
    return kNull;
  }
  const auto found = nodes.find(args[0].as.i64);
  if (found == nodes.end()) {
    fail(error, "Invalid or released JSON node handle");
    return kNull;
  }
  return found->second.value;
}

std::int64_t save(const JsonPtr& root, const JsonPtr& value) {
  if (!value) {
    return 0;
  }
  const std::int64_t id = next_id++;
  nodes.emplace(id, Node{root, value});
  return id;
}

bool parse(const MLGExtValue* args, std::uint32_t argc, MLGExtValue* result, MLGExtError* error) {
  if (argc != 2 || args[0].tag != MLG_EXT_STRING || args[1].tag != MLG_EXT_STRING) {
    return fail(error, "parse expects JSON text and source name");
  }
  parse_error.clear();
  Parser parser(
      args[0].as.string.data,
      args[0].as.string.length,
      std::string(args[1].as.string.data, args[1].as.string.length));
  JsonPtr root = parser.parse();
  if (!root) {
    parse_error = parser.error();
    return int_result(result, 0);
  }
  return int_result(result, save(root, root));
}

bool error_text(const MLGExtValue*, std::uint32_t, MLGExtValue* result, MLGExtError*) {
  return string_result(result, parse_error);
}

bool kind(const MLGExtValue* args, std::uint32_t argc, MLGExtValue* result, MLGExtError* error) {
  const JsonPtr& node = lookup(args, argc, error);
  if (!node) {
    return false;
  }
  switch (node->type) {
    case JsonValue::Type::Object: return string_result(result, "object");
    case JsonValue::Type::Array: return string_result(result, "array");
    case JsonValue::Type::String: return string_result(result, "string");
    case JsonValue::Type::Int: return string_result(result, "integer");
    case JsonValue::Type::Double: return string_result(result, "float");
    case JsonValue::Type::Bool: return string_result(result, "bool");
    case JsonValue::Type::Null: return string_result(result, "null");
  }
  return fail(error, "Unknown JSON node type");
}

const JsonPtr* field(const JsonValue* object, const char* key_data, std::uint32_t key_length) {
  if (object == nullptr || object->type != JsonValue::Type::Object) {
    return nullptr;
  }
  for (const auto& item : object->fields) {
    if (item.first.size() == key_length && item.first.compare(0, key_length, key_data, key_length) == 0) {
      return &item.second;
    }
  }
  return nullptr;
}

bool get(const MLGExtValue* args, std::uint32_t argc, MLGExtValue* result, MLGExtError* error) {
  const JsonPtr& node = lookup(args, argc, error);
  if (!node) {
    return false;
  }
  if (argc != 2 || args[1].tag != MLG_EXT_STRING) {
    return fail(error, "get expects a JSON object and key");
  }
  const JsonPtr* found = field(node.get(), args[1].as.string.data, args[1].as.string.length);
  if (found == nullptr) {
    return int_result(result, 0);
  }
  return int_result(result, save(nodes[args[0].as.i64].root, *found));
}

bool at(const MLGExtValue* args, std::uint32_t argc, MLGExtValue* result, MLGExtError* error) {
  const JsonPtr& node = lookup(args, argc, error);
  if (!node) {
    return false;
  }
  if (argc != 2 || args[1].tag != MLG_EXT_I64 || node->type != JsonValue::Type::Array) {
    return fail(error, "at expects a JSON array and index");
  }
  const std::int64_t index = args[1].as.i64;
  if (index < 0 || static_cast<std::uint64_t>(index) >= node->items.size()) {
    return int_result(result, 0);
  }
  return int_result(result, save(nodes[args[0].as.i64].root, node->items[static_cast<std::size_t>(index)]));
}

bool size(const MLGExtValue* args, std::uint32_t argc, MLGExtValue* result, MLGExtError* error) {
  const JsonPtr& node = lookup(args, argc, error);
  if (!node) {
    return false;
  }
  if (node->type == JsonValue::Type::Array) {
    return int_result(result, static_cast<std::int64_t>(node->items.size()));
  }
  if (node->type == JsonValue::Type::Object) {
    return int_result(result, static_cast<std::int64_t>(node->fields.size()));
  }
  return fail(error, "size expects a JSON array or object");
}

bool key(const MLGExtValue* args, std::uint32_t argc, MLGExtValue* result, MLGExtError* error) {
  const JsonPtr& node = lookup(args, argc, error);
  if (!node) {
    return false;
  }
  if (argc != 2 || args[1].tag != MLG_EXT_I64 || node->type != JsonValue::Type::Object
      || args[1].as.i64 < 0
      || static_cast<std::uint64_t>(args[1].as.i64) >= node->fields.size()) {
    return fail(error, "Invalid JSON object key index");
  }
  return string_result(result, node->fields[static_cast<std::size_t>(args[1].as.i64)].first);
}

bool text(const MLGExtValue* args, std::uint32_t argc, MLGExtValue* result, MLGExtError* error) {
  const JsonPtr& node = lookup(args, argc, error);
  if (!node) {
    return false;
  }
  if (node->type != JsonValue::Type::String) {
    return fail(error, "JSON string expected");
  }
  return string_result(result, node->text);
}

bool integer(const MLGExtValue* args, std::uint32_t argc, MLGExtValue* result, MLGExtError* error) {
  const JsonPtr& node = lookup(args, argc, error);
  if (!node) {
    return false;
  }
  if (node->type == JsonValue::Type::Int) {
    return int_result(result, node->integer);
  }
  if (node->type == JsonValue::Type::Double && node->number == std::floor(node->number)
      && std::abs(node->number) <= 9.0e15) {
    return int_result(result, static_cast<std::int64_t>(node->number));
  }
  return fail(error, "JSON integer expected");
}

bool boolean(const MLGExtValue* args, std::uint32_t argc, MLGExtValue* result, MLGExtError* error) {
  const JsonPtr& node = lookup(args, argc, error);
  if (!node) {
    return false;
  }
  if (node->type != JsonValue::Type::Bool) {
    return fail(error, "JSON bool expected");
  }
  result->tag = MLG_EXT_BOOL;
  result->as.boolean = node->boolean ? 1 : 0;
  return true;
}

bool floating(const MLGExtValue* args, std::uint32_t argc, MLGExtValue* result, MLGExtError* error) {
  const JsonPtr& node = lookup(args, argc, error);
  if (!node) {
    return false;
  }
  if (node->type == JsonValue::Type::Double) {
    result->tag = MLG_EXT_F64;
    result->as.f64 = node->number;
    return true;
  }
  if (node->type == JsonValue::Type::Int) {
    result->tag = MLG_EXT_F64;
    result->as.f64 = static_cast<double>(node->integer);
    return true;
  }
  return fail(error, "JSON number expected");
}

bool is_null(const MLGExtValue* args, std::uint32_t argc, MLGExtValue* result, MLGExtError* error) {
  const JsonPtr& node = lookup(args, argc, error);
  if (!node) {
    return false;
  }
  result->tag = MLG_EXT_BOOL;
  result->as.boolean = node->type == JsonValue::Type::Null ? 1 : 0;
  return true;
}

bool release(const MLGExtValue* args, std::uint32_t argc, MLGExtValue* result, MLGExtError* error) {
  if (argc != 1 || args[0].tag != MLG_EXT_I64) {
    return fail(error, "release expects a JSON document handle");
  }
  const auto found = nodes.find(args[0].as.i64);
  if (found == nodes.end()) {
    return fail(error, "Invalid or released JSON document handle");
  }
  const JsonPtr root = found->second.root;
  for (auto it = nodes.begin(); it != nodes.end();) {
    if (it->second.root == root) {
      it = nodes.erase(it);
    } else {
      ++it;
    }
  }
  result->tag = MLG_EXT_UNIT;
  return true;
}

constexpr MLGExtValueTag i[] = {MLG_EXT_I64};
constexpr MLGExtValueTag ii[] = {MLG_EXT_I64, MLG_EXT_I64};
constexpr MLGExtValueTag is[] = {MLG_EXT_I64, MLG_EXT_STRING};
constexpr MLGExtValueTag ss[] = {MLG_EXT_STRING, MLG_EXT_STRING};

// Background read+parse jobs. The worker only builds the JsonPtr tree; all
// handle registration happens on the VM thread through parse_file_result, so
// the thread_local node map stays single-threaded.
struct BgJobState {
  std::atomic<int> status{0};  // 0 running, 1 done, 2 failed
  JsonPtr root;
  std::string error;
};

std::mutex g_bg_mutex;
std::unordered_map<std::int64_t, std::shared_ptr<BgJobState>> g_bg_jobs;
std::int64_t g_bg_next_id = 1;

bool parse_file_bg(const MLGExtValue* args, std::uint32_t argc, MLGExtValue* result, MLGExtError* error) {
  if (argc != 2 || args[0].tag != MLG_EXT_STRING || args[1].tag != MLG_EXT_STRING) {
    return fail(error, "parse_file_bg expects a path and a source name");
  }
  const std::string path(args[0].as.string.data, args[0].as.string.length);
  const std::string source(args[1].as.string.data, args[1].as.string.length);
  const auto state = std::make_shared<BgJobState>();
  std::int64_t id = 0;
  {
    const std::lock_guard<std::mutex> guard(g_bg_mutex);
    id = g_bg_next_id++;
    g_bg_jobs.emplace(id, state);
  }
  std::thread([state, path, source]() {
      std::ifstream file(path, std::ios::binary);
      if (!file) {
        state->error = "cannot open " + path;
        state->status = 2;
        return;
      }
      std::string text((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
      Parser parser(text.data(), text.size(), source);
      JsonPtr root = parser.parse();
      if (!root) {
        state->error = parser.error();
        state->status = 2;
        return;
      }
      state->root = std::move(root);
      state->status = 1;
  }).detach();
  return int_result(result, id);
}

bool parse_file_poll(const MLGExtValue* args, std::uint32_t argc, MLGExtValue* result, MLGExtError* error) {
  if (argc != 1 || args[0].tag != MLG_EXT_I64) {
    return fail(error, "parse_file_poll expects a job id");
  }
  std::shared_ptr<BgJobState> state;
  {
    const std::lock_guard<std::mutex> guard(g_bg_mutex);
    const auto found = g_bg_jobs.find(args[0].as.i64);
    if (found == g_bg_jobs.end()) {
      return fail(error, "invalid or finished background parse job");
    }
    state = found->second;
  }
  return int_result(result, state->status.load());
}

bool parse_file_error(const MLGExtValue* args, std::uint32_t argc, MLGExtValue* result, MLGExtError* error) {
  if (argc != 1 || args[0].tag != MLG_EXT_I64) {
    return fail(error, "parse_file_error expects a job id");
  }
  std::shared_ptr<BgJobState> state;
  {
    const std::lock_guard<std::mutex> guard(g_bg_mutex);
    const auto found = g_bg_jobs.find(args[0].as.i64);
    if (found == g_bg_jobs.end()) {
      return fail(error, "invalid or finished background parse job");
    }
    state = found->second;
  }
  return string_result(result, state->error);
}

bool parse_file_result(const MLGExtValue* args, std::uint32_t argc, MLGExtValue* result, MLGExtError* error) {
  if (argc != 1 || args[0].tag != MLG_EXT_I64) {
    return fail(error, "parse_file_result expects a job id");
  }
  std::shared_ptr<BgJobState> state;
  {
    const std::lock_guard<std::mutex> guard(g_bg_mutex);
    const auto found = g_bg_jobs.find(args[0].as.i64);
    if (found == g_bg_jobs.end()) {
      return fail(error, "invalid or finished background parse job");
    }
    state = found->second;
    g_bg_jobs.erase(found);
  }
  if (state->status.load() != 1 || !state->root) {
    return fail(error, "background parse has no result");
  }
  parse_error = state->error;
  return int_result(result, save(state->root, state->root));
}

MLGExtFunctionDecl functions[] = {
    {"parse", 2, MLG_EXT_I64, ss, parse, "parse(text, source); zero on syntax error"},
    {"parse_file_bg", 2, MLG_EXT_I64, ss, parse_file_bg, "read and parse a JSON file on a worker thread; returns a job id"},
    {"parse_file_poll", 1, MLG_EXT_I64, i, parse_file_poll, "0 running, 1 done, 2 failed"},
    {"parse_file_result", 1, MLG_EXT_I64, i, parse_file_result, "register the finished document and return its handle; erases the job"},
    {"parse_file_error", 1, MLG_EXT_STRING, i, parse_file_error, "failure message of a background parse job"},
    {"error", 0, MLG_EXT_STRING, nullptr, error_text, "last parse error"},
    {"kind", 1, MLG_EXT_STRING, i, kind, "kind(node)"},
    {"get", 2, MLG_EXT_I64, is, get, "get(object, key); zero if absent"},
    {"at", 2, MLG_EXT_I64, ii, at, "at(array, index); zero if absent"},
    {"size", 1, MLG_EXT_I64, i, size, "size(array or object)"},
    {"key", 2, MLG_EXT_STRING, ii, key, "key(object, index)"},
    {"text", 1, MLG_EXT_STRING, i, text, "text(string)"},
    {"integer", 1, MLG_EXT_I64, i, integer, "integer(node)"},
    {"boolean", 1, MLG_EXT_BOOL, i, boolean, "boolean(node)"},
    {"floating", 1, MLG_EXT_F64, i, floating, "floating(number)"},
    {"is_null", 1, MLG_EXT_BOOL, i, is_null, "is_null(node)"},
    {"release", 1, MLG_EXT_UNIT, i, release, "release document and all its node handles"},
};
MLGExtModule module = {
    MLG_EXT_ABI_VERSION,
    "std.json",
    functions,
    sizeof(functions) / sizeof(functions[0]),
};

}  // namespace

extern "C" const MLGExtModule* mulang_ext_init_v1(void) {
  return &module;
}
