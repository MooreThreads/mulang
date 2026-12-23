module gui.time;

import ui.sdl as sdl;

export record Clock {
    fps : Int
}

export def delay(ms : Int) : Unit {
    sdl.delay(ms);
}

export def clock(fps : Int) : Clock {
    return Clock(fps = fps);
}

export def tick(clock : Clock) : Unit {
    if (0 < clock.fps) {
        sdl.delay(1000 / clock.fps);
    }
}
