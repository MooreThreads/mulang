record Point {
    x : Int,
    y : Int
}

record Box[T] {
    value : T
}

var p : Point = Point(x = 1, y = 2);
var box : Box[Int] = Box[Int](p.x + p.y);

print(box.value);
