# Maintenance tool: refresh the frozen canonical AST field of module bundle
# fixtures after a reviewed stdlib change. Mirrors the link steps of
# test/mulang/tests/modules_test.ms and the canonical serializer of the
# frontend driver. Expected stdout and every other field are preserved; only
# the final AST field is regenerated. Run from the repository root:
#
#   MULANG_CLASSPATH=stdlib:. bin/mlc test/mulang/tools/refresh_bundles.ms -- \
#       bundle-012 bundle-013 ...
#
# Review the node-level diff and update fixtures/SHA256SUMS afterwards; do not
# run this as part of the ordinary test suite.

import new_parser.ast as ast;
import new_parser.linker as linker;
import new_compiler.bytecode as bc;
import std.fs as fs;
import std.process as process;
import std.string as str;
import std.binary as binary;
import std.io as io;

def field(text : String) : String {
    return "%d\n" % (str.length(text),) + text;
}

def driver_header(output : bc.Buffer, tag : String, text : String, children : Int) : Unit {
    output.append(field(tag)); output.append(field(text)); output.append(field("%d" % (children,)));
}

def driver_canonical(nodes : Array[ast.Node], index : Int, output : bc.Buffer) : Unit {
    val node = nodes[index]; var text = node.text;
    if (node.tag == "SCompoundAssign") {
        val target = nodes[node.children[0]];
        if (target.tag == "EVar") { driver_header(output,"SAssign",target.text,1); }
        if (target.tag == "EFieldAccess") {
            driver_header(output,"SFieldAssign",target.text,2);
            driver_canonical(nodes,target.children[0],output);
        }
        if (target.tag == "ESubscript") {
            driver_header(output,"SSubscriptAssign","",3);
            driver_canonical(nodes,target.children[0],output);
            driver_canonical(nodes,nodes[target.children[1]].children[0],output);
        }
        driver_header(output,"EBinOp",node.text,2);
        driver_canonical(nodes,node.children[0],output); driver_canonical(nodes,node.children[1],output); return unit;
    }
    if (node.tag == "EInt" or node.tag == "ConstInt") { text = "%d" % (bc.integer(text),); }
    if (node.tag == "EFloat" or node.tag == "EDouble") { text = binary.float64_le(binary.float_literal(text)); }
    output.append(field(node.tag)); output.append(field(text)); output.append(field("%d" % (node.children.length(),)));
    for (i in 0:node.children.length()) { driver_canonical(nodes,node.children[i],output); }
}

def replace_all(text : String, old : String, replacement : String) : String {
    var output : String = "";
    var position : Int = 0;
    var found : Int = str.index_of_from(text,old,position);
    if (found < 0) { return text; }
    while (found >= 0) {
        output = output + str.substring(text,position,found-position) + replacement;
        position = found + str.length(old); found = str.index_of_from(text,old,position);
    }
    return output + str.substring(text,position,str.length(text)-position);
}

def expand(text : String, directory : String) : String {
    return replace_all(replace_all(text,"${REPO}",process.working_directory()),"${CASE}",directory);
}

def next_field(text : String, pos : Int) : String {
    var size : Int = 0;
    var p : Int = pos;
    while (p < str.length(text) and str.byte_at(text,p) != 10) {
        size = size * 10 + (str.byte_at(text,p) - 48);
        p = p + 1;
    }
    p = p + 1;
    return str.substring(text,p,size);
}

def skip_field(text : String, pos : Int) : Int {
    var size : Int = 0;
    var p : Int = pos;
    while (p < str.length(text) and str.byte_at(text,p) != 10) {
        size = size * 10 + (str.byte_at(text,p) - 48);
        p = p + 1;
    }
    return p + 1 + size;
}

def parse_int(text : String) : Int {
    var value : Int = 0;
    for (i in 0:str.length(text)) {
        val c = str.byte_at(text,i);
        if (c < 48 or 57 < c) { return 0 - 1; }
        value = value * 10 + (c - 48);
    }
    return value;
}

def ast_start_of_last(text : String) : Int {
    var pos : Int = 0;
    while (skip_field(text,pos) != str.length(text)) {
        pos = skip_field(text,pos);
    }
    return pos;
}

def refresh(name : String) : Bool {
    val path = "test/mulang/fixtures/modules/" + name + ".frames";
    val text = fs.read_text(path);
    var pos : Int = skip_field(text,0);                 # label
    val kind = next_field(text,pos); pos = skip_field(text,pos);
    val relative = next_field(text,pos); pos = skip_field(text,pos);
    val directory = "/tmp/refresh-" + name;
    fs.create_directories(directory);
    val count = parse_int(next_field(text,pos)); pos = skip_field(text,pos);
    val roots = new Array[String](count);
    for (i in 0:count) { roots[i] = expand(next_field(text,pos),directory); pos = skip_field(text,pos); }
    val size = parse_int(next_field(text,pos)); pos = skip_field(text,pos);
    for (i in 0:size) {
        val file_path = directory + "/" + expand(next_field(text,pos),directory); pos = skip_field(text,pos);
        val content = expand(next_field(text,pos),directory); pos = skip_field(text,pos);
        var parent = str.length(file_path)-1;
        while (parent > 0 and str.byte_at(file_path,parent) != 47) { parent = parent-1; }
        fs.create_directories(str.substring(file_path,0,parent));
        fs.write_text(file_path,content);
    }
    pos = skip_field(text,pos);                         # expected stdout
    if (skip_field(text,pos) != str.length(text)) {
        print("skip " + name + ": trailing fields after AST");
        return false;
    }
    val entry = directory + "/" + relative;
    val result = linker.link("file",entry,roots);
    if (result.tree.error != "") {
        print("skip " + name + ": link error " + result.tree.error);
        return false;
    }
    val output = bc.buffer();
    driver_canonical(result.tree.nodes,result.tree.root,output);
    fs.write_text(path,str.substring(text,0,ast_start_of_last(text)) + field(output.bytes()));
    print("refreshed " + name + " AST: " + ("%d" % (str.length(output.bytes()),)) + " bytes");
    return true;
}

def run(names : Array[String], index : Int, count : Int) : Unit {
    if (index >= count) { return unit; }
    refresh(names[index]);
    run(names,index+1,count);
}

var args = process.arguments();
if (args == "") { args = "0\n"; }
var names = new Array[String](32);
var name_count = 0;
var pos = skip_field(args,0);
val total = parse_int(next_field(args,0));
for (i in 0:total) {
    if (name_count < names.length()) {
        val value = next_field(args,pos);
        if (value != "" and value != "tools.refresh_bundles" and value != "--") {
            names[name_count] = value; name_count += 1;
        }
    }
    pos = skip_field(args,pos);
}
if (name_count == 0) { io.write_error("usage: refresh_bundles.ms bundle-012 ...\n"); }
else { run(names,0,name_count); }
