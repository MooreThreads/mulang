import std.fs as fs;
import std.test as test;
import std.process as process;
import std.string as str;
import test_support.fixtures as fixtures;
import test_support.compiler as compiler;

def example(name : String, kind : String, source : String, expected : String) : test.TestCase {
    def run(u : Unit) : Unit {
        val path = test.temp_dir() + "/main.ms"; fs.write_text(path,source);
        val env = ["MULANG_VM_QUIET","1","MULANG_TEST_CASE","","MULANG_TEST_FILTER","","MULANG_TEST_REPORT",""];
        if (kind == "type-error" or kind == "parse-error") {
            val result = compiler.invoke(["--check",path],fixtures.root(),env);
            test.check(test.int,name + ": " + result.stderr,1,result.status);
            var diagnostic = "Type error:"; if (kind == "parse-error") { diagnostic = "Parse error"; }
            test.check_contains(name + " error category",diagnostic,result.stderr);
        } else {
            if (str.ends_with(kind,"compile")) {
                val result = compiler.compile_file(path,env);
                test.check(test.int,name + ": " + result.stderr,0,result.status);
                test.check(test.string,"bytecode magic","MLBC",str.substring(result.stdout,0,4));
            } else {
                val result = compiler.run_file(path,env);
                test.check(test.int,name + ": " + result.stderr,0,result.status);
                test.check(test.string,name + " stdout",expected,result.stdout);
                test.check(test.string,name + " stderr","",result.stderr);
            }
        }
    }
    return test.test_case(name,run);
}
val data = fixtures.read("language.frames"); var cases = new Array[test.TestCase](0,example("unused","vm","",""));
while (data.remaining()) {
    val name = data.field(); val kind = data.field(); val source = data.field(); val expected = data.field();
    val next = example(name,kind,source,expected);
    val grown = new Array[test.TestCase](cases.length()+1,next);
    for (i in 0:cases.length()) { grown[i] = cases[i]; } cases = grown;
}
test.run("language",[test.group("ported",cases)]);
