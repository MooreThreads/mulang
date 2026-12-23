module new_parser.ast;

# Arena indices keep the recursive syntax tree independent of object layout.
export record Node {
    tag : String,
    text : String,
    children : Array[Int]
}

export record Nodes {
    var items : Array[Int],
    var count : Int
}

implement Nodes {
    def push(var self : Self, value : Int) : Unit {
        if (self.count == self.items.length()) {
            val grown = new Array[Int](self.count * 2 + 4);
            for (i in 0:self.count) { grown[i] = self.items[i]; }
            self.items = grown;
        }
        self.items[self.count] = value;
        self.count += 1;
    }

    def array(self : Self) : Array[Int] {
        val result = new Array[Int](self.count);
        for (i in 0:self.count) { result[i] = self.items[i]; }
        return result;
    }
}

export def nodes() : Nodes {
    return Nodes(new Array[Int](4), 0);
}

export record Arena {
    var items : Array[Node],
    var count : Int
}

implement Arena {
    def node(var self : Self, tag : String, text : String, children : Array[Int]) : Int {
        if (self.count == self.items.length()) {
            val empty = Node("", "", new Array[Int](0));
            val grown = new Array[Node](self.count * 2 + 16, empty);
            for (i in 0:self.count) { grown[i] = self.items[i]; }
            self.items = grown;
        }
        val index = self.count;
        self.items[index] = Node(tag, text, children);
        self.count += 1;
        return index;
    }
    def leaf(var self : Self, tag : String, text : String) : Int {
        return self.node(tag, text, new Array[Int](0));
    }
    def list(var self : Self, values : Nodes) : Int {
        return self.node("List", "", values.array());
    }
}

export def arena() : Arena {
    val empty = Node("", "", new Array[Int](0));
    val result = Arena(new Array[Node](64, empty), 0);
    result.leaf("Error", "");
    return result;
}
