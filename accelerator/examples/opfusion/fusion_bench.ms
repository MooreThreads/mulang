module fusion_bench;

import std.tensor as tensor;
from std.tensor import F32;
import std.math as math;
import std.time as time;
import std.process as process;

type Vector = Tensor[F32, _];
type Unary = (Vector) -> Vector;

def make_input(n : Int) : Vector {
    val x = tensor.zeros[F32, _]([n]);
    for (i in 0:n) {
        x.set(i, cvtFloat(cvtDouble((i % 257) - 128) / 64.0));
    }
    return x;
}

def check(name : String, actual : Vector, x : Vector, reference : (Double) -> Double) : Unit {
    if (actual.shape()[0] != x.shape()[0]) {
        print(name);
        print("FAIL: output size");
        process.exit(1);
    }
    for (i in 0:x.shape()[0]) {
        val expected = reference(cvtDouble(x.get(i)));
        val error = math.fabs(cvtDouble(actual.get(i)) - expected);
        if (error != error or error > 1.0e-5) {
            print(name);
            print("FAIL: index, expected, actual");
            print(i);
            print(expected);
            print(actual.get(i));
            process.exit(1);
        }
    }
}

def sample(op : Unary, x : Vector) : Double {
    val start = time.monotonic_ns();
    val result = op(x);
    val elapsed = time.monotonic_ns() - start;
    return cvtDouble(elapsed) / 1000000.0;
}

export def run(name : String, separate : Unary, manual : Unary, automatic : Unary,
               reference : (Double) -> Double) : Unit {
    print(name);
    for (n in [1, 127, 128, 129, 4096, 262145]) {
        val x = make_input(n);
        check("separate", separate(x), x, reference);
        check("manual", manual(x), x, reference);
        check("automatic", automatic(x), x, reference);
        print("PASS n");
        print(n);
        if (n >= 4096) {
            val rounds = 12;
            var separate_ms = 0.0;
            var manual_ms = 0.0;
            var auto_ms = 0.0;
            for (round in 0:rounds) {
                if (round % 3 == 0) {
                    separate_ms = separate_ms + sample(separate, x);
                    manual_ms = manual_ms + sample(manual, x);
                    auto_ms = auto_ms + sample(automatic, x);
                }
                if (round % 3 == 1) {
                    manual_ms = manual_ms + sample(manual, x);
                    auto_ms = auto_ms + sample(automatic, x);
                    separate_ms = separate_ms + sample(separate, x);
                }
                if (round % 3 == 2) {
                    auto_ms = auto_ms + sample(automatic, x);
                    separate_ms = separate_ms + sample(separate, x);
                    manual_ms = manual_ms + sample(manual, x);
                }
            }
            print("mean_ms: separate, manual, automatic");
            print(separate_ms / cvtDouble(rounds));
            print(manual_ms / cvtDouble(rounds));
            print(auto_ms / cvtDouble(rounds));
            print("speedup: separate/automatic");
            print(separate_ms / auto_ms);
        }
    }
}
