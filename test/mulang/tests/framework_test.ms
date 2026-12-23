import std.test as test;
import std.fs as fs;
import std.string as str;
import std.list as list;
import std.math as math;
import std.process as process;

record Point { x : Int, y : Int }
def same_point(a : Point, b : Point) : Bool { return a.x == b.x and a.y == b.y; }
def show_point(p : Point) : String { return "Point(%d,%d)" % (p.x,p.y); }

def primitives(u : Unit) : Unit {
    test.check(test.int,"integer",42,6*7);
    test.check(test.bool,"boolean",true,1<2);
    test.check(test.string,"UTF-8","你好","你"+"好");
    test.check(test.unit_value,"unit",unit,unit);
    test.check_true("true",true); test.check_false("false",false);
    test.check_contains("substring","中文","a中文b");
}
def collections(u : Unit) : Unit {
    test.check(test.array(test.int),"integer array",[1,2,3],[1,2,3]);
    test.check(test.array(test.string),"string array",["a","中文"],["a","中文"]);
    test.check(test.array(test.array(test.int)),"nested arrays",[[1,2],[3]],[[1,2],[3]]);
    test.check(test.list(test.int),"list",list.range(0,3),list.range(0,3));
    test.check_false("different arrays",test.array(test.int).equal([1],[2]));
    test.check_false("different lengths",test.array(test.int).equal([1],[1,2]));
}
def floating(u : Unit) : Unit {
    test.check(test.double(0.000001),"double",0.3,0.1+0.2);
    test.check(test.float(0.0001f),"float",0.3f,0.1f+0.2f);
    val nan = math.sqrt(-1.0); val infinity = math.exp(1000.0);
    test.check(test.double(0.0),"NaN",nan,nan);
    test.check(test.double(0.0),"infinity",infinity,infinity);
    test.check_false("different infinities",test.double(0.0).equal(infinity,-infinity));
    test.check_false("NaN versus number",test.double(1.0).equal(nan,0.0));
}
def custom(u : Unit) : Unit {
    val point = test.Testable(same_point,show_point);
    test.check(point,"custom record",Point(1,2),Point(1,2));
    test.check(test.array(point),"custom record array",[Point(1,2)],[Point(1,2)]);
}
def fixtures(u : Unit) : Unit {
    val directory = test.temp_dir();
    test.check_true("owned temporary directory",fs.is_directory(directory));
    fs.write_text(directory + "/中文 file.txt","hello\n");
    test.check(test.string,"fixture bytes","hello\n",fs.read_text(directory + "/中文 file.txt"));
}
def quote(u : Unit) : Unit {
    test.check(test.string,"quoted diagnostics","\"a\\n\\t\\\"\\\\中文\"",test.quote("a\n\t\"\\中文"));
    var large = "x"; for (i in 0:17) { large = large + large; }
    test.check_true("bounded string diagnostics",str.length(test.quote(large)) < 1024);
    test.check_contains("original byte count","131072 bytes",test.quote(large));
    var unicode = "中"; for (i in 0:7) { unicode = unicode + unicode; }
    var prefix = ""; for (i in 0:85) { prefix = prefix + "中"; }
    test.check(test.string,"UTF-8 truncation boundary","\"" + prefix + "\" ... (384 bytes)",test.quote(unicode));
    test.check_true("bounded array diagnostics",str.length(test.array(test.int).show(new Array[Int](10000))) < 1024);
    test.check_contains("bounded list diagnostics","...",test.list(test.int).show(list.range(0,100)));
}
test.run("framework",[test.group("assertions",[
    test.test_case("primitives",primitives),test.test_case("collections",collections),
    test.test_case("floating",floating),test.test_case("custom",custom),
    test.test_case("quote",quote),test.test_case("fixtures",fixtures)
])]);
