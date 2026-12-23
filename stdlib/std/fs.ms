module std.fs;

export extern def exists(path : String) : Bool;
export extern def read_text(path : String) : String;
export extern def write_text(path : String, content : String) : Unit;
export extern def append_text(path : String, content : String) : Unit;
export extern def is_directory(path : String) : Bool;
export extern def absolute(path : String) : String;
export extern def create_directories(path : String) : Unit;
# Sorted directory entry names, encoded as length-framed strings with a count.
export extern def entries(path : String) : String;
export extern def remove_tree(path : String) : Unit;
export extern def temporary_directory() : String;
