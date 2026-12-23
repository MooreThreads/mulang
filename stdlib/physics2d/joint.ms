module physics2d.joint;

import physics2d.math as m;
import physics2d.body as body;
from physics2d.body import Body;
from physics2d.math import Vec2;

# Joints are stored as one tagged record so that the world can keep a single
# homogeneous array.  `kind` selects the constraint implementation:
#
#   0 distance   : fixed or soft distance between two local anchors
#   1 revolute   : shared point, optional motor and angular limits
#   2 prismatic  : slider along an axis, optional motor and translation limits
#   3 weld       : shared point plus fixed relative angle
#   4 mouse      : soft point constraint from a body to a world target
#
# The solver state lives in the same record.  Impulses are retained between
# steps for warm starting; `prepare` only refreshes geometry and effective
# masses.

export def distance_kind() : Int {
    return 0;
}

export def revolute_kind() : Int {
    return 1;
}

export def prismatic_kind() : Int {
    return 2;
}

export def weld_kind() : Int {
    return 3;
}

export def mouse_kind() : Int {
    return 4;
}

export record Joint {
    var kind : Int,
    var body_a : Int,
    var body_b : Int,
    var local_anchor_a : Vec2,
    var local_anchor_b : Vec2,
    var local_axis_a : Vec2,
    var reference_angle : Double,
    var length : Double,
    var frequency : Double,
    var damping_ratio : Double,
    var enable_limit : Bool,
    var lower : Double,
    var upper : Double,
    var enable_motor : Bool,
    var motor_speed : Double,
    var max_motor_force : Double,
    var target : Vec2,
    var max_force : Double,
    var collide_connected : Bool,
    var active : Bool,
    var user_data : Int,
    # Solver cache, refreshed by prepare().
    var r_a : Vec2,
    var r_b : Vec2,
    var axis : Vec2,
    var perp : Vec2,
    var mass : Double,
    var motor_mass : Double,
    var angular_mass : Double,
    var k11 : Double,
    var k12 : Double,
    var k22 : Double,
    var gamma : Double,
    var bias : Double,
    var bias_x : Double,
    var bias_y : Double,
    var angle_value : Double,
    var translation : Double,
    var dt : Double,
    var prepared : Bool,
    # Accumulated impulses for warm starting.
    var impulse_x : Double,
    var impulse_y : Double,
    var motor_impulse : Double,
    var limit_impulse : Double,
    var axial_impulse : Double,
    var perp_impulse : Double,
    var angular_impulse : Double
}

export def empty_joint() : Joint {
    return Joint(
        kind = 0,
        body_a = 0,
        body_b = 0,
        local_anchor_a = m.zero(),
        local_anchor_b = m.zero(),
        local_axis_a = m.unit_x(),
        reference_angle = 0.0,
        length = 0.0,
        frequency = 0.0,
        damping_ratio = 0.0,
        enable_limit = false,
        lower = 0.0,
        upper = 0.0,
        enable_motor = false,
        motor_speed = 0.0,
        max_motor_force = 0.0,
        target = m.zero(),
        max_force = 0.0,
        collide_connected = false,
        active = true,
        user_data = 0,
        r_a = m.zero(),
        r_b = m.zero(),
        axis = m.unit_x(),
        perp = m.unit_y(),
        mass = 0.0,
        motor_mass = 0.0,
        angular_mass = 0.0,
        k11 = 0.0,
        k12 = 0.0,
        k22 = 0.0,
        gamma = 0.0,
        bias = 0.0,
        bias_x = 0.0,
        bias_y = 0.0,
        angle_value = 0.0,
        translation = 0.0,
        dt = 0.0,
        prepared = false,
        impulse_x = 0.0,
        impulse_y = 0.0,
        motor_impulse = 0.0,
        limit_impulse = 0.0,
        axial_impulse = 0.0,
        perp_impulse = 0.0,
        angular_impulse = 0.0
    );
}

def base_joint(kind : Int, a : Body, b : Body) : Joint {
    val joint = empty_joint();
    joint.kind = kind;
    joint.body_a = a.id;
    joint.body_b = b.id;
    return joint;
}

