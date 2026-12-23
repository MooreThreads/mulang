def printArray(xs : Array[Int], size : Int) : Unit {
    var i : Int = 0;
    while (i < size) {
        print(xs[i]);
        i = i + 1;
    }
    return unit;
}

def swap(xs : Array[Int], i : Int, j : Int) : Unit {
    val temp : Int = xs[i];
    xs[i] = xs[j];
    xs[j] = temp;
    return unit;
}

def partition(xs : Array[Int], low : Int, high : Int) : Int {
    val pivot : Int = xs[high];
    var store : Int = low;
    var i : Int = low;

    while (i < high) {
        if (xs[i] < pivot or xs[i] == pivot) {
            swap(xs, store, i);
            store = store + 1;
        }
        i = i + 1;
    }

    swap(xs, store, high);
    return store;
}

def quicksortRange(xs : Array[Int], low : Int, high : Int) : Unit {
    if (low < high) {
        val pivotIndex : Int = partition(xs, low, high);
        quicksortRange(xs, low, pivotIndex - 1);
        quicksortRange(xs, pivotIndex + 1, high);
    }
    return unit;
}

var values : Array[Int] = [3, 2, 6, 4, 5, 1, 9, 8, 7];

quicksortRange(values, 0, 8);
printArray(values, 9);
