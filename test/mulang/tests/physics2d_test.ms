# physics2d regression tests: math, shapes, narrow phase, solver, joints and
# world queries.  The tests use small worlds so the suite stays fast even
# though the engine is implemented in Mulang.
import std.test as test;
import physics2d.math as m;
import physics2d.shape as sh;
import physics2d.fixture as fx;
import physics2d.body as bd;
import physics2d.joint as jt;
import physics2d.collision as collider;
import physics2d.world as pw;
from physics2d.math import Vec2;

def make_fixture(shape_value : sh.Shape, x : Double, y : Double, angle : Double) : fx.Fixture {
    val value = fx.create(shape_value, 1.0);
    fx.sync(value, m.vec2(x, y), m.rot(angle));
    return value;
}

def simulate(world : pw.World, steps : Int) : Unit {
    for (i in 0:steps) {
        pw.step(world, 1.0 / 60.0);
    }
}

# ---- math -----------------------------------------------------------------

def math_vectors(u : Unit) : Unit {
    test.check(test.double(0.0), "add x", 3.0, m.add(m.vec2(1.0, 2.0), m.vec2(2.0, 3.0)).x);
    test.check(test.double(0.0), "add y", 5.0, m.add(m.vec2(1.0, 2.0), m.vec2(2.0, 3.0)).y);
    test.check(test.double(0.0), "sub", 0.0, m.sub(m.vec2(1.0, 2.0), m.vec2(1.0, 2.0)).x);
    test.check(test.double(0.0), "dot", 11.0, m.dot(m.vec2(1.0, 2.0), m.vec2(3.0, 4.0)));
    test.check(test.double(0.0), "cross", -2.0, m.cross(m.vec2(1.0, 2.0), m.vec2(3.0, 4.0)));
    test.check(test.double(0.0), "length", 5.0, m.length(m.vec2(3.0, 4.0)));
    test.check(test.double(0.0), "normalize", 1.0, m.length(m.normalize(m.vec2(3.0, 4.0))));
    test.check(test.double(0.0), "middle", 2.0, m.mid(m.vec2(0.0, 0.0), m.vec2(4.0, 4.0)).x);
}

def math_rotations(u : Unit) : Unit {
    val quarter = m.rot(m.pi() / 2.0);
    val rotated = m.rot_rotate(quarter, m.vec2(1.0, 0.0));
    test.check(test.double(0.000001), "rotate x", 0.0, rotated.x);
    test.check(test.double(0.000001), "rotate y", 1.0, rotated.y);
    val back = m.rot_unrotate(quarter, rotated);
    test.check(test.double(0.000001), "unrotate x", 1.0, back.x);
    test.check(test.double(0.000001), "unrotate y", 0.0, back.y);
    val composed = m.rot_mul(quarter, quarter);
    val half = m.rot_rotate(composed, m.vec2(1.0, 0.0));
    test.check(test.double(0.000001), "compose x", -1.0, half.x);
    test.check(test.double(0.000001), "compose y", 0.0, half.y);
}

def math_solve(u : Unit) : Unit {
    val value = m.solve22(2.0, 1.0, 2.0, 5.0, 4.0);
    test.check(test.double(0.000001), "solve x", 2.0, value.x);
    test.check(test.double(0.000001), "solve y", 1.0, value.y);
    val singular = m.solve22(0.0, 0.0, 0.0, 1.0, 1.0);
    test.check(test.double(0.0), "singular x", 0.0, singular.x);
}

def math_aabb(u : Unit) : Unit {
    val a = m.aabb(0.0, 0.0, 2.0, 2.0);
    val b = m.aabb(1.0, 1.0, 3.0, 3.0);
    test.check_true("overlap", m.aabb_overlap(a, b));
    val combined = m.aabb_combine(a, b);
    test.check(test.double(0.0), "combine lower", 0.0, combined.lower.x);
    test.check(test.double(0.0), "combine upper", 3.0, combined.upper.x);
    test.check_true("contains point", m.aabb_contains_point(a, m.vec2(1.0, 1.0)));
    test.check_false("misses point", m.aabb_contains_point(a, m.vec2(3.0, 3.0)));
}

