module affine_square;

from std.tensor import F32;
import fusion_bench as bench;

@target=musa
def affine(x : gtensor[F32, global, [_] : [1]]) : Tensor[F32, _] {
    val out = g.zeros_like(x);
    val T = 128;
    val xt = x / T;
    val ot = out / T;
    val tile_x : gtensor[F32, register, [[T, _]] : [[1, T]]] = xt;
    ot[:] = tile_x * 1.5 - 0.25;
    return out;
}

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
def manual_affine_square(x : gtensor[F32, global, [_] : [1]]) : Tensor[F32, _] {
    val out = g.zeros_like(x);
    val T = 128;
    val xt = x / T;
    val ot = out / T;
    val tile_x : gtensor[F32, register, [[T, _]] : [[1, T]]] = xt;
    val temp = tile_x * 1.5 - 0.25;
    ot[:] = temp * temp;
    return out;
}

def separate(x : Tensor[F32, _]) : Tensor[F32, _] {
    return square(affine(x));
}

def automatic(x : Tensor[F32, _]) : Tensor[F32, _] {
    val fused_affine_square = affine >> square;
    return fused_affine_square(x);
}

def manual(x : Tensor[F32, _]) : Tensor[F32, _] {
    return manual_affine_square(x);
}

def reference(value : Double) : Double {
    val temp = value * 1.5 - 0.25;
    return temp * temp;
}

bench.run("affine_square", separate, manual, automatic, reference);
