data List[T] =
    Nil
  | Cons { head : T, tail : List[T] };

def printList(xs : List[Int]) : Unit {
    match xs {
        case Nil => return unit;
        case Cons { head, tail } => {
            val value : Int = head;
            val rest : List[Int] = tail;
            print(value);
            printList(rest);
            return unit;
        }
    }
}

def listLength(xs : List[Int]) : Int {
    match xs {
        case Nil => return 0;
        case Cons { head, tail } => {
            val rest : List[Int] = tail;
            return 1 + listLength(rest);
        }
    }
}

def take(xs : List[Int], n : Int) : List[Int] {
    if (n == 0) {
        return Nil();
    }
    match xs {
        case Nil => return Nil();
        case Cons { head, tail } => {
            val value : Int = head;
            val rest : List[Int] = tail;
            return Cons(head = value, tail = take(rest, n - 1));
        }
    }
}

def drop(xs : List[Int], n : Int) : List[Int] {
    if (n == 0) {
        return xs;
    }
    match xs {
        case Nil => return Nil();
        case Cons { head, tail } => {
            val rest : List[Int] = tail;
            return drop(rest, n - 1);
        }
    }
}

def merge(left : List[Int], right : List[Int]) : List[Int] {
    match left {
        case Nil => return right;
        case Cons { head, tail } => {
            val leftHead : Int = head;
            val leftTail : List[Int] = tail;
            match right {
                case Nil => return left;
                case Cons { head, tail } => {
                    val rightHead : Int = head;
                    val rightTail : List[Int] = tail;
                    if (leftHead < rightHead or leftHead == rightHead) {
                        return Cons(head = leftHead, tail = merge(leftTail, right));
                    }
                    return Cons(head = rightHead, tail = merge(left, rightTail));
                }
            }
        }
    }
}

def mergesort(xs : List[Int]) : List[Int] {
    val size : Int = listLength(xs);
    if (size < 2) {
        return xs;
    }
    val mid : Int = size / 2;
    val left : List[Int] = take(xs, mid);
    val right : List[Int] = drop(xs, mid);
    return merge(mergesort(left), mergesort(right));
}

val values : List[Int] =
    Cons(
        head = 3,
        tail = Cons(
            head = 2,
            tail = Cons(
                head = 6,
                tail = Cons(
                    head = 4,
                    tail = Cons(
                        head = 5,
                        tail = Cons(
                            head = 1,
                            tail = Cons(
                                head = 9,
                                tail = Cons(
                                    head = 8,
                                    tail = Cons(head = 7, tail = Nil())
                                )
                            )
                        )
                    )
                )
            )
        )
    );

printList(mergesort(values));
