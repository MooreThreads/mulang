module std.json;

# Handles are owned by the parsed document. release invalidates all its children.
# parse returns zero on syntax errors; error supplies source/line/column details.
export extern def parse(text : String, source : String) : Int;
# Background variant: parse_file_bg reads and parses on a worker thread and
# returns a job id; poll with 0 running / 1 done / 2 failed, then collect the
# document handle with parse_file_result (which erases the job).
export extern def parse_file_bg(path : String, source : String) : Int;
export extern def parse_file_poll(job : Int) : Int;
export extern def parse_file_result(job : Int) : Int;
export extern def parse_file_error(job : Int) : String;
export extern def error() : String;
export extern def kind(node : Int) : String;
export extern def get(object : Int, key : String) : Int;
export extern def at(array : Int, index : Int) : Int;
export extern def size(node : Int) : Int;
export extern def key(object : Int, index : Int) : String;
export extern def text(node : Int) : String;
export extern def integer(node : Int) : Int;
export extern def boolean(node : Int) : Bool;
export extern def floating(node : Int) : Double;
export extern def is_null(node : Int) : Bool;
export extern def release(document : Int) : Unit;
