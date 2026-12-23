module app.main;

import std.math as math;
import std.util as util;
from std.math import add;

var f : Int -> Int -> Int = add[Int];
var box : math.Box[Int] = math.Box[Int](value = f(40, 2));

print(box.value);
print(util.inc(box.value));
