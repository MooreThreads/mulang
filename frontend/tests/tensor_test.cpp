#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include "mulang_frontend/checker.hpp"
#include "mulang_frontend/linker.hpp"
#include "mulang_frontend/parser.hpp"

using namespace mulang_frontend;

namespace {
int failures = 0;
void expect(bool condition, const std::string& message) {
  if (!condition) {
    std::cerr << "FAIL: " << message << "\n";
    ++failures;
  }
}
}  // namespace

int main(int argc, char** argv) {
  if (argc != 2) {
    std::cerr << "usage: frontend-tensor-test REPO_ROOT\n";
    return 2;
  }
  const std::string root = argv[1];
  const std::vector<std::string> roots = {root, root + "/stdlib"};

  const LinkResult example =
      link("file", root + "/examples/tensor.ms", roots);
  expect(example.ok(), "examples/tensor.ms links: " + example.tree.error.message);
  if (example.ok()) {
    const CheckResult checked = check(example.tree);
    expect(checked.ok(), "examples/tensor.ms checks: " + checked.error);
    const int matrix = checked.globals.find("matrix");
    if (matrix >= 0) {
      const std::string type = type_json(checked.types,
                                         checked.globals[matrix].type);
      expect(type.find("\"Tensor\"") != std::string::npos,
             "matrix has a Tensor type: " + type);
      expect(type.find("\"ConstInt\",2") != std::string::npos &&
                 type.find("\"ConstInt\",3") != std::string::npos,
             "matrix preserves static dimensions: " + type);
    } else {
      expect(false, "matrix binding is present");
    }
    const int output = checked.globals.find("output");
    expect(output >= 0, "generic Tensor pipeline binding is present");
  }

  const LinkResult library =
      link("file", root + "/stdlib/std/tensor.ms", roots);
  expect(library.ok(), "stdlib/std/tensor.ms links: " +
                           library.tree.error.message);
  if (library.ok()) {
    const CheckResult checked = check(library.tree);
    expect(checked.ok(), "stdlib/std/tensor.ms checks: " + checked.error);
  }

  // Static matmul mismatch must be rejected by the deferred Tensor inference.
  const std::string source =
      "from std.tensor import F32, from_array;\n"
      "val a = from_array[F32,2,3]([1.0f,2.0f,3.0f,4.0f,5.0f,6.0f]);\n"
      "val b = from_array[F32,4,2]([1.0f,2.0f,3.0f,4.0f,5.0f,6.0f,7.0f,8.0f]);\n"
      "val c = a.matmul(b);\n";
  const std::filesystem::path directory =
      std::filesystem::temp_directory_path() / "mulang-cpp-tensor-negative";
  std::error_code error;
  std::filesystem::remove_all(directory, error);
  std::filesystem::create_directories(directory, error);
  const std::string path = (directory / "negative.ms").string();
  {
    std::ofstream output(path, std::ios::binary);
    output << source;
  }
  const LinkResult negative = link("file", path, roots);
  expect(negative.ok(), "negative Tensor source links");
  if (negative.ok()) {
    const CheckResult checked = check(negative.tree);
    expect(!checked.ok(), "Tensor matmul inner dimension mismatch is rejected");
  }
  const auto check_source = [&](const std::string& source,
                                 const std::string& name, bool accepted,
                                 const std::string& expected_error =
                                     "Type placeholder '_'") {
    {
      std::ofstream output(path, std::ios::binary);
      output << "from std.tensor import F32, from_array, reshape;\n" << source;
    }
    const LinkResult linked = link("file", path, roots);
    expect(linked.ok(), name + " links");
    if (!linked.ok()) { return; }
    const CheckResult result = check(linked.tree);
    if (accepted) {
      expect(result.ok(), name + ": " + result.error);
    } else {
      expect(!result.ok() && result.error.find(expected_error) !=
                                 std::string::npos,
             name + ": " + result.error);
    }
  };
  check_source(R"(
val x : Tensor[F32, _] = from_array[F32, _]([1.0f, 2.0f], [2]);
val y = reshape[F32, _](x, [2]);
val (_, n) = (y, 1);
match n { case _ => print(n); }
)", "dynamic dimensions and pattern/discard underscores remain supported", true);
  check_source(R"(
def bad[T](x : _, tensor : Tensor[F32, 1]) : Int { return 1; }
)", "Tensor signatures do not enable scalar type placeholders", false);
  check_source(R"(
def bad[T](tensor : Tensor[F32, 1]) : _ { return 1; }
)", "Tensor signatures do not enable return type placeholders", false);
  check_source("var x : Tensor[_, 2];",
               "dynamic dimensions do not enable dtype placeholders", false);
  check_source("val x = from_array[_, 2]([1.0f, 2.0f]);",
               "Tensor calls require a dtype type", false);
  check_source("def bad(x : Tensor[F32, 2147483648]) : Unit { return unit; }",
               "Tensor dimensions reject Int overflow", false,
               "outside Int range");
  std::filesystem::remove_all(directory, error);

  if (failures == 0) {
    std::cout << "tensor tests: all checks passed\n";
  }
  return failures == 0 ? 0 : 1;
}
