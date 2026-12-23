module physics2d.world;

import physics2d.math as m;
import physics2d.shape as shape;
import physics2d.fixture as fixture;
import physics2d.body as body;
import physics2d.joint as joint;
import physics2d.collision as collision;
from physics2d.math import Vec2;
from physics2d.body import Body;
from physics2d.fixture import Fixture;
from physics2d.joint import Joint;

# The world owns dense arrays of bodies, joints and contacts.  Body ids are
# stable array slots; destroying a body only marks the slot disabled, so ids
# held by game code never become dangling.  Contacts are rebuilt every step
# into a double buffer, which keeps the previous contact impulses available
# for warm starting.

export record ContactPoint {
    var point_a : Vec2,
    var point_b : Vec2,
    var id : Int,
    var separation : Double,
    var normal_mass : Double,
    var tangent_mass : Double,
    var velocity_bias : Double,
    var normal_impulse : Double,
    var tangent_impulse : Double,
    var local_point_a : Vec2,
    var local_point_b : Vec2,
    var r_a : Vec2,
    var r_b : Vec2
}

export record Contact {
    var body_a : Int,
    var body_b : Int,
    var fixture_a : Int,
    var fixture_b : Int,
    var normal : Vec2,
    var tangent : Vec2,
    var local_normal : Vec2,
    var points : Array[ContactPoint],
    var point_count : Int,
    var friction : Double,
    var restitution : Double,
    var sensor : Bool,
    var touching : Bool
}

export record RayHit {
    var hit : Bool,
    var fraction : Double,
    var point : Vec2,
    var normal : Vec2,
    var body : Int,
    var fixture : Int
}

export record Material {
    density : Double,
    friction : Double,
    restitution : Double
}

export record World {
    var gravity : Vec2,
    var bodies : Array[Body],
    var body_count : Int,
    var joints : Array[Joint],
    var joint_count : Int,
    var contacts : Array[Contact],
    var contact_count : Int,
    var previous_contacts : Array[Contact],
    var previous_contact_count : Int,
    var velocity_iterations : Int,
    var position_iterations : Int,
    var warm_starting : Bool,
    var allow_sleep : Bool,
    var time : Double,
    var step_count : Int,
    var linear_slop : Double,
    var max_linear_correction : Double,
    var sleep_linear_velocity : Double,
    var sleep_angular_velocity : Double,
    var time_to_sleep : Double,
    var dummy : Body
}

export def empty_contact_point() : ContactPoint {
    return ContactPoint(
        point_a = m.zero(),
        point_b = m.zero(),
        id = 0,
        separation = 0.0,
        normal_mass = 0.0,
        tangent_mass = 0.0,
        velocity_bias = 0.0,
        normal_impulse = 0.0,
        tangent_impulse = 0.0,
        local_point_a = m.zero(),
        local_point_b = m.zero(),
        r_a = m.zero(),
        r_b = m.zero()
    );
}

export def empty_contact() : Contact {
    return Contact(
        body_a = 0,
        body_b = 0,
        fixture_a = 0,
        fixture_b = 0,
        normal = m.unit_x(),
        tangent = m.unit_y(),
        local_normal = m.unit_x(),
        points = new Array[ContactPoint](2, empty_contact_point()),
        point_count = 0,
        friction = 0.0,
        restitution = 0.0,
        sensor = false,
        touching = false
    );
}

export def material(density : Double, friction : Double, restitution : Double) : Material {
    return Material(density = density, friction = friction, restitution = restitution);
}

export def default_material() : Material {
    return Material(density = 1.0, friction = 0.3, restitution = 0.0);
}

export def create(gravity_x : Double, gravity_y : Double) : World {
    val world = World(
        gravity = m.vec2(gravity_x, gravity_y),
        bodies = new Array[Body](64, body.empty_body()),
        body_count = 0,
        joints = new Array[Joint](32, joint.empty_joint()),
        joint_count = 0,
        contacts = new Array[Contact](256, empty_contact()),
        contact_count = 0,
        previous_contacts = new Array[Contact](256, empty_contact()),
        previous_contact_count = 0,
        velocity_iterations = 8,
        position_iterations = 3,
        warm_starting = true,
        allow_sleep = true,
        time = 0.0,
        step_count = 0,
        linear_slop = 0.001,
        max_linear_correction = 0.2,
        sleep_linear_velocity = 0.05,
        sleep_angular_velocity = 0.05,
        time_to_sleep = 0.5,
        dummy = body.static_body(0.0, 0.0)
    );
    return world;
}

