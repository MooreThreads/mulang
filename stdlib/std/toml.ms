module std.toml;

# Handles are owned by the parsed document. release invalidates all its children.
# parse returns zero on syntax errors; error supplies source/line/column details.
export extern def parse(text : String, source : String) : Int;
export extern def error() : String;
export extern def kind(node : Int) : String;
export extern def get(table : Int, key : String) : Int;
export extern def at(array : Int, index : Int) : Int;
export extern def size(node : Int) : Int;
export extern def key(table : Int, index : Int) : String;
export extern def text(node : Int) : String;
export extern def integer(node : Int) : Int;
export extern def boolean(node : Int) : Bool;
export extern def floating(node : Int) : Double;
export extern def release(document : Int) : Unit;