export def distance(a : Body, b : Body, ax : Double, ay : Double, bx : Double, by : Double) : Joint {
    val joint = base_joint(distance_kind(), a, b);
    joint.local_anchor_a = body.local_point(a, m.vec2(ax, ay));
    joint.local_anchor_b = body.local_point(b, m.vec2(bx, by));
    joint.length = m.distance(m.vec2(ax, ay), m.vec2(bx, by));
    return joint;
}

export def distance_centers(a : Body, b : Body) : Joint {
    val ca = body.center_of_mass(a);
    val cb = body.center_of_mass(b);
    return distance(a, b, ca.x, ca.y, cb.x, cb.y);
}

export def revolute(a : Body, b : Body, x : Double, y : Double) : Joint {
    val joint = base_joint(revolute_kind(), a, b);
    joint.local_anchor_a = body.local_point(a, m.vec2(x, y));
    joint.local_anchor_b = body.local_point(b, m.vec2(x, y));
    joint.reference_angle = body.angle(b) - body.angle(a);
    joint.lower = 0.0 - m.pi();
    joint.upper = m.pi();
    return joint;
}

export def prismatic(a : Body, b : Body, x : Double, y : Double, axis_x : Double, axis_y : Double) : Joint {
    val joint = base_joint(prismatic_kind(), a, b);
    joint.local_anchor_a = body.local_point(a, m.vec2(x, y));
    joint.local_anchor_b = body.local_point(b, m.vec2(x, y));
    val axis = m.normalize_or(m.vec2(axis_x, axis_y), m.unit_x());
    joint.local_axis_a = m.rot_unrotate(a.rotation, axis);
    joint.reference_angle = body.angle(b) - body.angle(a);
    return joint;
}

export def weld(a : Body, b : Body, x : Double, y : Double) : Joint {
    val joint = base_joint(weld_kind(), a, b);
    joint.local_anchor_a = body.local_point(a, m.vec2(x, y));
    joint.local_anchor_b = body.local_point(b, m.vec2(x, y));
    joint.reference_angle = body.angle(b) - body.angle(a);
    return joint;
}

export def mouse(a : Body, x : Double, y : Double) : Joint {
    val joint = base_joint(mouse_kind(), a, a);
    joint.body_b = 0 - 1;
    joint.local_anchor_a = body.local_point(a, m.vec2(x, y));
    joint.target = m.vec2(x, y);
    joint.frequency = 5.0;
    joint.damping_ratio = 0.7;
    joint.max_force = 1000.0;
    return joint;
}

export def set_collide_connected(joint : Joint, value : Bool) : Unit {
    joint.collide_connected = value;
}

export def set_user_data(joint : Joint, value : Int) : Unit {
    joint.user_data = value;
}

export def set_enable_motor(joint : Joint, enabled : Bool, speed : Double, max_force : Double) : Unit {
    joint.enable_motor = enabled;
    joint.motor_speed = speed;
    joint.max_motor_force = max_force;
}

export def set_motor_speed(joint : Joint, speed : Double) : Unit {
    joint.motor_speed = speed;
}

export def set_limits(joint : Joint, enabled : Bool, lower : Double, upper : Double) : Unit {
    joint.enable_limit = enabled;
    joint.lower = m.min_double(lower, upper);
    joint.upper = m.max_double(lower, upper);
}

export def set_frequency(joint : Joint, frequency : Double, damping_ratio : Double) : Unit {
    joint.frequency = m.max_double(0.0, frequency);
    joint.damping_ratio = m.clamp(damping_ratio, 0.0, 1.0);
}

export def set_length(joint : Joint, length : Double) : Unit {
    joint.length = m.max_double(0.0, length);
}

export def set_target(joint : Joint, x : Double, y : Double) : Unit {
    joint.target = m.vec2(x, y);
}

def anchor_a(joint : Joint, a : Body) : Vec2 {
    return body.world_point(a, joint.local_anchor_a);
}

def anchor_b(joint : Joint, b : Body) : Vec2 {
    return body.world_point(b, joint.local_anchor_b);
}

def relative_velocity(a : Body, b : Body, r_a : Vec2, r_b : Vec2) : Vec2 {
    return m.sub(
        m.add(b.linear_velocity, m.cross_scalar_vec(b.angular_velocity, r_b)),
        m.add(a.linear_velocity, m.cross_scalar_vec(a.angular_velocity, r_a))
    );
}

