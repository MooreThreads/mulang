import std.test as test;
import std.tensor as tensor;
import std.tensor.ops as ops;
import std.binary as binary;
import std.fs as fs;
import std.math as math;
import test_support.compiler as compiler;
from std.tensor import F32,F64,zeros,ones,from_array;

def composed(u:Unit):Unit {
    val cpu=tensor.cpu();
    val input=ones[F64,2,4]();
    val scale=ones[F64,4]();
    val normal:Tensor[F64,2,4]=input |> ops.rms_norm(cpu,scale,1.0);
    test.check(test.double(1.0e-12),"RMSNorm",1.0/math.sqrt(2.0),normal.get(1,3));
    val value:Tensor[F64,2,4]=input |> ops.silu(cpu) |> ops.multiply(cpu,input);
    test.check(test.double(1.0e-12),"SiLU and multiply",1.0/(1.0+math.exp(-1.0)),value.get(0,0));
    test.check(test.double(0.0),"input preserved",1.0,input.get(0,0));
}
def cache_and_attention(u:Unit):Unit {
    val keys=zeros[F64,4,1,2]();val values=zeros[F64,4,1,2]();
    val first=from_array[F64,2,1,2]([2.0,4.0,6.0,8.0]);
    ops.copy_rows(0,first,values);
    val query=zeros[F64,2,2,2]();
    val result:Tensor[F64,2,2,2]=query |> ops.attention(tensor.cpu(),keys,values,2,true);
    test.check(test.array(test.double(1.0e-12)),"causal GQA prefill",[2.0,4.0,2.0,4.0,4.0,6.0,4.0,6.0],result.to_array());
    ops.copy_rows(2,from_array[F64,1,1,2]([10.0,12.0]),values);
    val single=zeros[F64,1,2,2]();
    val output=single |> ops.attention(tensor.cpu(),keys,values,3,true);
    test.check(test.array(test.double(1.0e-12)),"decode cache offset",[6.0,8.0,6.0,8.0],output.to_array());
    val rotated=first |> ops.rope(0,1000000.0);
    test.check(test.double(0.0),"RoPE initial token",2.0,rotated.get(0,0,0));
    test.check(test.double(1.0e-6),"RoPE next token",6.0*math.cos(1.0)-8.0*math.sin(1.0),rotated.get(1,0,0));
}
def packed_matrices(u:Unit):Unit {
    val path=test.temp_dir()+"/matrix.f32";
    var bytes="";for(i in 1:7) { bytes=bytes+binary.float32_le(cvtDouble(i)); }fs.write_text(path,bytes);
    val weight=ops.load_matrix[2,3](tensor.cpu(),path,[2,3]);
    val same=ops.load_matrix[2,3](tensor.cpu(),path,[2,3]);
    val result:Tensor[F32,1,2]=ones[F32,1,3]() |> ops.linear(weight);
    test.check(test.array(test.float(0.0f)),"packed linear",[6.0f,15.0f],result.to_array());
    val embedded:Tensor[F32,_,3]=ops.embedding(same,[1,0]);
    test.check(test.array(test.float(0.0f)),"packed embedding",[4.0f,5.0f,6.0f,1.0f,2.0f,3.0f],embedded.to_array());
    ops.release(weight);
    test.check(test.float(0.0f),"shared resource stays alive",15.0f,ops.linear(same,ones[F32,1,3]()).get(0,1));
    ops.release(same);
    val raw=ops.read_f32[2,3](path,[2,3]);
    test.check(test.float(0.0f),"read raw F32",6.0f,raw.get(1,2));
}
def declarations(u:Unit):Unit {
    val prelude="import std.tensor as t;import std.tensor.ops as ops;from std.tensor import F32,F64,I64,ones;\n";
    val bad=["ops.silu(t.cpu(),ones[I64,2]());",
      "ops.rms_norm(t.cpu(),ones[F64,3](),0.01,ones[F64,2,4]());",
      "ops.multiply(t.cpu(),ones[F32,2](),ones[F64,2]());",
      "def bad(w:ops.Packed[Tensor[F32,2,3]]):Unit { ops.linear(w,ones[F32,1,4]()); }"];
    for(i in 0:bad.length()) {
        val checked=compiler.check_source(prelude+bad[i]);
        test.check_true("operator declaration rejects invalid dtype/shape %d"%(i,),checked.status!=0);
    }
}
test.run("tensor ops",[test.group("functional inference",[
    test.test_case("composition",composed),test.test_case("cache and attention",cache_and_attention),
    test.test_case("packed resources",packed_matrices),test.test_case("declaration checking",declarations)
])]);
