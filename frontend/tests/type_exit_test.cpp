#include "mulang_frontend/codegen.hpp"
#include "mulang_frontend/parser.hpp"
#include "mulang_frontend/type_exit.hpp"
#include "mulang_vm/loader.hpp"
#include <functional>
#include <iostream>
#include <stdexcept>

using namespace mulang_frontend;
namespace {
void require(bool value, const std::string &message) {
  if (!value)
    throw std::runtime_error(message);
}
CheckResult checked(const std::string &source) {
  auto value = check(parse(source));
  require(value.ok(), value.error);
  return value;
}
void rejects(const std::function<void()> &work, const std::string &fragment) {
  try {
    work();
  } catch (const std::exception &e) {
    require(std::string(e.what()).find("Internal type exit error") !=
                std::string::npos,
            e.what());
    require(std::string(e.what()).find(fragment) != std::string::npos,
            e.what());
    return;
  }
  throw std::runtime_error("expected type exit failure: " + fragment);
}
TypeId add(TypeArena &types, Type type) {
  const auto id = static_cast<TypeId>(types.size());
  types.items().push_back(std::move(type));
  return id;
}
} // namespace
int main() {
  try {
    auto base = checked(
        "record Box[T] { value:T } trait Read { def get(self:Self):Int; } def "
        "id[T](x:T):T{return x;} val array=[1]; val b=Box[Int](2);");
    audit_checked_exit(base);
    // The arena can retain unrelated inference allocations. They are not
    // exported semantic roots and must not invalidate a successful check.
    Type scratch;
    scratch.tag = TypeTag::InferVar;
    scratch.text = "scratch";
    const auto unbound = add(base.types, scratch);
    audit_checked_exit(base);
    for (auto failure : {TypeTag::Unknown, TypeTag::Error, TypeTag::InferVar,
                         TypeTag::Deferred}) {
      for (auto container :
           {TypeTag::Array, TypeTag::Tuple, TypeTag::Func, TypeTag::Record}) {
        auto value = base;
        Type bad;
        bad.tag = failure;
        const auto missing = add(value.types, bad);
        Type nested;
        nested.tag = container;
        nested.children = {missing};
        if (container == TypeTag::Record)
          nested.declaration = value.types[value.globals.find("b")].declaration;
        value.globals.put({"poison", add(value.types, nested)});
        rejects([&] { audit_checked_exit(value); }, "poison/");
        const auto result = generate(std::move(value));
        require(!result.ok() && result.bytes.empty(),
                "poisoned checker result must not generate bytecode");
      }
    }
    auto dimensions = base;
    Type dynamic;
    dynamic.tag = TypeTag::DynDim;
    const auto dyn = add(dimensions.types, dynamic);
    Type tensor;
    tensor.tag = TypeTag::Tensor;
    Type domain;
    domain.tag = TypeTag::EnumDomain;
    domain.text = "DType";
    const auto domain_id = add(dimensions.types, domain);
    Type dtype;
    dtype.tag = TypeTag::EnumValue;
    dtype.text = "F32";
    dtype.children = {domain_id};
    tensor.children = {add(dimensions.types, dtype), dyn};
    dimensions.globals.put({"tensor", add(dimensions.types, tensor)});
    audit_checked_exit(dimensions);
    dimensions.globals.put(
        {"bad", dimensions.types.intern(TypeTag::Array, {dyn})});
    rejects([&] { audit_checked_exit(dimensions); },
            "outside a declared dimension slot");

    TypeId param = -1;
    for (std::size_t i = 1; i < base.types.size(); ++i)
      if (base.types[static_cast<TypeId>(i)].tag == TypeTag::TypeParam) {
        param = static_cast<TypeId>(i);
        break;
      }
    require(param > 0, "generic fixture");
    auto broken = base;
    broken.types.items()[param].binder = 999999;
    rejects([&] { audit_checked_exit(broken); }, "binder");
    broken = base;
    broken.types.items()[param].parameter_index = 999999;
    rejects([&] { audit_checked_exit(broken); }, "owner/binder/kind");
    broken = base;
    broken.binder_declarations.erase(broken.types[param].binder);
    rejects([&] { audit_checked_exit(broken); }, "binder");

    // A cyclic graph with no failed state terminates; a reachable bad sibling
    // is still diagnosed. Worklist traversal must not skip the whole component.
    auto recursive = base;
    Type cycle;
    cycle.tag = TypeTag::Tuple;
    const auto rec = add(recursive.types, cycle);
    recursive.types.items()[rec].children = {rec};
    recursive.globals.put({"recursive", rec});
    audit_checked_exit(recursive);
    recursive.types.items()[rec].children.push_back(unbound);
    rejects([&] { audit_checked_exit(recursive); }, "recursive/");
    auto self = base;
    Type self_type;
    self_type.tag = TypeTag::Self;
    self.globals.put({"illegal_self", add(self.types, self_type)});
    rejects([&] { audit_checked_exit(self); }, "Self outside");

    auto failed = base;
    failed.error = "user type error";
    failed.globals.put({"bad", unbound});
    audit_checked_exit(failed);
    require(generate(std::move(failed)).error == "user type error",
            "preserve the original user diagnostic");

    auto core = core::lower(checked("val x=[1];"));
    const auto bad = add(core.context.types, scratch);
    const auto nested = core.context.types.intern(TypeTag::Array, {bad});
    for (auto &n : core.nodes)
      if (n.tag == core::Op::Array)
        n.type = nested;
    const auto emitted = generate_core(std::move(core));
    require(!emitted.ok() && emitted.bytes.empty() &&
                emitted.error.find("executable Core") != std::string::npos,
            emitted.error);

    auto output =
        generate(checked("def f(x:Int):Int{return x+1;} print(f(2));"));
    require(output.ok(), output.error);
    auto image = mulang_vm::Loader().load_bytes(
        {output.bytes.begin(), output.bytes.end()});
    auto metadata = image.type_metadata;
    audit_public_type_exit(metadata, "test import");
    // Internal scratch types can also survive serialization as unreachable
    // graph nodes, but no public root may refer to them.
    const auto unresolved = static_cast<TypeId>(metadata.types.size());
    metadata.types.push_back(scratch);
    audit_public_type_exit(metadata, "test import");
    Type array;
    array.tag = TypeTag::Array;
    array.children = {unresolved};
    metadata.types.push_back(array);
    metadata.codes[0].result.type =
        static_cast<TypeId>(metadata.types.size() - 1);
    rejects([&] { audit_public_type_exit(metadata, "test import"); },
            "test import");
    rejects([&] { base_from_public_metadata(metadata, image.strings); },
            "public declaration import");
    metadata = image.type_metadata;
    require(!metadata.codes[0].definitions.empty(), "definition fixture");
    metadata.codes[0].complete = false;
    metadata.codes[0].definitions[0].value.type = 0;
    audit_public_type_exit(metadata, "partial CodeTypes");
    metadata.types.push_back(scratch);
    Type nested_public;
    nested_public.tag = TypeTag::Array;
    nested_public.children = {static_cast<TypeId>(metadata.types.size() - 1)};
    metadata.types.push_back(nested_public);
    metadata.codes[0].definitions[0].value.type =
        static_cast<TypeId>(metadata.types.size() - 1);
    rejects([&] { audit_public_type_exit(metadata, "partial CodeTypes"); },
            "definition");
    metadata.codes[0].definitions[0].value.type = 0;
    metadata.codes[0].complete = true;
    rejects([&] { audit_public_type_exit(metadata, "complete CodeTypes"); },
            "definition");
    return 0;
  } catch (const std::exception &e) {
    std::cerr << e.what() << '\n';
    return 1;
  }
}
