#include "mulang_vm/tensor.hpp"
#include "mulang_vm/vm.hpp"
#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>
using namespace mulang_vm;
namespace {
void check(bool condition, const char* message) { if (!condition) throw std::runtime_error(message); }
const BytecodeImage image = [] {
  BytecodeImage result; result.strings = {"to_array","transpose"};
  for (const auto& method : tensor_numeric_methods()) result.strings.push_back(method.name);
  return result;
}();
ObjPtr call(Heap& heap, MetadataSpace& metadata, ObjPtr object, const std::string& name, std::vector<ObjPtr> arguments = {}) {
  Handle receiver(heap,object); ScopedRoots roots(heap,arguments);
  auto* type = static_cast<TypeObj*>(make_tensor_type(metadata,image));
  for (const auto& method : type->method_table) if (image.strings[method.name_sid] == name)
    return method.native_fn(heap,metadata,image,receiver.get(),arguments);
  throw std::runtime_error("missing Tensor method: "+name);
}
ObjPtr array(Heap& heap, const std::vector<double>& values, bool integers = false, bool single = false) {
  std::vector<ObjPtr> items(values.size(),nullptr); ScopedRoots roots(heap,items);
  for (std::size_t i=0;i<values.size();++i) {
    if (integers) items[i] = heap.make_int(static_cast<std::int64_t>(values[i]));
    else if (single) items[i] = heap.make_float(static_cast<float>(values[i]));
    else items[i] = heap.make_double(values[i]);
  }
  return heap.make_array(std::move(items));
}
ObjPtr matrix(Heap& heap, MetadataSpace& metadata, bool single, const std::vector<std::int64_t>& dims, const std::vector<double>& values) {
  const std::string name = single ? "F32" : "F64";
  Handle tag(heap, heap.make_string(name));
  Handle input(heap, array(heap, values, false, single));
  return tensor_construct(heap,tag.get(),dims,input.get(),3);
}
std::vector<double> values(Heap& heap, MetadataSpace& metadata, ObjPtr object) {
  Handle boxed(heap,call(heap,metadata,object,"to_array"));
  const auto& items = static_cast<ArrayObj*>(boxed.get())->items; std::vector<double> result(items.size());
  for (std::size_t i=0;i<items.size();++i) {
    const auto item = items[i].load();
    result[i] = item->kind == ObjectKind::Double ? static_cast<DoubleObj*>(item)->value : static_cast<FloatObj*>(item)->value;
  }
  return result;
}
void near(const std::vector<double>& actual, const std::vector<double>& expected, double tolerance = 1e-6) {
  check(actual.size()==expected.size(),"Tensor math result size");
  for (std::size_t i=0;i<actual.size();++i)
    if (!std::isfinite(actual[i]) || std::fabs(actual[i]-expected[i])>tolerance) throw std::runtime_error("Tensor math result mismatch at "+std::to_string(i));
}
template<class F> void fails(F function, const std::string& text) {
  try { function(); } catch (const std::exception& error) {
    check(std::string(error.what()).find(text)!=std::string::npos,"unexpected Tensor math error"); return;
  }
  throw std::runtime_error("expected Tensor math error: "+text);
}
void verify(std::size_t workers, bool single) {
  MetadataSpace metadata; GcOptions options; options.workers=workers; options.stress_allocations=true;
  options.eden_bytes=65536; options.survivor_bytes=65536; options.old_max_bytes=16*1024*1024;
  Heap heap(metadata,options); MutatorSession session(heap,[]{return std::vector<ObjPtr*>{};});
  Handle a(heap,matrix(heap,metadata,single,{2,3},{1,2,3,4,5,6}));
  Handle b(heap,matrix(heap,metadata,single,{3,2},{7,8,9,10,11,12}));
  Handle product(heap,call(heap,metadata,a.get(),"matmul",{b.get()}));
  near(values(heap,metadata,product.get()),{58,64,139,154});
  Handle transposed(heap,call(heap,metadata,a.get(),"transpose"));
  Handle gram(heap,call(heap,metadata,transposed.get(),"matmul",{a.get()}));
  near(values(heap,metadata,gram.get()),{17,22,27,22,29,36,27,36,45});
  Handle bias(heap,matrix(heap,metadata,single,{2},{1,2}));
  Handle shifted(heap,call(heap,metadata,product.get(),"add_bias",{bias.get()}));
  Handle added(heap,call(heap,metadata,product.get(),"__add__",{bias.get()}));
  near(values(heap,metadata,added.get()),{59,66,140,156});
  Handle sums(heap,call(heap,metadata,shifted.get(),"sum_rows"));
  heap.wait_gc(heap.request_gc(GcOperation::Full));
  near(values(heap,metadata,shifted.get()),{59,66,140,156}); near(values(heap,metadata,sums.get()),{199,222});
  near(values(heap,metadata,added.get()),{59,66,140,156});
  check(static_cast<TensorObj*>(added.get())->storage.load() != static_cast<TensorObj*>(product.get())->storage.load(), "addition needs independent storage");
  const auto initial_version = static_cast<TensorStorageObj*>(static_cast<TensorObj*>(added.get())->storage.load())->version;
  Handle normal_seed(heap,heap.make_int(42)), normal_mean(heap,heap.make_double(3)), normal_deviation(heap,heap.make_double(0));
  call(heap,metadata,added.get(),"fill_normal",{normal_seed.get(),normal_mean.get(),normal_deviation.get()});
  near(values(heap,metadata,added.get()),{3,3,3,3});
  check(static_cast<TensorStorageObj*>(static_cast<TensorObj*>(added.get())->storage.load())->version == initial_version+1, "normal fill version");
  Handle invalid_deviation(heap,heap.make_double(-1));
  fails([&]{call(heap,metadata,added.get(),"fill_normal",{normal_seed.get(),normal_mean.get(),invalid_deviation.get()});},"parameters invalid");
  check(static_cast<TensorStorageObj*>(static_cast<TensorObj*>(added.get())->storage.load())->version == initial_version+1, "failed normal fill version");
  Handle dtype_tag(heap,static_cast<TensorStorageObj*>(static_cast<TensorObj*>(a.get())->storage.load())->dtype_value);
  for (unsigned mode : {6u,7u,8u}) {
    Handle initialized(heap,tensor_construct(heap,dtype_tag.get(),{2,3},normal_seed.get(),mode));
    Handle repeated(heap,tensor_construct(heap,dtype_tag.get(),{2,3},normal_seed.get(),mode));
    heap.wait_gc(heap.request_gc(GcOperation::Full));
    near(values(heap,metadata,initialized.get()),values(heap,metadata,repeated.get()),0.0);
    check(static_cast<TensorObj*>(initialized.get())->storage.load() != static_cast<TensorObj*>(repeated.get())->storage.load(), "random factory storage identity");
    check(static_cast<TensorStorageObj*>(static_cast<TensorObj*>(initialized.get())->storage.load())->version == 0, "random factory initial version");
  }
  Handle empty_left(heap,matrix(heap,metadata,single,{2,0},{}));
  Handle empty_right(heap,matrix(heap,metadata,single,{0,3},{}));
  Handle empty_product(heap,call(heap,metadata,empty_left.get(),"matmul",{empty_right.get()}));
  near(values(heap,metadata,empty_product.get()),{0,0,0,0,0,0});
  Handle scalar_zero(heap,matrix(heap,metadata,single,{1,1},{0}));
  Handle scalar_infinity(heap,matrix(heap,metadata,single,{1,1},{std::numeric_limits<double>::infinity()}));
  Handle undefined_product(heap,call(heap,metadata,scalar_zero.get(),"matmul",{scalar_infinity.get()}));
  check(std::isnan(values(heap,metadata,undefined_product.get())[0]),"zero times infinity must propagate NaN");
  fails([&]{call(heap,metadata,a.get(),"matmul",{a.get()});},"inner dimension");
  fails([&]{call(heap,metadata,a.get(),"matmul",{bias.get()});},"rank");
  Handle other_dtype(heap,matrix(heap,metadata,!single,{3,2},{1,2,3,4,5,6}));
  fails([&]{call(heap,metadata,a.get(),"matmul",{other_dtype.get()});},"dtype");
  Handle z(heap,matrix(heap,metadata,single,{5},{-1000,-1,0,1,1000}));
  Handle activation(heap,call(heap,metadata,z.get(),"sigmoid"));
  near(values(heap,metadata,activation.get()),{0,0.2689414213699951,0.5,0.7310585786300049,1});
  Handle upstream(heap,matrix(heap,metadata,single,{5},{2,2,2,2,2}));
  Handle backward(heap,call(heap,metadata,activation.get(),"sigmoid_backward",{upstream.get()}));
  near(values(heap,metadata,backward.get()),{0,0.3932238664829637,0.5,0.3932238664829637,0});
  Handle logits(heap,matrix(heap,metadata,single,{1,3},{1000,1001,-1000}));
  Handle labels(heap,array(heap,{1},true));
  Handle probabilities(heap,call(heap,metadata,logits.get(),"softmax"));
  near(values(heap,metadata,probabilities.get()),{0.2689414213699951,0.7310585786300049,0});
  Handle loss(heap,call(heap,metadata,logits.get(),"cross_entropy",{labels.get()}));
  check(std::fabs(static_cast<DoubleObj*>(loss.get())->value-0.31326168751822286)<1e-12,"stable cross entropy");
  Handle count(heap,call(heap,metadata,logits.get(),"correct_count",{labels.get()})); check(static_cast<IntObj*>(count.get())->value==1,"correct count");
  Handle gradient(heap,call(heap,metadata,logits.get(),"softmax_gradient",{labels.get()}));
  near(values(heap,metadata,gradient.get()),{0.2689414213699951,-0.2689414213699951,0});
  Handle two_rows(heap,matrix(heap,metadata,single,{2,3},{0,0,0,0,0,0}));
  Handle two_labels(heap,array(heap,{0,2},true));
  Handle mean_gradient(heap,call(heap,metadata,two_rows.get(),"softmax_gradient",{two_labels.get()}));
  near(values(heap,metadata,mean_gradient.get()),{-1.0/3,1.0/6,1.0/6,1.0/6,1.0/6,-1.0/3});
  Handle invalid_labels(heap,array(heap,{3},true));
  fails([&]{call(heap,metadata,logits.get(),"cross_entropy",{invalid_labels.get()});},"label out of range");
  fails([&]{call(heap,metadata,two_rows.get(),"cross_entropy",{labels.get()});},"label count");
  Handle weights(heap,matrix(heap,metadata,single,{1,2},{1,-1}));
  Handle grads(heap,matrix(heap,metadata,single,{1,2},{0.5,-0.25}));
  Handle velocity(heap,matrix(heap,metadata,single,{1,2},{0,0}));
  std::vector<ObjPtr> step(4,nullptr); ScopedRoots step_roots(heap,step);
  step[0]=grads.get(); step[1]=velocity.get(); step[2]=heap.make_double(0.1); step[3]=heap.make_double(0.9);
  call(heap,metadata,weights.get(),"sgd_step",step); call(heap,metadata,weights.get(),"sgd_step",step);
  near(values(heap,metadata,weights.get()),{0.855,-0.9275}); near(values(heap,metadata,velocity.get()),{0.95,-0.475});
  const auto version=static_cast<TensorStorageObj*>(static_cast<TensorObj*>(weights.get())->storage.load())->version;
  check(version==2,"SGD storage version");
  step[0]=weights.get(); fails([&]{call(heap,metadata,weights.get(),"sgd_step",step);},"independent storage"); step[0]=grads.get();
  Handle bad_gradient(heap,matrix(heap,metadata,single,{1,2},{1,std::numeric_limits<double>::quiet_NaN()}));
  step[0]=bad_gradient.get();
  fails([&]{call(heap,metadata,weights.get(),"sgd_step",step);},"non-finite");
  near(values(heap,metadata,weights.get()),{0.855,-0.9275});
  near(values(heap,metadata,velocity.get()),{0.95,-0.475});
  check(static_cast<TensorStorageObj*>(static_cast<TensorObj*>(weights.get())->storage.load())->version==version,"failed SGD must not modify version");
  step[0]=grads.get();
  Handle uniform(heap,matrix(heap,metadata,single,{2,3},{0,0,0,0,0,0}));
  std::vector<ObjPtr> params(3,nullptr); ScopedRoots param_roots(heap,params);
  params[0]=heap.make_int(42); params[1]=heap.make_double(-0.1); params[2]=heap.make_double(0.1);
  call(heap,metadata,uniform.get(),"fill_uniform",params); const auto seeded=values(heap,metadata,uniform.get());
  call(heap,metadata,uniform.get(),"fill_uniform",params); near(values(heap,metadata,uniform.get()),seeded,0);
  for (auto number : seeded) check(number>=-0.1 && number<0.1,"uniform bounds");
  params[0]=heap.make_int(0); fails([&]{call(heap,metadata,uniform.get(),"fill_uniform",params);},"parameters invalid");
  Handle start(heap,heap.make_int(1)), length(heap,heap.make_int(1));
  Handle slice(heap,call(heap,metadata,a.get(),"slice_rows",{start.get(),length.get()}));
  Handle row(heap,array(heap,{9,8,7},false,single)); call(heap,metadata,a.get(),"set_row",{start.get(),row.get()});
  near(values(heap,metadata,slice.get()),{9,8,7});
  Handle indices(heap,array(heap,{1,0,1},true));
  Handle gathered(heap,call(heap,metadata,a.get(),"gather_rows",{indices.get()}));
  near(values(heap,metadata,gathered.get()),{9,8,7,1,2,3,9,8,7});
  check(static_cast<TensorObj*>(gathered.get())->storage.load()!=static_cast<TensorObj*>(a.get())->storage.load(),"gather must copy");
  Handle strided_indices(heap,array(heap,{2,0},true));
  Handle strided(heap,call(heap,metadata,transposed.get(),"gather_rows",{strided_indices.get()}));
  near(values(heap,metadata,strided.get()),{3,7,1,9});
  Handle bad_row(heap,array(heap,{0},false,single));
  fails([&]{call(heap,metadata,a.get(),"set_row",{start.get(),bad_row.get()});},"width mismatch");
  for (const auto& method : tensor_numeric_methods()) check(tensor_native_arity(method.function,a.get())==method.arity,"native method arity");
  check(heap.stats().minor_count>0,"math tests must move heap objects");
}
}
int main() {
  try { for (auto workers : {1,2,4}) for (bool single : {false,true}) verify(workers,single);
    std::cout<<"PASS: Tensor CPU math, gradients, batching, optimizer and moving GC (F32/F64, 1/2/4 workers)\n";
  } catch (const std::exception& error) { std::cerr<<error.what()<<"\n"; return 1; }
}
