module gui.display;

import ui.sdl as sdl;

export record Surface {
    window : sdl.Window,
    renderer : sdl.Renderer,
    width : Int,
    height : Int
}

export def init() : Unit {
    sdl.init();
}

export def quit() : Unit {
    sdl.shutdown();
}

export def set_mode_with_title(title : String, width : Int, height : Int) : Surface {
    var window : sdl.Window = sdl.create_window(title, width, height);
    var renderer : sdl.Renderer = sdl.create_renderer(window);
    return Surface(window = window, renderer = renderer, width = width, height = height);
}

export def set_mode(width : Int, height : Int) : Surface {
    return set_mode_with_title("MuLang GUI", width, height);
}

export def flip(surface : Surface) : Unit {
    sdl.present(surface.renderer);
}

export def update(surface : Surface) : Unit {
    flip(surface);
}

export def maximize(surface : Surface) : Unit {
    sdl.maximize_window(surface.window);
}

export def close(surface : Surface) : Unit {
    sdl.destroy_renderer(surface.renderer);
    sdl.destroy_window(surface.window);
}
