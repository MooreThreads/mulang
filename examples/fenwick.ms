record Fenwick {
    data : Array[Int]
}

implement Fenwick {
    def add(self : Self, index : Int, delta : Int) : Unit {
        var i = index;
        while (i < self.data.length()) {
            self.data[i] = self.data[i] + delta;
            i = i + (i & (0 - i));
        }
    }

    def prefix_sum(self : Self, index : Int) : Int {
        var i = index;
        var acc = 0;
        while (0 < i) {
            acc = acc + self.data[i];
            i = i - (i & (0 - i));
        }
        return acc;
    }

    def range_sum(self : Self, left : Int, right : Int) : Int {
        return self.prefix_sum(right) - self.prefix_sum(left - 1);
    }
}

var fw = Fenwick(new Array[Int](8, 0));
fw.add(1, 3);
fw.add(2, 1);
fw.add(3, 4);
fw.add(4, 1);
fw.add(5, 5);
fw.add(6, 9);
fw.add(7, 2);

print(fw.prefix_sum(5));
print(fw.range_sum(3, 6));

fw.add(4, 6);
print(fw.prefix_sum(4));
