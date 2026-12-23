module sin_relu;

from std.tensor import F32;
import std.math as math;
import fusion_bench as bench;

@target=musa
def wave(x : gtensor[F32, global, [_] : [1]]) : Tensor[F32, _] {
    val out = g.zeros_like(x);
    val T = 128;
    val xt = x / T;
    val ot = out / T;
    val tile_x : gtensor[F32, register, [[T, _]] : [[1, T]]] = xt;
    ot[:] = g.sinf(tile_x);
    return out;
}

@target=musa
def positive(x : gtensor[F32, global, [_] : [1]]) : Tensor[F32, _] {
    val out = g.zeros_like(x);
    val T = 128;
    val xt = x / T;
    val ot = out / T;
    val tile_x : gtensor[F32, register, [[T, _]] : [[1, T]]] = xt;
    ot[:] = tile_x if tile_x > 0.0 else 0.0;
    return out;
}

@target=musa
def manual_sin_relu(x : gtensor[F32, global, [_] : [1]]) : Tensor[F32, _] {
    val out = g.zeros_like(x);
    val T = 128;
    val xt = x / T;
    val ot = out / T;
    val tile_x : gtensor[F32, register, [[T, _]] : [[1, T]]] = xt;
    val temp = g.sinf(tile_x);
    ot[:] = temp if temp > 0.0 else 0.0;
    return out;
}

def separate(x : Tensor[F32, _]) : Tensor[F32, _] {
    return positive(wave(x));
}

def automatic(x : Tensor[F32, _]) : Tensor[F32, _] {
    val fused_sin_relu = wave >> positive;
    return fused_sin_relu(x);
}

def manual(x : Tensor[F32, _]) : Tensor[F32, _] {
    return manual_sin_relu(x);
}

def reference(value : Double) : Double {
    val temp = math.sin(value);
    return temp if temp > 0.0 else 0.0;
}

bench.run("sin_relu", separate, manual, automatic, reference);
