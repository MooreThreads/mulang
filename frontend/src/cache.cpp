#include "mulang_frontend/cache.hpp"

#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <optional>
#include <utility>

#include "fingerprint.hpp"
#include "mulang_vm/loader.hpp"
#include "snapshot.hpp"

namespace mulang_frontend {
namespace {
namespace fs = std::filesystem;
struct CompileError : std::runtime_error {
  int line, column;
  Diagnostic diagnostic;
  CompileError(const std::string& message, int line, int column, Diagnostic diagnostic)
      : std::runtime_error(message), line(line), column(column), diagnostic(std::move(diagnostic)) {}
};
std::string read(const fs::path& path) {
  std::ifstream stream(path, std::ios::binary);
  if (!stream) throw std::runtime_error("Cannot read " + path.string());
  return {std::istreambuf_iterator<char>(stream),
          std::istreambuf_iterator<char>()};
}
std::string canonical_path(const fs::path& path) {
  return fs::weakly_canonical(fs::absolute(path)).string();
}
std::string module_path(std::string name) {
  std::replace(name.begin(), name.end(), '.', '/');
  return name + ".ms";
}
std::string resolve(const std::string& name,
                    const std::vector<std::string>& roots) {
  for (const auto& root : roots) {
    const auto path = fs::path(root) / module_path(name);
    if (fs::is_regular_file(path)) return canonical_path(path);
  }
  return {};
}
std::string dotted(const Arena& arena, NodeId path) {
  std::string result;
  for (const auto child : arena[path].children) {
    if (!result.empty()) result += '.';
    result += arena[child].text;
  }
  return result;
}
struct Plan {
  std::vector<std::string> requested, roots;
  std::vector<DiagnosticFrame> import_sites;
};
Plan imports(const std::string& mode, const std::string& input,
             const std::vector<std::string>& roots) {
  const auto path =
      mode == "module" ? resolve(input, roots) : canonical_path(input);
  if (path.empty()) throw std::runtime_error("Module not found: " + input);
  auto parsed = parse(read(path));
  parsed.error.diagnostic.source = path;
  if (!parsed.error.ok())
    throw CompileError(parsed.error.message, parsed.error.line,
                       parsed.error.column, parsed.error.diagnostic);
  Plan plan;
  auto entry_root = fs::path(path).parent_path();
  for (const auto statement : parsed.arena[parsed.root].children) {
    const auto& node = parsed.arena[statement];
    if (node.tag == Tag::SModuleDecl) {
      const auto parts = parsed.arena[node.children[0]].children.size();
      for (std::size_t i = 1; i < parts; ++i)
        entry_root = entry_root.parent_path();
    }
    if (node.tag == Tag::SImport) {
      const auto& declaration = parsed.arena[node.children[0]];
      plan.requested.push_back(dotted(parsed.arena, declaration.children[0]));
      plan.import_sites.push_back({"import", plan.requested.back(), path, node.span.line, node.span.column});
    }
  }
  plan.roots.push_back(canonical_path(entry_root));
  for (const auto& root : roots) {
    const auto normalized = canonical_path(root);
    if (std::find(plan.roots.begin(), plan.roots.end(), normalized) ==
        plan.roots.end())
      plan.roots.push_back(normalized);
  }
  return plan;
}
struct Temporary {
  fs::path directory;
  Temporary() {
    auto pattern =
        (fs::temp_directory_path() / "mulang-library-XXXXXX").string();
    std::vector<char> buffer(pattern.begin(), pattern.end());
    buffer.push_back(0);
    if (!mkdtemp(buffer.data()))
      throw std::runtime_error("Cannot create library build directory");
    directory = buffer.data();
  }
  ~Temporary() {
    std::error_code error;
    fs::remove_all(directory, error);
  }
};
void rebase_diagnostic(Diagnostic& diagnostic, const Plan& plan,
                       int* line = nullptr, int* column = nullptr) {
  for (auto& frame : diagnostic.origins) {
    if (fs::path(frame.source).filename() != "__mulang_library__.ms") continue;
    for (const auto& site : plan.import_sites)
      if (site.name == frame.name) {
        if (diagnostic.source == frame.source) {
          diagnostic.source = site.source;
          if (line) *line = site.line;
          if (column) *column = site.column;
        }
        frame = site;
        return;
      }
    if (diagnostic.source == frame.source) diagnostic.source = frame.name;
    frame.source.clear(); frame.line = 0; frame.column = 0;
  }
  const auto source = diagnostic.origins.empty() || diagnostic.origins.front().kind != "import"
                          ? diagnostic.source : diagnostic.origins.front().source;
  if (source.empty()) return;
  for (const auto& site : plan.import_sites)
    if (resolve(site.name, plan.roots) == canonical_path(source)) {
      diagnostic.origins.insert(diagnostic.origins.begin(), site);
      return;
    }
}
CodegenResult build(const Plan &plan,
                    const std::vector<CompiledLibrary> &libraries,
                    DeviceCompiler device_compiler) {
  Temporary temporary;
  const auto path = temporary.directory / "__mulang_library__.ms";
  {
    std::ofstream out(path);
    out << "module __mulang_library__;\n";
    for (std::size_t i = 0; i < plan.requested.size(); ++i)
      out << "import " << plan.requested[i] << " as __library_" << i << ";\n";
    if (!out) throw std::runtime_error("Cannot write library build input");
  }
  std::vector<ModuleInterface> externals;
  std::vector<CompiledLibrary> linked_libraries = libraries;
  if (linked_libraries.size() > 1)
    linked_libraries = {combine_libraries(linked_libraries)};
  for (const auto &library : linked_libraries)
    externals.insert(externals.end(), library.modules.begin(), library.modules.end());
  auto linked = link_with_modules("file", path.string(), plan.roots, externals);
  if (!linked.ok()) {
    CodegenResult result{{}, linked.tree.error.message, linked.tree.error.line, linked.tree.error.column};
    result.diagnostic = linked.tree.error.diagnostic;
    rebase_diagnostic(result.diagnostic, plan, &result.line, &result.column);
    return result;
  }
  linked.modules.erase(
      std::remove_if(linked.modules.begin(), linked.modules.end(),
                     [](const auto& module) {
                       return module.name == "__mulang_library__";
                     }),
      linked.modules.end());
  for (auto& input : linked.inputs) {
    input.path = canonical_path(input.path);
    input.roots.erase(
        std::remove_if(input.roots.begin(), input.roots.end(),
                       [&](const auto& root) {
                         return canonical_path(root) ==
                                canonical_path(temporary.directory);
                       }),
        input.roots.end());
    for (auto& root : input.roots) root = canonical_path(root);
  }
  // Never publish the synthetic build entry in snapshots or portable Core.
  for (auto& node : linked.tree.arena.nodes()) {
    auto& origins = node.span.origins;
    origins.erase(std::remove_if(origins.begin(), origins.end(), [&](const auto& f) {
      return f.source == path.string();
    }), origins.end());
  }
  if (!libraries.empty()) {
    auto result = generate_library_with_libraries(
        std::move(linked.tree), linked.modules, linked.inputs, linked_libraries,
        std::move(device_compiler));
    if (!result.ok()) rebase_diagnostic(result.diagnostic, plan, &result.line, &result.column);
    return result;
  }
  auto checked = check(std::move(linked.tree));
  if (!checked.ok()) {
    CodegenResult result{{}, checked.error, checked.error_line, checked.error_column};
    result.diagnostic = checked.diagnostic;
    rebase_diagnostic(result.diagnostic, plan, &result.line, &result.column);
    return result;
  }
  return generate_library(std::move(checked), linked.modules,
                          linked.inputs, std::move(device_compiler));
}
bool valid(const CompiledLibrary& library, const Plan& plan) {
  if (!plan.requested.empty() && library.inputs.empty()) return false;
  for (const auto& requested : plan.requested) {
    if (std::none_of(
            library.modules.begin(), library.modules.end(),
            [&](const auto& module) { return module.name == requested; }))
      return false;
  }
  for (const auto& input : library.inputs) {
    if (resolve(input.name, input.roots) != input.path ||
        fingerprint(read(input.path)) != input.source)
      return false;
  }
  return true;
}
void atomic_write(const fs::path& path, std::string_view bytes) {
  fs::create_directories(path.parent_path());
  auto pattern = path.string() + ".tmp-XXXXXX";
  std::vector<char> name(pattern.begin(), pattern.end());
  name.push_back(0);
  const int fd = mkstemp(name.data());
  if (fd < 0) throw std::runtime_error("Cannot write cache " + path.string());
  struct Cleanup {
    const char* path;
    ~Cleanup() { unlink(path); }
  } cleanup{name.data()};
  std::size_t offset = 0;
  while (offset < bytes.size()) {
    const auto count = write(fd, bytes.data() + offset, bytes.size() - offset);
    if (count < 0 && errno == EINTR) continue;
    if (count <= 0) {
      close(fd);
      throw std::runtime_error("Cannot write cache " + path.string());
    }
    offset += count;
  }
  if (close(fd) != 0)
    throw std::runtime_error("Cannot close cache " + path.string());
  fs::rename(name.data(), path);
}
}  // namespace

CodegenResult build_library(const std::string &mode, const std::string &input,
                            const std::vector<std::string> &roots,
                            const std::vector<CompiledLibrary> &libraries,
                            DeviceCompiler device_compiler) {
  try {
    Plan plan;
    if (mode == "module") {
      plan.requested = {input};
      for (const auto& root : roots) plan.roots.push_back(canonical_path(root));
    } else
      plan = imports(mode, input, roots);
    return build(plan, libraries, std::move(device_compiler));
  } catch (const CompileError& error) {
    CodegenResult result{{}, error.what(), error.line, error.column};
    result.diagnostic = error.diagnostic;
    return result;
  } catch (const std::exception& error) {
    return {{}, error.what(), 0, 0};
  }
}
namespace {
struct PreparedCompilation {
  CheckResult checked;
  std::optional<CompiledLibrary> library;
};
PreparedCompilation prepare(const std::string &mode, const std::string &input,
                            const std::vector<std::string> &roots,
                            const CacheOptions &options, bool build_cache,
                            const DeviceCompiler &device_compiler) {
  try {
    auto compile_source = [&]() {
      const auto linked = link(mode, input, roots);
      return PreparedCompilation{check(linked.tree), {}};
    };
    if (!options.enabled || options.directory.empty() ||
        options.producer.empty())
      return compile_source();
    const auto plan = imports(mode, input, roots);
    if (plan.requested.empty()) return compile_source();
    snapshot::Writer key;
    key.text("mulang-cpp-cache-v23-diagnostics");
    key.text(options.producer);
    key.count(plan.roots.size());
    for (const auto& root : plan.roots) key.text(root);
    key.count(plan.requested.size());
    for (const auto& name : plan.requested) key.text(name);
    const auto path =
        fs::path(options.directory) / (fingerprint(key.bytes) + ".mlgb");
    std::optional<CompiledLibrary> library;
    try {
      if (fs::is_regular_file(path)) {
        auto candidate = read_compiled_library(read(path));
        bool artifacts_ready = true;
        if (device_compiler) {
          const auto image = mulang_vm::Loader().load_bytes(
              {candidate.bytes.begin(), candidate.bytes.end()});
          artifacts_ready = std::all_of(
              image.device_kernels.begin(), image.device_kernels.end(),
              [](const auto &kernel) { return !kernel.artifact.empty(); });
        }
        // Check-only calls can reuse the same type graph without a backend.
        // Executable builds must rebuild metadata-only device dependencies.
        if (artifacts_ready && valid(candidate, plan))
          library = std::move(candidate);
      }
    } catch (const std::exception&) { /* An invalid or inaccessible cache is
                                         rebuilt. */
    }
    if (options.trace)
      std::cerr << "C++ dependency cache " << (library ? "hit: " : "miss: ")
                << path.string() << '\n';
    // A check-only invocation can consume an existing library without making
    // dependency code generation a prerequisite for typechecking a cache miss.
    if (!library && !build_cache) return compile_source();
    if (!library) {
      const auto generated = build(plan, {}, device_compiler);
      if (!generated.ok())
        throw CompileError(generated.error, generated.line, generated.column, generated.diagnostic);
      library = read_compiled_library(generated.bytes);
      try {
        atomic_write(path, generated.bytes);
      } catch (const std::exception& error) {
        if (options.trace) std::cerr << error.what() << '\n';
      }
    }
    const auto linked = link_with_modules(mode, input, roots, library->modules);
    if (!linked.ok()) return {check(linked.tree), {}};
    auto checked = check_with_base(linked.tree, library->checker);
    if (!checked.ok()) rebase_diagnostic(checked.diagnostic, plan);
    return {std::move(checked), std::move(library)};
  } catch (const CompileError& error) {
    CheckResult failed;
    failed.error = error.what();
    failed.error_line = error.line;
    failed.error_column = error.column;
    failed.diagnostic = error.diagnostic;
    return {std::move(failed), {}};
  } catch (const std::exception& error) {
    CheckResult failed;
    failed.error = error.what();
    failed.diagnostic.code = DiagnosticCode::Module;
    failed.diagnostic.source = input;
    return {std::move(failed), {}};
  }
}
}  // namespace
CodegenResult compile_cached(const std::string& mode, const std::string& input,
                             const std::vector<std::string>& roots,
                             const CacheOptions& options,
                             DeviceCompiler device_compiler) {
  auto prepared = prepare(mode, input, roots, options, true, device_compiler);
  if (!prepared.checked.ok()) {
    CodegenResult result{{}, prepared.checked.error, prepared.checked.error_line, prepared.checked.error_column};
    result.diagnostic = prepared.checked.diagnostic;
    return result;
  }
  return prepared.library ? generate_with_library(std::move(prepared.checked),
                                                  *prepared.library,
                                                  device_compiler)
                          : generate(std::move(prepared.checked),
                                     std::move(device_compiler));
}
CheckResult check_cached(const std::string& mode, const std::string& input,
                         const std::vector<std::string>& roots,
                         const CacheOptions& options) {
  return prepare(mode, input, roots, options, false, {}).checked;
}
}  // namespace mulang_frontend
