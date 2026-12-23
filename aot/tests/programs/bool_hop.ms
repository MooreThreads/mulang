def show(b : Bool) : Unit {
    print(b);
    return unit;
}

def forward(b : Bool) : Unit {
    show(b);
    return unit;
}

forward(true);
