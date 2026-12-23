module nested_call;

from std.tensor import F32;
import std.tensor as tensor;
import dsae_test_utils as test;

@target=musa
def shift(x : gtensor[F32, global, [_] : [1]]) : Tensor[F32, _] {
    val out = g.zeros_like(x);
    out[:] = x + 1.0;
    return out;
}

@target=musa
def square(x : gtensor[F32, global, [_] : [1]]) : Tensor[F32, _] {
    val out = g.zeros_like(x);
    out[:] = x * x;
    return out;
}

def main() : Unit {
    for (n in [0, 1, 128, 257]) {
        val x = test.samples(n, 0);
        val actual = square(shift(x));

        val expected = tensor.zeros[F32, _]([n]);
        for (i in 0:n) {
            val shifted = x.get(i) + cvtFloat(1);
            expected.set(i, shifted * shifted);
        }
        test.check("square(shift(x))", actual, expected);
    }
    print("PASS");
}

main();
