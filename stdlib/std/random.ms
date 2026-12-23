module std.random;

import std.io as io;
import std.process as process;

# An explicit stream: library functions advance it, with no global RNG state.
# Park–Miller matches the seeded Tensor kernels (48271 / 2147483647).
export record Generator { var state : Int }

def fail(message : String) : Unit {
    io.write_error("random: " + message + "\n");
    process.exit(1);
}
def check_seed(seed : Int) : Unit {
    if (seed <= 0 or seed >= 2147483647) { fail("seed must be in 1..2147483646"); }
}
export def generator(seed : Int) : Generator {
    check_seed(seed);
    return Generator(seed);
}

# Skip count draws in O(log(count)), including count=0. Products fit in Int.
export def advance(stream : Generator, count : Int) : Unit {
    check_seed(stream.state);
    if (count < 0) { fail("advance count must be nonnegative"); }
    var remaining = count; var factor = 48271;
    while (remaining > 0) {
        if (remaining % 2 == 1) { stream.state = stream.state*factor%2147483647; }
        factor = factor*factor%2147483647; remaining = remaining/2;
    }
}

# Modulo selection preserves the MNIST example's historical shuffle sequence.
export def below(stream : Generator, bound : Int) : Int {
    if (bound <= 0) { fail("bound must be positive"); }
    advance(stream, 1);
    return stream.state % bound;
}
export def shuffle[T](stream : Generator, values : Array[T]) : Unit {
    check_seed(stream.state);
    var remaining = values.length();
    while (remaining > 1) {
        val chosen = below(stream, remaining); remaining = remaining-1;
        val saved = values[remaining]; values[remaining] = values[chosen]; values[chosen] = saved;
    }
}
export def randperm(stream : Generator, count : Int) : Array[Int] {
    if (count < 0) { fail("permutation count must be nonnegative"); }
    val values = new Array[Int](count, 0);
    for (i in 0:count) { values[i] = i; }
    shuffle(stream, values);
    return values;
}
