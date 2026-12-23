module physics2d.math;

import std.math as sm;

# Small 2D math used by the physics engine.  All lengths are meters and all
# angles are radians unless a function name says otherwise.
#
# Vec2 and Rot fields are mutable so the solver can update a body in place
# without allocating a temporary for every impulse.  The public math helpers
# still return new values, and game code should treat vectors as value-like:
# copy x/y when a snapshot is needed instead of retaining a live reference.
#
# Mulang resolves top-level names in declaration order, so this module keeps
# leaf helpers first and composite operations after them.

export def pi() : Double {
    return 3.14159265358979323846;
}

export def epsilon() : Double {
    return 1.0e-9;
}

export def linear_slop() : Double {
    return 0.005;
}

export def min_double(a : Double, b : Double) : Double {
    if (a < b) {
        return a;
    }
    return b;
}

export def max_double(a : Double, b : Double) : Double {
    if (a < b) {
        return b;
    }
    return a;
}

export def abs_double(a : Double) : Double {
    if (a < 0.0) {
        return 0.0 - a;
    }
    return a;
}

export def clamp(value : Double, low : Double, high : Double) : Double {
    if (value < low) {
        return low;
    }
    if (high < value) {
        return high;
    }
    return value;
}

export def sign(value : Double) : Double {
    if (value < 0.0) {
        return 0.0 - 1.0;
    }
    if (0.0 < value) {
        return 1.0;
    }
    return 0.0;
}

export def lerp(a : Double, b : Double, t : Double) : Double {
    return a + (b - a) * t;
}

export def approx_zero(value : Double) : Bool {
    return abs_double(value) < epsilon();
}

export def almost_equal(a : Double, b : Double, tolerance : Double) : Bool {
    return abs_double(a - b) <= tolerance;
}

export record Vec2 {
    var x : Double,
    var y : Double
}

export record Rot {
    var s : Double,
    var c : Double
}

export record Transform {
    p : Vec2,
    q : Rot
}

export record AABB {
    lower : Vec2,
    upper : Vec2
}

export def vec2(x : Double, y : Double) : Vec2 {
    return Vec2(x = x, y = y);
}

export def zero() : Vec2 {
    return Vec2(x = 0.0, y = 0.0);
}

export def unit_x() : Vec2 {
    return Vec2(x = 1.0, y = 0.0);
}

export def unit_y() : Vec2 {
    return Vec2(x = 0.0, y = 1.0);
}

export def add(a : Vec2, b : Vec2) : Vec2 {
    return Vec2(x = a.x + b.x, y = a.y + b.y);
}

export def sub(a : Vec2, b : Vec2) : Vec2 {
    return Vec2(x = a.x - b.x, y = a.y - b.y);
}

export def scale(a : Vec2, s : Double) : Vec2 {
    return Vec2(x = a.x * s, y = a.y * s);
}

export def neg(a : Vec2) : Vec2 {
    return Vec2(x = 0.0 - a.x, y = 0.0 - a.y);
}

export def add_scaled(a : Vec2, b : Vec2, s : Double) : Vec2 {
    return Vec2(x = a.x + b.x * s, y = a.y + b.y * s);
}

export def sub_scaled(a : Vec2, b : Vec2, s : Double) : Vec2 {
    return Vec2(x = a.x - b.x * s, y = a.y - b.y * s);
}

export def mul(a : Vec2, b : Vec2) : Vec2 {
    return Vec2(x = a.x * b.x, y = a.y * b.y);
}

export def mid(a : Vec2, b : Vec2) : Vec2 {
    return Vec2(x = (a.x + b.x) * 0.5, y = (a.y + b.y) * 0.5);
}

export def dot(a : Vec2, b : Vec2) : Double {
    return a.x * b.x + a.y * b.y;
}

# 2D scalar cross product, z component of (a.x, a.y, 0) x (b.x, b.y, 0).
export def cross(a : Vec2, b : Vec2) : Double {
    return a.x * b.y - a.y * b.x;
}

# cross(scalar, vector): (-s * v.y, s * v.x).  Used for angular velocity
# times a lever arm.
export def cross_scalar_vec(s : Double, v : Vec2) : Vec2 {
    return Vec2(x = 0.0 - s * v.y, y = s * v.x);
}

