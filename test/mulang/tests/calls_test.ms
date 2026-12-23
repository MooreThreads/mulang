# mulang_spec 4.2 and 7.1: callee first, then successive applications.
import std.test as test;
import std.fs as fs;
import test_support.compiler as compiler;
import test_support.fixtures as fixtures;

def failure(label:String,source:String,expected:String):Unit {
    val result=compiler.run_source(source);
    test.check_true(label+" fails",result.status!=0);
    test.check(test.string,label+" effects",expected,result.stdout);
    test.check_contains(label,"Division by zero",result.stderr);
}
def callee_first(u:Unit):Unit {
    compiler.check_stdout("callee before argument","""
def body(x:Int):Int { print("body"); return x; }
def callee():Int->Int { print("callee"); return body; }
def arg():Int { print("arg"); return 42; }
print(callee()(arg()));
""","callee\narg\nbody\n42\n");
    compiler.check_stdout("callee saved before argument rebinds it","""
def first(x:Int):Int { return x+1; } def second(x:Int):Int { return x+100; }
var f=first; def arg():Int { f=second; return 41; }
print(f(arg())); print(f(0));
""","42\n100\n");
}
def successive(u:Unit):Unit {
    compiler.check_stdout("comma and consecutive calls share boundaries","""
def first(x:Int):Int->Int { print("first"); return $y:Int => x+y; }
def a():Int { print("a"); return 40; } def b():Int { print("b"); return 2; }
print(first(a(),b())); print(first(a())(b()));
val alias=first; print(alias(a(),b()));
""","a\nfirst\nb\n42\na\nfirst\nb\n42\na\nfirst\nb\n42\n");
}
def physical_groups(u:Unit):Unit {
    compiler.check_stdout("declaration group and returned function","""
def grouped(a:Int,b:Int):Int->Int { print("group"); return $c:Int => a+b+c; }
def mark(x:Int):Int { print(x); return x; }
print(grouped(mark(10),mark(20),mark(12)));
print(grouped(mark(10))(mark(20))(mark(12)));
val f=grouped; print(f(mark(10),mark(20),mark(12)));
""","10\n20\ngroup\n12\n42\n10\n20\ngroup\n12\n42\n10\n20\ngroup\n12\n42\n");
}
def dynamic_groups(u:Unit):Unit {
    compiler.check_stdout("same source type, different physical arities","""
def grouped(a:Int,b:Int):Int { print("group"); return a+b; }
def curried(a:Int):Int->Int { print("first"); return $b:Int => a+b; }
def run(f:Int->Int->Int):Unit {
    def a():Int { print("a"); return 40; } def b():Int { print("b"); return 2; }
    print(f(a(),b())); print(f(a())(b()));
}
run(grouped); run(curried);
val selected=grouped if false else curried; print(selected(40,2));
""","a\nb\ngroup\n42\na\nb\ngroup\n42\na\nfirst\nb\n42\na\nfirst\nb\n42\nfirst\n42\n");
}
def partial_values(u:Unit):Unit {
    compiler.check_stdout("partial application saves callee and input","""
def add(a:Int,b:Int):Int { return a+b; } def other(a:Int,b:Int):Int { return 100+a+b; }
def run():Unit {
    var input=40; var f=add;
    val saved=f(input); input=1000; f=other;
    print(saved(2)); print(saved(3));
}
run();
val nested:Int->Int->Int->Int=$x:Int => $y => $z => x+y+z;
val rest=nested(10,20); print(rest(12)); print(nested(10,20,12));
""","42\n43\n42\n42\n");
}
def methods(u:Unit):Unit {
    compiler.check_stdout("method receivers and returned functions","""
record Box { value:Int }
implement Box {
    def add(self:Self,a:Int,b:Int):Int { print("body"); return self.value+a+b; }
    def make(self:Self,a:Int):Int->Int { print("first"); return $b:Int => self.value+a+b; }
}
def receiver():Box { print("receiver"); return Box(10); }
def mark(x:Int):Int { print(x); return x; }
print(receiver().add(mark(20),mark(12)));
print(receiver().make(mark(20),mark(12)));
val bound:Int->Int->Int=receiver().make; print(bound(mark(20),mark(12)));
val partial=receiver().add(mark(20)); print(partial(mark(12)));
""","receiver\n20\n12\nbody\n42\nreceiver\n20\nfirst\n12\n42\nreceiver\n20\nfirst\n12\n42\nreceiver\n20\n12\nbody\n42\n");
}
def fields_and_arrays(u:Unit):Unit {
    compiler.check_stdout("function field and array element callees","""
def first(a:Int):Int->Int { print("first"); return $b:Int => a+b; }
def other(a:Int):Int->Int { print("other"); return $b:Int => a+b+100; }
record Holder { var f:Int->Int->Int }
val holder=Holder(first); val functions=[first];
def receiver():Holder { print("receiver"); return holder; }
def index():Int { print("index"); return 0; }
def a():Int { print("a"); holder.f=other; functions[0]=other; return 40; }
def b():Int { print("b"); return 2; }
print(receiver().f(a(),b())); functions[0]=first; print(functions[index()](a(),b()));
""","receiver\na\nfirst\nb\n42\nindex\na\nfirst\nb\n42\n");
}
def trait_and_variant(u:Unit):Unit {
    compiler.check_stdout("trait and variant methods returning functions","""
trait Make { def make(self:Self,a:Int):Int->Int; }
record Box { value:Int }
implement Make for Box { def make(self:Self,a:Int):Int->Int { print("first"); return $b:Int => self.value+a+b; } }
val box:Make=Box(10); val bound:Int->Int->Int=box.make;
def mark(x:Int):Int { print(x); return x; }
print(box.make(mark(20),mark(12))); print(bound(mark(20),mark(12)));
data Choice=Value { value:Int } | Empty;
implement Choice { def make(self:Self,a:Int):Int->Int {
    match self { case Value {value} => { return $b:Int => value+a+b; } case Empty => { return $b:Int => a+b; } }
} }
print(Value(10).make(20,12));
""","20\nfirst\n12\n42\n20\nfirst\n12\n42\n42\n");
}
def shadowed_provenance(u:Unit):Unit {
    compiler.check_stdout("shadowed names do not prove a function arity","""
def f(a:Int,b:Int):Int { return a+b; }
def curried(a:Int):Int->Int { print("first"); return $b:Int => a+b; }
def pass(f:Int->Int->Int):Int->Int->Int { return f; }
def a():Int { print("a"); return 40; } def b():Int { print("b"); return 2; }
print(pass(curried)(a(),b()));
def run(f:Int->Int->Int):Int { return f(a(),b()); } print(run(curried));
def local():Int { var f=curried; return f(a(),b()); } print(local());
def make(f:Int->Int->Int):Int->Int->Int { return $x:Int => f(x); }
print(make(curried)(a(),b()));
""","a\nfirst\nb\n42\na\nfirst\nb\n42\na\nfirst\nb\n42\na\nfirst\nb\n42\n");
}
def shadowed_signatures(u:Unit):Unit {
    compiler.check_stdout("lexical bindings select the current function signature","""
def f(a:Int,b:Int):Int { return a+b; }
def run(f:Int->Int):Int { return f(41); } print(run($x:Int => x+1));
def own(own:Int->Int):Int { return own(41); } print(own($x:Int => x+1));
def local():Int { val f=$x:Int => x+1; return f(41); } print(local());
def g[T](x:T):T { return x; }
def generic(g:Int->Int):Int { return g(41); } print(generic($x:Int => x+1));
record Box { value:Int }
def record_name(Box:Int->Int):Int { return Box(41); } print(record_name($x:Int => x+1));
""","42\n42\n42\n42\n42\n");
    compiler.check_error("parameter input is checked","def f(a:Int,b:Int):Int { return a+b; } def run(f:String->String):String { return f(41); }","Type mismatch");
}
def function_types(u:Unit):Unit {
    compiler.check_stdout("function grouping has one source type","""
record Box { value:Int }
implement Box {
    def make(self:Self,a:Int):Int->Int { return $b:Int => self.value+a+b; }
    def sum(self:Self,a:Int,b:Int):Int { return self.value+a+b; }
}
def curried(a:Int):Int->Int { return $b:Int => a+b; }
val box=Box(10); val chosen=box.make if true else curried; print(chosen(20,12));
val functions=[box.make,curried,box.sum]; print(functions[0](20,12)); print(functions[1](40,2)); print(functions[2](20,12));
def choose(use:Bool) { if (use) { return box.make; } return curried; }
print(choose(true,20,12)); print(box.make==curried);
""","42\n42\n42\n42\n42\nfalse\n");
}
def generics(u:Unit):Unit {
    compiler.check_stdout("generic returned-function applications","""
def keep[T](x:T):Int->T { return $unused:Int => x; }
print(keep(42,0)); print(keep[Int](42,0)); print(keep(42)(0));
def later[T](unused:Int):T->T { return $x:T => x; }
print(later(0,42)); print(later[Int](0,42));
def identity[T](x:T):T { return x; }
print(identity($x:Int => x+1,41));
def accept[T](f:T->T,x:T):T { return f(x); }
print(accept($x => x+1,41));
""","42\n42\n42\n42\n42\n42\n42\n");
}
def zero_boundaries(u:Unit):Unit {
    compiler.check_stdout("explicit zero-argument boundary","""
def factory():Int->Int { print("factory"); return $x:Int => x+1; }
val saved=factory; print(saved()(41));
def use(f:Int->Int):Int { return f(41); } print(use(factory()));
def delayed(x:Int) { def next():Int { print("next"); return x+1; } return next; }
print(delayed(41)());
""","factory\n42\nfactory\n42\nnext\n42\n");
    compiler.check_error("no automatic initial empty call","def factory():Int->Int { return $x:Int => x; } print(factory(1));","explicit empty call");
    compiler.check_error("no empty partial application","def add(x:Int,y:Int):Int { return x+y; } val f=add();","zero-argument function");
    compiler.check_error("no automatic intermediate empty call","def delayed(x:Int) { def next(y:Int):Int { return x+y; } def factory():Int->Int { return next; } return factory; } print(delayed(1,2));","explicit empty call");
}
def errors(u:Unit):Unit {
    compiler.check_error("shadowed constructor is not callable","record Box { value:Int } val Box=1; val b=Box(2);","Cannot call non-function");
    compiler.check_error("result is not callable","def f(x:Int):Int { return x; } print(f(1,2));","Too many arguments");
    compiler.check_error("returned function input type","def f(x:Int):String->Int { return $s:String => x; } print(f(1,2));","Type mismatch");
    compiler.check_error("tuple input is not unpacked","def add(x:Int,y:Int):Int { return x+y; } print(add((1,2)));","Type mismatch");
    compiler.check_error("no implicit tuple packing","def f(pair:Tuple[Int,Int]):Int { return 1; } print(f(1,2));","Type mismatch");
    compiler.check_error("ordinary named args remain invalid","def f(x:Int):Int->Int { return $y:Int => x+y; } print(f(x=1));","Named arguments");
    compiler.check_error("later lambda is checked","def f(x:Int):Int->Int { return $y:Int => x+y; } print(f(1,$z => z));","Cannot infer parameter type");
}
def stop_on_failure(u:Unit):Unit {
    failure("callee failure","""
def callee():Int->Int { print("callee"); val bad=1/0; return $x:Int => x+bad; }
def arg():Int { print("arg"); return 1; } print(callee()(arg()));
""","callee\n");
    failure("first argument failure","""
def f(a:Int):Int->Int { print("first"); return $b:Int => a+b; }
def a():Int { print("a"); return 1/0; } def b():Int { print("b"); return 2; }
print(f(a(),b()));
""","a\n");
    failure("intermediate application failure","""
def f(a:Int):Int->Int { print("first"); val bad=1/0; return $b:Int => a+b+bad; }
def a():Int { print("a"); return 1; } def b():Int { print("b"); return 2; }
print(f(a(),b()));
""","a\nfirst\n");
    failure("dynamic intermediate failure","""
def f(a:Int):Int->Int { print("first"); val bad=1/0; return $b:Int => a+b+bad; }
def run(g:Int->Int->Int):Int { def a():Int { print("a"); return 1; } def b():Int { print("b"); return 2; } return g(a(),b()); }
print(run(f));
""","a\nfirst\n");
}
def pipeline(u:Unit):Unit {
    compiler.check_stdout("pipe and composition preserve partial applications","""
def add(a:Int,b:Int):Int { return a+b; }
def first(a:Int):Int->Int { print("first"); return $b:Int => a+b; }
val partial=40 |> add; print(partial(2));
val composed=($x:Int => x+1) >> first; print(composed(39,2));
""","42\nfirst\n42\n");
}
def delayed_generics(u:Unit):Unit {
    compiler.check_stdout("solved generic returns use canonical scalar types","""
def id[T](x:T):T { return x; }
print(id(40)+2);print(id(1.5f)+0.5f);print(id(1.5)+0.5);
trait Read[T] { def read(self:Self):T; }
record Box[T] { value:T }
implement Read[U] for Box[U] { def read(self:Self):U { return self.value; } }
val box=Box(id(42));val view:Read[Int]=box;print(view.read());
def keep[A,B](first:A,second:B):A { return first; }
def factory(x:Int) { return keep(x); }
val f=factory(43);print(f("typed"));
val holder=Box(factory);val reader:Read[Int->String->Int]=holder;
print(reader.read()(44)("nested"));
""","42\n2.0\n2.0\n42\n43\n44\n");
    compiler.check_stdout("saved generic partial captures its argument once","""
def keep[A,B](first:A,second:B):A { return first; }
def bound():Int { print("bound"); return 42; }
val partial=keep(bound());val alias=partial;
print(alias("one"));print(partial("two"));
def identity[T](x:T):T { return x; }
val id=identity;print(id(7));print(8 |> id);
def later[T](unused:Int):T->T { return $x:T => x; }
val saved=later(0);print(saved(9));
var replaced=keep(1);replaced=keep(2);print(replaced("bound"));
def factory() { return keep(3); }
val returned=factory();print(returned("returned"));
""","bound\n42\n42\n7\n8\n9\n2\n3\n");
    compiler.check_stdout("generic pipelines and contextual function values","""
def keep[A,B](first:A,second:B):B { return second; }
def identity[T](x:T):T { return x; }
print("ok" |> keep(42) |> identity);
val f:String->String=keep(42);print(f("typed"));
def apply(f:Int->Int,x:Int):Int { return f(x); }
print(apply(identity,41));
""","ok\ntyped\n41\n");
    compiler.check_error("unresolved generic partial is not Unknown","def keep[A,B](a:A,b:B):B { return b; } val f=keep(42);","Cannot infer generic argument B");
    compiler.check_error("saved partial remains monomorphic","def keep[A,B](a:A,b:B):B { return b; } val f=keep(42);print(f(1));print(f(\"x\"));","Type mismatch");
}
def modules(u:Unit):Unit {
    val directory=test.temp_dir(); fs.create_directories(directory+"/dep");
    fs.write_text(directory+"/dep/functions.ms","module dep.functions; export def make(x:Int):Int->Int { print(\"first\"); return $y:Int => x+y; }");
    fs.write_text(directory+"/main.ms","import dep.functions as f; def a():Int { print(\"a\"); return 40; } def b():Int { print(\"b\"); return 2; } print(f.make(a(),b()));");
    val result=compiler.invoke([directory+"/main.ms"],fixtures.root(),["MULANG_CLASSPATH",directory,"MULANG_VM_QUIET","1"]);
    test.check(test.int,"linked call: "+result.stderr,0,result.status);
    test.check(test.string,"linked call order","a\nfirst\nb\n42\n",result.stdout);
}
test.run("calls",[test.group("semantics",[
    test.test_case("callee first",callee_first),test.test_case("successive applications",successive),test.test_case("declaration groups",physical_groups),test.test_case("dynamic groups",dynamic_groups),test.test_case("saved partial values",partial_values),test.test_case("methods",methods),test.test_case("function fields and arrays",fields_and_arrays),test.test_case("traits and variants",trait_and_variant),test.test_case("shadowed function provenance",shadowed_provenance),test.test_case("shadowed function signatures",shadowed_signatures),test.test_case("equivalent function types",function_types),test.test_case("generics",generics),test.test_case("delayed generic partials",delayed_generics),test.test_case("zero boundaries",zero_boundaries),test.test_case("static errors",errors),test.test_case("failure timing",stop_on_failure),test.test_case("pipe and composition",pipeline),test.test_case("module names",modules)
])]);
