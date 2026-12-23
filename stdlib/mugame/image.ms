module mugame.image;

import mugame.display as display;
import mugame.sdl as sdl;
import mugame.surface as surface;
import std.debug as debug;
from mugame.color import Color;
from mugame.surface import Surface;

def color_key(value : Color) : Int {
    return (value.r << 16) | (value.g << 8) | value.b;
}

export def load(path : String) : Surface {
    val watch = debug.stopwatch("mugame.image.load");
    val renderer = display.renderer();
    watch.mark("renderer");
    val texture = sdl.load_texture(renderer, path, -1);
    watch.mark("decode " + path);
    val result = surface.from_texture(renderer, texture);
    watch.finish();
    return result;
}

export def load_colorkey(path : String, key : Color) : Surface {
    val watch = debug.stopwatch("mugame.image.load_colorkey");
    val renderer = display.renderer();
    watch.mark("renderer");
    val texture = sdl.load_texture(renderer, path, color_key(key));
    watch.mark("decode " + path);
    val result = surface.from_texture(renderer, texture);
    watch.finish();
    return result;
}

export def create(width : Int, height : Int) : Surface {
    return surface.create(display.renderer(), width, height);
}

export def save(target : Surface, path : String) : Unit {
    target.save(path);
}
