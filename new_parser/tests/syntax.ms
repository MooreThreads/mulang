# This fixture exercises grammar; it need not typecheck or execute.
module parser.fixture;
import foo.bar;
import foo.bar as fb;
from foo.bar import alpha, beta as b;
export extern def native(x : String) : Unit;
export val pi : Double = 3.14159D;
export var pending : Int;
export var count = 0;
export type Identity[T] = T -> T;
type Bare = Name;
type Qualified = foo.bar.Name;
type Applied = foo.bar.Name[Int, N, 3, -2, Ns..., (Int -> Int)];
type Tuples = Tuple[Int, Array[String], (Bool -> Unit)];
type Function = Int -> Float -> Double;
data Singleton = Only { value : Int };
export data Maybe[T] = Nothing | Just { value : T };
export record Box[T, N : Int, Ns : Int...] { var value : T, sizes : Array[Int] }
export trait Ops[T, N : Int, Ns : Int...] {
    def get(self : Self) : T;
    def inferred(self : Self);
    operator +(self : Self, rhs : Self) : Self;
    operator ~(self : Self) : Self;
}
implement Box[T, N : Int, Ns : Int...] {
    def get(self : Self) : T { return self.value; }
    operator +(self : Self, rhs : Self) : Self { return rhs; }
}
implement Ops[T, N : Int, Ns : Int...] for Box[T, N : Int, Ns : Int...] {
    def get(self : Self) : T { return self.value; }
}
implement Ops[Int, -2, 4, Ns..., Array[Int], foo.Bar[Bool], (Int -> Unit)] for Box[T] {}
export def identity[T](var x : T) : T { return x; }
def inferred(x : Int) { print(x); }
extern def external(var x : Int) : Unit;
var uninitialized : Int;
val immutable = unit;
var mutable = true;
val single = (1,);
val tuple = (1, 2.5f, 3.0e-2F, 4.0d, 5.0E+1, "字符串\n\r\t\"\\");
val array = [1, 2, 3];
val blank = new Array[Int](3);
val initialized = new Array[Int](3, 7);
val closure = $var x : Int => $y => x + y;
val inferred_closure = $var x => x;
val typed_closure = $x : Int => x;
val expression = not 1 < 2 and true or false |> consume;
val bits = ~(1 | 2 ^ 3 & 4 << 5 + 6 * -7 % 8 / 9 >> 1);
val compare = 1 < 2 <= 3 > 4 >= 5 == 6 != 7;
val apply = maker[Int](name = 3, other = 4)(5).value[0, 1];
a = 1; a += 2;
a.value = 3; a.value += 4;
a[0] = 5; a[0] += 6;
if (true) { print(1); } else { print(2); }
if (false) { print(3); }
while (true) { break; continue; }
for (i in 0:10) { print(i); }
for (i in -1 + 2:10:-2) { print(i); }
for (value in values) { print(value); }
match value {
    case Nothing => print(0);
    case Just { value = item, other } => { print(item); return other; }
}
(* Block comments stop at the first closing delimiter. *)
Int; Float; Double; Bool; String; Unit; Array;
