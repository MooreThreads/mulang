module physics2d.body;

import physics2d.math as m;
import physics2d.fixture as fixture;
import physics2d.shape as shape;
from physics2d.math import Vec2, Rot, AABB;
from physics2d.fixture import Fixture;

export record Body {
    var id : Int,
    var kind : Int,
    var position : Vec2,
    var rotation : Rot,
    var linear_velocity : Vec2,
    var angular_velocity : Double,
    var force : Vec2,
    var torque : Double,
    var mass : Double,
    var inv_mass : Double,
    var inertia : Double,
    var inv_inertia : Double,
    var local_center : Vec2,
    var linear_damping : Double,
    var angular_damping : Double,
    var gravity_scale : Double,
    var awake : Bool,
    var sleep_time : Double,
    var allow_sleep : Bool,
    var fixed_rotation : Bool,
    var enabled : Bool,
    var is_bullet : Bool,
    var fixtures : Array[Fixture],
    var fixture_count : Int,
    var user_data : Int,
    var island : Int,
    var aabb : AABB
}

# Rigid-body state.  `position` is the body origin, `rotation` is its
# orientation and `local_center` is the center of mass in body-local
# coordinates.  Dynamic response is applied at the center of mass, so compound
# bodies with offset fixtures behave correctly without moving the body origin.
#
# Body records are mutable reference values.  Functions such as
# `set_transform` and `apply_impulse_at` update the record in place.

export def static_kind() : Int {
    return 0;
}

export def kinematic_kind() : Int {
    return 1;
}

export def dynamic_kind() : Int {
    return 2;
}

export def empty_body() : Body {
    return Body(
        id = 0,
        kind = 0,
        position = m.zero(),
        rotation = m.rot_identity(),
        linear_velocity = m.zero(),
        angular_velocity = 0.0,
        force = m.zero(),
        torque = 0.0,
        mass = 0.0,
        inv_mass = 0.0,
        inertia = 0.0,
        inv_inertia = 0.0,
        local_center = m.zero(),
        linear_damping = 0.0,
        angular_damping = 0.0,
        gravity_scale = 1.0,
        awake = true,
        sleep_time = 0.0,
        allow_sleep = true,
        fixed_rotation = false,
        enabled = true,
        is_bullet = false,
        fixtures = new Array[Fixture](4, fixture.empty_fixture()),
        fixture_count = 0,
        user_data = 0,
        island = 0 - 1,
        aabb = m.aabb(0.0, 0.0, 0.0, 0.0)
    );
}

export def make(kind : Int, x : Double, y : Double, angle : Double) : Body {
    val body = empty_body();
    body.kind = kind;
    body.position = m.vec2(x, y);
    body.rotation = m.rot(angle);
    body.awake = kind != 0;
    return body;
}

export def dynamic(x : Double, y : Double) : Body {
    return make(dynamic_kind(), x, y, 0.0);
}

export def dynamic_at(x : Double, y : Double, angle : Double) : Body {
    return make(dynamic_kind(), x, y, angle);
}

export def static_body(x : Double, y : Double) : Body {
    return make(static_kind(), x, y, 0.0);
}

export def static_body_at(x : Double, y : Double, angle : Double) : Body {
    return make(static_kind(), x, y, angle);
}

export def kinematic(x : Double, y : Double) : Body {
    return make(kinematic_kind(), x, y, 0.0);
}

export def kinematic_at(x : Double, y : Double, angle : Double) : Body {
    return make(kinematic_kind(), x, y, angle);
}

export def is_dynamic(body : Body) : Bool {
    return body.kind == 2;
}

export def is_static(body : Body) : Bool {
    return body.kind == 0;
}

export def is_kinematic(body : Body) : Bool {
    return body.kind == 1;
}

export def has_fixture(body : Body) : Bool {
    return 0 < body.fixture_count;
}

def grow_fixtures(body : Body) : Unit {
    val capacity = body.fixtures.length();
    var next_capacity = capacity * 2;
    if (next_capacity < 4) {
        next_capacity = 4;
    }
    val next = new Array[Fixture](next_capacity, fixture.empty_fixture());
    for (i in 0:body.fixture_count) {
        next[i] = body.fixtures[i];
    }
    body.fixtures = next;
}

