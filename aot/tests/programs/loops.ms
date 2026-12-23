def sum_to(n : Int) : Int {
    var acc : Int = 0;
    var i : Int = 0;
    while (i <= n) {
        acc = acc + i;
        i = i + 1;
    }
    return acc;
}

print(sum_to(10));