def apply_velocity_impulse(a : Body, b : Body, r_a : Vec2, r_b : Vec2, impulse : Vec2) : Unit {
    a.linear_velocity = m.sub_scaled(a.linear_velocity, impulse, a.inv_mass);
    a.angular_velocity = a.angular_velocity - a.inv_inertia * m.cross(r_a, impulse);
    b.linear_velocity = m.add_scaled(b.linear_velocity, impulse, b.inv_mass);
    b.angular_velocity = b.angular_velocity + b.inv_inertia * m.cross(r_b, impulse);
}

def apply_angular_velocity_impulse(a : Body, b : Body, impulse : Double) : Unit {
    a.angular_velocity = a.angular_velocity - a.inv_inertia * impulse;
    b.angular_velocity = b.angular_velocity + b.inv_inertia * impulse;
}

def apply_position_impulse(a : Body, b : Body, r_a : Vec2, r_b : Vec2, impulse : Vec2) : Unit {
    a.position = m.sub_scaled(a.position, impulse, a.inv_mass);
    a.rotation = m.rot(body.angle(a) - a.inv_inertia * m.cross(r_a, impulse));
    b.position = m.add_scaled(b.position, impulse, b.inv_mass);
    b.rotation = m.rot(body.angle(b) + b.inv_inertia * m.cross(r_b, impulse));
}

def apply_angular_position_impulse(a : Body, b : Body, impulse : Double) : Unit {
    a.rotation = m.rot(body.angle(a) - a.inv_inertia * impulse);
    b.rotation = m.rot(body.angle(b) + b.inv_inertia * impulse);
}

# ---- distance joint -------------------------------------------------------

def distance_prepare(joint : Joint, a : Body, b : Body, dt : Double) : Unit {
    val p_a = anchor_a(joint, a);
    val p_b = anchor_b(joint, b);
    val com_a = body.center_of_mass(a);
    val com_b = body.center_of_mass(b);
    joint.r_a = m.sub(p_a, com_a);
    joint.r_b = m.sub(p_b, com_b);
    val delta = m.sub(p_b, p_a);
    joint.axis = m.normalize_or(delta, m.unit_x());
    val current_length = m.length(delta);
    joint.mass = m.point_mass(a.inv_mass, a.inv_inertia, joint.r_a,
        b.inv_mass, b.inv_inertia, joint.r_b, joint.axis);
    joint.gamma = 0.0;
    joint.bias = 0.0;
    if (0.0 < joint.frequency and 0.0 < joint.mass) {
        val omega = 2.0 * m.pi() * joint.frequency;
        val damping = 2.0 * joint.mass * joint.damping_ratio * omega;
        val spring = joint.mass * omega * omega;
        val stiffness = 1.0 / joint.mass;
        joint.gamma = 1.0 / (dt * (damping + dt * spring));
        joint.mass = 1.0 / (stiffness + joint.gamma);
        joint.bias = (current_length - joint.length) * dt * spring * joint.gamma;
    }
    joint.angle_value = current_length;
    joint.dt = dt;
    joint.prepared = true;
}

def distance_warm_start(joint : Joint, a : Body, b : Body) : Unit {
    if (joint.axial_impulse == 0.0) {
        return unit;
    }
    apply_velocity_impulse(a, b, joint.r_a, joint.r_b, m.scale(joint.axis, joint.axial_impulse));
}

def distance_solve_velocity(joint : Joint, a : Body, b : Body) : Unit {
    val velocity = relative_velocity(a, b, joint.r_a, joint.r_b);
    val cdot = m.dot(velocity, joint.axis);
    val impulse = 0.0 - joint.mass * (cdot + joint.bias + joint.gamma * joint.axial_impulse);
    joint.axial_impulse = joint.axial_impulse + impulse;
    apply_velocity_impulse(a, b, joint.r_a, joint.r_b, m.scale(joint.axis, impulse));
}