export def create_world(gravity_x : Double, gravity_y : Double) : World {
    return create(gravity_x, gravity_y);
}

def grow_bodies(world : World) : Unit {
    val next = new Array[Body](world.bodies.length() * 2, body.empty_body());
    for (i in 0:world.body_count) {
        next[i] = world.bodies[i];
    }
    world.bodies = next;
}

def grow_joints(world : World) : Unit {
    val next = new Array[Joint](world.joints.length() * 2, joint.empty_joint());
    for (i in 0:world.joint_count) {
        next[i] = world.joints[i];
    }
    world.joints = next;
}

def grow_contacts(world : World) : Unit {
    val next = new Array[Contact](world.contacts.length() * 2, empty_contact());
    for (i in 0:world.contact_count) {
        next[i] = world.contacts[i];
    }
    world.contacts = next;
}

export def add_body(world : World, value : Body) : Int {
    if (world.bodies.length() <= world.body_count) {
        grow_bodies(world);
    }
    value.id = world.body_count;
    world.bodies[world.body_count] = value;
    world.body_count = world.body_count + 1;
    body.sync_fixtures(value);
    return value.id;
}

export def body_at(world : World, id : Int) : Body {
    if (id < 0 or world.body_count <= id) {
        return world.dummy;
    }
    return world.bodies[id];
}

export def joint_at(world : World, id : Int) : Joint {
    return world.joints[id];
}

export def fixture_count(world : World, body_id : Int) : Int {
    return body_at(world, body_id).fixture_count;
}

export def fixture_at(world : World, body_id : Int, index : Int) : Fixture {
    return body_at(world, body_id).fixtures[index];
}

export def create_body(world : World, kind : Int, x : Double, y : Double, angle : Double) : Int {
    return add_body(world, body.make(kind, x, y, angle));
}

def add_fixture_to_body(world : World, body_id : Int, f : Fixture) : Unit {
    if (body_id < 0 or world.body_count <= body_id) {
        return unit;
    }
    val value = body_at(world, body_id);
    if (not value.enabled) {
        return unit;
    }
    body.add_fixture(value, f);
    body.wake(value);
}

export def add_box_fixture(world : World, body_id : Int, half_width : Double, half_height : Double, mat : Material) : Unit {
    add_fixture_to_body(world, body_id,
        fixture.make(shape.box(half_width, half_height), mat.density, mat.friction, mat.restitution));
}

export def add_circle_fixture(world : World, body_id : Int, radius : Double, mat : Material) : Unit {
    add_fixture_to_body(world, body_id,
        fixture.make(shape.circle(radius), mat.density, mat.friction, mat.restitution));
}

export def add_polygon_fixture(world : World, body_id : Int, vertices : Array[Vec2], mat : Material) : Unit {
    add_fixture_to_body(world, body_id,
        fixture.make(shape.polygon(vertices), mat.density, mat.friction, mat.restitution));
}

export def add_box(world : World, kind : Int, x : Double, y : Double,
        half_width : Double, half_height : Double, mat : Material) : Int {
    val id = create_body(world, kind, x, y, 0.0);
    add_box_fixture(world, id, half_width, half_height, mat);
    return id;
}

export def add_box_at(world : World, kind : Int, x : Double, y : Double, angle : Double,
        half_width : Double, half_height : Double, mat : Material) : Int {
    val id = create_body(world, kind, x, y, angle);
    add_fixture_to_body(world, id,
        fixture.make(shape.box_at(half_width, half_height, 0.0, 0.0, 0.0),
            mat.density, mat.friction, mat.restitution));
    return id;
}

export def add_circle(world : World, kind : Int, x : Double, y : Double,
        radius : Double, mat : Material) : Int {
    val id = create_body(world, kind, x, y, 0.0);
    add_circle_fixture(world, id, radius, mat);
    return id;
}

export def add_polygon(world : World, kind : Int, x : Double, y : Double,
        vertices : Array[Vec2], mat : Material) : Int {
    val id = create_body(world, kind, x, y, 0.0);
    add_polygon_fixture(world, id, vertices, mat);
    return id;
}

export def add_joint(world : World, value : Joint) : Int {
    if (world.joints.length() <= world.joint_count) {
        grow_joints(world);
    }
    value.active = true;
    world.joints[world.joint_count] = value;
    world.joint_count = world.joint_count + 1;
    if (0 <= value.body_a and value.body_a < world.body_count) {
        body.wake(world.bodies[value.body_a]);
    }
    if (0 <= value.body_b and value.body_b < world.body_count) {
        body.wake(world.bodies[value.body_b]);
    }
    return world.joint_count - 1;
}

