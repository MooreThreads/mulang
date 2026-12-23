module mugame.display;

import mugame.sdl as sdl;
import std.debug as debug;
import mugame.surface as surface;
from mugame.rect import Point;
from mugame.surface import Surface;

export record Display {
    window : sdl.Window,
    renderer : sdl.Renderer,
    screen : Surface,
    width : Int,
    height : Int,
    var fullscreen : Bool,
    var vsync : Bool
}

val empty_renderer : sdl.Renderer = sdl.Renderer(handle = 0);

def empty_display() : Display {
    return Display(
        window = sdl.Window(handle = 0),
        renderer = empty_renderer,
        screen = surface.make_screen(empty_renderer, 0, 0),
        width = 0,
        height = 0,
        fullscreen = false,
        vsync = false
    );
}

var current : Display = empty_display();
var has_display : Bool = false;

export def initialized() : Bool {
    return has_display;
}

export def init() : Unit {
    val watch = debug.stopwatch("mugame.display.init");
    sdl.init();
    watch.mark("sdl.init");
    watch.finish();
}

export def init_with_driver(driver : String) : Unit {
    val watch = debug.stopwatch("mugame.display.init_with_driver");
    sdl.init_with_driver(driver);
    watch.mark("driver=" + driver);
    watch.finish();
}

export def quit() : Unit {
    val watch = debug.stopwatch("mugame.display.quit");
    sdl.shutdown();
    has_display = false;
    current = empty_display();
    watch.mark("sdl.shutdown");
    watch.finish();
}

def make_display(width : Int, height : Int, window_width : Int, window_height : Int, vsync : Bool, mode : Int) : Surface {
    val watch = debug.stopwatch("mugame.display.set_mode");
    if (has_display) {
        sdl.destroy_renderer(current.renderer);
        sdl.destroy_window(current.window);
    }
    val window = sdl.create_window("mugame", window_width, window_height, true);
    watch.mark("window");
    val renderer = sdl.create_renderer(window, vsync);
    watch.mark("renderer");
    sdl.set_logical_size(renderer, width, height, mode);
    watch.mark("logical");
    val screen = surface.make_screen(renderer, width, height);
    watch.mark("screen");
    current = Display(
        window = window,
        renderer = renderer,
        screen = screen,
        width = width,
        height = height,
        fullscreen = false,
        vsync = vsync
    );
    has_display = true;
    watch.finish();
    return screen;
}

export def set_mode(width : Int, height : Int) : Surface {
    return make_display(width, height, width, height, false, 2);
}

export def set_mode_vsync(width : Int, height : Int, vsync : Bool) : Surface {
    return make_display(width, height, width, height, vsync, 2);
}

export def set_mode_scaled(width : Int, height : Int, scale : Int) : Surface {
    var factor = scale;
    if (factor < 1) {
        factor = 1;
    }
    return make_display(width, height, width * factor, height * factor, false, 4);
}

export def set_mode_ex(width : Int, height : Int, scale : Int, vsync : Bool) : Surface {
    var factor = scale;
    if (factor < 1) {
        factor = 1;
    }
    return make_display(width, height, width * factor, height * factor, vsync, 4);
}

export def set_caption(title : String) : Unit {
    if (has_display) {
        sdl.set_window_title(current.window, title);
    }
}

export def set_icon(path : String) : Unit {
    if (has_display) {
        sdl.set_window_icon(current.window, path);
    }
}

export def get_surface() : Surface {
    return current.screen;
}

export def screen() : Surface {
    return current.screen;
}

export def renderer() : sdl.Renderer {
    return current.renderer;
}

export def window() : sdl.Window {
    return current.window;
}

export def get_width() : Int {
    return current.width;
}

export def get_height() : Int {
    return current.height;
}

export def get_size() : Point {
    return Point(current.width, current.height);
}

export def get_window_size() : Point {
    if (not has_display) {
        return Point(0, 0);
    }
    return Point(sdl.get_window_width(current.window), sdl.get_window_height(current.window));
}

export def flip() : Unit {
    if (has_display) {
        sdl.present(current.renderer);
    }
}

export def update() : Unit {
    flip();
}

export def set_fullscreen(fullscreen : Bool) : Unit {
    if (has_display) {
        sdl.set_window_fullscreen(current.window, fullscreen);
        current.fullscreen = fullscreen;
    }
}

export def toggle_fullscreen() : Unit {
    if (has_display) {
        set_fullscreen(not current.fullscreen);
    }
}

export def set_resizable(resizable : Bool) : Unit {
    if (has_display) {
        sdl.set_window_resizable(current.window, resizable);
    }
}

export def maximize() : Unit {
    if (has_display) {
        sdl.maximize_window(current.window);
    }
}

export def start_text_input() : Unit {
    if (has_display) {
        sdl.start_text_input(current.window);
    }
}

export def stop_text_input() : Unit {
    if (has_display) {
        sdl.stop_text_input(current.window);
    }
}
