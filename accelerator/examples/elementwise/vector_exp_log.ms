module vector_exp_log;

import std.tensor as tensor;
from std.tensor import F32;
import std.math as math;
import std.io as io;
import std.string as str;
import std.process as process;

# g.layout 指定每块有 128 个元素，块内逻辑步长为 1。

@target=musa
def vector_exp(x : gtensor[F32, global, [_] : [1]]) : Tensor[F32, _] {
    val out = g.zeros_like(x);
    val tile = g.layout([128] : [1]);
    val xt = x / tile;
    val ot = out / tile;
    ot[:] = g.expf(xt);

    return out;
}

@target=musa
def vector_exp2(x : gtensor[F32, global, [_] : [1]]) : Tensor[F32, _] {
    val out = g.zeros_like(x);
    val tile = g.layout([128] : [1]);
    val xt = x / tile;
    val ot = out / tile;
    ot[:] = g.exp2f(xt);

    return out;
}

@target=musa
def vector_expm1(x : gtensor[F32, global, [_] : [1]]) : Tensor[F32, _] {
    val out = g.zeros_like(x);
    val tile = g.layout([128] : [1]);
    val xt = x / tile;
    val ot = out / tile;
    ot[:] = g.expm1f(xt);

    return out;
}

@target=musa
def vector_log(x : gtensor[F32, global, [_] : [1]]) : Tensor[F32, _] {
    val out = g.zeros_like(x);
    val tile = g.layout([128] : [1]);
    val xt = x / tile;
    val ot = out / tile;
    ot[:] = g.logf(xt);

    return out;
}

@target=musa
def vector_log2(x : gtensor[F32, global, [_] : [1]]) : Tensor[F32, _] {
    val out = g.zeros_like(x);
    val tile = g.layout([128] : [1]);
    val xt = x / tile;
    val ot = out / tile;
    ot[:] = g.log2f(xt);

    return out;
}

@target=musa
def vector_log10(x : gtensor[F32, global, [_] : [1]]) : Tensor[F32, _] {
    val out = g.zeros_like(x);
    val tile = g.layout([128] : [1]);
    val xt = x / tile;
    val ot = out / tile;
    ot[:] = g.log10f(xt);

    return out;
}

@target=musa
def vector_log1p(x : gtensor[F32, global, [_] : [1]]) : Tensor[F32, _] {
    val out = g.zeros_like(x);
    val tile = g.layout([128] : [1]);
    val xt = x / tile;
    val ot = out / tile;
    ot[:] = g.log1pf(xt * 0.5);

    return out;
}

@target=musa
def vector_sqrt(x : gtensor[F32, global, [_] : [1]]) : Tensor[F32, _] {
    val out = g.zeros_like(x);
    val tile = g.layout([128] : [1]);
    val xt = x / tile;
    val ot = out / tile;
    ot[:] = g.sqrtf(xt);

    return out;
}

@target=musa
def vector_rsqrt(x : gtensor[F32, global, [_] : [1]]) : Tensor[F32, _] {
    val out = g.zeros_like(x);
    val tile = g.layout([128] : [1]);
    val xt = x / tile;
    val ot = out / tile;
    ot[:] = g.rsqrtf(xt);

    return out;
}

@target=musa
def vector_cbrt(x : gtensor[F32, global, [_] : [1]]) : Tensor[F32, _] {
    val out = g.zeros_like(x);
    val tile = g.layout([128] : [1]);
    val xt = x / tile;
    val ot = out / tile;
    ot[:] = g.cbrtf(xt);

    return out;
}

@target=musa
def vector_pow(x : gtensor[F32, global, [_] : [1]], y : gtensor[F32, global, [_] : [1]]) : Tensor[F32, _] {
    val out = g.zeros_like(x);
    val tile = g.layout([128] : [1]);
    val xt = x / tile;
    val yt = y / tile;
    val ot = out / tile;
    ot[:] = g.powf(xt, yt);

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

    # exp
    for (i in 0:n) {
        val xv = cvtDouble(x.get(i));
        expected.set(i, cvtFloat(math.exp(xv)));
    }
    verify("exp", vector_exp(x), expected);

    # exp2
    for (i in 0:n) {
        val xv = cvtDouble(x.get(i));
        expected.set(i, cvtFloat(math.exp2(xv)));
    }
    verify("exp2", vector_exp2(x), expected);

    # expm1
    for (i in 0:n) {
        val xv = cvtDouble(x.get(i));
        expected.set(i, cvtFloat(math.expm1(xv)));
    }
    verify("expm1", vector_expm1(x), expected);

    # log
    for (i in 0:n) {
        val xv = cvtDouble(y.get(i));
        expected.set(i, cvtFloat(math.log(xv)));
    }
    verify("log", vector_log(y), expected);

    # log2
    for (i in 0:n) {
        val xv = cvtDouble(y.get(i));
        expected.set(i, cvtFloat(math.log2(xv)));
    }
    verify("log2", vector_log2(y), expected);

    # log10
    for (i in 0:n) {
        val xv = cvtDouble(y.get(i));
        expected.set(i, cvtFloat(math.log10(xv)));
    }
    verify("log10", vector_log10(y), expected);

    # sqrt
    for (i in 0:n) {
        val xv = cvtDouble(y.get(i));
        expected.set(i, cvtFloat(math.sqrt(xv)));
    }
    verify("sqrt", vector_sqrt(y), expected);

    # cbrt
    for (i in 0:n) {
        val xv = cvtDouble(x.get(i));
        expected.set(i, cvtFloat(math.cbrt(xv)));
    }
    verify("cbrt", vector_cbrt(x), expected);

    # rsqrt
    for (i in 0:n) {
        val xv = cvtDouble(y.get(i));
        expected.set(i, cvtFloat(1.0 / math.sqrt(xv)));
    }
    verify("rsqrt", vector_rsqrt(y), expected);

    # log1p
    for (i in 0:n) {
        val xv = cvtDouble(x.get(i));
        expected.set(i, cvtFloat(math.log1p(xv * 0.5)));
    }
    verify("log1p", vector_log1p(x), expected);

    # pow
    for (i in 0:n) {
        val xv = cvtDouble(y.get(i));
        val yv = cvtDouble(x.get(i));
        expected.set(i, cvtFloat(math.pow(xv, yv)));
    }
    verify("pow", vector_pow(y, x), expected);
}

main();
