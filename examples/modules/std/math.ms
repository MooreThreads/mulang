module std.math;

export type IntOp = Int -> Int -> Int;

export def add[T](a : T, b : T) : T {
    return a + b;
}

export record Box[T] {
    value : T
}
