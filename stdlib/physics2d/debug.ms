module physics2d.debug;

import mugame.draw as draw;
import mugame.rect as rect;
import physics2d.math as m;
import physics2d.body as body;
import physics2d.joint as joint;
import physics2d.world as world;
import physics2d.fixture as fixture;
from mugame.color import Color, rgb, rgba, WHITE;
from mugame.rect import Point;
from mugame.surface import Surface;
from physics2d.world import World;

# Immediate-mode debug rendering for physics2d worlds.  The camera maps meters
# to pixels and flips the Y axis, so a world created with gravity (0, -10) is
# drawn with "up" on the screen.
#
#   val camera = debug.camera(40.0, 480.0, 560.0);
#   debug.draw_world(screen, world, camera);
#
# Applications that need a custom look can call draw_bodies, draw_joints and
# draw_contacts separately.

export record Camera {
    scale : Double,
    offset_x : Double,
    offset_y : Double
}

export record DebugOptions {
    bodies : Bool,
    joints : Bool,
    contacts : Bool,
    aabbs : Bool
}

export def camera(scale : Double, offset_x : Double, offset_y : Double) : Camera {
    return Camera(scale = scale, offset_x = offset_x, offset_y = offset_y);
}

export def options() : DebugOptions {
    return DebugOptions(bodies = true, joints = true, contacts = false, aabbs = false);
}

export def screen_x(camera_value : Camera, x : Double) : Int {
    return cvtInt(camera_value.offset_x + x * camera_value.scale);
}

export def screen_y(camera_value : Camera, y : Double) : Int {
    return cvtInt(camera_value.offset_y - y * camera_value.scale);
}

def to_point(camera_value : Camera, value : m.Vec2) : Point {
    return rect.point(screen_x(camera_value, value.x), screen_y(camera_value, value.y));
}

def body_color(value : body.Body) : Color {
    if (value.kind == 0) {
        return rgb(96, 108, 124);
    }
    if (value.kind == 1) {
        return rgb(72, 196, 160);
    }
    if (not value.awake) {
        return rgb(112, 120, 140);
    }
    return rgb(238, 158, 72);
}

def outline_color() : Color {
    return rgba(18, 24, 38, 230);
}

def draw_polygon_shape(target : Surface, camera_value : Camera, value : fixture.Fixture,
        color : Color) : Unit {
    val count = value.world_vertices.length();
    if (count < 3) {
        return unit;
    }
    val points = new Array[Point](count, rect.point(0, 0));
    for (i in 0:count) {
        points[i] = to_point(camera_value, value.world_vertices[i]);
    }
    draw.polygon(target, color, points, 0);
    draw.lines(target, outline_color(), points, 2, true);
}

def draw_circle_shape(target : Surface, camera_value : Camera, value : fixture.Fixture,
        color : Color) : Unit {
    val center = to_point(camera_value, value.world_center);
    val radius = cvtInt(value.radius * camera_value.scale);
    val safe_radius = m.max_double(1.0, cvtDouble(radius));
    draw.circle(target, color, center.x, center.y, cvtInt(safe_radius), 0);
    draw.circle(target, outline_color(), center.x, center.y, cvtInt(safe_radius), 2);
    val spoke = rect.point(center.x + cvtInt(safe_radius), center.y);
    draw.line(target, outline_color(), center.x, center.y, spoke.x, spoke.y, 1);
}

export def draw_bodies(target : Surface, world_value : World, camera_value : Camera) : Unit {
    for (i in 0:world_value.body_count) {
        val value = world_value.bodies[i];
        if (not value.enabled) {
            continue;
        }
        val color = body_color(value);
        for (fi in 0:value.fixture_count) {
            val f = value.fixtures[fi];
            if (f.kind == 0) {
                draw_circle_shape(target, camera_value, f, color);
            } else {
                draw_polygon_shape(target, camera_value, f, color);
            }
        }
    }
}

