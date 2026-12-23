module mugame.draw;

import mugame.rect as geometry;
import mugame.sdl as sdl;
import std.binary as binary;
from mugame.color import Color;
from mugame.rect import Point;
from mugame.surface import Surface;

def encode_points(points : Array[Point]) : String {
    var encoded = "";
    for (i in 0:points.length()) {
        encoded = encoded + binary.int64_le(points[i].x) + binary.int64_le(points[i].y);
    }
    return encoded;
}

export def fill(target : Surface, value : Color) : Unit {
    target.fill(value);
}

export def fill_rect(target : Surface, value : Color, x : Int, y : Int, width : Int, height : Int) : Unit {
    target.fill_rect(value, x, y, width, height);
}

export def rect(target : Surface, value : Color, x : Int, y : Int, width : Int, height : Int, stroke : Int) : Unit {
    target.draw_rect(value, x, y, width, height, stroke);
}

export def line(target : Surface, value : Color, x1 : Int, y1 : Int, x2 : Int, y2 : Int, width : Int) : Unit {
    sdl.draw_line(target.renderer, target.texture, x1, y1, x2, y2, width, value.r, value.g, value.b, value.a);
}

export def lines(target : Surface, value : Color, points : Array[Point], width : Int, closed : Bool) : Unit {
    if (points.length() < 2) {
        return unit;
    }
    val last = points.length() - 1;
    for (i in 0:last) {
        line(target, value, points[i].x, points[i].y, points[i + 1].x, points[i + 1].y, width);
    }
    if (closed) {
        line(target, value, points[last].x, points[last].y, points[0].x, points[0].y, width);
    }
}

export def point(target : Surface, value : Color, x : Int, y : Int, size : Int) : Unit {
    sdl.draw_point(target.renderer, target.texture, x, y, size, value.r, value.g, value.b, value.a);
}

export def circle(target : Surface, value : Color, x : Int, y : Int, radius : Int, stroke : Int) : Unit {
    sdl.draw_circle(target.renderer, target.texture, x, y, radius, stroke, value.r, value.g, value.b, value.a);
}

export def ellipse(target : Surface, value : Color, x : Int, y : Int, radius_x : Int, radius_y : Int, stroke : Int) : Unit {
    sdl.draw_ellipse(target.renderer, target.texture, x, y, radius_x, radius_y, stroke, value.r, value.g, value.b, value.a);
}

export def polygon(target : Surface, value : Color, points : Array[Point], stroke : Int) : Unit {
    val encoded = encode_points(points);
    if (stroke < 1) {
        sdl.fill_polygon(target.renderer, target.texture, encoded, value.r, value.g, value.b, value.a);
    } else {
        sdl.draw_polygon(target.renderer, target.texture, encoded, stroke, value.r, value.g, value.b, value.a);
    }
}

export def triangle(target : Surface, value : Color, a : Point, b : Point, c : Point, stroke : Int) : Unit {
    val points = new Array[Point](3, a);
    points[0] = a;
    points[1] = b;
    points[2] = c;
    polygon(target, value, points, stroke);
}

export def box(target : Surface, value : Color, area : geometry.Rect, stroke : Int) : Unit {
    rect(target, value, area.x, area.y, area.w, area.h, stroke);
}