# Recompute mass, center of mass and rotational inertia from the current
# fixtures.  Static and kinematic bodies keep zero inverse mass.
export def recompute_mass(body : Body) : Unit {
    var total_mass = 0.0;
    var origin_inertia = 0.0;
    var weighted_center = m.zero();
    for (i in 0:body.fixture_count) {
        val f = body.fixtures[i];
        if (0.0 < f.density and f.enabled) {
            # Refresh the fixture's cached mass data so changing density
            # before adding a fixture is reflected immediately.
            val data = shape.mass_data(f.shape, f.density);
            f.mass = data.mass;
            f.inertia = data.inertia;
            f.local_center = data.center;
            total_mass = total_mass + f.mass;
            weighted_center = m.add_scaled(weighted_center, f.local_center, f.mass);
            origin_inertia = origin_inertia + f.inertia
                + f.mass * m.length_squared(f.local_center);
        }
    }
    body.mass = total_mass;
    if (total_mass <= 0.0) {
        body.local_center = m.zero();
        body.inertia = 0.0;
    } else {
        val center = m.scale(weighted_center, 1.0 / total_mass);
        body.local_center = center;
        val inertia = origin_inertia - total_mass * m.length_squared(center);
        body.inertia = m.max_double(inertia, 0.0);
    }
    if (body.kind == 2 and 0.0 < body.mass) {
        body.inv_mass = 1.0 / body.mass;
    } else {
        body.inv_mass = 0.0;
    }
    if (body.kind == 2 and not body.fixed_rotation and 0.0 < body.inertia) {
        body.inv_inertia = 1.0 / body.inertia;
    } else {
        body.inv_inertia = 0.0;
    }
}

# Refresh every fixture's world-space cache and rebuild the body AABB.
export def sync_fixtures(body : Body) : Unit {
    if (body.fixture_count == 0) {
        body.aabb = m.aabb(body.position.x, body.position.y, body.position.x, body.position.y);
        return unit;
    }
    var combined = m.aabb(0.0, 0.0, 0.0, 0.0);
    for (i in 0:body.fixture_count) {
        val f = body.fixtures[i];
        fixture.sync(f, body.position, body.rotation);
        if (i == 0) {
            combined = f.aabb;
        } else {
            combined = m.aabb_combine(combined, f.aabb);
        }
    }
    body.aabb = combined;
}

export def add_fixture(body : Body, f : Fixture) : Unit {
    if (body.fixtures.length() <= body.fixture_count) {
        grow_fixtures(body);
    }
    body.fixtures[body.fixture_count] = f;
    body.fixture_count = body.fixture_count + 1;
    recompute_mass(body);
    sync_fixtures(body);
}

export def add_shape(body : Body, shape_value : shape.Shape, density : Double) : Fixture {
    val f = fixture.create(shape_value, density);
    add_fixture(body, f);
    return f;
}

export def fixture_at(body : Body, index : Int) : Fixture {
    return body.fixtures[index];
}

export def center_of_mass(body : Body) : Vec2 {
    return m.add(body.position, m.rot_rotate(body.rotation, body.local_center));
}

export def angle(body : Body) : Double {
    return m.rot_angle(body.rotation);
}

export def world_point(body : Body, local_point : Vec2) : Vec2 {
    return m.add(body.position, m.rot_rotate(body.rotation, local_point));
}

export def local_point(body : Body, world_point_value : Vec2) : Vec2 {
    return m.rot_unrotate(body.rotation, m.sub(world_point_value, body.position));
}

export def world_vector(body : Body, local_vector : Vec2) : Vec2 {
    return m.rot_rotate(body.rotation, local_vector);
}

export def point_velocity(body : Body, point : Vec2) : Vec2 {
    val center = center_of_mass(body);
    return m.add(body.linear_velocity, m.cross_scalar_vec(body.angular_velocity, m.sub(point, center)));
}

export def wake(body : Body) : Unit {
    if (body.kind == 0) {
        return unit;
    }
    body.awake = true;
    body.sleep_time = 0.0;
}

export def sleep(body : Body) : Unit {
    if (body.kind != 2) {
        return unit;
    }
    body.awake = false;
    body.sleep_time = 0.0;
    body.linear_velocity = m.zero();
    body.angular_velocity = 0.0;
}

