#include <sys/wait.h>
#include <unistd.h>

#include <cerrno>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <optional>
#include <sstream>
#include <string>
#include <vector>

#include "../src/fingerprint.hpp"
#include "mulang_aot/aot.hpp"
#include "mulang_frontend/cache.hpp"
#include "mulang_frontend/checker.hpp"
#include "mulang_frontend/codegen.hpp"
#include "mulang_frontend/interfaces.hpp"
#include "mulang_frontend/library.hpp"
#include "mulang_frontend/linker.hpp"
#include "mulang_frontend/parser.hpp"
#include "mulang_frontend/ast_printer.hpp"

#ifdef MULANG_HAS_ACCELERATOR
#include "compiler/device_compiler.hpp"
#endif

#ifndef MULANG_FRONTEND_SOURCE_ROOT
#define MULANG_FRONTEND_SOURCE_ROOT "."
#endif
#ifndef MULANG_FRONTEND_VM_PATH
#define MULANG_FRONTEND_VM_PATH "mulang-vm"
#endif
#ifndef MULANG_AOT_START_PATH
#define MULANG_AOT_START_PATH ""
#endif

namespace {

std::string read_stream(std::istream& input) {
  std::ostringstream buffer;
  buffer << input.rdbuf();
  return buffer.str();
}

bool read_source(const std::string& path, std::string& source) {
  if (path == "-") {
    source = read_stream(std::cin);
    return true;
  }
  std::ifstream input(path, std::ios::binary);
  if (!input) {
    return false;
  }
  source = read_stream(input);
  return true;
}

std::vector<std::string> split_paths(const std::string& value) {
  std::vector<std::string> parts;
  std::size_t start = 0;
  for (std::size_t i = 0; i <= value.size(); ++i) {
    if (i == value.size() || value[i] == ':') {
      if (i > start) {
        parts.push_back(value.substr(start, i - start));
      }
      start = i + 1;
    }
  }
  return parts;
}

std::vector<std::string> default_roots() {
  std::vector<std::string> roots;
  const char* classpath = std::getenv("MULANG_CLASSPATH");
  if (classpath != nullptr) {
    roots = split_paths(classpath);
  }
  if (roots.empty()) {
    const char* home = std::getenv("MULANG_HOME");
    const std::string base = home != nullptr
                                 ? std::string(home)
                                 : std::string(MULANG_FRONTEND_SOURCE_ROOT);
    roots.push_back(base);
    roots.push_back(base + "/stdlib");
  }
  return roots;
}

void usage() {
  std::cerr
      << "usage: mlc [--root DIR]... [MODE] INPUT\n"
         "  INPUT                 compile with C++ and run on the VM\n"
         "  --emit-bytecode INPUT  write MLBC bytes to stdout\n"
         "  --write-bytecode OUT INPUT  write MLBC bytes to a file\n"
         "  --build-library OUT INPUT  precompile a module or a file's "
         "imports\n"
         "  --library FILE        import types and code from a precompiled "
         "MLBC\n"
         "  --no-cache            compile dependency sources without caching\n"
         "  --parse FILE|-        parse one source and print its AST JSON\n"
         "  --print-ast FILE|-    typecheck and print the typed AST\n"
         "  --print-core FILE|-   typecheck, lower and print verified Core IR\n"
         "  --print-musa FILE|-   compile device kernels and print final MUSA\n"
         "  --tree FILE|-         print the canonical parser tree\n"
         "  --link FILE           link a file (imports resolved) and print "
         "AST\n"
         "  --check FILE|-        link and typecheck a file\n"
         "  --link-module NAME    link a dotted module name\n"
         "  --check-module NAME   link and typecheck a dotted module name\n"
         "  --inspect-library FILE  validate an MLLIB v1 artifact\n"
         "  --inspect-interfaces FILE  validate an MLMI v1 artifact\n"
         "  --aot[=asm|obj|exe|so] INPUT -o OUT  emit AArch64 assembly (asm)\n"
         "                         or drive gcc/g++ for object/executable/shared\n"
         "Roots default to MULANG_CLASSPATH, then the repository and stdlib.\n";
}

int run_bytecode(const std::string& bytes) {
  std::string pattern =
      (std::filesystem::temp_directory_path() / "mulang-cpp-XXXXXX").string();
  std::vector<char> path(pattern.begin(), pattern.end());
  path.push_back('\0');
  const int fd = mkstemp(path.data());
  if (fd < 0) {
    std::cerr << "cannot create temporary bytecode file\n";
    return 2;
  }
  struct Remove {
    const char* path;
    ~Remove() { unlink(path); }
  } remove{path.data()};
  std::size_t offset = 0;
  while (offset < bytes.size()) {
    const ssize_t count =
        write(fd, bytes.data() + offset, bytes.size() - offset);
    if (count < 0 && errno == EINTR) {
      continue;
    }
    if (count <= 0) {
      close(fd);
      std::cerr << "cannot write temporary bytecode\n";
      return 2;
    }
    offset += static_cast<std::size_t>(count);
  }
  if (close(fd) != 0) {
    std::cerr << "cannot close temporary bytecode\n";
    return 2;
  }
  const char* configured = std::getenv("MULANG_VM");
  const char* home = std::getenv("MULANG_HOME");
  const auto installed = home ? std::filesystem::path(home) / "bin/mulang-vm"
                              : std::filesystem::path{};
  std::string vm = configured ? configured : MULANG_FRONTEND_VM_PATH;
  if (!configured && !installed.empty() && std::filesystem::exists(installed)) {
    vm = installed.string();
  }
  const pid_t child = fork();
  if (child < 0) {
    std::cerr << "cannot start VM\n";
    return 2;
  }
  if (child == 0) {
    setenv("MULANG_VM_QUIET", "1", 0);
    execlp(vm.c_str(), vm.c_str(), path.data(), static_cast<char*>(nullptr));
    std::cerr << "cannot execute VM: " << vm << '\n';
    _exit(2);
  }
  int status = 0;
  while (waitpid(child, &status, 0) < 0) {
    if (errno != EINTR) {
      return 2;
    }
  }
  return WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
}

}  // namespace

