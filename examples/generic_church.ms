type Act[T] = T->T;
type F = Act[Int];
type CNum = Act[F];

var zero = $var f:F => $var x :Int => x;
var inc:F = $var x : Int => x + 1;
var succ:CNum->CNum = $var num:CNum => $var f:F => $var x:Int => f(num(f)(x));
var one = succ(zero);
var two = succ(one);
var three = succ(two);
var add:CNum->CNum->CNum = $var m : CNum => $var n: CNum => $var f : F => $var x:Int => m(f)(n(f)(x));

var five = add(three)(two);
var mul = $var m:CNum => $var n:CNum => $var f:F => $var x:Int => m(n(f))(x);

var ten = mul(two)(five);

print(ten(inc)(0));
