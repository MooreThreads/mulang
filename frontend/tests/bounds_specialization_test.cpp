#include "../src/bytecode.hpp"
#include "mulang_frontend/codegen.hpp"
#include "mulang_frontend/parser.hpp"
#include "mulang_vm/loader.hpp"
#include <iostream>
#include <stdexcept>
using namespace mulang_frontend;
namespace {
void require(bool value, const std::string &text) {
  if (!value)
    throw std::runtime_error(text);
}
} // namespace
int main() {
  try {
    auto checked = check(parse(R"(
trait Read{def get(self:Self):Int;}
record Box{value:Int}record Counter{value:Int}
implement Box{def get(self:Self):Int{return 999;}}
implement Read for Box{def get(self:Self):Int{return self.value;}}
implement Read for Counter{def get(self:Self):Int{return self.value+1;}}
def read[T:Read](x:T):Int{return x.get();}
print(read(Box(1)));print(read(Box(2)));print(read(Counter(3)));
def dynamic(x:Read):Int{return read[Read](x);}print(dynamic(Box(4)));
)"));
    require(checked.ok(), checked.error);
    const auto output = generate(std::move(checked));
    require(output.ok(), output.error);
    const auto image = mulang_vm::Loader().load_bytes(
        {output.bytes.begin(), output.bytes.end()});
    int concrete = 0, dynamic = 0;
    for (const auto &code : image.codes) {
      const auto &name = image.strings[code.name_sid];
      if (name.find("@bound:read:") == std::string::npos)
        continue;
      const auto *signature =
          mulang_vm::find_code_types(image.type_metadata, code.code_id);
      require(signature && signature->params.size() == 1 &&
                  code.param_count == 1,
              "specializations have no hidden dictionary parameter");
      const auto owner =
          image.type_metadata.types.at(signature->params[0].type).tag;
      bool lookup = false, closure = false;
      for (const auto &inst :
           mulang_vm::instruction_shapes(code.instructions)) {
        lookup |= code.instructions[inst.pc] ==
                  static_cast<unsigned>(bytecode::Op::BindMethod);
        closure |= code.instructions[inst.pc] ==
                   static_cast<unsigned>(bytecode::Op::MakeClosure);
      }
      if (owner == TypeTag::Trait) {
        ++dynamic;
        require(lookup, "an explicit trait value retains dynamic dispatch");
      } else {
        ++concrete;
        require(!lookup && closure,
                "a concrete specialization binds the selected method code "
                "without runtime method lookup");
        require(signature->complete,
                "concrete specialization CodeTypes are complete");
      }
    }
    require(concrete == 2 && dynamic == 1,
            "one instance per type, repeated calls share a cached definition");
    return 0;
  } catch (const std::exception &e) {
    std::cerr << e.what() << '\n';
    return 1;
  }
}
