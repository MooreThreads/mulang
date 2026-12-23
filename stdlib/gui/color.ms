module gui.color;

export record Color {
    r : Int,
    g : Int,
    b : Int,
    a : Int
}

export def rgba(r : Int, g : Int, b : Int, a : Int) : Color {
    return Color(r = r, g = g, b = b, a = a);
}

export def rgb(r : Int, g : Int, b : Int) : Color {
    return rgba(r, g, b, 255);
}
