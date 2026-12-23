#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include "mulang_frontend/interfaces.hpp"
#include "mulang_frontend/linker.hpp"

using namespace mulang_frontend;

int main() {
  ModuleInterface dep;
  dep.name = "dep.util";
  dep.exprs.put("inc", "__mod_dep__util__inc");
  dep.expr_exports.put("inc", "__mod_dep__util__inc");
  const std::string bytes = write_interfaces({dep});
  const InterfacesReadResult read = read_interfaces(bytes);
  if (!read.ok || read.modules.size() != 1 ||
      read.modules[0].expr_exports.get("inc") != "__mod_dep__util__inc") {
    std::cerr << "interface roundtrip failed: " << read.error << "\n";
    return 1;
  }
  if (read_interfaces("no").ok) {
    std::cerr << "malformed interfaces accepted\n";
    return 1;
  }

  const std::filesystem::path directory =
      std::filesystem::temp_directory_path() / "mulang-cpp-interfaces";
  std::error_code error;
  std::filesystem::remove_all(directory, error);
  std::filesystem::create_directories(directory / "app", error);
  {
    std::ofstream main(directory / "app" / "main.ms");
    main << "module app.main;\n"
            "import dep.util as util;\n"
            "val x : Int = util.inc(1);\n";
  }
  const LinkResult linked =
      link_with_modules("file", (directory / "app" / "main.ms").string(),
                        {directory.string()}, read.modules);
  if (!linked.ok()) {
    std::cerr << "interface link failed: " << linked.tree.error.message
              << "\n";
    return 1;
  }
  const std::string tree = canonical_tree(linked.tree.arena, linked.tree.root);
  if (tree.find("__mod_dep__util__inc") == std::string::npos) {
    std::cerr << "interface name was not used by the linker\n";
    return 1;
  }
  std::filesystem::remove_all(directory, error);
  std::cout << "interface tests: all checks passed\n";
  return 0;
}
