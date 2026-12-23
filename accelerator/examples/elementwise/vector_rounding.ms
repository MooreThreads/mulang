module vector_rounding;

import std.tensor as tensor;
from std.tensor import F32;
import std.math as math;
import std.io as io;
import std.string as str;
import std.process as process;

# g.layout 指定每块有 128 个元素，块内逻辑步长为 1。

@target=musa
def vector_ceil(x : gtensor[F32, global, [_] : [1]]) : Tensor[F32, _] {
    val out = g.zeros_like(x);
    val tile = g.layout([128] : [1]);
    val xt = x / tile;
    val ot = out / tile;
    ot[:] = g.ceilf(xt);

    return out;
}

@target=musa
def vector_floor(x : gtensor[F32, global, [_] : [1]]) : Tensor[F32, _] {
    val out = g.zeros_like(x);
    val tile = g.layout([128] : [1]);
    val xt = x / tile;
    val ot = out / tile;
    ot[:] = g.floorf(xt);

    return out;
}

@target=musa
def vector_trunc(x : gtensor[F32, global, [_] : [1]]) : Tensor[F32, _] {
    val out = g.zeros_like(x);
    val tile = g.layout([128] : [1]);
    val xt = x / tile;
    val ot = out / tile;
    ot[:] = g.truncf(xt);

    return out;
}

@target=musa
def vector_round(x : gtensor[F32, global, [_] : [1]]) : Tensor[F32, _] {
    val out = g.zeros_like(x);
    val tile = g.layout([128] : [1]);
    val xt = x / tile;
    val ot = out / tile;
    ot[:] = g.roundf(xt);

    return out;
}

@target=musa
def vector_copysign(x : gtensor[F32, global, [_] : [1]], y : gtensor[F32, global, [_] : [1]]) : Tensor[F32, _] {
    val out = g.zeros_like(x);
    val tile = g.layout([128] : [1]);
    val xt = x / tile;
    val yt = y / tile;
    val ot = out / tile;
    ot[:] = g.copysignf(xt, yt);

    return out;
}

def verify(name : String, actual : Tensor[F32, _], expected : Tensor[F32, _]) : Unit {
    val n = expected.shape()[0];
    var max_diff = 0.0;
    var passed = actual.shape()[0] == n;
    if (passed) {
        for (i in 0:n) {
            val a = cvtDouble(actual.get(i));
            val b = cvtDouble(expected.get(i));
            val diff = math.fabs(a - b);
            if (not math.isfinite(a) or not math.isfinite(b) or
                diff > 1.0e-5 * (1.0 + math.fabs(b))) {
                passed = false;
            }
            if (diff > max_diff) {
                max_diff = diff;
            }
        }
    }
    print(name);
    print(max_diff);
    if (passed) {
        print("PASS");
    } else {
        print("FAIL");
        process.exit(1);
    }
}

def main() : Unit {
    io.write_all("n = ");
    val s = str.trim(io.read_line());
    var n = 0;
    for (i in 0:str.length(s)) {
        val digit = str.byte_at(s, i) - 48;
        if (digit < 0 or digit > 9) {
            process.exit(1);
        }
        n = n * 10 + digit;
    }

    val x = tensor.zeros[F32, _]([n]);
    val y = tensor.zeros[F32, _]([n]);
    val expected = tensor.zeros[F32, _]([n]);

    for (i in 0:n) {
        x.set(i, cvtFloat(cvtDouble(i % 49) / 4.0 - 6.0));
        y.set(i, cvtFloat(cvtDouble(i % 17) / 8.0 - 1.0));
    }

    # ceil
    for (i in 0:n) {
        val xv = cvtDouble(x.get(i));
        expected.set(i, cvtFloat(math.ceil(xv)));
    }
    verify("ceil", vector_ceil(x), expected);

    # floor
    for (i in 0:n) {
        val xv = cvtDouble(x.get(i));
        expected.set(i, cvtFloat(math.floor(xv)));
    }
    verify("floor", vector_floor(x), expected);

    # trunc
    for (i in 0:n) {
        val xv = cvtDouble(x.get(i));
        expected.set(i, cvtFloat(math.trunc(xv)));
    }
    verify("trunc", vector_trunc(x), expected);

    # round
    for (i in 0:n) {
        val xv = cvtDouble(x.get(i));
        expected.set(i, cvtFloat(math.round(xv)));
    }
    verify("round", vector_round(x), expected);

    # copysign
    for (i in 0:n) {
        val xv = cvtDouble(x.get(i));
        val yv = cvtDouble(y.get(i));
        expected.set(i, cvtFloat(math.copysign(xv, yv)));
    }
    verify("copysign", vector_copysign(x, y), expected);
}

main();
