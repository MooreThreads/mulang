module vector_activation;

import std.tensor as tensor;
from std.tensor import F32;
import std.math as math;
import std.io as io;
import std.string as str;
import std.process as process;

# g.layout 指定每块有 128 个元素，块内逻辑步长为 1。

@target=musa
def vector_relu(x : gtensor[F32, global, [_] : [1]]) : Tensor[F32, _] {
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

@target=musa
def vector_relu6(x : gtensor[F32, global, [_] : [1]]) : Tensor[F32, _] {
    val out = g.zeros_like(x);
    val n = g.size(x);
    val T = 128;

    g.launch_config(grid = g.ceildiv(n, T), block = 128);

    val tile = g.layout([T] : [1]);
    val xt = x / tile;
    val ot = out / tile;
    ot[:] = g.fminf(g.fmaxf(xt, 0.0), 6.0);

    return out;
}

@target=musa
def vector_leaky_relu(x : gtensor[F32, global, [_] : [1]]) : Tensor[F32, _] {
    val out = g.zeros_like(x);
    val n = g.size(x);
    val T = 128;

    g.launch_config(grid = g.ceildiv(n, T), block = 128);

    val tile = g.layout([T] : [1]);
    val xt = x / tile;
    val ot = out / tile;
    ot[:] = g.fmaxf(xt, 0.0) + 0.01 * g.fminf(xt, 0.0);

    return out;
}

@target=musa
def vector_sigmoid(x : gtensor[F32, global, [_] : [1]]) : Tensor[F32, _] {
    val out = g.zeros_like(x);
    val n = g.size(x);
    val T = 128;

    g.launch_config(grid = g.ceildiv(n, T), block = 128);

    val tile = g.layout([T] : [1]);
    val xt = x / tile;
    val ot = out / tile;
    ot[:] = 1.0 / (1.0 + g.expf(-xt));

    return out;
}

@target=musa
def vector_silu(x : gtensor[F32, global, [_] : [1]]) : Tensor[F32, _] {
    val out = g.zeros_like(x);
    val n = g.size(x);
    val T = 128;

    g.launch_config(grid = g.ceildiv(n, T), block = 128);

    val tile = g.layout([T] : [1]);
    val xt = x / tile;
    val ot = out / tile;
    ot[:] = xt / (1.0 + g.expf(-xt));

    return out;
}

@target=musa
def vector_elu(x : gtensor[F32, global, [_] : [1]]) : Tensor[F32, _] {
    val out = g.zeros_like(x);
    val n = g.size(x);
    val T = 128;

    g.launch_config(grid = g.ceildiv(n, T), block = 128);

    val tile = g.layout([T] : [1]);
    val xt = x / tile;
    val ot = out / tile;
    ot[:] = g.fmaxf(xt, 0.0) + g.fminf(g.expm1f(xt), 0.0);

    return out;
}

@target=musa
def vector_gelu(x : gtensor[F32, global, [_] : [1]]) : Tensor[F32, _] {
    val out = g.zeros_like(x);
    val n = g.size(x);
    val T = 128;

    g.launch_config(grid = g.ceildiv(n, T), block = 128);

    val tile = g.layout([T] : [1]);
    val xt = x / tile;
    val ot = out / tile;
    ot[:] = 0.5 * xt * (1.0 + g.erff(0.7071067811865476 * xt));

    return out;
}

@target=musa
def vector_gelu_tanh(x : gtensor[F32, global, [_] : [1]]) : Tensor[F32, _] {
    val out = g.zeros_like(x);
    val n = g.size(x);
    val T = 128;

    g.launch_config(grid = g.ceildiv(n, T), block = 128);

    val tile = g.layout([T] : [1]);
    val xt = x / tile;
    val ot = out / tile;
    ot[:] = 0.5 * xt * (1.0 + g.tanhf(0.7978845608028654 * (xt + 0.044715 * xt * xt * xt)));

    return out;
}

@target=musa
def vector_softplus(x : gtensor[F32, global, [_] : [1]]) : Tensor[F32, _] {
    val out = g.zeros_like(x);
    val n = g.size(x);
    val T = 128;

    g.launch_config(grid = g.ceildiv(n, T), block = 128);

    val tile = g.layout([T] : [1]);
    val xt = x / tile;
    val ot = out / tile;
    ot[:] = g.log1pf(g.expf(xt));

    return out;
}

@target=musa
def vector_softsign(x : gtensor[F32, global, [_] : [1]]) : Tensor[F32, _] {
    val out = g.zeros_like(x);
    val n = g.size(x);
    val T = 128;

    g.launch_config(grid = g.ceildiv(n, T), block = 128);

    val tile = g.layout([T] : [1]);
    val xt = x / tile;
    val ot = out / tile;
    ot[:] = xt / (1.0 + g.fabsf(xt));

    return out;
}

@target=musa
def vector_mish(x : gtensor[F32, global, [_] : [1]]) : Tensor[F32, _] {
    val out = g.zeros_like(x);
    val n = g.size(x);
    val T = 128;

    g.launch_config(grid = g.ceildiv(n, T), block = 128);

    val tile = g.layout([T] : [1]);
    val xt = x / tile;
    val ot = out / tile;
    ot[:] = xt * g.tanhf(g.log1pf(g.expf(xt)));

    return out;
}

@target=musa
def vector_hard_sigmoid(x : gtensor[F32, global, [_] : [1]]) : Tensor[F32, _] {
    val out = g.zeros_like(x);
    val n = g.size(x);
    val T = 128;

    g.launch_config(grid = g.ceildiv(n, T), block = 128);

    val tile = g.layout([T] : [1]);
    val xt = x / tile;
    val ot = out / tile;
    ot[:] = g.fminf(g.fmaxf(xt / 6.0 + 0.5, 0.0), 1.0);

    return out;
}

@target=musa
def vector_hard_swish(x : gtensor[F32, global, [_] : [1]]) : Tensor[F32, _] {
    val out = g.zeros_like(x);
    val n = g.size(x);
    val T = 128;

    g.launch_config(grid = g.ceildiv(n, T), block = 128);

    val tile = g.layout([T] : [1]);
    val xt = x / tile;
    val ot = out / tile;
    ot[:] = xt * g.fminf(g.fmaxf(xt / 6.0 + 0.5, 0.0), 1.0);

    return out;
}

@target=musa
def vector_erf(x : gtensor[F32, global, [_] : [1]]) : Tensor[F32, _] {
    val out = g.zeros_like(x);
    val n = g.size(x);
    val T = 128;

    g.launch_config(grid = g.ceildiv(n, T), block = 128);

    val tile = g.layout([T] : [1]);
    val xt = x / tile;
    val ot = out / tile;
    ot[:] = g.erff(xt);

    return out;
}

@target=musa
def vector_erfc(x : gtensor[F32, global, [_] : [1]]) : Tensor[F32, _] {
    val out = g.zeros_like(x);
    val n = g.size(x);
    val T = 128;

    g.launch_config(grid = g.ceildiv(n, T), block = 128);

    val tile = g.layout([T] : [1]);
    val xt = x / tile;
    val ot = out / tile;
    ot[:] = g.erfcf(xt);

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
    val expected = tensor.zeros[F32, _]([n]);

    for (i in 0:n) {
        x.set(i, cvtFloat(cvtDouble(i % 65) / 4.0 - 8.0));
    }

    # relu
    for (i in 0:n) {
        val xv = cvtDouble(x.get(i));
        if (xv > 0.0) {
            expected.set(i, cvtFloat(xv));
        } else {
            expected.set(i, cvtFloat(0.0));
        }
    }
    verify("relu", vector_relu(x), expected);

    # leaky_relu
    for (i in 0:n) {
        val xv = cvtDouble(x.get(i));
        if (xv > 0.0) {
            expected.set(i, cvtFloat(xv));
        } else {
            expected.set(i, cvtFloat(0.01 * xv));
        }
    }
    verify("leaky_relu", vector_leaky_relu(x), expected);

    # relu6
    for (i in 0:n) {
        val xv = cvtDouble(x.get(i));
        expected.set(i, cvtFloat(math.fmin(math.fmax(xv, 0.0), 6.0)));
    }
    verify("relu6", vector_relu6(x), expected);

    # sigmoid
    for (i in 0:n) {
        val xv = cvtDouble(x.get(i));
        expected.set(i, cvtFloat(1.0 / (1.0 + math.exp(-xv))));
    }
    verify("sigmoid", vector_sigmoid(x), expected);

    # silu
    for (i in 0:n) {
        val xv = cvtDouble(x.get(i));
        expected.set(i, cvtFloat(xv / (1.0 + math.exp(-xv))));
    }
    verify("silu", vector_silu(x), expected);

    # elu
    for (i in 0:n) {
        val xv = cvtDouble(x.get(i));
        if (xv > 0.0) {
            expected.set(i, cvtFloat(xv));
        } else {
            expected.set(i, cvtFloat(math.exp(xv) - 1.0));
        }
    }
    verify("elu", vector_elu(x), expected);

    # gelu
    for (i in 0:n) {
        val xv = cvtDouble(x.get(i));
        expected.set(i, cvtFloat(0.5 * xv * (1.0 + math.erf(xv / math.sqrt(2.0)))));
    }
    verify("gelu", vector_gelu(x), expected);

    # gelu_tanh
    for (i in 0:n) {
        val xv = cvtDouble(x.get(i));
        expected.set(i, cvtFloat(0.5 * xv * (1.0 + math.tanh(math.sqrt(2.0 / 3.141592653589793) * (xv + 0.044715 * xv * xv * xv)))));
    }
    verify("gelu_tanh", vector_gelu_tanh(x), expected);

    # softplus
    for (i in 0:n) {
        val xv = cvtDouble(x.get(i));
        expected.set(i, cvtFloat(math.log1p(math.exp(xv))));
    }
    verify("softplus", vector_softplus(x), expected);

    # softsign
    for (i in 0:n) {
        val xv = cvtDouble(x.get(i));
        expected.set(i, cvtFloat(xv / (1.0 + math.fabs(xv))));
    }
    verify("softsign", vector_softsign(x), expected);

    # mish
    for (i in 0:n) {
        val xv = cvtDouble(x.get(i));
        expected.set(i, cvtFloat(xv * math.tanh(math.log1p(math.exp(xv)))));
    }
    verify("mish", vector_mish(x), expected);

    # hard_sigmoid
    for (i in 0:n) {
        val xv = cvtDouble(x.get(i));
        expected.set(i, cvtFloat(math.fmin(math.fmax(xv / 6.0 + 0.5, 0.0), 1.0)));
    }
    verify("hard_sigmoid", vector_hard_sigmoid(x), expected);

    # hard_swish
    for (i in 0:n) {
        val xv = cvtDouble(x.get(i));
        expected.set(i, cvtFloat(xv * math.fmin(math.fmax(xv / 6.0 + 0.5, 0.0), 1.0)));
    }
    verify("hard_swish", vector_hard_swish(x), expected);

    # erf
    for (i in 0:n) {
        val xv = cvtDouble(x.get(i));
        expected.set(i, cvtFloat(math.erf(xv)));
    }
    verify("erf", vector_erf(x), expected);

    # erfc
    for (i in 0:n) {
        val xv = cvtDouble(x.get(i));
        expected.set(i, cvtFloat(math.erfc(xv)));
    }
    verify("erfc", vector_erfc(x), expected);
}

main();
