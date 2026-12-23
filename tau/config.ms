module tau.config;

import std.fs as fs;
import std.toml as toml;
import std.string as str;
import new_parser.link_support as support;
import tau.support as util;

export record Target { name : String, path : String }
export record Project {
    root : String,
    name : String,
    version : String,
    source : String,
    bins : Array[Target],
    test_root : String,
    tests : Array[Target],
    tests_explicit : Bool,
    dependency_names : Array[String],
    dependency_paths : Array[String]
}
def require_kind(node : Int, kind : String, label : String) : Unit {
    if (node == 0) { util.fail("missing " + label); }
    if (toml.kind(node) != kind) { util.fail(label + " must be a TOML " + kind); }
}
def fields(node : Int, allowed : Array[String], label : String) : Unit {
    require_kind(node,"table",label);
    for (i in 0:toml.size(node)) {
        val key = toml.key(node,i);
        if (not support.has(allowed,key)) { util.fail("unknown field " + label + "." + key); }
    }
}
def string_field(node : Int, key : String, fallback : String, required : Bool, label : String) : String {
    val value = toml.get(node,key);
    if (value == 0) {
        if (required) { util.fail("missing " + label + "." + key); }
        return fallback;
    }
    require_kind(value,"string",label + "." + key);
    val text = toml.text(value);
    if (text == "") { util.fail(label + "." + key + " must not be empty"); }
    return text;
}
export def load(path : String) : Project {
    val absolute = fs.absolute(path);
    if (not fs.exists(absolute) or fs.is_directory(absolute)) { util.fail("manifest not found: " + absolute); }
    val root = support.dirname(absolute);
    val document = toml.parse(fs.read_text(absolute),absolute);
    if (document == 0) { util.fail(toml.error()); }
    fields(document,["package","bin","test","dependencies"],"manifest");
    val package = toml.get(document,"package");
    fields(package,["name","version","source-root","test-root"],"package");
    val name = string_field(package,"name","",true,"package");
    if (not util.name_valid(name)) { util.fail("invalid package name: " + name); }
    val version = string_field(package,"version","0.1.0",false,"package");
    val source = util.relative_path(root,string_field(package,"source-root","src",false,"package"),"package.source-root");
    if (not fs.is_directory(source)) { util.fail("source directory not found: " + source); }
    val test_root = util.relative_path(root,string_field(package,"test-root","tests",false,"package"),"package.test-root");
    var bins = new Array[Target](0,Target("",""));
    val configured = toml.get(document,"bin");
    if (configured != 0) {
        require_kind(configured,"array","bin (use [[bin]])");
        bins = new Array[Target](toml.size(configured),Target("",""));
        var names = new Array[String](0);
        for (i in 0:bins.length()) {
            val target = toml.at(configured,i); fields(target,["name","path"],"bin");
            val target_name = string_field(target,"name","",true,"bin");
            if (not util.name_valid(target_name)) { util.fail("invalid target name: " + target_name); }
            if (support.has(names,target_name)) { util.fail("duplicate target: " + target_name); }
            names = support.add(names,target_name);
            val target_path = util.relative_path(root,string_field(target,"path","",true,"bin"),"bin.path");
            if (not str.starts_with(target_path,source + "/") or not str.ends_with(target_path,".ms")) {
                util.fail("bin.path must be an .ms file inside package.source-root");
            }
            if (not fs.exists(target_path) or fs.is_directory(target_path)) { util.fail("target source not found: " + target_path); }
            bins[i] = Target(target_name,target_path);
        }
    } else {
        val main = support.concat(source,"main.ms");
        if (fs.exists(main) and not fs.is_directory(main)) { bins = [Target(name,main)]; }
    }
    val configured_tests = toml.get(document,"test");
    var tests = new Array[Target](0,Target("",""));
    if (configured_tests != 0) {
        require_kind(configured_tests,"array","test (use [[test]])");
        tests = new Array[Target](toml.size(configured_tests),Target("",""));
        var names = new Array[String](0);
        for (i in 0:tests.length()) {
            val target = toml.at(configured_tests,i); fields(target,["name","path"],"test");
            val target_name = string_field(target,"name","",true,"test");
            if (not util.name_valid(target_name)) { util.fail("invalid test target name: " + target_name); }
            if (support.has(names,target_name)) { util.fail("duplicate test target: " + target_name); }
            names = support.add(names,target_name);
            val target_path = util.relative_path(root,string_field(target,"path","",true,"test"),"test.path");
            if (not str.starts_with(target_path,test_root + "/") or not str.ends_with(target_path,".ms")) {
                util.fail("test.path must be an .ms file inside package.test-root");
            }
            if (not fs.exists(target_path) or fs.is_directory(target_path)) { util.fail("test source not found: " + target_path); }
            tests[i] = Target(target_name,target_path);
        }
    }
    val dependencies = toml.get(document,"dependencies");
    var dep_names = new Array[String](0); var dep_paths = new Array[String](0);
    if (dependencies != 0) {
        require_kind(dependencies,"table","dependencies");
        dep_names = new Array[String](toml.size(dependencies)); dep_paths = new Array[String](toml.size(dependencies));
        for (i in 0:dep_names.length()) {
            val dep_name = toml.key(dependencies,i);
            if (not util.name_valid(dep_name)) { util.fail("invalid dependency name: " + dep_name); }
            val dep = toml.get(dependencies,dep_name);
            fields(dep,["path"],"dependencies." + dep_name);
            val configured_path = string_field(dep,"path","",true,"dependencies." + dep_name);
            var dep_path = configured_path;
            if (not str.starts_with(dep_path,"/")) { dep_path = support.concat(root,dep_path); }
            dep_names[i] = dep_name; dep_paths[i] = support.concat(fs.absolute(dep_path),"tau.toml");
        }
    }
    toml.release(document);
    return Project(root,name,version,source,bins,test_root,tests,configured_tests != 0,dep_names,dep_paths);
}
