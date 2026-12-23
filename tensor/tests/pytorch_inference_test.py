"""CPU inference kernel oracle and failure atomicity through the public C ABI."""
import ctypes as c
import sys
import importlib.util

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

Apply = c.CFUNCTYPE(c.c_uint32, c.POINTER(Request), c.c_void_p)
class Backend(c.Structure):
    _fields_ = [('version', c.c_uint32), ('size', c.c_uint32), ('name', c.c_char_p),
                ('caps', c.c_uint64), ('layout', c.c_void_p), ('execute', c.c_void_p),
                ('info', c.c_void_p), ('release', c.c_void_p), ('checkpoint', c.c_void_p), ('apply', Apply), ('runtime', c.c_void_p)]

lib = c.CDLL(sys.argv[1])
lib.mulang_tensor_backend_v1.restype = c.POINTER(Backend)
api = lib.mulang_tensor_backend_v1().contents
assert api.size >= c.sizeof(Backend)
use_gpu = '--gpu' in sys.argv[2:]
if use_gpu:
    class Runtime(c.Structure):
        _fields_ = [('size', c.c_uint32), ('count', c.CFUNCTYPE(c.c_int32))]
    runtime = c.cast(api.runtime, c.POINTER(Runtime)).contents
    if runtime.count() == 0:
        print('SKIP: no MUSA/muBLAS device')
        sys.exit(77)


def view(tensor):
    dims = (c.c_int64 * tensor.ndim)(*tensor.shape)
    steps = (c.c_int64 * tensor.ndim)(*tensor.stride())
    v = View(0 if tensor.dtype == torch.float32 else 1, tensor.ndim, dims, steps,
             tensor.storage_offset(), tensor.untyped_storage().nbytes() // tensor.element_size(),
             tensor.untyped_storage().data_ptr())
    v.keepalive = (tensor, dims, steps)
    return v

def apply(op, inputs, output, pad=0, eps=1e-5, failure=None, device=1):
    views = (View * len(inputs))(*(view(t) for t in inputs))
    request = Request(c.sizeof(Request), op, device, 0, len(inputs), views, view(output), (pad, 0), (eps, 0))
    before = output.clone()
    error = c.create_string_buffer(512)
    status = api.apply(c.byref(request), error)
    if failure:
        assert status and failure in error.value.decode(), (status, error.value)
        torch.testing.assert_close(output, before, rtol=0, atol=0, equal_nan=True)
    else:
        assert status == 0, error.value
    return output

torch.manual_seed(301)
for dtype in (torch.float32, torch.float64):
    tol = dict(rtol=3e-5, atol=3e-6) if dtype == torch.float32 else dict(rtol=1e-12, atol=1e-12)
    for pad in (0, 1, 2):
        # Input/weight/output with offsets and noncontiguous strides.
        x = torch.randn(2, 3, 7, 8, dtype=dtype)[:, :, 1:6, :].transpose(2, 3)
        w = torch.randn(4, 3, 3, 3, dtype=dtype).transpose(2, 3)
        b = torch.randn(8, dtype=dtype)[::2]
        expected = F.conv2d(x, w, b, padding=pad)
        y = torch.full_like(expected.transpose(2, 3), -99).transpose(2, 3)
        torch.testing.assert_close(apply(0, [x, w, b], y, pad=pad), expected, **tol)
        if use_gpu:
            torch.testing.assert_close(apply(0, [x, w, b], y, pad=pad, device=2), expected, **tol)
    for dims in ((2, 3), (2, 3, 4, 5)):
        x = torch.randn(*dims, dtype=dtype)
        weight, bias, mean = (torch.randn(3, dtype=dtype) for _ in range(3))
        var = torch.rand(3, dtype=dtype)
        expected = F.batch_norm(x, mean, var, weight, bias, training=False)
        torch.testing.assert_close(apply(1, [x, weight, bias, mean, var], x.clone()), expected, **tol)
        # Aliased input/output and staging on invalid last variance.
        alias = x.clone()
        torch.testing.assert_close(apply(1, [alias, weight, bias, mean, var], alias), expected, **tol)
        var[-1] = -1
        apply(1, [x, weight, bias, mean, var], x, failure='variance')
        var[-1] = 0
        apply(1, [x, weight, bias, mean, var], x, eps=0, failure='epsilon')
    x = torch.randn(7, 5, dtype=dtype).T
    for op, function in ((2, F.relu), (3, torch.tanh), (4, lambda a: F.log_softmax(a, dim=1))):
        expected = function(x)
        torch.testing.assert_close(apply(op, [x], x.clone()), expected, **tol)
    apply(2, [x], torch.empty(1, dtype=dtype), failure='shape')
    apply(99, [x], x, failure='operation')
    apply(2, [x], x, device=2, failure='GPU')
    apply(0, [torch.empty(0, 3, 4, 4, dtype=dtype), torch.ones(2, 3, 3, 3, dtype=dtype), torch.ones(2, dtype=dtype)],
          torch.empty(0, 2, 2, 2, dtype=dtype))
    apply(2, [torch.empty(0, 3, dtype=dtype)], torch.empty(0, 3, dtype=dtype))
print('PASS inference F32/F64, strided views, aliasing, empty tensors and atomic failures' + ('; real muBLAS convolution matches PyTorch' if use_gpu else ''))
