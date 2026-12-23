module std.tensor;

import std.io as io;
import std.process as process;
import std.string as str;

# Storage formats are compile-time enum constants, not value types.
export enum DType = F32 | F64 | I64 | BOOL;

# Intrinsics: the checker synthesizes signatures from dtype, rank and dynamic
# dimensions. A dynamic target additionally takes its complete shape Array[Int]
# as the last argument. These declarations expose names to the module system;
# their bodies are never emitted as ordinary functions. Input parameters are
# synthesized by the checker too; marker declarations need no fake types.
export def zeros[D:DType, Shape : Int...]() : Tensor[D, Shape...] {}
# Always accepts the complete runtime shape and checks every static dimension.
# Contents are unspecified until filled (the current Host allocator zeroes them).
export def empty[D:DType, Shape : Int...](shape:Array[Int]) : Tensor[D, Shape...] {}
export def ones[D:DType, Shape : Int...]() : Tensor[D, Shape...] {}
export def full[D:DType, Shape : Int...]() : Tensor[D, Shape...] {}
export def from_array[D:DType, Shape : Int...]() : Tensor[D, Shape...] {}
export def reshape[D:DType, Shape : Int...]() : Tensor[D, Shape...] {}
export def assert_shape[D:DType, Shape : Int...]() : Tensor[D, Shape...] {}

# Seeded factories: F32/F64 only. Dynamic shapes are passed last, exactly as
# with zeros. rand samples (0,1) before dtype rounding; randn samples N(0,1).
# Xavier is rank 2 with bound sqrt(6/(fan_in+fan_out)). Each call owns storage.
export def rand[D:DType, Shape : Int...](seed : Int) : Tensor[D, Shape...] {}
export def randn[D:DType, Shape : Int...](seed : Int) : Tensor[D, Shape...] {}
export def xavier_uniform[D:DType, I : Int, O : Int](seed : Int) : Tensor[D, I, O] {}

# Input last so initializers compose with |> and retain the exact Tensor type.
# These fill the supplied storage; the seeded factories above allocate storage.
export def uniform[D:DType, Shape : Int...](seed : Int, low : Double, high : Double, value : Tensor[D, Shape...]) : Tensor[D, Shape...] {
    value.fill_uniform(seed, low, high);
    return value;
}
export def normal[D:DType, Shape : Int...](seed : Int, mean : Double, deviation : Double, value : Tensor[D, Shape...]) : Tensor[D, Shape...] {
    value.fill_normal(seed, mean, deviation);
    return value;
}

# Device is an execution preference. Tensor storage stays Host-backed; the
# backend stages transfers and synchronizes before returning from an offload.
export record Device { kind:Int, index:Int }
export extern def gpu_device_count():Int;
export extern def gpu_device_name(index:Int):String;
export extern def gpu_status():String;
export def is_gpu_available():Bool { return gpu_device_count()>0; }
export def cpu():Device { return Device(1,0); }
export def gpu(index:Int):Device { return Device(2,index); }
export def auto_device():Device { return Device(0,0); }
export def best_device():Device { if(is_gpu_available()) { return gpu(0); } return cpu(); }
export def device(name:String):Device {
    if(name=="cpu") { return cpu(); }
    if(name=="auto") { return auto_device(); }
    if(name=="gpu" or name=="musa") { return gpu(0); }
    if(str.starts_with(name,"gpu:") or str.starts_with(name,"musa:")) {
        val start=str.index_of_from(name,":",0)+1;var index=0;
        if(start==str.length(name)) { io.write_error("tensor.device: missing index\n");process.exit(1); }
        for(i in start:str.length(name)) {
            val digit=str.byte_at(name,i)-48;
            if(digit<0 or digit>9 or index>(2147483647-digit)/10) { io.write_error("tensor.device: invalid index\n");process.exit(1); }
            index=index*10+digit;
        }
        return gpu(index);
    }
    io.write_error("tensor.device: unknown device: "+name+"\n");process.exit(1);return cpu();
}

export def check_device(location:Device):Unit {
    if(location.kind==0 or location.kind==1) {
        if(location.index==0) { return unit; }
    } else {
        if(location.kind==2 and location.index>=0 and location.index<gpu_device_count()) { return unit; }
    }
    io.write_error("tensor: execution device unavailable: "+gpu_status()+"\n");process.exit(1);
}

# Numerical kernels are also available as Tensor methods (AUTO execution). Outer dimensions
# are preserved. Known inner dimension mismatches are rejected by the checker;
# dynamic inner dimensions are checked by the kernel.
export def matmul[D:DType, M : Int, K1 : Int, K2 : Int, N : Int](left : Tensor[D, M, K1], right : Tensor[D, K2, N]) : Tensor[D, M, N] {
    return left.matmul(right);
}
export def sigmoid[D:DType, Shape : Int...](value : Tensor[D, Shape...]) : Tensor[D, Shape...] {
    return value.sigmoid();
}