def distance_solve_position(joint : Joint, a : Body, b : Body) : Unit {
    if (0.0 < joint.frequency) {
        return unit;
    }
    val p_a = anchor_a(joint, a);
    val p_b = anchor_b(joint, b);
    val delta = m.sub(p_b, p_a);
    val current_length = m.length(delta);
    if (current_length < m.epsilon()) {
        return unit;
    }
    val axis = m.scale(delta, 1.0 / current_length);
    val error = 0.2 * m.clamp(current_length - joint.length, 0.0 - 0.2, 0.2);
    val com_a = body.center_of_mass(a);
    val com_b = body.center_of_mass(b);
    val r_a = m.sub(p_a, com_a);
    val r_b = m.sub(p_b, com_b);
    val mass = m.point_mass(a.inv_mass, a.inv_inertia, r_a, b.inv_mass, b.inv_inertia, r_b, axis);
    apply_position_impulse(a, b, r_a, r_b, m.scale(axis, 0.0 - error * mass));
}

# ---- revolute joint -------------------------------------------------------

def revolute_prepare(joint : Joint, a : Body, b : Body, dt : Double) : Unit {
    val p_a = anchor_a(joint, a);
    val p_b = anchor_b(joint, b);
    joint.r_a = m.sub(p_a, body.center_of_mass(a));
    joint.r_b = m.sub(p_b, body.center_of_mass(b));
    val block = m.point_block(a.inv_mass, a.inv_inertia, joint.r_a,
        b.inv_mass, b.inv_inertia, joint.r_b);
    joint.k11 = block[0];
    joint.k12 = block[1];
    joint.k22 = block[2];
    val inertia_sum = a.inv_inertia + b.inv_inertia;
    if (m.epsilon() < inertia_sum) {
        joint.angular_mass = 1.0 / inertia_sum;
    } else {
        joint.angular_mass = 0.0;
    }
    joint.motor_mass = joint.angular_mass;
    joint.angle_value = body.angle(b) - body.angle(a) - joint.reference_angle;
    joint.dt = dt;
    joint.prepared = true;
}

def revolute_warm_start(joint : Joint, a : Body, b : Body) : Unit {
    apply_velocity_impulse(a, b, joint.r_a, joint.r_b, m.vec2(joint.impulse_x, joint.impulse_y));
    apply_angular_velocity_impulse(a, b, joint.motor_impulse + joint.limit_impulse);
}

def revolute_solve_velocity(joint : Joint, a : Body, b : Body) : Unit {
    if (joint.enable_motor) {
        val cdot = b.angular_velocity - a.angular_velocity - joint.motor_speed;
        var impulse = 0.0 - joint.motor_mass * cdot;
        val old = joint.motor_impulse;
        val limit = joint.max_motor_force * joint.dt;
        var next = old + impulse;
        if (0.0 < joint.max_motor_force) {
            next = m.clamp(next, 0.0 - limit, limit);
        }
        joint.motor_impulse = next;
        impulse = next - old;
        apply_angular_velocity_impulse(a, b, impulse);
    }
    val velocity = relative_velocity(a, b, joint.r_a, joint.r_b);
    val impulse = m.solve22(joint.k11, joint.k12, joint.k22, 0.0 - velocity.x, 0.0 - velocity.y);
    joint.impulse_x = joint.impulse_x + impulse.x;
    joint.impulse_y = joint.impulse_y + impulse.y;
    apply_velocity_impulse(a, b, joint.r_a, joint.r_b, impulse);

    if (joint.enable_limit) {
        val angle = body.angle(b) - body.angle(a) - joint.reference_angle;
        if (angle <= joint.lower) {
            val cdot = b.angular_velocity - a.angular_velocity;
            val error = angle - joint.lower;
            var impulse_value = 0.0 - joint.angular_mass * (cdot + 0.2 * error / joint.dt);
            val old = joint.limit_impulse;
            var next = old + impulse_value;
            if (next < 0.0) {
                next = 0.0;
            }
            joint.limit_impulse = next;
            impulse_value = next - old;
            apply_angular_velocity_impulse(a, b, impulse_value);
            return unit;
        }
        if (joint.upper < angle) {
            val cdot = b.angular_velocity - a.angular_velocity;
            val error = angle - joint.upper;
            var impulse_value = 0.0 - joint.angular_mass * (cdot + 0.2 * error / joint.dt);
            val old = joint.limit_impulse;
            var next = old + impulse_value;
            if (0.0 < next) {
                next = 0.0;
            }
            joint.limit_impulse = next;
            impulse_value = next - old;
            apply_angular_velocity_impulse(a, b, impulse_value);
        }
    }
}

