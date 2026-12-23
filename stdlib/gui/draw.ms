module gui.draw;

import gui.text_cache as text_cache;
import ui.sdl as sdl;
from gui.color import Color;
from gui.display import Surface;

export type TextDrawResult = text_cache.TextTextureResult;

def use_color(surface : Surface, color : Color) : Unit {
    sdl.set_draw_color(surface.renderer, color.r, color.g, color.b, color.a);
}

def outline_rect(surface : Surface, x : Int, y : Int, w : Int, h : Int, width : Int) : Unit {
    if (width < 1 or w < 1 or h < 1) {
        return unit;
    }

    if (w < width + width + 1 or h < width + width + 1) {
        sdl.fill_rect(surface.renderer, x, y, w, h);
        return unit;
    }

    sdl.fill_rect(surface.renderer, x, y, w, width);
    sdl.fill_rect(surface.renderer, x, y + h - width, w, width);
    sdl.fill_rect(surface.renderer, x, y + width, width, h - width - width);
    sdl.fill_rect(surface.renderer, x + w - width, y + width, width, h - width - width);
}

export def fill(surface : Surface, color : Color) : Unit {
    use_color(surface, color);
    sdl.clear(surface.renderer);
}

export def rect(surface : Surface, color : Color, x : Int, y : Int, w : Int, h : Int, width : Int) : Unit {
    use_color(surface, color);
    if (width < 1) {
        sdl.fill_rect(surface.renderer, x, y, w, h);
        return unit;
    }
    outline_rect(surface, x, y, w, h, width);
}

export def square(surface : Surface, color : Color, x : Int, y : Int, size : Int, width : Int) : Unit {
    rect(surface, color, x, y, size, size, width);
}

export def line(surface : Surface, color : Color, x1 : Int, y1 : Int, x2 : Int, y2 : Int) : Unit {
    use_color(surface, color);
    sdl.draw_line(surface.renderer, x1, y1, x2, y2);
}

export def circle(surface : Surface, color : Color, x : Int, y : Int, radius : Int, width : Int) : Unit {
    use_color(surface, color);
    if (width < 1) {
        sdl.fill_circle(surface.renderer, x, y, radius);
        return unit;
    }
    sdl.draw_circle(surface.renderer, x, y, radius, width);
}

export def text(surface : Surface, color : Color, x : Int, y : Int, scale : Int, value : String) : Unit {
    use_color(surface, color);
    sdl.draw_text(surface.renderer, x, y, scale, value);
}

export def ttf_text(surface : Surface, color : Color, font : sdl.Font, x : Int, y : Int, value : String) : Unit {
    use_color(surface, color);
    sdl.draw_ttf_text(surface.renderer, font, x, y, value);
}

export def cached_ttf_text(surface : Surface, cache : text_cache.TextTextureCache, color : Color, font : sdl.Font, x : Int, y : Int, value : String) : TextDrawResult {
    var result : text_cache.TextTextureResult = text_cache.get_or_create(surface, cache, font, color, value);
    sdl.draw_texture(surface.renderer, result.texture, x, y);
    return result;
}