# Global reduction in logical row-major order; ties select the first index.
export extern def argmax[D : F32 | F64 | I64, Shape : Int...](value : Tensor[D, Shape...]) : Int;

# Input last for pipelines; weights use Mulang's [in_features,out_features] layout.
export def linear[D:DType, B : Int, I : Int, O : Int](weights : Tensor[D, I, O], bias : Tensor[D, O], inputs : Tensor[D, B, I]) : Tensor[D, B, O] {
    return matmul(inputs, weights) + bias;
}

extern def _matmul_on[D:F32|F64,M:Int,K:Int,N:Int](left:Tensor[D,M,K],right:Tensor[D,K,N],kind:Int,index:Int,var output:Tensor[D,M,N]):Unit;
export def matmul_on[D:F32|F64,M:Int,K:Int,N:Int](location:Device,left:Tensor[D,M,K],right:Tensor[D,K,N]):Tensor[D,M,N] {
    val a=left.shape();val b=right.shape();
    val result=empty[D,M,N]([a[0],b[1]]);
    _matmul_on(left,right,location.kind,location.index,result);return result;
}
export def linear_on[D:F32|F64,B:Int,I:Int,O:Int](location:Device,weight:Tensor[D,I,O],bias:Tensor[D,O],input:Tensor[D,B,I]):Tensor[D,B,O] {
    return matmul_on(location,input,weight)+bias;
}

# Functional inference operators: input last, CPU F32/F64. Convolution uses
# NCHW/OIHW, stride=1, dilation=1, groups=1 and symmetric zero padding.
# Batch normalization uses saved statistics on channel axis 1 (no training state).
extern def _conv2d[D:F32|F64,N:Int,I:Int,O:Int,H:Int,W:Int,KH:Int,KW:Int,OH:Int,OW:Int](input:Tensor[D,N,I,H,W],weight:Tensor[D,O,I,KH,KW],bias:Tensor[D,O],padding:Int,var output:Tensor[D,N,O,OH,OW]):Unit;
extern def _conv2d_on[D:F32|F64,N:Int,I:Int,O:Int,H:Int,W:Int,KH:Int,KW:Int,OH:Int,OW:Int](input:Tensor[D,N,I,H,W],weight:Tensor[D,O,I,KH,KW],bias:Tensor[D,O],padding:Int,kind:Int,index:Int,var output:Tensor[D,N,O,OH,OW]):Unit;
export def conv2d_on[D:F32|F64,N:Int,I:Int,O:Int,H:Int,W:Int,KH:Int,KW:Int](location:Device,weight:Tensor[D,O,I,KH,KW],bias:Tensor[D,O],padding:Int,input:Tensor[D,N,I,H,W]):Tensor[D,N,O,_,_] {
    val x=input.shape();val w=weight.shape();
    val result=zeros[D,N,O,_,_]([x[0],w[0],x[2]+2*padding-w[2]+1,x[3]+2*padding-w[3]+1]);
    _conv2d_on(input,weight,bias,padding,location.kind,location.index,result);return result;
}
export def conv2d[D:F32|F64,N:Int,I:Int,O:Int,H:Int,W:Int,KH:Int,KW:Int](weight:Tensor[D,O,I,KH,KW],bias:Tensor[D,O],padding:Int,input:Tensor[D,N,I,H,W]):Tensor[D,N,O,_,_] {
    return conv2d_on(auto_device(),weight,bias,padding,input);
}
extern def _batch_norm_eval[D:F32|F64,N:Int,C:Int,Spatial:Int...](input:Tensor[D,N,C,Spatial...],weight:Tensor[D,C],bias:Tensor[D,C],mean:Tensor[D,C],variance:Tensor[D,C],epsilon:Double,var output:Tensor[D,N,C,Spatial...]):Unit;
export def batch_norm_eval[D:F32|F64,N:Int,C:Int,Spatial:Int...](weight:Tensor[D,C],bias:Tensor[D,C],mean:Tensor[D,C],variance:Tensor[D,C],epsilon:Double,input:Tensor[D,N,C,Spatial...]):Tensor[D,N,C,Spatial...] {
    val result=input.clone();_batch_norm_eval(input,weight,bias,mean,variance,epsilon,result);return result;
}
extern def _relu[D:F32|F64,Shape:Int...](input:Tensor[D,Shape...],var output:Tensor[D,Shape...]):Unit;
extern def _tanh[D:F32|F64,Shape:Int...](input:Tensor[D,Shape...],var output:Tensor[D,Shape...]):Unit;
extern def _log_softmax[D:F32|F64,N:Int,C:Int](input:Tensor[D,N,C],var output:Tensor[D,N,C]):Unit;
export def relu[D:F32|F64,Shape:Int...](input:Tensor[D,Shape...]):Tensor[D,Shape...] {
    val result=input.clone();_relu(input,result);return result;
}
export def tanh[D:F32|F64,Shape:Int...](input:Tensor[D,Shape...]):Tensor[D,Shape...] {
    val result=input.clone();_tanh(input,result);return result;
}
export def log_softmax[D:F32|F64,N:Int,C:Int](input:Tensor[D,N,C]):Tensor[D,N,C] {
    val result=input.clone();_log_softmax(input,result);return result;
}
export def softmax[D:F32|F64,N:Int,C:Int](input:Tensor[D,N,C]):Tensor[D,N,C] { return input.softmax(); }
# Flatten all feature dimensions, retaining the leading batch axis.
export def flatten[D:DType,N:Int,Features:Int...](input:Tensor[D,N,Features...]):Tensor[D,N,_] {
    val dims=input.shape();var features=1;
    for(i in 1:dims.length()) { features=features*dims[i]; }
    return reshape[D,N,_](input,[dims[0],features]);
}

