def inc(x : Int) : Int {
    return x + 1;
}

def wrap(x : Int) : Int {
    return inc(x);
}

def is_big(x : Int) : Bool {
    return x > 100;
}

def wrap_bool(x : Int) : Bool {
    return is_big(x);
}

print(wrap(41));
print(wrap_bool(200));
print(wrap_bool(2));
