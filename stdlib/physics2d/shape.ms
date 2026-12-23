module physics2d.shape;

import physics2d.math as m;
from physics2d.math import Vec2;

# Shapes are immutable and expressed in body-local coordinates.  A body may
# own several fixtures, so compound bodies are built by adding more than one
# shape with different local offsets.
#
#   Circle  { center, radius }
#   Polygon { vertices, normals, centroid }
#
# Polygon vertices are stored counter-clockwise and are always the convex hull
# of the points passed to `polygon`.  Invalid input (fewer than three
# non-collinear points) produces an empty polygon, which never collides; this
# keeps the API total without exceptions.
#
# Mulang resolves top-level names in declaration order; leaf helpers therefore
# precede the constructors that use them.

export data Shape =
    Circle { center : Vec2, radius : Double }
  | Polygon { vertices : Array[Vec2], normals : Array[Vec2], centroid : Vec2 };

export record MassData {
    mass : Double,
    inertia : Double,
    center : Vec2
}

export def shape_kind(shape : Shape) : Int {
    match shape {
        case Circle { center, radius } => return 0;
        case Polygon { vertices, normals, centroid } => return 1;
    }
}

export def shape_radius(shape : Shape) : Double {
    match shape {
        case Circle { center, radius } => return radius;
        case Polygon { vertices, normals, centroid } => return 0.0;
    }
}

export def shape_center(shape : Shape) : Vec2 {
    match shape {
        case Circle { center, radius } => return center;
        case Polygon { vertices, normals, centroid } => return centroid;
    }
}

export def shape_vertices(shape : Shape) : Array[Vec2] {
    match shape {
        case Circle { center, radius } => return new Array[Vec2](0, m.zero());
        case Polygon { vertices, normals, centroid } => return vertices;
    }
}

def point_less(a : Vec2, b : Vec2) : Bool {
    return a.x < b.x or (a.x == b.x and a.y < b.y);
}

