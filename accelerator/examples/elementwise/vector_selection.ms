module vector_selection;

import std.tensor as tensor;
from std.tensor import F32;
import std.math as math;
import std.io as io;
import std.string as str;
import std.process as process;

# 整数 T 将张量按连续的 128 个元素分块。

@target=musa
def vector_minimum(x : gtensor[F32, global, [_] : [1]], y : gtensor[F32, global, [_] : [1]]) : Tensor[F32, _] {
    val out = g.zeros_like(x);
    val n = g.size(x);
    val T = 128;

    g.launch_config(grid = g.ceildiv(n, T), block = 128);

    val xt = x / T;
    val yt = y / T;
    val ot = out / T;
    ot[:] = g.fminf(xt, yt);

    return out;
}

@target=musa
def vector_maximum(x : gtensor[F32, global, [_] : [1]], y : gtensor[F32, global, [_] : [1]]) : Tensor[F32, _] {
    val out = g.zeros_like(x);
    val n = g.size(x);
    val T = 128;

    g.launch_config(grid = g.ceildiv(n, T), block = 128);

    val xt = x / T;
    val yt = y / T;
    val ot = out / T;
    ot[:] = g.fmaxf(xt, yt);

    return out;
}

@target=musa
def vector_clamp(x : gtensor[F32, global, [_] : [1]]) : Tensor[F32, _] {
    val out = g.zeros_like(x);
    val n = g.size(x);
    val T = 128;

    g.launch_config(grid = g.ceildiv(n, T), block = 128);

    val xt = x / T;
    val ot = out / T;
    ot[:] = g.fminf(g.fmaxf(xt, -0.5), 0.5);

    return out;
}

@target=musa
def vector_sign(x : gtensor[F32, global, [_] : [1]]) : Tensor[F32, _] {
    val out = g.zeros_like(x);
    val n = g.size(x);
    val T = 128;

    g.launch_config(grid = g.ceildiv(n, T), block = 128);

    val xt = x / T;
    val ot = out / T;
    ot[:] = 1.0 if xt > 0.0 else (-1.0 if xt < 0.0 else 0.0);

    return out;
}

@target=musa
def vector_equal(x : gtensor[F32, global, [_] : [1]], y : gtensor[F32, global, [_] : [1]]) : Tensor[F32, _] {
    val out = g.zeros_like(x);
    val n = g.size(x);
    val T = 128;

    g.launch_config(grid = g.ceildiv(n, T), block = 128);

    val xt = x / T;
    val yt = y / T;
    val ot = out / T;
    ot[:] = 1.0 if xt == yt else 0.0;

    return out;
}

@target=musa
def vector_not_equal(x : gtensor[F32, global, [_] : [1]], y : gtensor[F32, global, [_] : [1]]) : Tensor[F32, _] {
    val out = g.zeros_like(x);
    val n = g.size(x);
    val T = 128;

    g.launch_config(grid = g.ceildiv(n, T), block = 128);

    val xt = x / T;
    val yt = y / T;
    val ot = out / T;
    ot[:] = 1.0 if xt != yt else 0.0;

    return out;
}

@target=musa
def vector_less(x : gtensor[F32, global, [_] : [1]], y : gtensor[F32, global, [_] : [1]]) : Tensor[F32, _] {
    val out = g.zeros_like(x);
    val n = g.size(x);
    val T = 128;

    g.launch_config(grid = g.ceildiv(n, T), block = 128);

    val xt = x / T;
    val yt = y / T;
    val ot = out / T;
    ot[:] = 1.0 if xt < yt else 0.0;

    return out;
}

@target=musa
def vector_less_equal(x : gtensor[F32, global, [_] : [1]], y : gtensor[F32, global, [_] : [1]]) : Tensor[F32, _] {
    val out = g.zeros_like(x);
    val n = g.size(x);
    val T = 128;

    g.launch_config(grid = g.ceildiv(n, T), block = 128);

    val xt = x / T;
    val yt = y / T;
    val ot = out / T;
    ot[:] = 1.0 if xt <= yt else 0.0;

    return out;
}

@target=musa
def vector_greater(x : gtensor[F32, global, [_] : [1]], y : gtensor[F32, global, [_] : [1]]) : Tensor[F32, _] {
    val out = g.zeros_like(x);
    val n = g.size(x);
    val T = 128;

    g.launch_config(grid = g.ceildiv(n, T), block = 128);

    val xt = x / T;
    val yt = y / T;
    val ot = out / T;
    ot[:] = 1.0 if xt > yt else 0.0;

    return out;
}

