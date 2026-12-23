module new_parser.check_main;

import std.io as io;
import std.string as str;
import new_parser.link_support as support;
import new_parser.linker as linker;
import new_parser.parser as parser;
import new_parser.typechecker as checker;

val request = support.Request(io.read_all(), 0, "");
val version = request.field();
val mode = request.field();
val input = request.field();
var roots = new Array[String](0);
while (request.position < str.length(request.text) and request.error == "") {
    roots = support.add(roots, request.field());
}
if (version != "mulang-link-v1" and request.error == "") { request.error = "Unsupported checker request version"; }
if (request.error != "") {
    print("{\"kind\":\"module\",\"error\":" + parser.quote(request.error) + "}");
} else {
    val linked = linker.link(mode, input, roots);
    if (linked.tree.error != "") { print(linker.to_json(linked)); }
    else { print(checker.to_json(checker.check(linked.tree))); }
}