# A typed parameter binding retains its Tensor, including noncontiguous views.
# State dicts retain live read callbacks, like PyTorch's shallow state_dict.
export record Parameter { name : String, read : Unit -> String, validate : String -> Unit, write : String -> Unit }
export record StateEntry { name : String, read : Unit -> String }
export record StateDict { entries : Array[StateEntry] }
extern def _snapshot[D:DType,Shape:Int...](value:Tensor[D,Shape...]):String;
extern def _validate_tensor[D:DType,Shape:Int...](data:String,value:Tensor[D,Shape...]):Unit;
extern def _copy_tensor[D:DType,Shape:Int...](data:String,var value:Tensor[D,Shape...]):Unit;
extern def _state_count(data:String):Int;
extern def _state_name(data:String,index:Int):String;
extern def _state_tensor(data:String,index:Int):String;
extern def _save(data:String,path:String):Unit;
extern def _load(path:String):String;
export extern def load_bg(path:String):Int;
# Poll without blocking: 0 running, 1 ready, 2 failed. Job handles belong to
# their creating thread. result consumes a ready job; release discards any job.
export extern def load_poll(job:Int):Int;
export extern def load_error(job:Int):String;
export extern def load_release(job:Int):Unit;
extern def _load_result(job:Int):String;

export def parameter[D:DType,Shape:Int...](name:String,value:Tensor[D,Shape...]):Parameter {
    def read(u:Unit):String { return _snapshot(value); }
    def validate(data:String):Unit { _validate_tensor(data,value); }
    def write(data:String):Unit { _copy_tensor(data,value); }
    return Parameter(name,read,validate,write);
}
def state_error(message:String):Unit { io.write_error("state_dict: "+message+"\n");process.exit(1); }
def check_names(entries:Array[StateEntry]):Unit {
    for (i in 0:entries.length()) {
        for (j in 0:i) { if (entries[i].name==entries[j].name) { state_error("duplicate key: "+entries[i].name); } }
    }
}
export def state_dict(parameters:Array[Parameter]):StateDict {
    val entries=new Array[StateEntry](parameters.length(),StateEntry("",$u:Unit=>""));
    for (i in 0:parameters.length()) { entries[i]=StateEntry(parameters[i].name,parameters[i].read); }
    check_names(entries);return StateDict(entries);
}
export def save(state:StateDict,path:String):Unit {
    check_names(state.entries);
    var data="%d\n"%(state.entries.length(),);
    for (i in 0:state.entries.length()) {
        val entry=state.entries[i];val tensor=entry.read(unit);
        data=data+"%d\n"%(str.length(entry.name),)+entry.name+"%d\n"%(str.length(tensor),)+tensor;
    }
    _save(data,path);
}
def decode_state(data:String):StateDict {
    val count=_state_count(data);
    val entries=new Array[StateEntry](count,StateEntry("",$u:Unit=>""));
    for (i in 0:count) {
        val name=_state_name(data,i);val value=_state_tensor(data,i);
        def read(u:Unit):String { return value; }
        entries[i]=StateEntry(name,read);
    }
    return StateDict(entries);
}
export def load(path:String):StateDict { return decode_state(_load(path)); }
export def load_result(job:Int):StateDict { return decode_state(_load_result(job)); }
export def load_state_dict(parameters:Array[Parameter],state:StateDict):Unit {
    check_names(state.entries);val target=state_dict(parameters);
    for (i in 0:state.entries.length()) {
        var found=false;
        for (j in 0:parameters.length()) { if (state.entries[i].name==parameters[j].name) { found=true; } }
        if (not found) { state_error("unexpected key: "+state.entries[i].name); }
    }
    val values=new Array[String](parameters.length(),"");
    for (i in 0:parameters.length()) {
        var found=false;
        for (j in 0:state.entries.length()) {
            if (parameters[i].name==state.entries[j].name) { values[i]=state.entries[j].read(unit);found=true; }
        }
        if (not found) { state_error("missing key: "+parameters[i].name); }
        parameters[i].validate(values[i]);
    }
    for (i in 0:parameters.length()) { parameters[i].write(values[i]); }
}
