"""P1-03: match type bindings, coverage, snapshots and portable templates."""
from pathlib import Path
import os
import struct
import subprocess
import sys
import tempfile

compiler = Path(sys.argv[1]).resolve()
stdlib = Path(__file__).resolve().parents[2] / "stdlib"


def run(*args, error=None, env=None):
    result = subprocess.run(
        [str(compiler), *map(str, args), "--root", str(stdlib)],
        text=True, capture_output=True, timeout=90, env=env,
    )
    if error is None:
        assert result.returncode == 0, (args, result.stdout, result.stderr)
        return result.stdout
    assert result.returncode != 0 and error in result.stdout + result.stderr, (
        args, result.stdout, result.stderr,
    )


def public(source, target):
    data = bytearray(source.read_bytes())
    directory = struct.unpack_from("<I", data, 24)[0]
    for i in range(struct.unpack_from("<H", data, 12)[0]):
        entry = directory + 20 * i
        if struct.unpack_from("<H", data, entry)[0] == 10:
            struct.pack_into("<H", data, entry, 65000)
    target.write_bytes(data)


with tempfile.TemporaryDirectory(prefix="mulang-match-types-") as directory:
    root = Path(directory)

    def source(name, text):
        path = root / (name + ".ms")
        path.write_text(text)
        return path

    main = source("main", '''
type Num = Int | Float | Double;
def number(x:Num):Int {return match x {
    case n:Int => n+1; case n:Float => cvtInt(n)+2;
    case n:Double => cvtInt(n)+3;
};}
print(number(4));print(number(4.0f));print(number(4.0));
def scalar(x:Bool|String|Unit):Int {match x {
    case b:Bool => {if(b){return 1;}return 0;}
    case s:String => {print(s);return 2;}
    case u:Unit => return 3;
}}
print(scalar(true));print(scalar(false));print(scalar("s"));print(scalar(unit));
record Box{var value:Int}
record Other{value:Int}
data Tree=Leaf|Branch{n:Int};
def nominal(x:Box|Tree|Other|Int):Int {match x {
    case b:Box => {b.value+=1;return b.value;}
    case t:Tree => {match t {case Leaf=>return 8;case Branch{n}=>return n;}}
    case o:Other => return o.value;
    case n:Int => return n;
}}
val box=Box(4);print(nominal(box));print(box.value);
print(nominal(Leaf()));print(nominal(Branch(9)));print(nominal(Other(10)));print(nominal(11));
def literal(x:Int|String|Bool):Int {return match x {
    case 0=>1;case n:Int=>n;case "x"=>3;case s:String=>4;
    case true=>5;case false=>6;
};}
print(literal(0));print(literal(7));print(literal("x"));print(literal("y"));print(literal(true));print(literal(false));
def structural(x:Box|Tree|String):Int {return match x {
    case Box{value=n}=>n;case Leaf=>1;case Branch{n}=>n;case s:String=>3;
};}
print(structural(box));print(structural(Leaf()));print(structural(Branch(2)));print(structural("s"));
def nested(x:Tuple[Int|String,Bool]):Int {return match x {
    case (n:Int,true)=>n;case (s:String,true)=>2;case (_,false)=>3;
};}
print(nested((8,true)));print(nested(("s",true)));print(nested((1,false)));
record Holder{var value:Int|String}
def field(x:Holder):Int {return match x {case Holder{value=n:Int}=>n;case Holder{value=s:String}=>2;};}
print(field(Holder(12)));print(field(Holder("s")));
def tuple_union(x:Tuple[Int,Bool]|String):Int {return match x {
    case (n,true)=>n;case (_,false)=>0;case s:String=>2;
};}
print(tuple_union((13,true)));print(tuple_union("s"));
var calls=0;
def next():Int|String {calls+=1;return 20;}
val y=99;match next() {case y:Int=>{print(y+1);val f=$()=>y+2;print(f());}case s:String=>print(0);}
print(calls);print(y);
var current:Int|String=30;
match current {case y:Int=>{current="changed";print(y+1);}case s:String=>print(0);}
print(current);
val holder=Holder(40);
match holder.value {case y:Int=>{holder.value="changed";print(y+1);}case s:String=>print(0);}
val xs:Array[Int|String]=[50];
match xs[0] {case y:Int=>{xs[0]="changed";print(y+1);}case s:String=>print(0);}
val alias:Int|String=1;match alias {case _:Int=>print(60);case _:String=>print(0);}
''')
    expected = "\n".join(map(str, [
        5, 6, 7, 1, 0, "s", 2, 3, 5, 5, 8, 9, 10, 11,
        1, 7, 3, 4, 5, 6, 5, 1, 2, 3, 8, 2, 3, 12, 2, 13, 2,
        21, 22, 1, 99, 31, "changed", 41, 51, 60,
    ])) + "\n"
    assert run("--no-cache", main) == expected
    env = dict(os.environ, MULANG_CACHE_DIR=str(root / "cache"))
    assert run(main, env=env) == expected
    assert run(main, env=env) == expected

    # Opaque members remain legal to store and handle through a wildcard.
    opaque = source("opaque", '''
def other(x:Int|Array[String]):Int {return match x {case n:Int=>n;case _=>0;};}
print(other(7));print(other(["x"]));
''')
    assert run("--no-cache", opaque) == "7\n0\n"

    capture = source("capture", '''
def close(x:Int|String):()->Int {return match x {case n:Int=>$()=>n+1;case s:String=>$()=>0;};}
val f=close(8);print(f());val g=close("s");print(g());
match 3 {case n:Int=>print(n+1);}
''')
    assert run("--no-cache", capture) == "9\n0\n4\n"

    cases = [
        ("duplicate_alias", "type Number=Int;def f(x:Int|String):Int{return match x{case n:Number=>n;case m:Int=>m;case s:String=>2;};}", "Unreachable"),
        ("duplicate_binding", "record Pair{a:Int|String,b:Int}def f(x:Pair):Int{return match x{case Pair{a=n:Int,b=n}=>n;case _=>0;};}", "Duplicate pattern binding"),
        ("no_constructor_type", "data Maybe=Empty|Some{n:Int};def f(x:Maybe):Int{return match x{case y:Some=>0;case _=>1;};}", "Unknown type"),
        ("missing", "def f(x:Int|String):Int{return match x{case n:Int=>n;};}", "Non-exhaustive"),
        ("literal_missing", 'def f(x:Int|String):Int{return match x{case 1=>1;case s:String=>2;};}', "Non-exhaustive"),
        ("duplicate", "def f(x:Int|String):Int{return match x{case n:Int=>n;case m:Int=>m;case s:String=>2;};}", "Unreachable"),
        ("literal_unreachable", "def f(x:Int|String):Int{return match x{case n:Int=>n;case 1=>2;case s:String=>3;};}", "Unreachable"),
        ("wildcard_unreachable", "def f(x:Int|String):Int{return match x{case _=>0;case n:Int=>n;};}", "Unreachable"),
        ("impossible", "def f(x:Int|String):Int{return match x{case n:Bool=>0;case _=>1;};}", "cannot match"),
        ("array", "def f(x:Array[Int]|String):Int{return match x{case a:Array[Int]=>1;case _=>0;};}", "not reliably"),
        ("function", "def f(x:(Int->Int)|String):Int{return match x{case a:Int->Int=>1;case _=>0;};}", "not reliably"),
        ("generic", "record Box[T]{value:T}def f(x:Box[Int]|String):Int{return match x{case b:Box[Int]=>b.value;case _=>0;};}", "not reliably"),
        ("empty_pack", "record Box[N:Int...]{value:Int}def f(x:Box[]|String):Int{return match x{case b:Box[]=>b.value;case _=>0;};}", "not reliably"),
        ("symbolic", "def f[T](x:T):Int{return match x{case y:T=>1;case _=>0;};}", "not reliably"),
        ("trait", "trait Read{def n(self:Self):Int;}def f(x:Read|String):Int{return match x{case y:Read=>1;case _=>0;};}", "not reliably"),
        ("union_target", "def f(x:Int|String):Int{return match x{case y:Int|String=>1;case _=>0;};}", "not reliably"),
        ("erased_structure", "record Box[T]{value:T}def f(x:Box[Int]|Box[String]):Int{return match x{case Box{value=v}=>0;case _=>1;};}", "erased union"),
        ("opaque_tuple", "def f[T](x:T|Tuple[Int,Bool]):Int{return match x{case (n,b)=>n+1;case _=>0;};}", "erased union"),
        ("original", "def f(x:Int|String):Int{match x{case y:Int=>return x+1;case s:String=>return 0;}}", "numeric"),
        ("mutate", "def f(x:Int|String):Int{match x{case y:Int=>{y=2;return y;}case s:String=>return 0;}}", "immutable"),
        ("escape", "def f(x:Int|String):Int{match x{case y:Int=>print(y);case s:String=>print(s);}return y;}", "Unbound variable"),
        ("float_literal", "def f(x:Float|Int):Int{return match x{case 1.0f=>1;case _=>0;};}", "Expected"),
        ("no_is", "val x:Int|String=1;if(x is Int){print(x);}", "Expected"),
    ]
    for name, text, error in cases:
        run("--no-cache", source(name, text), error=error)

    library = source("patterns", '''module patterns;
export record Box{value:Int}
export data Tree=End|Step{n:Int};
export def read(x:Box|Tree|String):Int {return match x {
    case b:Box=>b.value;case t:Tree=>tree(t);case s:String=>3;
};}
def tree(x:Tree):Int {return match x{case End=>1;case Step{n}=>n;};}
export def choose[N:Int](x:Int|String):Int {return match x{case N:Int=>N+1;case s:String=>N;};}
export def boxed[N:Int](x:Box|String):Int {return match x{case b:Box=>b.value+N;case s:String=>N;};}
''')
    source_client = source("source_client", '''import patterns as p;
print(p.read(p.Box(8)));print(p.read(p.End()));print(p.read(p.Step(9)));print(p.read("s"));
print(p.choose[5](7));print(p.choose[5]("s"));print(p.boxed[2](p.Box(8)));
''')
    library_expected = "8\n1\n9\n3\n8\n5\n10\n"
    assert run("--no-cache", source_client, "--root", root) == library_expected
    run("--no-cache", "--build-library", root / "patterns.mlgb", "patterns", "--root", root)
    public(root / "patterns.mlgb", root / "patterns-public.mlgb")
    library.unlink()
    for suffix in ("", "-public"):
        args = ("--library", root / f"patterns{suffix}.mlgb", source_client)
        assert run(*args, env=env) == library_expected
        assert run(*args, env=env) == library_expected

    peer = source("peer", "module peer;export record Box{value:Int}export def build():Box{return Box(77);}")
    run("--no-cache", "--build-library", root / "peer.mlgb", "peer", "--root", root)
    public(root / "peer.mlgb", root / "peer-public.mlgb")
    peer.unlink()
    for imports in ("import peer as q;import patterns as p;", "import patterns as p;import peer as q;"):
        client = source("reordered", imports + '''
def local(x:p.Box|q.Box):Int{return match x{case b:p.Box=>b.value;case b:q.Box=>b.value+1;};}
print(local(p.Box(8)));print(local(q.build()));print(p.read(p.Step(9)));print(p.boxed[2](p.Box(8)));
''')
        for libraries in (("peer", "patterns"), ("patterns", "peer")):
            args = [arg for name in libraries for arg in ("--library", root / f"{name}-public.mlgb")]
            assert run(*args, "--no-cache", client) == "8\n78\n9\n10\n"

print("match type binding tests passed")