export def destroy_joint(world : World, index : Int) : Unit {
    if (index < 0 or world.joint_count <= index) {
        return unit;
    }
    world.joints[index].active = false;
}

export def wake_island(world : World, id : Int) : Unit {
    if (id < 0 or world.body_count <= id) {
        return unit;
    }
    val root = world.bodies[id].island;
    for (i in 0:world.body_count) {
        val value = world.bodies[i];
        if (value.enabled and value.kind != 0) {
            if (i == id or (0 <= root and value.island == root)) {
                value.awake = true;
                value.sleep_time = 0.0;
            }
        }
    }
}

export def wake_body(world : World, id : Int) : Unit {
    wake_island(world, id);
}

export def destroy_body(world : World, id : Int) : Unit {
    if (id < 0 or world.body_count <= id) {
        return unit;
    }
    val value = world.bodies[id];
    wake_island(world, id);
    value.enabled = false;
    value.awake = false;
    value.island = 0 - 1;
    value.linear_velocity = m.zero();
    value.angular_velocity = 0.0;
    for (i in 0:world.joint_count) {
        val j = world.joints[i];
        if (j.body_a == id or j.body_b == id) {
            j.active = false;
        }
    }
}

export def wake_all(world : World) : Unit {
    for (i in 0:world.body_count) {
        val value = world.bodies[i];
        if (value.enabled and value.kind != 0) {
            value.awake = true;
            value.sleep_time = 0.0;
        }
    }
}

# Wake only the sleep island that contains `id`.  Islands are recomputed at
# the end of every step and stored on the body, so a ball hitting one end of a
# sleeping stack wakes that stack without disturbing unrelated islands.
export def set_gravity(world : World, x : Double, y : Double) : Unit {
    world.gravity = m.vec2(x, y);
}

export def set_iterations(world : World, velocity : Int, position : Int) : Unit {
    world.velocity_iterations = velocity;
    if (velocity < 0) {
        world.velocity_iterations = 0;
    }
    world.position_iterations = position;
    if (position < 0) {
        world.position_iterations = 0;
    }
}

export def set_warm_starting(world : World, value : Bool) : Unit {
    world.warm_starting = value;
}

export def set_allow_sleep(world : World, value : Bool) : Unit {
    world.allow_sleep = value;
    if (not value) {
        wake_all(world);
    }
}

export def set_sleep_thresholds(world : World, linear : Double, angular : Double, time : Double) : Unit {
    world.sleep_linear_velocity = m.max_double(0.0, linear);
    world.sleep_angular_velocity = m.max_double(0.0, angular);
    world.time_to_sleep = m.max_double(0.0, time);
}

export def active_body_count(world : World) : Int {
    var count = 0;
    for (i in 0:world.body_count) {
        if (world.bodies[i].enabled) {
            count = count + 1;
        }
    }
    return count;
}

export def body_count(world : World) : Int {
    return world.body_count;
}

export def contact_count(world : World) : Int {
    return world.contact_count;
}

export def contact_at(world : World, index : Int) : Contact {
    return world.contacts[index];
}

export def joint_count(world : World) : Int {
    return world.joint_count;
}

# ---- contact construction -------------------------------------------------

def find_previous_contact(world : World, body_a : Int, body_b : Int,
        fixture_a : Int, fixture_b : Int) : Contact {
    for (i in 0:world.previous_contact_count) {
        val value = world.previous_contacts[i];
        if (value.body_a == body_a and value.body_b == body_b
                and value.fixture_a == fixture_a and value.fixture_b == fixture_b) {
            return value;
        }
    }
    return empty_contact();
}

def find_point_impulse(previous : Contact, point_id : Int) : ContactPoint {
    for (i in 0:previous.point_count) {
        if (previous.points[i].id == point_id) {
            return previous.points[i];
        }
    }
    return empty_contact_point();
}

def is_connected(world : World, body_a : Int, body_b : Int) : Bool {
    for (i in 0:world.joint_count) {
        val value = world.joints[i];
        if (value.active and not value.collide_connected) {
            if ((value.body_a == body_a and value.body_b == body_b)
                    or (value.body_a == body_b and value.body_b == body_a)) {
                return true;
            }
        }
    }
    return false;
}

