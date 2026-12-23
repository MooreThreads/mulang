module std.test;

import std.fs as fs;
import std.io as io;
import std.math as math;
import std.process as process;
import std.string as str;
from std.list import List, Nil, Cons;

export record Testable[T] { equal : T -> T -> Bool, show : T -> String }
export record TestCase { name : String, body : Unit -> Unit }
export record Group { name : String, cases : Array[TestCase] }

export def fail(message : String) : Unit {
    io.write_error("Assertion failed: " + message + "\n"); process.exit(1);
}
export def skip(reason : String) : Unit {
    io.write_error("Skipped: " + reason + "\n"); process.exit(77);
}
export def quote(value : String) : String {
    var result = "\"";
    var limit = str.length(value);
    if (limit > 256) {
        limit = 256;
        while (limit > 0 and (str.byte_at(value,limit) & 192) == 128) { limit = limit - 1; }
    }
    for (i in 0:limit) {
        val c = str.byte_at(value,i);
        if (c == 34) { result = result + "\\\""; }
        else { if (c == 92) { result = result + "\\\\"; }
        else { if (c == 10) { result = result + "\\n"; }
        else { if (c == 13) { result = result + "\\r"; }
        else { if (c == 9) { result = result + "\\t"; }
        else { if (c == 0) { result = result + "\\0"; }
        else { result = result + str.substring(value,i,1); } } } } } }
    }
    result = result + "\"";
    if (limit < str.length(value)) { result = result + " ... (%d bytes)" % (str.length(value),); }
    return result;
}
export def check[T](kind : Testable[T], label : String, expected : T, actual : T) : Unit {
    if (not kind.equal(expected,actual)) {
        fail(label + "\n  expected: " + kind.show(expected) + "\n  actual:   " + kind.show(actual));
    }
}
def same_int(a : Int, b : Int) : Bool { return a == b; }
def show_int(value : Int) : String { return "%d" % (value,); }
def same_bool(a : Bool, b : Bool) : Bool { return a == b; }
def show_bool(value : Bool) : String { if (value) { return "true"; } return "false"; }
def same_string(a : String, b : String) : Bool { return a == b; }
def same_unit(a : Unit, b : Unit) : Bool { return true; }
def show_unit(value : Unit) : String { return "unit"; }
def show_double(value : Double) : String { return "%s" % (value,); }
def show_float(value : Float) : String { return "%s" % (value,); }
export val int : Testable[Int] = Testable[Int](same_int,show_int);
export val bool : Testable[Bool] = Testable[Bool](same_bool,show_bool);
export val string : Testable[String] = Testable[String](same_string,quote);
export val unit_value : Testable[Unit] = Testable[Unit](same_unit,show_unit);

