module new_compiler.cli;

import std.debug as debug;
import std.io as io;
import std.fs as fs;
import std.process as process;
import std.string as str;
import new_parser.link_support as support;
import new_parser.linker as linker;
import new_parser.parser as parser;
import new_parser.typechecker as checker;
import new_compiler.bytecode as bc;
import new_compiler.codegen as codegen;
import new_compiler.stdlib_cache as stdlib_cache;
import new_parser.library as library;
import new_compiler.metadata_ast as metadata_ast;
import new_parser.stub_cache as stub_cache;
import new_parser.interface_cache as interface_cache;

def error(message : String, status : Int) : Unit {
    io.write_error(message+"\n"); process.exit(status);
}
record Options {
    args : Array[String],
    var position : Int,
    var input : String,
    var output : String,
    var emit : Bool,
    var check : Bool,
    var help : Bool
}
implement Options {
    def value(var self : Self, option : String) : String {
        if (self.position >= self.args.length()) { error("Error: missing value for "+option,2); return ""; }
        val value = self.args[self.position]; self.position += 1; return value;
    }
    def parse(var self : Self) : Unit {
        while (self.position < self.args.length()) {
            val arg = self.args[self.position]; self.position += 1;
            if (arg == "-h" or arg == "--help") { self.help = true; }
            else {
                if (arg == "--frontend") {
                    val value = self.value(arg);
                    if (value != "mulang") { error("Error: standalone compiler requires --frontend mulang",2); }
                } else {
                    if (arg == "--backend") {
                        val value = self.value(arg);
                        if (value != "vm") { error("Error: unknown backend "+value,2); }
                    } else {
                        if (arg == "--check") { self.check = true; }
                        else {
                            if (arg == "--emit-bytecode") {
                                if (self.emit or self.output != "") { error("Error: conflicting output options",2); }
                                self.emit = true;
                            } else {
                                if (arg == "--write-bytecode") {
                                    if (self.emit or self.output != "") { error("Error: conflicting output options",2); }
                                    self.output = self.value(arg);
                                    if (self.output == "") { error("Error: empty output path",2); }
                                } else {
                                    if (str.starts_with(arg,"--")) { error("Error: unknown option "+arg,2); }
                                    else { if (arg == "") { error("Error: empty input path",2); } if (self.input != "") { error("Error: only one input is supported",2); } self.input = arg; }
                                }
                            }
                        }
                    }
                }
            }
        }
        if (self.check and (self.emit or self.output != "")) { error("Error: --check cannot be combined with code output options",2); }
    }
}
def module_roots() : Array[String] {
    val current = process.working_directory(); var roots = [current];
    val configured = process.environment("MULANG_CLASSPATH");
    if (configured != "") { roots = support.merge(support.split(configured,":"),roots); }
    val home = process.environment("MULANG_HOME");
    if (home != "") { roots = support.add(roots,support.concat(home,"lib")); roots = support.add(roots,support.concat(home,"stdlib")); }
    var directory = support.dirname(process.executable()); var searching = true;
    while (searching) {
        val standard = support.concat(directory,"stdlib");
        if (fs.exists(standard)) { roots = support.add(roots,standard); searching = false; }
        else {
            val parent = support.dirname(directory);
            if (parent == directory) { searching = false; } else { directory = parent; }
        }
    }
    if (fs.exists(support.concat(current,"stdlib"))) { roots = support.add(roots,support.concat(current,"stdlib")); }
    return roots;
}
def check_program(tree : parser.ParseResult, use_library : Bool, cached : library.Library, meta : metadata_ast.Metadata) : checker.CheckResult {
    if (use_library) { return checker.check_with_base(tree, checker.base_from_library_with_metadata(cached, meta)); }
    return checker.check(tree);
}
def run() : Unit {
    val watch = debug.stopwatch("mlc");
    val request = support.Request(process.arguments(),0,""); val count = bc.integer(request.field()); val args = new Array[String](count);
    for (i in 0:count) { args[i] = request.field(); }
    val options = Options(args,0,"","",false,false,false); options.parse();
    if (options.help) {
        io.write_all("Usage: mlc [OPTIONS] FILE|MODULE\n\n--frontend mulang\n--check\n--backend vm\n--emit-bytecode\n--write-bytecode PATH\n-h, --help\n\nFILE or MODULE input is required.\n"); process.exit(0);
    }
    if (options.input == "") { error("Error: FILE or MODULE input is required",2); }
    var mode = "module";
    if (str.ends_with(options.input,".ms") or str.index_of_from(options.input,"/",0) >= 0 or str.index_of_from(options.input,"\\",0) >= 0 or fs.exists(options.input)) { mode = "file"; }
    val roots = module_roots();
    var snapshot = stdlib_cache.empty_snapshot();
    var use_cache = false;
    var requested = new Array[String](0, "");
    if (mode == "file" and process.environment("MULANG_STDLIB_CACHE") == "1" and process.environment("MULANG_NO_CACHE") != "1") {
        requested = stdlib_cache.imports(fs.read_text(options.input));
        debug.mark("cache imports " + ("%d" % (requested.length(),)));
        if (0 < requested.length()) {
            val candidate = stdlib_cache.get(roots, requested);
            debug.mark("cache candidate " + ("%d" % (requested.length(),)) + " ok=" + ("%s" % (candidate.ok,)));
            if (candidate.ok) { snapshot = candidate; use_cache = true; }
        }
    }
    var external_modules = new Array[interface_cache.ModuleInterface](0, interface_cache.empty_module_interface());
    if (use_cache) { external_modules = snapshot.interfaces.modules; }
    val linked = linker.link_with_modules(mode,options.input,roots,external_modules);
    watch.mark("link");
    if (linked.tree.error != "") {
        var kind = "Module error: ";
        if (not linked.module_error) { kind = "Parse error at line %d, column %d: " % (linked.tree.line,linked.tree.column); }
        watch.mark("link-error");
        watch.finish();
        error(kind+linked.tree.error,1);
    }
    var use_library = false;
    var cached_library = library.CachedLibrary(false, library.empty());
    if (use_cache) {
        cached_library = snapshot.cached_library;
        if (cached_library.ok) { use_library = true; }
    }
    debug.mark("cache use_library=" + ("%s" % (use_library,)) + " library_ok=" + ("%s" % (cached_library.ok,)));
    var metadata = metadata_ast.empty();
    var check_tree = linked.tree;
    if (use_library) { metadata = stdlib_cache.metadata_for(cached_library.library); check_tree = metadata_ast.combine(metadata, linked.tree); }
    else { if (use_cache) { check_tree = stub_cache.combine(snapshot.stubs, linked.tree); } }
    val checked = check_program(check_tree, use_library, cached_library.library, metadata);
    watch.mark("check");
    if (checked.error != "") {
        var status = 1; var kind = "Type error: ";
        if (checked.unsupported) { status = 3; kind = "Unsupported feature: "; }
        watch.mark("check-error");
        watch.finish();
        error(kind+checked.error,status);
    }
    if (options.check) { watch.finish(); process.exit(0); }
    var compiled = codegen.Result("", "");
    if (use_cache) {
        var stub_count = 0;
        var base = snapshot.base.base;
        if (use_library) {
            stub_count = metadata_ast.count(metadata);
            base = stdlib_cache.generator_base_from_library(cached_library.library, metadata, snapshot.base.base.image, snapshot.base.base);
            debug.mark("base names=" + ("%d" % (base.names.count,)));
        } else {
            stub_count = snapshot.stubs.nodes[snapshot.stubs.root].children.length();
        }
        compiled = codegen.generate_with_base(checked, base, stub_count);
    } else { compiled = codegen.generate(checked); }
    watch.mark("codegen");
    if (compiled.error != "") {
        watch.mark("codegen-error");
        watch.finish();
        error("VM backend error: "+compiled.error,1);
    }
    if (options.emit) { io.write_all(compiled.bytes); watch.mark("emit"); watch.finish(); process.exit(0); }
    if (options.output != "") {
        fs.write_text(options.output,compiled.bytes);
        watch.mark("write");
        watch.finish();
        process.exit(0);
    }
    val temporary = process.temporary_file(); fs.write_text(temporary,compiled.bytes);
    watch.mark("write");
    val status = process.run_vm(temporary); process.remove_file(temporary);
    watch.mark("run");
    watch.finish();
    if (status != 0) { process.exit(1); } process.exit(0);
}

run();
