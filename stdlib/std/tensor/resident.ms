module std.tensor.resident;
import std.tensor as tensor;
import std.tensor.ops as ops;
from std.tensor import F32,I64;
# Regions own storage; the VM seals their handles and validates task access.
# Cross-task Values use task.Resource with owning pins; close rejects live pins.
# GPU data stays on its selected device and operations complete before return.
export record Region { handle:Int, device:tensor.Device }
export record Value[T] { handle:Int, region:Region, shape:Array[Int] }
def _wrap_value[T](handle:Int,region:Region,shape:Array[Int]):Value[T] { return Value[T](handle,region,shape); }
export record Statistics { uploaded:Int, downloaded:Int, copied:Int, waits:Int, active_bytes:Int, peak_bytes:Int }
extern def _open(kind:Int,index:Int,persistent:Bool):Int;
extern def _kind(region:Int):Int;
extern def _index(region:Int):Int;
extern def _close(region:Int):Unit;
extern def _sync(region:Int):Unit;
extern def _stats(region:Int,field:Int):Int;
def region(location:tensor.Device,persistent:Bool):Region {
    val id=_open(location.kind,location.index,persistent);return Region(id,tensor.Device(_kind(id),_index(id)));
}
export def open(location:tensor.Device):Region { return region(location,false); }
export def persistent(location:tensor.Device):Region { return region(location,true); }
export def close(region:Region):Unit { _close(region.handle); }
export def synchronize(region:Region):Unit { _sync(region.handle); }
export def statistics(region:Region):Statistics { return Statistics(_stats(region.handle,0),_stats(region.handle,1),_stats(region.handle,2),_stats(region.handle,3),_stats(region.handle,4),_stats(region.handle,5)); }
extern def _upload[Shape:Int...](region:Int,input:Tensor[F32,Shape...]):Int;
extern def _download[Shape:Int...](region:Int,input:Int,var output:Tensor[F32,Shape...]):Unit;
export def upload[Shape:Int...](region:Region,input:Tensor[F32,Shape...]):Value[Tensor[F32,Shape...]] { val wrap:Int->Region->Array[Int]->Value[Tensor[F32,Shape...]]=_wrap_value;return wrap(_upload(region.handle,input),region,input.shape()); }
export def to_host[Shape:Int...](input:Value[Tensor[F32,Shape...]]):Tensor[F32,Shape...] {
    val output=tensor.empty[F32,Shape...](input.shape);_download(input.region.handle,input.handle,output);return output;
}
def witness_shape(shape:Array[Int]):Array[Int] { val result=new Array[Int](shape.length()+1,0);for(i in 0:shape.length()) {result[i+1]=shape[i];}return result; }
extern def _allocate[Shape:Int...](region:Int,witness:Tensor[F32,0,Shape...],zero:Bool):Int;
export def zeros[Shape:Int...](region:Region,shape:Array[Int]):Value[Tensor[F32,Shape...]] {
    val witness=tensor.empty[F32,0,Shape...](witness_shape(shape));val wrap:Int->Region->Array[Int]->Value[Tensor[F32,Shape...]]=_wrap_value;return wrap(_allocate(region.handle,witness,true),region,shape);
}
extern def _reshape[Shape:Int...](region:Int,input:Int,witness:Tensor[F32,0,Shape...]):Int;
export def shape[Shape:Int...](dimensions:Array[Int]):Tensor[F32,0,Shape...] { return tensor.empty[F32,0,Shape...](witness_shape(dimensions)); }
export def reshape[T,Shape:Int...](witness:Tensor[F32,0,Shape...],input:Value[T]):Value[Tensor[F32,Shape...]] {
    val all=witness.shape();val dimensions=new Array[Int](all.length()-1,0);for(i in 0:dimensions.length()) { dimensions[i]=all[i+1]; }
    val wrap:Int->Region->Array[Int]->Value[Tensor[F32,Shape...]]=_wrap_value;
    return wrap(_reshape(input.region.handle,input.handle,witness),input.region,dimensions);
}
extern def _retain(region:Int,input:Int):Int;
export def retain[T](region:Region,input:Value[T]):Value[T] { return Value[T](_retain(region.handle,input.handle),region,input.shape); }
extern def _slice(region:Int,input:Int,start:Int,count:Int):Int;
export def slice_rows[N:Int,Shape:Int...](start:Int,count:Int,input:Value[Tensor[F32,N,Shape...]]):Value[Tensor[F32,_,Shape...]] {
    val shape=new Array[Int](input.shape.length(),0);for(i in 0:shape.length()) {shape[i]=input.shape[i];}shape[0]=count;
    val wrap:Int->Region->Array[Int]->Value[Tensor[F32,_,Shape...]]=_wrap_value;return wrap(_slice(input.region.handle,input.handle,start,count),input.region,shape);
}
extern def _linear(region:Int,weight:Int,input:Int):Int;
export def linear[N:Int,I:Int,O:Int](weight:ops.Packed[Tensor[F32,O,I]],input:Value[Tensor[F32,N,I]]):Value[Tensor[F32,N,O]] {
    val wrap:Int->Region->Array[Int]->Value[Tensor[F32,N,O]]=_wrap_value;return wrap(_linear(input.region.handle,weight.handle,input.handle),input.region,[input.shape[0],weight.rows]);
}
extern def _embedding[N:Int](region:Int,weight:Int,ids:Tensor[I64,N]):Int;
export def embedding[V:Int,C:Int](region:Region,weight:ops.Packed[Tensor[F32,V,C]],ids:Array[Int]):Value[Tensor[F32,_,C]] {
    val indices=tensor.from_array[I64,_](ids,[ids.length()]);val wrap:Int->Region->Array[Int]->Value[Tensor[F32,_,C]]=_wrap_value;return wrap(_embedding(region.handle,weight.handle,indices),region,[ids.length(),weight.columns]);
}
extern def _norm(region:Int,input:Int,weight:Int,epsilon:Double):Int;
export def rms_norm[N:Int,C:Int](weight:Value[Tensor[F32,C]],epsilon:Double,input:Value[Tensor[F32,N,C]]):Value[Tensor[F32,N,C]] {
    val wrap:Int->Region->Array[Int]->Value[Tensor[F32,N,C]]=_wrap_value;return wrap(_norm(input.region.handle,input.handle,weight.handle,epsilon),input.region,input.shape);
}
extern def _silu(region:Int,input:Int):Int;
export def silu[Shape:Int...](input:Value[Tensor[F32,Shape...]]):Value[Tensor[F32,Shape...]] { val wrap:Int->Region->Array[Int]->Value[Tensor[F32,Shape...]]=_wrap_value;return wrap(_silu(input.region.handle,input.handle),input.region,input.shape); }
extern def _multiply(region:Int,left:Int,right:Int):Int;
export def multiply[Shape:Int...](right:Value[Tensor[F32,Shape...]],left:Value[Tensor[F32,Shape...]]):Value[Tensor[F32,Shape...]] { val wrap:Int->Region->Array[Int]->Value[Tensor[F32,Shape...]]=_wrap_value;return wrap(_multiply(left.region.handle,left.handle,right.handle),left.region,left.shape); }
extern def _add(region:Int,left:Int,right:Int):Int;
export def add[Shape:Int...](right:Value[Tensor[F32,Shape...]],left:Value[Tensor[F32,Shape...]]):Value[Tensor[F32,Shape...]] { val wrap:Int->Region->Array[Int]->Value[Tensor[F32,Shape...]]=_wrap_value;return wrap(_add(left.region.handle,left.handle,right.handle),left.region,left.shape); }
extern def _rope(region:Int,input:Int,start:Int,base:Double):Int;
export def rope[T:Int,H:Int,C:Int](start:Int,base:Double,input:Value[Tensor[F32,T,H,C]]):Value[Tensor[F32,T,H,C]] { val wrap:Int->Region->Array[Int]->Value[Tensor[F32,T,H,C]]=_wrap_value;return wrap(_rope(input.region.handle,input.handle,start,base),input.region,input.shape); }
extern def _copy_rows(region:Int,input:Int,output:Int,start:Int):Unit;
export def copy_rows[T:Int,L:Int,Shape:Int...](start:Int,input:Value[Tensor[F32,T,Shape...]],output:Value[Tensor[F32,L,Shape...]]):Unit { _copy_rows(input.region.handle,input.handle,output.handle,start); }
extern def _attention(region:Int,query:Int,key:Int,value:Int,length:Int,causal:Bool):Int;
export def attention[T:Int,H:Int,L:Int,G:Int,C:Int](key:Value[Tensor[F32,L,G,C]],value:Value[Tensor[F32,L,G,C]],length:Int,causal:Bool,query:Value[Tensor[F32,T,H,C]]):Value[Tensor[F32,T,H,C]] { val wrap:Int->Region->Array[Int]->Value[Tensor[F32,T,H,C]]=_wrap_value;return wrap(_attention(query.region.handle,query.handle,key.handle,value.handle,length,causal),query.region,query.shape); }
extern def _argmax(region:Int,input:Int):Int;
export def argmax[Shape:Int...](input:Value[Tensor[F32,Shape...]]):Int { return _argmax(input.region.handle,input.handle); }

