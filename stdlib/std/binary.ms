module std.binary;

# Primitive byte/numeric conversions. Container formats and instruction
# layouts belong to Mulang code, rather than this native boundary.
export extern def byte(value : Int) : String;
export extern def int64_le(value : Int) : String;
export extern def float32_le(value : Double) : String;
export extern def float64_le(value : Double) : String;
export extern def float_literal(text : String) : Double;