def make_contact(world : World, body_a : Int, body_b : Int, fixture_a : Int, fixture_b : Int,
        manifold : collision.Manifold) : Contact {
    val a = world.bodies[body_a];
    val b = world.bodies[body_b];
    val fa = a.fixtures[fixture_a];
    val fb = b.fixtures[fixture_b];
    val value = empty_contact();
    value.body_a = body_a;
    value.body_b = body_b;
    value.fixture_a = fixture_a;
    value.fixture_b = fixture_b;
    value.normal = manifold.normal;
    value.tangent = m.vec2(0.0 - manifold.normal.y, manifold.normal.x);
    value.local_normal = m.rot_unrotate(a.rotation, manifold.normal);
    value.friction = m.sqrt_value(m.max_double(0.0, fa.friction * fb.friction));
    value.restitution = m.max_double(fa.restitution, fb.restitution);
    value.sensor = fa.sensor or fb.sensor;
    value.touching = true;
    value.point_count = manifold.point_count;

    val previous = find_previous_contact(world, body_a, body_b, fixture_a, fixture_b);
    for (i in 0:manifold.point_count) {
        val source = manifold.points[i];
        val target = value.points[i];
        target.point_a = source.point_a;
        target.point_b = source.point_b;
        target.id = source.id;
        target.local_point_a = body.local_point(a, source.point_a);
        target.local_point_b = body.local_point(b, source.point_b);
        target.separation = m.dot(m.sub(source.point_b, source.point_a), manifold.normal);
        if (world.warm_starting and previous.point_count != 0) {
            val old = find_point_impulse(previous, source.id);
            target.normal_impulse = old.normal_impulse;
            target.tangent_impulse = old.tangent_impulse;
        }
    }
    return value;
}

def add_contact(world : World, value : Contact) : Unit {
    if (world.contacts.length() <= world.contact_count) {
        grow_contacts(world);
    }
    world.contacts[world.contact_count] = value;
    world.contact_count = world.contact_count + 1;
}

def aabb_overlap_margin(a : m.AABB, b : m.AABB, margin : Double) : Bool {
    return not (b.upper.x + margin < a.lower.x or a.upper.x + margin < b.lower.x
        or b.upper.y + margin < a.lower.y or a.upper.y + margin < b.lower.y);
}

def build_contacts(world : World) : Unit {
    for (i in 0:world.body_count) {
        val a = world.bodies[i];
        if (not a.enabled) {
            continue;
        }
        for (j in i + 1:world.body_count) {
            val b = world.bodies[j];
            if (not b.enabled) {
                continue;
            }
            if (a.kind != 2 and b.kind != 2) {
                continue;
            }
            if (not a.awake and not b.awake) {
                continue;
            }
            if (not aabb_overlap_margin(a.aabb, b.aabb, collision.contact_margin())) {
                continue;
            }
            for (fi in 0:a.fixture_count) {
                val fa = a.fixtures[fi];
                if (not fa.enabled) {
                    continue;
                }
                for (fj in 0:b.fixture_count) {
                    val fb = b.fixtures[fj];
                    if (not fixture.should_collide(fa, fb)) {
                        continue;
                    }
                    if (is_connected(world, i, j)) {
                        continue;
                    }
                    val manifold = collision.collide(fa, fb);
                    if (manifold.point_count == 0) {
                        continue;
                    }
                    if (a.kind != 0 and not a.awake) {
                        wake_island(world, i);
                    }
                    if (b.kind != 0 and not b.awake) {
                        wake_island(world, j);
                    }
                    add_contact(world, make_contact(world, i, j, fi, fj, manifold));
                }
            }
        }
    }
}

# ---- contact preparation and solving --------------------------------------

def contact_relative_velocity(a : Body, b : Body, r_a : Vec2, r_b : Vec2) : Vec2 {
    return m.sub(
        m.add(b.linear_velocity, m.cross_scalar_vec(b.angular_velocity, r_b)),
        m.add(a.linear_velocity, m.cross_scalar_vec(a.angular_velocity, r_a))
    );
}

def prepare_contact(world : World, value : Contact) : Unit {
    if (value.point_count == 0) {
        return unit;
    }
    val a = world.bodies[value.body_a];
    val b = world.bodies[value.body_b];
    val com_a = body.center_of_mass(a);
    val com_b = body.center_of_mass(b);
    for (i in 0:value.point_count) {
        val point = value.points[i];
        point.r_a = m.sub(point.point_a, com_a);
        point.r_b = m.sub(point.point_b, com_b);
        point.normal_mass = m.point_mass(a.inv_mass, a.inv_inertia, point.r_a,
            b.inv_mass, b.inv_inertia, point.r_b, value.normal);
        point.tangent_mass = m.point_mass(a.inv_mass, a.inv_inertia, point.r_a,
            b.inv_mass, b.inv_inertia, point.r_b, value.tangent);
        point.velocity_bias = 0.0;
        val velocity = contact_relative_velocity(a, b, point.r_a, point.r_b);
        val normal_velocity = m.dot(velocity, value.normal);
        if (normal_velocity < 0.0 - 1.0) {
            point.velocity_bias = 0.0 - value.restitution * normal_velocity;
        }
        if (not world.warm_starting) {
            point.normal_impulse = 0.0;
            point.tangent_impulse = 0.0;
        }
    }
}

