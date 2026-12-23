import std.fs as fs;
import std.process as process;
import std.string as str;
import std.binary as binary;
import std.test as test;
import test_support.fixtures as fixtures;
import test_support.compiler as compiler;

def byte(text : String, offset : Int) : Int { return str.byte_at(text,offset); }
def u16(text : String, offset : Int) : Int { return byte(text,offset) | (byte(text,offset+1) << 8); }
def u32(text : String, offset : Int) : Int { return u16(text,offset) | (u16(text,offset+2) << 16); }
def section(text : String, kind : Int) : Int {
    val size = u16(text,12);
    for (i in 0:size) { val at = 44+i*20; if (u16(text,at) == kind) { return u32(text,at+4); } }
    test.fail("missing bytecode section"); return 0;
}
def compile(source : String) : String {
    val path = test.temp_dir()+"/main.ms"; fs.write_text(path,source);
    val result = compiler.compile_file(path,["MULANG_VM_QUIET","1"]);
    test.check(test.int,"bytecode compilation: "+result.stderr,0,result.status); return result.stdout;
}
def layout(u : Unit) : Unit {
    val sources = ["print(1+2);","print(\"中文\");","print(1.5f); print(1.5);","val x=42; print(x);"];
    for (i in 0:sources.length()) {
        test.check(test.string,"primitive image %d" % (i,),fs.read_text(fixtures.path("layout/%d.bytes" % (i,))),compile(sources[i]));
    }
}
def type_arena_growth(u : Unit) : Unit {
    val path=fixtures.root()+"/test/mulang/programs/codegen_growth.ms";
    val result=compiler.run_file(path,["MULANG_VM_QUIET","1","MULANG_GC_OLD_MAX_BYTES","1073741824"]);
    test.check(test.int,"type arena growth: "+result.stderr,0,result.status);
    test.check(test.string,"generated program output","2\n",result.stdout);
}
def kinds(u : Unit) : Unit {
    val bytes = compile("record Point { x:Int } data Maybe = Nothing | Just { value:Int }; val p=Point(1); val m=Just(2); print(p.x);");
    val types = section(bytes,3);
    test.check(test.int,"nominal descriptor count",3,u32(bytes,types));
    test.check(test.int,"record kind",1,u16(bytes,types+4+20));
    test.check(test.int,"first variant kind",2,u16(bytes,types+4+24+20));
    test.check(test.int,"second variant kind",2,u16(bytes,types+4+48+20));
}
def malformed(u : Unit) : Unit {
    val original = compile("record Box { value:Int } implement Box { def read(self:Self):Int { return self.value; } def peek(self:Self):Int { return self.value; } }");
    val descriptor = section(original,3)+4;
    test.check(test.int,"method table count",2,u16(original,descriptor+10));
    val methods = u32(original,descriptor+16); val name = str.substring(original,methods,4);
    val corrupted = str.substring(original,0,methods+12)+name+str.substring(original,methods+16,str.length(original)-methods-16);
    val path = test.temp_dir()+"/duplicate.mlgb"; fs.write_text(path,corrupted);
    val result = process.capture([process.executable(),path],fixtures.root(),["MULANG_VM_QUIET","1"]);
    test.check(test.int,"duplicate method load status",2,result.status);
    test.check_contains("duplicate method diagnostic","Duplicate method definition",result.stderr);
    fs.write_text(path,str.substring(original,0,20));
    val truncated = process.capture([process.executable(),path],fixtures.root(),["MULANG_VM_QUIET","1"]);
    test.check(test.int,"truncated image",2,truncated.status);
}
def native_bytes(u : Unit) : Unit {
    val result = compiler.run_source("import std.binary as b; import std.io as io; io.write_all(b.byte(0)+b.byte(255)+b.int64_le(-1)+b.float32_le(b.float_literal(\"1.5f\"))+b.float64_le(b.float_literal(\"-0.0\")));\n");
    test.check(test.int,"binary output exit",0,result.status);
    test.check(test.string,"binary output",binary.byte(0)+binary.byte(255)+binary.int64_le(-1)+binary.float32_le(1.5)+binary.float64_le(binary.float_literal("-0.0")),result.stdout);
}
def output_files(u : Unit) : Unit {
    val directory = test.temp_dir(); val path = directory+"/main 中文\n.ms"; val target = directory+"/output 中文\n.mlgb";
    fs.write_text(path,"print(42);");
    val emitted = compiler.compile_file(path,["MULANG_VM_QUIET","1"]);
    val written = compiler.invoke(["--write-bytecode",target,path],fixtures.root(),["MULANG_VM_QUIET","1"]);
    test.check(test.int,"write bytecode",0,written.status);
    test.check(test.string,"binary file bytes",emitted.stdout,fs.read_text(target));
    val output = process.capture([process.executable(),target],directory,["PATH","/missing/toolchain","MULANG_VM_QUIET","1"]);
    test.check(test.int,"standalone VM file",0,output.status); test.check(test.string,"standalone VM output","42\n",output.stdout);
    val explicit = compiler.invoke(["--backend","vm",path],directory,["MULANG_VM_QUIET","1"]);
    test.check(test.int,"explicit VM backend",0,explicit.status); test.check(test.string,"explicit VM output","42\n",explicit.stdout);
}
def options(u : Unit) : Unit {
    val path = test.temp_dir()+"/main.ms"; fs.write_text(path,"print(42);");
    val inputs = [["--parser","mulang",path],["--typechecker","mulang",path],["--frontend"],["--frontend","ocaml",path],["--check"],["--check","--emit-bytecode",path],["--emit-bytecode","--write-bytecode",path,path],["--backend","python",path],["--emit-python",path],["--write-python",path,path],new Array[String](0),["--backend","vm"],[""]];
    for (i in 0:inputs.length()) { val result = compiler.invoke(inputs[i],fixtures.root(),["MULANG_VM_QUIET","1"]); test.check(test.int,"invalid options",2,result.status); }
}
def isolation(u : Unit) : Unit {
    val path = test.temp_dir()+"/main.ms"; fs.write_text(path,"print(42);");
    val result = compiler.invoke([path],fixtures.root(),["PATH","/missing/toolchain","MULANG_PARSER_BYTECODE","/missing/parser","MULANG_CHECKER_BYTECODE","/missing/checker","MULANG_VM_QUIET","1"]);
    test.check(test.int,"isolated compilation: "+result.stderr,0,result.status); test.check(test.string,"isolated output","42\n",result.stdout);
}
def large_input(u : Unit) : Unit {
    var source = "";
    for (i in 0:3000) { source = source + "val x%d=%d;\n" % (i,i); }
    compiler.check_stdout("large compilation request",source+"print(x2999);","2999\n");
}
def large_stderr(u : Unit) : Unit {
    val directory = test.temp_dir(); val artifact = directory+"/stderr.mlgb";
    val path = directory+"/main.ms";
    fs.write_text(path,"import std.io as io; var text=\"x\"; for(i in 0:17) { text=text+text; } io.write_error(text); print(\"ok\");");
    val compiled = compiler.invoke(["--write-bytecode",artifact,path],directory,["MULANG_VM_QUIET","1"]);
    test.check(test.int,"stderr producer compilation: "+compiled.stderr,0,compiled.status);
    val result = process.capture([process.executable(),artifact],directory,["PATH","/missing/toolchain","MULANG_VM_QUIET","1"]);
    test.check(test.int,"capture status",0,result.status); test.check(test.string,"capture stdout","ok\n",result.stdout); test.check(test.int,"large stderr",131072,str.length(result.stderr));
}
def module_mode(u : Unit) : Unit {
    val directory = test.temp_dir(); fs.create_directories(directory+"/app"); fs.create_directories(directory+"/dep");
    fs.write_text(directory+"/app/main.ms","module app.main; import dep.util as util; from dep.util import inc; print(util.inc(41)); print(inc(1));");
    fs.write_text(directory+"/dep/util.ms","module dep.util; export def inc(x:Int):Int { return x+1; }");
    val result = compiler.invoke(["app.main"],directory,["MULANG_CLASSPATH",directory,"MULANG_VM_QUIET","1"]);
    test.check(test.int,"module-name entry: "+result.stderr,0,result.status); test.check(test.string,"import aliases","42\n2\n",result.stdout);
}
def corpus_case(path : String, expected : String) : test.TestCase {
    def run(u : Unit) : Unit {
        val result = compiler.run_file(fixtures.root()+"/"+path,["MULANG_VM_QUIET","1"]);
        test.check(test.int,path+": "+result.stderr,0,result.status); test.check(test.string,path+" stdout",expected,result.stdout); test.check(test.string,path+" stderr","",result.stderr);
    }
    return test.test_case("VM "+path,run);
}
val corpus_data = fixtures.read("corpus.frames");
var corpus_cases = new Array[test.TestCase](0,corpus_case("unused",""));
while (corpus_data.remaining()) {
    val path = corpus_data.field(); val expected = corpus_data.field();
    val next = corpus_case(path,expected);
    val grown = new Array[test.TestCase](corpus_cases.length()+1,next);
    for (i in 0:corpus_cases.length()) { grown[i] = corpus_cases[i]; }
    corpus_cases = grown;
}
test.run("backend",[
    test.group("images",[test.test_case("primitive layout",layout),test.test_case("nominal kinds",kinds),test.test_case("loader rejects duplicate methods and truncation",malformed),test.test_case("raw numeric bytes",native_bytes),test.test_case("receiver type arena growth",type_arena_growth)]),
    test.group("CLI",[test.test_case("output files",output_files),test.test_case("invalid options",options),test.test_case("isolated toolchain",isolation),test.test_case("large input",large_input),test.test_case("captures large stderr without deadlock",large_stderr),test.test_case("module entry",module_mode)]),
    test.group("corpus",corpus_cases)
]);
