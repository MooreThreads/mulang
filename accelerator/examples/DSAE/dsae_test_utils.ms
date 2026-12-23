module dsae_test_utils;

from std.tensor import F32;
import std.tensor as tensor;
import std.process as process;

export def samples(n : Int, phase : Int) : Tensor[F32, _] {
    val x = tensor.zeros[F32, _]([n]);
    for (i in 0:n) {
        x.set(i, cvtFloat((i + phase) % 19 - 9));
    }
    return x;
}

# 所有用例的输入和期望值都是 F32 可精确表示的小整数。
export def check(name : String, actual : Tensor[F32, _], expected : Tensor[F32, _]) : Unit {
    val n = expected.shape()[0];
    if (actual.shape()[0] != n) {
        print(name);
        print("FAIL: length (expected, actual)");
        print(n);
        print(actual.shape()[0]);
        process.exit(1);
    }
    for (i in 0:n) {
        if (actual.get(i) != expected.get(i)) {
            print(name);
            print("FAIL: index, expected, actual");
            print(i);
            print(expected.get(i));
            print(actual.get(i));
            process.exit(1);
        }
    }
}
