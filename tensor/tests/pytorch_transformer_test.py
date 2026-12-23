"""Independent PyTorch oracle for packed matrices and Transformer C operators.

Use --gpu for real muBLAS/muDNN execution; the oracle always runs on CPU.
"""
import ctypes as c
import importlib.util
import pathlib
import sys
import tempfile
import threading

if importlib.util.find_spec('torch') is None:
    sys.exit(77)
import torch
import torch.nn.functional as F

torch.set_num_threads(1)
class View(c.Structure):
    _fields_ = [('dtype', c.c_uint32), ('rank', c.c_uint32), ('dims', c.POINTER(c.c_int64)),
                ('strides', c.POINTER(c.c_int64)), ('offset', c.c_uint64),
                ('elements', c.c_uint64), ('data', c.c_void_p)]
class Request(c.Structure):
    _fields_ = [('size', c.c_uint32), ('op', c.c_uint32), ('device', c.c_uint32), ('index', c.c_int32),
                ('count', c.c_uint32), ('inputs', c.POINTER(View)), ('output', View),
                ('integers', c.c_int64 * 2), ('reals', c.c_double * 2)]
class PackedRequest(c.Structure):
    _fields_ = [('size', c.c_uint32), ('op', c.c_uint32), ('device', c.c_uint32), ('index', c.c_int32),
                ('handle', c.c_uint64), ('path', c.c_char_p), ('path_size', c.c_uint64),
                ('rows', c.c_int64), ('columns', c.c_int64),
                ('input', c.POINTER(View)), ('output', c.POINTER(View))]
class Packed(c.Structure):
    _fields_ = [('size', c.c_uint32), ('execute', c.CFUNCTYPE(c.c_uint32, c.POINTER(PackedRequest), c.POINTER(c.c_uint64), c.c_void_p))]
class Runtime(c.Structure):
    _fields_ = [('size', c.c_uint32), ('count', c.CFUNCTYPE(c.c_int32)),
                ('name', c.c_void_p), ('status', c.c_void_p), ('gemm_calls', c.CFUNCTYPE(c.c_uint64))]
class Backend(c.Structure):
    _fields_ = [('version', c.c_uint32), ('size', c.c_uint32), ('name', c.c_char_p), ('caps', c.c_uint64),
                ('layout', c.c_void_p), ('execute', c.c_void_p), ('info', c.c_void_p), ('release', c.c_void_p),
                ('checkpoint', c.c_void_p), ('apply', c.CFUNCTYPE(c.c_uint32, c.POINTER(Request), c.c_void_p)),
                ('runtime', c.POINTER(Runtime)), ('packed', c.POINTER(Packed))]
lib = c.CDLL(sys.argv[1]);lib.mulang_tensor_backend_v1.restype = c.POINTER(Backend)
api = lib.mulang_tensor_backend_v1().contents
assert api.size >= c.sizeof(Backend)
device = 0 if '--auto' in sys.argv else (2 if '--gpu' in sys.argv else 1)
on_gpu = device in (0,2) and api.runtime.contents.count()>0
if '--gpu' in sys.argv and not on_gpu:
    print('SKIP: no MUSA device');sys.exit(77)
