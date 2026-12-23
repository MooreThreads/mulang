module tau.main;

import std.fs as fs;
import std.io as io;
import std.process as process;
import std.string as str;
import new_parser.link_support as support;
import tau.support as util;
import tau.config as config;
import tau.project as project;
import tau.build as build;

def usage() : Unit {
    io.write_all("Tau — Mulang project tool\n\nUsage: tau COMMAND [OPTIONS]\n\nCommands:\n  new PATH    Create a project\n  init        Initialize the current directory\n  build       Compile binary targets to build/tau/*.mlgb\n  run         Build and run a binary\n  check       Check source modules\n  test        Build and run test targets\n  clean       Remove build/tau\n\nOptions:\n  --manifest-path PATH\n  --bin NAME             Select a binary for build/run/check\n  --test NAME            Select a test target\n  --filter TEXT          Select registered test cases by name\n  -- ARGS...             Program arguments for run\n  -h, --help\n  --version\n\nTau v1 supports the VM backend and local path dependencies.\n");
}
def initialize(path : String, existing : Bool) : Unit {
    val root = fs.absolute(path); val name = support.basename(root);
    if (not util.name_valid(name)) { util.fail("directory name is not a valid package name: " + name); }
    if (not existing and fs.exists(root)) { util.fail("destination already exists: " + root); }
    if (fs.exists(support.concat(root,"tau.toml")) or fs.exists(support.concat(root,"src/main.ms"))) {
        util.fail("initialization would overwrite tau.toml or src/main.ms");
    }
    fs.create_directories(support.concat(root,"src"));
    fs.write_text(support.concat(root,"src/main.ms"),"print(\"Hello, Mulang!\");\n");
    fs.write_text(support.concat(root,"tau.toml"),"[package]\nname = \"" + name + "\"\nversion = \"0.1.0\"\nsource-root = \"src\"\n");
    val ignore = support.concat(root,".gitignore");
    if (fs.exists(ignore)) { fs.append_text(ignore,"\n/build/tau/\n"); }
    else { fs.write_text(ignore,"/build/tau/\n"); }
    io.write_all("Created " + root + "\n");
}
def run() : Unit {
    val args = util.decode(process.arguments());
    if (args.length() == 0) { usage(); return unit; }
    val command = args[0];
    if (command == "--version") { io.write_all("tau 0.1.0\n"); return unit; }
    if (command == "--help" or command == "-h" or command == "help") { usage(); return unit; }
    if (not support.has(["new","init","build","run","check","test","clean"],command)) { util.fail("unknown command: " + command); }
    var manifest = ""; var selected = ""; var destination = "";
    var test_selected = ""; var filter = "";
    var arguments = new Array[String](0); var i = 1;
    while (i < args.length()) {
        val arg = args[i]; i += 1;
        if (arg == "-h" or arg == "--help") { usage(); return unit; }
        if (arg == "--") {
            if (command != "run") { util.fail("program arguments are only supported by run"); }
            arguments = new Array[String](args.length()-i);
            for (j in 0:arguments.length()) { arguments[j] = args[i+j]; }
            i = args.length();
        } else {
            if (arg == "--manifest-path" or arg == "--bin" or arg == "--test" or arg == "--filter") {
                if (i >= args.length()) { util.fail("missing value for " + arg); }
                if (args[i] == "") { util.fail("empty value for " + arg); }
                if (arg == "--manifest-path") { manifest = args[i]; }
                else { if (arg == "--bin") { selected = args[i]; }
                else { if (arg == "--test") { test_selected = args[i]; } else { filter = args[i]; } } }
                i += 1;
            } else {
                if (command == "new" and destination == "" and not str.starts_with(arg,"-")) { destination = arg; }
                else { util.fail("unexpected argument: " + arg); }
            }
        }
    }
    if ((test_selected != "" or filter != "") and command != "test") { util.fail("--test and --filter are only supported by test"); }
    if (command == "new" or command == "init") {
        if (manifest != "" or selected != "") { util.fail("new/init do not accept project selection options"); }
        if (command == "new" and destination == "") { util.fail("new requires a destination path"); }
        if (command == "init") { destination = process.working_directory(); }
        initialize(destination,command == "init"); return unit;
    }
    if (selected != "" and command != "build" and command != "run" and command != "check") { util.fail("--bin is only supported by build/run/check"); }
    if (manifest == "") { manifest = util.manifest(process.working_directory()); }
    val package = config.load(manifest);
    if (command == "clean") { build.clean(package); return unit; }
    val home = process.environment("MULANG_HOME");
    if (home == "") { util.fail("MULANG_HOME is unset; use the installed tau launcher"); }
    val graph = project.resolve(package,support.concat(home,"stdlib"));
    if (command == "build") { build.build(package,graph,selected); }
    if (command == "check") { build.check(package,graph,selected); }
    if (command == "run") { build.run(package,graph,selected,arguments); }
    if (command == "test") { build.test(package,graph,test_selected,filter); }
}
run();