# cross(vector, scalar): (s * v.y, -s * v.x).
export def cross_vec_scalar(v : Vec2, s : Double) : Vec2 {
    return Vec2(x = s * v.y, y = 0.0 - s * v.x);
}

export def length_squared(a : Vec2) : Double {
    return a.x * a.x + a.y * a.y;
}

export def length(a : Vec2) : Double {
    return sm.sqrt(length_squared(a));
}

export def sqrt_value(value : Double) : Double {
    return sm.sqrt(value);
}

export def distance(a : Vec2, b : Vec2) : Double {
    return length(sub(a, b));
}

export def normalize(a : Vec2) : Vec2 {
    val len = length(a);
    if (len < epsilon()) {
        return zero();
    }
    val inv = 1.0 / len;
    return Vec2(x = a.x * inv, y = a.y * inv);
}

export def normalize_or(a : Vec2, fallback : Vec2) : Vec2 {
    val len = length(a);
    if (len < epsilon()) {
        return fallback;
    }
    val inv = 1.0 / len;
    return Vec2(x = a.x * inv, y = a.y * inv);
}

export def rot(angle : Double) : Rot {
    return Rot(s = sm.sin(angle), c = sm.cos(angle));
}

export def rot_identity() : Rot {
    return Rot(s = 0.0, c = 1.0);
}

# Compose two rotations: result applies b first, then a.
export def rot_mul(a : Rot, b : Rot) : Rot {
    return Rot(
        s = a.s * b.c + a.c * b.s,
        c = a.c * b.c - a.s * b.s
    );
}

# Apply a small rotation in place.  Used by the position solver, where many
# tiny corrections would otherwise allocate a Rot and call sin/cos each time.
# The result is renormalized to avoid drifting away from a unit rotation.
export def rotate_small(q : Rot, delta : Double) : Unit {
    val old_s = q.s;
    val old_c = q.c;
    val next_s = old_s + old_c * delta;
    val next_c = old_c - old_s * delta;
    val length = sm.sqrt(next_s * next_s + next_c * next_c);
    if (length < epsilon()) {
        q.s = 0.0;
        q.c = 1.0;
        return unit;
    }
    val inv = 1.0 / length;
    q.s = next_s * inv;
    q.c = next_c * inv;
}

export def rot_rotate(q : Rot, v : Vec2) : Vec2 {
    return Vec2(
        x = q.c * v.x - q.s * v.y,
        y = q.s * v.x + q.c * v.y
    );
}

export def rot_unrotate(q : Rot, v : Vec2) : Vec2 {
    return Vec2(
        x = q.c * v.x + q.s * v.y,
        y = 0.0 - q.s * v.x + q.c * v.y
    );
}

export def rot_angle(q : Rot) : Double {
    return sm.atan2(q.s, q.c);
}

export def transform(p : Vec2, q : Rot) : Transform {
    return Transform(p = p, q = q);
}

export def tf_point(t : Transform, p : Vec2) : Vec2 {
    return add(t.p, rot_rotate(t.q, p));
}

export def tf_vector(t : Transform, v : Vec2) : Vec2 {
    return rot_rotate(t.q, v);
}

export def tf_inverse_point(t : Transform, p : Vec2) : Vec2 {
    return rot_unrotate(t.q, sub(p, t.p));
}

export def aabb(lower_x : Double, lower_y : Double, upper_x : Double, upper_y : Double) : AABB {
    return AABB(
        lower = Vec2(x = lower_x, y = lower_y),
        upper = Vec2(x = upper_x, y = upper_y)
    );
}

export def aabb_from_points(a : Vec2, b : Vec2) : AABB {
    return AABB(
        lower = Vec2(x = min_double(a.x, b.x), y = min_double(a.y, b.y)),
        upper = Vec2(x = max_double(a.x, b.x), y = max_double(a.y, b.y))
    );
}

export def aabb_combine(a : AABB, b : AABB) : AABB {
    return AABB(
        lower = Vec2(x = min_double(a.lower.x, b.lower.x), y = min_double(a.lower.y, b.lower.y)),
        upper = Vec2(x = max_double(a.upper.x, b.upper.x), y = max_double(a.upper.y, b.upper.y))
    );
}

export def aabb_overlap(a : AABB, b : AABB) : Bool {
    return not (b.upper.x < a.lower.x or a.upper.x < b.lower.x
        or b.upper.y < a.lower.y or a.upper.y < b.lower.y);
}

