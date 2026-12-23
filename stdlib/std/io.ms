module std.io;

# Read stdin to EOF without interpreting source text or changing its bytes.
export extern def read_all() : String;
export extern def read_line() : String;
export extern def write_all(value : String) : Unit;
export extern def write_error(value : String) : Unit;
