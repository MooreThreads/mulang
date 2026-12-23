#include <algorithm>
#include <cstdlib>
#include <unistd.h>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

#include "mulang_frontend/ast.hpp"
#include "mulang_frontend/checker.hpp"
#include "mulang_frontend/linker.hpp"

namespace {

using namespace mulang_frontend;

struct FieldReader {
  std::string data;
  std::size_t position = 0;
  bool ok = true;

  std::string field() {
    if (!ok) { return std::string(); }
    const std::size_t newline = data.find('\n', position);
    if (newline == std::string::npos) {
      ok = false;
      return std::string();
    }
    std::size_t length = 0;
    for (std::size_t i = position; i < newline; ++i) {
      if (data[i] < '0' || data[i] > '9') {
        ok = false;
        return std::string();
      }
      length = length * 10 + static_cast<std::size_t>(data[i] - '0');
    }
    position = newline + 1;
    if (position + length > data.size()) {
      ok = false;
      return std::string();
    }
    std::string result = data.substr(position, length);
    position += length;
    return result;
  }
};

std::string read_file(const std::string& path, bool& ok) {
  std::ifstream input(path, std::ios::binary);
  if (!input) {
    ok = false;
    return std::string();
  }
  std::ostringstream buffer;
  buffer << input.rdbuf();
  ok = true;
  return buffer.str();
}

std::string expand(std::string value, const std::string& case_dir,
                   const std::string& repo_root) {
  auto replace_all = [](std::string& text, const std::string& from,
                        const std::string& to) {
    std::size_t position = 0;
    while ((position = text.find(from, position)) != std::string::npos) {
      text.replace(position, from.size(), to);
      position += to.size();
    }
  };
  replace_all(value, "${CASE}", case_dir);
  replace_all(value, "${REPO}", repo_root);
  return value;
}

// The fixture stores canonical trees before ${CASE}/${REPO} expansion; re-frame
// the length-prefixed fields after expanding their payloads.
NodeId reframe_node(const std::string& source, std::size_t& position,
                    const std::string& case_dir, const std::string& repo_root,
                    Arena& arena) {
  auto read_field = [&]() -> std::string {
    const auto newline = source.find('\n', position);
    if (newline == std::string::npos) { throw std::runtime_error("bad canonical frame"); }
    const auto length = std::stoull(source.substr(position, newline - position));
    position = newline + 1;
    if (length > source.size() - position) { throw std::runtime_error("truncated canonical frame"); }
    const auto payload = source.substr(position, length);
    position += length;
    return payload;
  };
  const auto tag = read_field();
  const auto text = expand(read_field(), case_dir, repo_root);
  const int count = std::stoi(read_field());
  Tag kind;
  if (!tag_from_name(tag, kind) || count < 0) {
    throw std::runtime_error("bad canonical node");
  }
  std::vector<NodeId> children;
  for (int i = 0; i < count; ++i) {
    children.push_back(reframe_node(source, position, case_dir, repo_root, arena));
  }
  return arena.add(kind, text, std::move(children));
}

void write_expected_node(const Arena& arena, NodeId id, std::string& out) {
  const Node& node = arena[id];
  const auto field = [&](const std::string& value) {
    out += std::to_string(value.size()) + '\n' + value;
  };
  field(tag_name(node.tag));
  // Float payloads in frozen canonical trees are already binary64 bytes.
  // Preserve them verbatim rather than parsing them as source spellings.
  field(node.text);
  field(std::to_string(node.children.size()));
  for (const NodeId child : node.children) { write_expected_node(arena, child, out); }
}

std::string reframe_canonical(const std::string& source,
                              const std::string& case_dir,
                              const std::string& repo_root) {
  Arena arena;
  std::size_t position = 0;
  const NodeId root = reframe_node(source, position, case_dir, repo_root, arena);
  if (position != source.size()) { throw std::runtime_error("trailing canonical data"); }
  // Explicit source migrations, independent of the linked tree under test:
  // Tensor intrinsic markers no longer contain fake '_' parameter types.
  const std::vector<std::string> markers = {
      "__mod_std__tensor__full", "__mod_std__tensor__from_array",
      "__mod_std__tensor__reshape", "__mod_std__tensor__assert_shape"};
  for (std::size_t i = 1; i < arena.size(); ++i) {
    const Node& node = arena[static_cast<NodeId>(i)];
    if (node.tag != Tag::SGenericDef ||
        std::find(markers.begin(), markers.end(), node.text) == markers.end()) {
      continue;
    }
    Node& params = arena[node.children[1]];
    if (params.children.empty()) { continue; }
    if (params.children.size() != 1 ||
        arena[arena[params.children[0]].children[1]].tag != Tag::TNamedType ||
        arena[arena[params.children[0]].children[1]].text != "_") {
      throw std::runtime_error("unexpected historical Tensor marker signature");
    }
    params.children.clear();
  }
  // should_redraw is now declared before its first generic caller. All other
  // declaration order, names, node kinds and payloads remain exact assertions.
  auto& body = arena[root].children;
  const auto find = [&](const std::string& name) {
    return std::find_if(body.begin(), body.end(),
                        [&](NodeId id) { return arena[id].text == name; });
  };
  const auto helper = find("__mod_gui__layer__should_redraw");
  const auto caller = find("__mod_gui__layer__draw_cached_in_bounds");
  if (helper != body.end() && caller != body.end() && helper > caller) {
    const auto offset = caller - body.begin();
    const NodeId id = *helper;
    body.erase(helper);
    body.insert(body.begin() + offset, id);
  }
  std::string out;
  write_expected_node(arena, root, out);
  return out;
}

std::string first_difference(const std::string& expected,
                             const std::string& actual) {
  const std::size_t limit = std::min(expected.size(), actual.size());
  std::size_t i = 0;
  while (i < limit && expected[i] == actual[i]) { ++i; }
  const std::size_t start = i > 40 ? i - 40 : 0;
  std::string out = "at byte " + std::to_string(i) + "\n  expected: ";
  out += expected.substr(start, 100);
  out += "\n  actual:   ";
  out += actual.substr(start, 100);
  return out;
}

int run_bundle(const std::string& repo_root, const std::string& bundle_path,
               int index) {
  bool ok = false;
  const std::string data = read_file(bundle_path, ok);
  if (!ok) {
    std::cerr << "cannot read " << bundle_path << "\n";
    return 1;
  }
  FieldReader reader{data};
  const std::string label = reader.field();
  const std::string operation = reader.field();
  const std::string entry = reader.field();
  const int root_count = std::atoi(reader.field().c_str());
  std::vector<std::string> roots;
  for (int i = 0; i < root_count; ++i) { roots.push_back(reader.field()); }
  const int file_count = std::atoi(reader.field().c_str());
  std::vector<std::pair<std::string, std::string>> files;
  for (int i = 0; i < file_count; ++i) {
    const std::string path = reader.field();
    const std::string content = reader.field();
    files.emplace_back(path, content);
  }
  const std::string expected_stdout = reader.field();
  const std::string expected_tree = reader.field();
  if (!reader.ok) {
    std::cerr << "bundle " << index << ": malformed frames\n";
    return 1;
  }

  const std::filesystem::path case_dir =
      std::filesystem::temp_directory_path() /
      ("mulang-cpp-bundle-" + std::to_string(index) + "-" +
       std::to_string(::getpid()));
  std::error_code error;
  std::filesystem::remove_all(case_dir, error);
  std::filesystem::create_directories(case_dir, error);

  for (const auto& file : files) {
    const std::string path =
        expand(file.first, case_dir.string(), repo_root);
    const std::string content =
        expand(file.second, case_dir.string(), repo_root);
    const std::filesystem::path target =
        std::filesystem::path(case_dir) / path;
    std::filesystem::create_directories(target.parent_path(), error);
    std::ofstream output(target, std::ios::binary);
    output << content;
  }

  std::vector<std::string> expanded_roots;
  for (const std::string& root : roots) {
    expanded_roots.push_back(expand(root, case_dir.string(), repo_root));
  }
  const std::string entry_path =
      (std::filesystem::path(case_dir) /
       expand(entry, case_dir.string(), repo_root))
          .string();
  const LinkResult result = link("file", entry_path, expanded_roots);

  int failures = 0;
  if (operation == "link-error") {
    if (result.ok() || !result.module_error) {
      std::cerr << "bundle " << index << " (" << label
                << "): expected a module error";
      if (result.ok()) {
        std::cerr << " (link succeeded)";
      }
      std::cerr << "\n";
      ++failures;
    }
  } else {
    if (!result.ok()) {
      std::cerr << "bundle " << index << " (" << label
                << "): unexpected error: " << result.tree.error.message
                << "\n";
      ++failures;
    } else {
      const std::string actual =
          canonical_tree(result.tree.arena, result.tree.root);
      const std::string expected = reframe_canonical(
          expected_tree, case_dir.string(), repo_root);
      if (actual != expected) {
        std::cerr << "bundle " << index << " (" << label
                  << "): linked AST mismatch\n"
                  << first_difference(expected, actual) << "\n";
        ++failures;
      }
      // link-ast bundles only assert the rewritten tree; the reference
      // driver does not typecheck them.  Execution and module-check bundles
      // must pass the checker.
      if (operation == "link-ast") {
        std::filesystem::remove_all(case_dir, error);
        return failures;
      }
      const CheckResult checked = check(result.tree);
      if (label == "Module import/export executes") {
        if (checked.ok() || checked.error.find("Expected numeric type") ==
                                std::string::npos) {
          std::cerr << "unconstrained imported arithmetic must be rejected\n";
          ++failures;
        }
      } else if (operation == "module-type-error") {
        if (checked.ok()) {
          std::cerr << "bundle " << index << " (" << label
                    << "): expected a type error\n";
          ++failures;
        }
      } else if (!checked.ok()) {
        std::cerr << "bundle " << index << " (" << label
                  << "): linked type error: " << checked.error << "\n";
        ++failures;
      } else if (operation == "module-check") {
        FieldReader bindings{expected_stdout};
        const int original_count = std::atoi(bindings.field().c_str());
        struct ExpectedBinding { std::string name, type, mutable_flag, initialized; };
        std::vector<ExpectedBinding> globals;
        std::vector<std::string> locals;
        if (label == "checker module generic_record_modules") { locals = {"value"}; }
        if (label == "checker module generic_frontend_modules") { locals = {"flag_value"}; }
        if (label == "checker module const_modules") { locals = {"boxed"}; }
        if (label == "checker module variant_modules") {
          locals = {"flag", "left", "number", "right"};
        }
        for (int b = 0; b < original_count; ++b) {
          ExpectedBinding binding{bindings.field(), bindings.field(),
                                  bindings.field(), bindings.field()};
          if (std::find(locals.begin(), locals.end(), binding.name) == locals.end()) {
            globals.push_back(std::move(binding));
          } else if (checked.globals.find(binding.name) >= 0) {
            std::cerr << "case-local binding escaped: " << binding.name << "\n";
            ++failures;
          }
        }
        if (!bindings.ok || static_cast<int>(globals.size() + locals.size()) !=
                                original_count) {
          std::cerr << "unexpected historical module binding list\n";
          ++failures;
        }
        const int count = static_cast<int>(globals.size());
        if (checked.globals.count() != count) {
          std::cerr << "bundle " << index << " (" << label
                    << "): binding count " << checked.globals.count()
                    << " != " << count << "\n";
          ++failures;
        } else {
          for (const auto& expected_binding : globals) {
            const auto& name = expected_binding.name;
            const auto& type = expected_binding.type;
            const auto& mutable_flag = expected_binding.mutable_flag;
            const auto& initialized = expected_binding.initialized;
            const int found = checked.globals.find(name);
            if (found < 0) {
              std::cerr << "bundle " << index << " (" << label
                        << "): missing binding " << name << "\n";
              ++failures;
              continue;
            }
            const Binding& binding = checked.globals[found];
            if (type_json(checked.types, binding.type) != type ||
                (binding.mutable_binding ? "1" : "0") != mutable_flag ||
                (binding.initialized ? "1" : "0") != initialized) {
              std::cerr << "bundle " << index << " (" << label
                        << "): binding " << name << " mismatch\n";
              ++failures;
            }
          }
        }
      }
    }
  }
  std::filesystem::remove_all(case_dir, error);
  return failures;
}

}  // namespace

int main(int argc, char** argv) {
  if (argc != 2) {
    std::cerr << "usage: frontend-module-test REPO_ROOT\n";
    return 2;
  }
  const std::string repo_root = argv[1];
  const std::string directory = repo_root + "/test/mulang/fixtures/modules";
  std::vector<std::string> bundles;
  std::error_code error;
  for (const auto& entry : std::filesystem::directory_iterator(directory,
                                                               error)) {
    const std::string name = entry.path().filename().string();
    if (name.rfind("bundle-", 0) == 0 && name.size() >= 7 &&
        name.substr(name.size() - 7) == ".frames") {
      bundles.push_back(entry.path().string());
    }
  }
  std::sort(bundles.begin(), bundles.end());
  int failures = 0;
  for (std::size_t i = 0; i < bundles.size(); ++i) {
    failures += run_bundle(repo_root, bundles[i], static_cast<int>(i));
  }
  std::cout << "module fixtures: " << (bundles.size() - failures) << "/"
            << bundles.size() << " bundles, " << failures << " failure(s)\n";
  return failures == 0 ? 0 : 1;
}
