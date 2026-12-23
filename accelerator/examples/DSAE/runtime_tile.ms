module runtime_tile;

from std.tensor import F32;
import std.tensor as tensor;
import std.io as io;
import std.string as str;
import std.process as process;
import dsae_test_utils as test;

@target=musa
def add(x : gtensor[F32, global, [_] : [1]],
        y : gtensor[F32, global, [_] : [1]]) : Tensor[F32, _] {
    val out = g.zeros_like(x);
    out[:] = x + y;
    return out;
}

def read_tile() : Int {
    val line = str.trim(io.read_line());
    var size = 0;
    for (i in 0:str.length(line)) {
        val digit = str.byte_at(line, i) - 48;
        if (digit < 0 or digit > 9) {
            print("Expected a positive integer tile size");
            process.exit(1);
        }
        size = size * 10 + digit;
    }
    if (size <= 0) {
        print("Expected a positive integer tile size");
        process.exit(1);
    }
    return size;
}

def main() : Unit {
    val T = read_tile();
    for (n in [0, 1, 63, 64, 65, 127, 128, 129, 257]) {
        val x = test.samples(n, 0);
        val y = test.samples(n, 5);
        val actual = add(x / T, y / T);

        val expected = tensor.zeros[F32, _]([n]);
        for (i in 0:n) {
            expected.set(i, x.get(i) + y.get(i));
        }
        test.check("add(x / T, y / T)", actual, expected);
    }
    print("PASS");
}

main();
