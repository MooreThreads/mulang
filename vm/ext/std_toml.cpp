#include "mulang_vm/external_abi.h"
#include "toml.hpp"

#include <memory>
#include <iterator>
#include <sstream>
#include <string>
#include <unordered_map>

namespace {
struct Node {
  std::shared_ptr<toml::table> owner;
  const toml::node* value;
};
thread_local std::unordered_map<int64_t, Node> nodes;
thread_local int64_t next_id = 1;
thread_local std::string storage;
thread_local std::string parse_error;

bool fail(MLGExtError* error, const char* message) {
  if (error) { error->message = message; }
  return false;
}
bool string_result(MLGExtValue* result, std::string value) {
  storage = std::move(value); result->tag = MLG_EXT_STRING;
  result->as.string = {storage.data(), static_cast<uint32_t>(storage.size())}; return true;
}
bool int_result(MLGExtValue* result, int64_t value) {
  result->tag = MLG_EXT_I64; result->as.i64 = value; return true;
}
const Node* lookup(const MLGExtValue* args, uint32_t argc, MLGExtError* error) {
  if (argc == 0 || args[0].tag != MLG_EXT_I64) { fail(error, "TOML node handle expected"); return nullptr; }
  const auto found = nodes.find(args[0].as.i64);
  if (found == nodes.end()) { fail(error, "Invalid or released TOML node handle"); return nullptr; }
  return &found->second;
}
int64_t save(std::shared_ptr<toml::table> owner, const toml::node* value) {
  if (!value) { return 0; }
  const int64_t id = next_id++; nodes.emplace(id, Node{std::move(owner), value}); return id;
}
bool parse(const MLGExtValue* args, uint32_t argc, MLGExtValue* result, MLGExtError* error) {
  if (argc != 2 || args[0].tag != MLG_EXT_STRING || args[1].tag != MLG_EXT_STRING) {
    return fail(error, "parse expects TOML text and source name");
  }
  parse_error.clear();
  try {
    auto owner = std::make_shared<toml::table>(toml::parse(
        std::string_view(args[0].as.string.data, args[0].as.string.length),
        std::string_view(args[1].as.string.data, args[1].as.string.length)));
    return int_result(result, save(owner, owner.get()));
  } catch (const toml::parse_error& ex) {
    std::ostringstream message; message << ex; parse_error = message.str(); return int_result(result, 0);
  }
}
bool error_text(const MLGExtValue*, uint32_t, MLGExtValue* result, MLGExtError*) {
  return string_result(result, parse_error);
}
bool kind(const MLGExtValue* args, uint32_t argc, MLGExtValue* result, MLGExtError* error) {
  const auto* node = lookup(args, argc, error); if (!node) { return false; }
  switch (node->value->type()) {
    case toml::node_type::table: return string_result(result, "table");
    case toml::node_type::array: return string_result(result, "array");
    case toml::node_type::string: return string_result(result, "string");
    case toml::node_type::integer: return string_result(result, "integer");
    case toml::node_type::floating_point: return string_result(result, "float");
    case toml::node_type::boolean: return string_result(result, "bool");
    case toml::node_type::date: return string_result(result, "date");
    case toml::node_type::time: return string_result(result, "time");
    case toml::node_type::date_time: return string_result(result, "datetime");
    default: return fail(error, "Unknown TOML node type");
  }
}
bool get(const MLGExtValue* args, uint32_t argc, MLGExtValue* result, MLGExtError* error) {
  const auto* node = lookup(args, argc, error); if (!node) { return false; }
  if (argc != 2 || args[1].tag != MLG_EXT_STRING || !node->value->is_table()) {
    return fail(error, "get expects a TOML table and key");
  }
  const auto owner = node->owner;
  const auto* value = node->value->as_table()->get(std::string_view(args[1].as.string.data, args[1].as.string.length));
  return int_result(result, save(owner, value));
}
bool at(const MLGExtValue* args, uint32_t argc, MLGExtValue* result, MLGExtError* error) {
  const auto* node = lookup(args, argc, error); if (!node) { return false; }
  if (argc != 2 || args[1].tag != MLG_EXT_I64 || !node->value->is_array()) {
    return fail(error, "at expects a TOML array and index");
  }
  const auto* array = node->value->as_array(); const int64_t index = args[1].as.i64;
  if (index < 0 || static_cast<uint64_t>(index) >= array->size()) { return int_result(result, 0); }
  const auto owner = node->owner; const auto* value = array->get(static_cast<size_t>(index));
  return int_result(result, save(owner, value));
}
bool size(const MLGExtValue* args, uint32_t argc, MLGExtValue* result, MLGExtError* error) {
  const auto* node = lookup(args, argc, error); if (!node) { return false; }
  if (const auto* table = node->value->as_table()) { return int_result(result, table->size()); }
  if (const auto* array = node->value->as_array()) { return int_result(result, array->size()); }
  return fail(error, "size expects a TOML table or array");
}
bool key(const MLGExtValue* args, uint32_t argc, MLGExtValue* result, MLGExtError* error) {
  const auto* node = lookup(args, argc, error); if (!node) { return false; }
  const auto* table = node->value->as_table();
  if (argc != 2 || args[1].tag != MLG_EXT_I64 || !table || args[1].as.i64 < 0
      || static_cast<uint64_t>(args[1].as.i64) >= table->size()) { return fail(error, "Invalid TOML table key index"); }
  auto item = table->begin(); std::advance(item, args[1].as.i64);
  return string_result(result, std::string(item->first.str()));
}
bool text(const MLGExtValue* args, uint32_t argc, MLGExtValue* result, MLGExtError* error) {
  const auto* node = lookup(args, argc, error); if (!node) { return false; }
  const auto* value = node->value->as_string();
  return value ? string_result(result, value->get()) : fail(error, "TOML string expected");
}
bool integer(const MLGExtValue* args, uint32_t argc, MLGExtValue* result, MLGExtError* error) {
  const auto* node = lookup(args, argc, error); if (!node) { return false; }
  const auto* value = node->value->as_integer();
  return value ? int_result(result, value->get()) : fail(error, "TOML integer expected");
}
bool boolean(const MLGExtValue* args, uint32_t argc, MLGExtValue* result, MLGExtError* error) {
  const auto* node = lookup(args, argc, error); if (!node) { return false; }
  const auto* value = node->value->as_boolean(); if (!value) { return fail(error, "TOML boolean expected"); }
  result->tag = MLG_EXT_BOOL; result->as.boolean = value->get(); return true;
}
bool floating(const MLGExtValue* args, uint32_t argc, MLGExtValue* result, MLGExtError* error) {
  const auto* node = lookup(args, argc, error); if (!node) { return false; }
  const auto* value = node->value->as_floating_point(); if (!value) { return fail(error, "TOML float expected"); }
  result->tag = MLG_EXT_F64; result->as.f64 = value->get(); return true;
}
bool release(const MLGExtValue* args, uint32_t argc, MLGExtValue* result, MLGExtError* error) {
  const auto* node = lookup(args, argc, error); if (!node) { return false; }
  const auto owner = node->owner;
  for (auto it = nodes.begin(); it != nodes.end();) {
    if (it->second.owner == owner) { it = nodes.erase(it); } else { ++it; }
  }
  result->tag = MLG_EXT_UNIT; return true;
}
constexpr MLGExtValueTag i[] = {MLG_EXT_I64};
constexpr MLGExtValueTag ii[] = {MLG_EXT_I64, MLG_EXT_I64};
constexpr MLGExtValueTag is[] = {MLG_EXT_I64, MLG_EXT_STRING};
constexpr MLGExtValueTag ss[] = {MLG_EXT_STRING, MLG_EXT_STRING};
MLGExtFunctionDecl functions[] = {
  {"parse",2,MLG_EXT_I64,ss,parse,"parse(text, source); zero on syntax error"},
  {"error",0,MLG_EXT_STRING,nullptr,error_text,"last parse error"},
  {"kind",1,MLG_EXT_STRING,i,kind,"kind(node)"},
  {"get",2,MLG_EXT_I64,is,get,"get(table, key); zero if absent"},
  {"at",2,MLG_EXT_I64,ii,at,"at(array, index); zero if absent"},
  {"size",1,MLG_EXT_I64,i,size,"size(table or array)"},
  {"key",2,MLG_EXT_STRING,ii,key,"key(table, index)"},
  {"text",1,MLG_EXT_STRING,i,text,"text(string)"},
  {"integer",1,MLG_EXT_I64,i,integer,"integer(node)"},
  {"boolean",1,MLG_EXT_BOOL,i,boolean,"boolean(node)"},
  {"floating",1,MLG_EXT_F64,i,floating,"floating(node)"},
  {"release",1,MLG_EXT_UNIT,i,release,"release document and all its node handles"},
};
MLGExtModule module = {MLG_EXT_ABI_VERSION,"std.toml",functions,sizeof(functions)/sizeof(functions[0])};
}
extern "C" const MLGExtModule* mulang_ext_init_v1(void) { return &module; }