def revolute_solve_position(joint : Joint, a : Body, b : Body) : Unit {
    val p_a = anchor_a(joint, a);
    val p_b = anchor_b(joint, b);
    var error = m.sub(p_b, p_a);
    val length = m.length(error);
    if (0.2 < length) {
        error = m.scale(error, 0.2 / length);
    }
    error = m.scale(error, 0.2);
    val com_a = body.center_of_mass(a);
    val com_b = body.center_of_mass(b);
    val r_a = m.sub(p_a, com_a);
    val r_b = m.sub(p_b, com_b);
    val block = m.point_block(a.inv_mass, a.inv_inertia, r_a,
        b.inv_mass, b.inv_inertia, r_b);
    val impulse = m.solve22(block[0], block[1], block[2], 0.0 - error.x, 0.0 - error.y);
    apply_position_impulse(a, b, r_a, r_b, impulse);

    if (joint.enable_limit) {
        val angle = body.angle(b) - body.angle(a) - joint.reference_angle;
        var correction = 0.0;
        if (angle < joint.lower) {
            correction = joint.lower - angle;
        }
        if (joint.upper < angle) {
            correction = joint.upper - angle;
        }
        if (correction != 0.0) {
            val mass = 1.0 / (a.inv_inertia + b.inv_inertia);
            apply_angular_position_impulse(a, b, 0.2 * correction * mass);
        }
    }
}

# ---- prismatic joint ------------------------------------------------------

def prismatic_prepare(joint : Joint, a : Body, b : Body, dt : Double) : Unit {
    var axis = m.rot_rotate(a.rotation, joint.local_axis_a);
    if (m.length(axis) < m.epsilon()) {
        axis = m.unit_x();
    }
    axis = m.normalize(axis);
    joint.axis = axis;
    joint.perp = m.vec2(0.0 - axis.y, axis.x);
    val p_a = anchor_a(joint, a);
    val p_b = anchor_b(joint, b);
    val com_a = body.center_of_mass(a);
    val com_b = body.center_of_mass(b);
    joint.r_a = m.sub(p_a, com_a);
    joint.r_b = m.sub(p_b, com_b);
    val delta = m.sub(p_b, p_a);
    joint.translation = m.dot(axis, delta);
    joint.mass = m.point_mass(a.inv_mass, a.inv_inertia, joint.r_a,
        b.inv_mass, b.inv_inertia, joint.r_b, joint.perp);
    joint.motor_mass = m.point_mass(a.inv_mass, a.inv_inertia, joint.r_a,
        b.inv_mass, b.inv_inertia, joint.r_b, axis);
    val inertia_sum = a.inv_inertia + b.inv_inertia;
    if (m.epsilon() < inertia_sum) {
        joint.angular_mass = 1.0 / inertia_sum;
    } else {
        joint.angular_mass = 0.0;
    }
    joint.dt = dt;
    joint.prepared = true;
}

def prismatic_warm_start(joint : Joint, a : Body, b : Body) : Unit {
    val impulse = m.add(
        m.scale(joint.perp, joint.perp_impulse),
        m.scale(joint.axis, joint.motor_impulse + joint.limit_impulse)
    );
    apply_velocity_impulse(a, b, joint.r_a, joint.r_b, impulse);
    apply_angular_velocity_impulse(a, b, joint.angular_impulse);
}

