# Ported from test/test_mulang.ml and new_compiler/test_codegen.ml.
import std.test as test;
import test_support.compiler as compiler;
import std.binary as binary;
import std.fs as fs;
import std.process as process;
import std.string as str;

def arithmetic(u : Unit) : Unit {
    compiler.check_stdout("arithmetic","print(1+2); print(7%3); print((1<<3)|2);\n","3\n1\n10\n");
}
def recursion(u : Unit) : Unit {
    compiler.check_stdout("recursion","def fact(n:Int):Int { if(n<2) { return 1; } return n*fact(n-1); } print(fact(6));\n","720\n");
}
def short_circuit(u : Unit) : Unit {
    compiler.check_stdout("short circuit","var n=0; def tick():Bool { n+=1; return true; } print(false and tick()); print(true or tick()); print(n);\n","false\ntrue\n0\n");
}
def closures(u : Unit) : Unit {
    compiler.check_stdout("closure","def make(var x:Int):Int->Int { def f(y:Int):Int { x+=y; return x; } return f; } val f=make(1); print(f(2)); print(f(3));\n","3\n6\n");
}
def arrays(u : Unit) : Unit {
    compiler.check_stdout("array initialization","var n=0; def next():Int { n+=1; return n; } val a=new Array[Int](3,next()); print(a[0]); print(a[2]); print(n);\n","1\n3\n3\n");
}
def constructor_shadowing(u : Unit) : Unit {
    compiler.check_stdout("constructor visibility",
        "data Pair = PairValue { x:Int, y:Int }; def make():Pair { return PairValue(20,22); } val saved=PairValue; val captured=$x:Int => $y:Int => PairValue(x,y); def PairValue(x:Int,y:Int):Pair { return saved(x+1,y); } match make() { case PairValue { x,y } => print(x+y); } match PairValue(20,22) { case PairValue { x,y } => print(x+y); } match captured(20,22) { case PairValue { x,y } => print(x+y); } data Other = OtherValue { x:Int, y:Int }; def use(OtherValue:Int->Int):Int { return OtherValue(41); } print(use($x:Int => x+1));",
        "42\n43\n42\n42\n");
}
def syntax_error(u : Unit) : Unit { compiler.check_error("syntax","val x = ;","Parse error"); }
def type_error(u : Unit) : Unit { compiler.check_error("type","val x : Int = true;","Type error"); }
def missing_module(u : Unit) : Unit { compiler.check_error("module","import missing.dependency;","Module error"); }
def cached_library(u : Unit) : Unit {
    val directory = test.temp_dir() + "/library";
    fs.create_directories(directory + "/std");
    fs.write_text(directory + "/std/cached_test.ms", """
module std.cached_test;
def initialize():Int { print("init"); return 4; }
val secret = initialize();
export val OFFSET = 7;
export var shared = 1;
export record Counter { value:Int }
implement Counter {
    def add(self:Self, x:Int, y:Int):Int { return self.value+x+y+secret; }
}
""");
    val source = directory + "/main.ms";
    fs.write_text(source, """
import std.cached_test as lib;
from std.cached_test import shared;
record Local { value:Int }
implement Local { def get(self:Self):Int { return self.value; } }
print(lib.Counter(value = 10).add(20,3));
print(lib.OFFSET);
shared = shared+1;
print(shared);
print(Local(42).get());
""");
    val env = ["MULANG_CLASSPATH",directory,"MULANG_CACHE_DIR",directory+"/cache",
        "MULANG_STDLIB_CACHE","1","MULANG_NO_CACHE","","MULANG_VM_QUIET","1",
        "MULANG_DEBUG_TIMING","1","MULANG_TEST_CASE","","MULANG_TEST_REPORT",""];
    val baseline = compiler.run_file(source,["MULANG_CLASSPATH",directory,"MULANG_NO_CACHE","1",
        "MULANG_VM_QUIET","1","MULANG_TEST_CASE","","MULANG_TEST_REPORT",""]);
    test.check(test.int,"source compilation: " + baseline.stderr,0,baseline.status);
    test.check(test.string,"source execution","init\n37\n7\n2\n42\n",baseline.stdout);
    for (i in 0:2) {
        val artifact = directory + "/program.mlgb";
        val compiled = compiler.invoke(["--write-bytecode",artifact,source],directory,env);
        test.check(test.int,"cached compilation: " + compiled.stderr,0,compiled.status);
        test.check_contains("binary library selected","cache use_library=true library_ok=true",compiled.stderr);
        val result = process.capture([process.executable(),artifact],directory,["MULANG_VM_QUIET","1","MULANG_DEBUG_TIMING",""]);
        test.check(test.int,"cached execution: " + result.stderr,0,result.status);
        test.check(test.string,"initialization, methods and globals","init\n37\n7\n2\n42\n",result.stdout);
    }
    fs.write_text(source,"import std.cached_test as lib; from std.cached_test import OFFSET; OFFSET=9;");
    val immutable = compiler.invoke(["--check",source],directory,env);
    test.check(test.int,"cached val remains immutable",1,immutable.status);
    test.check_contains("cached immutable binding","immutable",immutable.stderr);
    fs.write_text(source,"import std.cached_test as lib; print(lib.Counter(1).add(unit,2));");
    val rejected = compiler.invoke(["--check",source],directory,env);
    test.check(test.int,"cached method parameter type is enforced",1,rejected.status);
    test.check_contains("cached argument error","Type mismatch",rejected.stderr);
}
def cached_globals(u : Unit) : Unit {
    val directory = test.temp_dir() + "/globals";
    fs.create_directories(directory + "/std");
    fs.write_text(directory + "/std/cached_globals.ms","module std.cached_globals; def initialize():Int { print(\"init\"); return 42; } export val answer=initialize();");
    fs.write_text(directory + "/main.ms","import std.cached_globals as lib; print(lib.answer);");
    val result = compiler.run_file(directory+"/main.ms",["MULANG_CLASSPATH",directory,"MULANG_CACHE_DIR",directory+"/cache",
        "MULANG_STDLIB_CACHE","1","MULANG_NO_CACHE","","MULANG_VM_QUIET","1","MULANG_DEBUG_TIMING","","MULANG_TEST_CASE","","MULANG_TEST_REPORT",""]);
    test.check(test.int,"shape-free cached library: " + result.stderr,0,result.status);
    test.check(test.string,"shape-free library initialization","init\n42\n",result.stdout);
}
def expect_cached(path : String, env : Array[String], expected : String, state : String) : Unit {
    val result = compiler.run_file(path,env);
    test.check(test.int,"cached compilation: " + result.stderr,0,result.status);
    test.check(test.string,"cached output",expected,result.stdout);
    test.check_contains("cache validation", "stdlib cache " + state,result.stderr);
    test.check_contains("binary library selected","cache use_library=true library_ok=true",result.stderr);
}
def cache_dependencies(u : Unit) : Unit {
    val directory = test.temp_dir() + "/dependencies";
    fs.create_directories(directory + "/std");
    val main = directory + "/main.ms";
    val leaf = directory + "/std/fingerprint_c.ms";
    fs.write_text(main,"import std.fingerprint_a as a; print(a.value);");
    fs.write_text(directory+"/std/fingerprint_a.ms","module std.fingerprint_a; import std.fingerprint_b as b; export val value=b.value+1;");
    fs.write_text(directory+"/std/fingerprint_b.ms","module std.fingerprint_b; import std.fingerprint_c as c; export val value=c.value+1;");
    fs.write_text(leaf,"module std.fingerprint_c; export val value=40;");
    val env = ["MULANG_CLASSPATH",directory,"MULANG_CACHE_DIR",directory+"/cache",
        "MULANG_STDLIB_CACHE","1","MULANG_NO_CACHE","","MULANG_VM_QUIET","1",
        "MULANG_DEBUG_TIMING","1","MULANG_TEST_CASE","","MULANG_TEST_REPORT",""];
    expect_cached(main,env,"42\n","miss");
    expect_cached(main,env,"42\n","hit");
    fs.write_text(directory+"/std/unrelated.ms","not a valid module");
    expect_cached(main,env,"42\n","hit");
    # Same byte length: invalidation must inspect contents, not size or mtime.
    fs.write_text(leaf,"module std.fingerprint_c; export val value=80;");
    expect_cached(main,env,"82\n","miss");
    expect_cached(main,env,"82\n","hit");
    val dependency = directory+"/std/fingerprint_d.ms";
    fs.write_text(dependency,"module std.fingerprint_d; export val value=7;");
    fs.write_text(leaf,"module std.fingerprint_c; import std.fingerprint_d as d; export val value=d.value;");
    expect_cached(main,env,"9\n","miss");
    fs.write_text(dependency,"module std.fingerprint_d; export val value=17;");
    expect_cached(main,env,"19\n","miss");
    fs.remove_tree(dependency);
    val missing = compiler.invoke(["--check",main],directory,env);
    test.check(test.int,"deleted dependency cannot use stale cache",1,missing.status);
    test.check_contains("deleted dependency","Module not found",missing.stderr);
    fs.write_text(dependency,"module std.fingerprint_d; import std.fingerprint_a as a; export val value=17;");
    val cycle = compiler.invoke(["--check",main],directory,env);
    test.check(test.int,"new dependency cycle cannot use stale cache",1,cycle.status);
    test.check_contains("dependency cycle","Circular module import",cycle.stderr);
}
def cache_resolution(u : Unit) : Unit {
    val directory = test.temp_dir() + "/resolution";
    val standard = directory+"/library"; val fallback = directory+"/fallback";
    fs.create_directories(standard+"/std"); fs.create_directories(fallback+"/std");
    val main = directory+"/main.ms";
    fs.write_text(main,"import std.fingerprint_root as root; print(root.value);");
    fs.write_text(standard+"/std/fingerprint_root.ms","module std.fingerprint_root; import std.fingerprint_leaf as leaf; export val value=leaf.value;");
    fs.write_text(fallback+"/std/fingerprint_root.ms",fs.read_text(standard+"/std/fingerprint_root.ms"));
    fs.write_text(fallback+"/std/fingerprint_leaf.ms","module std.fingerprint_leaf; export val value=1;");
    val env = ["MULANG_CLASSPATH",standard+":"+fallback+":","MULANG_CACHE_DIR",directory+"/cache",
        "MULANG_STDLIB_CACHE","1","MULANG_NO_CACHE","","MULANG_VM_QUIET","1",
        "MULANG_DEBUG_TIMING","1","MULANG_TEST_CASE","","MULANG_TEST_REPORT",""];
    expect_cached(main,env,"1\n","miss"); expect_cached(main,env,"1\n","hit");
    # The old leaf is unchanged; a newly available higher-priority file wins.
    fs.write_text(standard+"/std/fingerprint_leaf.ms","module std.fingerprint_leaf; export val value=2;");
    expect_cached(main,env,"2\n","miss"); expect_cached(main,env,"2\n","hit");
    val reversed = new Array[String](env.length(), "");
    for (i in 0:env.length()) { reversed[i] = env[i]; }
    reversed[1] = fallback+":"+standard+":";
    expect_cached(main,reversed,"1\n","miss");
    expect_cached(main,env,"2\n","hit");
    # Change the producer image while preserving a runnable compiler. Changing
    # only its help string leaves this program's compilation behavior intact.
    val image = fs.read_text(compiler.cli()); val marker = "Usage: mlc";
    val at = str.index_of_from(image,marker,0);
    test.check(test.bool,"compiler help string is present",true,0 <= at);
    val alternate = directory+"/compiler.mlgb";
    fs.write_text(alternate,str.substring(image,0,at)+"Usage: MLC"+str.substring(image,at+str.length(marker),str.length(image)-at-str.length(marker)));
    val result = process.capture([process.executable(),alternate,main],directory,env);
    test.check(test.int,"alternate compiler: " + result.stderr,0,result.status);
    test.check(test.string,"alternate compiler output","2\n",result.stdout);
    test.check_contains("producer change invalidates cache","stdlib cache miss",result.stderr);
}
def capture(u : Unit) : Unit {
    val result = compiler.run_source("import std.io as io; import std.binary as b; import std.process as p; var block=\"x\"; for(i in 0:17) { block=block+block; } io.write_all(b.byte(0)+b.byte(255)+block); io.write_error(block); p.exit(17);\n");
    var block = "x"; for (i in 0:17) { block = block + block; }
    test.check(test.int,"captured exit",17,result.status);
    test.check(test.string,"binary stdout",binary.byte(0)+binary.byte(255)+block,result.stdout);
    test.check(test.string,"large stderr",block,result.stderr);
}
test.run("compiler",[test.group("ported",[
    test.test_case("arithmetic",arithmetic),test.test_case("recursion",recursion),
    test.test_case("short circuit",short_circuit),test.test_case("closures",closures),
    test.test_case("arrays",arrays),test.test_case("constructor visibility",constructor_shadowing),test.test_case("syntax error",syntax_error),
    test.test_case("type error",type_error),test.test_case("missing module",missing_module),
    test.test_case("binary and large output capture",capture),
    test.test_case("cached library signatures and execution",cached_library),
    test.test_case("cached globals initialization",cached_globals),
    test.test_case("cache dependency fingerprints",cache_dependencies),
    test.test_case("cache resolution and compiler fingerprints",cache_resolution)
])]);
