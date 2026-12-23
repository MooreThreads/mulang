#include "mulang_vm/external_abi.h"
#include "mulang_tensor/backend.h"
#include <dlfcn.h>
#include <cstring>
#include <iostream>
#include <stdexcept>
#include <chrono>
#include <filesystem>
#include <thread>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

void check(bool value, const char* message) { if (!value) throw std::runtime_error(message); }
int main(int argc, char** argv) {
  void* library = nullptr;
  try {
    check(argc == 2, "expected native Tensor module path");
    library = dlopen(argv[1], RTLD_NOW | RTLD_LOCAL);
    check(library, "cannot load native Tensor module");
    const auto init = reinterpret_cast<const MLGExtModule*(*)()>(dlsym(library,"mulang_ext_init_v1"));
    check(init, "missing native module entry point");
    const auto* module = init();
    check(module->abi_version == MLG_EXT_ABI_VERSION && std::strcmp(module->module_name,"std.tensor") == 0, "native module identity");
    check(module->function_count >= 1, "native function count");
    const auto& function = module->functions[0];
    check(std::strcmp(function.name,"argmax") == 0 && function.arity == 1 &&
          function.param_tags[0] == MLG_EXT_TENSOR && function.return_tag == MLG_EXT_I64, "native declared signature");
    const int64_t dims[] = {3,2}, strides[] = {1,3};
    double values[] = {1,2,9,4,5,6};
    MLGTensorView view{MLG_TENSOR_F64,2,dims,strides,0,6,values};
    MLGExtValue argument{}, result{}; MLGExtError error{};
    argument.tag = MLG_EXT_TENSOR; argument.as.tensor = &view;
    check(function.call(&argument,1,&result,&error) && result.tag == MLG_EXT_I64 && result.as.i64 == 4, "strided Tensor argument");
    const int64_t vector_dims[] = {2}, vector_steps[] = {1};
    int64_t exact[] = {INT64_MAX-1,INT64_MAX};
    view = {MLG_TENSOR_I64,1,vector_dims,vector_steps,0,2,exact};
    check(function.call(&argument,1,&result,&error) && result.as.i64 == 1, "exact I64 native result");
    check(exact[0] == INT64_MAX-1 && exact[1] == INT64_MAX, "native input mutated");
    argument.tag = MLG_EXT_F64;
    check(!function.call(&argument,1,&result,&error) && error.message, "invalid native argument accepted");
    check(!function.call(nullptr,0,&result,&error) && error.message, "invalid native arity accepted");
    argument.tag = MLG_EXT_TENSOR;
    const int64_t empty[] = {0}; view.dims = empty;
    check(!function.call(&argument,1,&result,&error) && std::strstr(error.message,"nonempty"), "backend error not forwarded");

    const auto find = [module](const char *name) -> const MLGExtFunctionDecl & {
      for (uint32_t i=0; i<module->function_count; ++i)
        if (std::strcmp(module->functions[i].name,name)==0) return module->functions[i];
      throw std::runtime_error(std::string("missing function: ")+name);
    };
    const auto text_arg = [](const std::string &text) {
      MLGExtValue value{}; value.tag=MLG_EXT_STRING;
      value.as.string={text.data(),static_cast<uint32_t>(text.size())}; return value;
    };
    const auto id_arg = [](int64_t id) {
      MLGExtValue value{}; value.tag=MLG_EXT_I64; value.as.i64=id; return value;
    };
    const auto call = [&](const char *name, std::vector<MLGExtValue> arguments) {
      MLGExtValue output{};
      check(find(name).call(arguments.data(),arguments.size(),&output,&error),
            error.message ? error.message : name);
      return output;
    };
    const auto bytes = [](MLGExtValue value) {
      check(value.tag==MLG_EXT_STRING,"expected serialized checkpoint");
      return std::string(value.as.string.data,value.as.string.length);
    };
    const auto wait = [&](int64_t id) {
      const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(5);
      int status=0;
      while ((status=call("load_poll",{id_arg(id)}).as.i64)==0) {
        check(std::chrono::steady_clock::now()<deadline,"background load timed out");
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
      }
      return status;
    };
    char directory[]="/tmp/mulang-checkpoint-jobs-XXXXXX";
    check(mkdtemp(directory),"create checkpoint job fixture directory");
    const std::string path=std::string(directory)+"/weights.pt";
    view={MLG_TENSOR_I64,1,vector_dims,vector_steps,0,2,exact};
    const std::string snapshot=bytes(call("_snapshot",{argument}));
    const std::string state="1\n1\nx"+std::to_string(snapshot.size())+"\n"+snapshot;
    call("_save",{text_arg(state),text_arg(path)});
    const std::string expected=bytes(call("_load",{text_arg(path)}));
    std::string borrowed=path;
    const int64_t job=call("load_bg",{text_arg(borrowed)}).as.i64;
    borrowed.assign(1000,'x'); // The worker must own its path, not borrow VM bytes.
    check(wait(job)==1,"background checkpoint did not load");
    check(bytes(call("_load_result",{id_arg(job)}))==expected,"background checkpoint differs from synchronous load");
    MLGExtValue handle=id_arg(job);
    check(!find("load_poll").call(&handle,1,&result,&error),"collected handle remained valid");
    call("load_release",{handle});

    const std::string missing=path+".missing";
    const int64_t failed=call("load_bg",{text_arg(missing)}).as.i64;
    check(wait(failed)==2,"missing checkpoint must report failure");
    check(!bytes(call("load_error",{id_arg(failed)})).empty(),"missing background diagnostic");
    call("load_release",{id_arg(failed)});

    // A FIFO holds the worker inside real file I/O. All these calls must
    // return before a writer exists; a synchronous implementation deadlocks.
    const std::string fifo=std::string(directory)+"/blocked.pt";
    check(mkfifo(fifo.c_str(),0600)==0,"create blocked read fixture");
    const int64_t blocked=call("load_bg",{text_arg(fifo)}).as.i64;
    handle=id_arg(blocked);
    check(call("load_poll",{handle}).as.i64==0,"blocked file read must remain pending");
    check(bytes(call("load_error",{handle})).empty(),"running job must not expose an error");
    check(!find("_load_result").call(&handle,1,&result,&error),"unfinished result must not block or consume the handle");
    check(call("load_poll",{handle}).as.i64==0,"early result consumed the job");
    call("load_release",{handle});
    call("load_release",{handle});
    check(!find("load_poll").call(&handle,1,&result,&error),"released job remained publicly accessible");
    int writer=-1;
    const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(5);
    while ((writer=open(fifo.c_str(),O_WRONLY|O_NONBLOCK))<0) {
      check(std::chrono::steady_clock::now()<deadline,"worker did not begin its file read");
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    close(writer);
    std::filesystem::remove_all(directory);
    dlclose(library);
    std::cout << "PASS: native Tensor ABI and background checkpoint success, failure, ownership and nonblocking release\n";
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    if (library) dlclose(library);
    return 1;
  }
}