# ---- shapes ---------------------------------------------------------------

def shape_box(u : Unit) : Unit {
    val value = sh.box(1.0, 2.0);
    val vertices = sh.shape_vertices(value);
    test.check(test.int, "vertex count", 4, vertices.length());
    test.check(test.double(0.000001), "area", 8.0, m.polygon_area(vertices));
    test.check(test.double(0.000001), "centroid", 0.0, sh.shape_center(value).x);
    test.check_true("inside", sh.point_in_shape(value, m.vec2(0.5, 0.5)));
    test.check_false("outside", sh.point_in_shape(value, m.vec2(2.0, 0.0)));
    val normals = sh.compute_normals(vertices);
    test.check(test.int, "normal count", 4, normals.length());
    test.check(test.double(0.000001), "normal unit", 1.0, m.length(normals[0]));
}

def shape_hull(u : Unit) : Unit {
    val points = [
        m.vec2(0.0, 0.0), m.vec2(2.0, 0.0), m.vec2(2.0, 2.0),
        m.vec2(0.0, 2.0), m.vec2(1.0, 1.0)
    ];
    val hull = sh.convex_hull(points);
    test.check(test.int, "hull count", 4, hull.length());
    test.check(test.double(0.000001), "hull area", 4.0, m.polygon_area(hull));
    test.check_false("collinear rejected", sh.polygon_ok([m.vec2(0.0, 0.0), m.vec2(1.0, 1.0), m.vec2(2.0, 2.0)]));
}

def shape_mass(u : Unit) : Unit {
    val circle = sh.mass_data(sh.circle(2.0), 3.0);
    test.check(test.double(0.0001), "circle mass", 3.0 * m.pi() * 4.0, circle.mass);
    test.check(test.double(0.0001), "circle inertia", circle.mass * 2.0, circle.inertia);
    val box = sh.mass_data(sh.box(1.0, 2.0), 2.0);
    test.check(test.double(0.0001), "box mass", 16.0, box.mass);
    test.check(test.double(0.0001), "box inertia", 26.6666666667, box.inertia);
    val offset = sh.mass_data(sh.circle_at(3.0, 0.0, 1.0), 1.0);
    test.check(test.double(0.0001), "offset center", 3.0, offset.center.x);
}

# ---- collision ------------------------------------------------------------

def collision_circles(u : Unit) : Unit {
    val a = make_fixture(sh.circle(1.0), 0.0, 0.0, 0.0);
    val b = make_fixture(sh.circle(2.0), 2.5, 0.0, 0.0);
    val manifold = collider.collide(a, b);
    test.check(test.int, "circle points", 1, manifold.point_count);
    test.check(test.double(0.000001), "circle normal", 1.0, manifold.normal.x);
    val separation = m.dot(m.sub(manifold.points[0].point_b, manifold.points[0].point_a), manifold.normal);
    test.check(test.double(0.000001), "circle separation", -0.5, separation);
    val far = make_fixture(sh.circle(2.0), 4.0, 0.0, 0.0);
    test.check(test.int, "circle gap", 0, collider.collide(a, far).point_count);
    val near = make_fixture(sh.circle(2.0), 3.001, 0.0, 0.0);
    test.check(test.int, "circle skin", 1, collider.collide(a, near).point_count);
}

def collision_polygon_circle(u : Unit) : Unit {
    val box = make_fixture(sh.box(1.0, 1.0), 0.0, 0.0, 0.0);
    val circle = make_fixture(sh.circle(0.75), 1.5, 0.0, 0.0);
    val forward = collider.collide(box, circle);
    test.check(test.int, "polygon circle points", 1, forward.point_count);
    test.check(test.double(0.000001), "polygon circle normal", 1.0, forward.normal.x);
    val reverse = collider.collide(circle, box);
    test.check(test.double(0.000001), "flipped normal", -1.0, reverse.normal.x);
}