def warm_start_contact(world : World, value : Contact) : Unit {
    if (value.sensor) {
        return unit;
    }
    val a = world.bodies[value.body_a];
    val b = world.bodies[value.body_b];
    val nx = value.normal.x;
    val ny = value.normal.y;
    val tx = value.tangent.x;
    val ty = value.tangent.y;
    for (i in 0:value.point_count) {
        val point = value.points[i];
        val impulse_x = nx * point.normal_impulse + tx * point.tangent_impulse;
        val impulse_y = ny * point.normal_impulse + ty * point.tangent_impulse;
        val rax = point.r_a.x;
        val ray = point.r_a.y;
        val rbx = point.r_b.x;
        val rby = point.r_b.y;
        a.linear_velocity.x = a.linear_velocity.x - a.inv_mass * impulse_x;
        a.linear_velocity.y = a.linear_velocity.y - a.inv_mass * impulse_y;
        a.angular_velocity = a.angular_velocity
            - a.inv_inertia * (rax * impulse_y - ray * impulse_x);
        b.linear_velocity.x = b.linear_velocity.x + b.inv_mass * impulse_x;
        b.linear_velocity.y = b.linear_velocity.y + b.inv_mass * impulse_y;
        b.angular_velocity = b.angular_velocity
            + b.inv_inertia * (rbx * impulse_y - rby * impulse_x);
    }
}

# The velocity solver is the hottest loop in the engine.  It works on scalar
# components instead of allocating temporary Vec2 records for every impulse.
def solve_contact_velocity(world : World, value : Contact) : Unit {
    if (value.sensor) {
        return unit;
    }
    val a = world.bodies[value.body_a];
    val b = world.bodies[value.body_b];
    val nx = value.normal.x;
    val ny = value.normal.y;
    val tx = value.tangent.x;
    val ty = value.tangent.y;
    for (i in 0:value.point_count) {
        val point = value.points[i];
        val rax = point.r_a.x;
        val ray = point.r_a.y;
        val rbx = point.r_b.x;
        val rby = point.r_b.y;

        var dvx = b.linear_velocity.x - b.angular_velocity * rby
            - a.linear_velocity.x + a.angular_velocity * ray;
        var dvy = b.linear_velocity.y + b.angular_velocity * rbx
            - a.linear_velocity.y - a.angular_velocity * rax;
        val normal_velocity = dvx * nx + dvy * ny;
        var delta = 0.0 - point.normal_mass * (normal_velocity - point.velocity_bias);
        val old_normal = point.normal_impulse;
        var next_normal = old_normal + delta;
        if (next_normal < 0.0) {
            next_normal = 0.0;
        }
        point.normal_impulse = next_normal;
        delta = next_normal - old_normal;
        var impulse_x = nx * delta;
        var impulse_y = ny * delta;
        a.linear_velocity.x = a.linear_velocity.x - a.inv_mass * impulse_x;
        a.linear_velocity.y = a.linear_velocity.y - a.inv_mass * impulse_y;
        a.angular_velocity = a.angular_velocity
            - a.inv_inertia * (rax * impulse_y - ray * impulse_x);
        b.linear_velocity.x = b.linear_velocity.x + b.inv_mass * impulse_x;
        b.linear_velocity.y = b.linear_velocity.y + b.inv_mass * impulse_y;
        b.angular_velocity = b.angular_velocity
            + b.inv_inertia * (rbx * impulse_y - rby * impulse_x);

        dvx = b.linear_velocity.x - b.angular_velocity * rby
            - a.linear_velocity.x + a.angular_velocity * ray;
        dvy = b.linear_velocity.y + b.angular_velocity * rbx
            - a.linear_velocity.y - a.angular_velocity * rax;
        val tangent_velocity = dvx * tx + dvy * ty;
        var tangent_delta = 0.0 - point.tangent_mass * tangent_velocity;
        val maximum = value.friction * point.normal_impulse;
        val old_tangent = point.tangent_impulse;
        var next_tangent = m.clamp(old_tangent + tangent_delta, 0.0 - maximum, maximum);
        point.tangent_impulse = next_tangent;
        tangent_delta = next_tangent - old_tangent;
        impulse_x = tx * tangent_delta;
        impulse_y = ty * tangent_delta;
        a.linear_velocity.x = a.linear_velocity.x - a.inv_mass * impulse_x;
        a.linear_velocity.y = a.linear_velocity.y - a.inv_mass * impulse_y;
        a.angular_velocity = a.angular_velocity
            - a.inv_inertia * (rax * impulse_y - ray * impulse_x);
        b.linear_velocity.x = b.linear_velocity.x + b.inv_mass * impulse_x;
        b.linear_velocity.y = b.linear_velocity.y + b.inv_mass * impulse_y;
        b.angular_velocity = b.angular_velocity
            + b.inv_inertia * (rbx * impulse_y - rby * impulse_x);
    }
}

