from std.list import List, Nil, Cons, filter, flatMap, length, map, range, reverse;
from std.math import abs;

def printList(xs : List[Int]) : Unit {
    match xs {
        case Nil => return unit;
        case Cons { head, tail } => {
            print(head);
            printList(tail);
            return unit;
        }
    }
}

def isSafe(col : Int, placed : List[Int], distance : Int) : Bool {
    match placed {
        case Nil => return true;
        case Cons { head, tail } => {
            if (col == head or abs(col - head) == distance) {
                return false;
            }
            return isSafe(col, tail, distance + 1);
        }
    }
}

def backtrack(queens : List[Int]) : List[List[Int]] {
    if (length[Int](queens) == 8) {
        return Cons(head = queens, tail = Nil());
    }

    val safe_columns : List[Int] =
        filter[Int](range(0, 8), $col : Int => isSafe(col, queens, 1));
    return flatMap[Int, List[Int]](
        safe_columns,
        $col : Int => backtrack(Cons(head = col, tail = queens))
    );
}

val solutions : List[List[Int]] = backtrack(Nil());

match solutions {
    case Nil => {
        print(0);
    }
    case Cons { head, tail } => {
        val solution : List[Int] = reverse[Int](head);
        val shown_solution : List[Int] = map[Int, Int](solution, $col : Int => col + 1);
        val queen_count : Int = length[Int](solution);
        print(queen_count);
        printList(shown_solution);
    }
}