@target=musa
def vector_greater_equal(x : gtensor[F32, global, [_] : [1]], y : gtensor[F32, global, [_] : [1]]) : Tensor[F32, _] {
    val out = g.zeros_like(x);
    val n = g.size(x);
    val T = 128;

    g.launch_config(grid = g.ceildiv(n, T), block = 128);

    val xt = x / T;
    val yt = y / T;
    val ot = out / T;
    ot[:] = 1.0 if xt >= yt else 0.0;

    return out;
}

@target=musa
def vector_where(x : gtensor[F32, global, [_] : [1]], y : gtensor[F32, global, [_] : [1]], z : gtensor[F32, global, [_] : [1]]) : Tensor[F32, _] {
    val out = g.zeros_like(x);
    val n = g.size(x);
    val T = 128;

    g.launch_config(grid = g.ceildiv(n, T), block = 128);

    val xt = x / T;
    val yt = y / T;
    val zt = z / T;
    val ot = out / T;
    ot[:] = yt if xt > 0.0 else zt;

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
        y.set(i, cvtFloat(cvtDouble(i % 17) / 8.0 - 1.0));
        z.set(i, cvtFloat(cvtDouble(i % 9) / 8.0));
    }

    # equal
    for (i in 0:n) {
        val xv = cvtDouble(x.get(i));
        val yv = cvtDouble(y.get(i));
        if (xv == yv) {
            expected.set(i, cvtFloat(1.0));
        } else {
            expected.set(i, cvtFloat(0.0));
        }
    }
    verify("equal", vector_equal(x, y), expected);

    # not_equal
    for (i in 0:n) {
        val xv = cvtDouble(x.get(i));
        val yv = cvtDouble(y.get(i));
        if (xv != yv) {
            expected.set(i, cvtFloat(1.0));
        } else {
            expected.set(i, cvtFloat(0.0));
        }
    }
    verify("not_equal", vector_not_equal(x, y), expected);

    # less
    for (i in 0:n) {
        val xv = cvtDouble(x.get(i));
        val yv = cvtDouble(y.get(i));
        if (xv < yv) {
            expected.set(i, cvtFloat(1.0));
        } else {
            expected.set(i, cvtFloat(0.0));
        }
    }
    verify("less", vector_less(x, y), expected);

    # less_equal
    for (i in 0:n) {
        val xv = cvtDouble(x.get(i));
        val yv = cvtDouble(y.get(i));
        if (xv <= yv) {
            expected.set(i, cvtFloat(1.0));
        } else {
            expected.set(i, cvtFloat(0.0));
        }
    }
    verify("less_equal", vector_less_equal(x, y), expected);

    # greater
    for (i in 0:n) {
        val xv = cvtDouble(x.get(i));
        val yv = cvtDouble(y.get(i));
        if (xv > yv) {
            expected.set(i, cvtFloat(1.0));
        } else {
            expected.set(i, cvtFloat(0.0));
        }
    }
    verify("greater", vector_greater(x, y), expected);

    # greater_equal
    for (i in 0:n) {
        val xv = cvtDouble(x.get(i));
        val yv = cvtDouble(y.get(i));
        if (xv >= yv) {
            expected.set(i, cvtFloat(1.0));
        } else {
            expected.set(i, cvtFloat(0.0));
        }
    }
    verify("greater_equal", vector_greater_equal(x, y), expected);

    # minimum
    for (i in 0:n) {
        val xv = cvtDouble(x.get(i));
        val yv = cvtDouble(y.get(i));
        expected.set(i, cvtFloat(math.fmin(xv, yv)));
    }
    verify("minimum", vector_minimum(x, y), expected);

    # maximum
    for (i in 0:n) {
        val xv = cvtDouble(x.get(i));
        val yv = cvtDouble(y.get(i));
        expected.set(i, cvtFloat(math.fmax(xv, yv)));
    }
    verify("maximum", vector_maximum(x, y), expected);

    # where
    for (i in 0:n) {
        val xv = cvtDouble(x.get(i));
        val yv = cvtDouble(y.get(i));
        val zv = cvtDouble(z.get(i));
        if (xv > 0.0) {
            expected.set(i, cvtFloat(yv));
        } else {
            expected.set(i, cvtFloat(zv));
        }
    }
    verify("where", vector_where(x, y, z), expected);

    # clamp
    for (i in 0:n) {
        val xv = cvtDouble(x.get(i));
        expected.set(i, cvtFloat(math.fmin(math.fmax(xv, -0.5), 0.5)));
    }
    verify("clamp", vector_clamp(x), expected);

    # sign
    for (i in 0:n) {
        val xv = cvtDouble(x.get(i));
        if (xv > 0.0) {
            expected.set(i, cvtFloat(1.0));
        } else {
            if (xv < 0.0) {
                expected.set(i, cvtFloat(-1.0));
            } else {
                expected.set(i, cvtFloat(0.0));
            }
        }
    }
    verify("sign", vector_sign(x), expected);
}

main();
