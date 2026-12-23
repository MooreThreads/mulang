module std.debug;

# Lightweight, environment-gated timing marks.
#
# Set MULANG_DEBUG_TIMING=1 (or MULANG_DEBUG=1) to print marks to stderr.
# The module deliberately uses the wall clock from std.time so it can be used
# by the compiler before any graphics subsystem is initialized.

import std.io as io;
import std.process as process;
import std.time as time;

export def enabled() : Bool {
    return process.environment("MULANG_DEBUG_TIMING") != ""
        or process.environment("MULANG_DEBUG") != "";
}

def now_ms() : Int {
    val value = time.now();
    return ((value.hour * 60 + value.minute) * 60 + value.second) * 1000 + value.millisecond;
}

export def clock_ms() : Int {
    return now_ms();
}

export def mark(label : String) : Unit {
    if (not enabled()) {
        return unit;
    }
    io.write_error("[debug] " + label + "\n");
}

export record Stopwatch {
    label : String,
    var started : Int,
    var last : Int
}

export def stopwatch(label : String) : Stopwatch {
    if (not enabled()) {
        return Stopwatch(label = label, started = 0, last = 0);
    }
    val now = now_ms();
    return Stopwatch(label = label, started = now, last = now);
}

implement Stopwatch {
    def mark(var self : Self, label : String) : Unit {
        if (not enabled()) {
            return unit;
        }
        val now = now_ms();
        var delta = now - self.last;
        if (delta < 0) {
            delta = delta + 86400000;
        }
        var total = now - self.started;
        if (total < 0) {
            total = total + 86400000;
        }
        self.last = now;
        io.write_error(
            "[debug] %s: %s +%dms (%dms)\n" % (self.label, label, delta, total)
        );
    }

    def finish(var self : Self) : Unit {
        self.mark("total");
    }
}
