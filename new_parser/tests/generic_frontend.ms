import std.list as list;

trait Read[T] { def read(self : Self) : T; }
record Box[T] { var value : T }
implement Box[T] {
    def set(self : Self, value : T) : Unit { self.value = value; }
}
implement Read[U] for Box[U] {
    def read(self : Self) : U { return self.value; }
}
data Option[T] = Absent | Present { value : T };
implement Option[T] {
    def unwrap(self : Self, fallback : T) : T {
        match self { case Absent => return fallback; case Present { value } => return value; }
    }
}
def apply[A,B](f : A -> B, x : A) : B { return f(x); }

val box = Box(40);
box.set(apply($value => value+2, box.read()));
val readable : Read[Int] = box;
print(readable.read());
val wrapped = Present[Box[Int]](box);
match wrapped {
    case Absent => print(0);
    case Present { value = boxed } => print(boxed.read());
}
val xs : list.List[Int] = list.Cons(7,list.Cons(8,list.Nil()));
print(list.length(xs));
val doubled = list.map(xs, $value => value*2);
print(list.fold(doubled,0,$sum => $value => sum+value));
