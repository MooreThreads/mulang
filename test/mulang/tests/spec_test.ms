# Accepted rules in doc/mulang_spec.md: sections 1.4, 1.5, 9.4 and 13.1.
import std.test as test;
import std.fs as fs;
import std.process as process;
import test_support.compiler as compiler;
import test_support.fixtures as fixtures;

def raw_strings(u : Unit) : Unit {
    val delimiter = "\"\"\"";
    val contents = ["","single line","\n  中文\n","\\n\\\" #;{}","a\"b\"\"c","\r\nx\r\n","\r","\t"];
    for (i in 0:contents.length()) {
        compiler.check_stdout("raw bytes","import std.io as io; io.write_all("+delimiter+contents[i]+delimiter+");",contents[i]);
    }
    compiler.check_error("unclosed raw string","val s="+delimiter+"line\nmore;","Unterminated raw string");
    compiler.check_error("ordinary strings remain single line","val s=\"line\nmore\";","Unterminated string");
}
def raw_source(u : Unit) : Unit {
    # The test module itself requires the new frontend, not just generated text.
    val text = """
  literal \n and ${name}; # text
""";
    test.check(test.string,"raw source bytes","\n  literal \\n and ${name}; # text\n",text);
}
def integers(u : Unit) : Unit {
    test.check(test.int,"hex in test source",42,0x2A);
    test.check(test.int,"binary in test source",42,0B10_1010);
    compiler.check_stdout("integer spellings","""
print(1_000_000); print(4__2); print(0xFF); print(0Xff);
print(0b1010_0101); print(0B10__10); print(-0x2A); print(00012);
print(0x3fff_ffff_ffff_ffff); print(4_611_686_018_427_387_903);
""","1000000\n42\n255\n255\n165\n10\n-42\n12\n4611686018427387903\n4611686018427387903\n");
}
def integer_errors(u : Unit) : Unit {
    val invalid = ["0x","0b","0b102","0x_FF","1_","0xFF_","0b_1","0xG","1_0.0","1.0_0","0x4000000000000000","4611686018427387904"];
    for (i in 0:invalid.length()) { compiler.check_error("invalid number "+invalid[i],"print("+invalid[i]+");","Parse error"); }
}
def const_generics(u : Unit) : Unit {
    compiler.check_stdout("normalized const arguments","""
record Box[N:Int] { value:Int }
val b:Box[0x2A]=Box[4_2](42); print(b.value);
type Alias=Box[0b10_1010]; val c:Alias=b; print(c.value);
""","42\n42\n");
}
def conditional_branches(u : Unit) : Unit {
    compiler.check_stdout("condition and selected branch only","""
var calls=0;
def condition():Bool { calls+=1; print("condition"); return false; }
def yes():Int { print("yes"); return 1; }
def no():Int { print("no"); return 2; }
print(yes() if condition() else no()); print(calls);
print(42 if true else 1/0); print(1/0 if false else 42);
""","condition\nno\n2\n1\n42\n42\n");
}
def conditional_precedence(u : Unit) : Unit {
    compiler.check_stdout("precedence and right associativity","""
val abs=$x:Int => -x if x<0 else x; print(abs(-42));
print(1 if false else 42 if true else 3);
def inc(x:Int):Int { return x+1; } def dec(x:Int):Int { return x-1; }
print(40 |> inc if true else 99); print(43 |> (inc if false else dec));
print(42 if false or true else 0);
""","42\n42\n41\n42\n42\n");
}
def conditional_functions(u : Unit) : Unit {
    compiler.check_stdout("contextual lambdas and callable arity","""
val f:Int->Int=($x => x+1) if true else ($y => y+2); print(f(41));
def add(x:Int,y:Int):Int { return x+y; }
val curried:Int->Int->Int=$x:Int => $y:Int => x+y;
var calls=0; def choose():Bool { calls+=1; return false; }
print((add if choose() else curried)(40,2)); print(calls);
def make(x:Int):Int->Int { return ($y:Int => x+y) if true else ($y:Int => x-y); }
print(make(40)(2));
""","42\n42\n1\n42\n");
}
def conditional_errors(u : Unit) : Unit {
    compiler.check_error("non-Bool condition","print(1 if 2 else 3);","Bool condition");
    compiler.check_error("branch type mismatch","print(1 if true else \"bad\");","Conditional branches");
    compiler.check_error("no implicit numeric conversion","print(1 if true else 2.0);","Conditional branches");
    compiler.check_error("unselected branch is checked","print(42 if true else missing);","Unbound variable");
    compiler.check_error("expected branch type","val f:Int->Int=($x => x+1) if true else ($x => \"bad\");","Type mismatch");
    compiler.check_error("missing else","print(1 if true);","Parse error");
    compiler.check_error("front conditional expression is not supported","val x=if(true) 1 else 2;","Parse error");
}
def conditional_values(u : Unit) : Unit {
    compiler.check_stdout("result types survive branch selection","""
record Box { value:Int }
val box=Box(41) if true else Box(0); print(box.value+1);
val values=[42,] if true else [0,]; print(values[0]);
print((1.5f if true else 2.0f)+1.0f); print((1.5 if false else 2.0)+1.5);
def yes():Int { return 42; } def no():Int { return 0; }
val selected=yes if true else no; print(selected());
""","42\n42\n2.5\n3.5\n42\n");
}
def conditional_traits(u : Unit) : Unit {
    val declarations="""
trait Read { def read(self:Self):Int; }
record A { value:Int } record B { value:Int }
implement Read for A { def read(self:Self):Int { return self.value; } }
implement Read for B { def read(self:Self):Int { return self.value; } }
""";
    compiler.check_stdout("contextual trait type",declarations+"val chosen:Read=A(1) if false else B(42); print(chosen.read());","42\n");
    compiler.check_error("no common nominal type search",declarations+"val chosen=A(1) if true else B(2);","Conditional branches");
    compiler.check_error("no implicit branch widening",declarations+"val a:Read=A(1); val chosen=a if true else A(2);","Conditional branches");
}
def trailing_commas(u : Unit) : Unit {
    compiler.check_stdout("literal commas and nested call arguments","""
def show(p:Tuple[Int,String]):String { return "%d %s" % p; }
def sum(xs:Array[Int]):Int { var n=0; for(x in xs) { n+=x; } return n; }
print(show((42,"ok",))); print(sum([20,22,])); print("%d" % (42,));
val xs=[
  1,
  2,
]; print(xs.length());
""","42 ok\n42\n42\n2\n");
}
def comma_errors(u : Unit) : Unit {
    val invalid = ["val x=[];","val x=();","val x=[,];","val x=(,);","val x=[1,,];","val x=(1,,);","def f(x:Int):Int { return x; } print(f(1,));","def f(x:Int,):Int { return x; }","record Box { value:Int, }","val x:Array[Int,]=new Array[Int](1);","val x=new Array[Int](1,0,);","def f(x:Tuple[Int,Int]):Int { return 1; } print(f((1,2),));","val xs=[1,2]; print(xs[0,]);"];
    for (i in 0:invalid.length()) { compiler.check_error("comma grammar",invalid[i],"Parse error"); }
}
def modules(u : Unit) : Unit {
    val directory=test.temp_dir(); fs.create_directories(directory+"/dep");
    fs.write_text(directory+"/dep/choice.ms","module dep.choice; export val ready=true; export def inc(x:Int):Int { return x+1; }");
    fs.write_text(directory+"/main.ms","import dep.choice as choice; print(choice.inc(0x29) if choice.ready else 0);");
    val result=compiler.invoke([directory+"/main.ms"],fixtures.root(),["MULANG_CLASSPATH",directory,"MULANG_VM_QUIET","1"]);
    test.check(test.int,"conditional module linking: "+result.stderr,0,result.status);
    test.check(test.string,"conditional module output","42\n",result.stdout);
}
test.run("spec",[
    test.group("lexical",[test.test_case("raw strings",raw_strings),test.test_case("raw source",raw_source),test.test_case("integer spellings",integers),test.test_case("invalid numbers",integer_errors),test.test_case("const generics",const_generics)]),
    test.group("conditional",[test.test_case("selective evaluation",conditional_branches),test.test_case("precedence",conditional_precedence),test.test_case("functions and closures",conditional_functions),test.test_case("result types",conditional_values),test.test_case("contextual traits",conditional_traits),test.test_case("static errors",conditional_errors),test.test_case("module names",modules)]),
    test.group("commas",[test.test_case("literal positions",trailing_commas),test.test_case("invalid positions",comma_errors)])
]);
