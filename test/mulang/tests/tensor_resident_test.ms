import std.test as test;
import std.tensor as tensor;
import std.tensor.resident as r;
import test_support.compiler as compiler;
from std.tensor import F32;

def composition(u:Unit):Unit {
    val model=r.persistent(tensor.cpu());val frame=r.open(model.device);
    val x=r.upload(frame,tensor.ones[F32,2,4]());val gamma=r.upload(model,tensor.ones[F32,4]());
    val normalized=x |> r.rms_norm(gamma,1.0);
    val output=normalized |> r.silu |> r.multiply(x) |> r.add(x);
    val shaped=output |> r.reshape(r.shape[4,2]([4,2]));
    test.check(test.array(test.int),"declared reshape shape",[4,2],r.to_host(shaped).shape());
    test.check(test.float(0.00001f),"composed value",1.473593f,r.to_host(shaped).get(0,0));
    test.check(test.int,"first tied argmax",0,r.argmax(shaped));
    r.close(frame);r.close(model);
}
def storage_views(u:Unit):Unit {
    val a=r.open(tensor.cpu());val b=r.open(tensor.cpu());
    val input=r.upload(a,tensor.from_array[F32,3,2]([1.0f,2.0f,3.0f,4.0f,5.0f,6.0f]));
    val slice=input |> r.slice_rows(1,2);
    val target=r.retain(b,slice);
    r.close(a);
    test.check(test.array(test.float(0.0f)),"shared view outlives source region",[3.0f,4.0f,5.0f,6.0f],r.to_host(target).to_array());
    r.close(b);
}
def convolutional(u:Unit):Unit {
    val region=r.open(tensor.cpu());
    val x=r.upload(region,tensor.ones[F32,1,1,3,3]());
    val weight=r.upload(region,tensor.ones[F32,1,1,3,3]());val bias=r.upload(region,tensor.ones[F32,1]());
    val convolution=x |> r.conv2d(weight,bias,0) |> r.relu;
    val statistics=r.upload(region,tensor.from_array[F32,4,1]([1.0f,0.0f,0.0f,1.0f]));
    val normalized=convolution |> r.batch_norm_eval(statistics,1.0);
    test.check(test.float(0.00001f),"saved batch normalization",7.071068f,r.to_host(normalized).get(0,0,0,0));
    val flat=convolution |> r.reshape(r.shape[1,1]([1,1]));
    val matrix=r.upload(region,tensor.from_array[F32,2,1]([2.0f,-1.0f]));val offset=r.upload(region,tensor.zeros[F32,2]());
    val logits=flat |> r.affine(matrix,offset);
    test.check(test.array(test.float(0.0f)),"resident CNN and affine",[20.0f,-10.0f],r.to_host(logits).to_array());
    val probability=logits |> r.softmax;val value=logits |> r.tanh;
    test.check(test.int,"softmax best index",0,r.argmax(probability));
    test.check(test.float(0.000001f),"tanh positive",1.0f,r.to_host(value).get(0,0));
    test.check(test.float(0.000001f),"tanh negative",-1.0f,r.to_host(value).get(0,1));
    r.close(region);
}
def declarations(u:Unit):Unit {
    val prelude="import std.tensor as t;import std.tensor.resident as r;from std.tensor import F32,F64,I64;\n";
    val invalid=[
        "val s=r.open(t.cpu());r.upload(s,t.ones[F64,2]());",
        "def f(x:r.Value[Tensor[F32,2,4]],w:r.Value[Tensor[F32,3]]):Unit {r.rms_norm(w,0.01,x);}",
        "def f(x:r.Value[Tensor[F32,2]],y:r.Value[Tensor[F32,3]]):Unit {r.add(y,x);}",
        "def f(x:r.Value[Tensor[I64,2]]):Unit {r.argmax(x);}",
        "def f(x:r.Value[Tensor[F32,1,3,10,9]],w:r.Value[Tensor[F32,4,2,3,3]],b:r.Value[Tensor[F32,4]]):Unit {r.conv2d(w,b,1,x);}",
        "def f(x:r.Value[Tensor[F32,1,3]],w:r.Value[Tensor[F32,4,2]],b:r.Value[Tensor[F32,4]]):Unit {r.affine(w,b,x);}"
    ];
    for(i in 0:invalid.length()) { val result=compiler.check_source(prelude+invalid[i]);test.check_true("ordinary declarations reject invalid dtype/shape",result.status!=0); }
}
test.run("resident tensor",[test.group("functional resource API",[
    test.test_case("composition and shape witnesses",composition),test.test_case("row views and ownership",storage_views),test.test_case("CNN composition",convolutional),test.test_case("generic declaration checks",declarations)
])]);
