module new_parser.cache_format;

# Small length-framed binary format shared by compiler cache artifacts.
# All multi-byte integers are little-endian, matching std.binary.

import std.binary as binary;
import std.string as str;
import new_parser.ast as ast;
import new_parser.type_support as support;

val MAX_ITEMS : Int = 4000000;

export record Builder {
    var parts : Array[String],
    var count : Int,
    var length : Int
}

export def builder() : Builder {
    return Builder(new Array[String](64), 0, 0);
}

implement Builder {
    def append(var self : Self, value : String) : Unit {
        if (str.length(value) == 0) { return unit; }
        if (self.count == self.parts.length()) {
            val grown = new Array[String](self.count * 2 + 16);
            for (i in 0:self.count) { grown[i] = self.parts[i]; }
            self.parts = grown;
        }
        self.parts[self.count] = value; self.count += 1; self.length += str.length(value);
    }
    def u32(var self : Self, value : Int) : Unit {
        self.append(str.substring(binary.int64_le(value), 0, 4));
    }
    def u64(var self : Self, value : Int) : Unit {
        self.append(binary.int64_le(value));
    }
    def text(var self : Self, value : String) : Unit {
        self.u32(str.length(value)); self.append(value);
    }
    def slice(self : Self, start : Int, count : Int) : String {
        if (count == 0) { return ""; }
        if (count == 1) { return self.parts[start]; }
        val left = count / 2;
        return self.slice(start, left) + self.slice(start + left, count - left);
    }
    def bytes(self : Self) : String {
        return self.slice(0, self.count);
    }
}

export record Reader {
    text : String,
    var position : Int,
    var ok : Bool
}

export def reader(value : String) : Reader {
    return Reader(value, 0, true);
}

implement Reader {
    def take(var self : Self, count : Int) : String {
        if (not self.ok or count < 0 or str.length(self.text) - self.position < count) {
            self.ok = false; return "";
        }
        val value = str.substring(self.text, self.position, count);
        self.position += count;
        return value;
    }
    def u32(var self : Self) : Int {
        if (not self.ok or str.length(self.text) - self.position < 4) {
            self.ok = false; return 0;
        }
        var value = 0;
        for (i in 0:4) {
            value = value | (str.byte_at(self.text, self.position + i) << (i * 8));
        }
        self.position += 4;
        return value;
    }
    def u64(var self : Self) : Int {
        if (not self.ok or str.length(self.text) - self.position < 8) {
            self.ok = false; return 0;
        }
        var value = 0;
        for (i in 0:8) {
            value = value | (str.byte_at(self.text, self.position + i) << (i * 8));
        }
        self.position += 8;
        return value;
    }
    def text_value(var self : Self) : String {
        val count = self.u32();
        return self.take(count);
    }
    def at_end(self : Self) : Bool {
        return self.position == str.length(self.text);
    }
}

def empty_node() : ast.Node {
    return ast.Node("", "", new Array[Int](0));
}

export def write_arena(output : Builder, value : ast.Arena) : Unit {
    output.u64(value.count);
    for (i in 0:value.count) {
        val node = value.items[i];
        output.text(node.tag); output.text(node.text);
        output.u64(node.children.length());
        for (j in 0:node.children.length()) { output.u64(node.children[j]); }
    }
}

export def read_arena(input : Reader) : ast.Arena {
    val count = input.u64();
    if (not input.ok or count < 1 or MAX_ITEMS < count) {
        input.ok = false;
        return ast.Arena(new Array[ast.Node](0, empty_node()), 0);
    }
    val items = new Array[ast.Node](count, empty_node());
    for (i in 0:count) {
        val tag = input.text_value();
        val text = input.text_value();
        val child_count = input.u64();
        if (not input.ok or child_count < 0 or MAX_ITEMS < child_count) {
            input.ok = false;
            return ast.Arena(new Array[ast.Node](0, empty_node()), 0);
        }
        val children = new Array[Int](child_count, 0);
        for (j in 0:child_count) {
            val child = input.u64();
            if (not input.ok or child < 0 or count <= child) {
                input.ok = false;
                return ast.Arena(new Array[ast.Node](0, empty_node()), 0);
            }
            children[j] = child;
        }
        items[i] = ast.Node(tag, text, children);
    }
    return ast.Arena(items, count);
}

export def write_table(output : Builder, value : support.IntTable) : Unit {
    output.u64(value.count);
    for (i in 0:value.count) {
        output.text(value.keys[i]); output.u64(value.values[i]);
    }
}

export def read_table(input : Reader) : support.IntTable {
    val count = input.u64();
    if (not input.ok or count < 0 or MAX_ITEMS < count) {
        input.ok = false;
        return support.IntTable(new Array[String](0), new Array[Int](0), 0);
    }
    val keys = new Array[String](count, "");
    val values = new Array[Int](count, 0);
    for (i in 0:count) {
        keys[i] = input.text_value(); values[i] = input.u64();
    }
    return support.IntTable(keys, values, count);
}

export def read_arena_unchecked(input : Reader) : ast.Arena {
    val count = input.u64();
    if (not input.ok or count < 1 or MAX_ITEMS < count) {
        input.ok = false;
        return ast.Arena(new Array[ast.Node](0, empty_node()), 0);
    }
    val items = new Array[ast.Node](count, empty_node());
    for (i in 0:count) {
        val tag = input.text_value(); val text = input.text_value(); val child_count = input.u64();
        if (not input.ok or child_count < 0 or MAX_ITEMS < child_count) {
            input.ok = false;
            return ast.Arena(new Array[ast.Node](0, empty_node()), 0);
        }
        val children = new Array[Int](child_count, 0);
        for (j in 0:child_count) { children[j] = input.u64(); }
        items[i] = ast.Node(tag, text, children);
    }
    return ast.Arena(items, count);
}
