def pick(a : Int, b : Int) : Int {
    var result : Int = 0;
    if (a > b) {
        result = a;
    } else {
        result = b;
    }
    return result;
}

print(pick(3, 5));
print(pick(9, 2));
