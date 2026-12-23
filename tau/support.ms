module tau.support;

import std.fs as fs;
import std.io as io;
import std.process as process;
import std.string as str;
import new_parser.link_support as support;

export def fail(message : String) : Unit {
    io.write_error("tau: " + message + "\n"); process.exit(1);
}
export def number(text : String) : Int {
    var result = 0;
    if (text == "") { fail("invalid length-framed count"); }
    for (i in 0:str.length(text)) {
        val digit = str.byte_at(text,i);
        if (digit < 48 or digit > 57) { fail("invalid length-framed count"); }
        result = result * 10 + digit - 48;
    }
    return result;
}
export def decode(text : String) : Array[String] {
    val request = support.Request(text,0,"");
    val count = number(request.field());
    if (count > str.length(text)) { fail("invalid length-framed count"); }
    val values = new Array[String](count);
    for (i in 0:count) { values[i] = request.field(); }
    if (request.error != "" or request.position != str.length(text)) { fail("invalid length-framed data"); }
    return values;
}
export def name_valid(name : String) : Bool {
    if (name == "" or name == "." or name == "..") { return false; }
    for (i in 0:str.length(name)) {
        val c = str.byte_at(name,i);
        if (not ((c >= 65 and c <= 90) or (c >= 97 and c <= 122) or (c >= 48 and c <= 57) or c == 95 or c == 45)) { return false; }
    }
    return true;
}
export def inside(root : String, path : String) : Bool {
    return path == root or str.starts_with(path,root + "/");
}
export def relative_path(root : String, path : String, label : String) : String {
    if (path == "" or str.starts_with(path,"/")) { fail(label + " must be a nonempty relative path"); }
    val absolute = fs.absolute(support.concat(root,path));
    if (not inside(root,absolute)) { fail(label + " escapes the package directory: " + path); }
    return absolute;
}
export def manifest(start : String) : String {
    var directory = fs.absolute(start);
    while (true) {
        val path = support.concat(directory,"tau.toml");
        if (fs.exists(path) and not fs.is_directory(path)) { return path; }
        val parent = support.dirname(directory);
        if (parent == directory) { fail("cannot find tau.toml in this directory or its parents"); return ""; }
        directory = parent;
    }
    return "";
}
