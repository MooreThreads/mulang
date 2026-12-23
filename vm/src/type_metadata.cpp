#include "mulang_vm/type_metadata.hpp"

#include <algorithm>
#include <limits>
#include <map>
#include <set>
#include <string_view>
#include <tuple>

#include "mulang_vm/image.hpp"
#include "mulang_vm/loader.hpp"

namespace mulang_vm {
namespace {
[[noreturn]] void bad(const std::string& why) {
  throw LoadError("Invalid type metadata: " + why);
}
struct Writer {
  std::string bytes;
  void u32(std::uint32_t v) {
    for (int i = 0; i < 4; ++i)
      bytes.push_back(static_cast<char>(v >> (8 * i)));
  }
  void count(std::size_t n) {
    if (n > std::numeric_limits<std::uint32_t>::max()) bad("table too large");
    u32(static_cast<std::uint32_t>(n));
  }
  void text(const std::string& s) {
    count(s.size());
    bytes += s;
  }
  void value(ValueType v) {
    u32(static_cast<std::uint32_t>(v.type));
    u32(static_cast<unsigned>(v.form));
  }
  void values(const std::vector<ValueType>& vs) {
    count(vs.size());
    for (auto v : vs) value(v);
  }
  void strings(const std::vector<std::string>& ss) {
    count(ss.size());
    for (const auto& s : ss) text(s);
  }
  void table(const StringTable& t) {
    if (t.keys.size() != t.values.size()) bad("module table length");
    count(t.keys.size());
    for (std::size_t i = 0; i < t.keys.size(); ++i) {
      text(t.keys[i]);
      text(t.values[i]);
    }
  }
  void defs(const std::vector<TypedDefinition>& ds) {
    count(ds.size());
    for (auto d : ds) {
      u32(d.pc);
      u32(d.reg);
      value(d.value);
    }
  }
};
struct Reader {
  std::string_view bytes;
  std::size_t pos = 0;
  std::uint32_t version = 0;
  explicit Reader(std::string_view b) : bytes(b) {
    version = u32();
    if (version != k_type_metadata_version)
      bad("unsupported schema version; rebuild the MLGB artifact");
  }
  std::uint32_t u32() {
    if (bytes.size() - pos < 4) bad("truncated record");
    std::uint32_t v = 0;
    for (int i = 0; i < 4; ++i)
      v |= static_cast<std::uint32_t>(static_cast<unsigned char>(bytes[pos++]))
           << (8 * i);
    return v;
  }
  std::uint32_t count(std::size_t width = 4) {
    auto n = u32();
    if (n > 1000000 || n > (bytes.size() - pos) / width) bad("invalid count");
    return n;
  }
  std::string text() {
    auto n = count(1);
    std::string s(bytes.substr(pos, n));
    pos += n;
    return s;
  }
  int identity() {
    const auto id = u32();
    if (id == 0xffffffffu) return -1;
    if (id >= static_cast<unsigned>(std::numeric_limits<int>::max()))
      bad("identity range");
    return static_cast<int>(id);
  }
  ValueType value() {
    auto id = u32(), form = u32();
    if (id > static_cast<unsigned>(std::numeric_limits<int>::max()) || form > 1)
      bad("value type/form");
    return {static_cast<int>(id), static_cast<ValueForm>(form)};
  }
  std::vector<ValueType> values() {
    auto n = count(8);
    std::vector<ValueType> vs;
    for (unsigned i = 0; i < n; ++i) vs.push_back(value());
    return vs;
  }
  std::vector<TypedDefinition> defs() {
    auto n = count(16);
    std::vector<TypedDefinition> ds;
    for (unsigned i = 0; i < n; ++i) {
      auto pc = u32(), reg = u32();
      if (reg > 65535) bad("register range");
      ds.push_back({pc, static_cast<std::uint16_t>(reg), value()});
    }
    return ds;
  }
  std::vector<std::string> strings() {
    auto n = count();
    std::vector<std::string> ss;
    for (unsigned i = 0; i < n; ++i) ss.push_back(text());
    return ss;
  }
  StringTable table() {
    auto n = count(8);
    StringTable t;
    std::set<std::string> seen;
    for (unsigned i = 0; i < n; ++i) {
      auto key = text(), v = text();
      if (!seen.insert(key).second) bad("duplicate module symbol");
      t.put(key, v);
    }
    return t;
  }
  void end() {
    if (pos != bytes.size()) bad("trailing bytes");
  }
};
std::uint16_t u16(const std::vector<std::uint8_t>& b, std::size_t p) {
  if (p > b.size() || b.size() - p < 2) bad("truncated instruction");
  return static_cast<std::uint16_t>(b[p]) |
         static_cast<std::uint16_t>(b[p + 1] << 8);
}
}  // namespace

std::vector<InstructionShape> instruction_shapes(
    const std::vector<std::uint8_t>& b) {
  std::vector<InstructionShape> out;
  for (std::size_t pc = 0; pc < b.size();) {
    auto op = static_cast<Opcode>(b[pc]);
    std::size_t size = 0;
    int dst = 0;
    switch (op) {
      case Opcode::Fail:
        size = 5;
        dst = -1;
        break;
      case Opcode::TestType:
        size = 10;
        if (b.size() - pc < size) bad("truncated TEST_TYPE");
        if (b[pc + 5] < static_cast<unsigned>(RuntimeTypeKind::Int) ||
            b[pc + 5] > static_cast<unsigned>(RuntimeTypeKind::Tuple))
          bad("invalid TEST_TYPE selector");
        if (b[pc + 5] != static_cast<unsigned>(RuntimeTypeKind::Record) &&
            (b[pc + 6] || b[pc + 7] || b[pc + 8] || b[pc + 9]))
          bad("unexpected TEST_TYPE nominal id");
        break;
      case Opcode::LoadConst:
      case Opcode::LoadGlobal:
      case Opcode::Mov:
      case Opcode::LoadTypeId:
      case Opcode::LoadCell:
      case Opcode::BitNotI:
      case Opcode::CvtInt:
      case Opcode::CvtFloat:
      case Opcode::CvtDouble:
      case Opcode::TaskJoin:
      case Opcode::TaskCancel:
      case Opcode::TaskCancelled:
      case Opcode::TaskError:
      case Opcode::TaskCloseInput:
      case Opcode::TaskJoinResult:
      case Opcode::TaskReceive:
      case Opcode::TaskTryReceive:
      case Opcode::TaskRecv:
      case Opcode::TaskTryRecv:
      case Opcode::TaskTryJoin:
      case Opcode::TaskReceiveResult:
      case Opcode::TaskTryReceiveResult:
      case Opcode::TaskRecvResult:
      case Opcode::TaskTryRecvResult:
      case Opcode::ResourceOwn:
      case Opcode::ResourceShare:
      case Opcode::ResourceMove:
      case Opcode::ResourceGet:
      case Opcode::ResourceClose:
      case Opcode::TaskRelease:
        size = 5;
        break;
      case Opcode::StoreGlobal:
      case Opcode::StoreCell:
        size = 5;
        dst = -1;
        break;
      case Opcode::StoreField:
      case Opcode::ArraySet:
        size = 7;
        dst = -1;
        break;
      case Opcode::AddI:
      case Opcode::SubI:
      case Opcode::MulI:
      case Opcode::DivI:
      case Opcode::ModI:
      case Opcode::AddF:
      case Opcode::SubF:
      case Opcode::MulF:
      case Opcode::DivF:
      case Opcode::AddD:
      case Opcode::SubD:
      case Opcode::MulD:
      case Opcode::DivD:
      case Opcode::AddS:
      case Opcode::AddAny:
      case Opcode::MulAny:
      case Opcode::FormatString:
      case Opcode::BitAndI:
      case Opcode::BitOrI:
      case Opcode::BitXorI:
      case Opcode::ShlI:
      case Opcode::ShrI:
      case Opcode::LoadField:
      case Opcode::NewArray:
      case Opcode::ArrayGet:
      case Opcode::Spawn:
      case Opcode::SpawnShared:
      case Opcode::SpawnResult:
      case Opcode::SpawnSharedResult:
      case Opcode::TaskSend:
      case Opcode::TaskTrySend:
      case Opcode::TaskEmit:
      case Opcode::TaskTryEmit:
      case Opcode::TaskSendResult:
      case Opcode::TaskTrySendResult:
      case Opcode::TaskEmitResult:
      case Opcode::TaskTryEmitResult:
      case Opcode::TaskFail:
        size = 7;
        break;
      case Opcode::SpawnWith:
      case Opcode::SpawnWithResult:
      case Opcode::Autodiff:
        size = 9;
        break;
      case Opcode::NewTensor:
      case Opcode::BindMethod:
        size = 13;
        break;
      case Opcode::Cmp:
        size = 8;
        dst = 1;
        break;
      case Opcode::Jmp:
        size = 5;
        dst = -1;
        break;
      case Opcode::JmpIfFalse:
        size = 7;
        dst = -1;
        break;
      case Opcode::Return:
      case Opcode::Print:
        size = 3;
        dst = -1;
        break;
      case Opcode::LoadTrue:
      case Opcode::LoadFalse:
      case Opcode::LoadUnit:
      case Opcode::AllocCell:
        size = 3;
        break;
      case Opcode::MakeClosure:
      case Opcode::MakeRecord:
        size = 9 + 2 * static_cast<std::size_t>(u16(b, pc + 7));
        break;
      case Opcode::Call:
        size = 7 + 2 * static_cast<std::size_t>(u16(b, pc + 5));
        break;
      case Opcode::DeviceCall:
        size = 7 + 2 * static_cast<std::size_t>(u16(b, pc + 5));
        break;
      case Opcode::MakeArray:
      case Opcode::MakeTuple:
        size = 5 + 2 * static_cast<std::size_t>(u16(b, pc + 3));
        break;
      default:
        bad("unknown instruction opcode " + std::to_string(b[pc]) + " at pc " +
            std::to_string(pc));
    }
    if (size > b.size() - pc) bad("instruction range");
    out.push_back({static_cast<std::uint32_t>(pc),
                   static_cast<std::uint32_t>(pc + size),
                   dst < 0 ? -1 : static_cast<int>(u16(b, pc + 1 + dst))});
    pc += size;
  }
  return out;
}

std::string encode_static_types(const TypeMetadata& m) {
  Writer w;
  w.u32(k_type_metadata_version);
  w.count(m.types.size());
  for (const auto& t : m.types) {
    w.u32(static_cast<unsigned>(t.tag));
    w.text(t.text);
    w.count(t.children.size());
    for (auto c : t.children) w.u32(c);
    w.u32(t.binder);
    w.u32(t.parameter_index);
    w.u32(t.declaration);
  }
  w.count(m.declarations.size());
  for (const auto& d : m.declarations) {
    w.u32(d.id);
    w.u32(d.owner);
    w.u32(static_cast<unsigned>(d.kind));
    w.text(d.name);
    w.text(d.key);
    w.u32(d.parameter_index);
    w.u32(d.type);
    w.u32(d.mutable_field ? 1 : 0);
    w.u32(d.target); w.u32(d.trait); w.u32(d.bound); w.u32(d.code_id); w.u32(d.mutable_parameter);
  }
  w.count(m.binders.size());
  for (const auto& b : m.binders) {
    w.u32(b.binder);
    w.u32(b.owner);
  }
  return w.bytes;
}
std::string encode_typed_symbols(const TypeMetadata& m) {
  Writer w;
  w.u32(k_type_metadata_version);
  w.count(m.symbols.size());
  for (auto s : m.symbols) {
    w.u32(s.name_sid);
    w.u32(s.type);
    w.u32(s.global_slot);
    w.u32(s.code_id);
    w.u32(s.flags);
    w.u32(s.declaration);
  }
  w.count(m.modules.size());
  for (const auto& mod : m.modules) {
    w.text(mod.name);
    w.table(mod.exprs);
    w.table(mod.types);
    w.table(mod.ctors);
    w.table(mod.expr_exports);
    w.table(mod.type_exports);
    w.table(mod.ctor_exports);
    w.strings(mod.subscriptables);
    w.strings(mod.exported_subscriptables);
  }
  w.count(m.link_units.size());
  for (const auto &unit : m.link_units) {
    w.text(unit.name);
    w.text(unit.digest);
    w.u32(unit.initializer);
    for (const auto *ids : {&unit.codes, &unit.globals, &unit.layouts}) {
      w.count(ids->size());
      for (auto id : *ids)
        w.u32(id);
    }
  }
  return w.bytes;
}
std::string encode_code_types(const TypeMetadata& m) {
  Writer w;
  w.u32(k_type_metadata_version);
  w.count(m.codes.size());
  for (const auto& c : m.codes) {
    w.u32(c.code_id);
    w.u32(c.complete);
    w.values(c.params);
    w.value(c.result);
    w.values(c.captures);
    w.defs(c.definitions);
    w.defs(c.joins);
  }
  return w.bytes;
}
const CodeTypes* find_code_types(const TypeMetadata& m, std::uint32_t id) {
  for (const auto& c : m.codes)
    if (c.code_id == id) return &c;
  return nullptr;
}
bool concrete_type(const TypeMetadata& m, TypeId id) {
  std::set<TypeId> seen;
  std::vector<TypeId> work{id};
  while (!work.empty()) {
    auto n = work.back();
    work.pop_back();
    if (n <= 0 || static_cast<std::size_t>(n) >= m.types.size()) return false;
    if (!seen.insert(n).second) continue;
    const auto& t = m.types[n];
    if (t.tag == TypeTag::Self || t.tag == TypeTag::Unknown || t.tag == TypeTag::InferVar ||
        t.tag == TypeTag::Error ||
        t.tag == TypeTag::Deferred || t.tag == TypeTag::TypeParam ||
        t.tag == TypeTag::ConstParam || t.tag == TypeTag::ConstPack)
      return false;
    work.insert(work.end(), t.children.begin(), t.children.end());
  }
  return true;
}
void load_type_metadata(BytecodeImage& image,
                        const std::vector<std::uint8_t>& bytes) {
  std::set<unsigned> found;
  unsigned schema = 0;
  for (const auto& section : image.sections) {
    auto kind = section.kind;
    if (kind < 11 || kind > 13) continue;
    if (!found.insert(kind).second) bad("duplicate section");
    if (section.offset > bytes.size() ||
        section.size > bytes.size() - section.offset)
      bad("section range");
    Reader r(std::string_view(
        reinterpret_cast<const char*>(bytes.data() + section.offset),
        section.size));
    if (schema && schema != r.version) bad("mixed schema versions");
    schema = r.version;
    auto n = r.count();
    if (n != section.count) bad("section count mismatch");
    auto& m = image.type_metadata;
    m.schema_version = schema;
    if (kind == 11) {
      for (unsigned i = 0; i < n; ++i) {
        Type t;
        auto tag = r.u32();
        if (tag > static_cast<unsigned>(TypeTag::Self)) bad("type tag");
        t.tag = static_cast<TypeTag>(tag);
        t.text = r.text();
        auto k = r.count();
        for (unsigned j = 0; j < k; ++j) {
          auto c = r.u32();
          if (c > static_cast<unsigned>(std::numeric_limits<int>::max()))
            bad("type ID");
          t.children.push_back(c);
        }
        t.binder = r.identity();
        t.parameter_index = r.identity();
        t.declaration = r.identity();
        m.types.push_back(std::move(t));
      }
      const auto declaration_count = r.count(52);
      for (unsigned i = 0; i < declaration_count; ++i) {
        StaticDeclaration d;
        d.id = r.identity();
        d.owner = r.identity();
        const auto kind = r.u32();
        if (kind > static_cast<unsigned>(DeclarationKind::EnumParameter))
          bad("declaration kind");
        d.kind = static_cast<DeclarationKind>(kind);
        d.name = r.text();
        d.key = r.text();
        d.parameter_index = r.identity();
        d.type = r.identity();
        const auto mutable_field = r.u32();
        if (mutable_field > 1) bad("field mutability");
        d.mutable_field = mutable_field != 0;
        d.target = r.identity(); d.trait = r.identity(); d.bound = r.identity(); d.code_id = r.u32();
        const auto mutable_parameter = r.u32();
        if (mutable_parameter > 1) bad("parameter mutability");
        d.mutable_parameter = mutable_parameter != 0;
        m.declarations.push_back(std::move(d));
      }
      const auto binder_count = r.count(8);
      for (unsigned i = 0; i < binder_count; ++i)
        m.binders.push_back({r.identity(), r.identity()});
    } else if (kind == 12) {
      for (unsigned i = 0; i < n; ++i) {
        TypedSymbol s;
        s.name_sid = r.u32();
        auto type = r.u32();
        if (type > static_cast<unsigned>(std::numeric_limits<int>::max()))
          bad("symbol type ID");
        s.type = type;
        s.global_slot = r.u32();
        s.code_id = r.u32();
        auto flags = r.u32();
        if (flags > 65535) bad("symbol flags");
        s.flags = flags;
        s.declaration = r.identity();
        m.symbols.push_back(s);
      }
      auto module_count = r.count();
      for (unsigned i = 0; i < module_count; ++i) {
        ModuleInterface mod;
        mod.name = r.text();
        mod.exprs = r.table();
        mod.types = r.table();
        mod.ctors = r.table();
        mod.expr_exports = r.table();
        mod.type_exports = r.table();
        mod.ctor_exports = r.table();
        mod.subscriptables = r.strings();
        mod.exported_subscriptables = r.strings();
        m.modules.push_back(std::move(mod));
      }
      const auto unit_count = r.count();
      for (unsigned i = 0; i < unit_count; ++i) {
        LinkUnit unit;
        unit.name = r.text();
        unit.digest = r.text();
        unit.initializer = r.u32();
        for (auto *ids : {&unit.codes, &unit.globals, &unit.layouts}) {
          const auto count = r.count();
          for (unsigned j = 0; j < count; ++j)
            ids->push_back(r.u32());
        }
        m.link_units.push_back(std::move(unit));
      }
    } else {
      for (unsigned i = 0; i < n; ++i) {
        CodeTypes c;
        c.code_id = r.u32();
        auto flags = r.u32();
        if (flags > 1) bad("code flags");
        c.complete = flags;
        c.params = r.values();
        c.result = r.value();
        c.captures = r.values();
        c.definitions = r.defs();
        c.joins = r.defs();
        m.codes.push_back(std::move(c));
      }
    }
    r.end();
  }
  if (found.empty()) {
    if (image.header.minor_version >= 5) bad("missing public type sections");
    return;
  }
  if (found.size() != 3 || image.header.minor_version < 5)
    bad("partial sections or wrong file version");
  image.type_metadata.present = true;
  validate_type_metadata(image);
}
void validate_type_metadata(const BytecodeImage& image) {
  const auto& m = image.type_metadata;
  if (!m.present) return;
  auto valid = [&](TypeId id) {
    if (id < 0 || static_cast<std::size_t>(id) >= m.types.size())
      bad("type reference out of range");
  };
  if (m.types.size() < 7) bad("missing primitive types");
  for (int i = 0; i < 7; ++i)
    if (static_cast<unsigned>(m.types[i].tag) != static_cast<unsigned>(i))
      bad("primitive type identity");
  std::map<std::pair<int, int>, TypeTag> parameters;
  for (const auto& t : m.types) {
    for (auto id : t.children) valid(id);
    if (t.binder < -1 || t.parameter_index < -1 || t.declaration < -1 ||
        t.binder == std::numeric_limits<int>::max() ||
        t.parameter_index == std::numeric_limits<int>::max() ||
        t.declaration == std::numeric_limits<int>::max() ||
        (t.binder < 0) != (t.parameter_index < 0))
      bad("parameter identity");
    if (t.binder >= 0) {
      if (t.tag != TypeTag::TypeParam && t.tag != TypeTag::ConstParam &&
          t.tag != TypeTag::ConstPack)
        bad("identity on non-parameter type");
      if (!t.children.empty()) bad("parameter type children");
      const auto key = std::make_pair(t.binder, t.parameter_index);
      const auto inserted = parameters.emplace(key, t.tag);
      if (!inserted.second && inserted.first->second != t.tag)
        bad("conflicting parameter kind");
    }
    if (!mulang_vm::nominal_tag(t.tag) &&
        t.declaration >= 0) {
      bad("declaration identity on non-nominal type");
    }
  }
  std::map<DeclId, const StaticDeclaration*> declarations;
  {
    using Kind = DeclarationKind;
    const auto generic_parameter = [](Kind kind) {
      return kind == Kind::TypeParameter || kind == Kind::ConstParameter ||
             kind == Kind::ConstPackParameter || kind == Kind::EnumParameter;
    };
    const auto callable = [](Kind kind) {
      return kind == Kind::Function || kind == Kind::GenericFunction ||
             kind == Kind::ExternFunction || kind == Kind::DeviceFunction ||
             kind == Kind::Method || kind == Kind::MethodSignature ||
             kind == Kind::Lambda;
    };
    std::set<std::string> keys;
    for (const auto& d : m.declarations) {
      if (d.mutable_parameter && d.kind != Kind::Parameter) bad("non-parameter mutability");
      if (d.mutable_field && d.kind != DeclarationKind::Field)
        bad("non-field mutability");
      if (d.type < kNoType || (d.type >= 0 && static_cast<std::size_t>(d.type) >= m.types.size()))
        bad("declaration type");
      for (const auto reference : {d.target, d.trait, d.bound})
        if (reference < kNoType || (reference >= 0 && static_cast<std::size_t>(reference) >= m.types.size()))
          bad("declaration contract type");
      const bool impl = d.kind == Kind::Implementation || d.kind == Kind::TraitImplementation;
      if (impl && (d.target < 0 || (m.types[d.target].tag != TypeTag::Record && m.types[d.target].tag != TypeTag::Variant)))
        bad("implementation target");
      if ((d.kind == Kind::TraitImplementation) != (d.trait >= 0) ||
          (d.trait >= 0 && m.types[d.trait].tag != TypeTag::Trait)) bad("implementation trait");
      if (!impl && d.target >= 0) bad("non-implementation target");
      if (d.bound >= 0 && d.kind != Kind::TypeParameter &&
          d.kind != Kind::EnumParameter)
        bad("generic bound owner");
      if (d.code_id != k_invalid_index &&
          (d.kind != Kind::Method || !find_code_types(m, d.code_id))) bad("method code reference");
      if (d.id < 0 || d.owner < -1 || d.id == d.owner ||
          static_cast<unsigned>(d.kind) >
              static_cast<unsigned>(Kind::EnumParameter) ||
          !declarations.emplace(d.id, &d).second)
        bad("declaration identity");
      if (!d.key.empty() && !keys.insert(d.key).second)
        bad("duplicate declaration key");
    }
    std::map<std::tuple<DeclId, bool, int>, Kind> declaration_parameters;
    for (const auto& d : m.declarations) {
      const auto owner = declarations.find(d.owner);
      if (d.owner >= 0 && owner == declarations.end()) bad("declaration owner reference");
      const bool generic = generic_parameter(d.kind);
      const bool parameter = generic || d.kind == Kind::Parameter;
      if (parameter) {
        if (d.owner < 0 || d.parameter_index < 0 ||
            !declaration_parameters.emplace(
                std::make_tuple(d.owner, generic, d.parameter_index), d.kind).second)
          bad("declaration parameter slot");
        const auto kind = owner->second->kind;
        const bool generic_owner = callable(kind) || kind == Kind::Record ||
            kind == Kind::Data || kind == Kind::Trait || kind == Kind::TypeAlias ||
            kind == Kind::Implementation || kind == Kind::TraitImplementation ||
            kind == Kind::SyntheticScope;
        if (generic ? !generic_owner : !callable(kind)) bad("parameter owner kind");
      } else if (d.parameter_index != -1) bad("non-parameter ordinal");
      const auto owned_by = [&](Kind first, Kind second) {
        return owner != declarations.end() &&
               (owner->second->kind == first || owner->second->kind == second);
      };
      if (d.kind == Kind::Field && !owned_by(Kind::Record, Kind::Constructor))
        bad("field owner kind");
      if (d.kind == Kind::Constructor && !owned_by(Kind::Data, Kind::Enum))
        bad("constructor owner kind");
      if (d.kind == Kind::MethodSignature && !owned_by(Kind::Trait, Kind::Trait))
        bad("method signature owner kind");
      if (d.kind == Kind::Method &&
          !owned_by(Kind::Implementation, Kind::TraitImplementation))
        bad("method owner kind");
    }
    for (const auto& d : m.declarations) {
      if (d.kind != Kind::Method && d.kind != Kind::MethodSignature) continue;
      if (d.type < 0 || m.types[d.type].tag != TypeTag::Func)
        bad("missing public method signature");
      const auto& signature = m.types[d.type].children;
      std::size_t parameters = 0;
      for (const auto& p : m.declarations) {
        if (p.owner != d.id || p.kind != Kind::Parameter) continue;
        if (p.parameter_index < 0 || static_cast<std::size_t>(p.parameter_index + 1) >= signature.size() ||
            p.type != signature[p.parameter_index]) bad("method parameter signature");
        ++parameters;
      }
      if (parameters == 0 || parameters >= signature.size()) bad("method signature arity");
      if (d.kind == Kind::MethodSignature) continue;
      const auto& impl = *declarations.at(d.owner);
      if (signature.front() != impl.target) bad("method receiver target");
      if (d.code_id == k_invalid_index) bad("missing method code reference");
      const auto* code = find_code_types(m, d.code_id);
      if (!code || code->params.size() + 1 != parameters || code->captures.size() != 1)
        bad("method code signature");
      const auto& target = m.types[impl.target];
      const auto dispatch = impl.trait >= 0 ? "@trait:" + m.types[impl.trait].text + "::" + d.name : d.name;
      bool linked = false;
      for (const auto& record : image.record_types) {
        const auto& name = image.strings[record.name_sid];
        bool owner_matches = name == target.text;
        if (target.tag == TypeTag::Variant)
          for (const auto& constructor : m.declarations)
            if (constructor.kind == Kind::Constructor && constructor.owner == target.declaration && constructor.name == name)
              owner_matches = true;
        if (!owner_matches) continue;
        for (const auto& method : record.method_table)
          if (image.strings[method.name_sid] == dispatch && method.code_id == d.code_id) linked = true;
      }
      if (!linked) bad("method runtime association");
    }
    // Iterative owner-chain validation also handles maliciously deep tables.
    std::map<DeclId, unsigned> state;
    for (const auto& d : m.declarations) {
      DeclId current = d.id;
      std::vector<DeclId> path;
      while (current >= 0 && state[current] == 0) {
        state[current] = 1;
        path.push_back(current);
        current = declarations.at(current)->owner;
      }
      if (current >= 0 && state[current] == 1) bad("cyclic declaration owners");
      for (const auto id : path) state[id] = 2;
    }
    std::map<BinderId, DeclId> binders;
    std::set<BinderId> used_binders;
    for (const auto& type : m.types) if (type.binder >= 0) used_binders.insert(type.binder);
    for (const auto& b : m.binders) {
      if (b.binder < 0 || !used_binders.count(b.binder) ||
          !declarations.count(b.owner) || !binders.emplace(b.binder, b.owner).second)
        bad("binder owner identity");
    }
    for (const auto& type : m.types) {
      if (type.binder >= 0) {
        const auto binder = binders.find(type.binder);
        if (binder == binders.end()) bad("missing binder declaration");
        const auto slot = declaration_parameters.find(
            std::make_tuple(binder->second, true, type.parameter_index));
        const auto kind = type.tag == TypeTag::TypeParam ? Kind::TypeParameter :
            type.tag == TypeTag::ConstParam ? Kind::ConstParameter : Kind::ConstPackParameter;
        if (slot == declaration_parameters.end() ||
            (slot->second != kind && !(slot->second == Kind::EnumParameter &&
                                       kind == Kind::ConstParameter)))
          bad("binder parameter declaration");
      }
      if (type.declaration < 0) continue;
      const auto declaration = declarations.find(type.declaration);
      if (declaration == declarations.end()) bad("missing nominal declaration");
      const auto& d = *declaration->second;
      const bool kind_matches =
          (type.tag == TypeTag::Record && d.kind == Kind::Record) ||
          (type.tag == TypeTag::Variant && d.kind == Kind::Data) ||
          (type.tag == TypeTag::EnumDomain && d.kind == Kind::Enum) ||
          (type.tag == TypeTag::EnumValue && d.kind == Kind::Constructor) ||
          ((type.tag == TypeTag::Trait || type.tag == TypeTag::Self) &&
           d.kind == Kind::Trait);
      if (!kind_matches || type.text != d.name) bad("nominal declaration kind/name");
      if (type.tag == TypeTag::EnumValue &&
          (!type.children.empty() ||
           declarations.at(d.owner)->kind != Kind::Enum))
        bad("enum case declaration owner");
    }
    for (const auto& d : m.declarations) {
      if (!generic_parameter(d.kind)) continue;
      if (d.type < 0) bad("missing generic parameter type");
      const auto& parameter = m.types[d.type];
      const auto kind =
          parameter.tag == TypeTag::TypeParam ? Kind::TypeParameter
          : parameter.tag == TypeTag::ConstParam
              ? (d.kind == Kind::EnumParameter ? Kind::EnumParameter
                                               : Kind::ConstParameter)
              : Kind::ConstPackParameter;
      const auto owner = binders.find(parameter.binder);
      if (parameter.binder < 0 || owner == binders.end() || owner->second != d.owner ||
          kind != d.kind || parameter.parameter_index != d.parameter_index)
        bad("generic parameter contract");
      if (d.bound >= 0 && (m.types[d.bound].tag == TypeTag::Unknown || m.types[d.bound].tag == TypeTag::Error))
        bad("unresolved generic bound");
    }
  }
  {
    std::set<std::string> names;
    std::set<unsigned> code_ids, global_ids, layout_ids;
    for (const auto &unit : m.link_units) {
      if (unit.name.empty() || unit.digest.size() != 64 ||
          !names.insert(unit.name).second)
        bad("link unit identity");
      for (auto c : unit.codes)
        if (c >= image.codes.size() || c == image.entry.entry_code_id ||
            !code_ids.insert(c).second)
          bad("link unit code ownership");
      for (auto g : unit.globals)
        if (g >= image.globals.size() || !global_ids.insert(g).second)
          bad("link unit global ownership");
      for (auto t : unit.layouts)
        if (t >= image.record_types.size() || !layout_ids.insert(t).second)
          bad("link unit layout ownership");
      if (std::find(unit.codes.begin(), unit.codes.end(), unit.initializer) ==
          unit.codes.end())
        bad("link unit initializer");
      const auto init = std::find_if(
          image.codes.begin(), image.codes.end(),
          [&](const auto &c) { return c.code_id == unit.initializer; });
      if (init == image.codes.end() || init->param_count || init->capture_count)
        bad("link unit initializer signature");
    }
    if (!m.link_units.empty() &&
        (global_ids.size() != image.globals.size() ||
         layout_ids.size() != image.record_types.size()))
      bad("incomplete link unit ownership");
    if (!m.link_units.empty() && code_ids.size() + 1 != image.codes.size())
      bad("incomplete link unit code ownership");
  }
  std::map<std::uint32_t, const CodeObject*> codes;
  for (const auto& c : image.codes)
    if (!codes.emplace(c.code_id, &c).second) bad("duplicate code ID");
  std::set<std::string> module_names;
  for (const auto& mod : m.modules) {
    if (mod.name.empty() || !module_names.insert(mod.name).second)
      bad("duplicate/empty module");
    for (const auto* table :
         {&mod.exprs, &mod.types, &mod.ctors, &mod.expr_exports,
          &mod.type_exports, &mod.ctor_exports}) {
      if (table->keys.size() != table->values.size())
        bad("module table length");
      std::set<std::string> names;
      for (const auto& key : table->keys)
        if (!names.insert(key).second) bad("duplicate module symbol");
    }
  }
  std::set<std::uint32_t> slots;
  for (const auto& s : m.symbols) {
    valid(s.type);
    if (s.name_sid >= image.strings.size() ||
        s.global_slot >= image.globals.size() ||
        !slots.insert(s.global_slot).second)
      bad("symbol reference/duplicate");
    const auto& g = image.globals[s.global_slot];
    if (g.name_sid != s.name_sid || g.flags != s.flags ||
        (g.init_kind == GlobalInitKind::CodeObject ? g.init_ref
                                                   : 0xffffffffu) != s.code_id)
      bad("symbol/global mismatch");
    if (s.declaration >= 0) {
      const auto d = declarations.find(s.declaration);
      if (d == declarations.end() || d->second->name != image.strings[s.name_sid])
        bad("symbol declaration reference");
      const auto kind = d->second->kind;
      using Kind = DeclarationKind;
      if (kind != Kind::Function && kind != Kind::GenericFunction &&
          kind != Kind::ExternFunction && kind != Kind::DeviceFunction &&
          kind != Kind::Record && kind != Kind::Data && kind != Kind::Enum &&
          kind != Kind::Constructor)
        bad("symbol declaration kind");
    }
    if (s.code_id != k_invalid_index && !codes.count(s.code_id))
      bad("symbol code reference");
  }
  if (slots.size() != image.globals.size()) bad("missing global symbol");
  std::set<std::uint32_t> typed;
  for (const auto& t : m.codes) {
    auto it = codes.find(t.code_id);
    if (it == codes.end() || !typed.insert(t.code_id).second)
      bad("code reference/duplicate");
    const auto& c = *it->second;
    if (c.instructions.empty()) bad("empty typed code");
    if (t.params.size() != c.param_count ||
        t.captures.size() != c.capture_count ||
        t.params.size() + t.captures.size() > c.register_count)
      bad("parameter/capture count");
    auto value = [&](ValueType v) {
      valid(v.type);
      if (v.form != ValueForm::Value && v.form != ValueForm::Cell)
        bad("value form");
      if (t.complete && !concrete_type(m, v.type))
        bad("unresolved type in complete code");
    };
    for (auto v : t.params) value(v);
    for (auto v : t.captures) value(v);
    value(t.result);
    auto shapes = instruction_shapes(c.instructions);
    std::map<unsigned, int> defs;
    std::set<unsigned> boundaries;
    for (auto s : shapes) {
      boundaries.insert(s.pc);
      if (s.dst >= 0) defs.emplace(s.pc, s.dst);
    }
    std::set<unsigned> seen;
    for (auto d : t.definitions) {
      value(d.value);
      auto def = defs.find(d.pc);
      if (d.reg >= c.register_count || def == defs.end() ||
          def->second != d.reg || !seen.insert(d.pc).second)
        bad("definition position/register");
    }
    if (seen.size() != defs.size()) bad("definition coverage");
    std::set<std::pair<unsigned, unsigned>> joins;
    for (auto d : t.joins) {
      value(d.value);
      if (d.reg >= c.register_count || !boundaries.count(d.pc) ||
          !joins.emplace(d.pc, d.reg).second)
        bad("join position/register");
    }
  }
  if (typed.size() != codes.size()) bad("missing code types");
}
}  // namespace mulang_vm
