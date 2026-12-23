#include "mulang_vm/loader.hpp"

#include <cstring>
#include <fstream>

namespace mulang_vm {

namespace {

template <typename T>
T read_pod_at(const std::vector<std::uint8_t>& bytes, std::size_t offset) {
  if (offset + sizeof(T) > bytes.size()) {
    throw LoadError("Unexpected end of file");
  }
  T value{};
  std::memcpy(&value, bytes.data() + offset, sizeof(T));
  return value;
}

void check_range(const std::vector<std::uint8_t>& bytes, std::size_t offset, std::size_t size) {
  if (offset + size > bytes.size()) {
    throw LoadError("Section exceeds file size");
  }
}

std::uint16_t read_u16_at(const std::vector<std::uint8_t>& bytes, std::size_t offset) {
  check_range(bytes, offset, 2);
  return static_cast<std::uint16_t>(bytes[offset])
      | (static_cast<std::uint16_t>(bytes[offset + 1]) << 8);
}

std::uint32_t read_u32_at(const std::vector<std::uint8_t>& bytes, std::size_t offset) {
  check_range(bytes, offset, 4);
  return static_cast<std::uint32_t>(bytes[offset])
      | (static_cast<std::uint32_t>(bytes[offset + 1]) << 8)
      | (static_cast<std::uint32_t>(bytes[offset + 2]) << 16)
      | (static_cast<std::uint32_t>(bytes[offset + 3]) << 24);
}

std::uint64_t read_u64_at(const std::vector<std::uint8_t>& bytes, std::size_t offset) {
  check_range(bytes, offset, 8);
  return static_cast<std::uint64_t>(bytes[offset])
      | (static_cast<std::uint64_t>(bytes[offset + 1]) << 8)
      | (static_cast<std::uint64_t>(bytes[offset + 2]) << 16)
      | (static_cast<std::uint64_t>(bytes[offset + 3]) << 24)
      | (static_cast<std::uint64_t>(bytes[offset + 4]) << 32)
      | (static_cast<std::uint64_t>(bytes[offset + 5]) << 40)
      | (static_cast<std::uint64_t>(bytes[offset + 6]) << 48)
      | (static_cast<std::uint64_t>(bytes[offset + 7]) << 56);
}

std::vector<std::uint8_t> read_all_bytes(const std::string& path) {
  std::ifstream input(path, std::ios::binary);
  if (!input) {
    throw LoadError("Failed to open bytecode file: " + path);
  }
  input.seekg(0, std::ios::end);
  const std::streamoff size = input.tellg();
  input.seekg(0, std::ios::beg);
  if (size < 0) {
    throw LoadError("Failed to stat bytecode file: " + path);
  }
  std::vector<std::uint8_t> bytes(static_cast<std::size_t>(size));
  if (!bytes.empty()) {
    input.read(reinterpret_cast<char*>(bytes.data()), size);
  }
  if (!input && !bytes.empty()) {
    throw LoadError("Failed to read bytecode file: " + path);
  }
  return bytes;
}

}  // namespace

BytecodeImage Loader::load_file(const std::string& path) const {
  return load_bytes(read_all_bytes(path));
}

BytecodeImage Loader::load_bytes(const std::vector<std::uint8_t>& bytes) const {
  BytecodeImage image;
  image.header = read_header(bytes);
  validate_header(image.header, bytes.size());
  image.sections = read_section_table(bytes, image.header);
  for (const auto& section : image.sections) {
    if (section.kind == static_cast<std::uint16_t>(SectionKind::CoreTemplateSection)) {
      if (!image.core_templates.empty()) throw LoadError("Duplicate Core template section");
      if (section.size == 0 || section.count != 1) throw LoadError("Invalid Core template section");
      check_range(bytes, section.offset, section.size);
      image.core_templates.assign(reinterpret_cast<const char*>(bytes.data() + section.offset), section.size);
    }
    if (section.kind == static_cast<std::uint16_t>(SectionKind::CompilerSection)) {
      if (!image.compiler_metadata.empty()) throw LoadError("Duplicate compiler metadata section");
      check_range(bytes, section.offset, section.size);
      image.compiler_metadata.assign(reinterpret_cast<const char*>(bytes.data() + section.offset), section.size);
    }
  }
  image.strings = read_string_pool(bytes, image.header);

  const SectionEntry const_section = require_section(image, SectionKind::ConstSection);
  const SectionEntry code_section = require_section(image, SectionKind::CodeSection);
  const SectionEntry global_section = require_section(image, SectionKind::GlobalSection);
  const SectionEntry entry_section = require_section(image, SectionKind::EntrySection);

  image.consts = read_consts(bytes, const_section);
  for (const SectionEntry& section : image.sections) {
    if (section.kind == static_cast<std::uint16_t>(SectionKind::TypeSection)) {
      image.record_types = read_types(bytes, section);
      break;
    }
  }
  image.codes = read_codes(bytes, code_section);
  image.globals = read_globals(bytes, global_section);
  for (const SectionEntry& section : image.sections) {
    if (section.kind == static_cast<std::uint16_t>(SectionKind::ExternSection)) {
      image.external_functions = read_external_functions(bytes, section);
      break;
    }
  }
  for (const SectionEntry& section : image.sections) {
    if (section.kind == static_cast<std::uint16_t>(SectionKind::DeviceSection)) {
      image.device_kernels = read_device_kernels(bytes, section);
      break;
    }
  }
  image.entry = read_entry_point(bytes, entry_section);
  load_type_metadata(image, bytes);
  return image;
}

SectionEntry Loader::require_section(const BytecodeImage& image, SectionKind kind) {
  for (const SectionEntry& entry : image.sections) {
    if (entry.kind == static_cast<std::uint16_t>(kind)) {
      return entry;
    }
  }
  throw LoadError("Required section missing");
}

void Loader::validate_header(const FileHeader& header, std::size_t actual_size) {
  if (header.magic != k_file_magic) {
    throw LoadError("Invalid bytecode magic");
  }
  if (header.major_version != 1 || header.minor_version > 8) {
    throw LoadError("Unsupported bytecode version");
  }
  if (header.file_size != actual_size) {
    throw LoadError("Bytecode file size mismatch");
  }
  if (header.section_table_off + static_cast<std::size_t>(header.section_count) * sizeof(SectionEntry) > actual_size) {
    throw LoadError("Invalid section table range");
  }
  if (header.string_pool_off + header.string_pool_size > actual_size) {
    throw LoadError("Invalid string pool range");
  }
}

FileHeader Loader::read_header(const std::vector<std::uint8_t>& bytes) {
  FileHeader header{};
  header.magic = read_u32_at(bytes, 0);
  header.major_version = read_u16_at(bytes, 4);
  header.minor_version = read_u16_at(bytes, 6);
  header.format_flags = read_u32_at(bytes, 8);
  header.section_count = read_u16_at(bytes, 12);
  header.reserved0 = read_u16_at(bytes, 14);
  header.string_pool_off = read_u32_at(bytes, 16);
  header.string_pool_size = read_u32_at(bytes, 20);
  header.section_table_off = read_u32_at(bytes, 24);
  header.file_size = read_u64_at(bytes, 28);
  header.checksum = read_u64_at(bytes, 36);
  return header;
}

std::vector<SectionEntry> Loader::read_section_table(
    const std::vector<std::uint8_t>& bytes,
    const FileHeader& header) {
  std::vector<SectionEntry> sections;
  sections.reserve(header.section_count);
  std::size_t offset = header.section_table_off;
  for (std::uint16_t i = 0; i < header.section_count; ++i) {
    sections.push_back(read_pod_at<SectionEntry>(bytes, offset));
    offset += sizeof(SectionEntry);
  }
  return sections;
}

std::vector<std::string> Loader::read_string_pool(
    const std::vector<std::uint8_t>& bytes,
    const FileHeader& header) {
  check_range(bytes, header.string_pool_off, header.string_pool_size);
  const StringPoolHeader pool_header = read_pod_at<StringPoolHeader>(bytes, header.string_pool_off);
  const std::size_t entries_off = header.string_pool_off + sizeof(StringPoolHeader);
  const std::size_t entries_size = static_cast<std::size_t>(pool_header.string_count) * sizeof(StringEntry);
  check_range(bytes, entries_off, entries_size);
  const std::size_t bytes_off = entries_off + entries_size;
  check_range(bytes, bytes_off, pool_header.bytes_size);

  std::vector<std::string> strings;
  strings.reserve(pool_header.string_count);
  for (std::uint32_t i = 0; i < pool_header.string_count; ++i) {
    const StringEntry entry = read_pod_at<StringEntry>(bytes, entries_off + static_cast<std::size_t>(i) * sizeof(StringEntry));
    if (entry.offset + entry.length > pool_header.bytes_size) {
      throw LoadError("Invalid string entry range");
    }
    const char* data = reinterpret_cast<const char*>(bytes.data() + bytes_off + entry.offset);
    strings.emplace_back(data, data + entry.length);
  }
  return strings;
}

std::vector<ConstValue> Loader::read_consts(
    const std::vector<std::uint8_t>& bytes,
    const SectionEntry& section) {
  check_range(bytes, section.offset, section.size);
  std::size_t offset = section.offset;
  const std::uint32_t const_count = read_pod_at<std::uint32_t>(bytes, offset);
  offset += sizeof(std::uint32_t);

  std::vector<ConstValue> consts;
  consts.reserve(const_count);
  for (std::uint32_t i = 0; i < const_count; ++i) {
    const ConstValueHeader header = read_pod_at<ConstValueHeader>(bytes, offset);
    offset += sizeof(ConstValueHeader);
    check_range(bytes, offset, header.payload_len);

    ConstValue value{static_cast<ConstTag>(header.tag), header.flags, std::monostate{}};
    switch (value.tag) {
      case ConstTag::Unit:
        value.payload = std::monostate{};
        break;
      case ConstTag::Bool:
        if (header.payload_len != 1) {
          throw LoadError("Invalid bool const payload");
        }
        value.payload = bytes[offset] != 0;
        break;
      case ConstTag::Int32:
        if (header.payload_len != sizeof(std::int32_t)) {
          throw LoadError("Invalid int32 const payload");
        }
        value.payload = read_pod_at<std::int32_t>(bytes, offset);
        break;
      case ConstTag::Int64:
        if (header.payload_len != sizeof(std::int64_t)) {
          throw LoadError("Invalid int64 const payload");
        }
        value.payload = read_pod_at<std::int64_t>(bytes, offset);
        break;
      case ConstTag::String:
      case ConstTag::Symbol:
      case ConstTag::TypeRef:
        if (header.payload_len != sizeof(std::uint32_t)) {
          throw LoadError("Invalid index const payload");
        }
        value.payload = read_pod_at<std::uint32_t>(bytes, offset);
        break;
      case ConstTag::Float32:
        if (header.payload_len != sizeof(float)) {
          throw LoadError("Invalid float32 const payload");
        }
        value.payload = read_pod_at<float>(bytes, offset);
        break;
      case ConstTag::Float64:
        if (header.payload_len != sizeof(double)) {
          throw LoadError("Invalid float64 const payload");
        }
        value.payload = read_pod_at<double>(bytes, offset);
        break;
      case ConstTag::Bytes:
        value.payload = std::vector<std::uint8_t>(bytes.begin() + offset, bytes.begin() + offset + header.payload_len);
        break;
      case ConstTag::Nil:
        value.payload = std::monostate{};
        break;
    }
    offset += header.payload_len;
    consts.push_back(std::move(value));
  }
  return consts;
}

std::vector<RecordType> Loader::read_types(
    const std::vector<std::uint8_t>& bytes,
    const SectionEntry& section) {
  check_range(bytes, section.offset, section.size);
  std::size_t offset = section.offset;
  const TypeSectionHeader header = read_pod_at<TypeSectionHeader>(bytes, offset);
  offset += sizeof(TypeSectionHeader);

  std::vector<RecordType> record_types;
  record_types.reserve(header.type_count);
  for (std::uint32_t i = 0; i < header.type_count; ++i) {
    const RecordTypeHeader raw = read_pod_at<RecordTypeHeader>(bytes, offset);
    offset += sizeof(RecordTypeHeader);

    check_range(bytes, raw.field_names_off, static_cast<std::size_t>(raw.field_count) * sizeof(std::uint32_t));
    check_range(bytes, raw.method_list_off, static_cast<std::size_t>(raw.method_count) * sizeof(MethodDefinitionRaw));

    RecordType record_type{};
    record_type.type_id = raw.type_id;
    record_type.name_sid = raw.name_sid;
    record_type.klass_kind = static_cast<KlassKind>(raw.klass_kind);
    if (record_type.klass_kind != KlassKind::Record
        && record_type.klass_kind != KlassKind::VariantConstructor) {
      throw LoadError("Invalid klass kind in type section");
    }
    record_type.field_name_sids.reserve(raw.field_count);
    for (std::uint16_t j = 0; j < raw.field_count; ++j) {
      record_type.field_name_sids.push_back(read_pod_at<std::uint32_t>(
          bytes, raw.field_names_off + static_cast<std::size_t>(j) * sizeof(std::uint32_t)));
    }
    record_type.method_table.reserve(raw.method_count);
    for (std::uint16_t j = 0; j < raw.method_count; ++j) {
      const MethodDefinitionRaw method = read_pod_at<MethodDefinitionRaw>(
          bytes, raw.method_list_off + static_cast<std::size_t>(j) * sizeof(MethodDefinitionRaw));
      for (const MethodDefinitionRaw& existing : record_type.method_table) {
        if (existing.name_sid == method.name_sid && existing.overload_key == method.overload_key) {
          throw LoadError("Duplicate method definition in type section");
        }
      }
      record_type.method_table.push_back(method);
    }
    record_types.push_back(std::move(record_type));
  }
  return record_types;
}

std::vector<CodeObject> Loader::read_codes(
    const std::vector<std::uint8_t>& bytes,
    const SectionEntry& section) {
  check_range(bytes, section.offset, section.size);
  std::size_t offset = section.offset;
  const CodeSectionHeader header = read_pod_at<CodeSectionHeader>(bytes, offset);
  offset += sizeof(CodeSectionHeader);

  std::vector<CodeObject> codes;
  codes.reserve(header.code_count);
  for (std::uint32_t i = 0; i < header.code_count; ++i) {
    const CodeObjectHeader raw = read_pod_at<CodeObjectHeader>(bytes, offset);
    offset += sizeof(CodeObjectHeader);

    check_range(bytes, raw.const_ref_off, static_cast<std::size_t>(raw.const_ref_count) * sizeof(std::uint32_t));
    check_range(bytes, raw.inst_off, raw.inst_bytes);

    CodeObject code{};
    code.code_id = raw.code_id;
    code.name_sid = raw.name_sid;
    code.qualname_sid = raw.qualname_sid;
    code.flags = raw.flags;
    code.register_count = raw.register_count;
    code.param_count = raw.param_count;
    code.capture_count = raw.capture_count;
    code.local_count = raw.local_count;
    code.max_call_args = raw.max_call_args;

    code.const_refs.reserve(raw.const_ref_count);
    for (std::uint32_t j = 0; j < raw.const_ref_count; ++j) {
      code.const_refs.push_back(read_pod_at<std::uint32_t>(
          bytes, raw.const_ref_off + static_cast<std::size_t>(j) * sizeof(std::uint32_t)));
    }
    code.instructions.assign(bytes.begin() + raw.inst_off, bytes.begin() + raw.inst_off + raw.inst_bytes);
    codes.push_back(std::move(code));
  }
  return codes;
}

std::vector<GlobalDefinition> Loader::read_globals(
    const std::vector<std::uint8_t>& bytes,
    const SectionEntry& section) {
  check_range(bytes, section.offset, section.size);
  std::size_t offset = section.offset;
  const GlobalSectionHeader header = read_pod_at<GlobalSectionHeader>(bytes, offset);
  offset += sizeof(GlobalSectionHeader);

  std::vector<GlobalDefinition> globals;
  globals.reserve(header.global_count);
  for (std::uint32_t i = 0; i < header.global_count; ++i) {
    const GlobalDefinitionRaw raw = read_pod_at<GlobalDefinitionRaw>(bytes, offset);
    offset += sizeof(GlobalDefinitionRaw);
    globals.push_back(GlobalDefinition{raw.name_sid, raw.flags, static_cast<GlobalInitKind>(raw.init_kind), raw.init_ref});
  }
  return globals;
}

std::vector<ExternalFunctionRef> Loader::read_external_functions(
    const std::vector<std::uint8_t>& bytes,
    const SectionEntry& section) {
  check_range(bytes, section.offset, section.size);
  std::size_t offset = section.offset;
  const ExternSectionHeader header = read_pod_at<ExternSectionHeader>(bytes, offset);
  offset += sizeof(ExternSectionHeader);

  std::vector<ExternalFunctionRef> external_functions;
  external_functions.reserve(header.extern_count);
  for (std::uint32_t i = 0; i < header.extern_count; ++i) {
    const ExternalFunctionRaw raw = read_pod_at<ExternalFunctionRaw>(bytes, offset);
    offset += sizeof(ExternalFunctionRaw);
    std::vector<ExternalValueTag> param_tags;
    param_tags.reserve(raw.param_count);
    check_range(bytes, raw.param_tags_off, raw.param_count);
    for (std::uint32_t j = 0; j < raw.param_count; ++j) {
      param_tags.push_back(static_cast<ExternalValueTag>(bytes[raw.param_tags_off + j]));
    }
    external_functions.push_back(
        ExternalFunctionRef{
            raw.module_name_sid,
            raw.symbol_name_sid,
            static_cast<ExternalValueTag>(raw.return_tag),
            std::move(param_tags)});
  }
  return external_functions;
}

std::vector<DeviceKernel> Loader::read_device_kernels(
    const std::vector<std::uint8_t>& bytes,
    const SectionEntry& section) {
  check_range(bytes, section.offset, section.size);
  std::size_t offset = section.offset;
  const auto header = read_pod_at<DeviceSectionHeader>(bytes, offset);
  offset += sizeof(DeviceSectionHeader);
  if (header.device_count > 1000000) {
    throw LoadError("Invalid device kernel count");
  }

  std::vector<DeviceKernel> kernels;
  kernels.reserve(header.device_count);
  for (std::uint32_t i = 0; i < header.device_count; ++i) {
    const auto raw = read_pod_at<DeviceKernelHeader>(bytes, offset);
    offset += sizeof(DeviceKernelHeader);
    if (raw.argument_count > 1000000) {
      throw LoadError("Invalid device kernel argument count");
    }
    auto take_string = [&](std::uint32_t size) {
      check_range(bytes, offset, size);
      std::string value(reinterpret_cast<const char*>(bytes.data() + offset),
                        size);
      offset += size;
      return value;
    };
    DeviceKernel kernel;
    kernel.name = take_string(raw.name_bytes);
    kernel.target = take_string(raw.target_bytes);
    kernel.symbol = take_string(raw.symbol_bytes);
    kernel.block_size = raw.block_size;
    kernel.arguments.reserve(raw.argument_count);
    for (std::uint32_t arg = 0; arg < raw.argument_count; ++arg) {
      const auto argument = read_pod_at<DeviceArgumentRaw>(bytes, offset);
      offset += sizeof(DeviceArgumentRaw);
      if (argument.kind < static_cast<std::uint8_t>(DeviceArgKind::Tensor) ||
          argument.kind > static_cast<std::uint8_t>(DeviceArgKind::Int64) ||
          argument.direction < static_cast<std::uint8_t>(DeviceArgDirection::Input) ||
          argument.direction > static_cast<std::uint8_t>(DeviceArgDirection::InOut)) {
        throw LoadError("Invalid device kernel argument metadata");
      }
      kernel.arguments.push_back({
          static_cast<DeviceArgKind>(argument.kind),
          static_cast<DeviceArgDirection>(argument.direction)});
    }
    check_range(bytes, offset, raw.artifact_bytes);
    kernel.artifact.assign(bytes.begin() + offset,
                           bytes.begin() + offset + raw.artifact_bytes);
    offset += raw.artifact_bytes;
    kernels.push_back(std::move(kernel));
  }
  if (offset > section.offset + section.size) {
    throw LoadError("Device section exceeds section size");
  }
  return kernels;
}

EntryPoint Loader::read_entry_point(
    const std::vector<std::uint8_t>& bytes,
    const SectionEntry& section) {
  check_range(bytes, section.offset, sizeof(EntrySectionRaw));
  const EntrySectionRaw raw = read_pod_at<EntrySectionRaw>(bytes, section.offset);
  return EntryPoint{raw.entry_code_id, raw.module_name_sid};
}

}  // namespace mulang_vm
