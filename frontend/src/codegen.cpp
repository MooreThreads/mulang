#include "mulang_frontend/codegen.hpp"
#include "mulang_frontend/coherence.hpp"

#include "intrinsics.hpp"

#include <algorithm>
#include <map>
#include <set>
#include <utility>

#include "binary_linker.hpp"
#include "bytecode.hpp"
#include "fingerprint.hpp"
#include "mulang_frontend/core.hpp"
#include "mulang_frontend/core_templates.hpp"
#include "mulang_frontend/type_exit.hpp"
#include "mulang_vm/loader.hpp"
#include "public_declarations.hpp"
#include "snapshot.hpp"

namespace mulang_frontend {
namespace {
using namespace bytecode;
struct Binding {
  bool global = false;
  int slot = 0;
  TypeId type = 0;
  int arity = -1;
  NodeId source = -1;
};
using Env = std::map<std::string, Binding>;
struct RuntimeType {
  std::string owner;
  std::vector<NodeId> fields;
};
struct PendingFunction {
  int code;
  std::string name;
  std::vector<NodeId> params;
  NodeId body;
  std::string owner;
  NodeId declaration;
  int intrinsic = -1;
};
struct Method {
  std::string owner, name;
  int code;
  NodeId node;
};

class Generator {
 public:
  explicit Generator(core::Module module, DeviceCompiler device_compiler = {})
      : core_(std::move(module)), checked_(core_.context),
        device_compiler_(std::move(device_compiler)) {
    image_.type_nodes = &checked_.types.items();
  }
  CodegenResult run();
  void import_library(const CompiledLibrary& library);
  void export_library(const std::vector<ModuleInterface>& modules,
                      const std::vector<SourceInput>& inputs, bool digested_inputs = false) {
    digested_inputs_ = digested_inputs;
    library_modules_ = modules;
    image_.type_metadata.modules = modules;
    library_inputs_ = inputs;
    exporting_ = true;
  }

  template <core::Op K>
  int visit(core::View<K>, Function &, Env &) {
    throw Error(std::string("Unsupported bytecode expression: ") + core::op_name(K));
  }
  template <core::Op K>
  void visit(core::View<K>, Function &, Env &, bool) {
    throw Error(std::string("Unsupported bytecode statement: ") + core::op_name(K));
  }
#define EXPR(name) int visit(core::View<core::Op::name> view, Function &fn, Env &env)
  EXPR(Int);
  EXPR(Float);
  EXPR(Double);
  EXPR(String);
  EXPR(Bool);
  EXPR(Unit);
  EXPR(Variable);
  EXPR(Call);
  EXPR(Construct);
  EXPR(Binary);
  EXPR(Unary);
  EXPR(Select);
  EXPR(Array);
  EXPR(Tuple);
  EXPR(NewArray);
  EXPR(Index);
  EXPR(TypeApply);
  EXPR(Member);
  EXPR(Lambda);
  EXPR(ZeroLambda);
  EXPR(MatchValue);
  EXPR(TensorIntrinsic);
#undef EXPR
#define STMT(name) \
  void visit(core::View<core::Op::name> view, Function &fn, Env &env, bool top)
  STMT(Let);
  STMT(LetTuple);
  STMT(Assign);
  STMT(Update);
  STMT(StoreField);
  STMT(StoreIndex);
  STMT(Evaluate);
  STMT(Print);
  STMT(Return);
  STMT(If);
  STMT(While);
  STMT(For);
  STMT(Break);
  STMT(Continue);
  STMT(Match);
  STMT(Function);
  STMT(GenericFunction);
  STMT(ExternalFunction);
#undef STMT
#define DECL(name) \
  void visit(core::View<core::Op::name>, Function &, Env &, bool) {}
  DECL(Alias)
  // Device DSL bodies are lowered by the accelerator pipeline, not the VM.
  // Keep them in the checked AST without treating them as host bytecode.
  DECL(DeviceFunction)
  DECL(Record)
  DECL(Data) DECL(Enum) DECL(Trait) DECL(Implementation)
      DECL(TraitImplementation)
#undef DECL

 private:
  core::Module core_;
  CheckResult& checked_;
  Image image_;
  SourceSpan location_;
  Env globals_;
  std::map<std::string, NodeId> records_, variants_, aliases_;
  std::map<std::string, int> constructors_;
  std::map<std::string, NodeId> global_declarations_;
  std::vector<RuntimeType> runtime_types_;
  std::vector<PendingFunction> functions_;
  std::vector<Method> methods_;
  std::map<std::string, int> device_kernels_;
  std::set<std::string> device_compositions_;
  DeviceCompiler device_compiler_;
  std::vector<std::string> musa_sources_;
  int initializer_ = -1;
  bool exporting_ = false;
  bool checkpoint_available_ = true;
  bool digested_inputs_ = false;
  std::vector<ModuleInterface> library_modules_;
  std::vector<SourceInput> library_inputs_;
  std::string checkpoint() const;
  std::string library_metadata() const;