def prismatic_solve_velocity(joint : Joint, a : Body, b : Body) : Unit {
    # Relative rotation is locked.
    val angular_error = b.angular_velocity - a.angular_velocity;
    val angular_impulse = 0.0 - joint.angular_mass * angular_error;
    apply_angular_velocity_impulse(a, b, angular_impulse);

    # Motion perpendicular to the slider axis is forbidden.
    val velocity = relative_velocity(a, b, joint.r_a, joint.r_b);
    val perpendicular_error = m.dot(velocity, joint.perp);
    val perpendicular_impulse = 0.0 - joint.mass * perpendicular_error;
    joint.perp_impulse = joint.perp_impulse + perpendicular_impulse;
    apply_velocity_impulse(a, b, joint.r_a, joint.r_b, m.scale(joint.perp, perpendicular_impulse));

    if (joint.enable_motor) {
        val cdot = m.dot(velocity, joint.axis) - joint.motor_speed;
        var impulse = 0.0 - joint.motor_mass * cdot;
        val old = joint.motor_impulse;
        var next = old + impulse;
        if (0.0 < joint.max_motor_force) {
            val limit = joint.max_motor_force * joint.dt;
            next = m.clamp(next, 0.0 - limit, limit);
        }
        joint.motor_impulse = next;
        impulse = next - old;
        apply_velocity_impulse(a, b, joint.r_a, joint.r_b, m.scale(joint.axis, impulse));
    }

    if (joint.enable_limit) {
        val p_a = anchor_a(joint, a);
        val p_b = anchor_b(joint, b);
        val translation = m.dot(joint.axis, m.sub(p_b, p_a));
        if (translation <= joint.lower or joint.upper <= translation) {
            val low = translation - joint.lower;
            val high = translation - joint.upper;
            var error = 0.0;
            if (low < 0.0) {
                error = low;
            }
            if (0.0 < high) {
                error = high;
            }
            if (error != 0.0) {
                var impulse = 0.0 - joint.motor_mass
                    * (m.dot(velocity, joint.axis) + 0.2 * error / joint.dt);
                val old = joint.limit_impulse;
                var next = old + impulse;
                if (error < 0.0) {
                    if (next < 0.0) {
                        next = 0.0;
                    }
                } else {
                    if (0.0 < next) {
                        next = 0.0;
                    }
                }
                joint.limit_impulse = next;
                impulse = next - old;
                apply_velocity_impulse(a, b, joint.r_a, joint.r_b, m.scale(joint.axis, impulse));
            }
        }
    }
}

def prismatic_solve_position(joint : Joint, a : Body, b : Body) : Unit {
    val p_a = anchor_a(joint, a);
    val p_b = anchor_b(joint, b);
    val com_a = body.center_of_mass(a);
    val com_b = body.center_of_mass(b);
    val r_a = m.sub(p_a, com_a);
    val r_b = m.sub(p_b, com_b);
    val delta = m.sub(p_b, p_a);

    val perpendicular_error = 0.2 * m.clamp(m.dot(delta, joint.perp), 0.0 - 0.2, 0.2);
    val perp_mass = m.point_mass(a.inv_mass, a.inv_inertia, r_a,
        b.inv_mass, b.inv_inertia, r_b, joint.perp);
    apply_position_impulse(a, b, r_a, r_b, m.scale(joint.perp, 0.0 - perpendicular_error * perp_mass));

    val angular_error = body.angle(b) - body.angle(a) - joint.reference_angle;
    var angular_mass = 0.0;
    val inertia_sum = a.inv_inertia + b.inv_inertia;
    if (m.epsilon() < inertia_sum) {
        angular_mass = 1.0 / inertia_sum;
    }
    apply_angular_position_impulse(a, b, 0.0 - 0.2 * angular_error * angular_mass);

    if (joint.enable_limit) {
        val new_delta = m.sub(anchor_b(joint, b), anchor_a(joint, a));
        val translation = m.dot(joint.axis, new_delta);
        var error = 0.0;
        if (translation < joint.lower) {
            error = translation - joint.lower;
        }
        if (joint.upper < translation) {
            error = translation - joint.upper;
        }
        if (error != 0.0) {
            error = 0.2 * m.clamp(error, 0.0 - 0.2, 0.2);
            val axis_mass = m.point_mass(a.inv_mass, a.inv_inertia, r_a,
                b.inv_mass, b.inv_inertia, r_b, joint.axis);
            apply_position_impulse(a, b, r_a, r_b, m.scale(joint.axis, 0.0 - error * axis_mass));
        }
    }
}

# ---- weld joint -----------------------------------------------------------

