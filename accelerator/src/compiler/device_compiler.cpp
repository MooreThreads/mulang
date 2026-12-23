#include "compiler/device_compiler.hpp"

#include <cerrno>
#include <charconv>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <set>
#include <spawn.h>
#include <sstream>
#include <string>
#include <sys/wait.h>
#include <unistd.h>
#include <utility>
#include <vector>

#include "mulang_frontend/device_ast.hpp"
#include "mulang_vm/image.hpp"

extern char **environ;

#ifndef MULANG_ACCEL_DSLC_PATH
#define MULANG_ACCEL_DSLC_PATH "accel-dslc"
#endif
#ifndef MULANG_ACCEL_OPT_PATH
#define MULANG_ACCEL_OPT_PATH "accel-opt"
#endif
#ifndef MULANG_ACCEL_LLC_PATH
#define MULANG_ACCEL_LLC_PATH "accel-llc"
#endif

namespace mulang::accel::compiler {
namespace {

namespace fs = std::filesystem;

std::string read_text(const fs::path &path);

std::string tool_path(const char *variable, const char *name,
                      const char *fallback) {
  if (const char *configured = std::getenv(variable))
    return configured;
  if (const char *home = std::getenv("MULANG_HOME")) {
    const auto installed = fs::path(home) / "bin" / name;
    if (fs::is_regular_file(installed))
      return installed.string();
  }
  return fallback;
}

bool run_tool(const std::string &tool,
              const std::vector<std::string> &arguments,
              const std::string &stage, const fs::path &log,
              std::string &error) {
  if (tool.empty()) {
    error = stage + " executable is not configured";
    return false;
  }
  std::vector<std::string> command{tool};
  command.insert(command.end(), arguments.begin(), arguments.end());
  std::vector<char *> argv;
  for (auto &argument : command)
    argv.push_back(argument.data());
  argv.push_back(nullptr);

  // No shell expansion: paths, symbols and arguments remain separate argv
  // entries. Capture diagnostics so the frontend can report the failing stage.
  posix_spawn_file_actions_t actions;
  int result = posix_spawn_file_actions_init(&actions);
  if (result != 0) {
    error = "cannot start " + stage + ": " + std::strerror(result);
    return false;
  }
  struct Destroy {
    posix_spawn_file_actions_t &actions;
    ~Destroy() { posix_spawn_file_actions_destroy(&actions); }
  } destroy{actions};
  result = posix_spawn_file_actions_addopen(
      &actions, STDOUT_FILENO, log.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0600);
  if (result == 0)
    result = posix_spawn_file_actions_adddup2(&actions, STDOUT_FILENO,
                                              STDERR_FILENO);
  if (result == 0)
    result = posix_spawn_file_actions_addopen(&actions, STDIN_FILENO,
                                              "/dev/null", O_RDONLY, 0);
  pid_t child = -1;
  if (result == 0)
    result = posix_spawnp(&child, tool.c_str(), &actions, nullptr, argv.data(),
                          environ);
  if (result != 0) {
    error =
        "cannot execute " + stage + " (" + tool + "): " + std::strerror(result);
    return false;
  }
  int status = 0;
  while (waitpid(child, &status, 0) < 0) {
    if (errno == EINTR)
      continue;
    error = "cannot wait for " + stage + ": " + std::strerror(errno);
    return false;
  }
  if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
    error = stage + " failed";
    if (WIFEXITED(status))
      error += " (exit " + std::to_string(WEXITSTATUS(status)) + ")";
    else if (WIFSIGNALED(status))
      error += " (signal " + std::to_string(WTERMSIG(status)) + ")";
    const auto diagnostic = read_text(log);
    if (!diagnostic.empty())
      error += ":\n" + diagnostic;
    return false;
  }
  return true;
}

std::vector<std::uint8_t> read_file(const fs::path &path) {
  std::ifstream input(path, std::ios::binary);
  if (!input)
    return {};
  input.seekg(0, std::ios::end);
  const auto size = input.tellg();
  input.seekg(0, std::ios::beg);
  if (size < 0)
    return {};
  std::vector<std::uint8_t> bytes(static_cast<std::size_t>(size));
  if (!bytes.empty())
    input.read(reinterpret_cast<char *>(bytes.data()), size);
  return input ? bytes : std::vector<std::uint8_t>{};
}

std::string read_text(const fs::path &path) {
  std::ifstream input(path, std::ios::binary);
  if (!input)
    return {};
  std::ostringstream output;
  output << input.rdbuf();
  return input ? output.str() : std::string{};
}

struct LaunchMetadata {
  std::string source_name;
  std::string kernel_name;
  std::string size_name;
  std::uint32_t block_size = 0;
  std::vector<std::pair<std::string, bool>> buffers;
};

bool read_metadata(const fs::path &path, LaunchMetadata &metadata,
                   std::string &error) {
  std::ifstream input(path);
  if (!input) {
    error = "cannot read accel-llc metadata: " + path.string();
    return false;
  }
  std::string version;
  std::getline(input, version);
  if (version != "mulang-device-launch-v1") {
    error = "Unsupported accel-llc metadata format; rebuild accelerator tools";
    return false;
  }
  std::set<std::string> seen;
  std::set<std::string> buffers;
  std::string line;
  while (std::getline(input, line)) {
    std::istringstream fields(line);
    std::string key;
    std::string value;
    if (!(fields >> key >> std::quoted(value))) {
      error = "malformed accel-llc metadata field";
      return false;
    }
    if (key != "buffer" && !seen.insert(key).second) {
      error = "duplicate accel-llc metadata key: " + key;
      return false;
    }
    if (key == "source_name") {
      metadata.source_name = value;
    } else if (key == "kernel_name") {
      metadata.kernel_name = value;
    } else if (key == "size_name") {
      metadata.size_name = value;
    } else if (key == "block_size") {
      const auto parsed = std::from_chars(
          value.data(), value.data() + value.size(), metadata.block_size);
      if (parsed.ec != std::errc{} ||
          parsed.ptr != value.data() + value.size() ||
          metadata.block_size == 0) {
        error = "invalid block_size in accel-llc metadata";
        return false;
      }
    } else if (key == "buffer") {
      std::string direction;
      fields >> direction;
      if (value.empty() || !buffers.insert(value).second ||
          (direction != "input" && direction != "output")) {
        error = "invalid buffer in accel-llc metadata";
        return false;
      }
      metadata.buffers.emplace_back(value, direction == "output");
    } else if (!key.empty()) {
      error = "unknown accel-llc metadata key: " + key;
      return false;
    }
    std::string extra;
    if (fields >> extra) {
      error = "unexpected accel-llc metadata field: " + extra;
      return false;
    }
  }
  if (!input.eof() || metadata.kernel_name.empty() ||
      metadata.size_name.empty() || metadata.block_size == 0 ||
      metadata.buffers.size() < 2) {
    error = "incomplete accel-llc launch metadata";
    return false;
  }
  std::size_t outputs = 0;
  for (const auto &buffer : metadata.buffers)
    outputs += buffer.second ? 1 : 0;
  if (outputs != 1) {
    error = "accel-llc metadata must contain exactly one output buffer";
    return false;
  }
  return true;
}

std::vector<std::string>
device_names(const mulang_frontend::CheckResult &checked) {
  const auto &root = checked.tree.arena[checked.tree.root];
  std::set<std::string> devices;
  for (const auto id : root.children) {
    const auto &node = checked.tree.arena[id];
    if (node.tag == mulang_frontend::Tag::SDeviceDef) {
      devices.insert(node.text);
    }
  }
  std::vector<std::string> names(devices.begin(), devices.end());

  struct Composition {
    std::string name;
    std::string producer;
    std::string consumer;
  };
  std::vector<Composition> compositions;
  const auto composition = [&](mulang_frontend::NodeId id,
                               std::string &producer,
                               std::string &consumer) {
    const auto &value = checked.tree.arena[id];
    if (value.tag != mulang_frontend::Tag::EBinOp || value.text != "GtGt" ||
        value.children.size() != 2)
      return false;
    const auto &left = checked.tree.arena[value.children[0]];
    const auto &right = checked.tree.arena[value.children[1]];
    if (left.tag != mulang_frontend::Tag::EVar ||
        right.tag != mulang_frontend::Tag::EVar)
      return false;
    producer = left.text;
    consumer = right.text;
    return true;
  };
  const auto has_call = [&](auto &&self, mulang_frontend::NodeId id,
                            const std::string &name) -> bool {
    const auto &value = checked.tree.arena[id];
    if (value.tag == mulang_frontend::Tag::ECall &&
        value.children.size() == 2) {
      const auto &callee = checked.tree.arena[value.children[0]];
      if (callee.tag == mulang_frontend::Tag::EVar && callee.text == name)
        return true;
    }
    for (const auto child : value.children)
      if (self(self, child, name))
        return true;
    return false;
  };
  const auto collect = [&](auto &&self, mulang_frontend::NodeId id) -> void {
    const auto &value = checked.tree.arena[id];
    if (value.tag == mulang_frontend::Tag::SVar && value.children.size() >= 3) {
      const auto &initializer = checked.tree.arena[value.children[2]];
      if (initializer.tag == mulang_frontend::Tag::Some &&
          !initializer.children.empty()) {
        std::string producer;
        std::string consumer;
        if (composition(initializer.children[0], producer, consumer) &&
            devices.count(producer) != 0 && devices.count(consumer) != 0) {
          compositions.push_back({value.text, producer, consumer});
        }
      }
    }
    for (const auto child : value.children)
      self(self, child);
  };
  collect(collect, checked.tree.root);
  std::set<std::string> seen(names.begin(), names.end());
  for (const auto &fusion : compositions) {
    if (seen.insert(fusion.name).second &&
        has_call(has_call, checked.tree.root, fusion.name))
      names.push_back(fusion.name);
  }

  std::set<std::string> specialized;
  const auto requires_dsae = [&](const auto &value,
                                 const std::set<std::string> &available) {
    if (value.tag == mulang_frontend::Tag::EVar ||
        value.tag == mulang_frontend::Tag::EInt ||
        value.tag == mulang_frontend::Tag::EFloat ||
        value.tag == mulang_frontend::Tag::EDouble)
      return false;
    if (value.tag == mulang_frontend::Tag::ECall && value.children.size() == 2) {
      const auto &callee = checked.tree.arena[value.children[0]];
      if (callee.tag == mulang_frontend::Tag::EVar &&
          available.count(callee.text) != 0)
        return false;
    }
    return true;
  };
  const auto collect_dsae = [&](auto &&self,
                                mulang_frontend::NodeId id) -> void {
    const auto &value = checked.tree.arena[id];
    if (value.tag == mulang_frontend::Tag::ECall && value.children.size() == 2) {
      const auto &callee = checked.tree.arena[value.children[0]];
      if (callee.tag == mulang_frontend::Tag::EVar &&
          devices.count(callee.text) != 0) {
        const auto &arguments = checked.tree.arena[value.children[1]];
        for (const auto argument : arguments.children) {
          const auto &item = checked.tree.arena[argument];
          if (item.tag == mulang_frontend::Tag::PositionalArg &&
              item.children.size() == 1 &&
              requires_dsae(checked.tree.arena[item.children[0]], devices)) {
            specialized.insert(callee.text + "__dsae_" +
                               std::to_string(value.span.line) + "_" +
                               std::to_string(value.span.column));
            break;
          }
        }
      }
    }
    for (const auto child : value.children)
      self(self, child);
  };
  collect_dsae(collect_dsae, checked.tree.root);
  names.insert(names.end(), specialized.begin(), specialized.end());
  return names;
}

std::vector<mulang_frontend::DeviceArtifact>
compile(const mulang_frontend::CheckResult &checked,
        const DeviceToolchain &tools, bool native, std::string &error) {
  if (!checked.ok()) {
    error = "cannot compile a failed device check result";
    return {};
  }
  const auto names = device_names(checked);
  if (names.empty())
    return {};

  std::string pattern =
      (fs::temp_directory_path() / "mulang-device-tools-XXXXXX").string();
  std::vector<char> directory(pattern.begin(), pattern.end());
  directory.push_back('\0');
  if (!mkdtemp(directory.data())) {
    error = "cannot create device compilation directory";
    return {};
  }
  const fs::path base(directory.data());
  struct Cleanup {
    fs::path path;
    ~Cleanup() {
      std::error_code ignored;
      fs::remove_all(path, ignored);
    }
  } cleanup{base};

  const auto csir_path = base / "program.csir";
  const auto mir_path = base / "program.mir";
  const auto ast_path = base / "program.device-ast";
  {
    std::ofstream file(ast_path, std::ios::binary);
    file << mulang_frontend::write_checked_device_ast(checked);
    file.close();
    if (!file) {
      error = "cannot write checked device AST";
      return {};
    }
  }
  if (!run_tool(tools.dslc,
                {"--checked-ast", ast_path.string(), "-o", csir_path.string()},
                "accel-dslc", base / "dslc.log", error) ||
      !run_tool(tools.opt,
                {"--input-kind=csir",
                 "--passes=OpFusion,SelectLaunchConfig,MapExecution,PlanStorage,convert-csir-to-gir,convert-gir-to-mir",
                 "--emit=mir", csir_path.string(), "-o", mir_path.string()},
                "accel-opt", base / "opt.log", error))
    return {};

  std::vector<mulang_frontend::DeviceArtifact> artifacts;
  for (std::size_t i = 0; i < names.size(); ++i) {
    const auto musa_path = base / ("kernel_" + std::to_string(i) + ".mu");
    const auto metadata_path = base / ("kernel_" + std::to_string(i) + ".meta");
    if (!run_tool(tools.llc,
                  {"--emit=kernel-and-bridge", "--kernel", names[i],
                   "--metadata", metadata_path.string(), mir_path.string(),
                   "-o", musa_path.string()},
                  "accel-llc for " + names[i], base / "llc.log", error))
      return {};

    LaunchMetadata metadata;
    if (!read_metadata(metadata_path, metadata, error))
      return {};
    if (metadata.source_name != names[i]) {
      error = "accel-llc returned metadata for the wrong source function: " +
              metadata.source_name;
      return {};
    }
    const auto source = read_text(musa_path);
    if (source.empty()) {
      error = "accel-llc produced an empty MUSA source for " + names[i];
      return {};
    }
    mulang_frontend::DeviceArtifact artifact;
    artifact.name = names[i];
    artifact.target = "musa";
    artifact.symbol = metadata.kernel_name;
    artifact.block_size = metadata.block_size;
    artifact.source = source;
    for (const auto &buffer : metadata.buffers) {
      artifact.arguments.push_back(
          {1, static_cast<std::uint8_t>(
                  buffer.second ? mulang_vm::DeviceArgDirection::Output
                                : mulang_vm::DeviceArgDirection::Input)});
    }
    if (native) {
      const auto artifact_path = base / ("kernel_" + std::to_string(i) + ".so");
      if (!run_tool(tools.mcc,
                    {"-shared", "-fPIC", "-I/usr/local/musa/include",
                     musa_path.string(), "-L/usr/local/musa/lib", "-lmusart",
                     "-Wl,-rpath,/usr/local/musa/lib", "-o",
                     artifact_path.string()},
                    "MUSA compiler for " + names[i], base / "mcc.log", error))
        return {};
      artifact.binary = read_file(artifact_path);
      if (artifact.binary.empty()) {
        error = "MUSA compiler produced an empty artifact for " + names[i];
        return {};
      }
    }
    artifacts.push_back(std::move(artifact));
  }
  return artifacts;
}

std::vector<mulang_frontend::DeviceArtifact>
run_pipeline(const mulang_frontend::CheckResult &checked,
             const DeviceToolchain &tools, bool native, std::string &error) {
  error.clear();
  try {
    return compile(checked, tools, native, error);
  } catch (const std::exception &exception) {
    error = exception.what();
    return {};
  }
}

} // namespace

DeviceToolchain default_device_toolchain() {
  return {tool_path("MULANG_ACCEL_DSLC", "accel-dslc", MULANG_ACCEL_DSLC_PATH),
          tool_path("MULANG_ACCEL_OPT", "accel-opt", MULANG_ACCEL_OPT_PATH),
          tool_path("MULANG_ACCEL_LLC", "accel-llc", MULANG_ACCEL_LLC_PATH),
          tool_path("MULANG_MCC", "mcc", "/usr/local/musa/bin/mcc")};
}

std::vector<mulang_frontend::DeviceArtifact>
compile_device_artifacts(const mulang_frontend::CheckResult &checked,
                         const DeviceToolchain &tools, std::string &error) {
  return run_pipeline(checked, tools, true, error);
}

std::vector<mulang_frontend::DeviceArtifact>
compile_device_artifacts(const mulang_frontend::CheckResult &checked,
                         std::string &error) {
  return compile_device_artifacts(checked, default_device_toolchain(), error);
}

std::vector<mulang_frontend::DeviceArtifact>
generate_device_sources(const mulang_frontend::CheckResult &checked,
                        std::string &error) {
  return run_pipeline(checked, default_device_toolchain(), false, error);
}

} // namespace mulang::accel::compiler
