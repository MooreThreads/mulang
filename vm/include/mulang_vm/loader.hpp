#pragma once

#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <vector>

#include "mulang_vm/image.hpp"

namespace mulang_vm {

class LoadError : public std::runtime_error {
 public:
  explicit LoadError(const std::string& message) : std::runtime_error(message) {}
};

class Loader {
 public:
  BytecodeImage load_file(const std::string& path) const;
  BytecodeImage load_bytes(const std::vector<std::uint8_t>& bytes) const;

 private:
  static SectionEntry require_section(const BytecodeImage& image, SectionKind kind);
  static void validate_header(const FileHeader& header, std::size_t actual_size);
  static FileHeader read_header(const std::vector<std::uint8_t>& bytes);
  static std::vector<SectionEntry> read_section_table(
      const std::vector<std::uint8_t>& bytes,
      const FileHeader& header);
  static std::vector<std::string> read_string_pool(
      const std::vector<std::uint8_t>& bytes,
      const FileHeader& header);
  static std::vector<ConstValue> read_consts(
      const std::vector<std::uint8_t>& bytes,
      const SectionEntry& section);
  static std::vector<RecordType> read_types(
      const std::vector<std::uint8_t>& bytes,
      const SectionEntry& section);
  static std::vector<CodeObject> read_codes(
      const std::vector<std::uint8_t>& bytes,
      const SectionEntry& section);
  static std::vector<GlobalDefinition> read_globals(
      const std::vector<std::uint8_t>& bytes,
      const SectionEntry& section);
  static std::vector<ExternalFunctionRef> read_external_functions(
      const std::vector<std::uint8_t>& bytes,
      const SectionEntry& section);
  static std::vector<DeviceKernel> read_device_kernels(
      const std::vector<std::uint8_t>& bytes,
      const SectionEntry& section);
  static EntryPoint read_entry_point(
      const std::vector<std::uint8_t>& bytes,
      const SectionEntry& section);
};

}  // namespace mulang_vm
