module mugame.event;

import mugame.sdl as sdl;
from mugame.sdl import NoEvent, Quit, WindowClose, WindowResize, WindowFocusGained, WindowFocusLost, KeyDown, KeyUp, TextInput, MouseMove, MouseDown, MouseUp, MouseWheel;

export type Event = sdl.Event;
export type EventKind = sdl.EventKind;

export def kind_code(value : Event) : Int {
    match value.kind {
        case NoEvent => return 0;
        case Quit => return 1;
        case WindowClose => return 2;
        case WindowResize => return 3;
        case WindowFocusGained => return 4;
        case WindowFocusLost => return 5;
        case KeyDown => return 6;
        case KeyUp => return 7;
        case TextInput => return 8;
        case MouseMove => return 9;
        case MouseDown => return 10;
        case MouseUp => return 11;
        case MouseWheel => return 12;
    }
}

def append_event(events : Array[Event], value : Event) : Array[Event] {
    val grown = new Array[Event](events.length() + 1, sdl.empty_event());
    for (i in 0:events.length()) {
        grown[i] = events[i];
    }
    grown[events.length()] = value;
    return grown;
}

export def poll() : Event {
    return sdl.poll_event();
}

export def wait(timeout_ms : Int) : Event {
    return sdl.wait_event(timeout_ms);
}

export def pump() : Unit {
    sdl.pump_events();
}

export def is_none(value : Event) : Bool {
    return kind_code(value) == 0;
}

export def get() : Array[Event] {
    var events = new Array[Event](0, sdl.empty_event());
    var collecting = true;
    while (collecting) {
        val value = sdl.poll_event();
        if (is_none(value)) {
            collecting = false;
        } else {
            events = append_event(events, value);
        }
    }
    return events;
}

export def is_quit(value : Event) : Bool {
    val code = kind_code(value);
    return code == 1 or code == 2;
}

export def is_window_close(value : Event) : Bool {
    return kind_code(value) == 2;
}

export def is_window_resize(value : Event) : Bool {
    return kind_code(value) == 3;
}

export def is_focus_gained(value : Event) : Bool {
    return kind_code(value) == 4;
}

export def is_focus_lost(value : Event) : Bool {
    return kind_code(value) == 5;
}

export def is_key_down(value : Event) : Bool {
    return kind_code(value) == 6;
}

export def is_key_up(value : Event) : Bool {
    return kind_code(value) == 7;
}

export def is_text_input(value : Event) : Bool {
    return kind_code(value) == 8;
}

export def is_mouse_move(value : Event) : Bool {
    return kind_code(value) == 9;
}

export def is_mouse_down(value : Event) : Bool {
    return kind_code(value) == 10;
}

export def is_mouse_up(value : Event) : Bool {
    return kind_code(value) == 11;
}

export def is_mouse_wheel(value : Event) : Bool {
    return kind_code(value) == 12;
}

export def is_key(value : Event, key : Int) : Bool {
    return is_key_down(value) and (value.key == key or value.scancode == sdl.key_scancode(key));
}

export def is_key_release(value : Event, key : Int) : Bool {
    return is_key_up(value) and (value.key == key or value.scancode == sdl.key_scancode(key));
}

export def is_mouse_button(value : Event, button : Int) : Bool {
    return is_mouse_down(value) and value.button == button;
}

export def has_shift(value : Event) : Bool {
    return (value.mod & 3) != 0;
}

export def has_ctrl(value : Event) : Bool {
    return (value.mod & 192) != 0;
}

export def has_alt(value : Event) : Bool {
    return (value.mod & 768) != 0;
}

export def has_gui(value : Event) : Bool {
    return (value.mod & 3072) != 0;
}
