import std.test as test;
import test_support.compiler as compiler;
import std.fs as fs;
import std.process as process;

val prelude = "from std.tensor import F32,F64,I64,BOOL,DType,zeros,ones,full,from_array,reshape,assert_shape;\n";
def run(label:String, source:String, expected:String):Unit { compiler.check_stdout(label,prelude+source,expected); }
def reject(label:String, source:String, message:String):Unit { compiler.check_error(label,prelude+source,message); }
def runtime_error(label:String, source:String, message:String):Unit {
    val result=compiler.run_source(prelude+source);
    test.check(test.bool,label+" exit",true,result.status!=0);
    test.check_contains(label,message,result.stderr);
}
def construction(u:Unit):Unit {
    run("four canonical scalar types and rank zero", """
val a=full[F32](1.5f); val b=full[F64](2.5); val c=full[I64](42); val d=ones[BOOL]();
val x:Float=a.get();val y:Double=b.get();val z:Int=c.get();val w:Bool=d.get();
print(x);print(y);print(z);print(w);print(a.rank());print(a.size());print(a.shape());
a.set(3.0f); print(a.get());
val empty=zeros[F32,0,3]();print(empty.size());print(empty.to_array());
val array=from_array[I64,2,2]([1,2,3,4]);print(array.to_array());
val kind:DType=I64();print(array.dtype()==kind);print(array);
""", "1.5\n2.5\n42\ntrue\n0\n1\n[]\n3.0\n0\n[]\n[1, 2, 3, 4]\ntrue\nTensor[I64, 2, 2](1, 2, 3, 4)\n");
}
def views(u:Unit):Unit {
    run("view aliases and independent clone", """
val a=from_array[I64,2,3]([1,2,3,4,5,6]);val b=a.transpose();print(b.shape());print(b.to_array());
b.set(2,1,42);print(a.get(1,2));
val c=b.clone();c.set(2,1,7);print(a.get(1,2));print(c.to_array());
val r=reshape[I64,3,2](a);r.set(2,1,9);print(a.get(1,2));
val alias=a;print(alias==a);print(c==b);
val get=a.get(1);print(get(2));val put=a.set(0)(1);put(8);print(a.get(0,1));
""", "[3, 2]\n[1, 4, 2, 5, 3, 6]\n42\n42\n[1, 4, 2, 5, 3, 7]\n9\ntrue\nfalse\n9\n8\n");
}
def dynamic_shapes(u:Unit):Unit {
    run("dynamic construction and explicit shape assertion", """
val a=zeros[F32,_,3]([2,3]);print(a.shape());a.set(1,2,9.0f);
val wide:Tensor[F32,_,_]=a;
val fixed:Tensor[F32,2,3]=assert_shape[F32,2,3](wide);print(fixed.get(1,2));
val other=reshape[F32,_,2](fixed,[3,2]);print(other.shape());
val flat=from_array[I64,_]([1,2,3],[3]);print(flat.to_array());
""", "[2, 3]\n9.0\n[3, 2]\n[1, 2, 3]\n");
}
def generics(u:Unit):Unit {
    run("dtype and shape materialization, inference and function values", """
def make[D,Shape:Int...]():Tensor[D,Shape...] { return zeros[D,Shape...](); }
def copy[D,Shape:Int...](x:Tensor[D,Shape...]):Tensor[D,Shape...] { return x.clone(); }
def identity[D,N:Int](x:Tensor[D,N]):Tensor[D,N] { return x; }
val a=make[F32,2,3]();a.set(1,2,42.0f);print(copy(a).get(1,2));
val b=make[F64]();b.set(7.0);print(copy(b).get());
val c=make[I64,2,3,4]();print(copy(c).shape());
val d=ones[I64,4]();print(identity(d).to_array());
val constructor=zeros[F32,2];print(constructor().shape());
val fill=full[I64,2];print(fill(9).to_array());
type Matrix[D]=Tensor[D,2,3];val m:Matrix[F32]=a;print(m.rank());
""", "42.0\n7.0\n[2, 3, 4]\n[1, 1, 1, 1]\n[2]\n[9, 9]\n2\n");
    run("symbolic forwarding with dynamic dimensions", """
def make[D,N:Int](shape:Array[Int]):Tensor[D,N] { return zeros[D,N](shape); }
def copy[D,Shape:Int...](x:Tensor[D,Shape...]):Tensor[D,Shape...] { return x.clone(); }
val a=make[F32,_]([3]);print(copy(a).shape());
""", "[3]\n");
    run("ordinary record pack methods at all ranks", """
record Block[T,Shape:Int...] { values:Array[T] }
implement Block[U,Shape:Int...] { def size(self:Self):Int { return self.values.length(); } }
print(Block[Int]([1]).size());print(Block[Int,2]([1,2]).size());print(Block[Int,2,3]([1,2,3]).size());print(Block[Int,2,3,4]([1,2,3,4]).size());
""", "1\n2\n3\n4\n");
    run("generic globals keep their declaration binding", """
val secret:String="global";
def make[D]():Tensor[D] { val text:String=secret;print(text);return zeros[D](); }
def caller(secret:Int):Unit { val a=make[F32]();print(a.rank()); }
caller(42);
""", "global\n0\n");
    run("generic type names do not replace value bindings", """
def make[D,N:Int]():Tensor[D,N] { val D=7;val N=8;print(D+N);return zeros[D,N](); }
print(make[F32,2]().shape());
""", "15\n[2]\n");
    reject("template needs a declared result", "def make[D]() { return zeros[D](); } val a=make[F32]();", "explicit return type");
    reject("invalid instantiated generic body", "def bad[D,N:Int](x:Tensor[D,N]):Int { return x; } val x=bad(zeros[F32,2]());", "Return type mismatch");
    reject("generic dtype remains constrained by Tensor", "def make[D]():Tensor[D] { return zeros[D](); } val x=make[Float]();", "dtype");
    reject("generic declaration scope", "def make[D]():Tensor[D] { print(secret); return zeros[D](); } def caller(secret:Int):Unit { val x=make[F32](); } caller(42);", "Unbound variable");
}
def static_errors(u:Unit):Unit {
    reject("scalar is not dtype", "var x:Tensor[Float,2];", "dtype");
    reject("enum root is not dtype", "var x:Tensor[DType,2];", "dtype");
    reject("foreign enum is not dtype", "enum Other=Format;var x:Tensor[Format,2];", "dtype");
    reject("dtype case value is not type", "val x=zeros[F32(),2]();", "type arguments");
    reject("negative dimension", "var x:Tensor[F32,-1];", "nonnegative");
    reject("noninteger dimension", "var x:Tensor[F32,Float];", "dimensions");
    reject("dimension overflow", "var x:Tensor[F32,9223372036854775808];", "out of range");
    reject("dtype invariance", "val a:Tensor[F32,2]=zeros[F64,2]();", "Type mismatch");
    reject("shape mismatch", "val a:Tensor[F32,3]=zeros[F32,2]();", "Type mismatch");
    reject("rank mismatch", "val a:Tensor[F32,2,1]=zeros[F32,2]();", "Type mismatch");
    reject("no unchecked dynamic narrowing", "val a=zeros[F32,_]([2]);val b:Tensor[F32,2]=a;", "Type mismatch");
    reject("container invariance", "val a:Array[Tensor[F32,2]]=[zeros[F32,2]()];val b:Array[Tensor[F32,_]]=a;", "Type mismatch");
    reject("no implicit scalar conversion", "zeros[F32,2]().set(0,1.0);", "Type mismatch");
    reject("index type", "zeros[F32,2]().get(1.0);", "Type mismatch");
    reject("too many indices", "zeros[F32,2]().get(0,0);", "Too many arguments");
    reject("no subscripting", "print(zeros[F32,2]()[0]);", "array value");
    reject("no fields", "print(zeros[F32,2]().storage);", "Unknown Tensor method");
    reject("unsupported arithmetic", "val a=zeros[F32,2]();print(a-a);", "numeric");
    reject("Tensor is reserved", "record Tensor {}", "reserved builtin");
    reject("no user implementation", "implement Tensor { def get(self:Self):Int { return 1; } }", "Unbound type");
    reject("no pattern matching", "match zeros[F32,2]() { case F32 => print(1); }", "match expects");
    reject("array initialization", "val a=new Array[Tensor[F32,2]](2);", "default value");
    reject("from_array scalar type", "val a=from_array[F32,2]([1.0,2.0]);", "Type mismatch");
    reject("reshape cannot change dtype", "val a=reshape[F64,2](zeros[F32,2]());", "Type mismatch");
    val directory=test.temp_dir();
    fs.write_text(directory+"/hidden.ms","module hidden; export record Tensor {}");
    fs.write_text(directory+"/main.ms","import hidden as hidden;");
    val imported=compiler.invoke(["--check",directory+"/main.ms"],directory,new Array[String](0));
    test.check(test.int,"Tensor stays reserved in imported modules",1,imported.status);
    test.check_contains("imported Tensor declaration","reserved builtin",imported.stderr);
}
def runtime_errors(u:Unit):Unit {
    runtime_error("bounds", "print(zeros[F32,2]().get(2));", "out of bounds");
    runtime_error("negative index", "print(zeros[F32,2]().get(-1));", "out of bounds");
    runtime_error("dynamic rank", "val x=zeros[F32,_,3]([2]);", "rank mismatch");
    runtime_error("dynamic fixed dimension", "val x=zeros[F32,_,3]([2,4]);", "static dimensions");
    runtime_error("negative runtime shape", "val x=zeros[F32,_]([-1]);", "nonnegative");
    runtime_error("product overflow", "val x=zeros[F32,_,_]([4611686018427387903,3]);", "overflow");
    runtime_error("byte size overflow", "val x=zeros[F64,_]([4611686018427387903]);", "byte size overflow");
    runtime_error("from_array length", "val x=from_array[I64,2]([1]);", "element count");
    runtime_error("reshape length", "val x=reshape[I64,4](zeros[I64,3]());", "element count");
    runtime_error("noncontiguous reshape", "val x=reshape[I64,6](zeros[I64,2,3]().transpose());", "contiguous");
    runtime_error("shape assertion", "val a:Tensor[F32,_]=zeros[F32,2]();val b=assert_shape[F32,3](a);", "assert_shape");
}
def cache_fallback(u:Unit):Unit {
    val directory=test.temp_dir();val source=directory+"/main.ms";
    fs.write_text(source,prelude+"print(ones[I64,2]().to_array());");
    val result=compiler.run_file(source,["MULANG_STDLIB_CACHE","1","MULANG_NO_CACHE","","MULANG_CACHE_DIR",directory+"/cache","MULANG_DEBUG_TIMING","1"]);
    test.check(test.int,"Tensor cache source fallback: "+result.stderr,0,result.status);
    test.check(test.string,"Tensor cache source output","[1, 1]\n",result.stdout);
    test.check_contains("Tensor template cache decision","Tensor templates use source compilation",result.stderr);
}
def task_copy(u:Unit):Unit {
    compiler.check_stdout("Tensor task isolation", """
from std.tensor import I64,from_array;
import std.task as task;
def worker(ctx:task.Context[Int, Unit], value:Tensor[I64,3,2]):Unit { print(value.to_array());value.set(2,1,99);print(value.get(2,1)); }
val a=from_array[I64,2,3]([1,2,3,4,5,6]);val t=task.spawn(worker,a.transpose());
print(task.join(t));print(a.get(1,2));
""", "[1, 4, 2, 5, 3, 6]\n99\n0\n6\n");
}
def numerical_kernels(u:Unit):Unit {
    run("CPU matrix kernels and partially applied SGD", """
val a=from_array[F64,2,3]([1.0,2.0,3.0,4.0,5.0,6.0]);
val product=a.matmul(a.transpose());print(product.to_array());
print(product.add_bias(from_array[F64,2]([1.0,2.0])).sum_rows().to_array());
val zero=zeros[F32,2,2]();val activation=zero.sigmoid();print(activation.to_array());
print(activation.sigmoid_backward(ones[F32,2,2]()).to_array());
print(zero.softmax().to_array());print(zero.correct_count([0,1]));
print(zero.softmax_gradient([0,1]).to_array());
val weights=ones[F64,2]();val gradient=full[F64,2](2.0);val velocity=zeros[F64,2]();
val update=weights.sgd_step(gradient)(velocity);update(0.1)(0.9);print(weights.to_array());
print(velocity.to_array());print(zeros[F64,2,0]().matmul(zeros[F64,0,3]()).to_array());
""", "[14.0, 32.0, 32.0, 77.0]\n[48.0, 113.0]\n[0.5, 0.5, 0.5, 0.5]\n[0.25, 0.25, 0.25, 0.25]\n[0.5, 0.5, 0.5, 0.5]\n1\n[-0.25, 0.25, 0.25, -0.25]\n[0.8, 0.8]\n[2.0, 2.0]\n[0.0, 0.0, 0.0, 0.0, 0.0, 0.0]\n");
    run("nested generic kernels survive repeated inference", """
from std.tensor import matmul,sigmoid;
def accept(x:Tensor[F64,_,_]):Tensor[F64,_,_] { return x; }
val a=ones[F64,2,3]();val b=zeros[F64,3,4]();
val first=accept(sigmoid(matmul(a,b)));print(first.shape());print(first.get(1,3));
def again(a:Tensor[F64,2,3],b:Tensor[F64,3,4]):Tensor[F64,_,_] { return accept(sigmoid(matmul(a,b))); }
print(again(a,b).get(0,0));
""", "[2, 4]\n0.5\n0.5\n");
}
def row_kernels(u:Unit):Unit {
    run("row view, gather copy, strided writes and seeded initialization", """
val a=from_array[I64,2,3]([1,2,3,4,5,6]);val rows=a.slice_rows(1)(1);
rows.set_row(0,[7,8,9]);print(a.to_array());
val copy=a.gather_rows([1,0,1]);copy.set(0,0,42);print(a.get(1,0));print(copy.shape());
val transpose=a.transpose();transpose.set_row(1,[20,30]);print(a.to_array());
print(transpose.gather_rows([2,0]).to_array());print(a.slice_rows(2,0).shape());
val bools=zeros[BOOL,1,2]();bools.set_row(0,[true,false]);print(bools.to_array());
val x=zeros[F64,3]();val y=zeros[F64,3]();x.fill_uniform(42)(-0.1)(0.1);y.fill_uniform(42,-0.1,0.1);
print(x.get(0)==y.get(0));print(x.get(1)>=-0.1 and x.get(1)<=0.1);
""", "[1, 2, 3, 7, 8, 9]\n7\n[3, 3]\n[1, 20, 3, 7, 30, 9]\n[3, 9, 1, 7]\n[0, 3]\n[true, false]\ntrue\ntrue\n");
}
def precise_shapes(u:Unit):Unit {
    run("matmul preserves both outer dimensions", """
from std.tensor import matmul;
val a=ones[F64,2,3]();val b=ones[F64,3,4]();
val direct:Tensor[F64,2,4]=a.matmul(b);print(direct.shape());
val free:Tensor[F64,2,4]=matmul(a,b);print(free.get(1,3));
val bound=a.matmul;val saved:Tensor[F64,2,4]=bound(b);print(saved.shape());
val partial=matmul(a);val again:Tensor[F64,2,4]=partial(b);print(again.shape());
val transposed:Tensor[F64,4,2]=b.transpose().matmul(a.transpose());print(transposed.shape());
val dynamic:Tensor[F64,_,4]=b;
val checked:Tensor[F64,2,4]=a.matmul(dynamic);print(checked.shape());
val empty:Tensor[F64,2,3]=zeros[F64,2,0]().matmul(zeros[F64,0,3]());print(empty.to_array());
""", "[2, 4]\n3.0\n[2, 4]\n[2, 4]\n[4, 2]\n[2, 4]\n[0.0, 0.0, 0.0, 0.0, 0.0, 0.0]\n");
    reject("dynamic columns stay dynamic", "val b:Tensor[F64,3,_]=zeros[F64,3,4]();val c:Tensor[F64,2,4]=zeros[F64,2,3]().matmul(b);", "Type mismatch");
    reject("static inner dimensions", "zeros[F64,2,3]().matmul(zeros[F64,4,2]());", "inner dimension");
    reject("static inner dimensions through free matmul", "from std.tensor import matmul;matmul(zeros[F64,2,3](),zeros[F64,4,2]());", "inner dimension");
}
def delayed_pipelines(u:Unit):Unit {
    run("shape preserving dot and generic activation pipeline", """
from std.tensor import sigmoid;
def dot[D,M:Int,N:Int,K:Int](a:Tensor[D,M,K],b:Tensor[D,K,N]):Tensor[D,M,N] { return a.matmul(b); }
val wih=ones[F32,256,784]();val who=zeros[F32,10,256]();val input=ones[F32,784,1]();
val output:Tensor[F32,10,1]=input |> dot(wih) |> sigmoid |> dot(who) |> sigmoid;
print(output.shape());print(output.get(9,0));
val first=dot(wih);val alias=first;
val hidden:Tensor[F32,256,1]=alias(input);print(hidden.shape());
val second=dot(who);val result:Tensor[F32,10,1]=hidden |> second;print(result.shape());
val activation:Tensor[F32,256,1]->Tensor[F32,256,1]=sigmoid;print(activation(hidden).shape());
def accept(f:Tensor[F32,784,1]->Tensor[F32,256,1],x:Tensor[F32,784,1]):Tensor[F32,256,1] { return f(x); }
print(accept(dot(wih),input).shape());
def apply[A,B](f:A->B,x:A):B { return f(x); }
print(apply(dot(who),hidden).shape());
print((dot(who))(hidden).shape());
print((zeros[F32]() |> sigmoid).shape());
""", "[10, 1]\n0.5\n[256, 1]\n[10, 1]\n[256, 1]\n[256, 1]\n[10, 1]\n[10, 1]\n[]\n");
    run("a method body can resolve a captured partial", """
from std.tensor import matmul;
val w=ones[F32,2,3]();val partial=matmul(w);
record Runner {}
implement Runner { def run(self:Self,x:Tensor[F32,3,1]):Tensor[F32,2,1] { return partial(x); } }
print(Runner().run(ones[F32,3,1]()).shape());
""", "[2, 1]\n");
    run("pipeline evaluation order and one-time capture", """
from std.tensor import matmul;
def input():Tensor[F64,3,1] { print("input");return ones[F64,3,1](); }
def weights():Tensor[F64,2,3] { print("weights");return ones[F64,2,3](); }
print((input() |> matmul(weights())).shape());
val partial=matmul(weights());print(partial(input()).shape());print(partial(input()).shape());
""", "input\nweights\n[2, 1]\nweights\ninput\n[2, 1]\ninput\n[2, 1]\n");
    reject("unresolved Tensor partial", "from std.tensor import matmul;val f=matmul(ones[F64,2,3]());", "Cannot infer generic argument");
    reject("saved Tensor partial is monomorphic", "from std.tensor import matmul;val f=matmul(ones[F64,2,3]());f(ones[F64,3,1]());f(ones[F64,3,2]());", "Type mismatch");
    reject("deferred specialization checks its body", "def bad[D,M:Int,N:Int,K:Int](a:Tensor[D,M,K],b:Tensor[D,K,N]):Int { return a.matmul(b); }val f=bad(ones[F64,2,3]());f(ones[F64,3,1]());", "Return type mismatch");
}
def numerical_errors(u:Unit):Unit {
    reject("integer numeric kernel", "zeros[I64,2,2]().matmul(zeros[I64,2,2]());", "F32 or F64");
    reject("matrix rank", "zeros[F64,2]().softmax();", "rank 2");
    reject("row rank", "zeros[F64,2]().slice_rows(0,1);", "rank 2");
    reject("numeric dtype", "zeros[F64,2,2]().matmul(zeros[F32,2,2]());", "Type mismatch");
    reject("row scalar", "zeros[F32,2,2]().set_row(0,[1.0,2.0]);", "Type mismatch");
    reject("matmul output shape", "val a:Tensor[F64,2,5]=zeros[F64,2,3]().matmul(zeros[F64,3,4]());", "Type mismatch");
    runtime_error("dynamic matmul K", "val b:Tensor[F64,_,2]=zeros[F64,4,2]();zeros[F64,2,3]().matmul(b);", "inner dimension");
    runtime_error("bias width", "zeros[F64,2,3]().add_bias(zeros[F64,2]());", "bias dimension");
    runtime_error("backward shape", "zeros[F64,2,3]().sigmoid_backward(zeros[F64,3,2]());", "shape mismatch");
    runtime_error("label count", "zeros[F64,2,3]().cross_entropy([0]);", "label count");
    runtime_error("label bounds", "zeros[F64,1,3]().softmax_gradient([3]);", "label out of range");
    runtime_error("empty mean loss", "zeros[F64,0,3]().cross_entropy(new Array[Int](0));", "nonempty");
    runtime_error("row bounds", "zeros[F64,2,3]().slice_rows(1,2);", "out of range");
    runtime_error("gather bounds", "zeros[F64,2,3]().gather_rows([-1]);", "out of range");
    runtime_error("row width", "zeros[F64,2,3]().set_row(0,[1.0]);", "width mismatch");
    runtime_error("SGD alias", "val a=zeros[F64,2]();a.sgd_step(a,zeros[F64,2](),0.1,0.9);", "independent storage");
    runtime_error("SGD momentum", "zeros[F64,2]().sgd_step(ones[F64,2](),zeros[F64,2](),0.1,1.0);", "momentum");
    runtime_error("uniform seed", "zeros[F64,2]().fill_uniform(0,0.0,1.0);", "parameters invalid");
}
def reductions(u:Unit):Unit {
    run("argmax is a global reduction and composes as a function", """
from std.tensor import argmax;
import std.math as math;
val a=from_array[F64,2,3]([-4.0,3.0,9.0,2.0,9.0,-1.0]);
val index:Int=argmax(a);print(index);print(a |> argmax);print(argmax(a.transpose()));
print(argmax(a.slice_rows(1,1)));print(argmax(full[I64](9)));print(argmax(zeros[I64,2]()));
print(argmax(from_array[I64,2]([9007199254740992,9007199254740993])));
val choose:Tensor[F32,3]->Int=argmax;print(choose(from_array[F32,3]([-1.0f,2.0f,2.0f])));
val choose_matrix:Tensor[F64,2,3]->Int=argmax;print(choose_matrix(a));
val nan=math.sqrt(-1.0);print(argmax(from_array[F64,4]([1000.0,nan,5.0,nan])));
val dynamic:Tensor[F64,_,_]=a;print(argmax(dynamic));
""", "2\n2\n3\n1\n0\n0\n1\n1\n2\n1\n2\n");
    reject("argmax BOOL", "from std.tensor import argmax;argmax(ones[BOOL,2]());", "violates bound");
    reject("argmax does not accept an axis yet", "from std.tensor import argmax;argmax(zeros[F64,2,3](),1);", "Too many arguments");
    runtime_error("argmax empty", "from std.tensor import argmax;argmax(zeros[F64,2,0]());", "nonempty");
}
def declared_bounds(u:Unit):Unit {
    run("generic constraints come from each declaration", """
from std.tensor import argmax as choose;
def floating[D:F32|F64,Shape:Int...](value:Tensor[D,Shape...]):Int { return value.size(); }
print(floating(zeros[F32,2]()));print(floating(zeros[F64,3]()));
def identity[T:Int|Double](value:T):T { return value; }
print(identity(3));print(identity(2.5));
print(choose(ones[I64,2]()));
""", "2\n3\n3\n2.5\n0\n");
    reject("a different function's dtype bound", "def choose[D:F32|F64,Shape:Int...](value:Tensor[D,Shape...]):Int { return value.size(); } choose(ones[I64,2]());", "violates bound");
    reject("generic bound on ordinary scalar types", "def identity[T:Int|Double](value:T):T { return value; } identity(true);", "violates bound");
    reject("explicit type arguments obey bounds", "from std.tensor import argmax;argmax[BOOL,2](ones[BOOL,2]());", "violates bound");
    reject("function values obey bounds", "from std.tensor import argmax;val choose:Tensor[BOOL,2]->Int=argmax;", "violates bound");
    reject("import aliases obey bounds", "from std.tensor import argmax as choose;choose(ones[BOOL,2]());", "violates bound");
    reject("scalar is not a Tensor", "from std.tensor import argmax;argmax(1.0);", "Cannot infer generic argument");
    val directory=test.temp_dir()+"/generic-extern";fs.create_directories(directory+"/std");
    fs.write_text(directory+"/std/math.ms","module std.math;export extern def sin[T:Double](value:T):Double;");
    fs.write_text(directory+"/main.ms","from std.math import sin as wave;print(wave(0.0));");
    val external=compiler.run_file(directory+"/main.ms",["MULANG_CLASSPATH",directory,"MULANG_STDLIB_CACHE","0"]);
    test.check(test.int,"generic extern scalar binding: "+external.stderr,0,external.status);
    test.check(test.string,"generic extern scalar result","0.0\n",external.stdout);
    fs.write_text(directory+"/limits.ms","module limits;from std.tensor import F32,F64;type Supported=F32|F64;export def count[D:Supported,Shape:Int...](value:Tensor[D,Shape...]):Int { return value.size(); }");
    fs.write_text(directory+"/main.ms","from limits import count as size;from std.tensor import F64,zeros;print(size(zeros[F64,2]()));");
    val aliased=compiler.run_file(directory+"/main.ms",["MULANG_CLASSPATH",directory,"MULANG_STDLIB_CACHE","0"]);
    test.check(test.int,"private bound alias resolves in declaration module: "+aliased.stderr,0,aliased.status);
    test.check(test.string,"private bound alias result","2\n",aliased.stdout);
    fs.write_text(directory+"/main.ms","from limits import count as size;from std.tensor import I64,zeros;size(zeros[I64,2]());");
    val rejected=compiler.invoke(["--check",directory+"/main.ms"],directory,["MULANG_CLASSPATH",directory,"MULANG_STDLIB_CACHE","0"]);
    test.check(test.int,"private bound alias rejects incompatible type",1,rejected.status);
    test.check_contains("private bound alias diagnostic","violates bound",rejected.stderr);
}
def external_tensor_gc(u:Unit):Unit {
    val directory=test.temp_dir()+"/external-tensor";fs.create_directories(directory);
    fs.write_text(directory+"/main.ms","""
from std.tensor import F32,F64,I64,from_array,zeros,argmax;
val view=from_array[F64,2,3]([1.0,2.0,9.0,4.0,5.0,6.0]).transpose();
val exact=from_array[I64,2]([9007199254740992,9007199254740993]);
var total=0;
for (i in 0:100) { val pressure=zeros[F32,128]();total+=argmax(view)+argmax(exact); }
print(total);
""");
    val artifact=directory+"/main.mlgb";
    val compiled=compiler.invoke(["--write-bytecode",artifact,directory+"/main.ms"],directory,new Array[String](0));
    test.check(test.int,"compile Tensor extern pressure: "+compiled.stderr,0,compiled.status);
    for (workers in 1:5) {
        if (workers!=3) {
            val result=process.capture([process.executable(),artifact],directory,["MULANG_VM_QUIET","1","MULANG_GC_STRESS","1","MULANG_GC_WORKERS","%d"%(workers,),"MULANG_GC_EDEN_BYTES","65536","MULANG_GC_SURVIVOR_BYTES","65536","MULANG_TEST_CASE","","MULANG_TEST_REPORT",""]);
            test.check(test.int,"Tensor extern survives moving GC: "+result.stderr,0,result.status);
            test.check(test.string,"Tensor extern GC result","500\n",result.stdout);
        }
    }
}
def functional_linear(u:Unit):Unit {
    run("library linear preserves dimensions and partial application", """
from std.tensor import linear,sigmoid;
val w=from_array[F64,2,3]([1.0,2.0,3.0,4.0,5.0,6.0]);
val b=from_array[F64,3]([10.0,20.0,30.0]);
val x=from_array[F64,2,2]([2.0,3.0,1.0,1.0]);
val output:Tensor[F64,2,3]=x |> linear(w,b);print(output.to_array());
val layer:Tensor[F64,_,2]->Tensor[F64,_,3]=linear(w,b);print(layer(x).shape());
print(layer(ones[F64,1,2]()).to_array());
val activated:Tensor[F64,2,3]=x |> linear(w,b) |> sigmoid;print(activated.shape());
""", "[24.0, 39.0, 54.0, 15.0, 27.0, 39.0]\n[2, 3]\n[15.0, 27.0, 39.0]\n[2, 3]\n");
    reject("linear input dimension", "from std.tensor import linear;linear(zeros[F64,2,3](),zeros[F64,3](),zeros[F64,1,4]());", "Type mismatch");
    reject("linear bias dimension", "from std.tensor import linear;linear(zeros[F64,2,3](),zeros[F64,4](),zeros[F64,1,2]());", "Type mismatch");
}
def inference_operators(u:Unit):Unit {
    reject("convolution floating dtype bound", "from std.tensor import conv2d;conv2d(ones[I64,1,1,2,2](),zeros[I64,1](),0,ones[I64,1,1,3,3]());", "violates bound");
    reject("convolution declared channels", "from std.tensor import conv2d;conv2d(ones[F64,2,3,2,2](),zeros[F64,2](),0,ones[F64,1,4,3,3]());", "Type mismatch");
    reject("normalization declared channels", "from std.tensor import batch_norm_eval;val a=ones[F64,3]();batch_norm_eval(a,a,a,a,0.00001,ones[F64,1,4]());", "Type mismatch");
    reject("activation function value bound", "from std.tensor import relu;val f:Tensor[I64,2]->Tensor[I64,2]=relu;", "violates bound");
    reject("log softmax declared rank", "from std.tensor import log_softmax;log_softmax(ones[F64,3]());", "Tensor rank mismatch");
    runtime_error("inference rejects differentiation", "import std.autodiff as ad;from std.tensor import relu;val x=ones[F64,2]();def objective(t:ad.Tape):Tensor[F64] { ad.watch(t,x);return relu(x).sum(); } ad.record(objective);", "autodiff");
    val directory=test.temp_dir()+"/inference-gc";fs.create_directories(directory);
    fs.write_text(directory+"/main.ms", """
from std.tensor import F64,ones,zeros,conv2d,relu;
import std.tensor as tensor;
val weight=ones[F64,1,1,2,2]();val bias=zeros[F64,1]();var total=0.0;
for(i in 0:10) { val output=ones[F64,1,1,3,3]() |> conv2d(weight,bias,0) |> relu;total+=output.get(0,0,0,0);total+=tensor.matmul_on(tensor.cpu(),ones[F64,2,3](),ones[F64,3,2]()).get(0,0); }
print(total);
""");
    val artifact=directory+"/main.mlgb";
    val compiled=compiler.invoke(["--write-bytecode",artifact,directory+"/main.ms"],directory,new Array[String](0));
    test.check(test.int,"compile inference externs: "+compiled.stderr,0,compiled.status);
    for(workers in 1:5) {
        if(workers!=3) {
            val result=process.capture([process.executable(),artifact],directory,["MULANG_VM_QUIET","1","MULANG_GC_STRESS","1","MULANG_GC_WORKERS","%d"%(workers,),"MULANG_GC_EDEN_BYTES","65536","MULANG_GC_SURVIVOR_BYTES","65536","MULANG_TEST_CASE","","MULANG_TEST_REPORT",""]);
            test.check(test.int,"inference output survives moving GC: "+result.stderr,0,result.status);
            test.check(test.string,"inference GC result","70.0\n",result.stdout);
        }
    }
}
def runtime_empty(u:Unit):Unit {
    run("explicit shape allocation preserves static and dynamic dimensions", """
from std.tensor import empty;
def allocate[D,Shape:Int...](shape:Array[Int]):Tensor[D,Shape...] { return empty[D,Shape...](shape); }
val a:Tensor[F64,2,3]=allocate[F64,2,3]([2,3]);print(a.shape());
val b:Tensor[F32,_,3]=allocate[F32,_,3]([4,3]);print(b.shape());
print(empty[BOOL,0,3]([0,3]).shape());print(empty[I64](new Array[Int](0)).shape());
""", "[2, 3]\n[4, 3]\n[0, 3]\n[]\n");
    runtime_error("empty static dimension validation", "from std.tensor import empty;empty[F64,2,3]([2,4]);", "static dimensions");
    runtime_error("empty rank validation", "from std.tensor import empty;empty[F64,2,3]([6]);", "rank mismatch");
}
def device_selection(u:Unit):Unit {
    run("explicit CPU pipeline preserves mixed shapes", """
import std.tensor as t;
val cpu=t.device("cpu");t.check_device(cpu);
val a:Tensor[F64,_,3]=ones[F64,2,3]();val w=ones[F64,3,4]();
val b=ones[F64,4]();val c:Tensor[F64,_,4]=a |> t.linear_on(cpu,w,b);
print(c.shape());print(c.to_array());
val fixed:Tensor[F64,2,4]=t.matmul_on(cpu,ones[F64,2,3](),w);print(fixed.to_array());
val empty:Tensor[F64,0,4]=t.matmul_on(cpu,zeros[F64,0,3](),w);print(empty.shape());
print(t.device("musa:2").index);print(t.device("auto").kind);
""", "[2, 4]\n[4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0, 4.0]\n[3.0, 3.0, 3.0, 3.0, 3.0, 3.0, 3.0, 3.0]\n[0, 4]\n2\n0\n");
    reject("explicit device dtype declaration", "import std.tensor as t;t.matmul_on(t.cpu(),ones[I64,2,3](),ones[I64,3,4]());", "violates bound");
    reject("device matmul inner dimensions", "import std.tensor as t;t.matmul_on(t.cpu(),ones[F64,2,3](),ones[F64,4,2]());", "Type mismatch");
    reject("device type declaration", "import std.tensor as t;t.matmul_on(1,ones[F64,2,3](),ones[F64,3,4]());", "Type mismatch");
    runtime_error("invalid device index", "import std.tensor as t;t.check_device(t.gpu(2147483647));", "unavailable");
    runtime_error("invalid device name", "import std.tensor as t;t.device(\"musa:-1\");", "invalid index");
}
def addition(u:Unit):Unit {
    run("Tensor addition broadcasts and preserves static shapes", """
val a=from_array[F64,2,3]([1.0,2.0,3.0,4.0,5.0,6.0]);
val bias=from_array[F64,3]([10.0,20.0,30.0]);
val sum:Tensor[F64,2,3]=a+bias;print(sum.to_array());
print((bias+a).to_array());sum.set(0,0,99.0);print(a.get(0,0));
val column=from_array[F64,2,1]([100.0,200.0]);print((a+column).to_array());
print((a.transpose()+from_array[F64,2]([10.0,20.0])).to_array());
val rank3:Tensor[F64,4,2,3]=ones[F64,4,1,3]()+ones[F64,2,1]();print(rank3.shape());print(rank3.get(3,1,2));
val scalar:Tensor[F32]=full[F32](2.0f)+full[F32](3.0f);print(scalar.get());
print((ones[F32,2]()+scalar).to_array());
print((zeros[F64,0,3]()+ones[F64,1,3]()).shape());
val exact=from_array[I64,2]([9007199254740993,9007199254740995])+ones[I64,2]();print(exact.to_array());
var assigned=ones[F64,2,3]();val saved=assigned;assigned+=bias;print(assigned.get(1,2));print(saved.get(1,2));
def plus[D,Shape:Int...](a:Tensor[D,Shape...],b:Tensor[D,Shape...]):Tensor[D,Shape...] { return a+b; }
print(plus(ones[F32,2](),ones[F32,2]()).to_array());
val dynamic:Tensor[F64,_,3]=a;val result:Tensor[F64,_,3]=dynamic+bias;print(result.shape());
val unknown:Tensor[F64,_]=bias;val known:Tensor[F64,2,3]=a+unknown;print(known.shape());
""", "[11.0, 22.0, 33.0, 14.0, 25.0, 36.0]\n[11.0, 22.0, 33.0, 14.0, 25.0, 36.0]\n1.0\n[101.0, 102.0, 103.0, 204.0, 205.0, 206.0]\n[11.0, 24.0, 12.0, 25.0, 13.0, 26.0]\n[4, 2, 3]\n2.0\n5.0\n[6.0, 6.0]\n[0, 3]\n[9007199254740994, 9007199254740996]\n31.0\n1.0\n[2.0, 2.0]\n[2, 3]\n[2, 3]\n");
    reject("addition dtype", "ones[F32,2]()+ones[F64,2]();", "dtype mismatch");
    reject("addition shape", "ones[F64,2,3]()+ones[F64,2]();", "broadcast dimension");
    reject("addition bool", "ones[BOOL,2]()+ones[BOOL,2]();", "F32, F64 or I64");
    reject("addition scalar coercion", "ones[F64,2]()+1.0;", "two Tensor operands");
    reject("addition retains dynamic shape", "val a:Tensor[F64,_]=ones[F64,2]();val b:Tensor[F64,2]=a+ones[F64,1]();", "Type mismatch");
    runtime_error("dynamic broadcast check", "val a:Tensor[F64,_]=ones[F64,4]();ones[F64,2,3]()+a;", "broadcast dimension");
}
def initialization(u:Unit):Unit {
    run("seeded factories and functional initializers", """
from std.tensor import rand,randn,xavier_uniform,uniform,normal;
import std.math as math;
val a=rand[F64,2,3](42);val b=rand[F64,2,3](42);
var same=true;for (i in 0:2) { for (j in 0:3) { if (a.get(i,j)!=b.get(i,j)) { same=false; } } }
print(same);print(a.get(0,0)>0.0 and a.get(0,0)<1.0);
val make=randn[F32,2];val n=make(42);val again=make(42);print(n.get(0)==again.get(0) and n.get(1)==again.get(1));print(n.shape());
print(randn[F64](42).rank());print(rand[F32,0](42).size());
print(randn[F64,_,2](42,[3,2]).shape());
val x=xavier_uniform[F64,2,3](42);val expected=zeros[F64,2,3]();
val bound=math.sqrt(6.0/5.0);expected.fill_uniform(42,-bound,bound);
var equal=true;for (i in 0:2) { for (j in 0:3) { if (x.get(i,j)!=expected.get(i,j)) { equal=false; } } }
print(equal);print(xavier_uniform[F32,_,3](42,[2,3]).shape());
val filled:Tensor[F64,2,3]=zeros[F64,2,3]() |> uniform(42,2.0,2.0);print(filled.to_array());
val normal_values:Tensor[F32,2,3]=zeros[F32,2,3]() |> normal(42,3.0,0.0);print(normal_values.to_array());
val strided=filled.transpose();strided.fill_normal(42,5.0,0.0);print(filled.get(1,2));
""", "true\ntrue\ntrue\n[2]\n0\n0\n[3, 2]\ntrue\n[2, 3]\n[2.0, 2.0, 2.0, 2.0, 2.0, 2.0]\n[3.0, 3.0, 3.0, 3.0, 3.0, 3.0]\n5.0\n");
    reject("random integer dtype", "from std.tensor import rand;rand[I64,2](42);", "F32 or F64");
    reject("normal bool dtype", "from std.tensor import randn;randn[BOOL](42);", "F32 or F64");
    reject("random seed type", "from std.tensor import rand;rand[F64,2](1.0);", "Type mismatch");
    runtime_error("random invalid seed", "from std.tensor import randn;randn[F64,2](0);", "parameters invalid");
    runtime_error("normal negative deviation", "zeros[F64,2]().fill_normal(42,0.0,-1.0);", "parameters invalid");
    runtime_error("Xavier empty fan", "from std.tensor import xavier_uniform;xavier_uniform[F64,0,2](42);", "positive fan");
}
def stream_initialization(u:Unit):Unit {
    run("initialization consumes a shared stream without changing seeded results", """
import std.random as random;
import std.tensor.init as init;
from std.tensor import xavier_uniform;
val stream=random.generator(42);
val first:Tensor[F64,2,3]=zeros[F64,2,3]() |> init.xavier_uniform(stream);
val legacy=xavier_uniform[F64,2,3](42);print(first.get(1,2)==legacy.get(1,2));
val expected=random.generator(42);random.advance(expected,6);print(stream.state==expected.state);
val next:Tensor[F64,_,2]=zeros[F64,_,2]([3,2]) |> init.xavier_uniform(stream);
print(next.get(2,1)==xavier_uniform[F64,3,2](expected.state).get(2,1));
random.advance(expected,6);print(stream.state==expected.state);
val odd:Tensor[F32,3]=zeros[F32,3]() |> init.normal(stream,1.0,0.1);
val normal=zeros[F32,3]();normal.fill_normal(expected.state,1.0,0.1);
print(odd.get(2)==normal.get(2));random.advance(expected,4);print(stream.state==expected.state);
val empty:Tensor[F32,0]=zeros[F32,0]() |> init.uniform(stream,0.0,1.0);print(stream.state==expected.state);
val uniform=zeros[F64,2,3]() |> init.uniform(stream,2.0,2.0);print(uniform.get(1,2));
""", "true\ntrue\ntrue\ntrue\ntrue\ntrue\ntrue\n2.0\n");
    runtime_error("stream Xavier needs positive fans", "import std.random as random;import std.tensor.init as init;val value=zeros[F64,0,2]() |> init.xavier_uniform(random.generator(42));", "positive fan");
}
test.run("tensor",[test.group("host",[test.test_case("construction",construction),test.test_case("views",views),test.test_case("dynamic shape",dynamic_shapes),test.test_case("generics",generics),test.test_case("static errors",static_errors),test.test_case("runtime errors",runtime_errors),test.test_case("task copy",task_copy),test.test_case("cache fallback",cache_fallback),test.test_case("CPU kernels",numerical_kernels),test.test_case("row kernels",row_kernels),test.test_case("precise shapes",precise_shapes),test.test_case("delayed pipelines",delayed_pipelines),test.test_case("kernel errors",numerical_errors),test.test_case("argmax",reductions),test.test_case("declared generic bounds",declared_bounds),test.test_case("external Tensor GC",external_tensor_gc),test.test_case("functional linear",functional_linear),test.test_case("inference operators",inference_operators),test.test_case("explicit shape allocation",runtime_empty),test.test_case("device selection",device_selection),test.test_case("addition",addition),test.test_case("initialization",initialization),test.test_case("stream initialization",stream_initialization)])]);
