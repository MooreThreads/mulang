module test_support.fixtures;
import std.fs as fs;
import std.string as str;
import std.process as process;
import std.test as test;

export record Frame { text : String, var position : Int }
implement Frame {
    def field(var self : Self) : String {
        var size = 0; var digits = 0;
        while (self.position < str.length(self.text) and str.byte_at(self.text,self.position) != 10) {
            val c = str.byte_at(self.text,self.position);
            if (c < 48 or c > 57) { test.fail("invalid fixture length digit"); }
            size = size*10+c-48; self.position += 1; digits += 1;
        }
        if (digits == 0 or self.position >= str.length(self.text)) { test.fail("missing fixture length terminator"); }
        self.position += 1;
        if (size > str.length(self.text)-self.position) { test.fail("fixture field exceeds input"); }
        val value = str.substring(self.text,self.position,size); self.position += size; return value;
    }
    def remaining(self : Self) : Bool { return self.position < str.length(self.text); }
    def number(var self : Self) : Int {
        val text = self.field(); var value = 0;
        for (i in 0:str.length(text)) { val c = str.byte_at(text,i); if (c < 48 or c > 57) { test.fail("invalid fixture integer"); } value = value*10+c-48; }
        return value;
    }
}
export def root() : String { return process.working_directory(); }
export def path(relative : String) : String { return root() + "/test/mulang/fixtures/" + relative; }
export def read(relative : String) : Frame { return Frame(fs.read_text(path(relative)),0); }
export def field(text : String) : String { return "%d\n" % (str.length(text),) + text; }
export def replace(text : String, old : String, replacement : String) : String {
    var output = ""; var position = 0; var found = str.index_of_from(text,old,position);
    if (found < 0) { return text; }
    while (found >= 0) {
        output = output + str.substring(text,position,found-position) + replacement;
        position = found + str.length(old); found = str.index_of_from(text,old,position);
    }
    return output + str.substring(text,position,str.length(text)-position);
}
export def expand(text : String, directory : String) : String {
    return replace(replace(text,"${REPO}",root()),"${CASE}",directory);
}

# Reframe canonical AST fields after expanding path placeholders. Lengths are
# byte counts, so replacing text in the encoded stream itself would corrupt it.
def join(parts : Array[String], start : Int, count : Int) : String {
    if (count == 0) { return ""; } if (count == 1) { return parts[start]; }
    val left = count/2; return join(parts,start,left)+join(parts,start+left,count-left);
}
export def expand_frames(text : String, directory : String) : String {
    val input = Frame(text,0); var parts = new Array[String](64); var count = 0;
    while (input.remaining()) {
        if (count == parts.length()) {
            val grown = new Array[String](count*2);
            for (i in 0:count) { grown[i] = parts[i]; } parts = grown;
        }
        parts[count] = field(expand(input.field(),directory)); count += 1;
    }
    return join(parts,0,count);
}

# Reviewed live-stdlib source migrations. This rewrites only the independent
# historical expectation; it never obtains an expected tree from the compiler.
# Float payloads are already binary64 bytes and remain untouched.
def current_module_node(input : Frame) : String {
    val tag = input.field(); val text = input.field(); val count = input.number();
    val children = new Array[String](count);
    for (i in 0:count) { children[i] = current_module_node(input); }
    if (tag == "SGenericDef" and
        (text == "__mod_std__tensor__full" or text == "__mod_std__tensor__from_array" or
         text == "__mod_std__tensor__reshape" or text == "__mod_std__tensor__assert_shape")) {
        children[1] = field("List") + field("") + field("0");
    }
    if (tag == "List") {
        var helper = -1; var caller = -1;
        val helper_header = field("SDef") + field("__mod_gui__layer__should_redraw");
        val caller_header = field("SGenericDef") + field("__mod_gui__layer__draw_cached_in_bounds");
        for (i in 0:count) {
            if (str.starts_with(children[i],helper_header)) { helper = i; }
            if (str.starts_with(children[i],caller_header)) { caller = i; }
        }
        if (helper >= 0 and caller >= 0 and helper > caller) {
            val moved = children[helper]; var i = helper;
            while (i > caller) { children[i] = children[i-1]; i = i-1; }
            children[caller] = moved;
        }
    }
    return field(tag) + field(text) + field("%d" % (count,)) + join(children,0,count);
}
export def module_frames(text : String, directory : String) : String {
    val input = Frame(expand_frames(text,directory),0);
    val output = current_module_node(input);
    if (input.remaining()) { test.fail("trailing module canonical data"); }
    return output;
}
