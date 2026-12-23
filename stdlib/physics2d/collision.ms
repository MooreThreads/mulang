module physics2d.collision;

import physics2d.math as m;
import physics2d.fixture as fixture;
from physics2d.math import Vec2;
from physics2d.fixture import Fixture;

# Narrow-phase collision detection.  A manifold stores contact points on both
# surfaces:
#
#   normal  : unit vector pointing from fixture A to fixture B
#   point_a : world point on A's surface
#   point_b : world point on B's surface
#
# The signed separation is dot(point_b - point_a, normal); negative values
# mean penetration.  Keeping both surface points makes it possible to cache
# contacts and to run a position solver that recomputes separation from local
# anchors after each correction.
#
# Only convex circles and convex polygons are supported.  Polygon sets are
# convex-hulled by physics2d.shape, and a degenerate polygon has no contacts.

# Contacts persist while the gap between surfaces is at most this margin.  It
# is slightly larger than the position-solver slop so a resting body never
# loses its contact for a frame after position correction pushes it apart.
export def contact_margin() : Double {
    return 0.003;
}

export record ManifoldPoint {
    var point_a : Vec2,
    var point_b : Vec2,
    var id : Int
}

export record Manifold {
    var point_count : Int,
    var points : Array[ManifoldPoint],
    var normal : Vec2
}

record Separation {
    index : Int,
    separation : Double
}

record ClipVertex {
    v : Vec2,
    id : Int
}

record ClipResult {
    count : Int,
    v0 : ClipVertex,
    v1 : ClipVertex
}

export record RayCast {
    var hit : Bool,
    var fraction : Double,
    var point : Vec2,
    var normal : Vec2
}

export def empty_manifold_point() : ManifoldPoint {
    return ManifoldPoint(point_a = m.zero(), point_b = m.zero(), id = 0);
}

export def empty_manifold() : Manifold {
    return Manifold(
        point_count = 0,
        points = new Array[ManifoldPoint](2, empty_manifold_point()),
        normal = m.unit_x()
    );
}

def manifold_add(manifold : Manifold, point_a : Vec2, point_b : Vec2, id : Int) : Unit {
    if (2 <= manifold.point_count) {
        return unit;
    }
    val point = manifold.points[manifold.point_count];
    point.point_a = point_a;
    point.point_b = point_b;
    point.id = id;
    manifold.point_count = manifold.point_count + 1;
}

def flip_manifold(manifold : Manifold) : Unit {
    for (i in 0:manifold.point_count) {
        val point = manifold.points[i];
        val saved = point.point_a;
        point.point_a = point.point_b;
        point.point_b = saved;
    }
    manifold.normal = m.neg(manifold.normal);
}

export def empty_ray_cast() : RayCast {
    return RayCast(
        hit = false,
        fraction = 1.0,
        point = m.zero(),
        normal = m.zero()
    );
}

# Circle vs circle.  When the centers coincide an arbitrary horizontal normal
# is used so the solver can still push the bodies apart.
def collide_circle_circle(a : Fixture, b : Fixture) : Manifold {
    val manifold = empty_manifold();
    val delta = m.sub(b.world_center, a.world_center);
    val radius_sum = a.radius + b.radius;
    val distance_squared = m.length_squared(delta);
    val reach = radius_sum + contact_margin();
    if (reach * reach < distance_squared) {
        return manifold;
    }
    val distance = m.length(delta);
    var normal = m.unit_x();
    if (m.epsilon() < distance) {
        normal = m.scale(delta, 1.0 / distance);
    }
    manifold.normal = normal;
    val point_a = m.add(a.world_center, m.scale(normal, a.radius));
    val point_b = m.sub(b.world_center, m.scale(normal, b.radius));
    manifold_add(manifold, point_a, point_b, 0);
    return manifold;
}

# For every edge of `reference`, take the minimum separation of all vertices
# of `incident`; the edge with the largest such minimum is the reference face.
def find_max_separation(reference : Fixture, incident : Fixture) : Separation {
    var best_index = 0;
    var best = 0.0 - 1.0e30;
    val reference_count = reference.world_normals.length();
    val incident_count = incident.world_vertices.length();
    for (i in 0:reference_count) {
        val normal = reference.world_normals[i];
        val origin = reference.world_vertices[i];
        var minimum = 1.0e30;
        for (j in 0:incident_count) {
            val separation = m.dot(normal, m.sub(incident.world_vertices[j], origin));
            if (separation < minimum) {
                minimum = separation;
            }
        }
        if (best < minimum) {
            best = minimum;
            best_index = i;
        }
    }
    return Separation(index = best_index, separation = best);
}