def collision_polygons(u : Unit) : Unit {
    val a = make_fixture(sh.box(1.0, 1.0), 0.0, 0.0, 0.0);
    val b = make_fixture(sh.box(1.0, 1.0), 1.5, 0.25, 0.2);
    val manifold = collider.collide(a, b);
    test.check(test.int, "polygon points", 2, manifold.point_count);
    test.check_true("polygon normal x", 0.5 < manifold.normal.x);
}

def collision_rays(u : Unit) : Unit {
    val box = make_fixture(sh.box(1.0, 1.0), 0.0, 0.0, 0.0);
    val hit = collider.ray_cast(box, m.vec2(-5.0, 0.0), m.vec2(5.0, 0.0));
    test.check_true("ray hit", hit.hit);
    test.check(test.double(0.000001), "ray fraction", 0.4, hit.fraction);
    test.check(test.double(0.000001), "ray point", -1.0, hit.point.x);
    val inside = collider.ray_cast(box, m.vec2(0.0, 0.0), m.vec2(5.0, 0.0));
    test.check_true("inside ray hit", inside.hit);
    test.check(test.double(0.0), "inside ray fraction", 0.0, inside.fraction);
    val circle = make_fixture(sh.circle(1.0), 0.0, 0.0, 0.0);
    val circle_hit = collider.ray_cast(circle, m.vec2(-5.0, 0.0), m.vec2(5.0, 0.0));
    test.check(test.double(0.000001), "circle ray fraction", 0.4, circle_hit.fraction);
}

# ---- world dynamics -------------------------------------------------------

def world_free_fall(u : Unit) : Unit {
    val world = pw.create(0.0, -10.0);
    val ball = pw.add_circle(world, bd.dynamic_kind(), 0.0, 10.0, 0.5, pw.default_material());
    simulate(world, 60);
    test.check(test.double(0.05), "fall height", 4.9166666667, pw.body_at(world, ball).position.y);
    test.check(test.double(0.05), "fall speed", -10.0, pw.body_at(world, ball).linear_velocity.y);
}

def world_resting(u : Unit) : Unit {
    val world = pw.create(0.0, -10.0);
    pw.add_box(world, bd.static_kind(), 0.0, -1.0, 10.0, 1.0, pw.material(1.0, 0.5, 0.0));
    val ball = pw.add_circle(world, bd.dynamic_kind(), 0.0, 5.0, 0.5, pw.material(1.0, 0.4, 0.0));
    simulate(world, 240);
    val value = pw.body_at(world, ball);
    test.check(test.double(0.02), "resting height", 0.5, value.position.y);
    test.check(test.double(0.001), "resting velocity", 0.0, value.linear_velocity.y);
    test.check_false("sleeping", value.awake);
}

def world_restitution(u : Unit) : Unit {
    val world = pw.create(0.0, -10.0);
    pw.add_box(world, bd.static_kind(), 0.0, -1.0, 20.0, 1.0, pw.material(1.0, 0.5, 0.0));
    val ball = pw.add_circle(world, bd.dynamic_kind(), 0.0, 5.0, 0.5, pw.material(1.0, 0.3, 0.8));
    var falling = false;
    var bounced = false;
    var apex = 0.0;
    for (i in 0:240) {
        pw.step(world, 1.0 / 60.0);
        val value = pw.body_at(world, ball);
        if (value.linear_velocity.y < -1.0) {
            falling = true;
        }
        if (falling and 0.0 < value.linear_velocity.y) {
            bounced = true;
        }
        if (bounced and apex < value.position.y) {
            apex = value.position.y;
        }
    }
    test.check_true("bounced", bounced);
    test.check_true("rebound height", 1.0 < apex);
    test.check_true("rebound capped", apex < 4.9);
}

