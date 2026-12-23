def classify(n : Int) : Int {
    if (n < 0) {
        return 0 - 1;
    } else {
        if (n == 0) {
            return 0;
        }
    }
    return 1;
}

print(classify(-5));
print(classify(0));
print(classify(5));
