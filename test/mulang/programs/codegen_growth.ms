# Force receiver type resolution to replace the arena's backing array.
import new_parser.parser as parser;
import new_parser.typechecker as checker;
import new_parser.ast as ast;
import new_compiler.codegen as codegen;
import std.fs as fs;
import std.process as process;
import std.test as test;

val checked=checker.check(parser.parse("""
record Box[T] { values:Array[T] }
def size[T](box:Box[T]):Int { return box.values.length(); }
print(size(Box([1,2])));
"""));
test.check(test.string,"source typechecks","",checked.error);
val compact=new Array[ast.Node](checked.types.count+1,ast.Node("","",new Array[Int](0)));
for(i in 0:checked.types.count) { compact[i]=checked.types.items[i]; }
checked.types.items=compact;
val compiled=codegen.generate(checked);
test.check(test.string,"code generation after type arena growth","",compiled.error);
test.check_true("type arena grew",checked.types.items.length()>compact.length());
val artifact=process.temporary_file();
fs.write_text(artifact,compiled.bytes);
val status=process.run_vm(artifact);
process.remove_file(artifact);
test.check(test.int,"generated program runs",0,status);
