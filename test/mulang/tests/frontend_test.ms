import std.test as test;
import std.process as process;
import std.fs as fs;
import test_support.fixtures as fixtures;
import test_support.compiler as compiler;

def matrix(name : String) : test.TestCase {
    def run(u : Unit) : Unit {
        val result = compiler.frontend("checker",fixtures.path("checker-" + name + ".frames"));
        test.check(test.int,name + ": " + result.stdout + result.stderr,0,result.status);
    }
    return test.test_case(name,run);
}
def parser(u : Unit) : Unit {
    val result = compiler.frontend("parser",fixtures.path("parser.frames"));
    test.check(test.int,"frozen AST corpus: " + result.stdout + result.stderr,0,result.status);
}
def specification(u : Unit) : Unit {
    val path = test.temp_dir()+"/spec.frames"; fs.write_text(path,"");
    val result = compiler.frontend("spec",path);
    test.check(test.int,"specification frontend: "+result.stdout+result.stderr,0,result.status);
}
compiler.prepare_frontend_tool();
val names = ["core","operators","returns","records","methods","record_operators","variants","matches","match_returns","variant_methods","generic_aliases","generic_records","generic_variants","generic_implementations","generic_functions","traits","generic_type_matrix","const_generics","const_packs","const_type_matrix"];
val cases = new Array[test.TestCase](names.length(),test.test_case("unused",parser));
for (i in 0:names.length()) { cases[i] = matrix(names[i]); }
test.run("frontend",[test.group("parser",[test.test_case("frozen AST corpus",parser),test.test_case("lexical and expression specification",specification)]),test.group("checker",cases)]);