# Polygon (A) vs circle (B).  The returned normal always points from the
# polygon toward the circle.
def collide_polygon_circle(a : Fixture, b : Fixture) : Manifold {
    val manifold = empty_manifold();
    val count = a.world_normals.length();
    if (count < 3) {
        return manifold;
    }
    val center = b.world_center;
    val radius = b.radius;
    var best_index = 0;
    var best_separation = 0.0 - 1.0e30;
    for (i in 0:count) {
        val separation = m.dot(a.world_normals[i], m.sub(center, a.world_vertices[i]));
        if (best_separation < separation) {
            best_separation = separation;
            best_index = i;
        }
    }
    if (radius + contact_margin() < best_separation) {
        return manifold;
    }
    val normal = a.world_normals[best_index];
    var point_a = m.zero();
    var point_b = m.zero();
    var contact_normal = normal;
    if (best_separation < m.epsilon()) {
        # Center is inside (or exactly on) the polygon.  Project it onto the
        # reference edge and encode the full penetration depth.
        point_a = m.sub(center, m.scale(normal, best_separation));
        point_b = m.sub(center, m.scale(normal, radius));
    } else {
        val v1 = a.world_vertices[best_index];
        val v2 = a.world_vertices[(best_index + 1) % count];
        val edge = m.sub(v2, v1);
        val edge_length_squared = m.length_squared(edge);
        var t = 0.0;
        if (m.epsilon() < edge_length_squared) {
            t = m.clamp(m.dot(m.sub(center, v1), edge) / edge_length_squared, 0.0, 1.0);
        }
        val closest = m.add(v1, m.scale(edge, t));
        val delta = m.sub(center, closest);
        val distance = m.length(delta);
        if (radius + contact_margin() < distance) {
            return manifold;
        }
        if (m.epsilon() < distance) {
            contact_normal = m.scale(delta, 1.0 / distance);
        }
        point_a = closest;
        point_b = m.sub(center, m.scale(contact_normal, radius));
    }
    manifold.normal = contact_normal;
    manifold_add(manifold, point_a, point_b, best_index * 2);
    return manifold;
}

def collide_circle_polygon(a : Fixture, b : Fixture) : Manifold {
    val manifold = collide_polygon_circle(b, a);
    flip_manifold(manifold);
    return manifold;
}

def empty_clip_vertex() : ClipVertex {
    return ClipVertex(v = m.zero(), id = 0);
}

def empty_clip_result() : ClipResult {
    return ClipResult(count = 0, v0 = empty_clip_vertex(), v1 = empty_clip_vertex());
}

# Clip a two-point segment against the half-plane dot(normal, p) <= offset.
# A new intersection vertex receives an id derived from `clip_id` so warm
# starting can recognise it on the next step.
def clip_segment(input : ClipResult, normal : Vec2, offset : Double, clip_id : Int) : ClipResult {
    if (input.count == 0) {
        return input;
    }
    val a = input.v0;
    val b = input.v1;
    val distance_a = m.dot(normal, a.v) - offset;
    val distance_b = m.dot(normal, b.v) - offset;
    var count = 0;
    var out0 = empty_clip_vertex();
    var out1 = empty_clip_vertex();
    if (distance_a <= 0.0) {
        out0 = a;
        count = 1;
    }
    if (distance_b <= 0.0) {
        if (count == 0) {
            out0 = b;
        } else {
            out1 = b;
        }
        count = count + 1;
    }
    if (distance_a * distance_b < 0.0) {
        val t = distance_a / (distance_a - distance_b);
        val point = m.add(a.v, m.scale(m.sub(b.v, a.v), t));
        val vertex = ClipVertex(
            v = point,
            id = 1000000 + clip_id * 100000 + (a.id % 100000)
        );
        if (count == 0) {
            out0 = vertex;
        } else {
            out1 = vertex;
        }
        count = count + 1;
    }
    if (2 < count) {
        count = 2;
    }
    return ClipResult(count = count, v0 = out0, v1 = out1);
}

def find_incident_edge(reference : Fixture, reference_index : Int, incident : Fixture) : ClipResult {
    val reference_normal = reference.world_normals[reference_index];
    var incident_index = 0;
    var minimum = 1.0e30;
    for (i in 0:incident.world_normals.length()) {
        val value = m.dot(reference_normal, incident.world_normals[i]);
        if (value < minimum) {
            minimum = value;
            incident_index = i;
        }
    }
    val count = incident.world_vertices.length();
    val next = (incident_index + 1) % count;
    val base = reference_index * 512 + incident_index * 2;
    return ClipResult(
        count = 2,
        v0 = ClipVertex(v = incident.world_vertices[incident_index], id = base),
        v1 = ClipVertex(v = incident.world_vertices[next], id = base + 1)
    );
}

