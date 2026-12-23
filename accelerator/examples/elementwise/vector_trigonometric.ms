module vector_trigonometric;

import std.tensor as tensor;
from std.tensor import F32;
import std.math as math;
import std.io as io;
import std.string as str;
import std.process as process;

# 整数 T 将张量按连续的 128 个元素分块。

@target=musa
def vector_sin(x : gtensor[F32, global, [_] : [1]]) : Tensor[F32, _] {
    val out = g.zeros_like(x);
    val n = g.size(x);
    val T = 128;

    g.launch_config(grid = g.ceildiv(n, T), block = 128);

    val xt = x / T;
    val ot = out / T;
    ot[:] = g.sinf(xt);

    return out;
}

@target=musa
def vector_cos(x : gtensor[F32, global, [_] : [1]]) : Tensor[F32, _] {
    val out = g.zeros_like(x);
    val n = g.size(x);
    val T = 128;

    g.launch_config(grid = g.ceildiv(n, T), block = 128);

    val xt = x / T;
    val ot = out / T;
    ot[:] = g.cosf(xt);

    return out;
}

@target=musa
def vector_tan(x : gtensor[F32, global, [_] : [1]]) : Tensor[F32, _] {
    val out = g.zeros_like(x);
    val n = g.size(x);
    val T = 128;

    g.launch_config(grid = g.ceildiv(n, T), block = 128);

    val xt = x / T;
    val ot = out / T;
    ot[:] = g.tanf(xt);

    return out;
}

@target=musa
def vector_asin(x : gtensor[F32, global, [_] : [1]]) : Tensor[F32, _] {
    val out = g.zeros_like(x);
    val n = g.size(x);
    val T = 128;

    g.launch_config(grid = g.ceildiv(n, T), block = 128);

    val xt = x / T;
    val ot = out / T;
    ot[:] = g.asinf(xt);

    return out;
}

@target=musa
def vector_acos(x : gtensor[F32, global, [_] : [1]]) : Tensor[F32, _] {
    val out = g.zeros_like(x);
    val n = g.size(x);
    val T = 128;

    g.launch_config(grid = g.ceildiv(n, T), block = 128);

    val xt = x / T;
    val ot = out / T;
    ot[:] = g.acosf(xt);

    return out;
}

@target=musa
def vector_atan(x : gtensor[F32, global, [_] : [1]]) : Tensor[F32, _] {
    val out = g.zeros_like(x);
    val n = g.size(x);
    val T = 128;

    g.launch_config(grid = g.ceildiv(n, T), block = 128);

    val xt = x / T;
    val ot = out / T;
    ot[:] = g.atanf(xt);

    return out;
}

@target=musa
def vector_sinh(x : gtensor[F32, global, [_] : [1]]) : Tensor[F32, _] {
    val out = g.zeros_like(x);
    val n = g.size(x);
    val T = 128;

    g.launch_config(grid = g.ceildiv(n, T), block = 128);

    val xt = x / T;
    val ot = out / T;
    ot[:] = g.sinhf(xt);

    return out;
}

@target=musa
def vector_cosh(x : gtensor[F32, global, [_] : [1]]) : Tensor[F32, _] {
    val out = g.zeros_like(x);
    val n = g.size(x);
    val T = 128;

    g.launch_config(grid = g.ceildiv(n, T), block = 128);

    val xt = x / T;
    val ot = out / T;
    ot[:] = g.coshf(xt);

    return out;
}

@target=musa
def vector_tanh(x : gtensor[F32, global, [_] : [1]]) : Tensor[F32, _] {
    val out = g.zeros_like(x);
    val n = g.size(x);
    val T = 128;

    g.launch_config(grid = g.ceildiv(n, T), block = 128);

    val xt = x / T;
    val ot = out / T;
    ot[:] = g.tanhf(xt);

    return out;
}

@target=musa
def vector_atan2(x : gtensor[F32, global, [_] : [1]], y : gtensor[F32, global, [_] : [1]]) : Tensor[F32, _] {
    val out = g.zeros_like(x);
    val n = g.size(x);
    val T = 128;

    g.launch_config(grid = g.ceildiv(n, T), block = 128);

    val xt = x / T;
    val yt = y / T;
    val ot = out / T;
    ot[:] = g.atan2f(xt, yt);

    return out;
}

@target=musa
def vector_hypot(x : gtensor[F32, global, [_] : [1]], y : gtensor[F32, global, [_] : [1]]) : Tensor[F32, _] {
    val out = g.zeros_like(x);
    val n = g.size(x);
    val T = 128;

    g.launch_config(grid = g.ceildiv(n, T), block = 128);

    val xt = x / T;
    val yt = y / T;
    val ot = out / T;
    ot[:] = g.hypotf(xt, yt);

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
        x.set(i, cvtFloat(cvtDouble(i % 33) / 16.0 - 1.0));
        y.set(i, cvtFloat(cvtDouble(i % 17) / 8.0 + 0.5));
    }

    # sin
    for (i in 0:n) {
        val xv = cvtDouble(x.get(i));
        expected.set(i, cvtFloat(math.sin(xv)));
    }
    verify("sin", vector_sin(x), expected);

    # cos
    for (i in 0:n) {
        val xv = cvtDouble(x.get(i));
        expected.set(i, cvtFloat(math.cos(xv)));
    }
    verify("cos", vector_cos(x), expected);

    # tan
    for (i in 0:n) {
        val xv = cvtDouble(x.get(i));
        expected.set(i, cvtFloat(math.tan(xv)));
    }
    verify("tan", vector_tan(x), expected);

    # asin
    for (i in 0:n) {
        val xv = cvtDouble(x.get(i));
        expected.set(i, cvtFloat(math.asin(xv)));
    }
    verify("asin", vector_asin(x), expected);

    # acos
    for (i in 0:n) {
        val xv = cvtDouble(x.get(i));
        expected.set(i, cvtFloat(math.acos(xv)));
    }
    verify("acos", vector_acos(x), expected);

    # atan
    for (i in 0:n) {
        val xv = cvtDouble(x.get(i));
        expected.set(i, cvtFloat(math.atan(xv)));
    }
    verify("atan", vector_atan(x), expected);

    # sinh
    for (i in 0:n) {
        val xv = cvtDouble(x.get(i));
        expected.set(i, cvtFloat(math.sinh(xv)));
    }
    verify("sinh", vector_sinh(x), expected);

    # cosh
    for (i in 0:n) {
        val xv = cvtDouble(x.get(i));
        expected.set(i, cvtFloat(math.cosh(xv)));
    }
    verify("cosh", vector_cosh(x), expected);

    # tanh
    for (i in 0:n) {
        val xv = cvtDouble(x.get(i));
        expected.set(i, cvtFloat(math.tanh(xv)));
    }
    verify("tanh", vector_tanh(x), expected);

    # atan2
    for (i in 0:n) {
        val xv = cvtDouble(x.get(i));
        val yv = cvtDouble(y.get(i));
        expected.set(i, cvtFloat(math.atan2(xv, yv)));
    }
    verify("atan2", vector_atan2(x, y), expected);

    # hypot
    for (i in 0:n) {
        val xv = cvtDouble(x.get(i));
        val yv = cvtDouble(y.get(i));
        expected.set(i, cvtFloat(math.hypot(xv, yv)));
    }
    verify("hypot", vector_hypot(x, y), expected);
}

main();
