# Phase markers are timed by benchmark.py with a host monotonic clock.
# Inference is the same native Mulang model used by qwen3.ms.
import qwen.model as qwen;
import qwen.util as util;
import std.tokenizer as tokenizer;
import std.tensor as tensor;
import std.io as io;
import std.tensor.resident as resident;

val args=util.arguments();
if(args.length()!=5) { util.fail("usage: benchmark MODEL_DIR PROMPT TOKENS DEVICE RUNS"); }
val maximum=util.natural(args[2],40960);val runs=util.natural(args[4],100);
if(maximum<2 or runs<1) { util.fail("benchmark needs at least two tokens and one run"); }
io.write_error("BENCH init\n");
val encoder=tokenizer.open(args[0]+"/tokenizer.bin");
val prompt=tokenizer.encode(encoder,args[1]);
val model=qwen.load(args[0],tensor.device(args[3]),prompt.length()+maximum);
resident.synchronize(model.region);
io.write_error("BENCH loaded %d\n"%(prompt.length(),));
io.write_error("BENCH device %d %d\n"%(model.device.kind,model.device.index));
def emit(token:Int):Unit { io.write_error("BENCH token %d\n"%(token,)); }
for(i in 0:runs) {
    qwen.reset(model);val before=resident.statistics(model.region);io.write_error("BENCH start %d\n"%(i,));
    qwen.generate(model,prompt,maximum,emit,"");
    io.write_error("BENCH end %d\n"%(i,));
    val after=resident.statistics(model.region);
    io.write_error("BENCH transfers %d %d %d\n"%(after.uploaded-before.uploaded,after.downloaded-before.downloaded,after.waits-before.waits));
}
qwen.release(model);tokenizer.close(encoder);
io.write_error("BENCH released\n");
