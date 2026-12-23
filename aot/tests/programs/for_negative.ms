def sum_down(n : Int) : Int {
    var acc : Int = 0;
    for (i in n:0:-1) {
        acc = acc + i;
    }
    return acc;
}

print(sum_down(5));
