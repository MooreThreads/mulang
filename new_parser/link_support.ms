module new_parser.link_support;

import std.string as str;

# Small mutable tables for module interfaces; scopes use persistent name arrays.
export record Table {
    var keys : Array[String],
    var values : Array[String],
    var count : Int
}
implement Table {
    def get(self : Self, key : String) : String {
        for (i in 0:self.count) { if (self.keys[i] == key) { return self.values[i]; } }
        return "";
    }
    def put(var self : Self, key : String, value : String) : Unit {
        for (i in 0:self.count) {
            if (self.keys[i] == key) { self.values[i] = value; return unit; }
        }
        if (self.count == self.keys.length()) {
            val keys = new Array[String](self.count * 2 + 8);
            val values = new Array[String](self.count * 2 + 8);
            for (i in 0:self.count) { keys[i] = self.keys[i]; values[i] = self.values[i]; }
            self.keys = keys; self.values = values;
        }
        self.keys[self.count] = key; self.values[self.count] = value; self.count += 1;
    }
    def first(var self : Self, key : String, value : String) : Unit {
        if (self.get(key) == "") { self.put(key, value); }
    }
    def copy(self : Self) : Table {
        val result = Table(new Array[String](self.count + 8), new Array[String](self.count + 8), self.count);
        for (i in 0:self.count) { result.keys[i] = self.keys[i]; result.values[i] = self.values[i]; }
        return result;
    }
}
export def table() : Table { return Table(new Array[String](8), new Array[String](8), 0); }
export def has(names : Array[String], name : String) : Bool {
    for (i in 0:names.length()) { if (names[i] == name) { return true; } }
    return false;
}
export def add(names : Array[String], name : String) : Array[String] {
    if (has(names, name)) { return names; }
    val result = new Array[String](names.length() + 1);
    for (i in 0:names.length()) { result[i] = names[i]; }
    result[names.length()] = name; return result;
}
export def merge(left : Array[String], right : Array[String]) : Array[String] {
    var result = left;
    for (i in 0:right.length()) { result = add(result, right[i]); }
    return result;
}
export def split(value : String, separator : String) : Array[String] {
    var result = new Array[String](0);
    var start = 0;
    for (i in 0:str.length(value)) {
        if (str.substring(value, i, 1) == separator) {
            # Preserve repeated/empty components so module-name validation can reject them.
            val grown = new Array[String](result.length() + 1);
            for (j in 0:result.length()) { grown[j] = result[j]; }
            grown[result.length()] = str.substring(value, start, i - start);
            result = grown; start = i + 1;
        }
    }
    val grown = new Array[String](result.length() + 1);
    for (j in 0:result.length()) { grown[j] = result[j]; }
    grown[result.length()] = str.substring(value, start, str.length(value) - start);
    return grown;
}
export def join(parts : Array[String], separator : String) : String {
    var result = "";
    for (i in 0:parts.length()) {
        if (i > 0) { result = result + separator; }
        result = result + parts[i];
    }
    return result;
}
export def concat(root : String, path : String) : String {
    if (root == "") { return path; }
    if (str.ends_with(root, "/")) { return root + path; }
    return root + "/" + path;
}
export def basename(path : String) : String {
    var end = str.length(path);
    while (end > 1 and str.substring(path, end - 1, 1) == "/") { end = end - 1; }
    var start = end;
    while (start > 0 and str.substring(path, start - 1, 1) != "/") { start = start - 1; }
    if (end == 1 and path == "/") { return "/"; }
    if (end == 0) { return "."; }
    return str.substring(path, start, end - start);
}
export def dirname(path : String) : String {
    var end = str.length(path);
    while (end > 1 and str.substring(path, end - 1, 1) == "/") { end = end - 1; }
    while (end > 0 and str.substring(path, end - 1, 1) != "/") { end = end - 1; }
    if (end == 0) { return "."; }
    while (end > 1 and str.substring(path, end - 1, 1) == "/") { end = end - 1; }
    return str.substring(path, 0, end);
}
export def stem(path : String) : String {
    val name = basename(path);
    if (str.ends_with(name, ".ms")) { return str.substring(name, 0, str.length(name) - 3); }
    return name;
}
export def prefix(module_name : String) : String {
    if (module_name == "") { return "__mod___"; }
    return "__mod_" + join(split(module_name, "."), "__") + "__";
}
export record Request {
    text : String,
    var position : Int,
    var error : String
}
implement Request {
    def field(var self : Self) : String {
        var size = 0;
        var digits = 0;
        while (self.position < str.length(self.text) and str.byte_at(self.text, self.position) != 10) {
            val c = str.byte_at(self.text, self.position);
            if (c < 48 or c > 57 or size > str.length(self.text)) {
                self.error = "Invalid linker request"; return "";
            }
            size = size * 10 + c - 48; self.position += 1; digits += 1;
        }
        if (digits == 0 or self.position >= str.length(self.text)) {
            self.error = "Invalid linker request"; return "";
        }
        self.position += 1;
        if (size > str.length(self.text) - self.position) {
            self.error = "Truncated linker request"; return "";
        }
        val result = str.substring(self.text, self.position, size);
        self.position += size; return result;
    }
}
