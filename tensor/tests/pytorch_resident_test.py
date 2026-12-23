"""Resident tensor region oracle: one operator library, CPU and MUSA storage."""
import ctypes as c
import importlib.util
from pathlib import Path
import sys
import tempfile
import threading
if importlib.util.find_spec('torch') is None: sys.exit(77)
import torch
import torch.nn.functional as F
torch.set_num_threads(1)
class View(c.Structure):
    _fields_=[('dtype',c.c_uint32),('rank',c.c_uint32),('dims',c.POINTER(c.c_int64)),('strides',c.POINTER(c.c_int64)),('offset',c.c_uint64),('elements',c.c_uint64),('data',c.c_void_p)]
class Request(c.Structure):
    _fields_=[('size',c.c_uint32),('op',c.c_uint32),('device',c.c_uint32),('index',c.c_int32),('arena',c.c_uint64),('inputs',c.c_uint64*3),('weight',c.c_uint64),('host',c.POINTER(View)),('rank',c.c_uint32),('shape',c.POINTER(c.c_int64)),('ints',c.c_int64*2),('reals',c.c_double*2)]
class Stats(c.Structure):
    _fields_=[('size',c.c_uint32)]+[(name,c.c_uint64) for name in ['uploaded','downloaded','copied','waits','active','peak']]
class Resident(c.Structure):
    _fields_=[('size',c.c_uint32),('execute',c.CFUNCTYPE(c.c_uint32,c.POINTER(Request),c.POINTER(c.c_int64),c.c_void_p)),('stats',c.CFUNCTYPE(c.c_uint32,c.c_uint64,c.POINTER(Stats),c.c_void_p))]
class PackedRequest(c.Structure):
    _fields_=[('size',c.c_uint32),('op',c.c_uint32),('device',c.c_uint32),('index',c.c_int32),('handle',c.c_uint64),('path',c.c_char_p),('length',c.c_uint64),('rows',c.c_int64),('cols',c.c_int64),('input',c.POINTER(View)),('output',c.POINTER(View))]
class Packed(c.Structure):
    _fields_=[('size',c.c_uint32),('execute',c.CFUNCTYPE(c.c_uint32,c.POINTER(PackedRequest),c.POINTER(c.c_uint64),c.c_void_p))]
class Backend(c.Structure):
    _fields_=[('version',c.c_uint32),('size',c.c_uint32),('name',c.c_char_p),('caps',c.c_uint64),('layout',c.c_void_p),('execute',c.c_void_p),('info',c.c_void_p),('release',c.c_void_p),('checkpoint',c.c_void_p),('apply',c.c_void_p),('runtime',c.c_void_p),('packed',c.POINTER(Packed)),('resident',c.POINTER(Resident))]
lib=c.CDLL(sys.argv[1]);lib.mulang_tensor_backend_v1.restype=c.POINTER(Backend)
backend=lib.mulang_tensor_backend_v1().contents;assert backend.size>=c.sizeof(Backend)
api=backend.resident.contents;device=2 if '--gpu' in sys.argv else 1