def view(t):
    dims = (c.c_int64*t.ndim)(*t.shape);strides = (c.c_int64*t.ndim)(*t.stride())
    result = View({torch.float32:0, torch.float64:1, torch.int64:2}[t.dtype], t.ndim, dims, strides,
                  t.storage_offset(), t.untyped_storage().nbytes()//t.element_size(), t.untyped_storage().data_ptr())
    result.keepalive = (t,dims,strides);return result

def apply(op, inputs, output, ints=(0,0), reals=(0,0), failure=None, where=None):
    views = (View*len(inputs))(*(view(t) for t in inputs))
    req = Request(c.sizeof(Request),op,device if where is None else where,0,len(inputs),views,view(output),ints,reals)
    error = c.create_string_buffer(512);before = output.clone();status = api.apply(c.byref(req),error)
    if failure is not None:
        assert status and failure in error.value.decode(),(status,error.value)
        torch.testing.assert_close(output,before,rtol=0,atol=0,equal_nan=True)
    else: assert status == 0,(op,status,error.value)
    return output

def packed(op,handle=0,path=None,shape=(0,0),input=None,output=None,failure=None):
    a,b = view(input) if input is not None else None,view(output) if output is not None else None
    encoded = str(path).encode() if path is not None else None
    req = PackedRequest(c.sizeof(PackedRequest),op,device,0,handle,encoded,len(encoded) if encoded else 0,*shape,
                        c.pointer(a) if a else None,c.pointer(b) if b else None)
    result = c.c_uint64();error = c.create_string_buffer(512)
    before = output.clone() if output is not None else None
    status = api.packed.contents.execute(c.byref(req),c.byref(result),error)
    if failure is not None:
        assert status and failure in error.value.decode(),(status,error.value)
        if output is not None: torch.testing.assert_close(output,before,rtol=0,atol=0)
    else: assert status == 0,(op,status,error.value)
    return result.value

torch.manual_seed(115)
for dtype in ([torch.float32] if device == 2 else [torch.float32,torch.float64]):
    tol = dict(atol=4e-6,rtol=4e-5) if dtype==torch.float32 else dict(atol=1e-12,rtol=1e-12)
    for width in (128,1024):
        x = torch.randn(5,width*2,dtype=dtype)[1:4,::2];w = torch.randn(width*2,dtype=dtype)[::2]
        expected = F.rms_norm(x,(width,),w,eps=1e-6)
        torch.testing.assert_close(apply(6,[x,w],x.clone(),reals=(1e-6,0)),expected,**tol)
        alias = x.clone();torch.testing.assert_close(apply(6,[alias,w],alias,reals=(1e-6,0)),expected,**tol)
        apply(6,[x,w],x,reals=(-1,0),failure='epsilon')
    for op,fn,inputs in [(7,F.silu,[x]),(8,torch.mul,[x,x.flip(1)])]:
        expected = fn(*inputs)
        torch.testing.assert_close(apply(op,inputs,x.clone()),expected,**tol)
    # Split-half RoPE, nonzero cache offset; reference angles are Float32.
    x = torch.randn(3,4,128,dtype=dtype);start=17
    angles=torch.arange(start,start+3,dtype=torch.float32)[:,None]/(1e6**(torch.arange(0,128,2,dtype=torch.float32)/128))
    cosine,sine=angles.cos().to(dtype)[:,None,:],angles.sin().to(dtype)[:,None,:]
    a,b=x.chunk(2,dim=-1);expected=torch.cat((a*cosine-b*sine,b*cosine+a*sine),dim=-1)
    torch.testing.assert_close(apply(9,[x],x.clone(),ints=(start,0),reals=(1e6,0),where=1),expected,atol=3e-6,rtol=3e-5)
    cache=torch.zeros(9,4,128,dtype=dtype)
    apply(11,[x],cache,ints=(2,0),where=1);torch.testing.assert_close(cache[2:5],x,rtol=0,atol=0)
    apply(11,[x],cache,ints=(8,0),where=1,failure='bounds')
    # Prefill, cached single-token decode and multi-token chunked decode, GQA.
    for tokens,length in ((4,4),(1,7),(3,8)):
        q=torch.randn(tokens,16,128,dtype=dtype)
        k=torch.randn(11,8,128,dtype=dtype);v=torch.randn_like(k)
        key=k[:length].repeat_interleave(2,dim=1).transpose(0,1)
        val=v[:length].repeat_interleave(2,dim=1).transpose(0,1)
        scores=q.transpose(0,1)@key.transpose(1,2)/(128**0.5)
        mask=torch.arange(length)[None,:] > torch.arange(length-tokens,length)[:,None]
        expected=(scores.masked_fill(mask,-torch.inf).softmax(-1)@val).transpose(0,1)
        torch.testing.assert_close(apply(10,[q,k,v],q.clone(),ints=(length,1)),expected,**tol)
        apply(10,[q,k,v],q,ints=(12,1),failure='length')
    apply(8,[x,x[:1]],x,failure='shapes')


# Above AUTO's Host-offload thresholds: exercise both automatic dispatch
# branches, including pooled pinned copies for larger noncontiguous tensors.
x=torch.randn(17,2048)[:,::2];gamma=torch.randn(1024)
expected=F.rms_norm(x,(1024,),gamma,eps=1e-6)
torch.testing.assert_close(apply(6,[x,gamma],x.clone(),reals=(1e-6,0)),expected,atol=4e-6,rtol=4e-5)
torch.testing.assert_close(apply(7,[x],x.clone()),F.silu(x),atol=4e-6,rtol=4e-5)
torch.testing.assert_close(apply(8,[x,x],x.clone()),x*x,atol=4e-6,rtol=4e-5)
q=torch.randn(32,16,128);k=torch.randn(35,8,256)[...,::2];v=torch.randn_like(k)
key=k[:32].repeat_interleave(2,dim=1).transpose(0,1)
val=v[:32].repeat_interleave(2,dim=1).transpose(0,1)
scores=q.transpose(0,1)@key.transpose(1,2)/(128**0.5)
mask=torch.arange(32)[None,:]>torch.arange(32)[:,None]
expected=(scores.masked_fill(mask,-torch.inf).softmax(-1)@val).transpose(0,1)
torch.testing.assert_close(apply(10,[q,k,v],q.clone(),ints=(32,1)),expected,atol=4e-6,rtol=4e-5)

with tempfile.TemporaryDirectory() as temporary:
    path=pathlib.Path(temporary)/'weight.f32';w=torch.randn(17,13)
    path.write_bytes(w.numpy().tobytes())
    h=packed(0,path=path,shape=w.shape);other=packed(0,path=path,shape=w.shape)
    assert h != other
    x=torch.randn(5,26)[:,::2];out=torch.empty(5,34)[:,::2]
    calls=api.runtime.contents.gemm_calls()
    packed(1,h,input=x,output=out);torch.testing.assert_close(out,F.linear(x,w),atol=3e-6,rtol=3e-5)
    assert api.runtime.contents.gemm_calls()==calls+on_gpu, 'explicit device dispatch'
    ids=torch.tensor([16,0,7]);gather=torch.empty(3,13)
    packed(2,h,input=ids,output=gather);torch.testing.assert_close(gather,w[ids],rtol=0,atol=0)
    packed(2,h,input=torch.tensor([0,-1,2]),output=gather,failure='index')
    packed(1,h,input=torch.ones(1,14),output=torch.full((1,17),-99.0),failure='shape')
    # Handles are thread owned and do not retain any borrowed request pointers.
    failures=[]
    def wrong_thread():
        try: packed(1,h,input=x,output=out,failure='handle')
        except BaseException as error: failures.append(error)
    thread=threading.Thread(target=wrong_thread);thread.start();thread.join();assert not failures,failures
    packed(4,h);packed(1,h,input=x,output=out,failure='handle')
    packed(1,other,input=x,output=out);torch.testing.assert_close(out,F.linear(x,w),atol=3e-6,rtol=3e-5)
    # Reuse scratch buckets across changing batch sizes and noncontiguous views.
    for batch in (1,7,1,3,12,2,1):
        sample=torch.randn(batch,26)[:,::2];target=torch.empty(batch,34)[:,::2]
        packed(1,other,input=sample,output=target)
        torch.testing.assert_close(target,F.linear(sample,w),atol=3e-6,rtol=3e-5)
    packed(4,other);packed(4,other,failure='handle')
    packed(0,path=path,shape=(18,13),failure='size')
    raw=torch.empty_like(w);packed(3,path=path,output=raw);torch.testing.assert_close(raw,w,rtol=0,atol=0)
print('PASS Transformer and packed-matrix oracle; device=',device)
