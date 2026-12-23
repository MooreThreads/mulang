module mugame.color;

export record Color {
    r : Int,
    g : Int,
    b : Int,
    a : Int
}

def channel(value : Int) : Int {
    if (value < 0) {
        return 0;
    }
    if (255 < value) {
        return 255;
    }
    return value;
}

export def rgb(r : Int, g : Int, b : Int) : Color {
    return Color(channel(r), channel(g), channel(b), 255);
}

export def rgba(r : Int, g : Int, b : Int, a : Int) : Color {
    return Color(channel(r), channel(g), channel(b), channel(a));
}

export def hex(value : Int) : Color {
    return Color((value >> 16) & 255, (value >> 8) & 255, value & 255, 255);
}

export def gray(value : Int) : Color {
    return rgb(value, value, value);
}

export def with_alpha(value : Color, alpha : Int) : Color {
    return rgba(value.r, value.g, value.b, alpha);
}

export def mix(left : Color, right : Color, amount : Int) : Color {
    var t : Int = channel(amount);
    return Color(
        left.r + (right.r - left.r) * t / 255,
        left.g + (right.g - left.g) * t / 255,
        left.b + (right.b - left.b) * t / 255,
        left.a + (right.a - left.a) * t / 255
    );
}

export val BLACK : Color = Color(0, 0, 0, 255);
export val WHITE : Color = Color(255, 255, 255, 255);
export val RED : Color = Color(255, 0, 0, 255);
export val GREEN : Color = Color(0, 255, 0, 255);
export val BLUE : Color = Color(0, 0, 255, 255);
export val YELLOW : Color = Color(255, 255, 0, 255);
export val CYAN : Color = Color(0, 255, 255, 255);
export val MAGENTA : Color = Color(255, 0, 255, 255);
export val TRANSPARENT : Color = Color(0, 0, 0, 0);
