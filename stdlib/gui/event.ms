module gui.event;

import ui.sdl as sdl;
from ui.sdl import EventNone, EventQuit, EventWindowClose, EventWindowMoved, EventKeyDown, EventKeyUp, EventMouseMove, EventMouseDown, EventMouseUp, EventMouseWheel, EventWindowResized, EventTextInput;

export def poll() : sdl.Event {
    return sdl.poll_event();
}

export def wait() : sdl.Event {
    return sdl.wait_event();
}

export def delay(ms : Int) : Unit {
    sdl.delay(ms);
}

export def is_none(event : sdl.Event) : Bool {
    match event.kind {
        case EventNone => return true;
        case EventQuit => return false;
        case EventWindowClose => return false;
        case EventWindowMoved => return false;
        case EventKeyDown => return false;
        case EventKeyUp => return false;
        case EventMouseMove => return false;
        case EventMouseDown => return false;
        case EventMouseUp => return false;
        case EventMouseWheel => return false;
        case EventWindowResized => return false;
        case EventTextInput => return false;
    }
}

export def is_quit(event : sdl.Event) : Bool {
    match event.kind {
        case EventQuit => return true;
        case EventWindowClose => return true;
        case EventNone => return false;
        case EventWindowMoved => return false;
        case EventKeyDown => return false;
        case EventKeyUp => return false;
        case EventMouseMove => return false;
        case EventMouseDown => return false;
        case EventMouseUp => return false;
        case EventMouseWheel => return false;
        case EventWindowResized => return false;
        case EventTextInput => return false;
    }
}

export def is_window_moved(event : sdl.Event) : Bool {
    match event.kind {
        case EventWindowMoved => return true;
        case EventNone => return false;
        case EventQuit => return false;
        case EventWindowClose => return false;
        case EventKeyDown => return false;
        case EventKeyUp => return false;
        case EventMouseMove => return false;
        case EventMouseDown => return false;
        case EventMouseUp => return false;
        case EventMouseWheel => return false;
        case EventWindowResized => return false;
        case EventTextInput => return false;
    }
}

export def is_window_close(event : sdl.Event) : Bool {
    match event.kind {
        case EventWindowClose => return true;
        case EventNone => return false;
        case EventQuit => return false;
        case EventWindowMoved => return false;
        case EventKeyDown => return false;
        case EventKeyUp => return false;
        case EventMouseMove => return false;
        case EventMouseDown => return false;
        case EventMouseUp => return false;
        case EventMouseWheel => return false;
        case EventWindowResized => return false;
        case EventTextInput => return false;
    }
}

export def is_mouse_wheel(event : sdl.Event) : Bool {
    match event.kind {
        case EventMouseWheel => return true;
        case EventNone => return false;
        case EventQuit => return false;
        case EventWindowClose => return false;
        case EventWindowMoved => return false;
        case EventKeyDown => return false;
        case EventKeyUp => return false;
        case EventMouseMove => return false;
        case EventMouseDown => return false;
        case EventMouseUp => return false;
        case EventWindowResized => return false;
        case EventTextInput => return false;
    }
}

export def is_key_down(event : sdl.Event) : Bool {
    match event.kind {
        case EventKeyDown => return true;
        case EventNone => return false;
        case EventQuit => return false;
        case EventWindowClose => return false;
        case EventWindowMoved => return false;
        case EventKeyUp => return false;
        case EventMouseMove => return false;
        case EventMouseDown => return false;
        case EventMouseUp => return false;
        case EventMouseWheel => return false;
        case EventWindowResized => return false;
        case EventTextInput => return false;
    }
}

export def is_key_up(event : sdl.Event) : Bool {
    match event.kind {
        case EventKeyUp => return true;
        case EventNone => return false;
        case EventQuit => return false;
        case EventWindowClose => return false;
        case EventWindowMoved => return false;
        case EventKeyDown => return false;
        case EventMouseMove => return false;
        case EventMouseDown => return false;
        case EventMouseUp => return false;
        case EventMouseWheel => return false;
        case EventWindowResized => return false;
        case EventTextInput => return false;
    }
}

export def is_mouse_move(event : sdl.Event) : Bool {
    match event.kind {
        case EventMouseMove => return true;
        case EventNone => return false;
        case EventQuit => return false;
        case EventWindowClose => return false;
        case EventWindowMoved => return false;
        case EventKeyDown => return false;
        case EventKeyUp => return false;
        case EventMouseDown => return false;
        case EventMouseUp => return false;
        case EventMouseWheel => return false;
        case EventWindowResized => return false;
        case EventTextInput => return false;
    }
}

export def is_mouse_down(event : sdl.Event) : Bool {
    match event.kind {
        case EventMouseDown => return true;
        case EventMouseWheel => return false;
        case EventNone => return false;
        case EventQuit => return false;
        case EventWindowClose => return false;
        case EventWindowMoved => return false;
        case EventKeyDown => return false;
        case EventKeyUp => return false;
        case EventMouseMove => return false;
        case EventMouseUp => return false;
        case EventWindowResized => return false;
        case EventTextInput => return false;
    
    }
}

export def is_mouse_up(event : sdl.Event) : Bool {
    match event.kind {
        case EventMouseUp => return true;
        case EventMouseWheel => return false;
        case EventNone => return false;
        case EventQuit => return false;
        case EventWindowClose => return false;
        case EventWindowMoved => return false;
        case EventKeyDown => return false;
        case EventKeyUp => return false;
        case EventMouseMove => return false;
        case EventMouseDown => return false;
        case EventWindowResized => return false;
        case EventTextInput => return false;
    
    }
}

export def is_window_resized(event : sdl.Event) : Bool {
    match event.kind {
        case EventWindowResized => return true;
        case EventNone => return false;
        case EventQuit => return false;
        case EventWindowClose => return false;
        case EventWindowMoved => return false;
        case EventKeyDown => return false;
        case EventKeyUp => return false;
        case EventMouseMove => return false;
        case EventMouseDown => return false;
        case EventMouseUp => return false;
        case EventMouseWheel => return false;
        case EventTextInput => return false;
    
    }
}

export def is_text_input(event : sdl.Event) : Bool {
    match event.kind {
        case EventTextInput => return true;
        case EventNone => return false;
        case EventQuit => return false;
        case EventWindowClose => return false;
        case EventWindowMoved => return false;
        case EventWindowResized => return false;
        case EventKeyDown => return false;
        case EventKeyUp => return false;
        case EventMouseMove => return false;
        case EventMouseDown => return false;
        case EventMouseUp => return false;
        case EventMouseWheel => return false;
    }
}

export def is_key(event : sdl.Event, key : Int) : Bool {
    return is_key_down(event) and event.key == key;
}

export def key_left() : Int {
    return 1073741904;
}

export def key_right() : Int {
    return 1073741903;
}

export def key_down() : Int {
    return 1073741905;
}

export def key_up() : Int {
    return 1073741906;
}

export def key_home() : Int {
    return 1073741898;
}

export def key_end() : Int {
    return 1073741901;
}

export def key_tab() : Int {
    return 1073741867;
}

export def key_return() : Int {
    return 13;
}

export def key_escape() : Int {
    return 27;
}

export def key_r() : Int {
    return 114;
}

export def key_a() : Int {
    return 97;
}

export def key_d() : Int {
    return 100;
}

export def key_s() : Int {
    return 115;
}

export def key_w() : Int {
    return 119;
}
