#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "mulang_vm/module_interface.hpp"
#include "mulang_vm/static_type.hpp"

namespace mulang_vm {

constexpr std::uint32_t k_type_metadata_version = 8;
enum class ValueForm : std::uint8_t { Value, Cell };

// Public kinds are independent of frontend AST tags and runtime record IDs.
enum class DeclarationKind : std::uint32_t {
  Record = 0,
  Data = 1,
  Enum = 2,
  Trait = 3,
  Field = 4,
  Constructor = 5,
  Method = 6,
  MethodSignature = 7,
  Function = 8,
  GenericFunction = 9,
  ExternFunction = 10,
  DeviceFunction = 11,
  TypeAlias = 12,
  TypeParameter = 13,
  ConstParameter = 14,
  ConstPackParameter = 15,
  Parameter = 16,
  Implementation = 17,
  TraitImplementation = 18,
  Lambda = 19,
  SyntheticScope = 20,
  EnumParameter = 21
};
struct StaticDeclaration {
  DeclId id = kNoDecl;
  DeclId owner = kNoDecl;
  DeclarationKind kind = DeclarationKind::SyntheticScope;
  std::string name;
  // External reference: module, owner, declaration kind and source name.
  // Local id/owner fields are serialized table indices, not global IDs.
  std::string key;
  int parameter_index = -1;
  TypeId type = kNoType;
  bool mutable_field = false;
  TypeId target = kNoType;
  TypeId trait = kNoType;
  TypeId bound = kNoType;
  std::uint32_t code_id = 0xffffffffu;
  bool mutable_parameter = false;
  bool operator==(const StaticDeclaration& other) const {
    return id == other.id && owner == other.owner && kind == other.kind &&
           name == other.name && key == other.key &&
           parameter_index == other.parameter_index && type == other.type &&
           mutable_field == other.mutable_field && target == other.target &&
           trait == other.trait && bound == other.bound && code_id == other.code_id &&
           mutable_parameter == other.mutable_parameter;
  }
};
struct BinderDeclaration {
  BinderId binder = kNoBinder;
  DeclId owner = kNoDecl;
  bool operator==(const BinderDeclaration& other) const {
    return binder == other.binder && owner == other.owner;
  }
};

struct ValueType {
  TypeId type = 0;
  ValueForm form = ValueForm::Value;
  bool operator==(const ValueType& other) const {
    return type == other.type && form == other.form;
  }
  bool operator!=(const ValueType& other) const { return !(*this == other); }
};

struct TypedDefinition {
  std::uint32_t pc = 0;
  std::uint16_t reg = 0;
  ValueType value;
};

struct CodeTypes {
  std::uint32_t code_id = 0;
  bool complete = false;
  std::vector<ValueType> params;
  ValueType result;
  std::vector<ValueType> captures;
  std::vector<TypedDefinition> definitions;
  std::vector<TypedDefinition> joins;
};

// IDs refer to the image's shared type graph, never to runtime TypeSection IDs.
struct TypedSymbol {
  std::uint32_t name_sid = 0;
  TypeId type = 0;
  std::uint32_t global_slot = 0;
  std::uint32_t code_id = 0xffffffffu;
  std::uint16_t flags = 0;
  DeclId declaration = kNoDecl;
};

// Public binary-link ownership. Ordered units are initialized once in this
// order; the image entry is only a dispatcher and is not part of any unit.
struct LinkUnit {
  std::string name, digest;
  std::vector<std::uint32_t> codes, globals, layouts;
  std::uint32_t initializer = 0xffffffffu;
};

struct TypeMetadata {
  bool present = false;
  std::uint32_t schema_version = 0;
  std::vector<Type> types;
  std::vector<TypedSymbol> symbols;
  std::vector<ModuleInterface> modules;
  std::vector<LinkUnit> link_units;
  std::vector<CodeTypes> codes;
  std::vector<StaticDeclaration> declarations;
  std::vector<BinderDeclaration> binders;
};

struct BytecodeImage;
struct SectionEntry;

std::string encode_static_types(const TypeMetadata& metadata);
std::string encode_typed_symbols(const TypeMetadata& metadata);
std::string encode_code_types(const TypeMetadata& metadata);
void load_type_metadata(BytecodeImage& image,
                        const std::vector<std::uint8_t>& bytes);
void validate_type_metadata(const BytecodeImage& image);
const CodeTypes* find_code_types(const TypeMetadata& metadata,
                                 std::uint32_t code_id);
bool concrete_type(const TypeMetadata& metadata, TypeId id);

// Shared instruction boundaries and definitions; contains no type inference.
struct InstructionShape {
  std::uint32_t pc = 0;
  std::uint32_t next = 0;
  int dst = -1;
};
std::vector<InstructionShape> instruction_shapes(
    const std::vector<std::uint8_t>& code);

}  // namespace mulang_vm