def apply_position_contact_impulse(a : Body, b : Body, r_a : Vec2, r_b : Vec2, impulse : Vec2) : Unit {
    a.position.x = a.position.x - a.inv_mass * impulse.x;
    a.position.y = a.position.y - a.inv_mass * impulse.y;
    m.rotate_small(a.rotation, 0.0 - a.inv_inertia * (r_a.x * impulse.y - r_a.y * impulse.x));
    b.position.x = b.position.x + b.inv_mass * impulse.x;
    b.position.y = b.position.y + b.inv_mass * impulse.y;
    m.rotate_small(b.rotation, b.inv_inertia * (r_b.x * impulse.y - r_b.y * impulse.x));
}

def solve_contact_position(world : World, value : Contact) : Unit {
    if (value.sensor) {
        return unit;
    }
    val a = world.bodies[value.body_a];
    val b = world.bodies[value.body_b];
    for (i in 0:value.point_count) {
        val point = value.points[i];
        val p_a = body.world_point(a, point.local_point_a);
        val p_b = body.world_point(b, point.local_point_b);
        val normal = m.rot_rotate(a.rotation, value.local_normal);
        val separation = m.dot(m.sub(p_b, p_a), normal);
        var correction = 0.2 * (separation + world.linear_slop);
        if (0.0 < correction) {
            continue;
        }
        correction = m.max_double(0.0 - world.max_linear_correction, correction);
        val com_a = body.center_of_mass(a);
        val com_b = body.center_of_mass(b);
        val r_a = m.sub(p_a, com_a);
        val r_b = m.sub(p_b, com_b);
        val mass = m.point_mass(a.inv_mass, a.inv_inertia, r_a,
            b.inv_mass, b.inv_inertia, r_b, normal);
        apply_position_contact_impulse(a, b, r_a, r_b, m.scale(normal, 0.0 - correction * mass));
    }
}

# ---- joints ---------------------------------------------------------------

def resolve_body(world : World, id : Int) : Body {
    if (id < 0 or world.body_count <= id) {
        return world.dummy;
    }
    return world.bodies[id];
}

def prepare_joints(world : World, dt : Double) : Unit {
    for (i in 0:world.joint_count) {
        val value = world.joints[i];
        if (not value.active) {
            continue;
        }
        val a = resolve_body(world, value.body_a);
        val b = resolve_body(world, value.body_b);
        if (not a.enabled) {
            value.active = false;
            continue;
        }
        if (0 <= value.body_b and not b.enabled) {
            value.active = false;
            continue;
        }
        if (a.kind != 0 and not a.awake) {
            wake_island(world, value.body_a);
        }
        if (value.kind != joint.mouse_kind() and b.kind != 0 and not b.awake) {
            wake_island(world, value.body_b);
        }
        joint.prepare(value, a, b, dt);
    }
}

def warm_start_joints(world : World) : Unit {
    for (i in 0:world.joint_count) {
        val value = world.joints[i];
        if (not value.active) {
            continue;
        }
        joint.warm_start(value, resolve_body(world, value.body_a), resolve_body(world, value.body_b));
    }
}

def solve_joint_velocities(world : World) : Unit {
    for (i in 0:world.joint_count) {
        val value = world.joints[i];
        if (not value.active) {
            continue;
        }
        joint.solve_velocity(value, resolve_body(world, value.body_a), resolve_body(world, value.body_b));
    }
}

def solve_joint_positions(world : World) : Unit {
    for (i in 0:world.joint_count) {
        val value = world.joints[i];
        if (not value.active) {
            continue;
        }
        joint.solve_position(value, resolve_body(world, value.body_a), resolve_body(world, value.body_b));
    }
}

