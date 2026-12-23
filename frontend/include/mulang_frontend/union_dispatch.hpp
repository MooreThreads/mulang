#pragma once

#include <algorithm>

#include "mulang_frontend/pattern_types.hpp"

namespace mulang_frontend {
inline std::string union_dispatch_error(
    const TypeArena& types, const std::vector<CheckedDeclaration>& declarations,
    const std::vector<CheckedMember>& members,
    const std::vector<CheckedUnionDispatch>& dispatches) {
  const auto valid = [&](TypeId id) {
    return id > 0 && static_cast<std::size_t>(id) < types.size();
  };
  const auto scalar = [&](TypeId id) {
    const auto tag = types[id].tag;
    return tag == TypeTag::Int || tag == TypeTag::Float ||
           tag == TypeTag::Double || tag == TypeTag::Bool ||
           tag == TypeTag::String || tag == TypeTag::Unit;
  };
  for (const auto& member : members) {
    if (member.union_dispatch < 0) continue;
    if (static_cast<std::size_t>(member.union_dispatch) >= dispatches.size())
      return "invalid union dispatch reference";
    const auto& dispatch = dispatches[member.union_dispatch];
    if (member.site != dispatch.site || member.owner != dispatch.owner ||
        member.name != dispatch.name || member.type != dispatch.signature ||
        member.parameter_count != dispatch.parameter_count ||
        member.field_index >= 0 || member.declaration >= 0 ||
        member.dispatch != dispatch.name)
      return "union dispatch member disagrees with checked evidence";
  }
  for (const auto& dispatch : dispatches) {
    if (!valid(dispatch.owner) || types[dispatch.owner].tag != TypeTag::Union ||
        !valid(dispatch.signature) ||
        types[dispatch.signature].tag != TypeTag::Func)
      return "invalid union dispatch owner or signature";
    const auto& common = types[dispatch.signature].children;
    if (common.empty() || dispatch.parameter_count < 0 ||
        static_cast<std::size_t>(dispatch.parameter_count) >= common.size() ||
        dispatch.self_parameters.size() + 1 != common.size() ||
        dispatch.equality !=
            (dispatch.name == "__eq__" || dispatch.name == "__ne__") ||
        (dispatch.equality && (dispatch.parameter_count != 1 ||
                               common.back() != 4 || dispatch.self_result)))
      return "invalid union dispatch calling convention: " + dispatch.name +
             " parameters=" + std::to_string(dispatch.parameter_count) +
             " signature=" + std::to_string(common.size()) +
             " Self=" + std::to_string(dispatch.self_parameters.size());
    const bool shared =
        !dispatch.identity_only &&
        std::none_of(dispatch.self_parameters.begin(),
                     dispatch.self_parameters.end(),
                     [](bool self) { return self; }) &&
        !dispatch.cases.empty() &&
        std::all_of(dispatch.cases.begin(), dispatch.cases.end(),
                    [&](const auto& entry) {
                      return !entry.builtin &&
                             entry.method.dispatch ==
                                 dispatch.cases.front().method.dispatch;
                    });
    if (dispatch.shared_dispatch != shared)
      return "invalid shared union dispatch evidence";
    const auto& alternatives = types[dispatch.owner].children;
    if (alternatives.size() != dispatch.cases.size())
      return "incomplete union dispatch cases";
    std::vector<TypeId> seen;
    for (const auto& entry : dispatch.cases) {
      const auto& method = entry.method;
      if (!valid(method.owner) || !valid(method.type) ||
          types[method.type].tag != TypeTag::Func ||
          method.site != dispatch.site || method.name != dispatch.name ||
          method.parameter_count != dispatch.parameter_count ||
          method.union_dispatch >= 0 || method.field_index >= 0 ||
          method.dispatch.empty() ||
          std::find(alternatives.begin(), alternatives.end(), method.owner) ==
              alternatives.end() ||
          std::find(seen.begin(), seen.end(), method.owner) != seen.end())
        return "invalid union dispatch case";
      seen.push_back(method.owner);
      if (dispatch.identity_only) {
        if (!dispatch.equality || !entry.builtin || scalar(method.owner) ||
            method.declaration >= 0)
          return "invalid union identity comparison evidence";
      } else if (!dispatch.shared_dispatch &&
                 !pattern_type_testable(types, declarations, method.owner)) {
        return "union dispatch receiver is not runtime-testable";
      }
      if (entry.builtin) {
        if (!dispatch.equality ||
            (!dispatch.identity_only && !scalar(method.owner)) ||
            method.declaration >= 0)
          return "invalid builtin union comparison evidence";
      } else if (method.declaration < 0) {
        const auto tag = types[method.owner].tag;
        if (!dispatch.shared_dispatch ||
            !((tag == TypeTag::Array &&
               (method.name == "length" || method.name == "iter")) ||
              (tag == TypeTag::Iterator &&
               (method.name == "has_next" || method.name == "next")) ||
              (tag == TypeTag::Func && method.name == "apply")))
          return "missing union method declaration evidence";
        const auto& native = types[method.type].children;
        const auto& owner = types[method.owner];
        const bool valid_native =
            method.dispatch == method.name &&
            ((tag == TypeTag::Array && method.name == "length" &&
              native == std::vector<TypeId>{1}) ||
             (tag == TypeTag::Iterator && method.name == "has_next" &&
              native == std::vector<TypeId>{4}) ||
             (tag == TypeTag::Iterator && method.name == "next" &&
              owner.children.size() == 1 && native == owner.children) ||
             (tag == TypeTag::Array && method.name == "iter" &&
              owner.children.size() == 1 && native.size() == 1 &&
              valid(native[0]) && types[native[0]].tag == TypeTag::Iterator &&
              types[native[0]].children == owner.children) ||
             (tag == TypeTag::Func && method.name == "apply" &&
              method.type == method.owner));
        if (!valid_native) return "invalid builtin union method signature";
      } else {
        const auto declaration = std::find_if(
            declarations.begin(), declarations.end(),
            [&](const auto& item) { return item.node == method.declaration; });
        if (declaration == declarations.end() ||
            (declaration->kind != Tag::Method &&
             declaration->kind != Tag::MethodSig))
          return "invalid union method declaration evidence";
        if (method.dispatch != method.name &&
            method.dispatch.compare(0, 7, "@trait:") != 0)
          return "invalid union method dispatch key";
        const auto suffix = ":" + declaration->name;
        if (declaration->name != method.name &&
            (method.dispatch.size() < suffix.size() ||
             method.dispatch.compare(method.dispatch.size() - suffix.size(),
                                     suffix.size(), suffix) != 0))
          return "union method declaration name disagrees with dispatch";
        if (valid(declaration->type) &&
            types[declaration->type].tag == TypeTag::Func &&
            !types[declaration->type].children.empty()) {
          const auto receiver = types[declaration->type].children[0];
          if (valid(receiver) &&
              (types[receiver].tag == TypeTag::Record ||
               types[receiver].tag == TypeTag::Variant) &&
              types[receiver].declaration != types[method.owner].declaration)
            return "union method declaration belongs to another receiver";
        }
      }
      const auto& original = types[method.type].children;
      if (original.size() != common.size())
        return "union method signature arity mismatch: " + dispatch.name +
               " common=" + std::to_string(common.size()) +
               " case=" + std::to_string(original.size());
      for (std::size_t i = 0; i + 1 < common.size(); ++i) {
        const bool self = original[i] == method.owner;
        if (self != dispatch.self_parameters[i] ||
            common[i] != (self ? dispatch.owner : original[i]) ||
            (self && i >= static_cast<std::size_t>(dispatch.parameter_count)))
          return "union method Self parameter evidence mismatch";
      }
      const bool self_result =
          !dispatch.equality && original.back() == method.owner;
      if (self_result != dispatch.self_result ||
          common.back() != (self_result ? dispatch.owner : original.back()) ||
          (self_result &&
           static_cast<std::size_t>(dispatch.parameter_count) + 1 !=
               common.size()))
        return "union method result evidence mismatch";
    }
  }
  return {};
}
}  // namespace mulang_frontend
