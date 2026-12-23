#include "mulang_frontend/cache.hpp"
#include "mulang_vm/loader.hpp"

#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <unistd.h>
#include <utility>
#include <vector>

namespace {
using namespace mulang_frontend;
namespace fs = std::filesystem;

void require(bool condition, const std::string &message) {
  if (!condition)
    throw std::runtime_error(message);
}

struct TemporaryDirectory {
  fs::path path;
  TemporaryDirectory() {
    char pattern[] = "/tmp/mulang-device-compiler-test-XXXXXX";
    const auto directory = mkdtemp(pattern);
    require(directory != nullptr, "cannot create test directory");
    path = directory;
  }
  ~TemporaryDirectory() {
    std::error_code ignored;
    fs::remove_all(path, ignored);
  }
};

void write(const fs::path &path, const std::string &source) {
  std::ofstream out(path);
  out << source;
  require(out.good(), "cannot write " + path.string());
}

mulang_vm::BytecodeImage image(const CodegenResult &result) {
  require(result.ok(), "code generation failed: " + result.error);
  return mulang_vm::Loader().load_bytes(
      {result.bytes.begin(), result.bytes.end()});
}

// Exercise the frontend/backend boundary without requiring a MUSA toolchain.
// The artifact is inspected, never loaded as a native shared library.
DeviceCompiler compiler(int &calls) {
  return [&calls](const CheckResult &checked, std::string &) {
    ++calls;
    std::vector<DeviceArtifact> artifacts;
    for (const auto id : checked.tree.arena[checked.tree.root].children) {
      const auto &node = checked.tree.arena[id];
      if (node.tag != Tag::SDeviceDef)
        continue;
      DeviceArtifact artifact;
      artifact.name = node.text;
      artifact.target = "musa";
      artifact.symbol = "test_kernel";
      artifact.block_size = 256;
      artifact.arguments = {{2, 1}};
      artifact.binary = {1, 2, 3, 4};
      artifact.source = "test MUSA source";
      artifacts.push_back(std::move(artifact));
    }
    require(!artifacts.empty(), "must not recompile imported device artifacts");
    return artifacts;
  };
}

void has_artifact(const CodegenResult &result, std::size_t count = 1) {
  const auto loaded = image(result);
  require(loaded.device_kernels.size() == count, "device artifact count");
  for (const auto &kernel : loaded.device_kernels)
    require(kernel.artifact == std::vector<std::uint8_t>({1, 2, 3, 4}),
            "compiled device bytes must survive library linking");
}

void check_device_calls(const CodegenResult &result, std::size_t count) {
  const auto loaded = image(result);
  std::vector<bool> seen(count, false);
  for (const auto &code : loaded.codes) {
    for (const auto &instruction :
         mulang_vm::instruction_shapes(code.instructions)) {
      const auto pc = instruction.pc;
      if (code.instructions[pc] !=
          static_cast<unsigned>(mulang_vm::Opcode::DeviceCall))
        continue;
      const auto index = unsigned(code.instructions[pc + 3]) |
                         (unsigned(code.instructions[pc + 4]) << 8);
      require(index < count, "DeviceCall must reference a linked artifact");
      seen[index] = true;
    }
  }
  for (bool used : seen)
    require(used, "each linked artifact must have a relocated DeviceCall");
}

const std::string kernel = R"(
@target=musa
def gpu_identity(x:Int):Int { return x; }
export def identity(x:Int):Int { return gpu_identity(x); }
)";

