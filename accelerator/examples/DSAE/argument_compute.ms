module argument_compute;

from std.tensor import F32;
import std.tensor as tensor;
import dsae_test_utils as test;

@target=musa
def square(x : gtensor[F32, global, [_] : [1]]) : Tensor[F32, _] {
    val out = g.zeros_like(x);
    out[:] = x * x;
    return out;
}

def main() : Unit {
    for (n in [0, 1, 128, 257]) {
        val x = test.samples(n, 0);
        val y = test.samples(n, 5);
        val actual = square(x + y);

        val expected = tensor.zeros[F32, _]([n]);
        for (i in 0:n) {
            val sum = x.get(i) + y.get(i);
            expected.set(i, sum * sum);
        }
        test.check("square(x + y)", actual, expected);
    }
    print("PASS");
}

main();
