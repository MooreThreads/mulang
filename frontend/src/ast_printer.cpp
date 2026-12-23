#include "mulang_frontend/ast_printer.hpp"

#include <sstream>
#include <string>
#include <vector>

namespace mulang_frontend {
namespace {

namespace color {
// ANSI SGR reset: clear all color and text attributes.
constexpr const char* kReset = "\033[0m";

// Bold green: declarations, names, and string literals.
constexpr const char* kBoldGreen = "\033[1;32m";

// Bold cyan: modules, imports, and field access expressions.
constexpr const char* kBoldCyan = "\033[1;36m";

// Bold yellow: types, parameters, and checker-inferred type annotations.
constexpr const char* kBoldYellow = "\033[1;33m";

// Bold magenta: numeric/boolean literals, subscripts, and control relations.
constexpr const char* kBoldMagenta = "\033[1;35m";

// Bold purple: device kernels and accelerator-specific declarations.
constexpr const char* kBoldPurple = "\033[1;35m";

// Bold blue: statements such as declarations, branches, loops, and returns.
constexpr const char* kBoldBlue = "\033[1;34m";

// Bold white: calls and general expression operators.
constexpr const char* kBoldWhite = "\033[1;37m";

// Gray: AST nodes without a more specific semantic category.
constexpr const char* kGray = "\033[90m";

// Dim white: tree branches, separators, and structural relation labels.
constexpr const char* kDimWhite = "\033[2;37m";
}  // namespace color

struct PrettyItem {
  std::string label;
  NodeId id = 0;
};

std::string inline_ast(const Arena& arena, NodeId id) {
  const Node& node = arena[id];
  switch (node.tag) {
    case Tag::ConstName:
    case Tag::ConstInt:
    case Tag::Name:
    case Tag::EVar:
    case Tag::EInt:
    case Tag::EFloat:
    case Tag::EDouble:
    case Tag::EString:
    case Tag::EBool:
      return node.text;
    case Tag::TIntType:
      return "Int";
    case Tag::TFloatType:
      return "Float";
    case Tag::TDoubleType:
      return "Double";
    case Tag::TBoolType:
      return "Bool";
    case Tag::TStringType:
      return "String";
    case Tag::TUnitType:
      return "Unit";
    case Tag::TAppliedType: {
      std::ostringstream out;
      out << node.text;
      if (!node.children.empty()) {
        const Node& args = arena[node.children[0]];
        out << "[";
        for (std::size_t i = 0; i < args.children.size(); ++i) {
          if (i > 0) {
            out << ", ";
          }
          out << inline_ast(arena, args.children[i]);
        }
        out << "]";
      }
      return out.str();
    }
    case Tag::TypeArg:
    case Tag::ConstArg:
      return node.children.empty() ? node.text
                                   : inline_ast(arena, node.children[0]);
    case Tag::EFieldAccess:
      return node.text;
    default:
      return node.text;
  }
}

std::string pretty_label(const Arena& arena, NodeId id) {
  const Node& node = arena[id];
  switch (node.tag) {
    case Tag::SDef:
      return "Function: " + node.text;
    case Tag::SDeviceDef:
      return "DeviceFunction: " + node.text;
    case Tag::SGenericDef:
      return "GenericFunction: " + node.text;
    case Tag::SExternDef:
      return "Extern: " + node.text;
    case Tag::SImport:
      return "Import";
    case Tag::ImportModule: {
      std::string path;
      if (!node.children.empty()) {
        const Node& parts = arena[node.children[0]];
        for (std::size_t i = 0; i < parts.children.size(); ++i) {
          if (i > 0) {
            path += ".";
          }
          path += arena[parts.children[i]].text;
        }
      }
      if (node.children.size() > 1) {
        const Node& alias = arena[node.children[1]];
        if (alias.tag == Tag::Some && !alias.children.empty()) {
          path += " as " + arena[alias.children[0]].text;
        }
      }
      return "Import: " + path;
    }
    case Tag::SVar:
      return "Var: " + node.text;
    case Tag::Param:
      return "Param: " + node.text;
    case Tag::TNamedType:
      return "Type: " + node.text;
    case Tag::TAppliedType:
      return "Type: " + inline_ast(arena, id);
    case Tag::ECall:
      return "Call";
    case Tag::EFieldAccess:
      return "Field: " + node.text;
    case Tag::ESubscript:
      return "Subscript";
    case Tag::EVar:
      return "Name: " + node.text;
    case Tag::EInt:
      return "Int: " + node.text;
    case Tag::EFloat:
      return "Float: " + node.text;
    case Tag::EDouble:
      return "Double: " + node.text;
    case Tag::EString:
      return "String: \"" + node.text + "\"";
    case Tag::EBool:
      return "Bool: " + node.text;
    case Tag::EBinOp:
      return "Binary: " + node.text;
    case Tag::EUnaryOp:
      return "Unary: " + node.text;
    case Tag::SIf:
      return "If";
    case Tag::SFor:
      return "For: " + node.text;
    case Tag::SWhile:
      return "While";
    case Tag::SReturn:
      return "Return";
    case Tag::SPrint:
      return "Print";
    case Tag::SExpr:
      return "Expr";
    case Tag::SAssign:
      return "Assign: " + node.text;
    case Tag::SSubscriptAssign:
      return "SubscriptAssign";
    case Tag::SModuleDecl:
      return "Module";
    case Tag::List:
      return "List";
    case Tag::Some:
      return "Optional";
    case Tag::None:
      return "None";
    default: {
      std::string label = tag_name(node.tag);
      if (!node.text.empty()) {
        label += ": " + node.text;
      }
      return label;
    }
  }
}

const char* pretty_color(const Arena& arena, NodeId id) {
  const std::string tag = tag_name(arena[id].tag);
  if (tag == "SDeviceDef") {
    return color::kBoldPurple;
  }
  if (tag == "SDef" || tag == "SGenericDef" || tag == "SExternDef") {
    return color::kBoldGreen;
  }
  if (tag == "SImport" || tag == "SModuleDecl") {
    return color::kBoldCyan;
  }
  if (tag == "Param") {
    return color::kBoldYellow;
  }
  if (tag == "TNamedType" || tag == "TAppliedType" ||
      tag == "TIntType" || tag == "TFloatType" ||
      tag == "TDoubleType" || tag == "TBoolType" ||
      tag == "TStringType" || tag == "TUnitType") {
    return color::kBoldYellow;
  }
  if (tag == "EInt" || tag == "EFloat" || tag == "EDouble") {
    return color::kBoldMagenta;
  }
  if (tag == "EString") {
    return color::kBoldGreen;
  }
  if (tag == "EBool") {
    return color::kBoldMagenta;
  }
  if (tag == "EVar" || tag == "Name") {
    return color::kBoldGreen;
  }
  if (tag == "SVar" || tag == "SIf" || tag == "SFor" ||
      tag == "SWhile" || tag == "SReturn" || tag == "SAssign" ||
      tag == "SSubscriptAssign" || tag == "SPrint" || tag == "SExpr") {
    return color::kBoldBlue;
  }
  if (tag == "ECall") {
    return color::kBoldWhite;
  }
  if (tag == "EFieldAccess") {
    return color::kBoldCyan;
  }
  if (tag == "ESubscript") {
    return color::kBoldMagenta;
  }
  if (tag == "EBinOp" || tag == "EUnaryOp") {
    return color::kBoldWhite;
  }
  return color::kGray;
}

const char* relation_color(const std::string& relation) {
  if (relation == "parameters" || relation == "arguments" ||
      relation == "body") {
    return color::kBoldBlue;
  }
  if (relation == "type" || relation == "returns" ||
      relation == "generic_parameters") {
    return color::kBoldYellow;
  }
  if (relation == "condition" || relation == "then" || relation == "else") {
    return color::kBoldMagenta;
  }
  if (relation == "callee" || relation == "object" || relation == "base" ||
      relation == "left" || relation == "right" || relation == "value") {
    return color::kBoldCyan;
  }
  return color::kDimWhite;
}

std::string styled(std::string text, const char* color_code, bool enabled) {
  return enabled ? std::string(color_code) + text + color::kReset : text;
}

void append_flat(const Arena& arena, const std::string& label, NodeId id,
                 std::vector<PrettyItem>& items) {
  const Node& node = arena[id];
  if (node.tag == Tag::None) {
    return;
  }
  if ((node.tag == Tag::Some || node.tag == Tag::PositionalArg ||
       node.tag == Tag::NamedArg || node.tag == Tag::TypeArg ||
       node.tag == Tag::ConstArg) &&
      !node.children.empty()) {
    append_flat(arena, label, node.children[0], items);
    return;
  }
  if (node.tag == Tag::List) {
    for (const NodeId child : node.children) {
      append_flat(arena, label, child, items);
    }
    return;
  }
  items.push_back({label, id});
}

std::vector<PrettyItem> children(const Arena& arena, NodeId id) {
  const Node& node = arena[id];
  std::vector<PrettyItem> items;
  const auto add = [&](const std::string& label, NodeId child) {
    append_flat(arena, label, child, items);
  };
  const auto group = [&](const std::string& label, NodeId child) {
    if (arena[child].tag != Tag::None) {
      items.push_back({label, child});
    }
  };
  switch (node.tag) {
    case Tag::SDef:
      group("parameters", node.children[0]);
      add("returns", node.children[1]);
      group("body", node.children[2]);
      return items;
    case Tag::SDeviceDef:
      add("target", node.children[0]);
      group("parameters", node.children[1]);
      add("returns", node.children[2]);
      group("body", node.children[3]);
      return items;
    case Tag::SGenericDef:
      group("generic_parameters", node.children[0]);
      group("parameters", node.children[1]);
      add("returns", node.children[2]);
      group("body", node.children[3]);
      return items;
    case Tag::SExternDef:
      group("parameters", node.children[0]);
      add("returns", node.children[1]);
      return items;
    case Tag::SModuleDecl:
      add("path", node.children[0]);
      return items;
    case Tag::SImport:
      add("declaration", node.children[0]);
      return items;
    case Tag::ImportModule:
      return items;
    case Tag::Param:
      add("type", node.children[1]);
      return items;
    case Tag::SVar:
      add("type", node.children[1]);
      add("initializer", node.children[2]);
      return items;
    case Tag::ECall:
      add("callee", node.children[0]);
      group("arguments", node.children[1]);
      return items;
    case Tag::EFieldAccess:
      add("object", node.children[0]);
      return items;
    case Tag::ESubscript:
      add("base", node.children[0]);
      add("indices", node.children[1]);
      return items;
    case Tag::EBinOp:
      add("left", node.children[0]);
      add("right", node.children[1]);
      return items;
    case Tag::EUnaryOp:
      add("operand", node.children[0]);
      return items;
    case Tag::SIf:
      add("condition", node.children[0]);
      group("then", node.children[1]);
      add("else", node.children[2]);
      return items;
    case Tag::SFor:
      add("iterable", node.children[0]);
      group("body", node.children[1]);
      return items;
    case Tag::SWhile:
      add("condition", node.children[0]);
      group("body", node.children[1]);
      return items;
    case Tag::SReturn:
      add("value", node.children[0]);
      return items;
    case Tag::SPrint:
    case Tag::SExpr:
      add("value", node.children[0]);
      return items;
    case Tag::SAssign:
      add("value", node.children[0]);
      return items;
    case Tag::SSubscriptAssign:
      add("base", node.children[0]);
      add("index", node.children[1]);
      add("value", node.children[2]);
      return items;
    case Tag::TAppliedType:
      if (!node.children.empty()) {
        group("arguments", node.children[0]);
      }
      return items;
    case Tag::List:
      for (const NodeId child : node.children) {
        append_flat(arena, "", child, items);
      }
      return items;
    case Tag::Some:
      if (!node.children.empty()) {
        items.push_back({"", node.children[0]});
      }
      return items;
    case Tag::EArrayLiteral:
      if (node.children.size() == 2) {
        add("shape", node.children[0]);
        add("stride", node.children[1]);
        return items;
      }
      [[fallthrough]];
    case Tag::ETupleLiteral:
      if (!node.children.empty()) {
        add("elements", node.children[0]);
      }
      return items;
    default:
      for (const NodeId child : node.children) {
        items.push_back({"", child});
      }
      return items;
  }
}

std::string type_text(const TypeArena& types, TypeId id) {
  if (id < 0 || static_cast<std::size_t>(id) >= types.size()) {
    return {};
  }
  const Type& value = types[id];
  switch (value.tag) {
    case TypeTag::Unknown:
      return "Unknown";
    case TypeTag::Int:
      return "Int";
    case TypeTag::Float:
      return "Float";
    case TypeTag::Double:
      return "Double";
    case TypeTag::Bool:
      return "Bool";
    case TypeTag::String:
      return "String";
    case TypeTag::Unit:
      return "Unit";
    case TypeTag::DynDim:
      return "_";
    case TypeTag::ConstInt:
      return value.text;
    case TypeTag::ConstParam:
    case TypeTag::ConstPack:
    case TypeTag::TypeParam:
      return value.text;
    case TypeTag::Tensor: {
      std::string out = "Tensor[";
      for (std::size_t i = 0; i < value.children.size(); ++i) {
        if (i > 0) {
          out += ", ";
        }
        out += type_text(types, value.children[i]);
      }
      return out + "]";
    }
    case TypeTag::Array:
      return "Array[" +
             type_text(types, value.children.empty() ? 0 : value.children[0]) +
             "]";
    case TypeTag::Tuple: {
      std::string out = "Tuple[";
      for (std::size_t i = 0; i < value.children.size(); ++i) {
        if (i > 0) {
          out += ", ";
        }
        out += type_text(types, value.children[i]);
      }
      return out + "]";
    }
    case TypeTag::Func: {
      std::string out = "(";
      for (std::size_t i = 0; i + 1 < value.children.size(); ++i) {
        if (i > 0) {
          out += ", ";
        }
        out += type_text(types, value.children[i]);
      }
      return out + ") -> " + type_text(types, value.children.back());
    }
    default:
      return value.text.empty() ? type_tag_name(value.tag) : value.text;
  }
}

void node(const Arena& arena, NodeId id, std::string prefix, bool last,
          const std::string& relation, bool color_enabled,
          const std::vector<std::string>& annotations, std::string& out) {
  const Node& value = arena[id];
  const bool container = value.tag == Tag::List || value.tag == Tag::Some;
  if (!container || !relation.empty()) {
    out += prefix +
           styled(last ? "└── " : "├── ", color::kDimWhite, color_enabled);
    if (!relation.empty()) {
      out += styled(relation, relation_color(relation), color_enabled);
      if (!container) {
        out += ": ";
      }
    }
    if (!container) {
      out += styled(pretty_label(arena, id), pretty_color(arena, id),
                    color_enabled);
      if (static_cast<std::size_t>(id) < annotations.size() &&
          !annotations[static_cast<std::size_t>(id)].empty()) {
        out += styled(" : ", color::kDimWhite, color_enabled);
        out += styled(annotations[static_cast<std::size_t>(id)],
                      color::kBoldYellow, color_enabled);
      }
    }
    out += "\n";
  }
  const std::string child_prefix = prefix + (last ? "    " : "│   ");
  const auto items = children(arena, id);
  for (std::size_t i = 0; i < items.size(); ++i) {
    node(arena, items[i].id, child_prefix, i + 1 == items.size(),
         items[i].label, color_enabled, annotations, out);
  }
}

std::string module_name(const Arena& arena, NodeId id) {
  const Node& value = arena[id];
  if (value.tag != Tag::SModuleDecl || value.children.empty()) {
    return {};
  }
  const Node& path = arena[value.children[0]];
  std::string result;
  for (std::size_t i = 0; i < path.children.size(); ++i) {
    if (i > 0) {
      result += ".";
    }
    result += arena[path.children[i]].text;
  }
  return result;
}

}  // namespace

std::string pretty_checked_ast(const CheckResult& result, bool color_enabled) {
  if (!result.ok()) {
    return check_to_json(result) + "\n";
  }
  std::vector<std::string> annotations(result.tree.arena.size());
  for (std::size_t i = 0;
       i < result.expression_types.size() && i < annotations.size(); ++i) {
    annotations[i] = type_text(result.types, result.expression_types[i]);
  }
  const Node& root = result.tree.arena[result.tree.root];
  std::string out;
  std::vector<NodeId> declarations = root.children;
  if (!declarations.empty() &&
      result.tree.arena[declarations.front()].tag == Tag::SModuleDecl) {
    out += styled("Module: " +
                      module_name(result.tree.arena, declarations.front()),
                  color::kBoldCyan, color_enabled);
    out += "\n";
    declarations.erase(declarations.begin());
  } else {
    out += styled("Program", color::kBoldCyan, color_enabled) + "\n";
  }
  for (std::size_t i = 0; i < declarations.size(); ++i) {
    node(result.tree.arena, declarations[i], "", i + 1 == declarations.size(),
         "", color_enabled, annotations, out);
  }
  return out;
}

}  // namespace mulang_frontend
