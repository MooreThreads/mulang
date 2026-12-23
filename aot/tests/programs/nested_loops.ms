def grid(n : Int, m : Int) : Int {
    var acc : Int = 0;
    for (i in 0:n) {
        for (j in 0:m) {
            acc = acc + i * m + j;
        }
    }
    return acc;
}

print(grid(3, 4));
