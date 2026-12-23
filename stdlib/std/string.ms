module std.string;

export extern def length(value : String) : Int;
export extern def byte_at(value : String, index : Int) : Int;
export extern def substring(value : String, start : Int, length : Int) : String;
export extern def index_of_from(value : String, needle : String, start : Int) : Int;
export extern def starts_with(value : String, prefix : String) : Bool;
export extern def ends_with(value : String, suffix : String) : Bool;
export extern def trim(value : String) : String;
