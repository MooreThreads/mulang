module physics2d.fixture;

import physics2d.math as m;
import physics2d.shape as shape;
from physics2d.math import Vec2, Rot, AABB;

export record Fixture {
    var shape : shape.Shape,
    var density : Double,
    var friction : Double,
    var restitution : Double,
    var sensor : Bool,
    var category : Int,
    var mask : Int,
    var group : Int,
    var enabled : Bool,
    # Derived shape data, fixed after construction.
    var kind : Int,
    var radius : Double,
    var local_center : Vec2,
    var local_vertices : Array[Vec2],
    var local_normals : Array[Vec2],
    var mass : Double,
    var inertia : Double,
    # World-space cache refreshed by sync().
    var position : Vec2,
    var rotation : Rot,
    var world_center : Vec2,
    var world_vertices : Array[Vec2],
    var world_normals : Array[Vec2],
    var aabb : AABB
}

# A fixture couples one shape to a body and caches the shape's world-space
# representation for the current body transform.  The cache lets collision
# detection avoid re-transforming every vertex for every candidate pair.
#
# Shapes are expressed in body-local coordinates.  `density` is only used when
# the owning body recomputes its mass; a density of zero makes a fixture
# massless (useful for sensors or decorative parts of a dynamic body).

export def default_friction() : Double {
    return 0.2;
}

export def default_restitution() : Double {
    return 0.0;
}

export def category_default() : Int {
    return 1;
}

export def mask_default() : Int {
    return 0xFFFF;
}

export def empty_fixture() : Fixture {
    val empty_shape = shape.circle(0.001);
    val data = shape.mass_data(empty_shape, 1.0);
    return Fixture(
        shape = empty_shape,
        density = 1.0,
        friction = 0.2,
        restitution = 0.0,
        sensor = false,
        category = 1,
        mask = 0xFFFF,
        group = 0,
        enabled = true,
        kind = 0,
        radius = 0.001,
        local_center = m.zero(),
        local_vertices = new Array[Vec2](0, m.zero()),
        local_normals = new Array[Vec2](0, m.zero()),
        mass = data.mass,
        inertia = data.inertia,
        position = m.zero(),
        rotation = m.rot_identity(),
        world_center = m.zero(),
        world_vertices = new Array[Vec2](0, m.zero()),
        world_normals = new Array[Vec2](0, m.zero()),
        aabb = m.aabb(0.0, 0.0, 0.0, 0.0)
    );
}

export def create(shape_value : shape.Shape, density : Double) : Fixture {
    val fixture = empty_fixture();
    fixture.shape = shape_value;
    fixture.density = density;
    fixture.kind = shape.shape_kind(shape_value);
    fixture.radius = shape.shape_radius(shape_value);
    val data = shape.mass_data(shape_value, density);
    fixture.local_center = data.center;
    fixture.mass = data.mass;
    fixture.inertia = data.inertia;
    val source_vertices = shape.shape_vertices(shape_value);
    val local_vertices = new Array[Vec2](source_vertices.length(), m.zero());
    for (i in 0:source_vertices.length()) {
        local_vertices[i] = source_vertices[i];
    }
    fixture.local_vertices = local_vertices;
    fixture.local_normals = shape.compute_normals(local_vertices);
    fixture.world_vertices = new Array[Vec2](local_vertices.length(), m.zero());
    fixture.world_normals = new Array[Vec2](local_vertices.length(), m.zero());
    val center = shape.shape_center(shape_value);
    fixture.world_center = m.vec2(center.x, center.y);
    return fixture;
}

export def make(shape_value : shape.Shape, density : Double, friction : Double, restitution : Double) : Fixture {
    val fixture = create(shape_value, density);
    fixture.friction = friction;
    fixture.restitution = restitution;
    return fixture;
}

export def make_sensor(shape_value : shape.Shape) : Fixture {
    val fixture = create(shape_value, 1.0);
    fixture.sensor = true;
    return fixture;
}

# Recompute the world-space cache.  Called by the world for every active body
# after integration and after position correction.
export def sync(fixture : Fixture, position : Vec2, rotation : Rot) : Unit {
    # Keep snapshots instead of aliasing the body's mutable Vec2/Rot records.
    fixture.position = m.vec2(position.x, position.y);
    fixture.rotation = Rot(s = rotation.s, c = rotation.c);
    fixture.world_center = m.add(position, m.rot_rotate(rotation, fixture.local_center));
    if (fixture.kind == 0) {
        val radius = fixture.radius;
        fixture.aabb = m.aabb(
            fixture.world_center.x - radius,
            fixture.world_center.y - radius,
            fixture.world_center.x + radius,
            fixture.world_center.y + radius
        );
        return unit;
    }
    val n = fixture.local_vertices.length();
    if (n == 0) {
        fixture.aabb = m.aabb(position.x, position.y, position.x, position.y);
        return unit;
    }
    var lower_x = 0.0;
    var lower_y = 0.0;
    var upper_x = 0.0;
    var upper_y = 0.0;
    for (i in 0:n) {
        val world = m.add(position, m.rot_rotate(rotation, fixture.local_vertices[i]));
        fixture.world_vertices[i] = world;
        fixture.world_normals[i] = m.rot_rotate(rotation, fixture.local_normals[i]);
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
    fixture.aabb = m.aabb(lower_x, lower_y, upper_x, upper_y);
}

export def should_collide(a : Fixture, b : Fixture) : Bool {
    if (not a.enabled or not b.enabled) {
        return false;
    }
    if (a.group != 0 and a.group == b.group) {
        return 0 < a.group;
    }
    val category_a = a.category & b.mask;
    val category_b = b.category & a.mask;
    return category_a != 0 and category_b != 0;
}

export def is_circle(fixture : Fixture) : Bool {
    return fixture.kind == 0;
}

export def is_polygon(fixture : Fixture) : Bool {
    return fixture.kind == 1;
}
