# Cold-start timing without a window, menu wait or MCTS. Each invocation loads
# once and predicts the identical opening repeatedly in the same process.
import othello.network as network;
import othello.board as board;
import othello.util as util;
import std.tensor as tensor;
import std.tensor.resident as resident;
import std.time as time;
import std.io as io;

val started=time.monotonic_ns();
var previous=started;
def phase(name:String):Unit {
    val now=time.monotonic_ns();
    print("{\"event\":\"phase\",\"name\":\"%s\",\"elapsed_ns\":%d,\"total_ns\":%d}"%
        (name,now-previous,now-started));
    previous=time.monotonic_ns();
}
val args=util.arguments();
if(args.length()<1 or args.length()>2) { util.fail("usage: othello_profile MODEL.pt [ITERATIONS=3]"); }
var iterations=3;if(args.length()>1) { iterations=util.natural(args[1],100); }
if(iterations<2) { util.fail("at least two iterations are required"); }
val job=tensor.load_bg(args[0]);
phase("start_background_load");
val probe=resident.persistent(network.configured_device());
val device=probe.device;
resident.close(probe);
phase("probe_device");
while(tensor.load_poll(job)==0) { time.sleep_ms(1); }
if(tensor.load_poll(job)!=1) {
    val error=tensor.load_error(job);tensor.load_release(job);util.fail(error);
}
phase("wait_for_checkpoint");
val state=tensor.load_result(job);
phase("collect_state_dict");
val weights=network.weights_from_state(state);
phase("bind_host_weights");
val model=network.prepare_on(device,weights);
phase("prepare_device_model");
print("{\"event\":\"device\",\"name\":\"%s\"}"%(network.device_label(model.device),));
val position=board.create();
for(i in 0:iterations) {
    io.write_error("OTHELLO_ITERATION %d begin\n"%(i+1,));
    val begin=time.monotonic_ns();
    val prediction=network.predict(model,position);
    val elapsed=time.monotonic_ns()-begin;
    var policy="";
    for(j in 0:65) {
        if(j>0) { policy=policy+","; }
        policy=policy+"%s"%(prediction.policy[j],);
    }
    print("{\"event\":\"inference\",\"iteration\":%d,\"elapsed_ns\":%d,\"value\":%s,\"policy\":[%s]}"%
        (i+1,elapsed,prediction.value,policy));
}
val released=time.monotonic_ns();network.release(model);
print("{\"event\":\"release\",\"elapsed_ns\":%d}"%(time.monotonic_ns()-released,));
