module new_parser.main;

import std.io as io;
import new_parser.parser as parser;

val result = parser.parse(io.read_all());
print(parser.to_json(result));