int main(int argc, char** argv) {
  std::string mode;
  std::string input;
  std::vector<std::string> roots;
  std::string interfaces_path;
  std::string library_path;
  std::vector<std::string> library_paths;
  std::string write_interfaces_path;
  std::string output_path;
  std::string aot_format = "exe";
  bool no_cache = false;
#ifdef MULANG_HAS_ACCELERATOR
  mulang_frontend::DeviceCompiler device_compiler =
      [](const mulang_frontend::CheckResult &checked, std::string &error) {
        return mulang::accel::compiler::compile_device_artifacts(checked,
                                                                  error);
      };
#endif
  for (int i = 1; i < argc; ++i) {
    const std::string argument = argv[i];
    if (argument == "--frontend" || argument == "--backend") {
      if (i + 1 >= argc) {
        usage();
        return 2;
      }
      const std::string value = argv[++i];
      if (value != (argument == "--frontend" ? "cpp" : "vm")) {
        std::cerr << "unsupported " << argument << ": " << value << '\n';
        return 2;
      }
    } else if (argument == "--no-cache") {
      no_cache = true;
    } else if (argument == "-o") {
      if (i + 1 >= argc || !output_path.empty()) {
        usage();
        return 2;
      }
      output_path = argv[++i];
    } else if (argument == "--aot" || argument.rfind("--aot=", 0) == 0) {
      if (!mode.empty()) {
        usage();
        return 2;
      }
      mode = "--aot";
      if (argument.size() > 6) aot_format = argument.substr(6);
      if (aot_format != "asm" && aot_format != "obj" && aot_format != "exe" &&
          aot_format != "so") {
        std::cerr << "unsupported --aot format: " << aot_format << '\n';
        return 2;
      }
    } else if (argument == "--write-bytecode" ||
               argument == "--build-library") {
      if (!mode.empty() || i + 1 >= argc) {
        usage();
        return 2;
      }
      mode = argument;
      output_path = argv[++i];
      if (output_path.empty()) {
        usage();
        return 2;
      }
    } else if (argument == "--root") {
      if (i + 1 >= argc) {
        usage();
        return 2;
      }
      roots.push_back(argv[++i]);
    } else if (argument == "--interfaces") {
      if (i + 1 >= argc) {
        usage();
        return 2;
      }
      interfaces_path = argv[++i];
    } else if (argument == "--library") {
      if (i + 1 >= argc) {
        usage();
        return 2;
      }
      library_paths.push_back(argv[++i]);
      if (library_path.empty()) library_path = library_paths.back();
    } else if (argument == "--write-interfaces") {
      if (i + 1 >= argc) {
        usage();
        return 2;
      }
      write_interfaces_path = argv[++i];
    } else if (argument == "--help" || argument == "-h") {
      usage();
      return 0;
    } else if (argument.rfind("--", 0) == 0) {
      if (!mode.empty() ||
           (argument != "--parse" && argument != "--print-ast" &&
           argument != "--print-core" &&
           argument != "--print-musa" &&
           argument != "--tree" &&
           argument != "--link" && argument != "--check" &&
           argument != "--link-module" && argument != "--check-module" &&
           argument != "--inspect-library" &&
           argument != "--inspect-interfaces" &&
           argument != "--emit-bytecode" && argument != "--run")) {
        usage();
        return 2;
      }
      mode = argument;
    } else if (input.empty() && !argument.empty()) {
      input = argument;
    } else {
      usage();
      return 2;
    }
  }
  if (input.empty()) {
    usage();
    return 2;
  }
  if (mode.empty()) {
    mode = "--run";
  }
  if (mode == "--aot" && output_path.empty()) {
    const std::filesystem::path source(input == "-" ? "a.out" : input);
    const std::string stem = source.stem().string().empty() ? "a.out" : source.stem().string();
    if (aot_format == "asm") output_path = stem + ".s";
    else if (aot_format == "obj") output_path = stem + ".o";
    else output_path = stem;
  }
  if (roots.empty()) {
    roots = default_roots();
  }

  auto cache_options = [&]() {
    mulang_frontend::CacheOptions options;
    options.enabled =
        !no_cache && (!std::getenv("MULANG_NO_CACHE") ||
                      std::string(std::getenv("MULANG_NO_CACHE")) != "1");
    options.trace = std::getenv("MULANG_CACHE_TRACE") &&
                    std::string(std::getenv("MULANG_CACHE_TRACE")) == "1";
    if (const char* directory = std::getenv("MULANG_CACHE_DIR"))
      options.directory = directory;
    else {
      const char* home = std::getenv("MULANG_HOME");
      const std::filesystem::path source_root =
          home ? home : MULANG_FRONTEND_SOURCE_ROOT;
      if (std::filesystem::exists(source_root / "frontend/CMakeLists.txt"))
        options.directory = (source_root / "build/cache/cpp").string();
      else if (const char* cache = std::getenv("XDG_CACHE_HOME"))
        options.directory = std::string(cache) + "/mulang/cpp";
      else if (const char* user_home = std::getenv("HOME"))
        options.directory = std::string(user_home) + "/.cache/mulang/cpp";
    }
    if (options.enabled) {
      std::string executable;
      if (read_source("/proc/self/exe", executable) ||
          read_source(argv[0], executable))
        options.producer = mulang_frontend::fingerprint(executable);
#ifdef MULANG_HAS_ACCELERATOR
      // Device code now lives in external tools. Their changes must invalidate
      // dependency artifacts even when the mlc executable itself is unchanged.
      const auto tools = mulang::accel::compiler::default_device_toolchain();
      for (const auto &tool : {tools.dslc, tools.opt, tools.llc}) {
        std::string binary;
        read_source(tool, binary);
        options.producer += ":" + mulang_frontend::fingerprint(tool + binary);
      }
      options.producer += ":" + tools.mcc;
#endif
    }
    return options;
  };
  if (mode == "--inspect-library") {
    std::string data;
    if (!read_source(input, data)) {
      std::cerr << "cannot open " << input << "\n";
      return 2;
    }
    if (data.compare(0, 4, "MLBC") == 0) {
      try {
        const auto library = mulang_frontend::read_compiled_library(data);
        std::cout << "MLBC C++ library: modules=" << library.modules.size()
                  << " types=" << library.checker.types.size()
                  << " globals=" << library.checker.globals.count() << '\n';
        return 0;
      } catch (const std::exception& error) {
        mulang_frontend::Diagnostic diagnostic{mulang_frontend::DiagnosticCode::Library, library_paths.empty() ? input : library_paths.front(), {}, {}, {}};
        diagnostic.origins.push_back({"library", library_paths.empty() ? input : library_paths.front(), library_paths.empty() ? input : library_paths.front(), 0, 0});
        std::cerr << mulang_frontend::diagnostic_report(error.what(), 0, 0, diagnostic) << '\n';
        return 1;
      }
    }
    const mulang_frontend::LibraryReadResult read =
        mulang_frontend::read_library(data);
    if (!read.ok) {
      std::cerr << read.error << "\n";
      return 1;
    }
    std::cout << "MLLIB v1: abi=" << read.library.abi
              << " types=" << read.library.types.size()
              << " symbols=" << read.library.symbols.size()
              << " descriptors=" << read.library.descriptors.size() << "\n";
    return 0;
  }
  if (mode == "--inspect-interfaces") {
    std::string data;
    if (!read_source(input, data)) {
      std::cerr << "cannot open " << input << "\n";
      return 2;
    }
    const mulang_frontend::InterfacesReadResult read =
        mulang_frontend::read_interfaces(data);
    if (!read.ok) {
      std::cerr << read.error << "\n";
      return 1;
    }
    std::cout << "MLMI v1: modules=" << read.modules.size() << "\n";
    return 0;
  }

  std::vector<mulang_frontend::ModuleInterface> externals;
  if (!interfaces_path.empty()) {
    std::string data;
    if (!read_source(interfaces_path, data)) {
      std::cerr << "cannot open " << interfaces_path << "\n";
      return 2;
    }
    const mulang_frontend::InterfacesReadResult read =
        mulang_frontend::read_interfaces(data);
    if (!read.ok) {
      std::cerr << read.error << "\n";
      return 1;
    }
    externals = read.modules;
  }
  mulang_frontend::CheckerBase library_base;
  bool has_library_base = false;
  std::optional<mulang_frontend::CompiledLibrary> compiled_library;
  if (!library_path.empty()) {
    std::string data;
    if (!read_source(library_path, data)) {
      std::cerr << "cannot open " << library_path << "\n";
      return 2;
    }
    if (data.compare(0, 4, "MLBC") == 0) {
      try {
        compiled_library = mulang_frontend::read_compiled_library(data);
        library_base = compiled_library->checker;
        externals.insert(externals.begin(), compiled_library->modules.begin(),
                         compiled_library->modules.end());
        has_library_base = true;
      } catch (const std::exception& error) {
        mulang_frontend::Diagnostic diagnostic{mulang_frontend::DiagnosticCode::Library, library_paths.empty() ? input : library_paths.front(), {}, {}, {}};
        diagnostic.origins.push_back({"library", library_paths.empty() ? input : library_paths.front(), library_paths.empty() ? input : library_paths.front(), 0, 0});
        std::cerr << mulang_frontend::diagnostic_report(error.what(), 0, 0, diagnostic) << '\n';
        return 1;
      }
    } else {
      const mulang_frontend::LibraryReadResult read =
          mulang_frontend::read_library(data);
      if (!read.ok) {
        mulang_frontend::Diagnostic diagnostic{mulang_frontend::DiagnosticCode::Library, library_path, {}, {}, {}};
        std::cerr << mulang_frontend::diagnostic_report(read.error + "; rebuild the library", 0, 0, diagnostic) << '\n';
        return 1;
      }
      library_base = mulang_frontend::base_from_library(read.library);
      has_library_base = true;
    }
  }
  if (library_paths.size() > 1) {
    try {
      if (!compiled_library)
        throw std::runtime_error("Multiple --library inputs require current compiled libraries");
      const auto first_modules = compiled_library->modules.size();
      std::vector<mulang_frontend::CompiledLibrary> libraries{*compiled_library};
      for (std::size_t i = 1; i < library_paths.size(); ++i) {
        std::string bytes;
        if (!read_source(library_paths[i], bytes))
          throw std::runtime_error("cannot open " + library_paths[i]);
        libraries.push_back(mulang_frontend::read_compiled_library(bytes));
      }
      compiled_library = mulang_frontend::combine_libraries(libraries);
      library_base = compiled_library->checker;
      externals.erase(externals.begin(), externals.begin() + first_modules);
      externals.insert(externals.begin(), compiled_library->modules.begin(), compiled_library->modules.end());
    } catch (const std::exception& e) {
      mulang_frontend::Diagnostic diagnostic{mulang_frontend::DiagnosticCode::Library, input, {}, {}, {}};
      for (const auto& path : library_paths) diagnostic.origins.push_back({"library", path, path, 0, 0});
      std::cerr << mulang_frontend::diagnostic_report(e.what(), 0, 0, diagnostic) << '\n';
      return 1;
    }
  }
  auto do_link = [&](const std::string& link_mode, const std::string& target) {
    return mulang_frontend::link_with_modules(link_mode, target, roots,
                                              externals);
  };
  auto write_interfaces = [&](const mulang_frontend::LinkResult& linked) {
    if (write_interfaces_path.empty()) {
      return true;
    }
    const std::string data = mulang_frontend::write_interfaces(linked.modules);
    std::ofstream output(write_interfaces_path, std::ios::binary);
    if (!output) {
      std::cerr << "cannot write " << write_interfaces_path << "\n";
      return false;
    }
    output << data;
    return true;
  };
  auto check_linked = [&](const mulang_frontend::LinkResult& linked) {
    auto checked = has_library_base
      ? mulang_frontend::check_with_base(linked.tree, library_base)
      : mulang_frontend::check(linked.tree);
    if (!checked.ok())
      for (const auto& path : library_paths)
        checked.diagnostic.origins.push_back({"library", path, path, 0, 0});
    return checked;
  };

  if (mode == "--print-core") {
    try {
      mulang_frontend::CheckResult checked;
      if (input == "-") {
        checked = mulang_frontend::check(mulang_frontend::parse(read_stream(std::cin), "<stdin>"));
      } else if (!has_library_base && externals.empty() && write_interfaces_path.empty()) {
        const bool file = std::filesystem::exists(input) ||
                          std::filesystem::path(input).extension() == ".ms";
        checked = mulang_frontend::check_cached(file ? "file" : "module", input, roots, cache_options());
      } else {
        const bool file = std::filesystem::exists(input) ||
                          std::filesystem::path(input).extension() == ".ms";
        const auto linked = do_link(file ? "file" : "module", input);
        if (!linked.ok()) {
          std::cerr << mulang_frontend::link_to_json(linked) << '\n';
          return 1;
        }
        if (!write_interfaces(linked)) return 2;
        checked = check_linked(linked);
      }
      if (!checked.ok()) {
        std::cerr << mulang_frontend::check_to_json(checked) << '\n';
        return 1;
      }
      std::cout << mulang_frontend::core::print(mulang_frontend::core::lower(std::move(checked)));
      return std::cout ? 0 : 2;
    } catch (const mulang_frontend::core::Error& e) {
      std::cerr << "Core error at " << e.span.line << ':' << e.span.column << ": " << e.what() << '\n';
      return 1;
    }
  }

  if (mode == "--print-musa") {
#ifdef MULANG_HAS_ACCELERATOR
    mulang_frontend::CheckResult checked;
    if (input == "-") {
      checked = mulang_frontend::check(
          mulang_frontend::parse(read_stream(std::cin)));
    } else {
      const bool file = std::filesystem::exists(input) ||
                        std::filesystem::path(input).extension() == ".ms";
      const auto linked = do_link(file ? "file" : "module", input);
      if (!linked.ok()) {
        std::cerr << mulang_frontend::link_to_json(linked) << '\n';
        return 1;
      }
      if (!write_interfaces(linked)) return 2;
      checked = check_linked(linked);
    }
    if (!checked.ok()) {
      std::cerr << mulang_frontend::check_to_json(checked) << '\n';
      return 1;
    }
    std::string error;
    const auto sources =
        mulang::accel::compiler::generate_device_sources(checked, error);
    if (!error.empty() || sources.empty()) {
      std::cerr << (error.empty() ? "MUSA codegen produced no device source"
                                 : error) << '\n';
      return 1;
    }
    std::ostringstream musa;
    for (std::size_t i = 0; i < sources.size(); ++i) {
      if (i != 0) musa << "\n\n";
      musa << sources[i].source;
    }
    if (output_path.empty() || output_path == "-") {
      std::cout << musa.str();
      return std::cout ? 0 : 2;
    }
    std::ofstream output(output_path);
    output << musa.str();
    output.close();
    if (!output) {
      std::cerr << "cannot write " << output_path << '\n';
      return 2;
    }
    return 0;
#else
    std::cerr << "Accelerator tools are not available in this build\n";
    return 1;
#endif
  }

  if (mode == "--run" || mode == "--emit-bytecode" ||
      mode == "--write-bytecode" || mode == "--build-library" ||
      mode == "--aot") {
    if (!compiled_library && (has_library_base || !externals.empty())) {
      mulang_frontend::Diagnostic diagnostic{mulang_frontend::DiagnosticCode::Library, input, {}, {}, {}};
      std::cerr << mulang_frontend::diagnostic_report(
          "MLLIB descriptors and MLMI interfaces support checking only; rebuild dependencies with --build-library and use compiled MLBC libraries",
          0, 0, diagnostic) << '\n';
      return 2;
    }
    mulang_frontend::CodegenResult generated;
    const bool file = input == "-" || std::filesystem::exists(input) ||
                      std::filesystem::path(input).extension() == ".ms";
    if (mode == "--build-library") {
      if (input == "-") {
        std::cerr
            << "Library builds require a module or a file containing imports\n";
        return 2;
      }
      generated = mulang_frontend::build_library(
          file ? "file" : "module", input, roots,
          compiled_library
              ? std::vector<mulang_frontend::CompiledLibrary>{*compiled_library}
              : std::vector<mulang_frontend::CompiledLibrary>{}
#ifdef MULANG_HAS_ACCELERATOR
          ,
          device_compiler
#endif
      );
    } else if (input != "-" && !has_library_base &&
               write_interfaces_path.empty()) {
      generated = mulang_frontend::compile_cached(
          file ? "file" : "module", input, roots, cache_options()
#ifdef MULANG_HAS_ACCELERATOR
          , device_compiler
#endif
      );
    } else {
      mulang_frontend::CheckResult checked;
      if (input == "-") {
        checked = mulang_frontend::check(
            mulang_frontend::parse(read_stream(std::cin), "<stdin>"));
      } else {
        const bool file = std::filesystem::exists(input) ||
                          std::filesystem::path(input).extension() == ".ms";
        const auto linked = do_link(file ? "file" : "module", input);
        if (!linked.ok()) {
          std::cerr << "Module/parse error: "
                    << mulang_frontend::link_to_json(linked) << '\n';
          return 1;
        }
        if (!write_interfaces(linked)) {
          return 2;
        }
        checked = check_linked(linked);
      }
      if (!checked.ok()) {
        std::cerr << "Type/parse error: "
                  << mulang_frontend::check_to_json(checked) << '\n';
        return 1;
      }
      generated = compiled_library
                      ? mulang_frontend::generate_with_library(
                            std::move(checked), *compiled_library
#ifdef MULANG_HAS_ACCELERATOR
                            , device_compiler
#endif
                        )
                      : mulang_frontend::generate(std::move(checked)
#ifdef MULANG_HAS_ACCELERATOR
                                                     , device_compiler
#endif
                        );
    }
    if (!generated.ok()) {
      std::cerr << mulang_frontend::diagnostic_report(generated.error, generated.line,
                    generated.column, generated.diagnostic) << '\n';
      return 1;
    }
    if (mode == "--run") {
      return run_bytecode(generated.bytes);
    }
    if (mode == "--aot") {
      mulang_aot::Options options;
      if (aot_format == "asm") options.format = mulang_aot::OutputFormat::Asm;
      else if (aot_format == "obj") options.format = mulang_aot::OutputFormat::Object;
      else if (aot_format == "so") options.format = mulang_aot::OutputFormat::Shared;
      else options.format = mulang_aot::OutputFormat::Executable;
      options.output = output_path;
      options.start_library = MULANG_AOT_START_PATH;
      if (const char* value = std::getenv("MULANG_AOT_START")) options.start_library = value;
      if (const char* value = std::getenv("MULANG_AOT_CC")) options.cc = value;
      if (const char* value = std::getenv("MULANG_AOT_CXX")) options.cxx = value;
      options.keep_asm = std::getenv("MULANG_AOT_KEEP_ASM") != nullptr;
      options.debug = std::getenv("MULANG_AOT_DEBUG") != nullptr;
      const auto result = mulang_aot::compile(generated.bytes, options);
      if (!result.ok) {
        std::cerr << "AOT error: " << result.error << '\n';
        return 1;
      }
      return 0;
    }
    if (mode == "--emit-bytecode") {
      std::cout.write(generated.bytes.data(), generated.bytes.size());
      return std::cout ? 0 : 2;
    }
    std::ofstream output(output_path, std::ios::binary);
    output.write(generated.bytes.data(), generated.bytes.size());
    output.close();
    if (!output) {
      std::cerr << "cannot write " << output_path << '\n';
      return 2;
    }
    return 0;
  }

  if (mode == "--parse" || mode == "--print-ast" || mode == "--tree" ||
      mode == "--check") {
    if ((mode == "--check" || mode == "--print-ast") && input != "-" &&
        !has_library_base &&
        externals.empty() && write_interfaces_path.empty()) {
      const auto checked =
          mulang_frontend::check_cached("file", input, roots, cache_options());
      if (mode == "--print-ast") {
        std::cout << mulang_frontend::pretty_checked_ast(
            checked, isatty(STDOUT_FILENO) != 0);
      } else {
        std::cout << mulang_frontend::check_to_json(checked) << '\n';
      }
      return checked.ok() ? 0 : 1;
    }
    std::string source;
    if (!read_source(input, source)) {
      std::cerr << "cannot open " << input << "\n";
      return 2;
    }
    if (mode == "--parse") {
      auto parsed = mulang_frontend::parse(source, input == "-" ? "<stdin>" : input);
      parsed.error.diagnostic.source = input;
      std::cout << mulang_frontend::to_json(parsed) << "\n";
      return parsed.error.ok() ? 0 : 1;
    }
    if (mode == "--print-ast") {
      if (input == "-") {
        const auto checked =
            mulang_frontend::check(mulang_frontend::parse(source, input == "-" ? "<stdin>" : input));
        std::cout << mulang_frontend::pretty_checked_ast(
            checked, isatty(STDOUT_FILENO) != 0);
        return checked.ok() ? 0 : 1;
      }
      const auto linked = do_link("file", input);
      if (!linked.ok()) {
        std::cout << mulang_frontend::link_to_json(linked) << "\n";
        return 1;
      }
      if (!write_interfaces(linked)) {
        return 2;
      }
      const auto checked = check_linked(linked);
      std::cout << mulang_frontend::pretty_checked_ast(
          checked, isatty(STDOUT_FILENO) != 0);
      return checked.ok() ? 0 : 1;
    }
    if (mode == "--tree") {
      auto parsed = mulang_frontend::parse(source, input == "-" ? "<stdin>" : input);
      parsed.error.diagnostic.source = input;
      if (!parsed.error.ok()) {
        std::cerr << parsed.error.message << " at " << parsed.error.line << ":"
                  << parsed.error.column << "\n";
        return 1;
      }
      std::cout << mulang_frontend::canonical_tree(parsed.arena, parsed.root);
      return 0;
    }
    if (input == "-") {
      const mulang_frontend::CheckResult checked =
          mulang_frontend::check(mulang_frontend::parse(source, input == "-" ? "<stdin>" : input));
      std::cout << mulang_frontend::check_to_json(checked) << "\n";
      return checked.ok() ? 0 : 1;
    }
    const mulang_frontend::LinkResult linked = do_link("file", input);
    if (!linked.ok()) {
      std::cout << mulang_frontend::link_to_json(linked) << "\n";
      return 1;
    }
    if (!write_interfaces(linked)) {
      return 2;
    }
    const mulang_frontend::CheckResult checked = check_linked(linked);
    std::cout << mulang_frontend::check_to_json(checked) << "\n";
    return checked.ok() ? 0 : 1;
  }
  if (mode == "--link" || mode == "--check") {
    const mulang_frontend::LinkResult linked = do_link("file", input);
    if (mode == "--link") {
      if (linked.ok()) {
        write_interfaces(linked);
      }
      std::cout << mulang_frontend::link_to_json(linked) << "\n";
      return linked.ok() ? 0 : 1;
    }
    if (!linked.ok()) {
      std::cout << mulang_frontend::link_to_json(linked) << "\n";
      return 1;
    }
    if (!write_interfaces(linked)) {
      return 2;
    }
    const mulang_frontend::CheckResult checked = check_linked(linked);
    std::cout << mulang_frontend::check_to_json(checked) << "\n";
    return checked.ok() ? 0 : 1;
  }
  if (mode == "--link-module" || mode == "--check-module") {
    if (mode == "--check-module" && !has_library_base && externals.empty() &&
        write_interfaces_path.empty()) {
      const auto checked = mulang_frontend::check_cached("module", input, roots,
                                                         cache_options());
      std::cout << mulang_frontend::check_to_json(checked) << '\n';
      return checked.ok() ? 0 : 1;
    }
    const mulang_frontend::LinkResult linked = do_link("module", input);
    if (mode == "--link-module") {
      if (linked.ok()) {
        write_interfaces(linked);
      }
      std::cout << mulang_frontend::link_to_json(linked) << "\n";
      return linked.ok() ? 0 : 1;
    }
    if (!linked.ok()) {
      std::cout << mulang_frontend::link_to_json(linked) << "\n";
      return 1;
    }
    if (!write_interfaces(linked)) {
      return 2;
    }
    const mulang_frontend::CheckResult checked = check_linked(linked);
    std::cout << mulang_frontend::check_to_json(checked) << "\n";
    return checked.ok() ? 0 : 1;
  }
  usage();
  return 2;
}