def collide_polygons(a : Fixture, b : Fixture) : Manifold {
    val manifold = empty_manifold();
    if (a.world_normals.length() < 3 or b.world_normals.length() < 3) {
        return manifold;
    }
    val separation_a = find_max_separation(a, b);
    if (contact_margin() < separation_a.separation) {
        return manifold;
    }
    val separation_b = find_max_separation(b, a);
    if (contact_margin() < separation_b.separation) {
        return manifold;
    }

    var reference = a;
    var incident = b;
    var reference_index = separation_a.index;
    var flip = false;
    if (separation_a.separation + 0.01 < separation_b.separation) {
        reference = b;
        incident = a;
        reference_index = separation_b.index;
        flip = true;
    }

    val normal = reference.world_normals[reference_index];
    val reference_count = reference.world_vertices.length();
    val v1 = reference.world_vertices[reference_index];
    val v2 = reference.world_vertices[(reference_index + 1) % reference_count];
    val tangent = m.normalize(m.sub(v2, v1));

    val clipped = find_incident_edge(reference, reference_index, incident);
    val clip1 = clip_segment(
        clipped,
        m.neg(tangent),
        0.0 - m.dot(tangent, v1),
        0
    );
    if (clip1.count < 2) {
        return manifold;
    }
    val clip2 = clip_segment(clip1, tangent, m.dot(tangent, v2), 1);
    if (clip2.count < 2) {
        return manifold;
    }

    val points = new Array[ClipVertex](2, empty_clip_vertex());
    points[0] = clip2.v0;
    points[1] = clip2.v1;
    manifold.normal = normal;
    if (flip) {
        manifold.normal = m.neg(normal);
    }

    for (i in 0:2) {
        val clip = points[i];
        val separation = m.dot(normal, m.sub(clip.v, v1));
        if (contact_margin() < separation) {
            continue;
        }
        if (flip) {
            # A = incident, B = reference.
            val point_a = clip.v;
            val point_b = m.sub(clip.v, m.scale(normal, separation));
            manifold_add(manifold, point_a, point_b, clip.id);
        } else {
            # A = reference, B = incident.
            val point_a = m.sub(clip.v, m.scale(normal, separation));
            val point_b = clip.v;
            manifold_add(manifold, point_a, point_b, clip.id);
        }
    }
    return manifold;
}

export def collide(a : Fixture, b : Fixture) : Manifold {
    if (a.kind == 0) {
        if (b.kind == 0) {
            return collide_circle_circle(a, b);
        }
        return collide_circle_polygon(a, b);
    }
    if (b.kind == 0) {
        return collide_polygon_circle(a, b);
    }
    return collide_polygons(a, b);
}

# Ray vs circle.  A ray starting inside reports fraction zero, matching the
# usual "first exit is at the origin" convention.
def ray_cast_circle(f : Fixture, p1 : Vec2, p2 : Vec2) : RayCast {
    val result = empty_ray_cast();
    val direction = m.sub(p2, p1);
    val offset = m.sub(p1, f.world_center);
    val radius = f.radius;
    val a = m.dot(direction, direction);
    val b = 2.0 * m.dot(offset, direction);
    val c = m.dot(offset, offset) - radius * radius;
    if (a < m.epsilon()) {
        return result;
    }
    if (c <= 0.0) {
        result.hit = true;
        result.fraction = 0.0;
        result.point = p1;
        result.normal = m.normalize(offset);
        return result;
    }
    val discriminant = b * b - 4.0 * a * c;
    if (discriminant < 0.0) {
        return result;
    }
    val fraction = (0.0 - b - m.sqrt_value(discriminant)) / (2.0 * a);
    if (fraction < 0.0 or 1.0 < fraction) {
        return result;
    }
    result.hit = true;
    result.fraction = fraction;
    result.point = m.add(p1, m.scale(direction, fraction));
    result.normal = m.normalize(m.sub(result.point, f.world_center));
    return result;
}

def ray_cast_polygon(f : Fixture, p1 : Vec2, p2 : Vec2) : RayCast {
    val result = empty_ray_cast();
    val direction = m.sub(p2, p1);
    val count = f.world_vertices.length();
    if (count < 3) {
        return result;
    }
    var inside = true;
    for (i in 0:count) {
        if (0.0 < m.dot(f.world_normals[i], m.sub(p1, f.world_vertices[i]))) {
            inside = false;
            break;
        }
    }
    if (inside) {
        result.hit = true;
        result.fraction = 0.0;
        result.point = p1;
        result.normal = m.neg(m.normalize_or(direction, m.unit_x()));
        return result;
    }
    var best = 1.0;
    var found = false;
    var hit_point = m.zero();
    var hit_normal = m.zero();
    for (i in 0:count) {
        val v1 = f.world_vertices[i];
        val v2 = f.world_vertices[(i + 1) % count];
        val edge = m.sub(v2, v1);
        val denominator = m.cross(direction, edge);
        if (m.abs_double(denominator) < m.epsilon()) {
            continue;
        }
        val offset = m.sub(v1, p1);
        val t = m.cross(offset, edge) / denominator;
        val u = m.cross(offset, direction) / denominator;
        if (t < 0.0 or 1.0 < t or u < 0.0 or 1.0 < u) {
            continue;
        }
        if (t < best) {
            best = t;
            found = true;
            hit_point = m.add(p1, m.scale(direction, t));
            var normal = f.world_normals[i];
            if (0.0 < m.dot(normal, direction)) {
                normal = m.neg(normal);
            }
            hit_normal = normal;
        }
    }
    if (found) {
        result.hit = true;
        result.fraction = best;
        result.point = hit_point;
        result.normal = hit_normal;
    }
    return result;
}

export def ray_cast(f : Fixture, p1 : Vec2, p2 : Vec2) : RayCast {
    if (f.kind == 0) {
        return ray_cast_circle(f, p1, p2);
    }
    return ray_cast_polygon(f, p1, p2);
}
