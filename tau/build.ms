module tau.build;

import std.fs as fs;
import std.io as io;
import std.process as process;
import std.string as str;
import new_parser.link_support as support;
import new_parser.linker as linker;
import new_parser.parser as parser;
import new_parser.typechecker as checker;
import new_compiler.codegen as codegen;
import new_compiler.stdlib_cache as stdlib_cache;
import new_compiler.metadata_ast as metadata_ast;
import new_parser.stub_cache as stub_cache;
import new_parser.interface_cache as interface_cache;
import new_parser.library as library;
import tau.support as util;
import tau.config as config;
import tau.project as project;

export def output_directory(package : config.Project) : String {
    val build = support.concat(package.root,"build");
    val output = support.concat(build,"tau");
    # Refuse symlink redirection before either writing or removing artifacts.
    if (fs.absolute(build) != build or fs.absolute(output) != output) {
        util.fail("build/tau must not redirect through a symlink");
    }
    return output;
}
def cpp_frontend() : String {
    val configured = process.environment("MULANG_CPP_FRONTEND");
    if (configured != "" and fs.exists(configured)) { return configured; }
    val home = process.environment("MULANG_HOME");
    if (home != "") {
        val candidates = [support.concat(home,"bin/mulang-frontend"), support.concat(home,"build/vm/frontend/mulang-frontend")];
        for (i in 0:candidates.length()) { if (fs.exists(candidates[i])) { return candidates[i]; } }
    }
    return "";
}
def compile_cpp(path : String, source : String, roots : Array[String], output : String) : Bool {
    val frontend = cpp_frontend();
    if (frontend == "") { return false; }
    val classpath = support.join(support.merge([source],roots),":");
    var argv = [frontend];
    if (output == "") {
        argv = support.add(argv,"--check");
    } else {
        argv = support.add(argv,"--write-bytecode"); argv = support.add(argv,output);
        fs.create_directories(support.dirname(output));
    }
    argv = support.add(argv,path);
    val status = process.run(argv,support.dirname(source),["MULANG_CLASSPATH",classpath]);
    if (status != 0) { util.fail(path + ": C++ frontend failed with exit " + ("%d" % (status,))); }
    return true;
}
export def compile(path : String, source : String, roots : Array[String], output : String) : Unit {
    val relative = str.substring(path,str.length(source)+1,str.length(path)-str.length(source)-1);
    val module_name = support.join(support.split(str.substring(relative,0,str.length(relative)-3),"/"),".");
    val source_text = fs.read_text(path);
    val tree = parser.parse(source_text);
    if (tree.error != "") { util.fail(path + ": " + tree.error); }
    val root = tree.nodes[tree.root];
    var declared = "";
    for (i in 0:root.children.length()) {
        val node = tree.nodes[root.children[i]];
        if (node.tag == "SModuleDecl") {
            val parts = tree.nodes[node.children[0]].children;
            for (j in 0:parts.length()) {
                if (j > 0) { declared = declared + "."; }
                declared = declared + tree.nodes[parts[j]].text;
            }
        }
    }
    if (declared != "" and declared != module_name) {
        util.fail("Module name mismatch: expected " + module_name + " but file declares " + declared);
    }
    if (compile_cpp(path,source,roots,output)) { return unit; }
    val text = source_text;
    var snapshot = stdlib_cache.empty_snapshot();
    var use_cache = process.environment("MULANG_STDLIB_CACHE") == "1" and process.environment("MULANG_NO_CACHE") != "1";
    if (use_cache) {
        val requested = stdlib_cache.imports(text);
        if (0 < requested.length()) {
            val candidate = stdlib_cache.get(roots,requested);
            if (candidate.ok) { snapshot = candidate; } else { use_cache = false; }
        } else { use_cache = false; }
    }
    var external_modules = new Array[interface_cache.ModuleInterface](0,interface_cache.empty_module_interface());
    if (use_cache) { external_modules = snapshot.interfaces.modules; }
    val linked = linker.link_with_modules("module",module_name,support.merge([source],roots),external_modules);
    if (linked.tree.error != "") {
        var detail = linked.tree.error;
        if (not linked.module_error) { detail = detail + " (line %d, column %d)" % (linked.tree.line,linked.tree.column); }
        util.fail(path + ": " + detail);
    }
    var metadata = metadata_ast.empty();
    var check_tree = linked.tree;
    if (use_cache and snapshot.cached_library.ok) {
        metadata = stdlib_cache.metadata_for(snapshot.cached_library.library);
        check_tree = metadata_ast.combine(metadata,linked.tree);
    } else {
        if (use_cache) { check_tree = stub_cache.combine(snapshot.stubs,linked.tree); }
    }
    var checked : checker.CheckResult;
    if (use_cache and snapshot.cached_library.ok) {
        checked = checker.check_with_base(check_tree,checker.base_from_library_with_metadata(snapshot.cached_library.library,metadata));
    } else {
        checked = checker.check(check_tree);
    }
    if (checked.error != "") { util.fail(path + ": " + checked.error); }
    if (output != "") {
        var compiled : codegen.Result = codegen.Result("","");
        if (use_cache) {
            var stub_count = 0;
            var base = snapshot.base.base;
            if (snapshot.cached_library.ok) {
                stub_count = metadata_ast.count(metadata);
                base = stdlib_cache.generator_base_from_library(snapshot.cached_library.library,metadata,snapshot.base.base.image,snapshot.base.base);
            } else {
                stub_count = snapshot.stubs.nodes[snapshot.stubs.root].children.length();
            }
            compiled = codegen.generate_with_base(checked,base,stub_count);
        } else {
            compiled = codegen.generate(checked);
        }
        if (compiled.error != "") { util.fail(path + ": " + compiled.error); }
        fs.create_directories(support.dirname(output)); fs.write_text(output,compiled.bytes);
    }
}
export def targets(package : config.Project, selected : String) : Array[config.Target] {
    if (selected == "") { return package.bins; }
    for (i in 0:package.bins.length()) {
        if (package.bins[i].name == selected) { return [package.bins[i]]; }
    }
    util.fail("unknown binary target: " + selected);
    return new Array[config.Target](0,config.Target("",""));
}
export def check(package : config.Project, graph : project.Graph, selected : String) : Unit {
    if (selected != "") {
        val bins = targets(package,selected); compile(bins[0].path,package.source,graph.roots,"");
    } else {
        for (i in 0:graph.files.length()) {
            if (str.starts_with(graph.files[i],package.source + "/")) { compile(graph.files[i],package.source,graph.roots,""); }
        }
    }
    io.write_all("Checked " + package.name + "\n");
}
export def build(package : config.Project, graph : project.Graph, selected : String) : Unit {
    val bins = targets(package,selected);
    if (bins.length() == 0) { check(package,graph,selected); return unit; }
    val output = output_directory(package);
    for (i in 0:bins.length()) {
        val path = support.concat(output,bins[i].name + ".mlgb");
        compile(bins[i].path,package.source,graph.roots,path);
        io.write_all("Built " + path + "\n");
    }
}
export def run(package : config.Project, graph : project.Graph, selected : String, arguments : Array[String]) : Unit {
    val bins = targets(package,selected);
    if (bins.length() != 1) { util.fail("run requires one binary target; select it with --bin NAME"); }
    val output = support.concat(output_directory(package),bins[0].name + ".mlgb");
    compile(bins[0].path,package.source,graph.roots,output);
    val argv = new Array[String](arguments.length() + 2);
    argv[0] = process.executable(); argv[1] = output;
    for (i in 0:arguments.length()) { argv[i+2] = arguments[i]; }
    process.exit(process.run(argv,package.root,["MULANG_VM_QUIET","1"]));
}
export def test(package : config.Project, graph : project.Graph, selected : String, filter : String) : Unit {
    val tests = package.test_root;
    if (not fs.exists(tests)) {
        if (selected != "" or filter != "") { util.fail("no matching tests in " + package.name); }
        io.write_all("No tests in " + package.name + "\n"); return unit;
    }
    if (not fs.is_directory(tests)) { util.fail("tests must be a directory"); }
    val test_graph = project.Graph(graph.roots,graph.states,graph.packages,graph.modules,new Array[String](0),new Array[String](0),graph.standard);
    test_graph.scan(tests,"");
    var targets = package.tests;
    if (not package.tests_explicit) {
        targets = new Array[config.Target](test_graph.files.length(),config.Target("",""));
        for (i in 0:targets.length()) {
            val path = test_graph.files[i];
            val relative = str.substring(path,str.length(tests)+1,str.length(path)-str.length(tests)-1);
            targets[i] = config.Target(str.substring(relative,0,str.length(relative)-3),path);
        }
    }
    val output = support.concat(output_directory(package),"tests");
    var failed = 0; var passed = 0; var skipped = 0; var executed = 0;
    for (i in 0:targets.length()) {
      if (selected == "" or selected == targets[i].name) {
        executed += 1;
        val path = targets[i].path;
        val relative = str.substring(path,str.length(tests)+1,str.length(path)-str.length(tests)-1);
        val artifact = support.concat(output,relative + ".mlgb");
        compile(path,tests,graph.roots,artifact);
        val report = process.temporary_file();
        val status = process.run([process.executable(),artifact],package.root,
            ["MULANG_VM_QUIET","1","MULANG_TEST_CASE","","MULANG_TEST_TMP","","MULANG_TEST_FILTER",filter,"MULANG_TEST_REPORT",report]);
        val text = fs.read_text(report); process.remove_file(report);
        if (text != "") {
            val counts = util.decode(text);
            if (counts.length() != 4 or counts[0] != "mulang-test-v1") { util.fail("invalid test report from " + relative); }
            val case_passed = util.number(counts[1]); val case_failed = util.number(counts[2]); val case_skipped = util.number(counts[3]);
            passed += case_passed; failed += case_failed; skipped += case_skipped;
            if (status != 0 and case_failed == 0) { failed += 1; io.write_error("FAIL " + relative + " (exit %d)\n" % (status,)); }
        } else {
            if (status == 0) { passed += 1; io.write_all("PASS " + relative + "\n"); }
            else { if (status == 77) { skipped += 1; io.write_all("SKIP " + relative + "\n"); }
            else { failed += 1; io.write_error("FAIL " + relative + " (exit %d)\n" % (status,)); } }
        }
      }
    }
    if (selected != "" and executed == 0) { util.fail("unknown test target: " + selected); }
    if (filter != "" and passed + failed + skipped == 0) { util.fail("no test cases matched: " + filter); }
    io.write_all("%d passed, %d failed, %d skipped\n" % (passed,failed,skipped));
    if (failed != 0) { process.exit(1); }
}
export def clean(package : config.Project) : Unit {
    val output = output_directory(package);
    if (fs.exists(output)) { fs.remove_tree(output); }
    io.write_all("Cleaned " + output + "\n");
}