export def aabb_contains_point(a : AABB, p : Vec2) : Bool {
    return a.lower.x <= p.x and p.x <= a.upper.x
        and a.lower.y <= p.y and p.y <= a.upper.y;
}

export def aabb_contains(a : AABB, b : AABB) : Bool {
    return a.lower.x <= b.lower.x and a.lower.y <= b.lower.y
        and b.upper.x <= a.upper.x and b.upper.y <= a.upper.y;
}

export def aabb_center(a : AABB) : Vec2 {
    return Vec2(
        x = (a.lower.x + a.upper.x) * 0.5,
        y = (a.lower.y + a.upper.y) * 0.5
    );
}

export def aabb_extents(a : AABB) : Vec2 {
    return Vec2(
        x = (a.upper.x - a.lower.x) * 0.5,
        y = (a.upper.y - a.lower.y) * 0.5
    );
}

# Solve the symmetric 2x2 system
#   [k11 k12] [x] = [bx]
#   [k12 k22] [y]   [by]
# A singular system produces the zero vector; constraint code treats that as
# "no impulse", which is safer than propagating infinities.
export def solve22(k11 : Double, k12 : Double, k22 : Double, bx : Double, by : Double) : Vec2 {
    val det = k11 * k22 - k12 * k12;
    if (abs_double(det) < epsilon()) {
        return zero();
    }
    val inv_det = 1.0 / det;
    return Vec2(
        x = inv_det * (k22 * bx - k12 * by),
        y = inv_det * (k11 * by - k12 * bx)
    );
}

# Effective mass of a point constraint along `axis` at lever arms rA and rB.
export def point_mass(inv_mass_a : Double, inv_inertia_a : Double, r_a : Vec2,
        inv_mass_b : Double, inv_inertia_b : Double, r_b : Vec2, axis : Vec2) : Double {
    val cross_a = cross(r_a, axis);
    val cross_b = cross(r_b, axis);
    val k = inv_mass_a + inv_mass_b
        + inv_inertia_a * cross_a * cross_a
        + inv_inertia_b * cross_b * cross_b;
    if (k < epsilon()) {
        return 0.0;
    }
    return 1.0 / k;
}

# Symmetric 2x2 effective mass matrix for a point-to-point constraint.
export def point_block(inv_mass_a : Double, inv_inertia_a : Double, r_a : Vec2,
        inv_mass_b : Double, inv_inertia_b : Double, r_b : Vec2) : Array[Double] {
    val result = new Array[Double](3, 0.0);
    result[0] = inv_mass_a + inv_mass_b + inv_inertia_a * r_a.y * r_a.y
        + inv_inertia_b * r_b.y * r_b.y;
    result[1] = 0.0 - inv_inertia_a * r_a.x * r_a.y - inv_inertia_b * r_b.x * r_b.y;
    result[2] = inv_mass_a + inv_mass_b + inv_inertia_a * r_a.x * r_a.x
        + inv_inertia_b * r_b.x * r_b.x;
    return result;
}

# Signed area of a polygon; positive for counter-clockwise winding.
export def polygon_area(vertices : Array[Vec2]) : Double {
    val count = vertices.length();
    var area = 0.0;
    for (i in 0:count) {
        val a = vertices[i];
        val b = vertices[(i + 1) % count];
        area = area + a.x * b.y - a.y * b.x;
    }
    return area * 0.5;
}

# Polygon centroid for a closed, non-degenerate polygon.
export def polygon_centroid(vertices : Array[Vec2]) : Vec2 {
    val count = vertices.length();
    if (count == 0) {
        return zero();
    }
    var area = 0.0;
    var cx = 0.0;
    var cy = 0.0;
    for (i in 0:count) {
        val a = vertices[i];
        val b = vertices[(i + 1) % count];
        val cross_ab = a.x * b.y - a.y * b.x;
        area = area + cross_ab;
        cx = cx + (a.x + b.x) * cross_ab;
        cy = cy + (a.y + b.y) * cross_ab;
    }
    if (abs_double(area) < epsilon()) {
        return zero();
    }
    val factor = 1.0 / (3.0 * area);
    return Vec2(x = cx * factor, y = cy * factor);
}