def weld_prepare(joint : Joint, a : Body, b : Body, dt : Double) : Unit {
    val p_a = anchor_a(joint, a);
    val p_b = anchor_b(joint, b);
    joint.r_a = m.sub(p_a, body.center_of_mass(a));
    joint.r_b = m.sub(p_b, body.center_of_mass(b));
    val block = m.point_block(a.inv_mass, a.inv_inertia, joint.r_a,
        b.inv_mass, b.inv_inertia, joint.r_b);
    joint.k11 = block[0];
    joint.k12 = block[1];
    joint.k22 = block[2];
    joint.angle_value = body.angle(b) - body.angle(a) - joint.reference_angle;
    val inertia_sum = a.inv_inertia + b.inv_inertia;
    if (m.epsilon() < inertia_sum) {
        joint.angular_mass = 1.0 / inertia_sum;
    } else {
        joint.angular_mass = 0.0;
    }
    joint.dt = dt;
    joint.prepared = true;
}

def weld_warm_start(joint : Joint, a : Body, b : Body) : Unit {
    apply_velocity_impulse(a, b, joint.r_a, joint.r_b, m.vec2(joint.impulse_x, joint.impulse_y));
    apply_angular_velocity_impulse(a, b, joint.angular_impulse);
}

def weld_solve_velocity(joint : Joint, a : Body, b : Body) : Unit {
    val velocity = relative_velocity(a, b, joint.r_a, joint.r_b);
    val impulse = m.solve22(joint.k11, joint.k12, joint.k22, 0.0 - velocity.x, 0.0 - velocity.y);
    joint.impulse_x = joint.impulse_x + impulse.x;
    joint.impulse_y = joint.impulse_y + impulse.y;
    apply_velocity_impulse(a, b, joint.r_a, joint.r_b, impulse);

    val angular_error = b.angular_velocity - a.angular_velocity;
    val angular_impulse = 0.0 - joint.angular_mass * angular_error;
    joint.angular_impulse = joint.angular_impulse + angular_impulse;
    apply_angular_velocity_impulse(a, b, angular_impulse);
}

def weld_solve_position(joint : Joint, a : Body, b : Body) : Unit {
    val p_a = anchor_a(joint, a);
    val p_b = anchor_b(joint, b);
    var error = m.sub(p_b, p_a);
    val length = m.length(error);
    if (0.2 < length) {
        error = m.scale(error, 0.2 / length);
    }
    error = m.scale(error, 0.2);
    val com_a = body.center_of_mass(a);
    val com_b = body.center_of_mass(b);
    val r_a = m.sub(p_a, com_a);
    val r_b = m.sub(p_b, com_b);
    val block = m.point_block(a.inv_mass, a.inv_inertia, r_a,
        b.inv_mass, b.inv_inertia, r_b);
    val impulse = m.solve22(block[0], block[1], block[2], 0.0 - error.x, 0.0 - error.y);
    apply_position_impulse(a, b, r_a, r_b, impulse);

    val angular_error = body.angle(b) - body.angle(a) - joint.reference_angle;
    var angular_mass = 0.0;
    val inertia_sum = a.inv_inertia + b.inv_inertia;
    if (m.epsilon() < inertia_sum) {
        angular_mass = 1.0 / inertia_sum;
    }
    apply_angular_position_impulse(a, b, 0.0 - 0.2 * angular_error * angular_mass);
}

# ---- mouse joint ----------------------------------------------------------

def mouse_prepare(joint : Joint, a : Body, dt : Double) : Unit {
    val p_a = body.world_point(a, joint.local_anchor_a);
    joint.r_a = m.sub(p_a, body.center_of_mass(a));
    val block = m.point_block(a.inv_mass, a.inv_inertia, joint.r_a,
        0.0, 0.0, m.zero());
    joint.k11 = block[0];
    joint.k12 = block[1];
    joint.k22 = block[2];
    joint.gamma = 0.0;
    joint.bias_x = 0.0;
    joint.bias_y = 0.0;
    joint.dt = dt;
    if (0.0 < joint.frequency) {
        var effective_mass = a.mass;
        if (effective_mass <= 0.0) {
            effective_mass = 1.0;
        }
        val omega = 2.0 * m.pi() * joint.frequency;
        val damping = 2.0 * effective_mass * joint.damping_ratio * omega;
        val spring = effective_mass * omega * omega;
        joint.gamma = 1.0 / (dt * (damping + dt * spring));
        joint.k11 = joint.k11 + joint.gamma;
        joint.k22 = joint.k22 + joint.gamma;
        val beta = dt * spring * joint.gamma;
        val error = m.sub(p_a, joint.target);
        joint.bias_x = error.x * beta;
        joint.bias_y = error.y * beta;
    }
    joint.prepared = true;
}