export def draw_aabbs(target : Surface, world_value : World, camera_value : Camera) : Unit {
    val color = rgba(120, 220, 255, 120);
    for (i in 0:world_value.body_count) {
        val value = world_value.bodies[i];
        if (not value.enabled) {
            continue;
        }
        val lower = to_point(camera_value, value.aabb.lower);
        val upper = to_point(camera_value, value.aabb.upper);
        val width = upper.x - lower.x;
        val height = upper.y - lower.y;
        if (2 < width and 2 < height) {
            draw.rect(target, color, lower.x, lower.y, width, height, 1);
        }
    }
}

def draw_joint_anchor(target : Surface, camera_value : Camera, value : m.Vec2, color : Color) : Unit {
    val point = to_point(camera_value, value);
    draw.circle(target, color, point.x, point.y, 4, 0);
}

export def draw_joints(target : Surface, world_value : World, camera_value : Camera) : Unit {
    val color = rgb(110, 210, 255);
    for (i in 0:world_value.joint_count) {
        val value = world_value.joints[i];
        if (not value.active) {
            continue;
        }
        val a = world.body_at(world_value, value.body_a);
        if (value.kind == joint.mouse_kind()) {
            val anchor = body.world_point(a, value.local_anchor_a);
            val start_point = to_point(camera_value, anchor);
            val target_point = to_point(camera_value, value.target);
            draw.line(target, color, start_point.x, start_point.y, target_point.x, target_point.y, 2);
            draw_joint_anchor(target, camera_value, value.target, color);
            continue;
        }
        val b = world.body_at(world_value, value.body_b);
        if (not b.enabled) {
            continue;
        }
        val anchor_a = body.world_point(a, value.local_anchor_a);
        val anchor_b = body.world_point(b, value.local_anchor_b);
        val pa = to_point(camera_value, anchor_a);
        val pb = to_point(camera_value, anchor_b);
        draw.line(target, color, pa.x, pa.y, pb.x, pb.y, 2);
        draw_joint_anchor(target, camera_value, anchor_a, color);
        draw_joint_anchor(target, camera_value, anchor_b, color);
        if (value.kind == joint.prismatic_kind()) {
            val axis = body.world_vector(a, value.local_axis_a);
            val end = m.add(anchor_a, m.scale(axis, 2.0));
            val pe = to_point(camera_value, end);
            draw.line(target, rgba(110, 210, 255, 150), pa.x, pa.y, pe.x, pe.y, 1);
        }
    }
}

export def draw_contacts(target : Surface, world_value : World, camera_value : Camera) : Unit {
    val color = rgb(255, 96, 96);
    val sensor_color = rgb(120, 255, 150);
    for (i in 0:world_value.contact_count) {
        val value = world_value.contacts[i];
        val draw_color = sensor_color if value.sensor else color;
        for (pi in 0:value.point_count) {
            val point = value.points[pi];
            val middle = m.mid(point.point_a, point.point_b);
            val screen = to_point(camera_value, middle);
            draw.circle(target, draw_color, screen.x, screen.y, 4, 0);
            if (not value.sensor) {
                val end = m.add(middle, m.scale(value.normal, 0.35));
                val tip = to_point(camera_value, end);
                draw.line(target, draw_color, screen.x, screen.y, tip.x, tip.y, 2);
            }
        }
    }
}

export def draw_world(target : Surface, world_value : World, camera_value : Camera) : Unit {
    draw_bodies(target, world_value, camera_value);
    draw_joints(target, world_value, camera_value);
    draw_contacts(target, world_value, camera_value);
}

export def draw_sleeping_label(target : Surface, world_value : World, camera_value : Camera) : Unit {
    for (i in 0:world_value.body_count) {
        val value = world_value.bodies[i];
        if (value.enabled and value.kind == 2 and not value.awake) {
            val center = body.center_of_mass(value);
            val point = to_point(camera_value, center);
            draw.point(target, rgba(255, 255, 255, 160), point.x, point.y, 2);
        }
    }
}
