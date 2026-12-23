var a = 1;
var b = 1;
var i = 0;

while (i < 10) {
    var t = a;
    a = a + b;
    b = t;
    print(a);
    i = i + 1;
}

