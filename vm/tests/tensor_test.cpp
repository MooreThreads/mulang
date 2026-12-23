#include "mulang_vm/tensor.hpp"
#include "mulang_vm/vm.hpp"
#include <iostream>
#include <stdexcept>
using namespace mulang_vm;
namespace {
void check(bool ok,const char* message) { if(!ok) throw std::runtime_error(message); }
const BytecodeImage image=[] {BytecodeImage result;result.strings={"get","set","shape","rank","size","dtype","clone","transpose","to_array"};return result;}();
ObjPtr invoke(Heap& heap,MetadataSpace& metadata,ObjPtr value,const std::string& name,const std::vector<double>& numbers={},bool floating=false) {
  Handle receiver(heap,value);std::vector<ObjPtr> args(numbers.size(),nullptr);ScopedRoots roots(heap,args);
  for(std::size_t i=0;i<numbers.size();++i) {
    if(floating && i+1==numbers.size()) args[i]=heap.make_float(static_cast<float>(numbers[i]));
    else args[i]=heap.make_int(static_cast<std::int64_t>(numbers[i]));
  }
  const auto& type=*static_cast<TypeObj*>(make_tensor_type(metadata,image));
  for(const auto& method:type.method_table) if(image.strings[method.name_sid]==name) return method.native_fn(heap,metadata,image,receiver.get(),args);
  throw std::runtime_error("missing tensor native method");
}
template<class F> void fails(F operation,const char* fragment) {
  try {operation();} catch(const std::exception& error) {check(std::string(error.what()).find(fragment)!=std::string::npos,"unexpected Tensor error");return;}
  throw std::runtime_error("expected Tensor error");
}
void verify(std::size_t workers) {
  MetadataSpace metadata;GcOptions options;options.workers=workers;options.stress_allocations=true;
  options.eden_bytes=65536;options.survivor_bytes=65536;options.old_max_bytes=8*1024*1024;
  Heap heap(metadata,options);MutatorSession session(heap,[]{return std::vector<ObjPtr*>{};});
  Handle tag(heap, heap.make_string("F32"));
  auto old_type =
      metadata.make_record_type(998, RuntimeKlassKind::VariantConstructor,
                                "__mod_std__tensor__F32", {}, {});
  Handle old_tag(heap, heap.make_record(old_type, {}));
  fails([&] { (void)tensor_dtype(old_tag.get()); }, "canonical String");

  Handle value(heap,tensor_construct(heap,tag.get(),{2,3},nullptr,0));
  invoke(heap,metadata,value.get(),"set",{1,2,42},true);
  Handle transposed(heap,invoke(heap,metadata,value.get(),"transpose"));
  for(int i=0;i<100;++i) (void)heap.make_int(i);
  const auto epoch=heap.request_gc(GcOperation::Full);heap.wait_gc(epoch);
  Handle read(heap,invoke(heap,metadata,transposed.get(),"get",{2,1}));
  check(static_cast<FloatObj*>(read.get())->value==42,"GC must retain view storage and bytes");
  invoke(heap,metadata,transposed.get(),"set",{0,1,7},true);
  read.set(invoke(heap,metadata,value.get(),"get",{1,0}));
  check(static_cast<FloatObj*>(read.get())->value==7,"transpose must alias storage");
  Handle copy(heap,tensor_clone(heap,transposed.get()));
  invoke(heap,metadata,copy.get(),"set",{2,1,9},true);
  read.set(invoke(heap,metadata,value.get(),"get",{1,2}));
  check(static_cast<FloatObj*>(read.get())->value==42,"clone must own its storage");
  Handle array(heap,invoke(heap,metadata,copy.get(),"to_array"));
  auto& items=static_cast<ArrayObj*>(array.get())->items;
  check(items.size()==6 && static_cast<FloatObj*>(items[5].load())->value==9,"clone must materialize logical view order");
  check(static_cast<TensorObj*>(value.get())->storage.load()!=static_cast<TensorObj*>(copy.get())->storage.load(),"clone storage identity");
  Handle kind(heap, invoke(heap, metadata, value.get(), "dtype"));
  check(kind.get() == tag.get(),
        "dtype must return the canonical descriptor String");
  Handle reshaped(heap,tensor_construct(heap,tag.get(),{3,2},value.get(),4));
  invoke(heap,metadata,reshaped.get(),"set",{2,1,8},true);
  read.set(invoke(heap,metadata,value.get(),"get",{1,2}));check(static_cast<FloatObj*>(read.get())->value==8,"reshape must alias storage");
  fails([&]{tensor_construct(heap,tag.get(),{6},transposed.get(),4);},"contiguous");
  fails([&]{tensor_construct(heap,tag.get(),{7},value.get(),4);},"element count");
  fails([&]{tensor_construct(heap,tag.get(),{3,2},value.get(),5);},"assert_shape");
  fails([&]{invoke(heap,metadata,value.get(),"get",{-1,0});},"out of bounds");
  fails([&]{tensor_construct(heap,tag.get(),{-1},nullptr,0);},"nonnegative");
  fails([&]{tensor_construct(heap,tag.get(),{INT64_MAX,2},nullptr,0);},"overflow");
  Handle empty(heap,tensor_construct(heap,tag.get(),{0,3},nullptr,0));
  check(tensor_elements(static_cast<TensorObj*>(empty.get())->dims)==0,"empty tensor element count");
  for(auto dtype:{TensorDType::F64,TensorDType::I64,TensorDType::Bool}) {
    const auto& info=dtype_info(dtype);
    Handle other_tag(heap, heap.make_string(info.name));
    Handle scalar(heap,tensor_construct(heap,other_tag.get(),{},nullptr,1));
    Handle element(heap,invoke(heap,metadata,scalar.get(),"get"));check(element.get()->kind==info.scalar,"canonical scalar type");
    const auto& data=*static_cast<TensorStorageObj*>(static_cast<TensorObj*>(scalar.get())->storage.load());
    check(data.heap_size()==sizeof(TensorStorageObj),"off-heap storage descriptor");
  }
  check(heap.stats().minor_count>0,"test must exercise moving GC");
}
}
int main() {
  try {for(auto workers:{1,2,4}) verify(workers);std::cout<<"PASS: Tensor storage, views, clone, dtype, errors and moving GC (1/2/4 workers)\n";}
  catch(const std::exception& error){std::cerr<<error.what()<<"\n";return 1;}
}
