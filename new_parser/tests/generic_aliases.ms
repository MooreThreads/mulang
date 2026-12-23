type Identity[T] = T;
type Values[T] = Array[Identity[T]];
type Grid[T] = Values[Values[T]];
type Transform[A,B] = A -> B;
type Pair[A,B] = Tuple[(A),(B)];

def apply_twice(f : Transform[Int,Int], value : Int) : Identity[Int] {
    return f(f(value));
}

val increment : Transform[Int,Int] = $x => x+1;
val grid : Grid[Int] = [[19,21],[20,22]];
print(apply_twice(increment, grid[0][0]+grid[0][1]));

record Box { value : Identity[Int] }
val pair : Pair[(Box),Int] = (Box(40),2);
val box = Box(42);
val wrapped : Identity[Box] = box;
print(box.value);
