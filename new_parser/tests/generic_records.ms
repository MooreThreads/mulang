record Box[T] { var value : T }
record Pair[A,B] { left : A, right : B }
record Mapper[A,B] { run : A -> B }
type Wrapped[T] = Box[Array[T]];

val counter : Box[Int] = Box(40);
counter.value += 2;
print(counter.value);

val pair = Pair(right = Box(true), left = Box(7));
match pair { case Pair { left } => print(left.value); }

val values = Box[Array[Int]]([40,41]);
val wrapped : Wrapped[Int] = values;
val mapper = Mapper($x : Int => x+1);
print(mapper.run(values.value[1]));
