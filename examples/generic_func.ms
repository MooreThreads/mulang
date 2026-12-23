# Generic code receives the operation explicitly; T/U imply no arithmetic.
def add[T, U](var a:T, var b:U, combine:T->U->T):T {
    return combine(a, b);
}

print(add[Int, Int](1, 2, $x:Int => $y:Int => x + y));
print(add[String, String]("a", "b", $x:String => $y:String => x + y));
