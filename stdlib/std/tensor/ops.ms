module std.tensor.ops;
import std.tensor as tensor;
from std.tensor import F32,F64,I64;

# Immutable packed matrices are explicit resources owned by their creating
# thread. release each handle after use. Equal file/device loads share storage.
export record Packed[T] { handle:Int, rows:Int, columns:Int }
extern def _load(path:String,kind:Int,index:Int,rows:Int,columns:Int):Int;
extern def _release(handle:Int):Unit;
extern def _linear[N:Int,I:Int,O:Int](handle:Int,input:Tensor[F32,N,I],var output:Tensor[F32,N,O]):Unit;
extern def _embedding[N:Int,C:Int](handle:Int,ids:Tensor[I64,N],var output:Tensor[F32,N,C]):Unit;
extern def _read[Shape:Int...](path:String,var output:Tensor[F32,Shape...]):Unit;
export def load_matrix[R:Int,C:Int](location:tensor.Device,path:String,shape:Array[Int]):Packed[Tensor[F32,R,C]] {
    # A zero-row descriptor validates the declared shape without large storage.
    tensor.empty[F32,0,R,C]([0,shape[0],shape[1]]);
    return Packed[Tensor[F32,R,C]](_load(path,location.kind,location.index,shape[0],shape[1]),shape[0],shape[1]);
}
export def release[T](value:Packed[T]):Unit { _release(value.handle); }
export def linear[N:Int,I:Int,O:Int](weight:Packed[Tensor[F32,O,I]],input:Tensor[F32,N,I]):Tensor[F32,N,O] {
    val shape=input.shape();val output=tensor.empty[F32,N,O]([shape[0],weight.rows]);
    _linear(weight.handle,input,output);return output;
}
export def embedding[V:Int,C:Int](weight:Packed[Tensor[F32,V,C]],ids:Array[Int]):Tensor[F32,_,C] {
    val output=tensor.empty[F32,_,C]([ids.length(),weight.columns]);
    val indices=tensor.from_array[I64,_](ids,[ids.length()]);_embedding(weight.handle,indices,output);return output;
}
export def read_f32[Shape:Int...](path:String,shape:Array[Int]):Tensor[F32,Shape...] {
    val output=tensor.empty[F32,Shape...](shape);_read(path,output);return output;
}
extern def _rms_norm[D:F32|F64,N:Int,C:Int](input:Tensor[D,N,C],weight:Tensor[D,C],epsilon:Double,kind:Int,index:Int,var output:Tensor[D,N,C]):Unit;
export def rms_norm[D:F32|F64,N:Int,C:Int](location:tensor.Device,weight:Tensor[D,C],epsilon:Double,input:Tensor[D,N,C]):Tensor[D,N,C] {
    val output=tensor.empty[D,N,C](input.shape());_rms_norm(input,weight,epsilon,location.kind,location.index,output);return output;
}
extern def _silu[D:F32|F64,Shape:Int...](input:Tensor[D,Shape...],kind:Int,index:Int,var output:Tensor[D,Shape...]):Unit;
export def silu[D:F32|F64,Shape:Int...](location:tensor.Device,input:Tensor[D,Shape...]):Tensor[D,Shape...] {
    val output=tensor.empty[D,Shape...](input.shape());_silu(input,location.kind,location.index,output);return output;
}
extern def _multiply[D:F32|F64,Shape:Int...](left:Tensor[D,Shape...],right:Tensor[D,Shape...],kind:Int,index:Int,var output:Tensor[D,Shape...]):Unit;
export def multiply[D:F32|F64,Shape:Int...](location:tensor.Device,right:Tensor[D,Shape...],left:Tensor[D,Shape...]):Tensor[D,Shape...] {
    val output=tensor.empty[D,Shape...](left.shape());_multiply(left,right,location.kind,location.index,output);return output;
}
extern def _rope[D:F32|F64,T:Int,H:Int,C:Int](input:Tensor[D,T,H,C],start:Int,base:Double,var output:Tensor[D,T,H,C]):Unit;
export def rope[D:F32|F64,T:Int,H:Int,C:Int](start:Int,base:Double,input:Tensor[D,T,H,C]):Tensor[D,T,H,C] {
    val output=tensor.empty[D,T,H,C](input.shape());_rope(input,start,base,output);return output;
}
extern def _copy_rows[D:F32|F64,T:Int,L:Int,Features:Int...](input:Tensor[D,T,Features...],start:Int,var output:Tensor[D,L,Features...]):Unit;
export def copy_rows[D:F32|F64,T:Int,L:Int,Features:Int...](start:Int,input:Tensor[D,T,Features...],var output:Tensor[D,L,Features...]):Unit {
    _copy_rows(input,start,output);
}
extern def _attention[D:F32|F64,T:Int,H:Int,L:Int,G:Int,C:Int](query:Tensor[D,T,H,C],key:Tensor[D,L,G,C],value:Tensor[D,L,G,C],length:Int,causal:Bool,kind:Int,index:Int,var output:Tensor[D,T,H,C]):Unit;
export def attention[D:F32|F64,T:Int,H:Int,L:Int,G:Int,C:Int](location:tensor.Device,key:Tensor[D,L,G,C],value:Tensor[D,L,G,C],length:Int,causal:Bool,query:Tensor[D,T,H,C]):Tensor[D,T,H,C] {
    val output=tensor.empty[D,T,H,C](query.shape());_attention(query,key,value,length,causal,location.kind,location.index,output);return output;
}