  const core::Arena &arena() const { return core_.nodes; }
  const core::Node &node(NodeId id) const { return arena()[id]; }
  const std::vector<NodeId> &list(NodeId id) const { return node(id).children; }
  const Type &type(TypeId id) const { return checked_.types[id < 0 ? 0 : id]; }
  TypeId declaration_type(NodeId id) const {
    if (node(id).declared_type <= 0)
      throw Error("Missing checked declaration type for " + std::string(core::op_name(node(id).tag)) + " " + node(id).text);
    return node(id).declared_type;
  }
  NodeId active_site_ = -1;
  struct Site {
    NodeId& slot; NodeId previous;
    Site(NodeId& slot, NodeId value) : slot(slot), previous(slot) { slot = value; }
    ~Site() { slot = previous; }
  };
  const CheckedMember& member(TypeId owner, const std::string& name) const {
    for (auto it = core_.members.rbegin(); it != core_.members.rend(); ++it)
      if (it->site == active_site_ && it->owner == owner && it->name == name) return *it;
    throw Error("Missing checked member: " + type(owner).text + "." + name + " at " + std::to_string(active_site_));
  }
  TypeId typ(NodeId id, const Env &env) const;
  TypeId global_type(const std::string &name) const;
  int expression(Function &fn, Env &env, NodeId id) {
    Site site(active_site_, id);
    location_ = node(id).span;
    const int result = core::visit(arena(), id, *this, fn, env);
    const TypeId resolved = typ(id, env);
    if (resolved > 0) fn.set_type(result, resolved);
    return result;
  }
  void statement(Function &fn, Env &env, NodeId id, bool top) {
    Site site(active_site_, id);
    location_ = node(id).span;
    core::visit(arena(), id, *this, fn, env, top);
  }
  void block(Function &fn, Env env, NodeId id, bool top = false);
  std::string dispatch_name(TypeId owner, const std::string& method) const {
    return type(owner).tag == TypeTag::Trait ? "@trait:" + type(owner).text + "::" + method : method;
  }
  std::string dispatch_name(const Method& method) const {
    for (const auto& d : checked_.declarations)
      if (d.node == method.node)
        for (const auto& owner : checked_.declarations)
          if (owner.id == d.owner && owner.trait >= 0)
            return dispatch_name(owner.trait, method.name);
    return method.name;
  }
  std::map<NodeId, std::string> node_units_;
  std::string root_unit_;
  std::vector<std::pair<std::string, std::vector<NodeId>>> unit_statements_;
  std::string unit_for(NodeId id) const {
    const auto found = node_units_.find(id);
    return found == node_units_.end() ? root_unit_ : found->second;
  }
  mulang_vm::LinkUnit &link_unit(const std::string &name) {
    for (auto &unit : image_.type_metadata.link_units)
      if (unit.name == name)
        return unit;
    mulang_vm::LinkUnit unit;
    unit.name = name;
    for (const auto &input : library_inputs_)
      if (input.name == name || name == "@entry:" + input.path)
        unit.digest =
            digested_inputs_ ? input.source : fingerprint(input.source);
    if (unit.digest.empty())
      unit.digest =
          core_.source_digest;
    image_.type_metadata.link_units.push_back(std::move(unit));
    return image_.type_metadata.link_units.back();
  }
  void prepare_units();
  void declarations();
  void declare_device_compositions();
  void declare_device_specializations();
  void declare_type(const std::string &name, const std::string &owner,
                    std::vector<NodeId> fields, KlassKind kind);
  void declare_function(std::string name, std::vector<NodeId> params,
                        NodeId body, std::string owner, NodeId declaration,
                        int intrinsic = -1);
  void declare_extern(NodeId id);
  void emit_function(const PendingFunction &function);
  void array_iterator();
  Env globals_at(NodeId declaration) const;
  int load(Function &fn, const Env &env, const std::string &name);
  void store(Function &fn, const Env &env, const std::string &name, int value);
  void bind(Function &fn, Env &env, const std::string &name, int value,
            TypeId type, bool top, int arity = -1, NodeId source = -1);
  bool is_device_composition(NodeId id) const;
  bool device_call_requires_specialization(NodeId id) const;
  std::string device_specialization_name(NodeId id,
                                          const std::string &kernel) const;
  void collect_device_argument_names(NodeId id,
                                     std::vector<std::string> &names) const;
  int constructor_value(Function &fn, const std::string &name, TypeId signature);
  int closure(Function &fn, Env env, const std::vector<NodeId> &params,
              NodeId body, bool expr, const std::string &name,
              TypeId signature);
  int arity(NodeId id, const Env &env);
  int checked_method(Function& fn, int value, const CheckedMember& checked);
  int union_method(Function& fn, int receiver, int dispatch);
  std::map<int, int> union_method_codes_;
  int bind_method(Function &fn, int receiver, const std::string &name,
                  TypeId signature) {
    const int value = fn.method(receiver, name);
    fn.set_type(value, signature);
    return value;
  }
  int type_arity(TypeId id) const;
  bool proven_arity(NodeId id, const Env &env);
  int apply(Function &fn, int callee, const std::vector<int> &args, int arity,
            int bound);
  int dynamic_apply(Function &fn, int callee, const std::vector<int> &args,
                    int bound);
  int call_expression(Function &fn, Env &env, NodeId callee,
                      const std::vector<NodeId> &args);
  bool overload(TypeId owner, const std::string &name) const;
  int binary(Function &fn, const std::string &op, int left, int right,
             TypeId type);
  void pattern_test(Function& fn, int value, TypeId target, int next);
  void pattern(Function &fn, Env &env, NodeId id, int value, TypeId type,
               int next);
  int match(Function &fn, Env &env, const core::Node &node, bool expr);
};

TypeId Generator::global_type(const std::string &name) const {
  const int index = checked_.globals.find(name);
  if (index >= 0) return checked_.globals[index].type;
  const auto imported = globals_.find(name);
  if (imported == globals_.end() || imported->second.type <= 0)
    throw Error("Missing checked global type: " + name);
  return imported->second.type;
}
TypeId Generator::typ(NodeId id, [[maybe_unused]] const Env &env) const {
  if (node(id).type <= 0)
    throw Error("Missing checked expression type for " + std::string(core::op_name(node(id).tag)) + " " + node(id).text);
  return node(id).type;
}

void Generator::declare_type(const std::string &name, const std::string &owner,
                             std::vector<NodeId> fields, KlassKind kind) {
  const int id = static_cast<int>(image_.record_types.size());
  mulang_vm::RecordType type{};
  type.type_id = id;
  type.name_sid = image_.string(name);
  type.klass_kind = kind;
  for (const auto field : fields) {
    type.field_name_sids.push_back(image_.string(node(field).text));
  }
  image_.record_types.push_back(std::move(type));
  constructors_[name] = id;
  runtime_types_.push_back({owner, std::move(fields)});
}
void Generator::declare_function(std::string name, std::vector<NodeId> params,
                                 NodeId body, std::string owner,
                                 NodeId declaration, int intrinsic) {
  const int code = image_.next_code++;
  const int slot = image_.global(name, false, GlobalInitKind::CodeObject, code);
  globals_[name] = {true, slot, declaration_type(declaration),
                    static_cast<int>(params.size()) - (owner.empty() ? 0 : 1),
                    declaration};
  functions_.push_back(
      {code, name, std::move(params), body, owner, declaration, intrinsic});
  global_declarations_[name] = declaration;
}
void Generator::declare_extern(NodeId id) {
  const core::Node &item = node(id);
  const auto &params = list(item.children[0]);
  std::string binding =
      item.children.size() > 2 ? node(item.children[2]).text : item.text;
  if (binding.rfind("__mod_std__autodiff__", 0) == 0) {
    const std::string symbol =
        binding.substr(std::string("__mod_std__autodiff__").size());
    const std::map<std::string, int> modes{
        {"record", 0}, {"watch", 1},    {"backward", 2}, {"backward_with", 3},
        {"grad", 4},   {"has_grad", 5}, {"close", 6},    {"stop_gradient", 7}};
    const auto mode = modes.find(symbol);
    if (mode != modes.end()) {
      declare_function(item.text, params, -1, "", id, 1000 + mode->second);
      return;
    }
  }
  auto external_tag = [&](TypeId typ, bool parameter, bool mutable_binding) {
    if (typ == 6) {
      return ExternalValueTag::Unit;
    }
    if (typ == 4) {
      return ExternalValueTag::Bool;
    }
    if (typ == 1) {
      return ExternalValueTag::Int64;
    }
    if (typ == 3) {
      return ExternalValueTag::Float64;
    }
    if (typ == 5) {
      return ExternalValueTag::String;
    }
    if (parameter && type(typ).tag == TypeTag::Tensor) {
      return mutable_binding ? ExternalValueTag::MutableTensor
                             : ExternalValueTag::Tensor;
    }
    throw Error(
        "Extern requires scalar results and scalar or Tensor parameters: " +
        item.text);
  };
  std::string module = "<main>", symbol = binding;
  if (binding.rfind("__mod_", 0) == 0) {
    const std::string payload = binding.substr(6);
    std::size_t start = 0;
    for (auto split = payload.find("__"); split != std::string::npos;
         split = payload.find("__", start)) {
      if (start == 0) {
        module.clear();
      } else {
        module += '.';
      }
      module += payload.substr(start, split - start);
      start = split + 2;
    }
    symbol = payload.substr(start);
  }
  mulang_vm::ExternalFunctionRef external{};
  external.module_name_sid = image_.string(module);
  external.symbol_name_sid = image_.string(symbol);
  external.return_tag =
      external_tag(image_.applied_type(declaration_type(id), params.size()), false, false);
  for (const auto param : params) {
    external.param_tags.push_back(
        external_tag(type(declaration_type(id)).children.at(external.param_tags.size()), true,
                     node(node(param).children[0]).tag == core::Op::Mutable));
  }
  const int reference = static_cast<int>(image_.external_functions.size());
  image_.external_functions.push_back(std::move(external));
  const int slot = image_.global(item.text, false,
                                 GlobalInitKind::ExternalFunction, reference);
  globals_[item.text] = {true, slot, declaration_type(id),
                         static_cast<int>(params.size()), id};
  global_declarations_[item.text] = id;
}
void Generator::prepare_units() {
  root_unit_ = "@anonymous:" + core_.source_digest;
  for (const auto id : list(core_.root)) {
    auto module = core_.statement_modules.find(id);
    std::string owner =
        module == core_.statement_modules.end() ? "" : module->second;
    if (owner.empty())
      for (const auto &declaration : checked_.declarations) {
        if (declaration.node != id ||
            declaration.key.compare(0, 7, "module:") != 0)
          continue;
        const auto colon = declaration.key.find(':', 7);
        owner = declaration.key.substr(
            colon + 1, std::stoul(declaration.key.substr(7, colon - 7)));
        break;
      }
    if (!owner.empty())
      root_unit_ = owner;
  }
  for (const auto id : list(core_.root)) {
    const auto module = core_.statement_modules.find(id);
    std::string owner =
        module == core_.statement_modules.end() ? "" : module->second;
    if (owner.empty())
      for (const auto &d : checked_.declarations) {
        if (d.node != id || d.key.compare(0, 7, "module:") != 0)
          continue;
        const auto colon = d.key.find(':', 7);
        owner = d.key.substr(colon + 1, std::stoul(d.key.substr(7, colon - 7)));
        break;
      }
    if (owner.empty())
      owner = root_unit_;
    const auto mark = [&](auto &&self, NodeId n) -> void {
      node_units_[n] = owner;
      for (const auto child : node(n).children)
        self(self, child);
    };
    mark(mark, id);
    auto group = std::find_if(unit_statements_.begin(), unit_statements_.end(),
                              [&](const auto &g) { return g.first == owner; });
    if (group == unit_statements_.end()) {
      unit_statements_.push_back({owner, {}});
      group = unit_statements_.end() - 1;
    }
    group->second.push_back(id);
    link_unit(owner);
  }
  if (unit_statements_.empty()) {
    if (!library_modules_.empty())
      root_unit_ = library_modules_.back().name;
    unit_statements_.push_back({root_unit_, {}});
    link_unit(root_unit_);
  }
  if (initializer_ >= 0) {
    // Keep the imported dispatcher as inert code for stable existing code IDs;
    // only the new entry invokes unit initializers. It belongs to this newly
    // compiled consumer, not to a shared dependency's reusable body set.
    link_unit(root_unit_).codes.push_back(initializer_);
  }

}
void Generator::declarations() {
  const auto first_new_method = methods_.size();
  const auto body = list(core_.root);
  for (const auto id : body) {
    const core::Node &item = node(id);
    if (item.tag == core::Op::Alias) {
      aliases_[item.text] = id;
    }
    if (item.tag == core::Op::Record) {
      records_[item.text] = id;
      declare_type(item.text, item.text, list(item.children[1]),
                   KlassKind::Record);
    }
    if (item.tag == core::Op::Enum)
      continue;
    if (item.tag == core::Op::Data) {
      variants_[item.text] = id;
      for (const auto ctor : list(item.children[1])) {
        declare_type(node(ctor).text, item.text, list(node(ctor).children[0]),
                     KlassKind::VariantConstructor);
      }
    }
  }
  for (const auto id : body) {
    const core::Node &item = node(id);
    if (item.tag == core::Op::Implementation || item.tag == core::Op::TraitImplementation) {
      const std::string owner = item.tag == core::Op::Implementation
                                    ? item.text
                                    : node(item.children[1]).text;
      const NodeId methods =
          item.children[item.tag == core::Op::Implementation ? 1 : 3];
      for (const auto method : list(methods)) {
        const core::Node &m = node(method);
        const int code = image_.next_code;
        declare_function("__vm_method_" + owner + "__" + m.text + "__" +
                             std::to_string(code),
                         list(m.children[0]), m.children[2], owner, method);
        methods_.push_back({owner, m.text, code, method});
      }
    }
  }
  for (std::size_t i = 0; i < runtime_types_.size(); ++i) {
    for (std::size_t m = first_new_method; m < methods_.size(); ++m) {
      const auto& method = methods_[m];
      if (method.owner == runtime_types_[i].owner) {
        image_.record_types[i].method_table.push_back(
            {static_cast<std::uint32_t>(image_.string(dispatch_name(method))), 0,
             static_cast<std::uint32_t>(method.code)});
        if (dispatch_name(method) != method.name &&
            std::count_if(methods_.begin(), methods_.end(), [&](const auto& other) {
              return other.owner == method.owner && other.name == method.name;
            }) == 1)
          image_.record_types[i].method_table.push_back(
              {static_cast<std::uint32_t>(image_.string(method.name)), 0, static_cast<std::uint32_t>(method.code)});
      }
    }
  }
  for (const auto id : body) {
    const core::Node &item = node(id);
    if (item.tag == core::Op::DeviceFunction) {
      std::string target = "";
      if (!item.children.empty()) {
        const core::Node &target_node = node(item.children[0]);
        target = target_node.text;
      }
      const int index = static_cast<int>(image_.device_kernels.size());
      image_.device_kernels.push_back(
          {item.text, target, item.text, 0, {}, {}});
      device_kernels_[item.text] = index;
    }
    if (item.tag == core::Op::Function) {
      declare_function(item.text, list(item.children[0]), item.children[2], "",
                       id, item.intrinsic);
    }
    if (item.tag == core::Op::GenericFunction) {
      // Lowering has already classified symbolic templates.
      const bool tensor_template = item.template_only;
      if (!tensor_template && node(item.children[3]).tag != core::Op::ExternalBody) {
        declare_function(item.text, list(item.children[1]), item.children[3],
                         "", id, item.intrinsic);
      }
    }
    if (item.tag == core::Op::ExternalFunction) {
      declare_extern(id);
    }
  }
  declare_device_compositions();
  declare_device_specializations();
  for (const auto id : body) {
    const core::Node &item = node(id);
    if (item.tag == core::Op::Let || item.tag == core::Op::LetTuple) {
      std::vector<std::string> names;
      if (item.tag == core::Op::Let) {
        names.push_back(item.text);
      } else {
        for (const auto name : list(item.children[1])) {
          if (node(name).text != "_") {
            names.push_back(node(name).text);
          }
        }
      }
      for (const auto &name : names) {
        const int slot =
            image_.global(name, node(item.children[0]).tag == core::Op::Mutable,
                          GlobalInitKind::Uninitialized, 0);
        globals_[name] = {true, slot, global_type(name), -1, -1};
        global_declarations_[name] = id;
      }
    }
  }
}

void Generator::declare_device_compositions() {
  const auto is_composition = [&](NodeId id, std::string &producer,
                                  std::string &consumer) {
    const core::Node &declaration = node(id);
    if (declaration.tag != core::Op::Let || declaration.children.size() < 3)
      return false;
    const core::Node &initializer = node(declaration.children[2]);
    if (initializer.tag != core::Op::Present || initializer.children.empty())
      return false;
    const core::Node &expression = node(initializer.children[0]);
    if (expression.tag != core::Op::Binary || expression.text != "GtGt" ||
        expression.children.size() != 2)
      return false;
    const core::Node &left = node(expression.children[0]);
    const core::Node &right = node(expression.children[1]);
    if (left.tag != core::Op::Variable || right.tag != core::Op::Variable ||
        !device_kernels_.count(left.text) ||
        !device_kernels_.count(right.text))
      return false;
    producer = left.text;
    consumer = right.text;
    return true;
  };

  for (std::size_t i = 0; i < core_.nodes.size(); ++i) {
    const NodeId id = static_cast<NodeId>(i);
    std::string producer;
    std::string consumer;
    if (!is_composition(id, producer, consumer))
      continue;
    const std::string name = node(id).text;
    bool used = false;
    for (const core::Node &candidate : core_.nodes) {
      if (candidate.tag != core::Op::Call || candidate.children.size() != 2)
        continue;
      const core::Node &callee = node(candidate.children[0]);
      if (callee.tag == core::Op::Variable && callee.text == name) {
        used = true;
        break;
      }
    }
    if (!used || !device_compositions_.insert(name).second)
      continue;
    const int index = static_cast<int>(image_.device_kernels.size());
    image_.device_kernels.push_back({name, "musa", name, 0, {}, {}});
    device_kernels_[name] = index;
  }
}

std::string Generator::device_specialization_name(
    NodeId id, const std::string &kernel) const {
  const core::Node &call = node(id);
  return kernel + "__dsae_" + std::to_string(call.span.line) + "_" +
         std::to_string(call.span.column);
}

void Generator::collect_device_argument_names(
    NodeId id, std::vector<std::string> &names) const {
  const core::Node &value = node(id);
  if (value.tag == core::Op::Variable) {
    if (value.text != "g" &&
        std::find(names.begin(), names.end(), value.text) == names.end())
      names.push_back(value.text);
    return;
  }
  if (value.tag == core::Op::Binary && value.text == "Div" &&
      value.children.size() == 2) {
    // At a device call site, tensor / tile is DSAE tiling. The tile operand
    // belongs to the schedule and is not a tensor ABI argument.
    collect_device_argument_names(value.children[0], names);
    return;
  }
  if (value.tag == core::Op::Call && value.children.size() == 2) {
    const core::Node &arguments = node(value.children[1]);
    if (arguments.tag == core::Op::Sequence) {
      for (const NodeId argument : arguments.children) {
        const core::Node &item = node(argument);
        if (item.tag == core::Op::Argument && !item.children.empty())
          collect_device_argument_names(item.children[0], names);
      }
    }
    return;
  }
  for (const NodeId child : value.children)
    collect_device_argument_names(child, names);
}

bool Generator::device_call_requires_specialization(NodeId id) const {
  const core::Node &call = node(id);
  if (call.tag != core::Op::Call || call.children.size() != 2)
    return false;
  const core::Node &callee = node(call.children[0]);
  std::string kernel;
  if (callee.tag == core::Op::Variable) {
    kernel = callee.text;
  } else if (callee.tag == core::Op::TypeApply &&
             !callee.children.empty() &&
             node(callee.children[0]).tag == core::Op::Variable) {
    kernel = node(callee.children[0]).text;
  }
  if (kernel.empty() || !device_kernels_.count(kernel))
    return false;
  const core::Node &arguments = node(call.children[1]);
  if (arguments.tag != core::Op::Sequence)
    return false;
  for (const NodeId argument : arguments.children) {
    const core::Node &item = node(argument);
    if (item.tag != core::Op::Argument || item.children.empty())
      continue;
    const core::Node &expression = node(item.children[0]);
    if (expression.tag == core::Op::Variable)
      continue;
    // A nested device call already has its own DeviceCall boundary. Keep the
    // existing two-launch behavior unless the user uses an explicit fusion.
    if (expression.tag == core::Op::Call && expression.children.size() == 2) {
      const core::Node &nested = node(expression.children[0]);
      if (nested.tag == core::Op::Variable && device_kernels_.count(nested.text))
        continue;
    }
    return true;
  }
  return false;
}

void Generator::declare_device_specializations() {
  for (std::size_t i = 0; i < core_.nodes.size(); ++i) {
    const NodeId id = static_cast<NodeId>(i);
    if (!device_call_requires_specialization(id))
      continue;
    const core::Node &call = node(id);
    const core::Node &callee = node(call.children[0]);
    const std::string kernel =
        callee.tag == core::Op::TypeApply
            ? node(callee.children[0]).text
            : callee.text;
    const std::string specialized = device_specialization_name(id, kernel);
    if (device_kernels_.count(specialized))
      continue;
    const int index = static_cast<int>(image_.device_kernels.size());
    image_.device_kernels.push_back(
        {specialized, "musa", specialized, 0, {}, {}});
    device_kernels_[specialized] = index;
  }
}

bool Generator::is_device_composition(NodeId id) const {
  return id >= 0 && static_cast<std::size_t>(id) < core_.nodes.size() &&
         node(id).tag == core::Op::Let &&
         device_compositions_.count(node(id).text) != 0;
}

Env Generator::globals_at(NodeId declaration) const {
  Env env = globals_;
  for (const auto &[name, ctor] : constructors_) {
    (void)ctor;
    const auto where = global_declarations_.find(name);
    if (where == global_declarations_.end() || declaration < where->second) {
      env.erase(name);
    }
  }
  return env;
}
int Generator::load(Function &fn, const Env &env, const std::string &name) {
  const auto binding = env.find(name);
  if (binding == env.end()) {
    throw Error("Unknown bytecode binding: " + name);
  }
  const int result = fn.reg();
  fn.emit(binding->second.global ? Op::LoadGlobal : Op::LoadCell,
          {result, binding->second.slot});
  if (binding->second.type > 0) fn.set_type(result, binding->second.type);
  return result;
}
void Generator::store(Function &fn, const Env &env, const std::string &name,
                      int value) {
  const auto binding = env.find(name);
  if (binding == env.end()) {
    throw Error("Unknown bytecode assignment: " + name);
  }
  fn.emit(binding->second.global ? Op::StoreGlobal : Op::StoreCell,
          {binding->second.slot, value});
}
void Generator::bind(Function &fn, Env &env, const std::string &name, int value,
                     TypeId type, bool top, int arity, NodeId source) {
  if (top) {
    env[name] = globals_.at(name);
    env[name].arity = arity;
    env[name].source = source;
    store(fn, env, name, value);
  } else {
    const int cell = fn.cell(value);
    if (type > 0) fn.set_type(cell, type, mulang_vm::ValueForm::Cell);
    env[name] = {false, cell, type, arity, source};
  }
}
void Generator::array_iterator() {
  if (constructors_.count("__builtin_ArrayIter")) {
    return;
  }
  declare_type("__builtin_ArrayIter", "__builtin_ArrayIter", {},
               KlassKind::Record);
  image_.record_types.back().field_name_sids = {
      static_cast<std::uint32_t>(image_.string("array")),
      static_cast<std::uint32_t>(image_.string("index"))};
}
int Generator::constructor_value(Function &fn, const std::string &name, TypeId signature) {
  const int ctor = constructors_.at(name);
  const int count = static_cast<int>(runtime_types_[ctor].fields.size());
  const int code = image_.next_code++;
  Function inner(image_, count);
  if (type(signature).tag != TypeTag::Func || type(signature).children.size() != static_cast<std::size_t>(count + 1))
    throw Error("Invalid checked constructor signature");
  const auto result_type = type(signature).children.back();
  inner.result_type.type = result_type;
  for (int i = 0; i < count; ++i)
    inner.input(i, type(signature).children[i]);
  const int result = inner.reg();
  std::vector<int> args{result, ctor};
  for (int i = 0; i < count; ++i) {
    args.push_back(i);
  }
  inner.emit(Op::MakeRecord, args);
  inner.set_type(result, result_type);
  inner.emit(Op::Return, {result});
  inner.finish(code, "<constructor:" + name + ">", count, 0);
  const int output = fn.reg();
  fn.emit(Op::MakeClosure, {output, code});
  fn.set_type(output, signature);
  return output;
}
int Generator::closure(Function &fn, Env env, const std::vector<NodeId> &params,
                       NodeId body, bool expr, const std::string &name,
                       TypeId signature) {
  std::vector<std::pair<std::string, Binding>> captures;
  for (const auto &binding : env) {
    if (!binding.second.global) {
      captures.push_back(binding);
    }
  }
  const int code = image_.next_code++;
  const int count = static_cast<int>(params.size());
  Function inner(image_, count + static_cast<int>(captures.size()));
  inner.result_type.type = image_.applied_type(signature, count);
  std::vector<int> operands{fn.reg(), code};
  for (std::size_t i = 0; i < captures.size(); ++i) {
    const auto captured = fn.value_type(captures[i].second.slot);
    inner.input(
        count + static_cast<int>(i),
        captures[i].second.type > 0 ? captures[i].second.type : captured.type,
        captured.form);
    operands.push_back(captures[i].second.slot);
    Binding bound = captures[i].second;
    bound.slot = count + static_cast<int>(i);
    env[captures[i].first] = bound;
  }
  for (std::size_t i = 0; i < params.size(); ++i) {
    const core::Node &param = node(params[i]);
    TypeId param_type = 0;
    if (type(signature).tag == TypeTag::Func &&
        i + 1 < type(signature).children.size()) {
      param_type = type(signature).children[i];
    }
    if (param_type <= 0) throw Error("Missing checked lambda parameter type");
    inner.input(static_cast<int>(i), param_type);
    env[param.text] = {false, inner.cell(static_cast<int>(i)), param_type, -1,
                       -1};
  }
  if (expr) {
    inner.emit(Op::Return, {expression(inner, env, body)});
  } else {
    block(inner, env, body);
  }
  inner.finish(code, name, count, static_cast<int>(captures.size()));
  fn.emit(Op::MakeClosure, operands);
  return operands[0];
}
int Generator::type_arity(TypeId id) const {
  const Type &item = type(id);
  if (item.tag != TypeTag::Func) {
    return -1;
  }
  if (item.children.size() == 1) {
    return 0;
  }
  const int tail = type_arity(item.children.back());
  return static_cast<int>(item.children.size()) - 1 + std::max(0, tail);
}
bool Generator::proven_arity(NodeId id, const Env &env) {
  const core::Node &item = node(id);
  if (item.tag == core::Op::Lambda || item.tag == core::Op::ZeroLambda) {
    return true;
  }
  if (item.tag == core::Op::TypeApply) {
    return proven_arity(item.children[0], env);
  }
  if (item.tag == core::Op::Variable) {
    const auto binding = env.find(item.text);
    return binding != env.end() ? binding->second.arity >= 0
                                : constructors_.count(item.text) > 0;
  }
  if (item.tag == core::Op::Member) {
    for (const auto& checked : core_.members)
      if (checked.site == id && checked.owner == typ(item.children[0], env) && checked.name == item.text)
        return checked.field_index < 0 && checked.parameter_count >= 0;
    throw Error("Missing checked member arity");
  }
  return false;
}
int Generator::arity(NodeId id, const Env &env) {
  const core::Node &item = node(id);
  if (item.tag == core::Op::Lambda) {
    return 1;
  }
  if (item.tag == core::Op::ZeroLambda) {
    return 0;
  }
  if (item.tag == core::Op::TypeApply) {
    return arity(item.children[0], env);
  }
  if (item.tag == core::Op::Variable) {
    const auto binding = env.find(item.text);
    if (binding != env.end() && binding->second.arity >= 0) {
      return binding->second.arity;
    }
    const auto ctor = constructors_.find(item.text);
    if (ctor != constructors_.end() && binding == env.end()) {
      return static_cast<int>(runtime_types_[ctor->second].fields.size());
    }
  }
  if (item.tag == core::Op::Member) {
    Site site(active_site_, id);
    const auto& checked = member(typ(item.children[0], env), item.text);
    return checked.parameter_count;
  }
  return type_arity(typ(id, env));
}
int Generator::apply(Function &fn, int callee, const std::vector<int> &args,
                     int arity, int bound) {
  if (arity < 0 || arity == static_cast<int>(args.size())) {
    return fn.call(callee, args);
  }
  if (arity > static_cast<int>(args.size())) {
    const int remaining = arity - static_cast<int>(args.size());
    const int code = image_.next_code++;
    Function inner(image_, arity + 1);
    const auto callee_type = fn.value_type(callee).type;
    const auto signature = image_.type(callee_type);
    for (int i = 0; i < remaining; ++i) {
      const auto index = args.size() + static_cast<std::size_t>(i);
      inner.input(i, signature.tag == TypeTag::Func &&
                             index + 1 < signature.children.size()
                         ? signature.children[index]
                         : 0);
    }
    inner.input(remaining, callee_type, mulang_vm::ValueForm::Cell);
    for (std::size_t i = 0; i < args.size(); ++i)
      inner.input(remaining + 1 + static_cast<int>(i),
                  fn.value_type(args[i]).type, mulang_vm::ValueForm::Cell);
    inner.result_type.type = image_.applied_type(callee_type, arity);
    const int target = inner.reg();
    inner.emit(Op::LoadCell, {target, remaining});
    std::vector<int> values;
    for (std::size_t i = 0; i < args.size(); ++i) {
      const int reg = inner.reg();
      inner.emit(Op::LoadCell, {reg, remaining + 1 + static_cast<int>(i)});
      values.push_back(reg);
    }
    for (int i = 0; i < remaining; ++i) {
      values.push_back(i);
    }
    inner.emit(Op::Return, {inner.call(target, values)});
    inner.finish(code, "<partial_" + std::to_string(code) + ">", remaining,
                 static_cast<int>(args.size()) + 1);
    std::vector<int> captures{fn.reg(), code, fn.cell(callee)};
    for (const int arg : args) {
      captures.push_back(fn.cell(arg));
    }
    fn.emit(Op::MakeClosure, captures);
    fn.set_type(captures[0],
                image_.applied_type(fn.value_type(callee).type,
                                    static_cast<int>(args.size())));
    return captures[0];
  }
  if (arity == 0) {
    throw Error("Nonempty application cannot cross a zero-argument boundary");
  }
  const std::vector<int> prefix(args.begin(), args.begin() + arity),
      suffix(args.begin() + arity, args.end());
  return dynamic_apply(fn, fn.call(callee, prefix), suffix, bound - arity);
}
int Generator::dynamic_apply(Function &fn, int callee,
                             const std::vector<int> &args, int bound) {
  if (args.empty()) {
    return fn.call(callee, {});
  }
  int current = callee;
  for (std::size_t i = 0; i < args.size(); ++i) {
    const int maximum = bound - static_cast<int>(i);
    if (maximum <= 1) {
      current = fn.call(current, {args[i]});
      continue;
    }
    const int result = fn.reg(), end = fn.label();
    const int count = fn.call(
        bind_method(fn, current, "__arity__", image_.function_type({}, 1)), {});
    for (int arity = 1; arity <= maximum; ++arity) {
      const int next = fn.label(), expected = fn.integer(arity),
                condition = fn.reg();
      fn.emit(Op::Cmp, {5, condition, count, expected});
      fn.emit(Op::JmpIfFalse, {condition, next});
      const int value = apply(fn, current, {args[i]}, arity, arity);
      fn.emit(Op::Mov, {result, value});
      fn.emit(Op::Jmp, {end});
      fn.mark(next);
    }
    fn.emit(Op::Mov, {result, fn.call(current, {args[i]})});
    fn.mark(end);
    current = result;
  }
  return current;
}
int Generator::call_expression(Function &fn, Env &env, NodeId callee,
                               const std::vector<NodeId> &args) {
  const auto call = core_.calls.find(active_site_);
  if (call == core_.calls.end()) throw Error("Missing checked call");
  const TypeId callee_type = call->second.callee;
  const auto kind = type(callee_type).tag;
  const bool object = kind == TypeTag::Record || kind == TypeTag::Variant ||
                      kind == TypeTag::Trait || kind == TypeTag::EnumDomain ||
                      kind == TypeTag::EnumValue;
  int current = expression(fn, env, callee);
  int physical = -1;
  TypeId callable_type = callee_type;
  if (object) {
    const auto& target = member(callee_type, "apply");
    if (target.field_index >= 0) {
      const int field = fn.reg();
      fn.emit(Op::LoadField, {field, current, target.field_index});
      fn.set_type(field, target.type);
      current = field;
    } else {
      current = bind_method(fn, current, target.dispatch, target.type);
      physical = target.parameter_count;
    }
    callable_type = target.type;
    fn.set_type(current, callable_type);
  }
  if (args.empty()) {
    return fn.call(current, {});
  }
  const int bound = type_arity(callable_type);
  std::size_t position = 0;
  if (physical >= 0 || (!object && proven_arity(callee, env))) {
    const int count = physical >= 0 ? physical : arity(callee, env);
    const auto prefix =
        std::min(args.size(), static_cast<std::size_t>(std::max(0, count)));
    if (prefix > 0) {
      std::vector<int> values;
      for (std::size_t i = 0; i < prefix; ++i) {
        values.push_back(expression(fn, env, node(args[i]).children[0]));
      }
      current = apply(fn, current, values, count, bound);
      position = prefix;
    }
  }
  for (; position < args.size(); ++position) {
    const int value = expression(fn, env, node(args[position]).children[0]);
    current =
        dynamic_apply(fn, current, {value}, bound - static_cast<int>(position));
  }
  return current;
}
bool Generator::overload(TypeId owner, const std::string &name) const {
  const auto found = std::any_of(core_.members.begin(), core_.members.end(), [&](const auto& member) {
    return member.site == active_site_ && member.owner == owner && member.name == name && member.field_index < 0;
  });
  if (!found && (type(owner).tag == TypeTag::Record || type(owner).tag == TypeTag::Variant || type(owner).tag == TypeTag::Trait))
    throw Error("Missing checked overload: " + name);
  return found;
}
std::string binary_method(const std::string &op) {
  const std::map<std::string, std::string> names{
      {"Add", "__add__"},     {"Sub", "__sub__"},    {"Mul", "__mul__"},
      {"Div", "__div__"},     {"Mod", "__mod__"},    {"BitAnd", "__and__"},
      {"BitOr", "__or__"},    {"BitXor", "__xor__"}, {"Shl", "__lshift__"},
      {"GtGt", "__rshift__"}, {"Lt", "__lt__"},      {"Le", "__le__"},
      {"Gt", "__gt__"},       {"Ge", "__ge__"},      {"Eq", "__eq__"},
      {"Ne", "__ne__"}};
  const auto found = names.find(op);
  return found == names.end() ? "" : found->second;
}
int Generator::binary(Function &fn, const std::string &op, int left, int right,
                      TypeId type) {
  const std::string method = binary_method(op);
  if (!method.empty() && overload(type, method)) {
    return fn.call(checked_method(fn, left, member(type, method)), {right});
  }
  const int result = fn.reg();
  const std::map<std::string, int> comparisons{{"Lt", 1}, {"Le", 2}, {"Gt", 3},
                                               {"Ge", 4}, {"Eq", 5}, {"Ne", 6}};
  const auto comparison = comparisons.find(op);
  if (comparison != comparisons.end()) {
    fn.emit(Op::Cmp, {comparison->second, result, left, right});
    return result;
  }
  Op opcode;
  if (op == "Add") {
    opcode = type == 2   ? Op::AddF
             : type == 3 ? Op::AddD
             : type == 5 ? Op::AddS
             : type == 0 ? Op::AddAny
                         : Op::AddI;
  } else if (op == "Sub") {
    opcode = type == 2 ? Op::SubF : type == 3 ? Op::SubD : Op::SubI;
  } else if (op == "Mul") {
    opcode = type == 2   ? Op::MulF
             : type == 3 ? Op::MulD
             : type == 0 ? Op::MulAny
                         : Op::MulI;
  } else if (op == "Div") {
    opcode = type == 2 ? Op::DivF : type == 3 ? Op::DivD : Op::DivI;
  } else if (op == "Mod") {
    opcode = type == 5 ? Op::FormatString : Op::ModI;
  } else if (op == "BitAnd") {
    opcode = Op::BitAndI;
  } else if (op == "BitOr") {
    opcode = Op::BitOrI;
  } else if (op == "BitXor") {
    opcode = Op::BitXorI;
  } else if (op == "Shl") {
    opcode = Op::ShlI;
  } else if (op == "GtGt") {
    opcode = Op::ShrI;
  } else {
    throw Error("Unsupported binary operator: " + op);
  }
  fn.emit(opcode, {result, left, right});
  return result;
}

#define EXPR(name)                                                \
  int Generator::visit([[maybe_unused]] core::View<core::Op::name> view, \
                       [[maybe_unused]] Function &fn,             \
                       [[maybe_unused]] Env &env)
EXPR(Int) { return fn.integer(std::stoll(view.node.text)); }
EXPR(Float) {
  return fn.load_constant(
      image_.constant(ConstTag::Float32, std::stof(view.node.text)));
}
EXPR(Double) {
  return fn.load_constant(
      image_.constant(ConstTag::Float64, std::stod(view.node.text)));
}
EXPR(String) { return fn.load_constant(image_.text(view.node.text)); }
EXPR(Bool) {
  const int result = fn.reg();
  fn.emit(view.node.text == "true" ? Op::LoadTrue : Op::LoadFalse, {result});
  return result;
}
EXPR(Unit) { return fn.unit(); }
EXPR(Variable) {
  if (!env.count(view.node.text) && constructors_.count(view.node.text)) {
    return constructor_value(fn, view.node.text, typ(view.id, env));
  }
  return load(fn, env, view.node.text);
}
EXPR(Call) {
  if (!core_.calls.count(view.id)) throw Error("Missing checked call");
  const auto &c = view.node.children;
  const auto& call = core_.calls.at(view.id);
  const auto &args = list(c[1]);
  const core::Node &callee = node(c[0]);
  std::string name = callee.text;
  if (callee.tag == core::Op::TypeApply) {
    name = node(callee.children[0]).text;
  }
  if (callee.tag == core::Op::Variable) {
    const std::string lookup = device_call_requires_specialization(view.id)
                                   ? device_specialization_name(view.id, name)
                                   : name;
    const auto device = device_kernels_.find(lookup);
    if (device != device_kernels_.end()) {
      std::vector<int> values;
      if (lookup != name) {
        std::vector<std::string> names;
        for (const auto arg : args) {
          const auto &item = node(arg);
          if (item.tag == core::Op::Argument && !item.children.empty())
            collect_device_argument_names(item.children[0], names);
        }
        values.reserve(names.size());
        for (const auto &argument : names)
          values.push_back(load(fn, env, argument));
      } else {
        values.reserve(args.size());
        for (const auto arg : args)
          values.push_back(expression(fn, env, node(arg).children[0]));
      }
      return fn.device_call(device->second, values, typ(view.id, env));
    }
  }
  if (call.kind == CallKind::NumericCast) {
    const int value = expression(fn, env, node(args.at(0)).children[0]),
              result = fn.reg();
    fn.emit(type(call.result).tag == TypeTag::Int ? Op::CvtInt
            : type(call.result).tag == TypeTag::Float ? Op::CvtFloat
                                 : Op::CvtDouble,
            {result, value});
    return result;
  }
  return call_expression(fn, env, c[0], args);
}
EXPR(Construct) {
  const auto& call = core_.calls.at(view.id);
  const auto& args = list(view.node.children[0]);
  const auto ctor = constructors_.find(node(call.target).text);
  if (ctor == constructors_.end()) throw Error("Missing checked constructor runtime layout");
  const auto& fields = runtime_types_[ctor->second].fields;
  std::vector<int> evaluated;
  for (const auto arg : args)
    evaluated.push_back(expression(fn, env, node(arg).children[0]));
  std::vector<int> operands{fn.reg(), ctor->second};
  if (call.argument_order.size() != fields.size())
    throw Error("Missing checked constructor argument order");
  for (const auto index : call.argument_order) {
    if (index < 0 || static_cast<std::size_t>(index) >= evaluated.size())
      throw Error("Invalid checked constructor argument order");
    operands.push_back(evaluated[index]);
  }
  fn.emit(Op::MakeRecord, operands);
  return operands[0];
}
EXPR(TypeApply) { return expression(fn, env, view.node.children[0]); }
EXPR(Index) {
  const auto &c = view.node.children;
  if (type(typ(c[0], env)).tag != TypeTag::Array) {
    return expression(fn, env, c[0]);
  }
  const auto &indices = list(c[1]);
  if (indices.size() != 1) {
    throw Error("Array access requires one index");
  }
  const int base = expression(fn, env, c[0]),
            offset = expression(fn, env, indices[0]), result = fn.reg();
  fn.emit(Op::ArrayGet, {result, base, offset});
  return result;
}
int Generator::checked_method(Function& fn, int value,
                              const CheckedMember& checked) {
  if (checked.union_dispatch >= 0)
    return union_method(fn, value, checked.union_dispatch);
  if (checked.dispatch.compare(0, 7, "@trait:") == 0 &&
      type(checked.owner).tag != TypeTag::Trait &&
      type(checked.owner).tag != TypeTag::TypeParam) {
    const auto method =
        std::find_if(methods_.begin(), methods_.end(), [&](const auto& m) {
          return m.node == checked.declaration &&
                 m.owner == type(checked.owner).text;
        });
    if (method == methods_.end())
      throw Error("Missing statically resolved trait implementation");
    const auto result = fn.reg();
    fn.emit(Op::MakeClosure, {result, method->code, fn.cell(value)});
    fn.set_type(result, checked.type);
    return result;
  }
  return bind_method(fn, value, checked.dispatch, checked.type);
}

int Generator::union_method(Function& fn, int receiver, int index) {
  if (index < 0 ||
      static_cast<std::size_t>(index) >= core_.union_dispatches.size())
    throw Error("Missing checked union dispatch");
  const auto dispatch = core_.union_dispatches[index];
  const auto signature = type(dispatch.signature);
  if (dispatch.name == "iter" &&
      std::any_of(dispatch.cases.begin(), dispatch.cases.end(),
                  [&](const auto& entry) {
                    return type(entry.method.owner).tag == TypeTag::Array;
                  }))
    array_iterator();
  const int count = dispatch.parameter_count;
  int code;
  const auto existing = union_method_codes_.find(index);
  if (existing != union_method_codes_.end())
    code = existing->second;
  else {
    code = image_.next_code++;
    union_method_codes_[index] = code;
    Function inner(image_, count + 1);
    inner.result_type.type = image_.applied_type(dispatch.signature, count);
    for (int i = 0; i < count; ++i) inner.input(i, signature.children[i]);
    inner.input(count, dispatch.owner, mulang_vm::ValueForm::Cell);
    const int self = inner.reg();
    inner.emit(Op::LoadCell, {self, count});
    if (dispatch.identity_only) {
      const int result = inner.reg();
      inner.emit(Op::Cmp, {dispatch.name == "__eq__" ? 5 : 6, result, self, 0});
      inner.emit(Op::Return, {result});
    } else if (dispatch.shared_dispatch) {
      const auto method =
          bind_method(inner, self, dispatch.cases.front().method.dispatch,
                      dispatch.signature);
      std::vector<int> arguments;
      for (int i = 0; i < count; ++i) arguments.push_back(i);
      inner.emit(Op::Return, {inner.call(method, arguments)});
    } else {
      const int mismatch = inner.label();
      for (const auto& entry : dispatch.cases) {
        const auto& method = entry.method;
        const int next = inner.label();
        pattern_test(inner, self, method.owner, next);
        std::vector<int> arguments;
        for (int i = 0; i < count; ++i) {
          if (dispatch.self_parameters[i]) {
            pattern_test(inner, i, method.owner, mismatch);
            const auto narrowed = inner.reg();
            inner.emit(Op::Mov, {narrowed, i});
            inner.set_type(narrowed, method.owner);
            arguments.push_back(narrowed);
          } else
            arguments.push_back(i);
        }
        const int narrowed_self = inner.reg();
        inner.emit(Op::Mov, {narrowed_self, self});
        inner.set_type(narrowed_self, method.owner);
        int result;
        if (entry.builtin) {
          result = inner.reg();
          inner.emit(Op::Cmp, {dispatch.name == "__eq__" ? 5 : 6, result,
                               narrowed_self, arguments.at(0)});
        } else {
          const auto method_value =
              checked_method(inner, narrowed_self, method);
          result = inner.call(method_value, arguments);
        }
        if (dispatch.self_result) {
          const auto widened = inner.reg();
          inner.emit(Op::Mov, {widened, result});
          inner.set_type(widened, dispatch.owner);
          result = widened;
        }
        inner.emit(Op::Return, {result});
        inner.mark(next);
      }
      image_.minor = std::max(image_.minor, 8);
      inner.emit(
          Op::Fail,
          {image_.string("Union receiver does not match checked members: " +
                         dispatch.name)});
      inner.mark(mismatch);
      if (dispatch.equality) {
        const auto result = inner.reg();
        inner.emit(dispatch.name == "__eq__" ? Op::LoadFalse : Op::LoadTrue,
                   {result});
        inner.emit(Op::Return, {result});
      } else
        inner.emit(Op::Fail,
                   {image_.string(
                       "Union Self argument has a different runtime member: " +
                       dispatch.name)});
    }
    inner.finish(code, "<union." + dispatch.name + ">", count, 1);
  }
  const int result = fn.reg();
  const int captured = fn.cell(receiver);
  fn.emit(Op::MakeClosure, {result, code, captured});
  fn.set_type(result, dispatch.signature);
  return result;
}

EXPR(Member) {
  const auto base = view.node.children[0];
  const TypeId owner = typ(base, env);
  const int value = expression(fn, env, base);
  const auto& checked = member(owner, view.node.text);
  const int offset = checked.field_index;
  if (offset >= 0) {
    const int result = fn.reg();
    fn.emit(Op::LoadField, {result, value, offset});
    return result;
  }
  if (type(owner).tag == TypeTag::Func && view.node.text == "apply") {
    return value;
  }
  if (type(owner).tag == TypeTag::Array && view.node.text == "iter") {
    array_iterator();
  }
  return checked_method(fn, value, checked);
}
EXPR(Unary) {
  const auto operand = view.node.children[0];
  const int value = expression(fn, env, operand), result = fn.reg();
  const auto type_id = typ(operand, env);
  if (view.node.text == "BitNot") {
    if (overload(type_id, "__invert__")) {
      return fn.call(bind_method(fn, value,
                                 member(type_id, "__invert__").dispatch,
                                 member(type_id, "__invert__").type),
                     {});
    }
    fn.emit(Op::BitNotI, {result, value});
    return result;
  }
  if (view.node.text == "Not") {
    const int zero = fn.reg();
    fn.emit(Op::LoadFalse, {zero});
    fn.emit(Op::Cmp, {5, result, value, zero});
    return result;
  }
  int zero;
  if (type_id == 2) {
    zero = fn.load_constant(image_.constant(ConstTag::Float32, 0.0f));
  } else if (type_id == 3) {
    zero = fn.load_constant(image_.constant(ConstTag::Float64, 0.0));
  } else {
    zero = fn.integer(0);
  }
  fn.emit(type_id == 2   ? Op::SubF
          : type_id == 3 ? Op::SubD
                         : Op::SubI,
          {result, zero, value});
  return result;
}
EXPR(Binary) {
  const auto &c = view.node.children;
  const std::string &op = view.node.text;
  if (op == "And" || op == "Or") {
    const int left = expression(fn, env, c[0]), result = fn.reg(),
              branch = fn.label(), end = fn.label();
    fn.emit(Op::Mov, {result, left});
    fn.emit(Op::JmpIfFalse, {left, branch});
    if (op == "Or") {
      fn.emit(Op::Jmp, {end});
      fn.mark(branch);
    }
    fn.emit(Op::Mov, {result, expression(fn, env, c[1])});
    if (op == "And") {
      fn.mark(branch);
    }
    fn.mark(end);
    return result;
  }
  if (op == "Pipe") {
    const int left = expression(fn, env, c[0]),
              callee = expression(fn, env, c[1]);
    return proven_arity(c[1], env)
               ? apply(fn, callee, {left}, arity(c[1], env),
                       type_arity(typ(c[1], env)))
               : dynamic_apply(fn, callee, {left}, type_arity(typ(c[1], env)));
  }
  const int left = expression(fn, env, c[0]);
  const auto operand_type = typ(c[0], env);
  // Bind an overloaded receiver before evaluating the right operand.
  const auto method = binary_method(op);
  if (!method.empty() && overload(operand_type, method)) {
    const int target = checked_method(fn, left, member(operand_type, method));
    const int right = expression(fn, env, c[1]);
    return fn.call(target, {right});
  }
  const int right = expression(fn, env, c[1]);
  if (op == "GtGt" && type(operand_type).tag == TypeTag::Func) {
    const int code = image_.next_code++;
    Function inner(image_, 3);
    const auto signature = type(typ(view.id, env));
    inner.input(0,
                signature.tag == TypeTag::Func && signature.children.size() > 1
                    ? signature.children.front()
                    : 0);
    inner.input(1, operand_type, mulang_vm::ValueForm::Cell);
    inner.input(2, typ(c[1], env), mulang_vm::ValueForm::Cell);
    inner.result_type.type = image_.applied_type(typ(view.id, env), 1);
    const int first = inner.reg(), second = inner.reg();
    inner.emit(Op::LoadCell, {first, 1});
    inner.emit(Op::LoadCell, {second, 2});
    const int value =
        dynamic_apply(inner, first, {0}, type_arity(operand_type));
    inner.emit(Op::Return, {dynamic_apply(inner, second, {value},
                                          type_arity(typ(c[1], env)))});
    inner.finish(code, "<compose>", 1, 2);
    const int result = fn.reg();
    const int a = fn.cell(left), b = fn.cell(right);
    fn.emit(Op::MakeClosure, {result, code, a, b});
    return result;
  }
  return binary(fn, op, left, right, operand_type);
}
EXPR(Select) {
  const auto &c = view.node.children;
  const int condition = expression(fn, env, c[0]);
  const int result = fn.reg(), otherwise = fn.label(), end = fn.label();
  fn.emit(Op::JmpIfFalse, {condition, otherwise});
  fn.emit(Op::Mov, {result, expression(fn, env, c[1])});
  fn.emit(Op::Jmp, {end});
  fn.mark(otherwise);
  fn.emit(Op::Mov, {result, expression(fn, env, c[2])});
  fn.mark(end);
  return result;
}
EXPR(Array) {
  std::vector<int> values{0};
  for (const auto child : list(view.node.children[0])) {
    values.push_back(expression(fn, env, child));
  }
  values[0] = fn.reg();
  fn.emit(Op::MakeArray, values);
  return values[0];
}
EXPR(Tuple) {
  std::vector<int> values{0};
  for (const auto child : list(view.node.children[0])) {
    values.push_back(expression(fn, env, child));
  }
  values[0] = fn.reg();
  fn.emit(Op::MakeTuple, values);
  return values[0];
}
EXPR(NewArray) {
  const auto &c = view.node.children;
  const int size = expression(fn, env, c[1]), result = fn.reg();
  const core::Node &initial = node(c[2]);
  if (initial.tag == core::Op::Absent) {
    const TypeId element = type(typ(view.id, env)).children.at(0);
    int kind = 0;
    if (element == 1) {
      kind = 1;
    }
    if (element == 4) {
      kind = 2;
    }
    if (element == 5) {
      kind = 3;
    }
    if (element == 6) {
      kind = 4;
    }
    if (type(element).tag == TypeTag::Array) {
      kind = 5;
    }
    if (element == 2) {
      kind = 6;
    }
    if (element == 3) {
      kind = 7;
    }
    if (kind == 0) {
      throw Error("Array element requires an initializer");
    }
    fn.emit(Op::NewArray, {result, size, kind});
    return result;
  }
  fn.emit(Op::NewArray, {result, size, 4});
  const int index = fn.integer(0), one = fn.integer(1), condition = fn.reg(),
            start = fn.label(), end = fn.label();
  fn.mark(start);
  fn.emit(Op::Cmp, {1, condition, index, size});
  fn.emit(Op::JmpIfFalse, {condition, end});
  const int value = expression(fn, env, initial.children[0]);
  fn.emit(Op::ArraySet, {result, index, value});
  fn.emit(Op::AddI, {index, index, one});
  fn.emit(Op::Jmp, {start});
  fn.mark(end);
  return result;
}
EXPR(Lambda) {
  return closure(fn, env, {view.node.children[0]}, view.node.children[1], true,
                 "<lambda>", typ(view.id, env));
}
EXPR(ZeroLambda) {
  return closure(fn, env, {}, view.node.children[0], true, "<lambda0>",
                 typ(view.id, env));
}
EXPR(MatchValue) { return match(fn, env, view.node, true); }
EXPR(TensorIntrinsic) {
  const auto &c = view.node.children;
  const TypeId id = declaration_type(c[0]);
  const auto dimensions = type(id).children;
  if (type(id).tag != TypeTag::Tensor || dimensions.empty()) {
    throw Error("Tensor intrinsic requires a resolved Tensor type");
  }
  const int mode = std::stoi(view.node.text);
  std::vector<int> inputs;
  for (const auto input : list(c[1])) {
    inputs.push_back(expression(fn, env, input));
  }
  std::vector<int> shape{fn.reg()};
  bool dynamic = false;
  for (std::size_t i = 1; i < dimensions.size(); ++i) {
    if (type(dimensions[i]).tag == TypeTag::ConstInt) {
      shape.push_back(fn.integer(std::stoll(type(dimensions[i]).text)));
    } else {
      dynamic = true;
      shape.push_back(fn.integer(-1));
    }
  }
  fn.emit(Op::MakeArray, shape);
  fn.set_type(shape[0], image_.array_type(1));
  const int actual = dynamic || mode == 9 ? inputs.back() : shape[0];
  const auto dtype_name = type(dimensions[0]).text;
  const auto separator = dtype_name.rfind("::") != std::string::npos
                             ? dtype_name.rfind("::")
                             : dtype_name.rfind("__");
  const int tag = fn.load_constant(image_.text(
      separator == std::string::npos ? dtype_name
                                     : dtype_name.substr(separator + 2)));
  const int input = mode >= 2 && mode != 9 ? inputs.at(0) : fn.unit();
  const int result = fn.reg();
  fn.emit(Op::NewTensor,
          {result, tag, actual, shape[0], input, mode == 9 ? 0 : mode});
  image_.minor = std::max(image_.minor, 1);
  return result;
}
#undef EXPR

void Generator::block(Function &fn, Env env, NodeId id, bool top) {
  for (const auto child : list(id)) {
    statement(fn, env, child, top);
  }
}
#define STMT(name)                                                 \
  void Generator::visit([[maybe_unused]] core::View<core::Op::name> view, \
                        [[maybe_unused]] Function &fn,             \
                        [[maybe_unused]] Env &env, [[maybe_unused]] bool top)
STMT(Let) {
  const auto &c = view.node.children;
  const core::Node &initial = node(c[2]);
  const TypeId type_id = declaration_type(view.id);
  if (is_device_composition(view.id)) {
    // A device composition is a compile-time kernel descriptor. Its value is
    // never materialized as a host closure; calls are recognized directly in
    // EXPR(Call) and become DeviceCall instructions for the fused artifact.
    if (top) {
      env[view.node.text] = globals_.at(view.node.text);
    } else {
      const int cell = fn.reg();
      fn.emit(Op::AllocCell, {cell});
      fn.set_type(cell, type_id, mulang_vm::ValueForm::Cell);
      env[view.node.text] = {false, cell, type_id, 1, view.id};
    }
    return;
  }
  if (initial.tag != core::Op::Present) {
    if (top) {
      env[view.node.text] = globals_.at(view.node.text);
    } else {
      const int cell = fn.reg();
      fn.emit(Op::AllocCell, {cell});
      fn.set_type(cell, type_id, mulang_vm::ValueForm::Cell);
      env[view.node.text] = {false, cell, type_id, -1, -1};
    }
    return;
  }
  const int value = expression(fn, env, initial.children[0]);
  int physical = -1;
  if (node(c[0]).tag == core::Op::Immutable &&
      proven_arity(initial.children[0], env)) {
    physical = arity(initial.children[0], env);
  }
  bind(fn, env, view.node.text, value, type_id, top, physical);
}
STMT(LetTuple) {
  const auto &c = view.node.children;
  const auto value_id = node(c[2]).children[0];
  const auto type_id = typ(value_id, env);
  const int value = expression(fn, env, value_id);
  const auto items = list(c[1]);
  const auto types = type(type_id).children;
  image_.minor = std::max(image_.minor, 3);
  for (std::size_t i = 0; i < items.size(); ++i) {
    const auto &name = node(items[i]).text;
    if (name == "_") {
      continue;
    }
    const int item = fn.reg();
    fn.emit(Op::LoadField, {item, value, static_cast<int>(i)});
    fn.set_type(item, types.at(i));
    bind(fn, env, name, item, types.at(i), top);
  }
}
STMT(Assign) {
  const int value = expression(fn, env, view.node.children[0]);
  store(fn, env, view.node.text, value);
}
STMT(Evaluate) { expression(fn, env, view.node.children[0]); }
STMT(Print) {
  fn.emit(Op::Print, {expression(fn, env, view.node.children[0])});
}
STMT(Return) {
  fn.emit(Op::Return, {expression(fn, env, view.node.children[0])});
}
STMT(If) {
  const auto &c = view.node.children;
  const int otherwise = fn.label(), end = fn.label();
  const int condition = expression(fn, env, c[0]);
  fn.emit(Op::JmpIfFalse, {condition, otherwise});
  block(fn, env, c[1]);
  fn.emit(Op::Jmp, {end});
  fn.mark(otherwise);
  if (node(c[2]).tag == core::Op::Present) {
    block(fn, env, node(c[2]).children[0]);
  }
  fn.mark(end);
}
STMT(While) {
  const auto &c = view.node.children;
  const int start = fn.label(), end = fn.label();
  const int old_break = fn.break_label, old_continue = fn.continue_label;
  fn.mark(start);
  fn.emit(Op::JmpIfFalse, {expression(fn, env, c[0]), end});
  fn.break_label = end;
  fn.continue_label = start;
  block(fn, env, c[1]);
  fn.emit(Op::Jmp, {start});
  fn.mark(end);
  fn.break_label = old_break;
  fn.continue_label = old_continue;
}
STMT(For) {
  const auto &c = view.node.children;
  const core::Node &iterable = node(c[0]);
  Env scope = env;
  const int start = fn.label(), advance = fn.label(), end = fn.label();
  const int old_break = fn.break_label, old_continue = fn.continue_label;
  fn.break_label = end;
  fn.continue_label = advance;
  if (iterable.tag == core::Op::Range) {
    const auto &parts = iterable.children;
    const int first = expression(fn, env, parts[0]),
              stop = expression(fn, env, parts[1]);
    const int step = node(parts[2]).tag == core::Op::Present
                         ? expression(fn, env, node(parts[2]).children[0])
                         : fn.integer(1);
    const int loop = fn.reg(), zero = fn.integer(0), positive = fn.reg(),
              condition = fn.reg(), negative = fn.label(), ready = fn.label();
    fn.emit(Op::Mov, {loop, first});
    fn.mark(start);
    fn.emit(Op::Cmp, {1, positive, zero, step});
    fn.emit(Op::JmpIfFalse, {positive, negative});
    fn.emit(Op::Cmp, {1, condition, loop, stop});
    fn.emit(Op::Jmp, {ready});
    fn.mark(negative);
    fn.emit(Op::Cmp, {1, condition, stop, loop});
    fn.mark(ready);
    fn.emit(Op::JmpIfFalse, {condition, end});
    bind(fn, scope, view.node.text, loop, 1, false);
    block(fn, scope, c[1]);
    fn.mark(advance);
    fn.emit(Op::AddI, {loop, loop, step});
    fn.emit(Op::Jmp, {start});
  } else {
    const auto expr = iterable.children[0];
    const auto iterable_type = typ(expr, env);
    const int value = expression(fn, env, expr);
    if (type(iterable_type).tag == TypeTag::Array) {
      array_iterator();
    }
    const int iterator =
        fn.call(checked_method(fn, value, member(iterable_type, "iter")), {});
    fn.mark(start);
    fn.emit(Op::JmpIfFalse, {fn.call(bind_method(fn, iterator, "has_next",
                                                 image_.function_type({}, 4)),
                                     {}),
                             end});
    const int item =
        fn.call(bind_method(fn, iterator, "next",
                            image_.function_type(
                                {}, core_.iterations.at(view.id).element)),
                {});
    const auto checked_loop = core_.iterations.find(view.id);
    if (checked_loop == core_.iterations.end()) throw Error("Missing checked iteration");
    const TypeId item_type = checked_loop->second.element;
    fn.set_type(iterator, checked_loop->second.iterator);
    fn.set_type(item, item_type);
    bind(fn, scope, view.node.text, item, item_type, false);
    block(fn, scope, c[1]);
    fn.mark(advance);
    fn.emit(Op::Jmp, {start});
  }
  fn.mark(end);
  fn.break_label = old_break;
  fn.continue_label = old_continue;
}
STMT(Break) { fn.emit(Op::Jmp, {fn.break_label}); }
STMT(Continue) { fn.emit(Op::Jmp, {fn.continue_label}); }
STMT(StoreField) {
  const auto &c = view.node.children;
  const int offset = member(typ(c[0], env), view.node.text).field_index;
  if (offset < 0) {
    throw Error("Unknown field assignment: " + view.node.text);
  }
  const int receiver = expression(fn, env, c[0]),
            value = expression(fn, env, c[1]);
  fn.emit(Op::StoreField, {receiver, offset, value});
}
STMT(StoreIndex) {
  const auto &c = view.node.children;
  const auto owner = typ(c[0], env);
  const int receiver = expression(fn, env, c[0]);
  const int target =
      overload(owner, "__setitem__")
          ? bind_method(fn, receiver, member(owner, "__setitem__").dispatch,
                        member(owner, "__setitem__").type)
          : -1;
  const int index = expression(fn, env, c[1]),
            value = expression(fn, env, c[2]);
  if (target >= 0) {
    fn.call(target, {index, value});
  } else {
    fn.emit(Op::ArraySet, {receiver, index, value});
  }
}
STMT(Update) {
  const auto &c = view.node.children;
  const core::Node &target = node(c[0]);
  const auto owner = typ(c[0], env);
  int receiver = -1, offset = -1, old = -1;
  if (target.tag == core::Op::Variable) {
    old = load(fn, env, target.text);
  } else if (target.tag == core::Op::Member) {
    receiver = expression(fn, env, target.children[0]);
    // The target was itself checked as a field expression.
    Site site(active_site_, c[0]);
    offset = member(typ(target.children[0], env), target.text).field_index;
    if (offset < 0) {
      throw Error("Unknown compound field assignment");
    }
    old = fn.reg();
    fn.emit(Op::LoadField, {old, receiver, offset});
    fn.set_type(old, owner);
  } else if (target.tag == core::Op::Index) {
    receiver = expression(fn, env, target.children[0]);
    offset = expression(fn, env, list(target.children[1]).at(0));
    old = fn.reg();
    fn.emit(Op::ArrayGet, {old, receiver, offset});
    fn.set_type(old, owner);
  } else {
    throw Error("Invalid compound assignment target");
  }
  const int right = expression(fn, env, c[1]);
  const int value = binary(fn, view.node.text, old, right, owner);
  if (target.tag == core::Op::Variable) {
    store(fn, env, target.text, value);
  }
  if (target.tag == core::Op::Member) {
    fn.emit(Op::StoreField, {receiver, offset, value});
  }
  if (target.tag == core::Op::Index) {
    fn.emit(Op::ArraySet, {receiver, offset, value});
  }
}
STMT(Match) { match(fn, env, view.node, false); }
STMT(Function) {
  if (top) {
    env[view.node.text] = globals_.at(view.node.text);
    return;
  }
  const auto &c = view.node.children;
  const int cell = fn.reg();
  fn.emit(Op::AllocCell, {cell});
  fn.set_type(cell, declaration_type(view.id), mulang_vm::ValueForm::Cell);
  env[view.node.text] = {false, cell, declaration_type(view.id),
                         static_cast<int>(list(c[0]).size()), view.id};
  const int value = closure(fn, env, list(c[0]), c[2], false, view.node.text, declaration_type(view.id));
  fn.emit(Op::StoreCell, {cell, value});
}
STMT(GenericFunction) {
  if (top && globals_.count(view.node.text)) {
    env[view.node.text] = globals_.at(view.node.text);
  }
}
STMT(ExternalFunction) {
  if (top) {
    env[view.node.text] = globals_.at(view.node.text);
  }
}
#undef STMT

void Generator::pattern_test(Function& fn, int value, TypeId target, int next) {
  image_.minor = std::max(image_.minor, 7);
  using Kind = mulang_vm::RuntimeTypeKind;
  Kind kind;
  switch (type(target).tag) {
    case TypeTag::Int:
      kind = Kind::Int;
      break;
    case TypeTag::Float:
      kind = Kind::Float;
      break;
    case TypeTag::Double:
      kind = Kind::Double;
      break;
    case TypeTag::Bool:
      kind = Kind::Bool;
      break;
    case TypeTag::String:
      kind = Kind::String;
      break;
    case TypeTag::Unit:
      kind = Kind::Unit;
      break;
    case TypeTag::Tuple:
      kind = Kind::Tuple;
      break;
    case TypeTag::Record:
    case TypeTag::Variant:
      kind = Kind::Record;
      break;
    default:
      throw Error("Missing runtime type pattern evidence");
  }
  if (kind != Kind::Record) {
    const auto condition = fn.reg();
    fn.emit(Op::TestType, {condition, value, static_cast<int>(kind), 0});
    fn.emit(Op::JmpIfFalse, {condition, next});
    return;
  }
  const auto success = fn.label();
  bool found = false;
  for (std::size_t i = 0; i < runtime_types_.size(); ++i) {
    if (runtime_types_[i].owner != type(target).text) continue;
    found = true;
    const auto condition = fn.reg(), miss = fn.label();
    fn.emit(Op::TestType, {condition, value, static_cast<int>(Kind::Record),
                           static_cast<int>(i)});
    fn.emit(Op::JmpIfFalse, {condition, miss});
    fn.emit(Op::Jmp, {success});
    fn.mark(miss);
  }
  if (!found) throw Error("Missing runtime nominal pattern target");
  fn.emit(Op::Jmp, {next});
  fn.mark(success);
}

void Generator::pattern(Function &fn, Env &env, NodeId id, int value,
                        TypeId owner, int next) {
  Site site(active_site_, id);
  const core::Node &item = node(id);
  if (item.tag == core::Op::PatternTypeBind) {
    const auto target = declaration_type(id);
    pattern_test(fn, value, target, next);
    // A new typed definition preserves the scrutinee's original register type.
    if (item.text != "_") {
      const auto narrowed = fn.reg();
      fn.emit(Op::Mov, {narrowed, value});
      fn.set_type(narrowed, target);
      bind(fn, env, item.text, narrowed, target, false);
    }
    return;
  }
  if (type(owner).tag == TypeTag::Union && item.declared_type > 0) {
    owner = item.declared_type;
    pattern_test(fn, value, owner, next);
  }
  if (item.tag == core::Op::PatternWildcard) {
    return;
  }
  if (item.tag == core::Op::PatternBind || item.tag == core::Op::Symbol) {
    bind(fn, env, item.text, value, owner, false);
    return;
  }
  if (item.tag == core::Op::PatternConstructor) {
    const auto ctor = constructors_.find(item.text);
    if (ctor == constructors_.end()) {
      throw Error("Unknown match constructor: " + item.text);
    }
    image_.minor = std::max(image_.minor, 7);
    const int condition = fn.reg();
    fn.emit(Op::TestType, {condition, value,
                           static_cast<int>(mulang_vm::RuntimeTypeKind::Record),
                           ctor->second});
    fn.emit(Op::JmpIfFalse, {condition, next});
    const auto runtime = runtime_types_[ctor->second];
    for (const auto field_id : list(item.children[0])) {
      const core::Node &field = node(field_id);
      int offset = -1;
      for (std::size_t i = 0; i < runtime.fields.size(); ++i) {
        if (node(runtime.fields[i]).text == field.text) {
          offset = static_cast<int>(i);
        }
      }
      if (offset < 0) {
        throw Error("Unknown pattern field: " + field.text);
      }
      const int projected = fn.reg();
      fn.emit(Op::LoadField, {projected, value, offset});
      fn.set_type(projected, typ(field.children[0], env));
      pattern(
          fn, env, field.children[0], projected,
          typ(field.children[0], env),
          next);
    }
    return;
  }
  if (item.tag == core::Op::PatternTuple) {
    image_.minor = std::max(image_.minor, 3);
    const auto items = list(item.children[0]);
    const auto types = type(owner).children;
    for (std::size_t i = 0; i < items.size(); ++i) {
      const int projected = fn.reg();
      fn.emit(Op::LoadField, {projected, value, static_cast<int>(i)});
      fn.set_type(projected, types.at(i));
      pattern(fn, env, items[i], projected, types.at(i), next);
    }
    return;
  }
  int expected;
  if (item.tag == core::Op::PatternInt) {
    expected = fn.integer(std::stoll(item.text));
  } else if (item.tag == core::Op::PatternString) {
    expected = fn.load_constant(image_.text(item.text));
  } else if (item.tag == core::Op::PatternBool) {
    expected = fn.reg();
    fn.emit(item.text == "true" ? Op::LoadTrue : Op::LoadFalse, {expected});
  } else if (item.tag == core::Op::PatternUnit) {
    expected = fn.unit();
  } else {
    throw Error("Unsupported match pattern");
  }
  const int condition = fn.reg();
  fn.emit(Op::Cmp, {5, condition, value, expected});
  fn.emit(Op::JmpIfFalse, {condition, next});
}
int Generator::match(Function &fn, Env &env, const core::Node &item, bool expr) {
  const auto &c = item.children;
  const int value = expression(fn, env, c[0]), end = fn.label();
  const auto owner = typ(c[0], env);
  const int result = expr ? fn.unit() : -1;
  for (const auto branch_id : list(c[1])) {
    const core::Node &branch = node(branch_id);
    const int next = fn.label();
    Env scope = env;
    pattern(fn, scope, branch.children[0], value, owner, next);
    if (expr) {
      fn.emit(Op::Mov, {result, expression(fn, scope, branch.children[1])});
    } else {
      block(fn, scope, branch.children[1]);
    }
    fn.emit(Op::Jmp, {end});
    fn.mark(next);
  }
  fn.mark(end);
  return result;
}
void Generator::emit_function(const PendingFunction &function) {
  const int count = static_cast<int>(function.params.size());
  Function fn(image_, count);
  const TypeId signature = declaration_type(function.declaration);
  const auto signature_node = type(signature);
  if (signature_node.tag != TypeTag::Func || signature_node.children.size() <= static_cast<std::size_t>(count))
    throw Error("Invalid checked function signature: " + function.name);
  for (int i = 0; i < count; ++i) fn.input(i, signature_node.children[i]);
  fn.result_type.type = image_.applied_type(signature, count);
  if (function.intrinsic >= 1000) {
    const int result = fn.reg();
    fn.emit(Op::Autodiff,
            {result, function.intrinsic - 1000, 0, count > 1 ? 1 : 0});
    fn.set_type(result, fn.result_type.type);
    image_.minor = std::max(image_.minor, 2);
    fn.emit(Op::Return, {result});
    fn.finish(function.code, function.name, count, 0);
    return;
  }
  const int task = function.intrinsic;
  if (task >= 0) {
    const int result = fn.reg();
    std::vector<int> args{result};
    for (int i = 0; i < count; ++i) { args.push_back(i); }
    if (task >= 118) { image_.minor = std::max(image_.minor, 4); }
    fn.emit(static_cast<Op>(task), args);
    fn.set_type(result, fn.result_type.type);
    fn.emit(Op::Return, {result});
    fn.finish(function.code, function.name, count, 0);
    return;
  }
  Env env =
      function.owner.empty() ? globals_at(function.declaration) : globals_;
  int start = 0, captures = 0;
  TypeId owner = 0;
  if (!function.owner.empty()) {
    start = 1;
    captures = 1;
    owner = signature_node.children.front();
    fn.input(count - 1, owner, mulang_vm::ValueForm::Cell);
    env[node(function.params.at(0)).text] = {false, count - 1, owner, -1, -1};
  }
  for (int i = start; i < count; ++i) {
    const core::Node &param = node(function.params[i]);
    if (start) fn.input(i - start, signature_node.children[i]);
    env[param.text] = {false, fn.cell(i - start), signature_node.children[i], -1, -1};
  }
  block(fn, env, function.body);
  fn.finish(function.code, function.name, count - start, captures);
}

std::string Generator::checkpoint() const {
  snapshot::Writer out;
  out.text("mulang-cpp-generator-v1");
  auto table = [&](const auto& values) {
    out.count(values.size());
    for (const auto& [name, value] : values) {
      out.text(name);
      out.integer(value);
    }
  };
  table(records_);
  table(variants_);
  table(aliases_);
  table(constructors_);
  out.count(globals_.size());
  for (const auto& [name, binding] : globals_) {
    out.text(name);
    out.integer(binding.slot);
    out.integer(binding.type);
    out.integer(binding.arity);
    out.integer(binding.source);
  }
  out.count(runtime_types_.size());
  for (const auto& runtime : runtime_types_) {
    out.text(runtime.owner);
    out.integers(runtime.fields);
  }
  out.count(methods_.size());
  for (const auto& method : methods_) {
    out.text(method.owner);
    out.text(method.name);
    out.integer(method.code);
    out.integer(method.node);
  }
  return out.bytes;
}
void Generator::import_library(const CompiledLibrary& library) {
  const auto loaded = mulang_vm::Loader().load_bytes(
      std::vector<std::uint8_t>(library.bytes.begin(), library.bytes.end()));
  static_cast<mulang_vm::BytecodeImage&>(image_) = loaded;
  image_.compiler_metadata.clear();
  for (std::size_t i = 0; i < image_.device_kernels.size(); ++i)
    device_kernels_[image_.device_kernels[i].name] = static_cast<int>(i);
  if (!image_.type_metadata.present)
    throw Error("Precompiled library has no public types; rebuild it");
  // The library owns local TypeId/DeclId numbers. Relocate its graph into the
  // current compilation graph before consuming symbol and generator-state
  // references. Stable declaration keys reuse the current graph identity;
  // unkeyed declarations stay local to this import.
  std::vector<DeclarationReference> references;
  for (const auto& declaration : image_.type_metadata.declarations)
    references.push_back({declaration.id, declaration.key});
  // check_with_base retains the imported graph as a prefix. Reuse those
  // exact indices when identity and edges agree, including non-nominal types.
  std::vector<bool> retained(library.checker.types.size(), false);
  for (std::size_t i = 0; i < retained.size() && i < checked_.types.size(); ++i) {
    const auto& a = library.checker.types[static_cast<TypeId>(i)];
    const auto& b = checked_.types[static_cast<TypeId>(i)];
    retained[i] = a.tag == b.tag && a.text == b.text && a.children == b.children &&
        a.declaration == b.declaration && a.binder == b.binder && a.parameter_index == b.parameter_index;
  }
  const bool retained_graph = checked_.imported_node_offset > 0 &&
      std::all_of(retained.begin(), retained.end(), [](bool value) { return value; });
  const auto relocation = checked_.types.import_graph(library.checker.types, references);
  const auto imported_type = [&](int id) -> int {
    if (id < 0 || static_cast<std::size_t>(id) >= relocation.types.size())
      throw Error("Imported type reference is outside its type graph");
    return retained_graph ? id : relocation.types[static_cast<std::size_t>(id)];
  };
  // File-local indices are resolved together with their external references,
  // including members and impl scopes absent from the type graph.
  const auto& imported_declarations = relocation.declarations;
  auto imported_templates = core::read_templates(image_.core_templates);
  core::relocate_templates(imported_templates, imported_declarations);
  image_.core_templates = core::write_templates(imported_templates);
  for (auto& declaration : image_.type_metadata.declarations) {
    const auto found = imported_declarations.find(declaration.id);
    if (found == imported_declarations.end())
      throw Error("Imported declaration has no relocation");
    declaration.id = found->second;
    if (declaration.type >= 0) declaration.type = imported_type(declaration.type);
    if (declaration.target >= 0) declaration.target = imported_type(declaration.target);
    if (declaration.trait >= 0) declaration.trait = imported_type(declaration.trait);
    if (declaration.bound >= 0) declaration.bound = imported_type(declaration.bound);
    if (declaration.owner >= 0) {
      const auto owner = imported_declarations.find(declaration.owner);
      if (owner == imported_declarations.end())
        throw Error("Imported declaration owner has no relocation");
      declaration.owner = owner->second;
    }
  }
  for (auto& symbol : image_.type_metadata.symbols) {
    if (symbol.declaration < 0) continue;
    const auto found = imported_declarations.find(symbol.declaration);
    if (found == imported_declarations.end())
      throw Error("Imported symbol declaration has no relocation");
    symbol.declaration = found->second;
  }
  for (auto& binder : image_.type_metadata.binders) {
    const auto found = relocation.binders.find(binder.binder);
    if (found == relocation.binders.end())
      throw Error("Imported binder has no relocation");
    binder.binder = found->second;
    if (binder.owner >= 0) {
      const auto owner = imported_declarations.find(binder.owner);
      if (owner == imported_declarations.end())
        throw Error("Imported binder owner has no relocation");
      binder.owner = owner->second;
    }
  }
  for (auto symbol : image_.type_metadata.symbols)
    image_.global_types[symbol.global_slot] = {imported_type(symbol.type),
                                               mulang_vm::ValueForm::Value};
  image_.minor = loaded.header.minor_version;
  initializer_ = loaded.entry.entry_code_id;
  for (const auto& code : image_.codes)
    image_.next_code =
        std::max(image_.next_code, static_cast<int>(code.code_id) + 1);
  if (library.generator_state.empty()) {
    // A public import has declarations and executable code, not a source AST
    // for every imported function. Do not serialize a partial private snapshot.
    checkpoint_available_ = false;
    // Public record layouts use the runtime table's order. Reconnect them to
    // the checker declarations synthesized from public field signatures.
    for (const auto& record : image_.record_types) {
      const std::string& name = image_.strings.at(record.name_sid);
      const auto declaration = std::find_if(checked_.declarations.begin(), checked_.declarations.end(),
          [&](const auto& d) { return (d.kind == mulang_frontend::Tag::SRecordDef || d.kind == mulang_frontend::Tag::Constructor) && d.name == name; });
      if (declaration == checked_.declarations.end()) {
        if (name == "__builtin_ArrayIter" &&
            record.field_name_sids.size() == 2 &&
            image_.strings.at(record.field_name_sids[0]) == "array" &&
            image_.strings.at(record.field_name_sids[1]) == "index") {
          constructors_[name] = static_cast<int>(runtime_types_.size());
          runtime_types_.push_back({name, {}});
          continue;
        }
        throw Error("Public runtime layout has no declaration: " + name);
      }
      const auto definition = declaration->node;
      std::string owner = name;
      std::vector<NodeId> fields;
      if (declaration->kind == mulang_frontend::Tag::SRecordDef) {
        records_[name] = definition;
        fields = list(node(definition).children.at(1));
      } else {
        const auto parent = std::find_if(checked_.declarations.begin(), checked_.declarations.end(),
            [&](const auto& d) { return d.id == declaration->owner; });
        if (parent == checked_.declarations.end()) throw Error("Missing public constructor owner");
        owner = parent->name; variants_[owner] = parent->node;
        fields = list(node(definition).children.at(0));
      }
      // Match the serialized runtime layout order explicitly.
      std::vector<NodeId> ordered;
      for (const auto sid : record.field_name_sids) {
        const auto field = std::find_if(fields.begin(), fields.end(), [&](auto id) { return node(id).text == image_.strings.at(sid); });
        if (field == fields.end()) throw Error("Public layout field is missing");
        ordered.push_back(*field);
      }
      constructors_[name] = static_cast<int>(runtime_types_.size());
      runtime_types_.push_back({owner, std::move(ordered)});
    }
    for (const auto& d : image_.type_metadata.declarations) {
      if (d.kind != mulang_vm::DeclarationKind::Method) continue;
      const auto method = std::find_if(checked_.declarations.begin(), checked_.declarations.end(),
          [&](const auto& checked) { return checked.id == d.id; });
      const auto owner = std::find_if(image_.type_metadata.declarations.begin(), image_.type_metadata.declarations.end(),
          [&](const auto& impl) { return impl.id == d.owner; });
      if (method == checked_.declarations.end() || owner == image_.type_metadata.declarations.end() || d.code_id == mulang_vm::k_invalid_index)
        throw Error("Missing public method runtime association");
      methods_.push_back({type(owner->target).text, d.name, static_cast<int>(d.code_id), method->node});
    }
    for (const auto &symbol : image_.type_metadata.symbols) {
      const auto name = image_.strings.at(symbol.name_sid);
      TypeId signature = symbol.type;
      if (signature == 0) {
        const auto declaration = std::find_if(image_.type_metadata.declarations.begin(), image_.type_metadata.declarations.end(),
            [&](const auto& d) { return d.id == symbol.declaration; });
        if (declaration == image_.type_metadata.declarations.end() || declaration->type < 0) continue;
        signature = declaration->type;
      } else signature = imported_type(signature);
      int arity = -1;
      if (symbol.code_id != mulang_vm::k_invalid_index) {
        const auto *code =
            mulang_vm::find_code_types(image_.type_metadata, symbol.code_id);
        if (!code) throw Error("Imported function has no public signature");
        arity = static_cast<int>(code->params.size());
      }
      globals_[name] = {true, static_cast<int>(symbol.global_slot),
                        signature,
                        arity, -1};
      global_declarations_[name] = -1;
    }
    return;
  }
  snapshot::Reader in(library.generator_state);
  if (in.text() != "mulang-cpp-generator-v1") in.fail();
  auto mapped_node = [&](int id) {
    if (id <= 0) return id;
    const auto mapped =
        static_cast<std::int64_t>(id) + checked_.imported_node_offset;
    if (mapped >= static_cast<std::int64_t>(arena().size())) in.fail();
    return static_cast<int>(mapped);
  };
  auto table = [&](auto& values, bool nodes) {
    const int count = in.count();
    for (int i = 0; i < count; ++i) {
      const auto name = in.text();
      const int value = in.integer();
      values[name] = nodes ? mapped_node(value) : value;
    }
  };
  table(records_, true);
  table(variants_, true);
  table(aliases_, true);
  table(constructors_, false);
  const int globals = in.count();
  for (int i = 0; i < globals; ++i) {
    const auto name = in.text();
    Binding binding;
    binding.global = true;
    binding.slot = in.integer();
    binding.type = imported_type(in.integer());
    binding.arity = in.integer();
    binding.source = mapped_node(in.integer());
    if (binding.slot < 0 ||
        static_cast<std::size_t>(binding.slot) >= image_.globals.size() ||
        binding.type < 0 ||
        static_cast<std::size_t>(binding.type) >= checked_.types.size() ||
        image_.strings.at(image_.globals[binding.slot].name_sid) != name)
      in.fail();
    globals_[name] = binding;
    global_declarations_[name] = -1;
  }
  const int types = in.count();
  if (types != static_cast<int>(image_.record_types.size())) in.fail();
  for (int i = 0; i < types; ++i) {
    RuntimeType runtime;
    runtime.owner = in.text();
    runtime.fields = in.integers();
    for (auto& field : runtime.fields) field = mapped_node(field);
    if (image_.record_types[i].type_id != static_cast<std::uint32_t>(i))
      in.fail();
    runtime_types_.push_back(std::move(runtime));
  }
  for (const auto& [name, index] : constructors_) {
    if (index < 0 || index >= types ||
        image_.strings.at(image_.record_types[index].name_sid) != name)
      in.fail();
  }
  const int methods = in.count();
  for (int i = 0; i < methods; ++i) {
    Method method;
    method.owner = in.text();
    method.name = in.text();
    method.code = in.integer();
    method.node = mapped_node(in.integer());
    methods_.push_back(std::move(method));
  }
  in.end();
}
std::string Generator::library_metadata() const {
  snapshot::Writer out;
  out.text("mulang-cpp-library-v3-diagnostics");
  auto base = checked_.base;
  base.types = checked_.types;
  out.text(write_checker_base(base));
  out.text(write_interfaces(library_modules_));
  out.text(checkpoint());
  out.count(library_inputs_.size());
  for (const auto& input : library_inputs_) {
    out.text(input.name);
    out.text(input.path);
    out.count(input.roots.size());
    for (const auto& root : input.roots) out.text(root);
    out.text(digested_inputs_ ? input.source : fingerprint(input.source));
  }
  snapshot::write_arena(out, checked_.link_tree.arena);
  out.integer(checked_.link_tree.root);
  out.count(checked_.link_tree.declaration_keys.size());
  for (const auto& entry : checked_.link_tree.declaration_keys) {
    out.integer(entry.first);
    out.text(entry.second);
  }
  out.count(checked_.link_tree.statement_modules.size());
  for (const auto& entry : checked_.link_tree.statement_modules) {
    out.integer(entry.first);
    out.text(entry.second);
  }
  return out.bytes;
}

CodegenResult Generator::run() {
  if (!checked_.ok()) {
    CodegenResult result{{}, checked_.error, checked_.error_line, checked_.error_column};
    result.diagnostic = checked_.diagnostic;
    return result;
  }
  try {
    core::verify(core_);
    image_.string("<main>");
    prepare_units();
    const auto first_new_device = image_.device_kernels.size();
    declarations();
    if (image_.device_kernels.size() > first_new_device && device_compiler_) {
      std::string error;
      const auto artifacts = device_compiler_(checked_, error);
      if (!error.empty()) throw Error(error);
      for (const auto &artifact : artifacts) {
        const auto found = device_kernels_.find(artifact.name);
        if (found == device_kernels_.end() ||
            static_cast<std::size_t>(found->second) < first_new_device) {
          throw Error("Device compiler returned an unknown kernel: " +
                      artifact.name);
        }
        auto &kernel = image_.device_kernels[found->second];
        kernel.target = artifact.target;
        kernel.symbol = artifact.symbol;
        kernel.block_size = artifact.block_size;
        kernel.arguments.clear();
        for (const auto &argument : artifact.arguments) {
          kernel.arguments.push_back(
              {static_cast<mulang_vm::DeviceArgKind>(argument.kind),
               static_cast<mulang_vm::DeviceArgDirection>(argument.direction)});
        }
        kernel.artifact = artifact.binary;
        if (!artifact.source.empty())
          musa_sources_.push_back(artifact.source);
      }
      for (std::size_t i = first_new_device; i < image_.device_kernels.size();
           ++i)
        if (image_.device_kernels[i].artifact.empty())
          throw Error("Device compiler produced no artifact for kernel: " +
                      image_.device_kernels[i].name);
    }
    for (const auto &global : global_declarations_) {
      const auto found = globals_.find(global.first);
      if (found != globals_.end()) {
        bool owned = false;
        for (const auto &unit : image_.type_metadata.link_units)
          if (std::find(unit.globals.begin(), unit.globals.end(),
                        found->second.slot) != unit.globals.end())
            owned = true;
        if (!owned)
          link_unit(unit_for(global.second))
              .globals.push_back(found->second.slot);
      }
    }
    const auto imported_layouts =
        image_.type_metadata.link_units.empty() ? 0u : [&] {
          std::size_t count = 0;
          for (const auto &unit : image_.type_metadata.link_units)
            count += unit.layouts.size();
          return count;
        }();
    for (std::size_t i = imported_layouts; i < runtime_types_.size(); ++i) {
      const auto found = std::find_if(
          checked_.declarations.begin(), checked_.declarations.end(),
          [&](const auto &d) {
            return (d.kind == mulang_frontend::Tag::SRecordDef || d.kind == mulang_frontend::Tag::Constructor) &&
                   d.name == image_.strings[image_.record_types[i].name_sid];
          });
      if (found == checked_.declarations.end())
        throw Error("Missing layout declaration ownership");
      link_unit(unit_for(found->node)).layouts.push_back(i);
    }
    for (const auto &[name, binding] : globals_)
      image_.global_types[binding.slot] = {binding.type,
                                           mulang_vm::ValueForm::Value};
    for (const auto& function : functions_) {
      const auto first = image_.next_code;
      const auto layouts = runtime_types_.size(),
                 globals = image_.globals.size();
      emit_function(function);
      auto &unit = link_unit(unit_for(function.declaration));
      unit.codes.push_back(function.code);
      for (auto n = first; n < image_.next_code; ++n)
        unit.codes.push_back(n);
      for (auto n = layouts; n < runtime_types_.size(); ++n)
        unit.layouts.push_back(n);
      for (auto n = globals; n < image_.globals.size(); ++n)
        unit.globals.push_back(n);
    }
    for (const auto &group : unit_statements_) {
      const auto layouts = runtime_types_.size(),
                 globals = image_.globals.size();
      const int first = image_.next_code, init_id = image_.next_code++;
      Function init(image_);
      init.result_type.type = 6;
      Env env = globals_at(-1);
      for (auto id : group.second)
        statement(init, env, id, true);
      init.emit(Op::Return, {init.unit()});
      init.finish(init_id, "@init:" + group.first, 0, 0);
      auto &unit = link_unit(group.first);
      unit.initializer = init_id;
      for (auto n = first; n < image_.next_code; ++n)
        unit.codes.push_back(n);
      for (auto n = layouts; n < runtime_types_.size(); ++n)
        unit.layouts.push_back(n);
      for (auto n = globals; n < image_.globals.size(); ++n)
        unit.globals.push_back(n);
    }
    const int entry_id = initializer_ < 0 ? 0 : image_.next_code++;
    Function entry(image_);
    entry.result_type.type = 6;
    for (const auto &unit : image_.type_metadata.link_units) {
      const int init = entry.reg();
      entry.emit(Op::MakeClosure, {init, static_cast<int>(unit.initializer)});
      entry.call(init, {});
    }
    entry.emit(Op::Return, {entry.unit()});
    entry.finish(entry_id, "<entry>", 0, 0);
    for (auto& code : image_.codes) {
      code.flags = (code.flags & ~1u) | (code.code_id == static_cast<std::uint32_t>(entry_id) ? 1u : 0u);
    }
    std::rotate(image_.codes.begin(), image_.codes.end() - 1,
                image_.codes.end());
    image_.entry.entry_code_id = entry_id;
    image_.type_metadata.present = true;
    image_.type_metadata.types.assign(checked_.types.items().begin(),
                                      checked_.types.items().end());
    image_.type_metadata.schema_version = mulang_vm::k_type_metadata_version;
    publish_declarations(image_.type_metadata, checked_.declarations,
                         checked_.binder_declarations);
    auto templates = core::read_templates(image_.core_templates);
    for (auto value : core_.templates) {
      if (std::none_of(templates.begin(), templates.end(), [&](const auto& old) { return old.owner == value.owner; }))
        templates.push_back(std::move(value));
    }
    image_.core_templates = core::write_templates(templates);
    for (const auto& method : methods_) {
      const auto declaration = std::find_if(image_.type_metadata.declarations.begin(), image_.type_metadata.declarations.end(),
          [&](const auto& d) {
            for (const auto& checked : checked_.declarations)
              if (checked.node == method.node && checked.id == d.id) return true;
            return false;
          });
      if (declaration != image_.type_metadata.declarations.end()) declaration->code_id = method.code;
    }
    image_.type_metadata.symbols.clear();
    for (std::size_t slot = 0; slot < image_.globals.size(); ++slot) {
      const auto &g = image_.globals[slot];
      const auto name = image_.strings.at(g.name_sid);
      auto found = globals_.find(name);
      const int type_id = found == globals_.end() ? 0 : found->second.type;
      image_.type_metadata.symbols.push_back(
          {g.name_sid, type_id, static_cast<std::uint32_t>(slot),
           g.init_kind == GlobalInitKind::CodeObject
               ? g.init_ref
               : mulang_vm::k_invalid_index,
           g.flags,
           public_symbol_declaration(image_.type_metadata, name)});
    }
    for (auto &c : image_.type_metadata.codes) {
      c.complete =
          mulang_vm::concrete_type(image_.type_metadata, c.result.type);
      for (auto v : c.params)
        c.complete = c.complete &&
                     mulang_vm::concrete_type(image_.type_metadata, v.type);
      for (auto v : c.captures)
        c.complete = c.complete &&
                     mulang_vm::concrete_type(image_.type_metadata, v.type);
      for (auto d : c.definitions)
        c.complete = c.complete && mulang_vm::concrete_type(
                                       image_.type_metadata, d.value.type);
      for (auto d : c.joins)
        c.complete = c.complete && mulang_vm::concrete_type(
                                       image_.type_metadata, d.value.type);
    }
    check_coherence(image_.type_metadata);
    audit_public_type_exit(image_.type_metadata, "public type/CodeTypes export");
    mulang_vm::validate_type_metadata(image_);
    if (exporting_ && checkpoint_available_) {
      image_.compiler_metadata =
          "MLCPLIB1" + std::string(64, '0') + library_metadata();
      const auto digest = fingerprint(image_.encode());
      image_.compiler_metadata.replace(8, 64, digest);
    }
    CodegenResult result{image_.encode(), {}, 0, 0};
    result.musa_sources = std::move(musa_sources_);
    return result;
  } catch (const std::exception& error) {
    return {{}, error.what(), location_.line, location_.column};
  }
}
}  // namespace
CodegenResult generate(CheckResult checked, DeviceCompiler device_compiler) {
  if (!checked.ok()) {
    CodegenResult result{{}, checked.error, checked.error_line, checked.error_column};
    result.diagnostic = checked.diagnostic;
    return result;
  }
  try {
    return generate_core(core::lower(std::move(checked)), std::move(device_compiler));
  } catch (const core::Error& e) { return {{}, e.what(), e.span.line, e.span.column}; }
}

CodegenResult generate_core(core::Module module, DeviceCompiler device_compiler) {
  return Generator(std::move(module), std::move(device_compiler)).run();
}

CodegenResult generate_library(CheckResult checked,
                               const std::vector<ModuleInterface>& modules,
                               const std::vector<SourceInput>& inputs,
                               DeviceCompiler device_compiler) {
  if (!checked.ok()) {
    CodegenResult result{{}, checked.error, checked.error_line, checked.error_column};
    result.diagnostic = checked.diagnostic;
    return result;
  }
  try {
    Generator generator(core::lower(std::move(checked)), std::move(device_compiler));
    generator.export_library(modules, inputs);
    return generator.run();
  } catch (const core::Error& e) { return {{}, e.what(), e.span.line, e.span.column}; }
}
namespace {
CodegenResult link_library_program(
    const std::vector<CompiledLibrary> &libraries, const ParseResult *extra,
    const std::vector<mulang_vm::ModuleInterface> &extra_modules,
    const std::vector<SourceInput> &extra_inputs,
    DeviceCompiler device_compiler) {
  try {
    if (!extra)
      throw Error("Missing consumer program");
    if (libraries.empty())
      return generate_library(check(*extra), extra_modules, extra_inputs,
                              std::move(device_compiler));
    const auto library = libraries.size() == 1
                             ? libraries.front()
                             : link_binary_libraries(libraries);
    auto checked = check_with_base(*extra, library.checker);
    if (!checked.ok()) {
      CodegenResult result{{}, checked.error, checked.error_line, checked.error_column};
      result.diagnostic = checked.diagnostic;
      return result;
    }
    Generator generator(core::lower(std::move(checked)), std::move(device_compiler));
    generator.import_library(library);
    generator.export_library(extra_modules, extra_inputs);
    return generator.run();
  } catch (const std::exception &e) {
    return {{}, e.what()};
  }
}
} // namespace

CompiledLibrary combine_libraries(const std::vector<CompiledLibrary>& libraries) {
  if (libraries.empty()) throw Error("No libraries to link");
  if (libraries.size() == 1)
    return libraries.front();
  return link_binary_libraries(libraries);
}

CodegenResult generate_library_with_libraries(
    ParseResult tree, const std::vector<mulang_vm::ModuleInterface> &modules,
    const std::vector<SourceInput> &inputs,
    const std::vector<CompiledLibrary> &libraries,
    DeviceCompiler device_compiler) {
  return link_library_program(libraries, &tree, modules, inputs,
                              std::move(device_compiler));
}

CompiledLibrary read_compiled_library(std::string_view bytes) {
  // Verify the entire artifact before restoring compiler structures or decoding
  // VM records. The 64 ASCII digest bytes are zeroed for the SHA-256
  // calculation.
  auto number = [&](std::size_t offset, int size) {
    if (offset > bytes.size() ||
        static_cast<std::size_t>(size) > bytes.size() - offset)
      throw Error("Truncated MLBC library");
    std::uint64_t value = 0;
    for (int i = 0; i < size; ++i)
      value |= static_cast<std::uint64_t>(
                   static_cast<unsigned char>(bytes[offset + i]))
               << (i * 8);
    return value;
  };
  if (bytes.size() < 44 || bytes.substr(0, 4) != "MLBC")
    throw Error("Expected a precompiled MLBC library");
  const auto count = number(12, 2), directory = number(24, 4);
  std::string_view metadata;
  std::size_t checksum_offset = 0;
  for (std::uint64_t i = 0; i < count; ++i) {
    const auto offset = directory + i * 20;
    if (number(offset, 2) != 10) continue;
    const auto begin = number(offset + 4, 4), size = number(offset + 8, 4);
    if (!metadata.empty() || begin > bytes.size() ||
        size > bytes.size() - begin || size < 72)
      throw Error("Invalid MLBC compiler metadata section");
    metadata = bytes.substr(begin, size);
    checksum_offset = begin + 8;
  }
  if (metadata.empty()) {
    const auto image = mulang_vm::Loader().load_bytes(
        std::vector<std::uint8_t>(bytes.begin(), bytes.end()));
    try {
      check_coherence(image.type_metadata);
      audit_public_type_exit(image.type_metadata, "public type/CodeTypes import");
    } catch (const std::exception& e) {
      throw Error(std::string(e.what()) + "; rebuild the library");
    }
    if (!image.type_metadata.present)
      throw Error("Library has no public type metadata; rebuild it");
    CompiledLibrary result;
    result.bytes = std::string(bytes);
    result.modules = image.type_metadata.modules;
    result.checker = base_from_public_metadata(image.type_metadata, image.strings);
    import_core_templates(result.checker, image.core_templates, image.type_metadata);
    return result;
  }
  if (metadata.substr(0, 8) != "MLCPLIB1")
    throw Error("MLBC file has no compatible C++ library metadata; rebuild the library");
  auto normalized = std::string(bytes);
  normalized.replace(checksum_offset, 64, 64, '0');
  if (fingerprint(normalized) != metadata.substr(8, 64))
    throw Error("Precompiled library checksum mismatch; rebuild the library");
  // Validate the runtime image as well as its compiler metadata.
  const auto image = mulang_vm::Loader().load_bytes(
      std::vector<std::uint8_t>(bytes.begin(), bytes.end()));
  try {
    check_coherence(image.type_metadata);
    audit_public_type_exit(image.type_metadata, "public type/CodeTypes import");
  } catch (const std::exception& e) {
    throw Error(std::string(e.what()) + "; rebuild the library");
  }
  if (!image.type_metadata.present)
    throw Error("Precompiled library has no public types; rebuild it");
  snapshot::Reader in(metadata.substr(72));
  if (in.text() != "mulang-cpp-library-v3-diagnostics")
    throw Error("Unsupported C++ library metadata version; rebuild the library");
  CompiledLibrary library;
  library.bytes = std::string(bytes);
  library.checker = read_checker_base(in.text());
  const auto interface_bytes = in.text();
  library.generator_state = in.text();
  std::map<NodeId, int> method_codes;
  {
    snapshot::Reader state(library.generator_state);
    if (state.text() != "mulang-cpp-generator-v1") state.fail();
    for (int table = 0; table < 4; ++table) {
      const auto count = state.count();
      for (int i = 0; i < count; ++i) { (void)state.text(); (void)state.integer(); }
    }
    const auto globals = state.count();
    for (int i = 0; i < globals; ++i) {
      (void)state.text();
      for (int field = 0; field < 4; ++field) (void)state.integer();
    }
    const auto layouts = state.count();
    for (int i = 0; i < layouts; ++i) { (void)state.text(); (void)state.integers(); }
    const auto methods = state.count();
    for (int i = 0; i < methods; ++i) {
      (void)state.text(); (void)state.text();
      const auto code = state.integer(), node = state.integer();
      // Specializations can retain a source method node. Match the writer,
      // which publishes the final code association for that declaration.
      method_codes[node] = code;
    }
    state.end();
  }
  const auto &public_types = image.type_metadata.types;
  if (library.checker.types.size() != public_types.size())
    throw Error("Library checkpoint/public type graph mismatch");
  for (std::size_t i = 0; i < public_types.size(); ++i) {
    const auto &a = library.checker.types[static_cast<int>(i)];
    const auto &b = public_types[i];
    const bool declaration_conflict =
        a.declaration >= 0 && b.declaration >= 0 &&
        a.declaration != b.declaration;
    if (a.tag != b.tag || a.text != b.text || a.children != b.children ||
        !mulang_vm::same_parameter_identity(a, b) || declaration_conflict)
      throw Error("Library checkpoint/public type graph mismatch");
  }
  if (image.type_metadata.schema_version >= 3) {
    mulang_vm::TypeMetadata expected;
    expected.types = public_types;
    publish_declarations(expected, library.checker.declarations,
                         library.checker.binder_declarations);
    auto actual_declarations = image.type_metadata.declarations;
    auto actual_binders = image.type_metadata.binders;
    const auto by_id = [](const auto& a, const auto& b) { return a.id < b.id; };
    const auto by_binder = [](const auto& a, const auto& b) {
      return a.binder < b.binder;
    };
    for (auto& d : expected.declarations) {
      if (d.kind != mulang_vm::DeclarationKind::Method) continue;
      const auto declaration = std::find_if(library.checker.declarations.begin(), library.checker.declarations.end(),
          [&](const auto& checked) { return checked.id == d.id; });
      if (declaration == library.checker.declarations.end() || !method_codes.count(declaration->node))
        throw Error("Missing checkpoint method code association");
      d.code_id = method_codes.at(declaration->node);
    }
    std::sort(actual_declarations.begin(), actual_declarations.end(), by_id);
    std::sort(expected.declarations.begin(), expected.declarations.end(), by_id);
    std::sort(actual_binders.begin(), actual_binders.end(), by_binder);
    std::sort(expected.binders.begin(), expected.binders.end(), by_binder);
    if (actual_declarations != expected.declarations ||
        actual_binders != expected.binders) {
      throw Error("Library checkpoint/public declaration table mismatch");
    }
    for (const auto& symbol : image.type_metadata.symbols)
      if (symbol.declaration != public_symbol_declaration(
              expected, image.strings.at(symbol.name_sid)))
        throw Error("Library checkpoint/public symbol declaration mismatch");
  }
  library.checker.types.items().assign(public_types.begin(),
                                       public_types.end());
  for (const auto& d : image.type_metadata.declarations)
    library.checker.types.reserve_decl(d.id);
  for (auto symbol : image.type_metadata.symbols) {
    auto id = library.checker.globals.find(image.strings.at(symbol.name_sid));
    if (id < 0) continue;  // Lowering-only helpers have no source declaration.
    auto &binding = library.checker.globals[id];
    if (binding.type != symbol.type ||
        binding.mutable_binding != static_cast<bool>(symbol.flags & 1))
      throw Error("Library checkpoint/public symbol mismatch");
    binding.type = symbol.type;
  }
  const auto interfaces = read_interfaces(interface_bytes);
  if (!interfaces.ok) throw Error(interfaces.error);
  if (write_interfaces(interfaces.modules) !=
      write_interfaces(image.type_metadata.modules))
    throw Error("Library checkpoint/public module symbols mismatch");
  library.modules = image.type_metadata.modules;
  const int inputs = in.count();
  for (int i = 0; i < inputs; ++i) {
    SourceInput input;
    input.name = in.text();
    input.path = in.text();
    const int roots = in.count();
    for (int j = 0; j < roots; ++j) input.roots.push_back(in.text());
    input.source = in.text();
    if (input.source.size() != 64) in.fail();
    library.inputs.push_back(std::move(input));
  }
  library.link_tree.arena = snapshot::read_arena(in);
  library.link_tree.root = in.integer();
  const auto valid_node = [&](NodeId id) {
    if (id < 0 || static_cast<std::size_t>(id) >= library.link_tree.arena.size()) in.fail();
  };
  valid_node(library.link_tree.root);
  for (std::size_t i = 0; i < library.link_tree.arena.size(); ++i)
    for (const auto child : library.link_tree.arena[static_cast<NodeId>(i)].children)
      if (child < 0 || static_cast<std::size_t>(child) >= i) in.fail();
  if (library.link_tree.arena[library.link_tree.root].tag != Tag::List) in.fail();
  const auto keys = in.count();
  for (int i = 0; i < keys; ++i) {
    const auto id = in.integer(); valid_node(id);
    if (!library.link_tree.declaration_keys.emplace(id, in.text()).second) in.fail();
  }
  const auto units = in.count();
  for (int i = 0; i < units; ++i) {
    const auto id = in.integer(); valid_node(id);
    if (!library.link_tree.statement_modules.emplace(id, in.text()).second) in.fail();
  }
  in.end();
  import_core_templates(library.checker, image.core_templates, image.type_metadata);
  return library;
}
CodegenResult generate_with_library(CheckResult checked,
                                    const CompiledLibrary& library,
                                    DeviceCompiler device_compiler) {
  if (!checked.ok()) {
    CodegenResult result{{}, checked.error, checked.error_line, checked.error_column};
    result.diagnostic = checked.diagnostic;
    return result;
  }
  try {
    Generator generator(core::lower(std::move(checked)), std::move(device_compiler));
    generator.import_library(library);
    return generator.run();
  } catch (const std::exception& error) {
    return {{}, error.what(), 0, 0};
  }
}
}  // namespace mulang_frontend
