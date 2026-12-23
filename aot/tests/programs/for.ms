def sum_for(n : Int) : Int {
    var acc : Int = 0;
    for (i in 0:n) {
        acc = acc + i;
    }
    return acc;
}

print(sum_for(10));
