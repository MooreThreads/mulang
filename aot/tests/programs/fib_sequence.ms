def fib(n : Int) : Int {
    if (n < 2) {
        return n;
    }
    return fib(n - 1) + fib(n - 2);
}

def print_fib(count : Int) : Unit {
    for (i in 0:count) {
        print(fib(i));
    }
    return unit;
}

print_fib(12);
