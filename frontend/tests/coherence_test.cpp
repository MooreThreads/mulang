#include "mulang_frontend/codegen.hpp"
#include "mulang_frontend/coherence.hpp"
#include "mulang_frontend/parser.hpp"
#include "mulang_vm/loader.hpp"
#include <algorithm>
#include <functional>
#include <iostream>
#include <stdexcept>
using namespace mulang_frontend;
namespace {
void require(bool v, const std::string &why) {
  if (!v)
    throw std::runtime_error(why);
}
void rejects(const std::function<void()> &work, const std::string &message) {
  try {
    work();
  } catch (const std::exception &e) {
    require(std::string(e.what()).find(message) != std::string::npos, e.what());
    return;
  }
  throw std::runtime_error("missing coherence rejection: " + message);
}
} // namespace
int main() {
  try {
    auto source = check(parse(
        "trait Read{def get(self:Self):Int;}record Box{value:Int}implement "
        "Read for Box{def get(self:Self):Int{return self.value;}}"));
    require(source.ok(), source.error);
    auto output = generate(source);
    require(output.ok(), output.error);
    const auto image = mulang_vm::Loader().load_bytes(
        {output.bytes.begin(), output.bytes.end()});
    auto metadata = image.type_metadata;
    using Kind = mulang_vm::DeclarationKind;
    int implementation = -1;
    for (auto &d : metadata.declarations) {
      if (d.kind == Kind::Trait)
        d.key = "module:5:iface/trait";
      if (d.kind == Kind::Record)
        d.key = "module:5:types/record";
      if (d.kind == Kind::TraitImplementation) {
        d.key = "module:5:iface/impl";
        implementation = d.id;
      }
    }
    require(implementation >= 0, "impl fixture");
    check_coherence(metadata); // Local trait, external target.
    for (auto &d : metadata.declarations)
      if (d.id == implementation)
        d.key = "module:5:types/impl";
    check_coherence(metadata); // External trait, local target.
    auto orphan = metadata;
    for (auto &d : orphan.declarations)
      if (d.id == implementation)
        d.key = "module:5:third/impl";
    rejects([&] { check_coherence(orphan); }, "Orphan trait implementation");
    rejects([&] { base_from_public_metadata(orphan, image.strings); },
            "Orphan trait implementation");
    // Each of these impls is legal in isolation because one module owns the
    // trait and the other owns the type. Their relocated union must fail.
    auto duplicate = metadata;
    for (const auto &d : metadata.declarations)
      if (d.id == implementation) {
        auto second = d;
        second.id = static_cast<int>(metadata.declarations.size());
        second.key = "module:5:iface/other-impl";
        duplicate.declarations.push_back(second);
      }
    rejects([&] { check_coherence(duplicate); },
            "Overlapping trait implementations");
    rejects([&] { base_from_public_metadata(duplicate, image.strings); },
            "Overlapping trait implementations");
    auto damaged = source;
    const auto impl = std::find_if(
        damaged.declarations.begin(), damaged.declarations.end(),
        [](const auto &d) { return d.kind == Tag::STraitImplementDef; });
    impl->target = 0;
    const auto result = generate(std::move(damaged));
    require(!result.ok() && result.bytes.empty() &&
                result.error.find("Coherence") != std::string::npos,
            "Core boundary must reject a damaged impl contract");
    auto generic = check(parse(
        "trait Read{def get(self:Self):Int;}record Box[T]{value:T}implement "
        "Read for Box[U]{def get(self:Self):Int{return 1;}}"));
    require(generic.ok(), generic.error);
    auto head = std::find_if(
        generic.declarations.begin(), generic.declarations.end(),
        [](const auto &d) { return d.kind == Tag::STraitImplementDef; });
    auto specialized = generic.types[head->target];
    specialized.children = {1};
    head->target = static_cast<TypeId>(generic.types.size());
    generic.types.items().push_back(specialized);
    rejects([&] { check_coherence(generic.types, generic.declarations); },
            "specialization is unsupported");
    auto constrained = check(
        parse("trait Bound[N:Int]{def n(self:Self):Int;}trait Read{def "
              "get(self:Self):Int;}record Box[T:Bound[1]]{value:T}implement "
              "Read for Box[U:Bound[1]]{def get(self:Self):Int{return 1;}}"));
    require(constrained.ok(), constrained.error);
    auto constraint =
        std::find_if(constrained.declarations.begin(),
                     constrained.declarations.end(), [](const auto &d) {
                       return d.kind == Tag::TypeParam && d.name == "U";
                     });
    require(constraint != constrained.declarations.end(), "constraint fixture");
    auto bound = constrained.types[constraint->bound];
    auto number = constrained.types[bound.children.at(0)];
    number.text = "2";
    bound.children[0] = static_cast<TypeId>(constrained.types.size());
    constrained.types.items().push_back(number);
    constraint->bound = static_cast<TypeId>(constrained.types.size());
    constrained.types.items().push_back(bound);
    rejects(
        [&] { check_coherence(constrained.types, constrained.declarations); },
        "bounds must match");
    return 0;
  } catch (const std::exception &e) {
    std::cerr << e.what() << '\n';
    return 1;
  }
}
