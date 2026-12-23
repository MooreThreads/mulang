#pragma once

#include <cstdint>

namespace mulang_vm {

constexpr std::uint32_t k_file_magic = 0x43424c4dU;
constexpr std::uint32_t k_invalid_index = 0xffffffffU;

enum class SectionKind : std::uint16_t {
  StringPool = 1,
  ConstSection = 2,
  TypeSection = 3,
  CodeSection = 4,
  GlobalSection = 5,
  EntrySection = 6,
  DebugSection = 7,
  ResourceSection = 8,
  ExternSection = 9,
  CompilerSection = 10,  // Optional C++ precompiled-library metadata.
  StaticTypeSection = 11,
  SymbolSection = 12,
  CodeTypeSection = 13,
  DeviceSection = 14,
  CoreTemplateSection = 15,  // Optional versioned symbolic Core definitions.
};

enum class ConstTag : std::uint8_t {
  Nil = 1,
  Unit = 2,
  Bool = 3,
  Int32 = 4,
  Int64 = 5,
  Float32 = 6,
  Float64 = 7,
  String = 8,
  Symbol = 9,
  TypeRef = 10,
  Bytes = 11,
};

enum class GlobalInitKind : std::uint16_t {
  Uninitialized = 0,
  Const = 1,
  CodeObject = 2,
  ExternalFunction = 3,
};

enum class ExternalValueTag : std::uint8_t {
  Unit = 1,
  Bool = 2,
  Int64 = 3,
  Float64 = 4,
  String = 5,
  Tensor = 6,
  MutableTensor = 7,
};

enum class Opcode : std::uint8_t {
  LoadConst = 1,
  LoadGlobal = 2,
  StoreGlobal = 3,
  Mov = 4,
  AddI = 5,
  SubI = 6,
  MulI = 7,
  DivI = 8,
  Cmp = 9,
  Jmp = 11,
  JmpIfFalse = 12,
  Call = 13,
  Return = 14,
  Print = 15,
  LoadTrue = 16,
  LoadFalse = 17,
  LoadUnit = 18,
  AllocCell = 19,
  LoadCell = 20,
  StoreCell = 21,
  MakeClosure = 22,
  MakeRecord = 23,
  LoadField = 24,
  NewArray = 25,
  ArrayGet = 26,
  ArraySet = 27,
  MakeArray = 28,
  ModI = 29,
  AddF = 30,
  SubF = 31,
  MulF = 32,
  DivF = 33,
  AddD = 35,
  SubD = 36,
  MulD = 37,
  DivD = 38,
  AddS = 40,
  FormatString = 41,
  CvtInt = 42,
  CvtFloat = 43,
  CvtDouble = 44,
  MakeTuple = 45,
  AddAny = 46,
  StoreField = 47,
  MulAny = 48,
  LoadTypeId = 49,
  BindMethod = 50,
  BitAndI = 51,
  BitOrI = 52,
  BitXorI = 53,
  ShlI = 54,
  ShrI = 55,
  BitNotI = 56,
  Spawn = 57,
  TaskJoin = 58,
  TaskCancel = 59,
  TaskCancelled = 60,
  TaskError = 61,
  // 62..95 are reserved for Tensor instructions (master: NewTensor = 62).
  NewTensor = 62,
  Autodiff = 63,
  // 64..95 are reserved for Tensor instructions.
  // 96..104 are channels; 105 is the provisional shared task initial.
  // Keep these values synchronized with new_compiler/codegen.ms.
  TaskSend = 96,
  TaskTrySend = 97,
  TaskReceive = 98,
  TaskTryReceive = 99,
  TaskEmit = 100,
  TaskTryEmit = 101,
  TaskRecv = 102,
  TaskTryRecv = 103,
  TaskCloseInput = 104,
  SpawnShared = 105,
  TaskJoinResult = 106,
  TaskTryJoin = 107,
  TaskFail = 108,
  TaskSendResult = 109,
  TaskTrySendResult = 110,
  TaskReceiveResult = 111,
  TaskTryReceiveResult = 112,
  TaskEmitResult = 113,
  TaskTryEmitResult = 114,
  TaskRecvResult = 115,
  TaskTryRecvResult = 116,
  SpawnWith = 117,
  SpawnResult = 118,
  SpawnWithResult = 119,
  SpawnSharedResult = 120,
  ResourceOwn = 121,
  ResourceShare = 122,
  ResourceMove = 123,
  ResourceGet = 124,
  ResourceClose = 125,
  TaskRelease = 126,
  // DeviceCall has a fixed header followed by register operands.
  DeviceCall = 127,
  TestType = 128,
  Fail = 129,
};

// TEST_TYPE selectors are part of the public bytecode contract.
enum class RuntimeTypeKind : std::uint8_t {
  Int = 1,
  Float = 2,
  Double = 3,
  Bool = 4,
  String = 5,
  Unit = 6,
  Record = 7,
  Tuple = 8,
};

enum class CmpKind : std::uint8_t {
  Lt = 1,
  Le = 2,
  Gt = 3,
  Ge = 4,
  Eq = 5,
  Ne = 6,
};

enum class DefaultValueKind : std::uint8_t {
  Int = 1,
  Bool = 2,
  String = 3,
  Unit = 4,
  EmptyArray = 5,
  Float = 6,
  Double = 7,
};

enum class KlassKind : std::uint16_t {
  Record = 1,
  VariantConstructor = 2,
};

struct FileHeader {
  std::uint32_t magic;
  std::uint16_t major_version;
  std::uint16_t minor_version;
  std::uint32_t format_flags;
  std::uint16_t section_count;
  std::uint16_t reserved0;
  std::uint32_t string_pool_off;
  std::uint32_t string_pool_size;
  std::uint32_t section_table_off;
  std::uint64_t file_size;
  std::uint64_t checksum;
};

struct SectionEntry {
  std::uint16_t kind;
  std::uint16_t flags;
  std::uint32_t offset;
  std::uint32_t size;
  std::uint32_t count;
  std::uint32_t align;
};

struct StringPoolHeader {
  std::uint32_t string_count;
  std::uint32_t bytes_size;
};

struct StringEntry {
  std::uint32_t offset;
  std::uint32_t length;
};

struct ConstValueHeader {
  std::uint8_t tag;
  std::uint8_t flags;
  std::uint16_t reserved0;
  std::uint32_t payload_len;
};

struct CodeSectionHeader {
  std::uint32_t code_count;
};

struct TypeSectionHeader {
  std::uint32_t type_count;
};

struct RecordTypeHeader {
  std::uint32_t type_id;
  std::uint32_t name_sid;
  std::uint16_t field_count;
  std::uint16_t method_count;
  std::uint32_t field_names_off;
  std::uint32_t method_list_off;
  std::uint16_t klass_kind;
  std::uint16_t reserved0;
};

struct MethodDefinitionRaw {
  std::uint32_t name_sid;
  std::uint32_t overload_key;
  std::uint32_t code_id;
};

struct CodeObjectHeader {
  std::uint32_t code_id;
  std::uint32_t name_sid;
  std::uint32_t qualname_sid;
  std::uint32_t flags;
  std::uint16_t register_count;
  std::uint16_t param_count;
  std::uint16_t capture_count;
  std::uint16_t local_count;
  std::uint16_t max_call_args;
  std::uint16_t reserved0;
  std::uint32_t const_ref_count;
  std::uint32_t inst_bytes;
  std::uint32_t const_ref_off;
  std::uint32_t capture_desc_off;
  std::uint32_t gc_map_off;
  std::uint32_t debug_map_off;
  std::uint32_t inst_off;
};

struct GlobalSectionHeader {
  std::uint32_t global_count;
};

struct GlobalDefinitionRaw {
  std::uint32_t name_sid;
  std::uint16_t flags;
  std::uint16_t init_kind;
  std::uint32_t init_ref;
};

struct EntrySectionRaw {
  std::uint32_t entry_code_id;
  std::uint32_t module_name_sid;
};

struct ExternSectionHeader {
  std::uint32_t extern_count;
};

struct ExternalFunctionRaw {
  std::uint32_t module_name_sid;
  std::uint32_t symbol_name_sid;
  std::uint8_t return_tag;
  std::uint8_t param_count;
  std::uint16_t reserved0;
  std::uint32_t param_tags_off;
};

struct LoadConstInst {
  std::uint16_t dst;
  std::uint16_t const_index;
};

struct LoadGlobalInst {
  std::uint16_t dst;
  std::uint16_t global_index;
};

struct StoreGlobalInst {
  std::uint16_t global_index;
  std::uint16_t src;
};

struct MovInst {
  std::uint16_t dst;
  std::uint16_t src;
};

struct AbcInst {
  std::uint16_t dst;
  std::uint16_t lhs;
  std::uint16_t rhs;
};

struct JumpInst {
  std::int32_t offset;
};

struct JumpIfFalseInst {
  std::uint16_t cond;
  std::int32_t offset;
};

struct CallInstHeader {
  std::uint16_t dst;
  std::uint16_t callee;
  std::uint16_t arg_count;
};

struct MakeClosureInstHeader {
  std::uint16_t dst;
  std::uint32_t code_id;
  std::uint16_t capture_count;
};

struct MakeRecordInstHeader {
  std::uint16_t dst;
  std::uint32_t type_id;
  std::uint16_t field_count;
};

struct LoadFieldInst {
  std::uint16_t dst;
  std::uint16_t record;
  std::uint16_t field_index;
};

struct BindMethodInstHeader {
  std::uint16_t dst;
  std::uint16_t recv;
  std::uint32_t method_name_sid;
  std::uint32_t overload_key;
};

struct NewArrayInst {
  std::uint16_t dst;
  std::uint16_t size;
  std::uint8_t default_kind;
  std::uint8_t reserved0;
};

struct ArrayGetInst {
  std::uint16_t dst;
  std::uint16_t array;
  std::uint16_t index;
};

struct ArraySetInst {
  std::uint16_t array;
  std::uint16_t index;
  std::uint16_t src;
};

struct MakeArrayInstHeader {
  std::uint16_t dst;
  std::uint16_t item_count;
};

struct ReturnInst {
  std::uint16_t src;
};

struct SpawnInst {
  std::uint16_t dst;
  std::uint16_t entry;
  std::uint16_t initial;
};

struct TaskBinaryInst {
  std::uint16_t dst;
  std::uint16_t task;
};

struct SpawnOptionsInst {
  std::uint16_t dst;
  std::uint16_t entry;
  std::uint16_t initial;
  std::uint16_t options;
};

struct TaskSendInst {
  std::uint16_t dst;
  std::uint16_t task;
  std::uint16_t value;
};

struct PrintInst {
  std::uint16_t src;
};

struct DeviceCallInstHeader {
  std::uint16_t dst;
  std::uint16_t kernel;
  std::uint16_t arg_count;
};

struct DeviceSectionHeader {
  std::uint32_t device_count;
};

struct DeviceKernelHeader {
  std::uint32_t name_bytes;
  std::uint32_t target_bytes;
  std::uint32_t symbol_bytes;
  std::uint32_t block_size;
  std::uint32_t argument_count;
  std::uint32_t artifact_bytes;
};

struct DeviceArgumentRaw {
  std::uint8_t kind;
  std::uint8_t direction;
  std::uint16_t reserved;
};

}  // namespace mulang_vm
