import std.test as test;
import std.fs as fs;
import std.process as process;
import test_support.compiler as compiler;
import test_support.fixtures as fixtures;

def data_types(u : Unit) : Unit {
    compiler.check_stdout("data constructors, generics and methods", """
data Marker = Mark;
data Option[T] = None | Some { value:T };
data Number = Integer { value:Int } | Floating { value:Double };
implement Number {
    def integer(self:Self):Int {
        match self {
            case Integer { value } => return value;
            case Floating { value } => return cvtInt(value);
        }
    }
}
val a:Option[Int]=None[Int]();
val b=Some(42);
match a { case None => print(0); case Some { value } => print(value); }
match b { case None => print(0); case Some { value } => print(value); }
print(Integer(value=7).integer());
match Mark() { case Mark => print(1); }
""", "0\n42\n7\n1\n");
    compiler.check_error("data constructor is not a type", "data Number=Whole { value:Int }; var n:Whole;", "Unknown type");
    compiler.check_error("data remains nominal", "data A=One; data B=Two; val b:B=One();", "Type mismatch");
    compiler.check_error("legacy payload migration", "type Old=OldValue { value:Int };", "data");
    compiler.check_error("legacy nullary migration", "type Old=OldA|OldB;", "data");
}
def enums(u : Unit) : Unit {
    compiler.check_stdout("sealed case types and matching", """
enum Format=Fast|Precise;
def root(x:Format):Int { match x { case Fast => return 1; case Precise => return 2; } }
def exact(x:Fast):Int { match x { case Fast => return 42; } }
val first:Fast=Fast(); val general:Format=first;
val values:Array[Format]=[Fast(),Precise()];
def identity[T](x:T):T { return x; }
print(root(general)); print(root(values[1])); print(exact(identity[Fast](first)));
val data=7; record Payload { data:Int } print(Payload(data).data);
""", "1\n2\n42\n7\n");
    compiler.check_error("enum payload", "enum E=A { value:Int }|B;", "cannot declare fields");
    compiler.check_error("generic enum", "enum E[T]=A|B;", "generic parameters");
    compiler.check_error("empty enum parameter list", "enum E[]=A|B;", "generic parameters");
    compiler.check_error("enum case cannot use the type hole name", "enum E=_|B;", "cannot be _");
    compiler.check_error("enum case generic application", "enum E=A|B; var x:A[Int];", "generic arguments");
    compiler.check_error("sibling enum cases", "enum E=A|B; val x:A=B();", "Type mismatch");
    compiler.check_error("different enums", "enum E=A; enum F=B; val x:F=A();", "Type mismatch");
    compiler.check_error("no enum downcast", "enum E=A|B; val x:E=A(); val y:A=x;", "Type mismatch");
    compiler.check_error("enum does not convert to Int", "enum E=A; val x:Int=A();", "Type mismatch");
    compiler.check_error("enum exhaustiveness", "enum E=A|B; val x:E=A(); match x { case A => print(1); }", "Non-exhaustive");
    compiler.check_error("exact case rejects sibling pattern", "enum E=A|B; match A() { case B => print(1); }", "enum case");
    compiler.check_error("enum array invariance", "enum E=A|B; val xs:Array[A]=[A()]; val ys:Array[E]=xs;", "Type mismatch");
    compiler.check_error("enum nominal generic invariance", "enum E=A|B; record Box[T] { value:T } val a:Box[A]=Box(A()); val b:Box[E]=a;", "Type mismatch");
    compiler.check_error("enum function signature invariance", "enum E=A|B; def f(x:E):Int { return 1; } val g:A->Int=f;", "Type mismatch");
    compiler.check_error("duplicate enum case type", "record A {} enum E=A|B;", "Duplicate");
    compiler.check_error("case cannot be redefined", "enum E=A|B; type A=Int;", "enum");
}
def unions(u : Unit) : Unit {
    compiler.check_stdout("union aliases, containers and value preservation", """
type Num=Int|Float|Double;
type Reverse=Double|(Int|Float)|Int;
type Either[A,B]=A|B;
record Payload { value:Num }
def identity(value:Num):Reverse { return value; }
val a:Num=1; val b:Reverse=2.5; val c:Num=cvtDouble(3);
val items:Array[Num]=[a,b,c];
items[0]=cvtFloat(4);
print(identity(a)); print(Payload(b).value); print(items[0]); print(items[2]);
val single:Either[Int,Int]=42; print(single+1);
val explicit:Payload=Payload(1);
record Box[T] { value:T } val box:Box[Int|String]=Box[Int|String](1);
val filled=new Array[Int|String](2,"ok");
val chosen:Int|String=1 if true else "unused"; print(chosen);
""", "1\n2.5\n4.0\n3.0\n43\n1\n");
    compiler.check_stdout("named unions and enum inclusion", """
record Left { value:Int } record Right { value:String }
type Choice=Left|Right;
def choose(x:Choice):Choice { return x; }
def consume(x:Choice):Unit { print(1); }
val x:Choice=Left(42); consume(choose(x));
enum E=A|B;
val a:A|String=A(); val b:E|String=a;
val root:E=B(); val both:A|B=root; val round:E=both;
match round { case A => print(0); case B => print(1); }
""", "1\n1\n");
    compiler.check_error("all source union members checked", "type A=Int|String; type B=Int|Float; val a:A=1; val b:B=a;", "Type mismatch");
    compiler.check_error("no implicit union downcast", "val x:Int|Float=1; val y:Int=x;", "Type mismatch");
    compiler.check_error("no union arithmetic", "val x:Int|Float=1; print(x+1);", "numeric");
    compiler.check_error("union array invariance", "val xs:Array[Int]=[1]; val ys:Array[Int|Float]=xs;", "Type mismatch");
    compiler.check_error("union generic invariance", "record Box[T] { value:T } val a:Box[Int]=Box(1); val b:Box[Int|Float]=a;", "Type mismatch");
    compiler.check_error("no automatic union inference", "val x=1 if true else \"s\";", "Conditional branches");
    compiler.check_error("union needs explicit array initialization", "val xs=new Array[Int|String](2);", "default value");
    compiler.check_error("enum needs explicit array initialization", "enum E=A|B; val xs=new Array[E](2);", "default value");
    compiler.check_error("constant is not a union type argument", "record Box[T] { value:T } val x=Box[1|2](1);", "Union members");
    compiler.check_error("bad member kind", "type Bad=Int|2;", "Expected type");
    compiler.check_error("data constructors are not union members", "data Maybe=None|Some { value:Int }; type Bad=None|Int;", "Unknown type");
}
def singletons(u : Unit) : Unit {
    compiler.check_stdout("nullary identity and ordinary function effects", """
record Marker {} data Option[T]=Missing|Present { value:T };
enum E=A|B;
def get():A { return A(); }
print(A()==get()); val a:E=A(); val b:E=B(); print(a==b);
print(Marker()==Marker()); print(Missing[Int]()==Missing[Int]());
var calls=0;
def factory():Marker { calls+=1; return Marker(); }
print(factory()==factory()); print(calls);
""", "true\nfalse\ntrue\ntrue\ntrue\n2\n");
}
def modules(u : Unit) : Unit {
    val directory=test.temp_dir(); fs.create_directories(directory+"/dep");
    fs.write_text(directory+"/dep/types.ms", """
module dep.types;
export enum Format=Fast|Precise;
export data Result=Done { value:Int }|Failed;
export type Num=Int|Float;
export def selected():Fast { return Fast(); }
""");
    fs.write_text(directory+"/main.ms", """
import dep.types as t;
from dep.types import Fast as Selected, Format as Mode, Precise, Done, Failed;
val exact:Selected=t.selected(); val general:Mode=exact;
match general { case Selected => print(42); case Precise => print(0); }
val result=t.Done(7);
match result { case Done { value } => print(value); case Failed => print(0); }
val n:t.Num=2.5f; print(n);
""");
    val result=compiler.invoke([directory+"/main.ms"],fixtures.root(),["MULANG_CLASSPATH",directory,"MULANG_VM_QUIET","1"]);
    test.check(test.int,"enum/data module imports: "+result.stderr,0,result.status);
    test.check(test.string,"module output","42\n7\n2.5\n",result.stdout);
}
test.run("types",[test.group("declarations",[test.test_case("data",data_types),test.test_case("enum",enums),test.test_case("union",unions),test.test_case("singletons",singletons),test.test_case("module imports",modules)])]);
