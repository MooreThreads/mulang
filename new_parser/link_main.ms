module new_parser.link_main;

import std.io as io;
import std.string as str;
import new_parser.link_support as support;
import new_parser.linker as linker;
import new_parser.parser as parser;

# Versioned byte-length framing preserves newlines, quotes and UTF-8 in paths.
val request = support.Request(io.read_all(), 0, "");
val version = request.field();
val mode = request.field();
val input = request.field();
var roots = new Array[String](0);
while (request.position < str.length(request.text) and request.error == "") {
    roots = support.add(roots, request.field());
}
if (version != "mulang-link-v1" and request.error == "") { request.error = "Unsupported linker request version"; }
if (request.error != "") {
    print("{\"kind\":\"module\",\"error\":" + parser.quote(request.error) + "}");
} else {
    print(linker.to_json(linker.link(mode, input, roots)));
}
