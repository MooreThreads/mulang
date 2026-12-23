module mugame.time;

import mugame.sdl as sdl;

export record Clock {
    var fps : Int,
    var last : Int,
    var started : Int,
    var frames : Int
}

export def clock(fps : Int) : Clock {
    var rate = fps;
    if (rate < 1) {
        rate = 1;
    }
    return Clock(fps = rate, last = 0, started = 0, frames = 0);
}

export def get_ticks() : Int {
    return sdl.get_ticks();
}

export def get_ticks_ns() : Int {
    return sdl.get_ticks_ns();
}

export def delay(milliseconds : Int) : Unit {
    sdl.delay(milliseconds);
}

export def wait(milliseconds : Int) : Unit {
    sdl.delay(milliseconds);
}

implement Clock {
    def tick(self : Self) : Int {
        val now = sdl.get_ticks();
        if (self.started == 0) {
            self.started = now;
        }
        if (self.last == 0) {
            self.last = now;
            self.frames = 1;
            return 0;
        }
        val elapsed = now - self.last;
        self.last = now;
        self.frames = self.frames + 1;
        val target = 1000 / self.fps;
        if (elapsed < target) {
            sdl.delay(target - elapsed);
        }
        return elapsed;
    }

    def tick_at(self : Self, fps : Int) : Int {
        if (0 < fps) {
            self.fps = fps;
        }
        return self.tick();
    }

    def get_fps(self : Self) : Int {
        if (self.started == 0) {
            return 0;
        }
        val elapsed = sdl.get_ticks() - self.started;
        if (elapsed <= 0) {
            return 0;
        }
        return self.frames * 1000 / elapsed;
    }

    def get_time(self : Self) : Int {
        if (self.started == 0) {
            return 0;
        }
        return sdl.get_ticks() - self.started;
    }

    def reset(self : Self) : Unit {
        self.last = 0;
        self.started = 0;
        self.frames = 0;
    }
}
