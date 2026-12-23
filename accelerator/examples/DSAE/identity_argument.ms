module identity_argument;

from std.tensor import F32;
import std.tensor as tensor;
import dsae_test_utils as test;

@target=musa
def identity(x : gtensor[F32, global, [_] : [1]]) : Tensor[F32, _] {
    return x;
}

def main() : Unit {
    for (n in [0, 1, 128, 257]) {
        val x = test.samples(n, 0);
        val actual = identity(x + 3);

        val expected = tensor.zeros[F32, _]([n]);
        for (i in 0:n) {
            expected.set(i, x.get(i) + cvtFloat(3));
        }
        test.check("identity(x + 3)", actual, expected);
    }
    print("PASS");
}

main();