def world_friction(u : Unit) : Unit {
    val world = pw.create(0.0, -10.0);
    pw.add_box_at(world, bd.static_kind(), 0.0, 0.0, 0.3, 10.0, 0.2, pw.material(1.0, 0.8, 0.0));
    val box = pw.add_box_at(world, bd.dynamic_kind(), 0.0, 2.0, 0.3, 0.5, 0.5, pw.material(1.0, 0.8, 0.0));
    val start_x = pw.body_at(world, box).position.x;
    simulate(world, 180);
    val moved = m.abs_double(pw.body_at(world, box).position.x - start_x);
    test.check_true("friction holds", moved < 0.5);

    val slippery = pw.create(0.0, -10.0);
    pw.add_box_at(slippery, bd.static_kind(), 0.0, 0.0, 0.3, 10.0, 0.2, pw.material(1.0, 0.0, 0.0));
    val sled = pw.add_box_at(slippery, bd.dynamic_kind(), 0.0, 2.0, 0.3, 0.5, 0.5, pw.material(1.0, 0.0, 0.0));
    simulate(slippery, 120);
    test.check_true("frictionless slides", 1.0 < m.abs_double(pw.body_at(slippery, sled).position.x));
}

def world_static_kinematic(u : Unit) : Unit {
    val world = pw.create(0.0, -10.0);
    val floor = pw.add_box(world, bd.static_kind(), 0.0, -1.0, 10.0, 1.0, pw.default_material());
    val platform = pw.add_box(world, bd.kinematic_kind(), 0.0, 2.0, 1.0, 0.2, pw.default_material());
    bd.set_linear_velocity(pw.body_at(world, platform), 2.0, 0.0);
    simulate(world, 60);
    test.check(test.double(0.001), "static stays", -1.0, pw.body_at(world, floor).position.y);
    test.check(test.double(0.05), "kinematic moves", 2.0, pw.body_at(world, platform).position.x);
    test.check(test.double(0.001), "kinematic height", 2.0, pw.body_at(world, platform).position.y);
}

def world_compound(u : Unit) : Unit {
    val world = pw.create(0.0, 0.0);
    val value = bd.dynamic(0.0, 0.0);
    bd.add_fixture(value, fx.create(sh.box(1.0, 1.0), 1.0));
    bd.add_fixture(value, fx.create(sh.circle_at(4.0, 0.0, 1.0), 1.0));
    test.check(test.double(0.0001), "compound mass", 4.0 + m.pi(), value.mass);
    test.check(test.double(0.0001), "compound center", 4.0 * m.pi() / (4.0 + m.pi()), value.local_center.x);
    test.check(test.int, "fixture count", 2, value.fixture_count);
    val ball = pw.add_circle(world, bd.dynamic_kind(), 0.0, 0.0, 0.2, pw.default_material());
    test.check_true("body added", 0 <= ball);
}

def world_filter(u : Unit) : Unit {
    val world = pw.create(0.0, -10.0);
    pw.add_box(world, bd.static_kind(), 0.0, -1.0, 10.0, 1.0, pw.material(1.0, 0.5, 0.0));
    val ball = pw.add_circle(world, bd.dynamic_kind(), 0.0, 1.0, 0.5, pw.material(1.0, 0.3, 0.0));
    pw.body_at(world, ball).fixtures[0].mask = 0;
    simulate(world, 60);
    test.check_true("filter ignores ground", pw.body_at(world, ball).position.y < -1.0);
    test.check(test.int, "filter contacts", 0, pw.contact_count(world));
}

def world_inside(u : Unit) : Unit {
    val world = pw.create(0.0, -10.0);
    pw.add_box(world, bd.static_kind(), 0.0, 0.0, 1.0, 1.0, pw.material(1.0, 0.3, 0.0));
    val ball = pw.add_circle(world, bd.dynamic_kind(), 0.0, 0.0, 0.2, pw.material(1.0, 0.3, 0.0));
    simulate(world, 120);
    test.check_true("inside pushed out", pw.body_at(world, ball).position.y < -1.0);
}

