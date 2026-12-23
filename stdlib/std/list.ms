module std.list;

export data List[T] =
    Nil
  | Cons { head : T, tail : List[T] };

export data Option[T] =
    None
  | Some { value : T };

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

export record Indexed[T] {
    value : T,
    index : Int
}

export def fold[T, U](xs : List[T], init : U, f : U -> T -> U) : U {
    match xs {
        case Nil => return init;
        case Cons { head, tail } => return fold[T, U](tail, f(init)(head), f);
    }
}

export def length[T](xs : List[T]) : Int {
    match xs {
        case Nil => return 0;
        case Cons { head, tail } => return 1 + length[T](tail);
    }
}

export def map[T, U](xs : List[T], f : T -> U) : List[U] {
    match xs {
        case Nil => return Nil();
        case Cons { head, tail } => {
            return Cons(head = f(head), tail = map[T, U](tail, f));
        }
    }
}

export def append[T](xs : List[T], ys : List[T]) : List[T] {
    match xs {
        case Nil => return ys;
        case Cons { head, tail } => {
            return Cons(head = head, tail = append[T](tail, ys));
        }
    }
}

export def concat[T](xss : List[List[T]]) : List[T] {
    match xss {
        case Nil => return Nil();
        case Cons { head, tail } => return append[T](head, concat[T](tail));
    }
}

export def flatMap[T, U](xs : List[T], f : T -> List[U]) : List[U] {
    return concat[U](map[T, List[U]](xs, f));
}

def reverseFrom[T](xs : List[T], acc : List[T]) : List[T] {
    match xs {
        case Nil => return acc;
        case Cons { head, tail } => {
            return reverseFrom[T](tail, Cons(head = head, tail = acc));
        }
    }
}

export def reverse[T](xs : List[T]) : List[T] {
    return reverseFrom[T](xs, Nil());
}

export def range(start : Int, stop : Int) : List[Int] {
    if (start < stop) {
        return Cons(head = start, tail = range(start + 1, stop));
    }
    return Nil();
}

export def all[T](xs : List[T], pred : T -> Bool) : Bool {
    match xs {
        case Nil => return true;
        case Cons { head, tail } => {
            if (pred(head)) {
                return all[T](tail, pred);
            }
            return false;
        }
    }
}

export def any[T](xs : List[T], pred : T -> Bool) : Bool {
    match xs {
        case Nil => return false;
        case Cons { head, tail } => {
            if (pred(head)) {
                return true;
            }
            return any[T](tail, pred);
        }
    }
}

def enumerateFrom[T](xs : List[T], start : Int) : List[Indexed[T]] {
    match xs {
        case Nil => return Nil();
        case Cons { head, tail } => {
            return Cons(
                head = Indexed[T](value = head, index = start),
                tail = enumerateFrom[T](tail, start + 1)
            );
        }
    }
}

export def enumerate[T](xs : List[T]) : List[Indexed[T]] {
    return enumerateFrom[T](xs, 0);
}

export def filter[T](xs : List[T], pred : T -> Bool) : List[T] {
    match xs {
        case Nil => return Nil();
        case Cons { head, tail } => {
            val rest : List[T] = filter[T](tail, pred);
            if (pred(head)) {
                return Cons(head = head, tail = rest);
            } else {
                return rest;
            }
        }
    }
}
