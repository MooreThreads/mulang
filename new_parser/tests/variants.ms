# Non-generic variants, recursive payloads, constructor values and record patterns.
data IntList = Nil | Cons { head : Int, tail : IntList };

implement IntList {
    def length(self : Self) : Int {
        match self {
            case Nil => return 0;
            case Cons { tail } => return 1 + tail.length();
        }
    }
}

record Point { x : Int, y : Int }
def sum(point : Point) : Int {
    match point {
        case Point { x, y } => return x + y;
    }
}

data Counter = State { value : Int };
implement Counter {
    def step(self : Self, delta : Int) : Self {
        match self {
            case State { value } => return State(value + delta);
        }
    }
    def value(self : Self) : Int {
        match self {
            case State { value } => return value;
        }
    }
}

val construct = Cons;
val xs = construct(1)(Cons(2, Nil()));
print(xs.length());
print(sum(Point(3, 4)));
print(State(40).step(2).value());
