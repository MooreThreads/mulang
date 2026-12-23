(* Automatic type inference examples.

   This file focuses on the "structured generic argument inference" cases:

   1. infer T from Array[T]
   2. infer T from Tuple[T, U]
   3. infer T through a function parameter plus a value parameter
   4. infer both T and U from a function argument and a generic record argument

   It also includes extra String / Float / Double cases so we can check that
   inference is stable across several concrete types, not only Int.
*)

record Box[T] {
    value : T
}

def applyTwice[T](f : T -> T, x : T) : T {
    return f(f(x));
}

def mapBox[T, U](f : T -> U, box : Box[T]) : Box[U] {
    return Box(f(box.value));
}

# 1) Infer T from Array[T]
var xs : Array[Int] = new Array[Int](2, 0);
xs[0] = 7;
var array_box = Box(xs);
print(array_box.value[0]);

var names : Array[String] = new Array[String](1, "");
names[0] = "mu";
var names_box = Box(names);
print(names_box.value[0]);

# 2) Infer T from Tuple[T, U]
var pair_box = Box((1, "one"));
print(pair_box.value);

# 3) Infer T through function parameter + value parameter
print(applyTwice($x => x + 1, 1));
print(applyTwice($s => s + "!", "mu"));
print(applyTwice($x => x + 1.0f, 1.5f));
print(applyTwice($x => x + 0.5, 1.5));

# 4) Infer both T and U from a function argument and a generic record argument
var mapped_int = mapBox($x => x + 1, Box(41));
print(mapped_int.value);

var mapped_string = mapBox($s => s + "!", Box("hello"));
print(mapped_string.value);

var mapped_float = mapBox($x => x + 1.0f, Box(1.5f));
print(mapped_float.value);

# 5) Infer lambda parameter from an explicitly typed local binding
var int_inc : Int -> Int = $x => x + 1;
print(int_inc(9));

var string_bang : String -> String = $s => s + "!";
print(string_bang("go"));

# 6) Infer lambda parameter from a declared function return type
def makeAdder() : Int -> Int {
    return $x => x + 10;
}

print(makeAdder()(5));
