import std.fs as fs;
import std.process as process;
import std.string as str;
import std.test as test;
import test_support.fixtures as fixtures;
import test_support.compiler as compiler;

def module_case(name : String, file : String) : test.TestCase {
    def run(u : Unit) : Unit {
        val data = fixtures.read("modules/" + file);
        val label = data.field(); val kind = data.field(); val relative = data.field();
        if (kind == "ui") {
            val home = process.environment("MULANG_HOME");
            if (not fs.exists(home + "/build/vm/libmulang_ext_ui_sdl.so") and not fs.exists(home + "/lib/libmulang_ext_ui_sdl.so")) { test.skip("SDL native extension is unavailable"); }
        }
        val directory = test.temp_dir() + "/fixture"; fs.create_directories(directory);
        val count = data.number(); val roots = new Array[String](count+2);
        roots[0] = directory; roots[count+1] = fixtures.root() + "/stdlib";
        for (i in 0:count) { roots[i+1] = fixtures.expand(data.field(),directory); }
        val size = data.number();
        for (i in 0:size) {
            val path = directory + "/" + data.field(); val content = fixtures.expand(data.field(),directory);
            var parent = str.length(path)-1;
            while (parent > 0 and str.byte_at(path,parent) != 47) { parent = parent-1; }
            fs.create_directories(str.substring(path,0,parent)); fs.write_text(path,content);
        }
        val expected = fixtures.expand(data.field(),directory); val ast = fixtures.module_frames(data.field(),directory);
        val entry = directory + "/" + relative;
        var request = fixtures.field("file") + fixtures.field(entry) + fixtures.field("%d" % (roots.length(),));
        for (i in 0:roots.length()) { request = request + fixtures.field(roots[i]); }
        var acceptance = "ok"; if (kind == "link-error") { acceptance = "error"; }
        request = request + fixtures.field(acceptance) + fixtures.field(ast);
        if (kind == "module-check") { request = request + fixtures.field("ok") + expected; }
        if (kind == "module-type-error") { request = request + fixtures.field("error"); }
        val configuration = test.temp_dir() + "/link.frames"; fs.write_text(configuration,request);
        val linked = compiler.frontend("linker",configuration);
        test.check(test.int,label + " AST: " + linked.stdout + linked.stderr,0,linked.status);
        if (kind != "link-error" and kind != "link-ast" and kind != "module-check" and kind != "module-type-error") {
            var classpath = "";
            for (i in 0:roots.length()) { if (i > 0) { classpath = classpath + ":"; } classpath = classpath + roots[i]; }
            val env = ["MULANG_CLASSPATH",classpath,"MULANG_VM_QUIET","1","MULANG_TEST_CASE","","MULANG_TEST_REPORT",""];
            if (str.ends_with(kind,"compile")) {
                val compiled = compiler.compile_file(entry,env);
                test.check(test.int,label + " code generation: " + compiled.stderr,0,compiled.status);
            } else {
                val result = compiler.run_file(entry,env);
                test.check(test.int,label + ": " + result.stderr,0,result.status);
                test.check(test.string,label + " output",expected,result.stdout);
                test.check(test.string,label + " stderr","",result.stderr);
            }
        }
    }
    return test.test_case(name + " - " + file,run);
}
compiler.prepare_frontend_tool();
val module_index = fixtures.read("modules.frames");
var module_cases = new Array[test.TestCase](0,module_case("unused",""));
while (module_index.remaining()) {
    val name = module_index.field(); val file = module_index.field();
    val next = module_case(name,file);
    val grown = new Array[test.TestCase](module_cases.length()+1,next);
    for (i in 0:module_cases.length()) { grown[i] = module_cases[i]; } module_cases = grown;
}
test.run("modules",[test.group("ported",module_cases)]);
