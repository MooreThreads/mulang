module othello.profiling;

import std.io as io;
import std.process as process;
import std.time as time;
import std.tensor.resident as resident;

# Disabled by default. Sync mode is a diagnostic run: its barriers change
# scheduling and must not be confused with ordinary asynchronous inference.
export record Timer { label:String, enabled:Bool, sync:Bool, started:Int, var last:Int }
export def start(label:String):Timer {
    val sync=process.environment("OTHELLO_PROFILE_SYNC")=="1";
    val enabled=sync or process.environment("OTHELLO_PROFILE")=="1";
    var now=0;if(enabled) { now=time.monotonic_ns(); }
    return Timer(label,enabled,sync,now,now);
}
export def mark(timer:Timer,stage:String):Unit {
    if(not timer.enabled) { return unit; }
    val now=time.monotonic_ns();val elapsed=now-timer.last;timer.last=now;
    io.write_error("OTHELLO_PROFILE group=%s start_ns=%d stage=%s elapsed_ns=%d total_ns=%d\n"%
        (timer.label,timer.started,stage,elapsed,now-timer.started));
}
export def stage(timer:Timer,region:resident.Region,name:String):Unit {
    if(timer.enabled and timer.sync) { resident.synchronize(region); }
    mark(timer,name);
}
