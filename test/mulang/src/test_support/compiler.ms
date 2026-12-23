module test_support.compiler;

import std.fs as fs;
import std.process as process;
import std.string as str;
import std.test as test;

var sequence = 0;
def fixture(source : String) : String {
    sequence += 1;
    val directory = test.temp_dir() + "/compiler-%d" % (sequence,);
    fs.create_directories(directory); fs.write_text(directory + "/main.ms",source);
    return directory;
}
export def cli() : String {
    val configured = process.environment("MULANG_CLI_BYTECODE");
    if (configured != "") { return configured; }
    val home = process.environment("MULANG_HOME");
    var path = home + "/build/bootstrap/cli.mlgb";
    if (not fs.exists(path)) { path = home + "/bootstrap/cli.mlgb"; }
    if (not fs.exists(path)) { test.fail("self-hosted compiler CLI not found in MULANG_HOME"); }
    return path;
}
export def check_source(source : String) : process.Output {
    val directory = fixture(source);
    return process.capture([process.executable(),cli(),"--check",directory + "/main.ms"],directory,["MULANG_VM_QUIET","1"]);
}
export def run_source(source : String) : process.Output {
    val directory = fixture(source); val artifact = directory + "/program.mlgb";
    val compiled = process.capture([process.executable(),cli(),"--write-bytecode",artifact,directory + "/main.ms"],directory,["MULANG_VM_QUIET","1"]);
    if (compiled.status != 0) { test.fail("compilation failed:\n" + compiled.stdout + compiled.stderr); }
    return process.capture([process.executable(),artifact],directory,
        ["MULANG_VM_QUIET","1","MULANG_TEST_CASE","","MULANG_TEST_REPORT",""]);
}
export def check_stdout(label : String, source : String, expected : String) : Unit {
    val result = run_source(source);
    test.check(test.int,label + " exit",0,result.status);
    test.check(test.string,label + " stdout",expected,result.stdout);
    test.check(test.string,label + " stderr","",result.stderr);
}
export def check_error(label : String, source : String, substring : String) : Unit {
    val result = check_source(source);
    test.check(test.int,label + " exit",1,result.status);
    test.check_contains(label,substring,result.stderr);
}

export def invoke(args : Array[String], directory : String, environment : Array[String]) : process.Output {
    val argv = new Array[String](args.length()+2);
    argv[0] = process.executable(); argv[1] = cli();
    for (i in 0:args.length()) { argv[i+2] = args[i]; }
    return process.capture(argv,directory,environment);
}
export def run_file(path : String, environment : Array[String]) : process.Output {
    return invoke([path],process.working_directory(),environment);
}
export def compile_file(path : String, environment : Array[String]) : process.Output {
    return invoke(["--emit-bytecode",path],process.working_directory(),environment);
}
export def frontend_tool() : String { return process.working_directory() + "/build/tau/test-tools/frontend_driver.mlgb"; }
export def frontend_signature() : String {
    val paths = ["test/mulang/programs/frontend_driver.ms","new_parser/parser.ms","new_parser/lexer.ms","new_parser/ast.ms","new_parser/linker.ms","new_parser/link_support.ms","new_parser/typechecker.ms","new_parser/type_support.ms","new_parser/tensor_support.ms","new_parser/inference.ms","new_compiler/bytecode.ms","stdlib/std/test.ms","stdlib/std/list.ms","stdlib/std/process.ms","stdlib/std/math.ms","stdlib/std/io.ms","stdlib/std/fs.ms","stdlib/std/binary.ms","stdlib/std/string.ms"];
    var signature = fs.read_text(cli());
    for (i in 0:paths.length()) {
        val source = fs.read_text(process.working_directory()+"/"+paths[i]);
        signature = signature + "%d\n" % (str.length(source),) + source;
    }
    return signature;
}
export def prepare_frontend_tool() : Unit {
    if (process.environment("MULANG_TEST_CASE") == "") {
        val signature = frontend_signature(); val stamp = frontend_tool()+".inputs";
        var current = false;
        if (fs.exists(frontend_tool()) and fs.exists(stamp)) { current = fs.read_text(stamp) == signature; }
        if (not current) {
            fs.create_directories(process.working_directory() + "/build/tau/test-tools");
            val compiled = invoke(["--write-bytecode",frontend_tool(),process.working_directory()+"/test/mulang/programs/frontend_driver.ms"],process.working_directory(),["MULANG_VM_QUIET","1"]);
            test.check(test.int,"frontend test driver compilation: " + compiled.stderr,0,compiled.status);
            fs.write_text(stamp,signature);
        }
    }
}
export def frontend(mode : String, data : String) : process.Output {
    return process.capture([process.executable(),frontend_tool(),mode,data],process.working_directory(),["MULANG_VM_QUIET","1"]);
}