def world_sensor(u : Unit) : Unit {
    val world = pw.create(0.0, 0.0);
    val sensor_body = pw.add_box(world, bd.static_kind(), 0.0, 0.0, 1.0, 1.0, pw.material(0.0, 0.0, 0.0));
    pw.body_at(world, sensor_body).fixtures[0].sensor = true;
    val ball = pw.add_circle(world, bd.dynamic_kind(), 0.0, 0.0, 0.2, pw.material(1.0, 0.3, 0.0));
    pw.step(world, 1.0 / 60.0);
    test.check(test.int, "sensor contact", 1, pw.contact_count(world));
    val contact = pw.contact_at(world, 0);
    test.check_true("sensor flag", contact.sensor);
    test.check_true("touching flag", contact.touching);
    test.check(test.double(0.0001), "sensor no impulse", 0.0, pw.body_at(world, ball).linear_velocity.y);
}

def world_islands(u : Unit) : Unit {
    val world = pw.create(0.0, -10.0);
    pw.add_box(world, bd.static_kind(), 0.0, -1.0, 10.0, 1.0, pw.material(1.0, 0.5, 0.0));
    val left = pw.add_box(world, bd.dynamic_kind(), -3.0, 0.5, 0.5, 0.5, pw.material(1.0, 0.5, 0.0));
    val right = pw.add_box(world, bd.dynamic_kind(), 3.0, 0.5, 0.5, 0.5, pw.material(1.0, 0.5, 0.0));
    simulate(world, 240);
    test.check_false("left asleep", pw.body_at(world, left).awake);
    test.check_false("right asleep", pw.body_at(world, right).awake);
    bd.apply_impulse(pw.body_at(world, left), 0.0, 2.0);
    pw.step(world, 1.0 / 60.0);
    test.check_true("left wakes", pw.body_at(world, left).awake);
    test.check_false("right stays asleep", pw.body_at(world, right).awake);
}

# ---- solver ---------------------------------------------------------------

def solver_stack(u : Unit) : Unit {
    val world = pw.create(0.0, -10.0);
    pw.add_box(world, bd.static_kind(), 0.0, -1.0, 10.0, 1.0, pw.material(1.0, 0.6, 0.0));
    val ids = new Array[Int](5, 0);
    for (i in 0:5) {
        ids[i] = pw.add_box(world, bd.dynamic_kind(), 0.0, 0.5 + cvtDouble(i) * 1.02,
            0.5, 0.5, pw.material(1.0, 0.6, 0.0));
    }
    simulate(world, 300);
    val top = pw.body_at(world, ids[4]);
    test.check_true("stack top height", 4.4 < top.position.y);
    test.check_true("stack top bounded", top.position.y < 5.2);
    test.check_true("stack drift", m.abs_double(top.position.x) < 0.2);
}

def solver_determinism(u : Unit) : Unit {
    val a = pw.create(0.0, -10.0);
    val b = pw.create(0.0, -10.0);
    pw.add_box(a, bd.static_kind(), 0.0, -1.0, 10.0, 1.0, pw.default_material());
    pw.add_box(b, bd.static_kind(), 0.0, -1.0, 10.0, 1.0, pw.default_material());
    val first = pw.add_box(a, bd.dynamic_kind(), 0.2, 4.0, 0.4, 0.4, pw.material(1.0, 0.5, 0.2));
    val second = pw.add_box(b, bd.dynamic_kind(), 0.2, 4.0, 0.4, 0.4, pw.material(1.0, 0.5, 0.2));
    simulate(a, 90);
    simulate(b, 90);
    test.check(test.double(0.0), "deterministic x", pw.body_at(a, first).position.x, pw.body_at(b, second).position.x);
    test.check(test.double(0.0), "deterministic y", pw.body_at(a, first).position.y, pw.body_at(b, second).position.y);
}

# ---- joints ---------------------------------------------------------------

def joint_distance(u : Unit) : Unit {
    val world = pw.create(0.0, -10.0);
    val anchor = pw.create_body(world, bd.static_kind(), 0.0, 5.0, 0.0);
    val bob = pw.add_circle(world, bd.dynamic_kind(), 2.0, 5.0, 0.25, pw.material(1.0, 0.3, 0.0));
    pw.add_joint(world, jt.distance(pw.body_at(world, anchor), pw.body_at(world, bob), 0.0, 5.0, 2.0, 5.0));
    simulate(world, 120);
    val position = pw.body_at(world, bob).position;
    test.check(test.double(0.03), "distance keeps length", 2.0, m.distance(position, m.vec2(0.0, 5.0)));
}

