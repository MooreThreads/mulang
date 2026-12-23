module dsae_showcase;

from std.tensor import F32;
import std.tensor as tensor;

# DSAE 综合示例
#
# 设备侧实参中的表达式会进入调用点专用的 CSIR 图：
#   add(x / T, y / T)  设备侧分块
#   square(x + y)       设备侧逐元素计算
#   identity(x + 3)     设备侧标量广播
#   square(shift(x))    两个普通设备调用，保持两个 launch

@target=musa
def add(
    x : gtensor[F32, global, [_] : [1]],
    y : gtensor[F32, global, [_] : [1]],
) : Tensor[F32, _] {
    val out = g.zeros_like(x);
    out[:] = x + y;
    return out;
}

@target=musa
def shift(
    x : gtensor[F32, global, [_] : [1]],
) : Tensor[F32, _] {
    val out = g.zeros_like(x);
    out[:] = x + 1.0;
    return out;
}

@target=musa
def square(
    x : gtensor[F32, global, [_] : [1]],
) : Tensor[F32, _] {
    val out = g.zeros_like(x);
    out[:] = x * x;
    return out;
}

@target=musa
def identity(
    x : gtensor[F32, global, [_] : [1]],
) : Tensor[F32, _] {
    return x;
}

def main() : Unit {
    val n = 257;
    val T = 64;
    val x = tensor.zeros[F32, _]([n]);
    val y = tensor.zeros[F32, _]([n]);

    val tiled = add(x / T, y / T);
    val computed = square(x + y);
    val broadcast = identity(x + 3);
    val nested = square(shift(x));

    print(tiled.shape()[0]);
    print(computed.shape()[0]);
    print(broadcast.shape()[0]);
    print(nested.shape()[0]);
}

main();
