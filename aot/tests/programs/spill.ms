def inc(x : Int) : Int {
    return x + 1;
}

def stress(a : Int) : Int {
    return inc(a) + inc(a) + inc(a) + inc(a) + inc(a) + inc(a)
         + inc(a) + inc(a) + inc(a) + inc(a) + inc(a) + inc(a);
}

print(stress(10));
