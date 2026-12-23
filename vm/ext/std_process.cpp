#include "mulang_vm/external_abi.h"

#include <cerrno>
#include <cstdlib>
#include <cstdio>
#include <filesystem>
#include <iostream>
#include <string>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>
#include <string_view>
#include <memory>

namespace {
thread_local std::string storage;

bool fail(MLGExtError* error, const char* message) {
  if (error != nullptr) { error->message = message; }
  return false;
}
bool text(MLGExtValue* result, std::string value) {
  storage = std::move(value); result->tag = MLG_EXT_STRING;
  result->as.string.data = storage.data(); result->as.string.length = static_cast<uint32_t>(storage.size()); return true;
}
bool unit(MLGExtValue* result) { result->tag = MLG_EXT_UNIT; return true; }
bool string_arg(const MLGExtValue* args, uint32_t argc, std::string& value, MLGExtError* error) {
  if (argc != 1 || args[0].tag != MLG_EXT_STRING) { return fail(error, "process function expects one String argument"); }
  value.assign(args[0].as.string.data, args[0].as.string.length);
  if (value.find('\0') != std::string::npos) { return fail(error, "process argument must not contain NUL"); }
  return true;
}
std::string env(const char* name) { const char* value = std::getenv(name); return value == nullptr ? "" : value; }
bool arguments(const MLGExtValue*, uint32_t argc, MLGExtValue* result, MLGExtError* error) {
  return argc == 0 ? text(result,env("MULANG_VM_ARGUMENTS")) : fail(error,"arguments expects no arguments");
}
bool environment(const MLGExtValue* args, uint32_t argc, MLGExtValue* result, MLGExtError* error) {
  std::string name; if (!string_arg(args,argc,name,error)) { return false; } return text(result,env(name.c_str()));
}
bool working_directory(const MLGExtValue*, uint32_t argc, MLGExtValue* result, MLGExtError* error) {
  if (argc != 0) { return fail(error,"working_directory expects no arguments"); }
  std::error_code code; const auto path = std::filesystem::current_path(code);
  return code ? fail(error,"cannot read working directory") : text(result,path.string());
}
bool executable(const MLGExtValue*, uint32_t argc, MLGExtValue* result, MLGExtError* error) {
  return argc == 0 ? text(result,env("MULANG_VM_EXECUTABLE")) : fail(error,"executable expects no arguments");
}
bool temporary_file(const MLGExtValue*, uint32_t argc, MLGExtValue* result, MLGExtError* error) {
  if (argc != 0) { return fail(error,"temporary_file expects no arguments"); }
  const std::string pattern = "/tmp/mulang_compiled_XXXXXX";
  std::vector<char> path(pattern.begin(),pattern.end()); path.push_back('\0');
  const int fd = mkstemp(path.data());
  if (fd < 0) { return fail(error,"cannot create temporary file"); }
  close(fd); return text(result,path.data());
}
bool remove_file(const MLGExtValue* args, uint32_t argc, MLGExtValue* result, MLGExtError* error) {
  std::string path; if (!string_arg(args,argc,path,error)) { return false; }
  std::error_code code; std::filesystem::remove(path,code);
  return code ? fail(error,"cannot remove temporary file") : unit(result);
}
bool run_vm(const MLGExtValue* args, uint32_t argc, MLGExtValue* result, MLGExtError* error) {
  std::string path; if (!string_arg(args,argc,path,error)) { return false; }
  const std::string vm = env("MULANG_VM_EXECUTABLE");
  if (vm.empty()) { return fail(error,"VM executable unavailable"); }
  std::cout.flush(); std::cerr.flush();
  const pid_t pid = fork();
  if (pid < 0) { return fail(error,"cannot start bytecode program"); }
  if (pid == 0) {
    setenv("MULANG_VM_QUIET","1",1);
    execl(vm.c_str(),vm.c_str(),path.c_str(),static_cast<char*>(nullptr)); _exit(127);
  }
  int status = 0; pid_t waited;
  do { waited = waitpid(pid,&status,0); } while (waited < 0 && errno == EINTR);
  if (waited < 0) { return fail(error,"cannot wait for bytecode program"); }
  result->tag = MLG_EXT_I64; result->as.i64 = WIFEXITED(status) ? WEXITSTATUS(status) : 128+WTERMSIG(status); return true;
}
bool exit_process(const MLGExtValue* args, uint32_t argc, MLGExtValue*, MLGExtError* error) {
  if (argc != 1 || args[0].tag != MLG_EXT_I64 || args[0].as.i64 < 0 || args[0].as.i64 > 255) { return fail(error,"exit expects a status from 0 to 255"); }
  std::cout.flush(); std::cerr.flush(); std::exit(static_cast<int>(args[0].as.i64));
}
bool decode(const MLGExtStringView& input, std::vector<std::string>& output) {
  const std::string_view bytes(input.data, input.length); size_t position = 0;
  const auto field = [&bytes, &position](std::string& value) {
    size_t size = 0, digits = 0;
    while (position < bytes.size() && bytes[position] != '\n') {
      const char digit = bytes[position++];
      if (digit < '0' || digit > '9' || size > bytes.size() / 10) { return false; }
      size = size * 10 + static_cast<size_t>(digit - '0'); ++digits;
    }
    if (!digits || position == bytes.size() || size > bytes.size() - ++position) { return false; }
    value.assign(bytes.substr(position, size)); position += size;
    return value.find('\0') == std::string::npos;
  };
  std::string count_text;
  if (!field(count_text) || count_text.empty()) { return false; }
  size_t count = 0;
  for (char digit : count_text) {
    if (digit < '0' || digit > '9' || count > bytes.size() / 10) { return false; }
    count = count * 10 + static_cast<size_t>(digit - '0');
  }
  if (count > bytes.size()) { return false; }
  for (size_t i = 0; i < count; ++i) {
    std::string value; if (!field(value)) { return false; } output.push_back(std::move(value));
  }
  return position == bytes.size();
}
bool execute(const MLGExtValue* args, uint32_t argc, MLGExtValue* result, MLGExtError* error, bool capture) {
  if (argc != 3 || args[0].tag != MLG_EXT_STRING || args[1].tag != MLG_EXT_STRING || args[2].tag != MLG_EXT_STRING) {
    return fail(error, "run_raw expects framed arguments, directory, and framed environment");
  }
  std::vector<std::string> arguments, environment;
  if (!decode(args[0].as.string, arguments) || arguments.empty() || arguments[0].empty()
      || !decode(args[2].as.string, environment) || environment.size() % 2 != 0) {
    return fail(error, "Invalid framed process arguments or environment");
  }
  for (size_t i = 0; i < environment.size(); i += 2) {
    if (environment[i].empty() || environment[i].find('=') != std::string::npos) {
      return fail(error, "Invalid environment variable name");
    }
  }
  const std::string directory(args[1].as.string.data, args[1].as.string.length);
  if (directory.find('\0') != std::string::npos) { return fail(error, "Process directory must not contain NUL"); }
  std::vector<char*> argv;
  for (auto& argument : arguments) { argv.push_back(argument.data()); }
  argv.push_back(nullptr);
  using File = std::unique_ptr<FILE, decltype(&fclose)>;
  File output(capture ? tmpfile() : nullptr, &fclose), errors(capture ? tmpfile() : nullptr, &fclose);
  if (capture && (!output || !errors)) { return fail(error, "Cannot create process capture files"); }
  std::cout.flush(); std::cerr.flush();
  const pid_t pid = fork();
  if (pid < 0) { return fail(error, "Cannot start process"); }
  if (pid == 0) {
    if (capture) {
      const int out_fd = fileno(output.get()), err_fd = fileno(errors.get());
      if (dup2(out_fd, STDOUT_FILENO) < 0 || dup2(err_fd, STDERR_FILENO) < 0) { _exit(126); }
      if (out_fd != STDOUT_FILENO && out_fd != STDERR_FILENO) { close(out_fd); }
      if (err_fd != STDOUT_FILENO && err_fd != STDERR_FILENO) { close(err_fd); }
    }
    if (!directory.empty() && chdir(directory.c_str()) != 0) { perror("process chdir"); _exit(127); }
    for (size_t i = 0; i < environment.size(); i += 2) {
      if (setenv(environment[i].c_str(), environment[i+1].c_str(), 1) != 0) { perror("process environment"); _exit(127); }
    }
    execvp(argv[0], argv.data()); perror("process exec"); _exit(127);
  }
  int status = 0; pid_t waited;
  do { waited = waitpid(pid, &status, 0); } while (waited < 0 && errno == EINTR);
  if (waited < 0) { return fail(error, "Cannot wait for process"); }
  const int exit_status = WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
  if (!capture) { result->tag = MLG_EXT_I64; result->as.i64 = exit_status; return true; }
  // Anonymous files avoid pipe-buffer deadlocks when either output stream is large.
  const auto read_file = [](FILE* file, std::string& value) {
    if (fseek(file, 0, SEEK_SET) != 0) { return false; }
    char buffer[8192]; size_t count;
    while ((count = fread(buffer, 1, sizeof(buffer), file)) != 0) { value.append(buffer, count); }
    return ferror(file) == 0;
  };
  std::string out, err;
  if (!read_file(output.get(), out) || !read_file(errors.get(), err)) { return fail(error, "Cannot read process output"); }
  const auto field = [](const std::string& s) { return std::to_string(s.size()) + "\n" + s; };
  return text(result, field(std::to_string(exit_status)) + field(out) + field(err));
}
bool run_raw(const MLGExtValue* args, uint32_t argc, MLGExtValue* result, MLGExtError* error) {
  return execute(args, argc, result, error, false);
}
bool capture_raw(const MLGExtValue* args, uint32_t argc, MLGExtValue* result, MLGExtError* error) {
  return execute(args, argc, result, error, true);
}
constexpr MLGExtValueTag run_args[] = {MLG_EXT_STRING,MLG_EXT_STRING,MLG_EXT_STRING};
constexpr MLGExtValueTag string_args[] = {MLG_EXT_STRING};
constexpr MLGExtValueTag int_args[] = {MLG_EXT_I64};
MLGExtFunctionDecl functions[] = {
  {"arguments",0,MLG_EXT_STRING,nullptr,arguments,"arguments()"},
  {"environment",1,MLG_EXT_STRING,string_args,environment,"environment(name)"},
  {"working_directory",0,MLG_EXT_STRING,nullptr,working_directory,"working_directory()"},
  {"executable",0,MLG_EXT_STRING,nullptr,executable,"executable()"},
  {"temporary_file",0,MLG_EXT_STRING,nullptr,temporary_file,"temporary_file()"},
  {"remove_file",1,MLG_EXT_UNIT,string_args,remove_file,"remove_file(path)"},
  {"run_vm",1,MLG_EXT_I64,string_args,run_vm,"run_vm(path)"},
  {"exit",1,MLG_EXT_UNIT,int_args,exit_process,"exit(status)"},
  {"run_raw",3,MLG_EXT_I64,run_args,run_raw,"run_raw(arguments, directory, environment)"},
  {"capture_raw",3,MLG_EXT_STRING,run_args,capture_raw,"capture_raw(arguments, directory, environment)"},
};
MLGExtModule module = {MLG_EXT_ABI_VERSION,"std.process",functions,sizeof(functions)/sizeof(functions[0])};
}  // namespace
extern "C" const MLGExtModule* mulang_ext_init_v1(void) { return &module; }
