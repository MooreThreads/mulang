data List[T] =
    Nil
  | Cons { head : T, tail : List[T] };

record ListIter[T] {
    var state : List[T]
}

implement ListIter[T] {
    def has_next(self : Self) : Bool {
        match self.state {
            case Nil => return false;
            case Cons { head, tail } => return true;
        }
    }

    def next(var self : Self) : T {
        match self.state {
            case Nil => return self.next();
            case Cons { head, tail } => {
                self.state = tail;
                return head;
            }
        }
    }
}

implement List[T] {
    def iter(self : Self) : ListIter[T] {
        return ListIter[T](self);
    }
}

def length(xs : List[Int]) : Int {
    match xs {
        case Nil => return 0;
        case Cons { head = h, tail = t } => return 1 + length(t);
    }
}

var xs : List[Int] =
    Cons(head = 1, tail = Cons(head = 2, tail = Cons(head = 3, tail = Nil())));

print(length(xs));
for (item in xs) {
    print(item);
}