# ---- sleeping -------------------------------------------------------------

def find_root(parent : Array[Int], index : Int) : Int {
    var root = index;
    while (parent[root] != root) {
        root = parent[root];
    }
    var node = index;
    while (parent[node] != root) {
        val next = parent[node];
        parent[node] = root;
        node = next;
    }
    return root;
}

def union_bodies(parent : Array[Int], a : Int, b : Int) : Unit {
    val root_a = find_root(parent, a);
    val root_b = find_root(parent, b);
    if (root_a != root_b) {
        parent[root_a] = root_b;
    }
}

def update_sleep(world : World, dt : Double) : Unit {
    val count = world.body_count;
    if (count == 0) {
        return unit;
    }
    val parent = new Array[Int](count, 0);
    val representative = new Array[Int](count, 0 - 1);
    for (i in 0:count) {
        parent[i] = i;
    }
    # Sleeping bodies have no active contacts, so preserve their previous
    # island membership until a new contact wakes the group.
    for (i in 0:count) {
        val value = world.bodies[i];
        if (value.enabled and value.kind == 2 and not value.awake and 0 <= value.island and value.island < count) {
            val old = value.island;
            if (representative[old] < 0) {
                representative[old] = i;
            } else {
                union_bodies(parent, representative[old], i);
            }
        }
    }
    for (i in 0:world.contact_count) {
        val value = world.contacts[i];
        if (0 <= value.body_a and value.body_a < count and 0 <= value.body_b and value.body_b < count) {
            if (world.bodies[value.body_a].kind == 2 and world.bodies[value.body_b].kind == 2) {
                union_bodies(parent, value.body_a, value.body_b);
            }
        }
    }
    for (i in 0:world.joint_count) {
        val value = world.joints[i];
        if (value.active and 0 <= value.body_a and value.body_a < count
                and 0 <= value.body_b and value.body_b < count) {
            if (world.bodies[value.body_a].kind == 2 and world.bodies[value.body_b].kind == 2) {
                union_bodies(parent, value.body_a, value.body_b);
            }
        }
    }

    val low = new Array[Bool](count, false);
    val okay = new Array[Bool](count, false);
    for (i in 0:count) {
        val value = world.bodies[i];
        if (value.enabled and value.kind == 2) {
            val linear = m.length_squared(value.linear_velocity);
            val angular = value.angular_velocity * value.angular_velocity;
            val low_linear = linear <= world.sleep_linear_velocity * world.sleep_linear_velocity;
            val low_angular = angular <= world.sleep_angular_velocity * world.sleep_angular_velocity;
            low[i] = value.allow_sleep and low_linear and low_angular;
            okay[find_root(parent, i)] = true;
        }
    }
    for (i in 0:count) {
        val value = world.bodies[i];
        if (value.enabled and value.kind == 2 and not low[i]) {
            okay[find_root(parent, i)] = false;
        }
    }

    for (i in 0:count) {
        val value = world.bodies[i];
        if (not value.enabled) {
            value.island = 0 - 1;
            continue;
        }
        if (value.kind != 2) {
            continue;
        }
        val root = find_root(parent, i);
        value.island = root;
        if (not world.allow_sleep or not value.allow_sleep or not okay[root]) {
            value.sleep_time = 0.0;
            body.wake(value);
            continue;
        }
        if (not value.awake) {
            continue;
        }
        value.sleep_time = value.sleep_time + dt;
        if (world.time_to_sleep <= value.sleep_time) {
            body.sleep(value);
        }
    }
}

# ---- step -----------------------------------------------------------------

