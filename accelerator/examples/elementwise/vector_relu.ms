module vector_relu;

from std.tensor import F32;

@target=musa
def vector_relu(
    x : gtensor[F32, global, [_] : [1]],
) : Tensor[F32, _] {
    val out = g.zeros_like(x);
    val n = g.size(x);
    val T = 128;

    g.launch_config(grid = g.ceildiv(n, T), block = 128);

    val tile = g.layout([T] : [1]);
    val xt = x / tile;
    val ot = out / tile;

    val a : gtensor[F32, register, [[T, _]] : [[1, T]]] = xt;
    ot[:] = g.fmaxf(a, 0.0);

    return out;
}
