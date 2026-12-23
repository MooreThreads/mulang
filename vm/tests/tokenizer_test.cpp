#include "mulang_vm/external_abi.h"
#include <dlfcn.h>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <thread>
#include <unistd.h>
#include <unordered_map>
#include <vector>
namespace {
void require(bool yes, const char *message) {
  if (!yes)
    throw std::runtime_error(message);
}
void integer(std::ofstream &f, uint32_t n) {
  for (int i = 0; i < 4; ++i)
    f.put(char(n >> (8 * i)));
}
void text(std::ofstream &f, const std::string &s) {
  integer(f, s.size());
  f.write(s.data(), s.size());
}
MLGExtValue string(const std::string &s) {
  MLGExtValue v{};
  v.tag = MLG_EXT_STRING;
  v.as.string = {s.data(), uint32_t(s.size())};
  return v;
}
MLGExtValue number(int64_t i) {
  MLGExtValue v{};
  v.tag = MLG_EXT_I64;
  v.as.i64 = i;
  return v;
}
} // namespace
int main(int argc, char **argv) {
  auto path = std::filesystem::temp_directory_path() /
              ("mulang-tokenizer-" + std::to_string(getpid()) + ".bin");
  try {
    require(argc == 2, "tokenizer extension path required");
    {
      std::ofstream f(path, std::ios::binary);
      f.write("MLGBPE1\0", 8);
      integer(f, 1);
      text(f, "(?s).+");
      integer(f, 257);
      for (uint32_t i = 0; i < 256; ++i) {
        integer(f, i);
        text(f, std::string(1, char(i)));
      }
      integer(f, 256);
      text(f, "hi");
      integer(f, 1);
      text(f, "h");
      text(f, "i");
      integer(f, 1);
      integer(f, 257);
      text(f, "<eos>");
    }
    void *library = dlopen(argv[1], RTLD_NOW | RTLD_LOCAL);
    require(library, "dlopen tokenizer");
    auto entry = reinterpret_cast<const MLGExtModule *(*)()>(
        dlsym(library, "mulang_ext_init_v1"));
    require(entry, "entry");
    auto *module = entry();
    require(module->abi_version == MLG_EXT_ABI_VERSION, "module ABI");
    std::unordered_map<std::string, MLGExtCallFn> functions;
    for (unsigned i = 0; i < module->function_count; ++i)
      functions[module->functions[i].name] = module->functions[i].call;
    auto call = [&](const char *name, std::vector<MLGExtValue> args,
                    bool success = true) {
      MLGExtValue out{};
      MLGExtError error{};
      bool ok = functions.at(name)(args.data(), args.size(), &out, &error);
      require(ok == success, ok ? "expected failure" : error.message);
      return out;
    };
    const auto filename = path.string();
    const auto handle = call("open", {string(filename)}).as.i64;
    auto encode = [&](const std::string &s) {
      auto out = call("_encode", {number(handle), string(s)});
      return std::string(out.as.string.data, out.as.string.length);
    };
    require(encode("") == "0\n", "empty input");
    require(encode("hi<eos>!") == "3\n256\n257\n33\n",
            "merge and special token");
    require(encode("e\xCC\x81") == "2\n195\n169\n", "NFC byte encoding");
    require(encode(std::string("a\0b", 3)) == "3\n97\n0\n98\n", "embedded NUL");
    auto piece = call("piece", {number(handle), number(0)});
    require(piece.as.string.length == 1 && piece.as.string.data[0] == 0,
            "raw byte piece");
    piece = call("piece", {number(handle), number(256)});
    require(std::string(piece.as.string.data, piece.as.string.length) == "hi",
            "merged piece");
    std::string invalid(1, char(255));
    call("_encode", {number(handle), string(invalid)}, false);
    call("piece", {number(handle), number(-1)}, false);
    bool isolated = false;
    std::thread thread([&] {
      MLGExtValue args[] = {number(handle), number(1)}, out{};
      MLGExtError error{};
      isolated = !functions.at("piece")(args, 2, &out, &error);
    });
    thread.join();
    require(isolated, "thread-owned tokenizer");
    call("close", {number(handle)});
    call("piece", {number(handle), number(1)}, false);
    call("close", {number(handle)}, false);
    {
      std::ofstream f(path, std::ios::binary);
      f.write("MLG", 3);
    }
    call("open", {string(filename)}, false);
    dlclose(library);
    std::filesystem::remove(path);
    std::cout << "PASS native tokenizer BPE, NFC, special tokens, byte pieces "
                 "and resource errors\n";
  } catch (const std::exception &e) {
    std::filesystem::remove(path);
    std::cerr << e.what() << '\n';
    return 1;
  }
}