def joint_revolute(u : Unit) : Unit {
    val world = pw.create(0.0, -10.0);
    val anchor = pw.create_body(world, bd.static_kind(), 0.0, 5.0, 0.0);
    val arm = pw.add_box(world, bd.dynamic_kind(), 1.0, 5.0, 1.0, 0.1, pw.material(1.0, 0.3, 0.0));
    val hinge = jt.revolute(pw.body_at(world, anchor), pw.body_at(world, arm), 0.0, 5.0);
    pw.add_joint(world, hinge);
    simulate(world, 120);
    val anchor_point = bd.world_point(pw.body_at(world, arm), hinge.local_anchor_b);
    test.check(test.double(0.03), "revolute anchor x", 0.0, anchor_point.x);
    test.check(test.double(0.03), "revolute anchor y", 5.0, anchor_point.y);
}

def joint_prismatic(u : Unit) : Unit {
    val world = pw.create(0.0, 0.0);
    val rail = pw.add_box(world, bd.static_kind(), 0.0, 3.0, 2.0, 0.1, pw.default_material());
    val slider = pw.add_box(world, bd.dynamic_kind(), 0.0, 3.0, 0.3, 0.3, pw.material(1.0, 0.2, 0.0));
    val slide = jt.prismatic(pw.body_at(world, rail), pw.body_at(world, slider), 0.0, 3.0, 1.0, 0.0);
    pw.add_joint(world, slide);
    bd.set_gravity_scale(pw.body_at(world, slider), 0.0);
    bd.set_linear_velocity(pw.body_at(world, slider), 2.0, 0.0);
    simulate(world, 60);
    test.check(test.double(0.05), "prismatic x", 2.0, pw.body_at(world, slider).position.x);
    test.check(test.double(0.01), "prismatic y", 3.0, pw.body_at(world, slider).position.y);
}

def joint_weld(u : Unit) : Unit {
    val world = pw.create(0.0, -10.0);
    val base = pw.add_box(world, bd.static_kind(), 0.0, 2.0, 0.2, 0.2, pw.default_material());
    val attached = pw.add_box(world, bd.dynamic_kind(), 1.0, 2.0, 0.5, 0.2, pw.material(1.0, 0.3, 0.0));
    pw.add_joint(world, jt.weld(pw.body_at(world, base), pw.body_at(world, attached), 0.0, 2.0));
    simulate(world, 120);
    test.check(test.double(0.03), "weld x", 1.0, pw.body_at(world, attached).position.x);
    test.check(test.double(0.03), "weld y", 2.0, pw.body_at(world, attached).position.y);
    test.check(test.double(0.01), "weld angle", 0.0, bd.angle(pw.body_at(world, attached)));
}

def joint_motor_limit(u : Unit) : Unit {
    val world = pw.create(0.0, 0.0);
    val anchor = pw.create_body(world, bd.static_kind(), 0.0, 0.0, 0.0);
    val arm = pw.add_box(world, bd.dynamic_kind(), 1.0, 0.0, 1.0, 0.1, pw.material(1.0, 0.3, 0.0));
    val hinge = jt.revolute(pw.body_at(world, anchor), pw.body_at(world, arm), 0.0, 0.0);
    jt.set_enable_motor(hinge, true, 2.0, 100.0);
    jt.set_limits(hinge, true, -0.5, 0.5);
    pw.add_joint(world, hinge);
    simulate(world, 180);
    test.check(test.double(0.03), "limit stops motor", 0.5, bd.angle(pw.body_at(world, arm)));
}

