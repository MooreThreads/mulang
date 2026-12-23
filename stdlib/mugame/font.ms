module mugame.font;

import mugame.display as display;
import mugame.sdl as sdl;
import mugame.surface as surface;
import std.debug as debug;
from mugame.color import Color;
from mugame.rect import Point;
from mugame.surface import Surface;

export type Font = sdl.Font;

export def available() : Bool {
    return sdl.ttf_available();
}

export def load(path : String, size : Int) : Font {
    val watch = debug.stopwatch("mugame.font.load");
    val result = sdl.create_font(path, size);
    watch.mark("size=%d" % (size,));
    watch.finish();
    return result;
}

export def default_font(size : Int) : Font {
    val watch = debug.stopwatch("mugame.font.default_font");
    val result = sdl.create_font("", size);
    watch.mark("size=%d" % (size,));
    watch.finish();
    return result;
}

export def height(value : Font) : Int {
    return sdl.font_height(value);
}

export def ascent(value : Font) : Int {
    return sdl.font_ascent(value);
}

export def descent(value : Font) : Int {
    return sdl.font_descent(value);
}

export def size(value : Font, text : String) : Point {
    return Point(sdl.font_text_width(value, text), sdl.font_text_height(value, text));
}

export def render(value : Font, text : String, tint : Color) : Surface {
    val renderer = display.renderer();
    val texture = sdl.render_font_texture(renderer, value, tint.r, tint.g, tint.b, tint.a, text);
    return surface.from_texture(renderer, texture);
}

export def render_wrapped(value : Font, text : String, tint : Color, wrap_width : Int) : Surface {
    val renderer = display.renderer();
    val texture = sdl.render_font_texture_wrapped(renderer, value, tint.r, tint.g, tint.b, tint.a, wrap_width, text);
    return surface.from_texture(renderer, texture);
}

export def draw(target : Surface, value : Font, text : String, tint : Color, x : Int, y : Int) : Unit {
    val text_surface = render(value, text, tint);
    target.blit(text_surface, x, y);
    text_surface.destroy();
}

export def draw_centered(target : Surface, value : Font, text : String, tint : Color, center_x : Int, center_y : Int) : Unit {
    val measured = size(value, text);
    draw(target, value, text, tint, center_x - measured.x / 2, center_y - measured.y / 2);
}

export def destroy(value : Font) : Unit {
    sdl.destroy_font(value);
}
