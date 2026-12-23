#include "mulang_vm/vm.hpp"
#include <iostream>
#include <stdexcept>
using namespace mulang_vm;
namespace {
void check(bool value, const char* message) { if (!value) throw std::runtime_error(message); }
void u16(std::vector<std::uint8_t>& bytes, std::uint16_t value) { bytes.push_back(value & 255); bytes.push_back(value >> 8); }
void u32(std::vector<std::uint8_t>& bytes, std::uint32_t value) { u16(bytes, value & 65535); u16(bytes, value >> 16); }
void op(std::vector<std::uint8_t>& bytes, Opcode opcode) { bytes.push_back(static_cast<std::uint8_t>(opcode)); }
void load(std::vector<std::uint8_t>& bytes, std::uint16_t dst, std::uint16_t index) { op(bytes, Opcode::LoadConst); u16(bytes,dst); u16(bytes,index); }
void emit_bind(std::vector<std::uint8_t>& bytes, std::uint16_t dst, std::uint16_t receiver, std::uint32_t name) {
  op(bytes, Opcode::BindMethod); u16(bytes,dst); u16(bytes,receiver); u32(bytes,name); u32(bytes,0);
}
void call(std::vector<std::uint8_t>& bytes, std::uint16_t dst, std::uint16_t callee) {
  op(bytes, Opcode::Call); u16(bytes,dst); u16(bytes,callee); u16(bytes,0);
}
BytecodeImage program() {
  BytecodeImage image;
  image.strings = {"main", "Node", "value", "__builtin_ArrayIter", "array", "index", "iter", "next", "get", "has_next", "length"};
  image.consts = {{ConstTag::Int64, 0, std::int64_t{500}}, {ConstTag::Int64, 0, std::int64_t{0}}, {ConstTag::Int64, 0, std::int64_t{42}}};
  image.record_types = {{1,1,KlassKind::Record,{2},{{8,0,1}}}, {2,3,KlassKind::Record,{4,5},{}}};
  CodeObject entry{}; entry.code_id = 0; entry.register_count = 14; entry.const_refs = {0,1,2};
  auto& code = entry.instructions;
  load(code,0,0);
  op(code,Opcode::NewArray); u16(code,1); u16(code,0); code.push_back(static_cast<std::uint8_t>(DefaultValueKind::Int)); code.push_back(0);
  load(code,2,1); load(code,3,2);
  op(code,Opcode::ArraySet); u16(code,1); u16(code,2); u16(code,3);
  emit_bind(code,4,1,6); call(code,5,4); // Array.iter: receiver survives index allocation
  emit_bind(code,6,5,7); call(code,7,6); call(code,8,6); // iterator next: receiver and return value survive allocation
  op(code,Opcode::MakeRecord); u16(code,9); u32(code,1); u16(code,1); u16(code,3);
  emit_bind(code,10,9,8); call(code,11,10); // cell + bytecode bound-method closure
  op(code,Opcode::MakeClosure); u16(code,12); u32(code,2); u16(code,1); u16(code,9);
  op(code,Opcode::MakeTuple); u16(code,13); u16(code,7);
  for (auto reg : {1,5,7,8,9,11,12}) u16(code,reg);
  op(code,Opcode::Return); u16(code,13);
  CodeObject method{}; method.code_id = 1; method.capture_count = 1; method.register_count = 2;
  op(method.instructions,Opcode::LoadCell); u16(method.instructions,1); u16(method.instructions,0);
  op(method.instructions,Opcode::Return); u16(method.instructions,1);
  CodeObject closure{}; closure.code_id = 2; closure.capture_count = 1; closure.register_count = 1;
  op(closure.instructions,Opcode::Return); u16(closure.instructions,0);
  image.codes = {entry,method,closure}; image.entry.entry_code_id = 0;
  return image;
}
void verify_singletons(VM& vm) {
  BytecodeImage image;
  image.strings = {"main", "EmptyRecord", "EmptyCase"};
  // IDs need not be dense or match the descriptor's vector index.
  image.record_types = {{101,1,KlassKind::Record,{},{}}, {7,2,KlassKind::VariantConstructor,{},{}}};
  image.consts = {{ConstTag::Int64,0,std::int64_t{42}}};
  CodeObject entry{}; entry.code_id=0; entry.register_count=5; entry.const_refs={0};
  auto& code=entry.instructions;
  // Force collections when the cache is the only reference to each singleton.
  for (int i=0;i<100;++i) load(code,1,0);
  op(code,Opcode::MakeRecord);u16(code,0);u32(code,7);u16(code,0);
  for (int i=0;i<100;++i) load(code,1,0);
  op(code,Opcode::MakeRecord);u16(code,2);u32(code,7);u16(code,0);
  op(code,Opcode::MakeRecord);u16(code,3);u32(code,101);u16(code,0);
  op(code,Opcode::MakeTuple);u16(code,4);u16(code,3);u16(code,0);u16(code,2);u16(code,3);
  op(code,Opcode::Return);u16(code,4);
  image.codes={entry};image.entry.entry_code_id=0;
  const auto result=vm.execute(image);
  const auto& items=static_cast<TupleObj*>(result)->items;
  check(items[0].load()==items[1].load(),"singleton identity must survive collections");
  check(items[0].load()!=items[2].load(),"different constructors must have different singletons");
}
std::int64_t integer(ObjPtr object) { check(object && object->kind == ObjectKind::Int, "expected integer"); return static_cast<IntObj*>(object)->value; }
void verify(ObjPtr result) {
  check(result && result->kind == ObjectKind::Tuple, "expected tuple result");
  auto& values = static_cast<TupleObj*>(result)->items;
  auto& array = static_cast<ArrayObj*>(values[0].load())->items;
  check(array.size() == 500 && integer(array[0]) == 42, "array initialization/set");
  for (std::size_t i = 1; i < array.size(); ++i) check(integer(array[i]) == 0, "NewArray temporary elements lost");
  check(integer(values[2]) == 42 && integer(values[3]) == 0, "iterator returned stale value");
  auto& iterator = static_cast<RecordObj*>(values[1].load())->fields;
  check(iterator[0].load() == values[0].load() && integer(iterator[1]) == 2, "iterator receiver/index lost");
  check(values[4].load() == values[5].load(), "bound bytecode method receiver lost");
  check(static_cast<FunctionObj*>(values[6].load())->captures[0].load() == values[4].load(), "closure capture lost");
}
}
int main() {
  try {
    for (auto workers : {1u,2u,4u}) {
      GcOptions options; options.workers = workers; options.stress_allocations = true;
      options.eden_bytes = 65536; options.survivor_bytes = 65536; options.promotion_age = 200;
      options.old_max_bytes = 8 * 1024 * 1024;
      VM vm(options);
      verify_singletons(vm);
      verify_singletons(vm);
      auto image = program();
      verify(vm.execute(image));
      verify(vm.execute(image)); // result lifetime ends at next execute
      auto malformed = image;
      malformed.codes[0].instructions.clear();
      load(malformed.codes[0].instructions,0,0);
      op(malformed.codes[0].instructions,Opcode::LoadCell); u16(malformed.codes[0].instructions,1); u16(malformed.codes[0].instructions,0);
      bool error = false;
      try { vm.execute(malformed); } catch (const VmError&) { error = true; }
      check(error, "expected bytecode runtime error");
      verify(vm.execute(image)); // exception closes runtime before local roots die
    }
    std::cout << "PASS: VM helper allocation safepoints, iterator, bound method, closure and repeated execute\n";
  } catch (const std::exception& error) { std::cerr << error.what() << '\n'; return 1; }
}