def mouse_warm_start(joint : Joint, a : Body) : Unit {
    val impulse = m.vec2(joint.impulse_x, joint.impulse_y);
    a.linear_velocity = m.add_scaled(a.linear_velocity, impulse, a.inv_mass);
    a.angular_velocity = a.angular_velocity + a.inv_inertia * m.cross(joint.r_a, impulse);
}

def mouse_solve_velocity(joint : Joint, a : Body) : Unit {
    val velocity = m.add(a.linear_velocity, m.cross_scalar_vec(a.angular_velocity, joint.r_a));
    val impulse = m.solve22(
        joint.k11, joint.k12, joint.k22,
        0.0 - velocity.x - joint.bias_x - joint.gamma * joint.impulse_x,
        0.0 - velocity.y - joint.bias_y - joint.gamma * joint.impulse_y
    );
    val old_x = joint.impulse_x;
    val old_y = joint.impulse_y;
    joint.impulse_x = joint.impulse_x + impulse.x;
    joint.impulse_y = joint.impulse_y + impulse.y;
    if (0.0 < joint.max_force) {
        val maximum = joint.max_force * joint.dt;
        val length = m.length(m.vec2(joint.impulse_x, joint.impulse_y));
        if (maximum < length) {
            val scale = maximum / length;
            joint.impulse_x = joint.impulse_x * scale;
            joint.impulse_y = joint.impulse_y * scale;
        }
    }
    val applied = m.vec2(joint.impulse_x - old_x, joint.impulse_y - old_y);
    a.linear_velocity = m.add_scaled(a.linear_velocity, applied, a.inv_mass);
    a.angular_velocity = a.angular_velocity + a.inv_inertia * m.cross(joint.r_a, applied);
}

# ---- public dispatch ------------------------------------------------------

export def prepare(joint : Joint, a : Body, b : Body, dt : Double) : Unit {
    if (joint.kind == 0) {
        distance_prepare(joint, a, b, dt);
        return unit;
    }
    if (joint.kind == 1) {
        revolute_prepare(joint, a, b, dt);
        return unit;
    }
    if (joint.kind == 2) {
        prismatic_prepare(joint, a, b, dt);
        return unit;
    }
    if (joint.kind == 3) {
        weld_prepare(joint, a, b, dt);
        return unit;
    }
    mouse_prepare(joint, a, dt);
}

export def warm_start(joint : Joint, a : Body, b : Body) : Unit {
    if (joint.kind == 0) {
        distance_warm_start(joint, a, b);
        return unit;
    }
    if (joint.kind == 1) {
        revolute_warm_start(joint, a, b);
        return unit;
    }
    if (joint.kind == 2) {
        prismatic_warm_start(joint, a, b);
        return unit;
    }
    if (joint.kind == 3) {
        weld_warm_start(joint, a, b);
        return unit;
    }
    mouse_warm_start(joint, a);
}

export def solve_velocity(joint : Joint, a : Body, b : Body) : Unit {
    if (joint.kind == 0) {
        distance_solve_velocity(joint, a, b);
        return unit;
    }
    if (joint.kind == 1) {
        revolute_solve_velocity(joint, a, b);
        return unit;
    }
    if (joint.kind == 2) {
        prismatic_solve_velocity(joint, a, b);
        return unit;
    }
    if (joint.kind == 3) {
        weld_solve_velocity(joint, a, b);
        return unit;
    }
    mouse_solve_velocity(joint, a);
}

export def solve_position(joint : Joint, a : Body, b : Body) : Unit {
    if (joint.kind == 0) {
        distance_solve_position(joint, a, b);
        return unit;
    }
    if (joint.kind == 1) {
        revolute_solve_position(joint, a, b);
        return unit;
    }
    if (joint.kind == 2) {
        prismatic_solve_position(joint, a, b);
        return unit;
    }
    if (joint.kind == 3) {
        weld_solve_position(joint, a, b);
    }
}
