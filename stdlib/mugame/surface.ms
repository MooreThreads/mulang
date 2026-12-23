module mugame.surface;

import mugame.sdl as sdl;
from mugame.color import Color;
from mugame.rect import Point, Rect;

export record Surface {
    renderer : sdl.Renderer,
    texture : sdl.Texture,
    width : Int,
    height : Int,
    is_screen : Bool
}

export def from_texture(renderer : sdl.Renderer, texture : sdl.Texture) : Surface {
    return Surface(
        renderer = renderer,
        texture = texture,
        width = texture.width,
        height = texture.height,
        is_screen = false
    );
}

export def make_screen(renderer : sdl.Renderer, width : Int, height : Int) : Surface {
    return Surface(
        renderer = renderer,
        texture = sdl.Texture(handle = 0, width = width, height = height),
        width = width,
        height = height,
        is_screen = true
    );
}

export def create(renderer : sdl.Renderer, width : Int, height : Int) : Surface {
    val texture = sdl.create_texture(renderer, width, height);
    sdl.clear_surface(renderer, texture, 0, 0, 0, 0);
    return from_texture(renderer, texture);
}

implement Surface {
    def get_width(self : Self) : Int {
        return self.width;
    }

    def get_height(self : Self) : Int {
        return self.height;
    }

    def get_size(self : Self) : Point {
        return Point(self.width, self.height);
    }

    def get_rect(self : Self) : Rect {
        return Rect(0, 0, self.width, self.height);
    }

    def fill(self : Self, value : Color) : Unit {
        sdl.clear_surface(self.renderer, self.texture, value.r, value.g, value.b, value.a);
    }

    def fill_rect(self : Self, value : Color, x : Int, y : Int, width : Int, height : Int) : Unit {
        sdl.fill_rect(self.renderer, self.texture, x, y, width, height, value.r, value.g, value.b, value.a);
    }

    def draw_rect(self : Self, value : Color, x : Int, y : Int, width : Int, height : Int, stroke : Int) : Unit {
        sdl.draw_rect(self.renderer, self.texture, x, y, width, height, stroke, value.r, value.g, value.b, value.a);
    }

    def line(self : Self, value : Color, x1 : Int, y1 : Int, x2 : Int, y2 : Int, width : Int) : Unit {
        sdl.draw_line(self.renderer, self.texture, x1, y1, x2, y2, width, value.r, value.g, value.b, value.a);
    }

    def blit(self : Self, source : Surface, x : Int, y : Int) : Unit {
        sdl.blit(self.renderer, self.texture, source.texture, x, y);
    }

    def blit_rect(self : Self, source : Surface, source_x : Int, source_y : Int, source_width : Int, source_height : Int, x : Int, y : Int) : Unit {
        sdl.blit_rect(self.renderer, self.texture, source.texture, source_x, source_y, source_width, source_height, x, y, source_width, source_height);
    }

    def blit_scaled(self : Self, source : Surface, x : Int, y : Int, width : Int, height : Int) : Unit {
        sdl.blit_scaled(self.renderer, self.texture, source.texture, x, y, width, height);
    }

    def blit_rotated(self : Self, source : Surface, angle : Double, x : Int, y : Int, width : Int, height : Int, flip : Int) : Unit {
        sdl.blit_rotated(self.renderer, self.texture, source.texture, angle, x, y, width, height, flip);
    }

    def set_alpha(self : Self, alpha : Int) : Unit {
        if (not self.is_screen) {
            sdl.set_texture_alpha(self.texture, alpha);
        }
    }

    def set_color_mod(self : Self, value : Color) : Unit {
        if (not self.is_screen) {
            sdl.set_texture_color(self.texture, value.r, value.g, value.b);
        }
    }

    def set_blend(self : Self, mode : Int) : Unit {
        if (not self.is_screen) {
            sdl.set_texture_blend(self.texture, mode);
        }
    }

    def set_clip(self : Self, x : Int, y : Int, width : Int, height : Int) : Unit {
        sdl.set_clip_rect(self.renderer, self.texture, x, y, width, height);
    }

    def clear_clip(self : Self) : Unit {
        sdl.clear_clip_rect(self.renderer, self.texture);
    }

    def get_at(self : Self, x : Int, y : Int) : Color {
        val packed = sdl.read_pixel(self.renderer, self.texture, x, y);
        return Color(
            (packed >> 24) & 255,
            (packed >> 16) & 255,
            (packed >> 8) & 255,
            packed & 255
        );
    }

    def save(self : Self, path : String) : Unit {
        sdl.save_png(self.renderer, self.texture, path);
    }

    def copy(self : Self) : Surface {
        val duplicate = create(self.renderer, self.width, self.height);
        if (not self.is_screen) {
            self.set_blend(0);
        }
        duplicate.blit(self, 0, 0);
        if (not self.is_screen) {
            self.set_blend(1);
        }
        return duplicate;
    }

    def subsurface(self : Self, x : Int, y : Int, width : Int, height : Int) : Surface {
        val piece = create(self.renderer, width, height);
        if (not self.is_screen) {
            self.set_blend(0);
        }
        piece.blit_rect(self, x, y, width, height, 0, 0);
        if (not self.is_screen) {
            self.set_blend(1);
        }
        return piece;
    }

    def destroy(self : Self) : Unit {
        if (not self.is_screen) {
            sdl.destroy_texture(self.texture);
        }
    }
}
