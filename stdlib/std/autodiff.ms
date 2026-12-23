module std.autodiff;
from std.tensor import F32, F64;

# Runtime-owned scope capabilities. Their empty source declarations expose only
# nominal types; ordinary source constructors are rejected by the VM.
export record Tape {}
record Graph {}
export record Recording[T] { graph : Graph, value : T }

# Signatures, including dtype bounds and exact gradient shapes, are checked by
# ordinary generic inference. Only their execution uses the AD runtime opcode.
export extern def record[D : F32 | F64, Shape : Int...](body : Tape -> Tensor[D,Shape...]) : Recording[Tensor[D,Shape...]];
export extern def watch[D : F32 | F64, Shape : Int...](tape : Tape, value : Tensor[D,Shape...]) : Unit;
export extern def backward[D : F32 | F64](pass : Recording[Tensor[D]]) : Unit;
export extern def backward_with[D : F32 | F64, Shape : Int...](pass : Recording[Tensor[D,Shape...]], seed : Tensor[D,Shape...]) : Unit;
export extern def grad[T, D : F32 | F64, Shape : Int...](pass : Recording[T], value : Tensor[D,Shape...]) : Tensor[D,Shape...];
export extern def has_grad[T, D : F32 | F64, Shape : Int...](pass : Recording[T], value : Tensor[D,Shape...]) : Bool;
export extern def close[T](pass : Recording[T]) : Unit;
export extern def stop_gradient[D : F32 | F64, Shape : Int...](value : Tensor[D,Shape...]) : Tensor[D,Shape...];
