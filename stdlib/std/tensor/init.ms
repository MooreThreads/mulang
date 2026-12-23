module std.tensor.init;

import std.io as io;
import std.math as math;
import std.process as process;
import std.random as random;

# Input last for function composition. Consume a stream only after a successful
# fill; shared Tensor views retain their usual storage/version semantics.
export def uniform[D, Shape : Int...](stream : random.Generator, low : Double, high : Double, value : Tensor[D, Shape...]) : Tensor[D, Shape...] {
    value.fill_uniform(stream.state, low, high);
    random.advance(stream, value.size());
    return value;
}
export def normal[D, Shape : Int...](stream : random.Generator, mean : Double, deviation : Double, value : Tensor[D, Shape...]) : Tensor[D, Shape...] {
    value.fill_normal(stream.state, mean, deviation);
    val count = value.size();
    random.advance(stream, count);
    # Box–Muller consumes two draws per pair, also for an odd final element.
    if (count % 2 == 1) { random.advance(stream, 1); }
    return value;
}
export def xavier_uniform[D, I : Int, O : Int](stream : random.Generator, value : Tensor[D, I, O]) : Tensor[D, I, O] {
    val dims = value.shape();
    if (dims[0] <= 0 or dims[1] <= 0) {
        io.write_error("tensor.init: Xavier initialization needs positive fan dimensions\n");
        process.exit(1);
    }
    val bound = math.sqrt(6.0/(cvtDouble(dims[0])+cvtDouble(dims[1])));
    return uniform(stream, 0.0-bound, bound, value);
}