def joint_mouse(u : Unit) : Unit {
    val world = pw.create(0.0, 0.0);
    val box = pw.add_box(world, bd.dynamic_kind(), 5.0, 0.0, 0.4, 0.4, pw.material(1.0, 0.3, 0.0));
    val drag = jt.mouse(pw.body_at(world, box), 5.0, 0.0);
    jt.set_target(drag, 0.0, 2.0);
    pw.add_joint(world, drag);
    simulate(world, 120);
    test.check(test.double(0.05), "mouse x", 0.0, pw.body_at(world, box).position.x);
    test.check(test.double(0.05), "mouse y", 2.0, pw.body_at(world, box).position.y);
}

# ---- queries --------------------------------------------------------------

def query_point(u : Unit) : Unit {
    val world = pw.create(0.0, 0.0);
    val box = pw.add_box(world, bd.static_kind(), 0.0, 0.0, 2.0, 2.0, pw.default_material());
    val found = pw.point_query(world, 0.5, 0.5);
    test.check(test.int, "point query count", 1, found.length());
    test.check(test.int, "point query body", box, found[0]);
    test.check(test.int, "point query miss", 0, pw.point_query(world, 5.0, 5.0).length());
}

def query_aabb(u : Unit) : Unit {
    val world = pw.create(0.0, 0.0);
    val a = pw.add_box(world, bd.static_kind(), 0.0, 0.0, 2.0, 2.0, pw.default_material());
    val b = pw.add_box(world, bd.static_kind(), 10.0, 0.0, 2.0, 2.0, pw.default_material());
    val found = pw.aabb_query(world, -1.0, -1.0, 1.0, 1.0);
    test.check(test.int, "aabb query count", 1, found.length());
    test.check(test.int, "aabb query body", a, found[0]);
    test.check(test.int, "aabb query other", 1, pw.aabb_query(world, 9.0, -1.0, 11.0, 1.0).length());
}

def query_ray(u : Unit) : Unit {
    val world = pw.create(0.0, 0.0);
    val box = pw.add_box(world, bd.static_kind(), 0.0, 0.0, 2.0, 2.0, pw.default_material());
    val hit = pw.ray_cast(world, 0.0, 10.0, 0.0, -10.0);
    test.check_true("world ray hit", hit.hit);
    test.check(test.int, "world ray body", box, hit.body);
    test.check(test.double(0.001), "world ray point", 2.0, hit.point.y);
    val miss = pw.ray_cast(world, 10.0, 10.0, 10.0, -10.0);
    test.check_false("world ray miss", miss.hit);
}

test.run("physics2d", [
    test.group("math", [
        test.test_case("vectors", math_vectors),
        test.test_case("rotations", math_rotations),
        test.test_case("solve22", math_solve),
        test.test_case("aabb", math_aabb)
    ]),
    test.group("shape", [
        test.test_case("box", shape_box),
        test.test_case("hull", shape_hull),
        test.test_case("mass", shape_mass)
    ]),
    test.group("collision", [
        test.test_case("circles", collision_circles),
        test.test_case("polygon circle", collision_polygon_circle),
        test.test_case("polygons", collision_polygons),
        test.test_case("rays", collision_rays)
    ]),
    test.group("world", [
        test.test_case("free fall", world_free_fall),
        test.test_case("resting", world_resting),
        test.test_case("restitution", world_restitution),
        test.test_case("friction", world_friction),
        test.test_case("static kinematic", world_static_kinematic),
        test.test_case("compound", world_compound),
        test.test_case("filter", world_filter),
        test.test_case("sensor", world_sensor),
        test.test_case("inside", world_inside),
        test.test_case("islands", world_islands)
    ]),
    test.group("solver", [
        test.test_case("stack", solver_stack),
        test.test_case("determinism", solver_determinism)
    ]),
    test.group("joint", [
        test.test_case("distance", joint_distance),
        test.test_case("revolute", joint_revolute),
        test.test_case("prismatic", joint_prismatic),
        test.test_case("weld", joint_weld),
        test.test_case("motor limit", joint_motor_limit),
        test.test_case("mouse", joint_mouse)
    ]),
    test.group("query", [
        test.test_case("point", query_point),
        test.test_case("aabb", query_aabb),
        test.test_case("ray", query_ray)
    ])
]);
