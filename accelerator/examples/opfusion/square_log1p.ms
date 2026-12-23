module square_log1p;

from std.tensor import F32;
import std.math as math;
import fusion_bench as bench;

@target=musa
def square(x : gtensor[F32, global, [_] : [1]]) : Tensor[F32, _] {
    val out = g.zeros_like(x);
    val T = 128;
    val xt = x / T;
    val ot = out / T;
    val tile_x : gtensor[F32, register, [[T, _]] : [[1, T]]] = xt;
    ot[:] = tile_x * tile_x;
    return out;
}

@target=musa
def log_one_plus(x : gtensor[F32, global, [_] : [1]]) : Tensor[F32, _] {
    val out = g.zeros_like(x);
    val T = 128;
    val xt = x / T;
    val ot = out / T;
    val tile_x : gtensor[F32, register, [[T, _]] : [[1, T]]] = xt;
    ot[:] = g.log1pf(tile_x);
    return out;
}

@target=musa
def manual_square_log1p(x : gtensor[F32, global, [_] : [1]]) : Tensor[F32, _] {
    val out = g.zeros_like(x);
    val T = 128;
    val xt = x / T;
    val ot = out / T;
    val tile_x : gtensor[F32, register, [[T, _]] : [[1, T]]] = xt;
    val temp = tile_x * tile_x;
    ot[:] = g.log1pf(temp);
    return out;
}

def separate(x : Tensor[F32, _]) : Tensor[F32, _] {
    return log_one_plus(square(x));
}

def automatic(x : Tensor[F32, _]) : Tensor[F32, _] {
    val fused_square_log1p = square >> log_one_plus;
    return fused_square_log1p(x);
}

def manual(x : Tensor[F32, _]) : Tensor[F32, _] {
    return manual_square_log1p(x);
}

def reference(value : Double) : Double {
    return math.log1p(value * value);
}

bench.run("square_log1p", separate, manual, automatic, reference);
