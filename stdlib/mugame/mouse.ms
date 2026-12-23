module mugame.mouse;

import mugame.display as display;
import mugame.rect as rect;
import mugame.sdl as sdl;
from mugame.rect import Point;

export record Buttons {
    left : Bool,
    middle : Bool,
    right : Bool
}

export def get_pos() : Point {
    return Point(sdl.mouse_x(), sdl.mouse_y());
}

export def get_x() : Int {
    return sdl.mouse_x();
}

export def get_y() : Int {
    return sdl.mouse_y();
}

export def get_pressed() : Buttons {
    val mask = sdl.mouse_buttons();
    return Buttons(
        left = (mask & 1) != 0,
        middle = (mask & 2) != 0,
        right = (mask & 4) != 0
    );
}

export def set_visible(visible : Bool) : Unit {
    sdl.mouse_set_visible(visible);
}

export def set_relative(enabled : Bool) : Unit {
    if (display.initialized()) {
        sdl.mouse_set_relative(display.window(), enabled);
    }
}

export def warp(x : Int, y : Int) : Unit {
    if (display.initialized()) {
        sdl.mouse_warp(display.window(), x, y);
    }
}
