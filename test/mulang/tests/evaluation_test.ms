# Evaluation rules: mulang_spec 3.1/3.3 and design/data_types 6.
import std.test as test;
import std.fs as fs;
import test_support.compiler as compiler;
import test_support.fixtures as fixtures;

def failure(label:String, source:String, output:String, message:String):Unit {
    val result=compiler.run_source(source);
    test.check_true(label+" fails",result.status!=0);
    test.check(test.string,label+" effects before failure",output,result.stdout);
    test.check_contains(label+" error",message,result.stderr);
}
def array_target(u:Unit):Unit {
    compiler.check_stdout("saved array, index and old value","""
var a=[10,20]; val original=a; var index=0;
def receiver():Array[Int] { print("receiver"); return a; }
def offset():Int { print("index"); return index; }
def rhs():Int { print("rhs"); a[0]=100; a=[90,80]; index=1; return 2; }
receiver()[offset()]+=rhs();
print(original[0]); print(original[1]); print(a[0]); print(index);
""","receiver\nindex\nrhs\n12\n20\n90\n1\n");
}
def field_target(u:Unit):Unit {
    compiler.check_stdout("saved field receiver and old value","""
record Box { var value:Int }
var box=Box(10); val original=box;
def receiver():Box { print("receiver"); return box; }
def rhs():Int { print("rhs"); box.value=100; box=Box(90); return 2; }
receiver().value+=rhs(); print(original.value); print(box.value);
""","receiver\nrhs\n12\n90\n");
}
def variable_target(u:Unit):Unit {
    compiler.check_stdout("old globals, captured locals and parameters","""
var global=10;
def rhs():Int { global=100; return 2; }
global+=rhs(); print(global);
def local():Int {
    var value=20;
    def rhs():Int { value=200; return 3; }
    value+=rhs(); return value;
}
print(local());
def parameter(var value:Int):Int {
    def rhs():Int { value=300; return 4; }
    value+=rhs(); return value;
}
print(parameter(30));
def plain():Int { var value=40; value+=2; return value; } print(plain());
""","12\n23\n34\n42\n");
}
def primitive_types(u:Unit):Unit {
    compiler.check_stdout("ordinary Add types","""
var i=40; i+=2; print(i);
var f=1.5f; f+=2.0f; print(f);
var d=1.5; d+=2.0; print(d);
var s="a"; s+="b"; print(s);
record Box { var value:String } val box=Box("c"); box.value+="d"; print(box.value);
val a=[1.0f]; a[0]+=2.5f; print(a[0]);
""","42\n3.5\n3.5\nab\ncd\n3.5\n");
}
def overloaded_add(u:Unit):Unit {
    compiler.check_stdout("saved overloaded receiver, references stay shared","""
record Number { var value:Int }
implement Number {
    def __add__(self:Self, delta:Int):Self { print("add"); return Number(self.value+delta); }
}
record Box { var value:Number }
var n=Number(10); val original=n;
def rhs():Int { print("rhs"); original.value=20; n=Number(100); return 2; }
n+=rhs(); print(n.value); print(original.value);
val box=Box(Number(30)); box.value+=3; print(box.value.value);
val a=[Number(40)]; a[0]+=4; print(a[0].value);
""","rhs\nadd\n22\n20\nadd\n33\nadd\n44\n");
}
def trait_add(u:Unit):Unit {
    compiler.check_stdout("trait Add result writes back","""
trait Plus { def __add__(self:Self, delta:Int):Self; def read(self:Self):Int; }
record Number { value:Int }
implement Plus for Number {
    def __add__(self:Self, delta:Int):Self { return Number(self.value+delta); }
    def read(self:Self):Int { return self.value; }
}
var value:Plus=Number(40); value+=2; print(value.read());
""","42\n");
}
def assignment_targets(u:Unit):Unit {
    compiler.check_stdout("ordinary assignment saves target without reading","""
record Box { var value:Int } var b=Box(10); val old=b;
def box():Box { print("box"); return b; }
def field_rhs():Int { print("rhs"); b=Box(90); return 42; }
box().value=field_rhs(); print(old.value); print(b.value);
var a=[10,20]; val original=a; var index=0;
def array():Array[Int] { print("array"); return a; }
def offset():Int { print("index"); return index; }
def array_rhs():Int { print("rhs"); a=[90,80]; index=1; return 43; }
array()[offset()]=array_rhs(); print(original[0]); print(original[1]); print(a[0]);
var uninitialized:Int; uninitialized=44; print(uninitialized);
""","box\nrhs\n42\n90\narray\nindex\nrhs\n43\n20\n90\n44\n");
}
def bounds_timing(u:Unit):Unit {
    val declarations="""
val a=[1];
def array():Array[Int] { print("array"); return a; }
def index():Int { print("index"); return 2; }
def rhs():Int { print("rhs"); return 3; }
""";
    failure("plain bounds after RHS",declarations+"array()[index()]=rhs(); print(99);","array\nindex\nrhs\n","Array index out of range");
    failure("compound bounds before RHS",declarations+"array()[index()]+=rhs(); print(99);","array\nindex\n","Array index out of range");
    failure("plain RHS failure precedes bounds",declarations+"array()[index()]=rhs()/0;","array\nindex\nrhs\n","Division by zero");
}
def failures_stop(u:Unit):Unit {
    failure("receiver failure","""
def array():Array[Int] { print("array"); val bad=1/0; return [bad]; }
def index():Int { print("index"); return 0; }
def rhs():Int { print("rhs"); return 1; }
array()[index()]+=rhs();
""","array\n","Division by zero");
    failure("index failure","""
def array():Array[Int] { print("array"); return [1]; }
def index():Int { print("index"); return 1/0; }
def rhs():Int { print("rhs"); return 1; }
array()[index()]+=rhs();
""","array\nindex\n","Division by zero");
    failure("RHS failure","""
record Box { var value:Int } val box=Box(1);
def receiver():Box { print("receiver"); return box; }
def rhs():Int { print("rhs"); return 1/0; }
receiver().value+=rhs(); print("after");
""","receiver\nrhs\n","Division by zero");
    failure("Add failure","""
record Number { value:Int }
implement Number { def __add__(self:Self, delta:Int):Self { print("add"); return Number(self.value/0); } }
var n=Number(1); def rhs():Int { print("rhs"); return 2; }
n+=rhs(); print("after");
""","rhs\nadd\n","Division by zero");
}
def setter_protocol(u:Unit):Unit {
    compiler.check_stdout("existing setter protocol","""
record Sink { var value:Int }
implement Sink { def __setitem__(var self:Self, index:Int, value:Int):Unit { print("set"); self.value=index+value; } }
val sink=Sink(0);
def receiver():Sink { print("receiver"); return sink; }
def index():Int { print("index"); return 40; }
def rhs():Int { print("rhs"); return 2; }
receiver()[index()]=rhs(); print(sink.value);
""","receiver\nindex\nrhs\nset\n42\n");
    compiler.check_error("compound needs a readable array","""
record Sink { value:Int }
implement Sink { def __setitem__(self:Self,index:Int,value:Int):Unit { return unit; } }
val sink=Sink(0); sink[0]+=1;
""","Expected array value");
}
def static_errors(u:Unit):Unit {
    compiler.check_error("immutable variable","val x=1; x+=2;","immutable variable");
    compiler.check_error("uninitialized read","var x:Int; x+=1;","before initialization");
    compiler.check_error("immutable field","record Box { value:Int } val b=Box(1); b.value+=2;","immutable field");
    compiler.check_error("mismatched RHS","var x=1; x+=2.0;","same type");
    compiler.check_error("array index type","val a=[1]; a[false]+=1;","integer type");
    compiler.check_error("missing variable","missing+=1;","Unbound variable");
    compiler.check_error("function is not assignable","def f():Int { return 1; } f+=1;","immutable variable");
    compiler.check_error("overload result must fit target","""
record Number { value:Int }
implement Number { def __add__(self:Self, delta:Int):Int { return self.value+delta; } }
var n=Number(1); n+=2;
""","Type mismatch in compound assignment");
}
def constructors(u:Unit):Unit {
    compiler.check_stdout("source argument order, declared field layout","""
record Pair { left:Int, right:Int }
def mark(value:Int):Int { print(value); return value; }
val named=Pair(right=mark(2),left=mark(1)); print(named.left); print(named.right);
val positional=Pair(mark(3),mark(4)); print(positional.left); print(positional.right);
record Generic[T] { first:T, second:T }
val generic=Generic(second=mark(6),first=mark(5)); print(generic.first); print(generic.second);
val explicit=Generic[Int](second=mark(8),first=mark(7)); print(explicit.first); print(explicit.second);
data Choice[T]=Item { first:T, second:T } | Empty;
val item=Item[Int](second=mark(10),first=mark(9));
match item { case Item {first=a,second=b} => { print(a); print(b); } case Empty => { } }
""","2\n1\n1\n2\n3\n4\n3\n4\n6\n5\n5\n6\n8\n7\n7\n8\n10\n9\n9\n10\n");
}
def constructor_failure(u:Unit):Unit {
    failure("constructor stops in source order","""
record Pair { left:Int, right:Int }
def mark(value:Int):Int { print(value); return value; }
val pair=Pair(right=mark(2)/0,left=mark(1)); print("after");
""","2\n","Division by zero");
    compiler.check_stdout("constructor retains earlier argument value","""
record Pair { left:Int, right:Int }
def run():Unit {
    var value=10;
    def next():Int { value=20; return 30; }
    val pair=Pair(right=value,left=next()); print(pair.right); print(pair.left); print(value);
}
run();
""","10\n30\n20\n");
}
def modules(u:Unit):Unit {
    val directory=test.temp_dir(); fs.create_directories(directory+"/dep");
    fs.write_text(directory+"/dep/value.ms","module dep.value; export var total=40; export record Box { var value:Int } export def bump():Int { total+=1; return total; }");
    fs.write_text(directory+"/main.ms","import dep.value as value; value.total+=2; print(value.total); val b=value.Box(10); b.value+=value.bump(); print(b.value);");
    val result=compiler.invoke([directory+"/main.ms"],fixtures.root(),["MULANG_CLASSPATH",directory,"MULANG_VM_QUIET","1"]);
    test.check(test.int,"compound module linking: "+result.stderr,0,result.status);
    test.check(test.string,"compound module output","42\n53\n",result.stdout);
}
test.run("evaluation",[
    test.group("compound",[test.test_case("array target",array_target),test.test_case("field target",field_target),test.test_case("variable target",variable_target),test.test_case("primitive types",primitive_types),test.test_case("overloaded addition",overloaded_add),test.test_case("trait addition",trait_add),test.test_case("static errors",static_errors),test.test_case("module names",modules)]),
    test.group("assignment",[test.test_case("ordinary targets",assignment_targets),test.test_case("bounds timing",bounds_timing),test.test_case("failure timing",failures_stop),test.test_case("custom setter",setter_protocol)]),
    test.group("constructor",[test.test_case("source order",constructors),test.test_case("failure and saved values",constructor_failure)])
]);