export def set_awake(body : Body, value : Bool) : Unit {
    if (value) {
        wake(body);
    } else {
        sleep(body);
    }
}

export def set_transform(body : Body, x : Double, y : Double, angle_value : Double) : Unit {
    body.position = m.vec2(x, y);
    body.rotation = m.rot(angle_value);
    sync_fixtures(body);
    wake(body);
}

export def set_position(body : Body, x : Double, y : Double) : Unit {
    body.position = m.vec2(x, y);
    sync_fixtures(body);
    wake(body);
}

export def set_angle(body : Body, angle_value : Double) : Unit {
    body.rotation = m.rot(angle_value);
    sync_fixtures(body);
    wake(body);
}

export def set_linear_velocity(body : Body, x : Double, y : Double) : Unit {
    body.linear_velocity = m.vec2(x, y);
    wake(body);
}

export def set_angular_velocity(body : Body, value : Double) : Unit {
    body.angular_velocity = value;
    wake(body);
}

export def set_linear_damping(body : Body, value : Double) : Unit {
    body.linear_damping = m.max_double(0.0, value);
}

export def set_angular_damping(body : Body, value : Double) : Unit {
    body.angular_damping = m.max_double(0.0, value);
}

export def set_gravity_scale(body : Body, value : Double) : Unit {
    body.gravity_scale = value;
}

export def set_fixed_rotation(body : Body, value : Bool) : Unit {
    body.fixed_rotation = value;
    if (value) {
        body.angular_velocity = 0.0;
    }
    recompute_mass(body);
}

export def set_allow_sleep(body : Body, value : Bool) : Unit {
    body.allow_sleep = value;
    if (not value) {
        wake(body);
    }
}

export def set_bullet(body : Body, value : Bool) : Unit {
    body.is_bullet = value;
}

export def set_user_data(body : Body, value : Int) : Unit {
    body.user_data = value;
}

export def clear_forces(body : Body) : Unit {
    body.force = m.zero();
    body.torque = 0.0;
}

export def apply_force(body : Body, fx : Double, fy : Double) : Unit {
    if (body.kind != 2) {
        return unit;
    }
    body.force = m.add(body.force, m.vec2(fx, fy));
    wake(body);
}

export def apply_force_at(body : Body, fx : Double, fy : Double, px : Double, py : Double) : Unit {
    if (body.kind != 2) {
        return unit;
    }
    val force = m.vec2(fx, fy);
    val lever = m.sub(m.vec2(px, py), center_of_mass(body));
    body.force = m.add(body.force, force);
    body.torque = body.torque + m.cross(lever, force);
    wake(body);
}

export def apply_torque(body : Body, value : Double) : Unit {
    if (body.kind != 2) {
        return unit;
    }
    body.torque = body.torque + value;
    wake(body);
}

export def apply_impulse(body : Body, ix : Double, iy : Double) : Unit {
    if (body.kind != 2) {
        return unit;
    }
    val impulse = m.vec2(ix, iy);
    body.linear_velocity = m.add_scaled(body.linear_velocity, impulse, body.inv_mass);
    wake(body);
}

export def apply_impulse_at(body : Body, ix : Double, iy : Double, px : Double, py : Double) : Unit {
    if (body.kind != 2) {
        return unit;
    }
    val impulse = m.vec2(ix, iy);
    val lever = m.sub(m.vec2(px, py), center_of_mass(body));
    body.linear_velocity = m.add_scaled(body.linear_velocity, impulse, body.inv_mass);
    body.angular_velocity = body.angular_velocity + body.inv_inertia * m.cross(lever, impulse);
    wake(body);
}

export def apply_angular_impulse(body : Body, value : Double) : Unit {
    if (body.kind != 2) {
        return unit;
    }
    body.angular_velocity = body.angular_velocity + body.inv_inertia * value;
    wake(body);
}

# Wake a sleeping body when another body starts interacting with it.
export def wake_pair(a : Body, b : Body) : Unit {
    if (a.awake and not b.awake) {
        wake(b);
        return unit;
    }
    if (b.awake and not a.awake) {
        wake(a);
    }
}
