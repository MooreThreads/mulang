module new_parser.type_support;

import std.string as str;

export record IntTable {
    var keys : Array[String],
    var values : Array[Int],
    var count : Int
}
implement IntTable {
    def find(self : Self, name : String) : Int {
        for (i in 0:self.count) { if (self.keys[i] == name) { return i; } }
        return -1;
    }
    def get(self : Self, name : String) : Int {
        val i = self.find(name);
        if (i < 0) { return -1; }
        return self.values[i];
    }
    def put(var self : Self, name : String, value : Int) : Unit {
        val index = self.find(name);
        if (index >= 0) { self.values[index] = value; return unit; }
        if (self.count == self.keys.length()) {
            val keys = new Array[String](self.count * 2 + 8);
            val values = new Array[Int](self.count * 2 + 8);
            for (i in 0:self.count) { keys[i] = self.keys[i]; values[i] = self.values[i]; }
            self.keys = keys; self.values = values;
        }
        self.keys[self.count] = name; self.values[self.count] = value; self.count += 1;
    }
    def copy(self : Self) : IntTable {
        val result = IntTable(new Array[String](self.count + 8), new Array[Int](self.count + 8), self.count);
        for (i in 0:self.count) { result.keys[i] = self.keys[i]; result.values[i] = self.values[i]; }
        return result;
    }
}
export def table() : IntTable { return IntTable(new Array[String](8), new Array[Int](8), 0); }

export record Binding {
    name : String,
    typ : Int,
    mutable : Bool,
    initialized : Bool,
    named_function : Bool
}
export record Bindings {
    var items : Array[Binding],
    var count : Int
}
implement Bindings {
    def find(self : Self, name : String) : Int {
        for (i in 0:self.count) { if (self.items[i].name == name) { return i; } }
        return -1;
    }
    def put(var self : Self, binding : Binding) : Unit {
        val i = self.find(binding.name);
        if (i >= 0) { self.items[i] = binding; return unit; }
        if (self.count == self.items.length()) {
            val empty = Binding("", 0, false, false, false);
            val grown = new Array[Binding](self.count * 2 + 8, empty);
            for (i in 0:self.count) { grown[i] = self.items[i]; }
            self.items = grown;
        }
        self.items[self.count] = binding; self.count += 1;
    }
    def copy(self : Self) : Bindings {
        val empty = Binding("", 0, false, false, false);
        val result = Bindings(new Array[Binding](self.count + 8, empty), self.count);
        for (i in 0:self.count) { result.items[i] = self.items[i]; }
        return result;
    }
}
export def bindings() : Bindings {
    val empty = Binding("", 0, false, false, false);
    return Bindings(new Array[Binding](8, empty), 0);
}
# Copy an already-verified prefix without repeated linear lookups.
export def prefix_bindings(source : Bindings, count : Int) : Bindings {
    val empty = Binding("", 0, false, false, false);
    val items = new Array[Binding](count + 8, empty);
    for (i in 0:count) { items[i] = source.items[i]; }
    return Bindings(items, count);
}
export def prefix_table(source : IntTable, count : Int) : IntTable {
    val keys = new Array[String](count + 8);
    val values = new Array[Int](count + 8);
    for (i in 0:count) { keys[i] = source.keys[i]; values[i] = source.values[i]; }
    return IntTable(keys, values, count);
}
export def prefix_binding_names_match(outer : Bindings, inner : Bindings) : Bool {
    if (inner.count < outer.count) { return false; }
    for (i in 0:outer.count) {
        if (outer.items[i].name != inner.items[i].name) { return false; }
    }
    return true;
}
export def prefix_table_keys_match(outer : IntTable, inner : IntTable) : Bool {
    if (inner.count < outer.count) { return false; }
    for (i in 0:outer.count) {
        if (outer.keys[i] != inner.keys[i]) { return false; }
    }
    return true;
}

export record Scope {
    vars : Bindings,
    funcs : IntTable,
    aliases : IntTable,
    alias_defs : IntTable,
    function_id : Int,
    loop_depth : Int,
    depth : Int
}
export def child(env : Scope, function_id : Int, loop_depth : Int) : Scope {
    return Scope(env.vars.copy(), env.funcs.copy(), env.aliases.copy(), env.alias_defs.copy(), function_id, loop_depth, env.depth + 1);
}
export def root() : Scope { return Scope(bindings(), table(), table(), table(), -1, 0, 0); }

export def constructor_matches(requested : String, actual : String) : Bool {
    return actual == requested or str.ends_with(actual, "__" + requested);
}

# Match context merges use bytewise key order.
export def before(left : String, right : String) : Bool {
    var limit = str.length(left);
    if (str.length(right) < limit) { limit = str.length(right); }
    for (i in 0:limit) {
        val a = str.byte_at(left, i); val b = str.byte_at(right, i);
        if (a != b) { return a < b; }
    }
    return str.length(left) < str.length(right);
}

export def binary_method(op : String) : String {
    if (op == "Add") { return "__add__"; }
    if (op == "Sub") { return "__sub__"; }
    if (op == "Mul") { return "__mul__"; }
    if (op == "Div") { return "__div__"; }
    if (op == "Mod") { return "__mod__"; }
    if (op == "BitAnd") { return "__and__"; }
    if (op == "BitOr") { return "__or__"; }
    if (op == "BitXor") { return "__xor__"; }
    if (op == "Shl") { return "__lshift__"; }
    if (op == "GtGt") { return "__rshift__"; }
    if (op == "Lt") { return "__lt__"; }
    if (op == "Le") { return "__le__"; }
    if (op == "Gt") { return "__gt__"; }
    if (op == "Ge") { return "__ge__"; }
    if (op == "Eq") { return "__eq__"; }
    if (op == "Ne") { return "__ne__"; }
    return "";
}
