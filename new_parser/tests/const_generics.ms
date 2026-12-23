trait Read[N : Int] {
    def read(self : Self) : Int;
}
record Box[N : Int] { value : Int }
implement Read[M : Int] for Box[M : Int] {
    def read(self : Self) : Int { return self.value; }
}

record Buffer[T, Shape : Int...] { data : Array[T] }
type Wrapped[T, Dims : Int...] = Buffer[T, Dims...];
def identity[T, Dims : Int...](value : Buffer[T, Dims...]) : Buffer[T, Dims...] {
    return value;
}

val tensor : Buffer[Int, 2, 3] = Buffer[Int, 2, 3]([40, 42]);
val wrapped : Wrapped[Int, 2, 3] = tensor;
val copied = identity[Int, 2, 3](wrapped);
print(copied.data[1]);
val scalar = identity[Int](Buffer[Int]([7]));
print(scalar.data[0]);

data Tagged[T, N : Int] = Tag { value : T };
val tagged = Tag[Box[2], 3](Box[2](42));
match tagged { case Tag { value = boxed } => print(boxed.read()); }

val reader : Read[2] = Box[2](9);
print(reader.read());