def cross_three(a : Vec2, b : Vec2, c : Vec2) : Double {
    return (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
}

def sort_points(points : Array[Vec2]) : Array[Vec2] {
    val result = new Array[Vec2](points.length(), m.zero());
    for (i in 0:points.length()) {
        result[i] = points[i];
    }
    for (i in 1:points.length()) {
        val value = result[i];
        var j = i - 1;
        while (0 <= j and point_less(value, result[j])) {
            result[j + 1] = result[j];
            j = j - 1;
        }
        result[j + 1] = value;
    }
    return result;
}

def trim(points : Array[Vec2], count : Int) : Array[Vec2] {
    val result = new Array[Vec2](count, m.zero());
    for (i in 0:count) {
        result[i] = points[i];
    }
    return result;
}

def build_half(sorted : Array[Vec2], forward : Bool) : Array[Vec2] {
    val n = sorted.length();
    val out = new Array[Vec2](n, m.zero());
    var count = 0;
    for (step in 0:n) {
        var index = step;
        if (not forward) {
            index = n - 1 - step;
        }
        val point = sorted[index];
        while (2 <= count and cross_three(out[count - 2], out[count - 1], point) <= 0.0) {
            count = count - 1;
        }
        out[count] = point;
        count = count + 1;
    }
    return trim(out, count);
}

def reverse_points(points : Array[Vec2]) : Array[Vec2] {
    val n = points.length();
    val out = new Array[Vec2](n, m.zero());
    for (i in 0:n) {
        out[i] = points[n - 1 - i];
    }
    return out;
}

# Convex hull of `points`, returned counter-clockwise.  Duplicate and collinear
# points are removed.  Fewer than three remaining vertices gives an empty array.
export def convex_hull(points : Array[Vec2]) : Array[Vec2] {
    if (points.length() < 3) {
        return new Array[Vec2](0, m.zero());
    }
    val sorted = sort_points(points);
    val lower = build_half(sorted, true);
    val upper = build_half(sorted, false);
    # The last point of each half is the first point of the other half.
    if (lower.length() < 2 or upper.length() < 2) {
        return new Array[Vec2](0, m.zero());
    }
    val total = lower.length() + upper.length() - 2;
    val hull = new Array[Vec2](total, m.zero());
    var count = 0;
    for (i in 0:lower.length() - 1) {
        hull[count] = lower[i];
        count = count + 1;
    }
    for (i in 0:upper.length() - 1) {
        hull[count] = upper[i];
        count = count + 1;
    }
    val result = trim(hull, count);
    if (result.length() < 3 or m.abs_double(m.polygon_area(result)) < m.epsilon()) {
        return new Array[Vec2](0, m.zero());
    }
    if (m.polygon_area(result) < 0.0) {
        return reverse_points(result);
    }
    return result;
}

export def compute_normals(vertices : Array[Vec2]) : Array[Vec2] {
    val n = vertices.length();
    val normals = new Array[Vec2](n, m.zero());
    for (i in 0:n) {
        val next = (i + 1) % n;
        val edge = m.sub(vertices[next], vertices[i]);
        normals[i] = m.normalize(m.vec2(edge.y, 0.0 - edge.x));
    }
    return normals;
}

export def circle_at(x : Double, y : Double, radius : Double) : Shape {
    var safe_radius = radius;
    if (safe_radius < 0.001) {
        safe_radius = 0.001;
    }
    return Circle(center = m.vec2(x, y), radius = safe_radius);
}

export def circle(radius : Double) : Shape {
    return circle_at(0.0, 0.0, radius);
}

export def box_at(half_width : Double, half_height : Double, x : Double, y : Double, angle : Double) : Shape {
    var hx = half_width;
    var hy = half_height;
    if (hx < 0.001) {
        hx = 0.001;
    }
    if (hy < 0.001) {
        hy = 0.001;
    }
    val local = new Array[Vec2](4, m.zero());
    local[0] = m.vec2(0.0 - hx, 0.0 - hy);
    local[1] = m.vec2(hx, 0.0 - hy);
    local[2] = m.vec2(hx, hy);
    local[3] = m.vec2(0.0 - hx, hy);
    val rotation = m.rot(angle);
    val vertices = new Array[Vec2](4, m.zero());
    for (i in 0:4) {
        vertices[i] = m.add(m.vec2(x, y), m.rot_rotate(rotation, local[i]));
    }
    return Polygon(
        vertices = vertices,
        normals = compute_normals(vertices),
        centroid = m.polygon_centroid(vertices)
    );
}

export def box(half_width : Double, half_height : Double) : Shape {
    return box_at(half_width, half_height, 0.0, 0.0, 0.0);
}

export def polygon(points : Array[Vec2]) : Shape {
    val hull = convex_hull(points);
    return Polygon(
        vertices = hull,
        normals = compute_normals(hull),
        centroid = m.polygon_centroid(hull)
    );
}

export def polygon_ok(points : Array[Vec2]) : Bool {
    return 3 <= convex_hull(points).length();
}

export def shape_aabb(shape : Shape, position : Vec2, rotation : m.Rot) : m.AABB {
    match shape {
        case Circle { center, radius } => {
            val world_center = m.add(position, m.rot_rotate(rotation, center));
            return m.aabb(
                world_center.x - radius, world_center.y - radius,
                world_center.x + radius, world_center.y + radius
            );
        }
        case Polygon { vertices, normals, centroid } => {
            if (vertices.length() == 0) {
                return m.aabb(position.x, position.y, position.x, position.y);
            }
            var lower_x = 0.0;
            var lower_y = 0.0;
            var upper_x = 0.0;
            var upper_y = 0.0;
            for (i in 0:vertices.length()) {
                val world = m.add(position, m.rot_rotate(rotation, vertices[i]));
                if (i == 0) {
                    lower_x = world.x;
                    lower_y = world.y;
                    upper_x = world.x;
                    upper_y = world.y;
                } else {
                    lower_x = m.min_double(lower_x, world.x);
                    lower_y = m.min_double(lower_y, world.y);
                    upper_x = m.max_double(upper_x, world.x);
                    upper_y = m.max_double(upper_y, world.y);
                }
            }
            return m.aabb(lower_x, lower_y, upper_x, upper_y);
        }
    }
}

export def point_in_shape(shape : Shape, point : Vec2) : Bool {
    match shape {
        case Circle { center, radius } => {
            return m.length_squared(m.sub(point, center)) <= radius * radius;
        }
        case Polygon { vertices, normals, centroid } => {
            if (vertices.length() < 3) {
                return false;
            }
            for (i in 0:vertices.length()) {
                val offset = m.sub(point, vertices[i]);
                if (0.0 < m.dot(normals[i], offset)) {
                    return false;
                }
            }
            return true;
        }
    }
}

def polygon_inertia(vertices : Array[Vec2], density : Double) : Double {
    val n = vertices.length();
    if (n < 3) {
        return 0.0;
    }
    val centroid = m.polygon_centroid(vertices);
    var numerator = 0.0;
    for (i in 0:n) {
        val a = m.sub(vertices[i], centroid);
        val b = m.sub(vertices[(i + 1) % n], centroid);
        val cross_ab = a.x * b.y - a.y * b.x;
        numerator = numerator + cross_ab * (m.dot(a, a) + m.dot(a, b) + m.dot(b, b));
    }
    return density * m.abs_double(numerator) / 12.0;
}

export def mass_data(shape : Shape, density : Double) : MassData {
    if (density <= 0.0) {
        return MassData(mass = 0.0, inertia = 0.0, center = m.zero());
    }
    match shape {
        case Circle { center, radius } => {
            val mass = density * m.pi() * radius * radius;
            val inertia = mass * radius * radius * 0.5;
            return MassData(mass = mass, inertia = inertia, center = center);
        }
        case Polygon { vertices, normals, centroid } => {
            val area = m.abs_double(m.polygon_area(vertices));
            val mass = density * area;
            val inertia = polygon_inertia(vertices, density);
            return MassData(mass = mass, inertia = inertia, center = centroid);
        }
    }
}