def view(t):
    dims=(c.c_int64*t.ndim)(*t.shape);steps=(c.c_int64*t.ndim)(*t.stride())
    result=View({torch.float32:0,torch.float64:1,torch.int64:2}[t.dtype],t.ndim,dims,steps,t.storage_offset(),t.untyped_storage().nbytes()//t.element_size(),t.untyped_storage().data_ptr())
    result.keepalive=(t,dims,steps);return result

def call(op,arena=0,inputs=(),weight=0,host=None,shape=(),ints=(0,0),reals=(0,0),failure=None):
    v=view(host) if host is not None else None;dims=(c.c_int64*len(shape))(*shape)
    handles=(c.c_uint64*3)(*inputs)
    request=Request(c.sizeof(Request),op,device,0,arena,handles,weight,c.pointer(v) if v else None,len(shape),dims,ints,reals)
    result=c.c_int64();error=c.create_string_buffer(512);before=host.clone() if host is not None else None
    status=api.execute(c.byref(request),c.byref(result),error)
    if failure:
        assert status and failure in error.value.decode(),(op,status,error.value)
        if host is not None: torch.testing.assert_close(host,before,rtol=0,atol=0,equal_nan=True)
    else: assert not status,(op,status,error.value)
    return result.value

def stats(arena):
    value=Stats();value.size=c.sizeof(value);error=c.create_string_buffer(512)
    assert api.stats(arena,c.byref(value),error)==0,error.value
    return value

def upload(arena,t):return call(2,arena,host=t)
def download(arena,handle,shape):
    output=torch.empty(shape);call(3,arena,[handle],host=output);return output

torch.manual_seed(1118)
try: model=call(0,ints=(1,0))
except AssertionError as error:
    details=error.args[0] if error.args else ()
    if device==2 and isinstance(details,tuple) and len(details)>1 and details[1]==2:print('SKIP resident GPU backend unavailable');sys.exit(77)
    raise
assert call(18,model)==device
region=call(0)
empty=call(4,region,shape=(0,3),ints=(1,0))
assert download(region,empty,(0,3)).numel()==0
call(16,region,[empty],failure='nonempty')
call(2,region,host=torch.ones(2,dtype=torch.float64),failure='F32')
x=torch.randn(3,16)[:,::2];xid=upload(region,x);gamma=torch.randn(8);gid=upload(model,gamma)
y=call(9,region,[xid,gid],reals=(1e-6,0));expected=F.rms_norm(x,(8,),gamma,eps=1e-6)
torch.testing.assert_close(download(region,y,x.shape),expected,atol=3e-6,rtol=4e-5)
si=call(10,region,[xid]);mul=call(11,region,[si,xid]);add=call(12,region,[mul,y])
torch.testing.assert_close(download(region,add,x.shape),F.silu(x)*x+expected,atol=3e-6,rtol=4e-5)
shaped=call(5,region,[xid],shape=(3,2,4));rotated=call(13,region,[shaped],ints=(5,0),reals=(1e6,0))
angles=torch.arange(5,8,dtype=torch.float32)[:,None]/(1e6**(torch.arange(0,4,2,dtype=torch.float32)/4));cos=angles.cos()[:,None,:];sin=angles.sin()[:,None,:]
a,b=x.reshape(3,2,4).chunk(2,-1);expected=torch.cat((a*cos-b*sin,b*cos+a*sin),-1)
torch.testing.assert_close(download(region,rotated,(3,2,4)),expected,atol=3e-6,rtol=4e-5)
# A view in a different region keeps shared storage alive after its owner closes.
other=call(0);kept=call(20,other,[xid]);shared=call(5,other,[xid],shape=(6,4));call(1,region)
torch.testing.assert_close(download(other,kept,x.shape),x,rtol=0,atol=0)
torch.testing.assert_close(download(other,shared,(6,4)),x.reshape(6,4),rtol=0,atol=0)
call(3,other,[xid],host=torch.full((3,8),-99.),failure='handle')
call(1,other);call(1,other,failure='region')
region=call(0)
# Persistent, token-major K/V; append and causal offset decisions stay in caller.
k=torch.zeros(9,2,128);v=torch.zeros_like(k);chunk=torch.randn(3,2,128);newv=torch.randn_like(chunk)
k[2:5]=chunk;v[2:5]=newv
kid=call(4,model,shape=k.shape,ints=(1,0));vid=call(4,model,shape=v.shape,ints=(1,0))
call(14,region,[upload(region,chunk),kid],ints=(2,0));call(14,region,[upload(region,newv),vid],ints=(2,0))
q=torch.randn(3,4,128);qid=upload(region,q)
keys=k[:5].repeat_interleave(2,1).transpose(0,1);values=v[:5].repeat_interleave(2,1).transpose(0,1)
scores=q.transpose(0,1)@keys.transpose(1,2)/(128**.5);mask=torch.arange(5)[None,:]>torch.arange(2,5)[:,None]
expected=(scores.masked_fill(mask,-torch.inf).softmax(-1)@values).transpose(0,1)
call(17,region);before=stats(model)
attention=call(15,region,[qid,kid,vid],ints=(5,1));submitted=stats(model)
assert submitted.uploaded==before.uploaded and submitted.downloaded==before.downloaded
if device==2:assert submitted.waits==before.waits,'resident operator synchronized prematurely'
index=call(16,region,[attention]);assert index==int(expected.reshape(-1).argmax())
after=stats(model)
if device==2:assert after.downloaded-before.downloaded==8 and after.waits-before.waits==1
torch.testing.assert_close(download(region,attention,q.shape),expected,atol=4e-6,rtol=4e-5)
call(15,region,[qid,kid,vid],ints=(10,1),failure='length')
call(14,region,[qid,kid],ints=(8,0),failure='shape')
# Overlapping view copy is staged entirely on the selected device.
base=torch.arange(12,dtype=torch.float32).reshape(6,2);baseid=upload(region,base)
source=call(6,region,[baseid],ints=(0,4));call(14,region,[source,baseid],ints=(1,0));base[1:5]=base[:4].clone()
torch.testing.assert_close(download(region,baseid,base.shape),base,rtol=0,atol=0)
for values in [torch.full((70001,),-torch.inf),torch.tensor([1.,5.,5.,-1.]),torch.tensor([1.,float('nan'),float('nan'),2.])]:
    handle=upload(region,values);assert call(16,region,[handle])==int(values.argmax())
# Native resident regions are synchronized across threads. VM capability checks
# enforce ownership above this C ABI; closing still invalidates region handles.
errors=[]
def cross_thread():
    try:
        assert call(16,region,[baseid])==int(base.reshape(-1).argmax())
        worker_region=call(0)
        try:
            retained=call(20,worker_region,[baseid])
            torch.testing.assert_close(download(worker_region,retained,base.shape),base,rtol=0,atol=0)
        finally:call(1,worker_region)
    except BaseException as error:errors.append(error)
thread=threading.Thread(target=cross_thread);thread.start();thread.join();assert not errors,errors
call(1,region)
call(16,region,[baseid],failure='region')
with tempfile.TemporaryDirectory() as directory:
    path=Path(directory)/'w.f32';w=torch.randn(17,8);path.write_bytes(w.numpy().tobytes());encoded=str(path).encode()
    req=PackedRequest(c.sizeof(PackedRequest),0,device,0,0,encoded,len(encoded),17,8,None,None);weight=c.c_uint64();error=c.create_string_buffer(512)
    assert backend.packed.contents.execute(c.byref(req),c.byref(weight),error)==0,error.value
    region=call(0)
    for batch in (1,5,1):
        data=torch.randn(batch,8);out=call(7,region,[upload(region,data)],weight=weight.value)
        torch.testing.assert_close(download(region,out,(batch,17)),F.linear(data,w),atol=3e-6,rtol=4e-5)
    ids=torch.tensor([0,16,3]);out=call(8,region,weight=weight.value,host=ids)
    torch.testing.assert_close(download(region,out,(3,8)),w[ids],rtol=0,atol=0)
    call(8,region,weight=weight.value,host=torch.tensor([-1]),failure='index')
    call(1,region);req.op=4;req.handle=weight.value;assert backend.packed.contents.execute(c.byref(req),c.byref(weight),error)==0,error.value
# CNN operators: NCHW/OIHW convolution, resident [out,in] affine and activations.
region=call(0)
for batch,channels,outputs,kernel,padding in [(1,3,5,3,1),(2,2,4,5,2),(1,192,192,3,1),(1,192,4,1,0)]:
    x=torch.randn(batch,channels,10,18)[...,::2];w=torch.randn(outputs,channels,kernel,kernel)*.1;b=torch.randn(outputs)*.1
    xid=upload(region,x);wid=upload(region,w);bid=upload(region,b)
    call(17,region);before=stats(model)
    out=call(21,region,[xid,wid,bid],ints=(padding,0));activated=call(23,region,[out]);after=stats(model)
    if device==2:assert after.waits==before.waits and after.uploaded==before.uploaded and after.downloaded==before.downloaded
    expected=F.conv2d(x,w,b,padding=padding)
    torch.testing.assert_close(download(region,out,expected.shape),expected,atol=2e-5,rtol=3e-4)
    torch.testing.assert_close(download(region,activated,expected.shape),expected.relu(),atol=2e-5,rtol=3e-4)
    if batch==2:
        sliced=call(6,region,[xid],ints=(1,1));out=call(21,region,[sliced,wid,bid],ints=(padding,0))
        torch.testing.assert_close(download(region,out,expected[1:].shape),expected[1:],atol=2e-5,rtol=3e-4)
    call(21,region,[xid,wid,bid],ints=(-1,0),failure='padding')
    call(21,region,[xid,wid,upload(region,torch.ones(outputs+1))],ints=(padding,0),failure='channels')
for batch in (1,3):
    x=torch.randn(batch,8);w=torch.randn(8,17).T;b=torch.randn(17)
    out=call(22,region,[upload(region,x),upload(region,w),upload(region,b)])
    torch.testing.assert_close(download(region,out,(batch,17)),F.linear(x,w,b),atol=4e-6,rtol=4e-5)
    y=call(24,region,[out]);torch.testing.assert_close(download(region,y,(batch,17)),F.linear(x,w,b).tanh(),atol=4e-6,rtol=4e-5)
    probs=call(25,region,[out]);torch.testing.assert_close(download(region,probs,(batch,17)),F.linear(x,w,b).softmax(1),atol=4e-6,rtol=4e-5)
    call(22,region,[upload(region,x),upload(region,torch.ones(17,7)),upload(region,b)],failure='affine')
for shape in [(1,16),(3,16),(1,8,6,4),(2,8,10,9)]:
    data=torch.randn(shape);channels=shape[1]
    gamma=torch.randn(channels);beta=torch.randn(channels);mean=torch.randn(channels);variance=torch.rand(channels)+.2
    packed=torch.stack([gamma,beta,mean,variance]);data_id=upload(region,data);stats_id=upload(region,packed)
    out=call(26,region,[data_id,stats_id],reals=(1e-5,0))
    expected=F.batch_norm(data,mean,variance,gamma,beta,training=False,eps=1e-5)
    torch.testing.assert_close(download(region,out,shape),expected,atol=4e-6,rtol=4e-5)
    call(26,region,[data_id,stats_id],reals=(-1e-5,0),failure='batch_norm')
    call(26,region,[data_id,upload(region,torch.ones(3,channels))],reals=(1e-5,0),failure='batch_norm')
large=torch.tensor([[10000.,9999.,-10000.],[-10000.,0.,10000.]])
probs=call(25,region,[upload(region,large)]);torch.testing.assert_close(download(region,probs,large.shape),large.softmax(1),atol=1e-6,rtol=1e-6)
call(25,region,[upload(region,torch.ones(2,3,4))],failure='softmax')
empty=call(21,region,[upload(region,torch.ones(0,3,4,5)),upload(region,torch.ones(2,3,3,3)),upload(region,torch.ones(2))],ints=(1,0))
assert download(region,empty,(0,2,4,5)).numel()==0
call(1,region)
if device==2:assert stats(model).active==(gamma.numel()+k.numel()+v.numel())*4, "temporary region leaked storage"
call(1,model)
print('PASS resident CPU/GPU operators, cache views, async transfers, ownership and scalar readback; device=',device)