extern def _conv2d(region:Int,input:Int,weight:Int,bias:Int,padding:Int):Int;
export def conv2d[N:Int,I:Int,O:Int,H:Int,W:Int,KH:Int,KW:Int](weight:Value[Tensor[F32,O,I,KH,KW]],bias:Value[Tensor[F32,O]],padding:Int,input:Value[Tensor[F32,N,I,H,W]]):Value[Tensor[F32,N,O,_,_]] {
    val x=input.shape;val w=weight.shape;
    val dimensions=[x[0],w[0],x[2]+2*padding-w[2]+1,x[3]+2*padding-w[3]+1];
    val wrap:Int->Region->Array[Int]->Value[Tensor[F32,N,O,_,_]]=_wrap_value;
    return wrap(_conv2d(input.region.handle,input.handle,weight.handle,bias.handle,padding),input.region,dimensions);
}
extern def _affine(region:Int,input:Int,weight:Int,bias:Int):Int;
# PyTorch [out,in] weights and vector bias, both resident on the same device.
export def affine[N:Int,I:Int,O:Int](weight:Value[Tensor[F32,O,I]],bias:Value[Tensor[F32,O]],input:Value[Tensor[F32,N,I]]):Value[Tensor[F32,N,O]] {
    val wrap:Int->Region->Array[Int]->Value[Tensor[F32,N,O]]=_wrap_value;
    return wrap(_affine(input.region.handle,input.handle,weight.handle,bias.handle),input.region,[input.shape[0],weight.shape[0]]);
}
extern def _relu(region:Int,input:Int):Int;
export def relu[Shape:Int...](input:Value[Tensor[F32,Shape...]]):Value[Tensor[F32,Shape...]] {val wrap:Int->Region->Array[Int]->Value[Tensor[F32,Shape...]]=_wrap_value;return wrap(_relu(input.region.handle,input.handle),input.region,input.shape);}
extern def _tanh(region:Int,input:Int):Int;
export def tanh[Shape:Int...](input:Value[Tensor[F32,Shape...]]):Value[Tensor[F32,Shape...]] {val wrap:Int->Region->Array[Int]->Value[Tensor[F32,Shape...]]=_wrap_value;return wrap(_tanh(input.region.handle,input.handle),input.region,input.shape);}
extern def _softmax(region:Int,input:Int):Int;
export def softmax[N:Int,C:Int](input:Value[Tensor[F32,N,C]]):Value[Tensor[F32,N,C]] {val wrap:Int->Region->Array[Int]->Value[Tensor[F32,N,C]]=_wrap_value;return wrap(_softmax(input.region.handle,input.handle),input.region,input.shape);}
extern def _batch_norm(region:Int,input:Int,parameters:Int,epsilon:Double):Int;
# Statistics are four channel vectors: gamma, beta, running mean and variance.
export def batch_norm_eval[N:Int,C:Int,Spatial:Int...](parameters:Value[Tensor[F32,4,C]],epsilon:Double,input:Value[Tensor[F32,N,C,Spatial...]]):Value[Tensor[F32,N,C,Spatial...]] {
    val wrap:Int->Region->Array[Int]->Value[Tensor[F32,N,C,Spatial...]]=_wrap_value;
    return wrap(_batch_norm(input.region.handle,input.handle,parameters.handle,epsilon),input.region,input.shape);
}
