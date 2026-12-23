def start() {
    print("hello");
}

def add(var a : Int, b : Int) {
    a = a + 1;
    print(a + b);
}

def sum(a : Int, b : Int) {
    # a is 'val' by default, so this is error:
    # a = a + 1;
    return a + b;
}

print(start());
add(3, 4);
print(sum(3, 4));

var sum_all : Int -> Int -> Int = sum;
print(sum_all(3, 4));
