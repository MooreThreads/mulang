module mugame.rect;

export record Point {
    x : Int,
    y : Int
}

export record Rect {
    x : Int,
    y : Int,
    w : Int,
    h : Int
}

export def point(x : Int, y : Int) : Point {
    return Point(x, y);
}

export def rect(x : Int, y : Int, w : Int, h : Int) : Rect {
    return Rect(x, y, w, h);
}

export def left(value : Rect) : Int {
    return value.x;
}

export def top(value : Rect) : Int {
    return value.y;
}

export def right(value : Rect) : Int {
    return value.x + value.w;
}

export def bottom(value : Rect) : Int {
    return value.y + value.h;
}

export def center_x(value : Rect) : Int {
    return value.x + value.w / 2;
}

export def center_y(value : Rect) : Int {
    return value.y + value.h / 2;
}

export def center(value : Rect) : Point {
    return Point(value.x + value.w / 2, value.y + value.h / 2);
}

export def collide(a : Rect, b : Rect) : Bool {
    return a.x < b.x + b.w and b.x < a.x + a.w and a.y < b.y + b.h and b.y < a.y + a.h;
}

export def colliderect(a : Rect, b : Rect) : Bool {
    return collide(a, b);
}

export def collidepoint(a : Rect, x : Int, y : Int) : Bool {
    return a.x <= x and x < a.x + a.w and a.y <= y and y < a.y + a.h;
}

export def contains(a : Rect, b : Rect) : Bool {
    return a.x <= b.x and a.y <= b.y and b.x + b.w <= a.x + a.w and b.y + b.h <= a.y + a.h;
}

export def inflate(a : Rect, dx : Int, dy : Int) : Rect {
    return Rect(a.x - dx, a.y - dy, a.w + dx + dx, a.h + dy + dy);
}

export def move(a : Rect, dx : Int, dy : Int) : Rect {
    return Rect(a.x + dx, a.y + dy, a.w, a.h);
}

def min_int(a : Int, b : Int) : Int {
    if (a < b) { return a; }
    return b;
}

def max_int(a : Int, b : Int) : Int {
    if (a > b) { return a; }
    return b;
}

export def union(a : Rect, b : Rect) : Rect {
    val x = min_int(a.x, b.x);
    val y = min_int(a.y, b.y);
    val right_edge = max_int(a.x + a.w, b.x + b.w);
    val bottom_edge = max_int(a.y + a.h, b.y + b.h);
    return Rect(x, y, right_edge - x, bottom_edge - y);
}

export def intersection(a : Rect, b : Rect) : Rect {
    val x = max_int(a.x, b.x);
    val y = max_int(a.y, b.y);
    val right_edge = min_int(a.x + a.w, b.x + b.w);
    val bottom_edge = min_int(a.y + a.h, b.y + b.h);
    val width = max_int(0, right_edge - x);
    val height = max_int(0, bottom_edge - y);
    return Rect(x, y, width, height);
}

export def from_points(points : Array[Point]) : Rect {
    if (points.length() == 0) {
        return Rect(0, 0, 0, 0);
    }
    var min_x = points[0].x;
    var min_y = points[0].y;
    var max_x = points[0].x;
    var max_y = points[0].y;
    for (i in 0:points.length()) {
        val current = points[i];
        if (current.x < min_x) { min_x = current.x; }
        if (current.y < min_y) { min_y = current.y; }
        if (max_x < current.x) { max_x = current.x; }
        if (max_y < current.y) { max_y = current.y; }
    }
    return Rect(min_x, min_y, max_x - min_x, max_y - min_y);
}
