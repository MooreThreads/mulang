#include "mulang_frontend/coherence.hpp"
#include <map>
#include <set>
#include <stdexcept>

namespace mulang_frontend {
namespace {
std::string module(const std::string &key) {
  if (key.empty())
    return "<anonymous>";
  if (key.compare(0, 7, "module:") != 0)
    throw std::runtime_error(
        "Coherence: malformed module identity; rebuild the library");
  const auto colon = key.find(':', 7);
  if (colon == std::string::npos)
    throw std::runtime_error(
        "Coherence: malformed module identity; rebuild the library");
  const auto count = std::stoul(key.substr(7, colon - 7));
  if (count > key.size() - colon - 1)
    throw std::runtime_error(
        "Coherence: malformed module identity; rebuild the library");
  return key.substr(colon + 1, count);
}
bool parameter(Tag kind) {
  return kind == Tag::TypeParam || kind == Tag::IntParam ||
         kind == Tag::EnumParam || kind == Tag::IntPackParam;
}
bool parameter(mulang_vm::DeclarationKind kind) {
  using K = mulang_vm::DeclarationKind;
  return kind == K::TypeParameter || kind == K::ConstParameter ||
         kind == K::EnumParameter || kind == K::ConstPackParameter;
}
template <class Types, class Declarations, class IsImpl>
void check(const Types &types, const Declarations &declarations,
           IsImpl is_impl) {
  using Declaration = typename Declarations::value_type;
  std::map<DeclId, const Declaration *> names;
  for (const auto &d : declarations)
    names.emplace(d.id, &d);
  std::set<DeclId> parameter_owners;
  for (const auto &d : declarations)
    if (is_impl(d) && d.target > 0 &&
        static_cast<std::size_t>(d.target) < types.size()) {
      parameter_owners.insert(d.id);
      parameter_owners.insert(types[d.target].declaration);
    }
  std::map<DeclId, std::map<int, const Declaration *>> params;
  for (const auto &d : declarations)
    if (parameter(d.kind) && parameter_owners.count(d.owner)) {
      if (d.type <= 0 || static_cast<std::size_t>(d.type) >= types.size())
        throw std::runtime_error("Coherence: missing parameter contract");
      params[d.owner].emplace(types[d.type].parameter_index, &d);
    }
  std::map<std::pair<DeclId, DeclId>, const Declaration *> implementations;
  for (const auto &impl : declarations) {
    if (!is_impl(impl))
      continue;
    if (impl.target <= 0 || impl.trait <= 0 ||
        static_cast<std::size_t>(impl.target) >= types.size() ||
        static_cast<std::size_t>(impl.trait) >= types.size())
      throw std::runtime_error(
          "Coherence: missing implementation contract; rebuild the library");
    const auto &owner = types[impl.target];
    const auto &trait = types[impl.trait];
    if ((owner.tag != TypeTag::Record && owner.tag != TypeTag::Variant) ||
        trait.tag != TypeTag::Trait)
      throw std::runtime_error("Coherence: enum constants and unsupported "
                               "types cannot implement traits");
    const auto target = names.find(owner.declaration),
               interface = names.find(trait.declaration);
    if (target == names.end() || interface == names.end())
      throw std::runtime_error(
          "Coherence: missing nominal declaration; rebuild the library");
    const auto &target_params = params[owner.declaration];
    const auto &impl_params = params[impl.id];
    if (owner.children.size() != target_params.size() ||
        impl_params.size() != target_params.size())
      throw std::runtime_error(
          "Coherence: generic implementation must bind every target parameter");
    std::map<int, int> substitution;
    for (std::size_t i = 0; i < owner.children.size(); ++i) {
      const auto original = target_params.find(static_cast<int>(i)),
                 actual = impl_params.find(static_cast<int>(i));
      if (original == target_params.end() || actual == impl_params.end() ||
          original->second->kind != actual->second->kind ||
          owner.children[i] != actual->second->type)
        throw std::runtime_error(
            "Coherence: implementation specialization is unsupported; bind "
            "target parameters exactly once");
      substitution.emplace(original->second->type, actual->second->type);
    }
    const auto equal_bound = [&](int left, int right) {
      if (left < 0 || right < 0)
        return left == right;
      std::set<std::pair<int, int>> seen;
      std::vector<std::pair<int, int>> pending{{left, right}};
      while (!pending.empty()) {
        auto pair = pending.back();
        pending.pop_back();
        const auto mapped = substitution.find(pair.first);
        if (mapped != substitution.end())
          pair.first = mapped->second;
        if (!seen.insert(pair).second)
          continue;
        if (pair.first <= 0 || pair.second <= 0 ||
            static_cast<std::size_t>(pair.first) >= types.size() ||
            static_cast<std::size_t>(pair.second) >= types.size())
          return false;
        const auto &a = types[pair.first];
        const auto &b = types[pair.second];
        if (a.tag != b.tag || a.declaration != b.declaration ||
            a.binder != b.binder || a.parameter_index != b.parameter_index ||
            a.children.size() != b.children.size() ||
            (a.tag == TypeTag::ConstInt && a.text != b.text))
          return false;
        for (std::size_t i = 0; i < a.children.size(); ++i)
          pending.push_back({a.children[i], b.children[i]});
      }
      return true;
    };
    for (const auto &param : target_params)
      if (!equal_bound(param.second->bound, impl_params.at(param.first)->bound))
        throw std::runtime_error("Coherence: implementation bounds must match "
                                 "the target declaration");
    const auto origin = module(impl.key);
    if (origin != module(target->second->key) &&
        origin != module(interface->second->key))
      throw std::runtime_error(
          "Orphan trait implementation: " + trait.text + " for " + owner.text +
          " in module " + origin +
          "; trait or target type must be defined in the implementing module");
    // Type arguments or alpha-renamed parameters do not define another head.
    // The current generic implementation grammar binds all target parameters;
    // it does not define concrete specializations or selection priority.
    const auto key = std::make_pair(trait.declaration, owner.declaration);
    const auto inserted = implementations.emplace(key, &impl);
    if (!inserted.second)
      throw std::runtime_error(
          "Overlapping trait implementations: " + trait.text + " for " +
          owner.text + " in modules " + module(inserted.first->second->key) +
          " and " + origin);
  }
}
} // namespace
void check_coherence(const TypeArena &types,
                     const std::vector<CheckedDeclaration> &declarations) {
  check(types.items(), declarations,
        [](const auto &d) { return d.kind == Tag::STraitImplementDef; });
}
void check_coherence(const mulang_vm::TypeMetadata &metadata) {
  if (metadata.present)
    check(metadata.types, metadata.declarations, [](const auto &d) {
      return d.kind == mulang_vm::DeclarationKind::TraitImplementation;
    });
}
} // namespace mulang_frontend
