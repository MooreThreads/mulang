module vector_arithmetic;

import std.tensor as tensor;
from std.tensor import F32;
import std.math as math;
import std.io as io;
import std.string as str;
import std.process as process;

# 整数 T 将张量按连续的 128 个元素分块。

@target=musa
def vector_add(x : gtensor[F32, global, [_] : [1]], y : gtensor[F32, global, [_] : [1]]) : Tensor[F32, _] {
    val out = g.zeros_like(x);
    val T = 128;

    val xt = x / T;
    val yt = y / T;
    val ot = out / T;

    val a : gtensor[F32, register, [[T, _]] : [[1, T]]] = xt;
    val b : gtensor[F32, register, [[T, _]] : [[1, T]]] = yt;
    ot[:] = a + b;

    return out;
}

@target=musa
def vector_sub(x : gtensor[F32, global, [_] : [1]], y : gtensor[F32, global, [_] : [1]]) : Tensor[F32, _] {
    val out = g.zeros_like(x);
    val T = 128;

    val xt = x / T;
    val yt = y / T;
    val ot = out / T;
    ot[:] = xt - yt;

    return out;
}

@target=musa
def vector_mul(x : gtensor[F32, global, [_] : [1]], y : gtensor[F32, global, [_] : [1]]) : Tensor[F32, _] {
    val out = g.zeros_like(x);
    val T = 128;

    val xt = x / T;
    val yt = y / T;
    val ot = out / T;
    ot[:] = xt * yt;

    return out;
}

@target=musa
def vector_div(x : gtensor[F32, global, [_] : [1]], y : gtensor[F32, global, [_] : [1]]) : Tensor[F32, _] {
    val out = g.zeros_like(x);
    val T = 128;

    val xt = x / T;
    val yt = y / T;
    val ot = out / T;
    ot[:] = xt / yt;

    return out;
}

@target=musa
def vector_neg(x : gtensor[F32, global, [_] : [1]]) : Tensor[F32, _] {
    val out = g.zeros_like(x);
    val T = 128;

    val xt = x / T;
    val ot = out / T;
    ot[:] = -xt;

    return out;
}

@target=musa
def vector_square(x : gtensor[F32, global, [_] : [1]]) : Tensor[F32, _] {
    val out = g.zeros_like(x);
    val T = 128;

    val xt = x / T;
    val ot = out / T;
    ot[:] = xt * xt;

    return out;
}

@target=musa
def vector_reciprocal(x : gtensor[F32, global, [_] : [1]]) : Tensor[F32, _] {
    val out = g.zeros_like(x);
    val T = 128;

    val xt = x / T;
    val ot = out / T;
    ot[:] = 1.0 / xt;

    return out;
}

@target=musa
def vector_abs(x : gtensor[F32, global, [_] : [1]]) : Tensor[F32, _] {
    val out = g.zeros_like(x);
    val T = 128;

    val xt = x / T;
    val ot = out / T;
    ot[:] = g.fabsf(xt);

    return out;
}

@target=musa
def vector_fmod(x : gtensor[F32, global, [_] : [1]], y : gtensor[F32, global, [_] : [1]]) : Tensor[F32, _] {
    val out = g.zeros_like(x);
    val T = 128;

    val xt = x / T;
    val yt = y / T;
    val ot = out / T;
    ot[:] = g.fmodf(xt, yt);

    return out;
}

@target=musa
def vector_fma(x : gtensor[F32, global, [_] : [1]], y : gtensor[F32, global, [_] : [1]], z : gtensor[F32, global, [_] : [1]]) : Tensor[F32, _] {
    val out = g.zeros_like(x);
    val T = 128;

    val xt = x / T;
    val yt = y / T;
    val zt = z / T;
    val ot = out / T;
    ot[:] = g.fmaf(xt, yt, zt);

    return out;
}

@target=musa
def vector_lerp(x : gtensor[F32, global, [_] : [1]], y : gtensor[F32, global, [_] : [1]], z : gtensor[F32, global, [_] : [1]]) : Tensor[F32, _] {
    val out = g.zeros_like(x);
    val T = 128;

    val xt = x / T;
    val yt = y / T;
    val zt = z / T;
    val ot = out / T;
    ot[:] = xt + zt * (yt - xt);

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
    val z = tensor.zeros[F32, _]([n]);
    val expected = tensor.zeros[F32, _]([n]);

    for (i in 0:n) {
        x.set(i, cvtFloat(cvtDouble(i % 33) / 16.0 - 1.0));
        y.set(i, cvtFloat(cvtDouble(i % 17) / 8.0 + 0.5));
        z.set(i, cvtFloat(cvtDouble(i % 9) / 8.0));
    }

    # add
    for (i in 0:n) {
        val xv = cvtDouble(x.get(i));
        val yv = cvtDouble(y.get(i));
        expected.set(i, cvtFloat(xv + yv));
    }
    verify("add", vector_add(x, y), expected);

    # sub
    for (i in 0:n) {
        val xv = cvtDouble(x.get(i));
        val yv = cvtDouble(y.get(i));
        expected.set(i, cvtFloat(xv - yv));
    }
    verify("sub", vector_sub(x, y), expected);

    # mul
    for (i in 0:n) {
        val xv = cvtDouble(x.get(i));
        val yv = cvtDouble(y.get(i));
        expected.set(i, cvtFloat(xv * yv));
    }
    verify("mul", vector_mul(x, y), expected);

    # div
    for (i in 0:n) {
        val xv = cvtDouble(x.get(i));
        val yv = cvtDouble(y.get(i));
        expected.set(i, cvtFloat(xv / yv));
    }
    verify("div", vector_div(x, y), expected);

    # neg
    for (i in 0:n) {
        val xv = cvtDouble(x.get(i));
        expected.set(i, cvtFloat(-xv));
    }
    verify("neg", vector_neg(x), expected);

    # square
    for (i in 0:n) {
        val xv = cvtDouble(x.get(i));
        expected.set(i, cvtFloat(xv * xv));
    }
    verify("square", vector_square(x), expected);

    # reciprocal
    for (i in 0:n) {
        val xv = cvtDouble(y.get(i));
        expected.set(i, cvtFloat(1.0 / xv));
    }
    verify("reciprocal", vector_reciprocal(y), expected);

    # abs
    for (i in 0:n) {
        val xv = cvtDouble(x.get(i));
        expected.set(i, cvtFloat(math.fabs(xv)));
    }
    verify("abs", vector_abs(x), expected);

    # fmod
    for (i in 0:n) {
        val xv = cvtDouble(x.get(i));
        val yv = cvtDouble(y.get(i));
        expected.set(i, cvtFloat(math.fmod(xv, yv)));
    }
    verify("fmod", vector_fmod(x, y), expected);

    # fma
    for (i in 0:n) {
        val xv = cvtDouble(x.get(i));
        val yv = cvtDouble(y.get(i));
        val zv = cvtDouble(z.get(i));
        expected.set(i, cvtFloat(xv * yv + zv));
    }
    verify("fma", vector_fma(x, y, z), expected);

    # lerp
    for (i in 0:n) {
        val xv = cvtDouble(x.get(i));
        val yv = cvtDouble(y.get(i));
        val zv = cvtDouble(z.get(i));
        expected.set(i, cvtFloat(xv + zv * (yv - xv)));
    }
    verify("lerp", vector_lerp(x, y, z), expected);
}

main();