void test() {
  TemporaryDirectory temporary;
  const auto &root = temporary.path;
  const std::vector<std::string> roots{root.string()};
  write(root / "left.ms", "module left; export def left():Int{return 1;}");
  write(root / "right.ms", "module right; export def right():Int{return 2;}");
  const auto left_code = build_library("module", "left", roots);
  const auto right_code = build_library("module", "right", roots);
  require(left_code.ok() && right_code.ok(), "CPU dependencies must build");
  const auto left = read_compiled_library(left_code.bytes);
  const auto right = read_compiled_library(right_code.bytes);

  int calls = 0;
  const auto backend = compiler(calls);
  write(root / "consumer.ms", "module consumer;" + kernel);
  const auto source = link("file", (root / "consumer.ms").string(), roots);
  require(source.ok(), "consumer source must link");
  for (const auto &libraries :
       {std::vector<CompiledLibrary>{}, std::vector<CompiledLibrary>{left},
        std::vector<CompiledLibrary>{left, right}}) {
    const auto result = generate_library_with_libraries(
        source.tree, source.modules, source.inputs, libraries, backend);
    has_artifact(result);
    require(result.musa_sources == std::vector<std::string>{"test MUSA source"},
            "library codegen must return the backend's source");
  }
  require(calls == 3, "backend must run for zero, one and multiple libraries");

  write(root / "gpu.ms", "module gpu; import left;" + kernel);
  auto built = build_library("module", "gpu", roots, {left, right}, backend);
  has_artifact(built);
  require(calls == 4, "build_library must forward the callback");
  auto library = read_compiled_library(built.bytes);

  write(root / "gpu_other.ms", "module gpu_other; import right;" + kernel);
  const auto other = build_library("module", "gpu_other", roots, {}, backend);
  has_artifact(other);
  require(calls == 5, "second GPU library must compile independently");
  const auto other_library = read_compiled_library(other.bytes);
  const auto combined = combine_libraries({library, other_library, library});
  CodegenResult combined_code;
  combined_code.bytes = combined.bytes;
  has_artifact(combined_code, 2);
  check_device_calls(combined_code, 2);

  write(root / "use_both.ms", "import gpu as g; import gpu_other as h; "
                              "print(g.identity(7)); print(h.identity(8));");
  const auto both_linked = link_with_modules(
      "file", (root / "use_both.ms").string(), roots, combined.modules);
  require(both_linked.ok(), "source-free GPU libraries must link");
  const auto both_code = generate_with_library(
      check_with_base(both_linked.tree, combined.checker), combined, backend);
  has_artifact(both_code, 2);
  check_device_calls(both_code, 2);
  require(calls == 5, "merging GPU libraries must preserve compiled artifacts");

  // A consumer of compiled GPU code must retain it without recompiling it.
  write(root / "use.ms", "import gpu as g; print(g.identity(7));");
  const auto linked = link_with_modules("file", (root / "use.ms").string(),
                                        roots, library.modules);
  require(linked.ok(), "consumer must link: " + linked.tree.error.message);
  const auto consumer = generate_with_library(
      check_with_base(linked.tree, library.checker), library, backend);
  has_artifact(consumer);
  require(calls == 5, "imported artifacts must not invoke the backend again");

  write(root / "source.ms", "import left;" + kernel);
  CacheOptions options;
  options.directory = (root / "cache").string();
  options.producer = "device-test-compiler";
  has_artifact(compile_cached("file", (root / "source.ms").string(), roots,
                              options, backend));
  has_artifact(compile_cached("file", (root / "source.ms").string(), roots,
                              options, backend));
  require(calls == 7, "cold and warm caches must compile the local kernel");

  options.directory = (root / "gpu-cache").string();
  // A frontend-only invocation may produce metadata without native artifacts.
  // Such an entry must not hide a later request with a real backend attached.
  const auto without_backend =
      compile_cached("file", (root / "use.ms").string(), roots, options);
  const auto incomplete = image(without_backend);
  require(incomplete.device_kernels.size() == 1 &&
              incomplete.device_kernels[0].artifact.empty(),
          "frontend-only fixture must contain an uncompiled device kernel");
  has_artifact(compile_cached("file", (root / "use.ms").string(), roots,
                              options, backend));
  const int cold_calls = calls;
  has_artifact(compile_cached("file", (root / "use.ms").string(), roots,
                              options, backend));
  require(calls == cold_calls, "warm GPU dependency cache must reuse binaries");

  DeviceCompiler failing = [](const CheckResult &, std::string &error) {
    error = "device backend failure";
    return std::vector<DeviceArtifact>{};
  };
  const auto failed = build_library("module", "gpu", roots, {left}, failing);
  require(!failed.ok() && failed.error == "device backend failure",
          "backend errors must propagate through the library build");

  DeviceCompiler empty = [](const CheckResult &, std::string &) {
    return std::vector<DeviceArtifact>{};
  };
  const auto missing = build_library("module", "gpu", roots, {left}, empty);
  require(!missing.ok() &&
              missing.error.find("no artifact for kernel") != std::string::npos,
          "a backend that silently omits a kernel must fail compilation");

  // Binary qualification must preserve the stdlib ABI names used by Tensor
  // checking, intrinsic specialization, and the VM's String dtype descriptors.
  const std::string source_root = MULANG_SOURCE_ROOT;
  const auto tensors = build_library("module", "std.tensor",
                                     {source_root, source_root + "/stdlib"});
  require(tensors.ok(), tensors.error);
  const auto tensor_libraries =
      combine_libraries({left, read_compiled_library(tensors.bytes)});
  write(root / "tensors.ms", R"(
import std.tensor as tensor;
from std.tensor import F32;
val x=tensor.zeros[F32, _]([3]);
print(x.size());
)");
  const auto tensor_linked = link_with_modules(
      "file", (root / "tensors.ms").string(), roots, tensor_libraries.modules);
  require(tensor_linked.ok(), tensor_linked.tree.error.message);
  const auto tensor_code = generate_with_library(
      check_with_base(tensor_linked.tree, tensor_libraries.checker),
      tensor_libraries);
  const auto tensor_image = image(tensor_code);
  bool found_dtype = false;
  for (const auto& text : tensor_image.strings) found_dtype |= text == "F32";
  require(found_dtype, "std.tensor must retain its canonical String dtype descriptor");
  for (const auto& layout : tensor_image.record_types)
    require(tensor_image.strings.at(layout.name_sid) != "__mod_std__tensor__F32",
            "compile-time enum constants must not regain runtime constructors");
}
} // namespace

int main() {
  try {
    test();
    return 0;
  } catch (const std::exception &error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