export def double(tolerance : Double) : Testable[Double] {
    if (tolerance < 0.0 or not math.isfinite(tolerance)) { fail("floating tolerance must be finite and nonnegative"); }
    def equal(a : Double, b : Double) : Bool {
        if (a == b or (math.isnan(a) and math.isnan(b))) { return true; }
        return math.fabs(a-b) <= tolerance;
    }
    return Testable[Double](equal,show_double);
}
export def float(tolerance : Float) : Testable[Float] {
    val kind = double(cvtDouble(tolerance));
    def equal(a : Float, b : Float) : Bool { return kind.equal(cvtDouble(a),cvtDouble(b)); }
    return Testable[Float](equal,show_float);
}
export def array[T](item : Testable[T]) : Testable[Array[T]] {
    def equal(a : Array[T], b : Array[T]) : Bool {
        if (a.length() != b.length()) { return false; }
        for (i in 0:a.length()) { if (not item.equal(a[i],b[i])) { return false; } }
        return true;
    }
    def show(values : Array[T]) : String {
        var text = "["; var limit = values.length();
        if (limit > 32) { limit = 32; }
        for (i in 0:limit) {
            if (i > 0) { text = text + ", "; } text = text + item.show(values[i]);
        }
        if (limit < values.length()) { text = text + ", ... (%d items)" % (values.length(),); }
        return text + "]";
    }
    return Testable[Array[T]](equal,show);
}
export def list[T](item : Testable[T]) : Testable[List[T]] {
    def equal(a : List[T], b : List[T]) : Bool {
        match a {
            case Nil => { match b { case Nil => return true; case Cons { head, tail } => return false; } }
            case Cons { head = ah, tail = at } => {
                match b { case Nil => return false; case Cons { head = bh, tail = bt } => return item.equal(ah,bh) and equal(at,bt); }
            }
        }
    }
    def contents(values : List[T], remaining : Int) : String {
        match values {
            case Nil => return "";
            case Cons { head, tail } => {
                if (remaining == 0) { return "..."; }
                val text = item.show(head);
                match tail { case Nil => return text; case Cons => return text + ", " + contents(tail,remaining-1); }
            }
        }
    }
    def show(values : List[T]) : String { return "[" + contents(values,32) + "]"; }
    return Testable[List[T]](equal,show);
}
export def check_true(label : String, actual : Bool) : Unit { check[Bool](bool,label,true,actual); }
export def check_false(label : String, actual : Bool) : Unit { check[Bool](bool,label,false,actual); }
export def check_contains(label : String, expected : String, actual : String) : Unit {
    if (str.index_of_from(actual,expected,0) < 0) { fail(label + "\n  expected substring: " + quote(expected) + "\n  actual: " + quote(actual)); }
}
export def test_case(name : String, body : Unit -> Unit) : TestCase { return TestCase(name,body); }
export def group(name : String, cases : Array[TestCase]) : Group { return Group(name,cases); }
export def temp_dir() : String {
    val directory = process.environment("MULANG_TEST_TMP");
    if (directory == "") { fail("temp_dir is only available inside a test case"); }
    return directory;
}
def validate(name : String) : Unit {
    if (name == "" or str.index_of_from(name,"\n",0) >= 0 or str.index_of_from(name,"\r",0) >= 0) {
        fail("test names must be nonempty single-line strings");
    }
    for (i in 0:str.length(name)) { if (str.byte_at(name,i) == 0) { fail("test names must not contain NUL"); } }
}
def report(passed : Int, failed : Int, skipped : Int) : Unit {
    val path = process.environment("MULANG_TEST_REPORT");
    if (path != "") {
        fs.write_text(path,process.encode(["mulang-test-v1","%d" % (passed,),"%d" % (failed,),"%d" % (skipped,)]));
    }
}
export def run(suite : String, groups : Array[Group]) : Unit {
    validate(suite);
    var names = new Array[String](0);
    # Check all identities before starting children; duplicate names are errors.
    for (g in 0:groups.length()) {
        validate(groups[g].name);
        for (c in 0:groups[g].cases.length()) {
            validate(groups[g].cases[c].name);
            val name = suite + "/" + groups[g].name + "/" + groups[g].cases[c].name;
            for (i in 0:names.length()) { if (names[i] == name) { fail("duplicate test case: " + name); } }
            val grown = new Array[String](names.length()+1);
            for (i in 0:names.length()) { grown[i] = names[i]; } grown[names.length()] = name; names = grown;
        }
    }
    val selected = process.environment("MULANG_TEST_CASE");
    if (selected != "") {
        for (g in 0:groups.length()) {
            for (c in 0:groups[g].cases.length()) {
                val name = suite + "/" + groups[g].name + "/" + groups[g].cases[c].name;
                if (name == selected) { groups[g].cases[c].body(unit); process.exit(0); }
            }
        }
        fail("unknown test case selection: " + selected);
    }
    val bytecode = process.bytecode();
    if (bytecode == "") { fail("the VM must expose the current bytecode path"); }
    val filter = process.environment("MULANG_TEST_FILTER");
    var passed = 0; var failed = 0; var skipped = 0;
    report(0,0,0);
    for (g in 0:groups.length()) {
        for (c in 0:groups[g].cases.length()) {
            val name = suite + "/" + groups[g].name + "/" + groups[g].cases[c].name;
            if (filter == "" or str.index_of_from(name,filter,0) >= 0) {
                val directory = fs.temporary_directory();
                val result = process.capture([process.executable(),bytecode],process.working_directory(),
                    ["MULANG_VM_QUIET","1","MULANG_TEST_CASE",name,"MULANG_TEST_TMP",directory,"MULANG_TEST_REPORT",""]);
                fs.remove_tree(directory);
                if (result.status == 0) { passed += 1; io.write_all("PASS " + name + "\n"); }
                else {
                    if (result.status == 77) { skipped += 1; io.write_all("SKIP " + name + "\n"); }
                    else { failed += 1; io.write_error("FAIL " + name + " (exit %d)\n" % (result.status,)); }
                    io.write_error(result.stdout + result.stderr);
                }
                report(passed,failed,skipped);
            }
        }
    }
    io.write_all("Suite " + suite + ": %d passed, %d failed, %d skipped\n" % (passed,failed,skipped));
    if (failed != 0) { process.exit(1); }
    process.exit(0);
}
