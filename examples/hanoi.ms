def move(a : String, b : String, n : Int) {
    print("move plate %d from %s to %s." % (n, a, b));
}

def hanoi(a : String, c : String, b : String, n : Int) : Unit {
    if (n == 1) {
        move(a, c, 1);
        return unit;
    }

    hanoi(a, b, c, n-1);
    move(a, c, n);
    hanoi(b, c, a, n-1);
    return unit;
}


hanoi("A", "C", "B", 3);