export def step(world : World, dt : Double) : Unit {
    if (dt <= 0.0) {
        return unit;
    }
    var step_dt = dt;
    if (0.25 < step_dt) {
        step_dt = 0.25;
    }

    # Rotate the contact buffers so the previous step's impulses remain
    # available for warm starting.
    val old_contacts = world.contacts;
    world.contacts = world.previous_contacts;
    world.previous_contacts = old_contacts;
    world.previous_contact_count = world.contact_count;
    world.contact_count = 0;

    # Integrate velocities.  Gravity and forces act on dynamic bodies only.
    for (i in 0:world.body_count) {
        val value = world.bodies[i];
        if (not value.enabled or not value.awake) {
            continue;
        }
        if (value.kind == 2) {
            val acceleration = m.add(
                m.scale(world.gravity, value.gravity_scale),
                m.scale(value.force, value.inv_mass)
            );
            value.linear_velocity = m.add_scaled(value.linear_velocity, acceleration, step_dt);
            value.angular_velocity = value.angular_velocity
                + step_dt * value.torque * value.inv_inertia;
            value.linear_velocity = m.scale(value.linear_velocity,
                1.0 / (1.0 + step_dt * value.linear_damping));
            value.angular_velocity = value.angular_velocity
                / (1.0 + step_dt * value.angular_damping);
        }
    }

    build_contacts(world);
    prepare_joints(world, step_dt);
    for (i in 0:world.contact_count) {
        prepare_contact(world, world.contacts[i]);
    }

    if (world.warm_starting) {
        for (i in 0:world.contact_count) {
            warm_start_contact(world, world.contacts[i]);
        }
        warm_start_joints(world);
    }

    for (iteration in 0:world.velocity_iterations) {
        solve_joint_velocities(world);
        for (i in 0:world.contact_count) {
            solve_contact_velocity(world, world.contacts[i]);
        }
    }

    for (i in 0:world.body_count) {
        val value = world.bodies[i];
        if (not value.enabled or not value.awake or value.kind == 0) {
            continue;
        }
        value.position = m.add_scaled(value.position, value.linear_velocity, step_dt);
        value.rotation = m.rot(body.angle(value) + step_dt * value.angular_velocity);
    }

    for (i in 0:world.body_count) {
        val value = world.bodies[i];
        if (value.enabled and value.kind != 0 and value.awake) {
            body.sync_fixtures(value);
        }
    }

    for (iteration in 0:world.position_iterations) {
        for (i in 0:world.contact_count) {
            solve_contact_position(world, world.contacts[i]);
        }
        solve_joint_positions(world);
    }

    for (i in 0:world.body_count) {
        val value = world.bodies[i];
        if (value.enabled) {
            if (value.kind != 0 and value.awake) {
                body.sync_fixtures(value);
            }
            body.clear_forces(value);
        }
    }

    update_sleep(world, step_dt);
    world.time = world.time + step_dt;
    world.step_count = world.step_count + 1;
}

# ---- queries --------------------------------------------------------------

def collect_body(results : Array[Int], count : Int, id : Int) : Int {
    if (results.length() <= count) {
        return count;
    }
    results[count] = id;
    return count + 1;
}

def trim_ids(results : Array[Int], count : Int) : Array[Int] {
    val output = new Array[Int](count, 0);
    for (i in 0:count) {
        output[i] = results[i];
    }
    return output;
}

export def point_query(world : World, x : Double, y : Double) : Array[Int] {
    val results = new Array[Int](world.body_count, 0);
    var count = 0;
    val point = m.vec2(x, y);
    for (i in 0:world.body_count) {
        val value = world.bodies[i];
        if (not value.enabled) {
            continue;
        }
        val local = body.local_point(value, point);
        for (fi in 0:value.fixture_count) {
            if (shape.point_in_shape(value.fixtures[fi].shape, local)) {
                count = collect_body(results, count, i);
                break;
            }
        }
    }
    return trim_ids(results, count);
}

export def aabb_query(world : World, lower_x : Double, lower_y : Double,
        upper_x : Double, upper_y : Double) : Array[Int] {
    val query = m.aabb(lower_x, lower_y, upper_x, upper_y);
    val results = new Array[Int](world.body_count, 0);
    var count = 0;
    for (i in 0:world.body_count) {
        val value = world.bodies[i];
        if (value.enabled and m.aabb_overlap(value.aabb, query)) {
            count = collect_body(results, count, i);
        }
    }
    return trim_ids(results, count);
}

export def empty_ray_hit() : RayHit {
    return RayHit(
        hit = false,
        fraction = 1.0,
        point = m.zero(),
        normal = m.zero(),
        body = 0 - 1,
        fixture = 0 - 1
    );
}

export def ray_cast(world : World, start_x : Double, start_y : Double,
        end_x : Double, end_y : Double) : RayHit {
    val start = m.vec2(start_x, start_y);
    val finish = m.vec2(end_x, end_y);
    val result = empty_ray_hit();
    for (i in 0:world.body_count) {
        val value = world.bodies[i];
        if (not value.enabled) {
            continue;
        }
        for (fi in 0:value.fixture_count) {
            val hit = collision.ray_cast(value.fixtures[fi], start, finish);
            if (hit.hit and hit.fraction < result.fraction) {
                result.hit = true;
                result.fraction = hit.fraction;
                result.point = hit.point;
                result.normal = hit.normal;
                result.body = i;
                result.fixture = fi;
            }
        }
    }
    return result;
}
