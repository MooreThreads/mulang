#pragma once

#include <cstdint>
#include <string>
#include <variant>
#include <vector>

#include "mulang_vm/format.hpp"
#include "mulang_vm/type_metadata.hpp"

namespace mulang_vm {

// Device artifacts are produced by the accelerator compiler and consumed by
// the VM.  The VM never interprets the generated MUSA source; it only keeps
// the loadable artifact and the ABI metadata needed to marshal a DeviceCall.
enum class DeviceArgKind : std::uint8_t {
  Tensor = 1,
  Int64 = 2,
};

enum class DeviceArgDirection : std::uint8_t {
  Input = 1,
  Output = 2,
  InOut = 3,
};

struct DeviceArgument {
  DeviceArgKind kind = DeviceArgKind::Tensor;
  DeviceArgDirection direction = DeviceArgDirection::Input;
};

struct DeviceKernel {
  std::string name;
  std::string target;
  std::string symbol;
  std::uint32_t block_size = 0;
  std::vector<DeviceArgument> arguments;
  // A loadable MUSA shared artifact.  The accelerator compiler owns the
  // source-to-artifact step; the VM only loads these bytes at execution time.
  std::vector<std::uint8_t> artifact;
};

using ConstPayload =
    std::variant<std::monostate, bool, std::int32_t, std::int64_t, float, double, std::uint32_t, std::vector<std::uint8_t>>;

struct ConstValue {
  ConstTag tag;
  std::uint8_t flags;
  ConstPayload payload;
};

struct CodeObject {
  std::uint32_t code_id;
  std::uint32_t name_sid;
  std::uint32_t qualname_sid;
  std::uint32_t flags;
  std::uint16_t register_count;
  std::uint16_t param_count;
  std::uint16_t capture_count;
  std::uint16_t local_count;
  std::uint16_t max_call_args;
  std::vector<std::uint32_t> const_refs;
  std::vector<std::uint8_t> instructions;
};

struct RecordType {
  std::uint32_t type_id;
  std::uint32_t name_sid;
  KlassKind klass_kind;
  std::vector<std::uint32_t> field_name_sids;
  std::vector<MethodDefinitionRaw> method_table;
};

struct GlobalDefinition {
  std::uint32_t name_sid;
  std::uint16_t flags;
  GlobalInitKind init_kind;
  std::uint32_t init_ref;
};

struct ExternalFunctionRef {
  std::uint32_t module_name_sid;
  std::uint32_t symbol_name_sid;
  ExternalValueTag return_tag;
  std::vector<ExternalValueTag> param_tags;
};

struct EntryPoint {
  std::uint32_t entry_code_id;
  std::uint32_t module_name_sid;
};

struct BytecodeImage {
  FileHeader header{};
  std::vector<SectionEntry> sections;
  std::vector<std::string> strings;
  std::vector<ConstValue> consts;
  std::vector<RecordType> record_types;
  std::vector<CodeObject> codes;
  std::vector<GlobalDefinition> globals;
  std::vector<ExternalFunctionRef> external_functions;
  std::vector<DeviceKernel> device_kernels;
  EntryPoint entry{};
  std::string compiler_metadata;
  std::string core_templates;
  TypeMetadata type_metadata;
};

}  // namespace mulang_vm
