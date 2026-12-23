# Interactive physics2d sandbox.
#
#   examples/physics2d/run.sh
#
# Headless verification:
#   GAME_FRAMES=180 GAME_SCREENSHOT=/tmp/physics2d.png SDL_VIDEODRIVER=dummy \
#       build/vm/mulang-vm build/physics2d/demo.mlgb

import mugame.display as display;
import mugame.draw as draw;
import mugame.event as event;
import mugame.font as font;
import mugame.key as key;
import mugame.time as time;
import std.process as process;
import std.fs as fs;
import std.string as str;
import physics2d.body as body;
import physics2d.joint as joint;
import physics2d.world as physics;
import physics2d.debug as debug;
from mugame.color import Color, rgb, rgba, WHITE, YELLOW;
from mugame.surface import Surface;
from physics2d.world import World;

val WIDTH : Int = 960;
val HEIGHT : Int = 640;
val SCALE : Double = 40.0;
val OFFSET_X : Double = 480.0;
val OFFSET_Y : Double = 570.0;
val FIXED_DT : Double = 1.0 / 30.0;

def parse_int(name : String, fallback : Int) : Int {
    val text = process.environment(name);
    if (text == "") {
        return fallback;
    }
    var value = 0;
    var index = 0;
    var negative = false;
    if (str.byte_at(text, 0) == 45) {
        negative = true;
        index = 1;
    }
    while (index < str.length(text)) {
        val code = str.byte_at(text, index);
        if (code < 48 or 57 < code) {
            return fallback;
        }
        value = value * 10 + (code - 48);
        index = index + 1;
    }
    if (negative) {
        return 0 - value;
    }
    return value;
}

def clamp(value : Double, low : Double, high : Double) : Double {
    if (value < low) {
        return low;
    }
    if (high < value) {
        return high;
    }
    return value;
}

def add_anchor(world : World, x : Double, y : Double) : Int {
    return physics.create_body(world, body.static_kind(), x, y, 0.0);
}

def make_pyramid(world : World) : Unit {
    val stone = physics.material(1.0, 0.6, 0.0);
    for (row in 0:5) {
        val count = 5 - row;
        val y = 0.5 + cvtDouble(row) * 1.03;
        for (column in 0:count) {
            val x = 4.0 + (cvtDouble(column) - cvtDouble(count - 1) * 0.5) * 1.04;
            physics.add_box(world, body.dynamic_kind(), x, y, 0.5, 0.5, stone);
        }
    }
}

def make_seesaw(world : World) : Unit {
    val pivot = add_anchor(world, -3.0, 3.0);
    val plank = physics.add_box(world, body.dynamic_kind(), -3.0, 3.0, 2.0, 0.12, physics.material(2.0, 0.5, 0.0));
    val hinge = joint.revolute(physics.body_at(world, pivot), physics.body_at(world, plank), -3.0, 3.0);
    physics.add_joint(world, hinge);
    val crate = physics.material(1.0, 0.5, 0.0);
    physics.add_box(world, body.dynamic_kind(), -4.4, 4.5, 0.45, 0.45, crate);
    physics.add_box(world, body.dynamic_kind(), -4.1, 5.6, 0.35, 0.35, crate);
}

def make_bridge(world : World) : Unit {
    val left = add_anchor(world, -8.5, 7.5);
    val right = add_anchor(world, -0.5, 7.5);
    val plank_material = physics.material(1.5, 0.4, 0.0);
    var previous = left;
    var previous_x = -8.5;
    for (i in 0:8) {
        val center_x = -8.0 + cvtDouble(i);
        val plank = physics.add_box(world, body.dynamic_kind(), center_x, 7.5, 0.5, 0.1, plank_material);
        val hinge = joint.revolute(physics.body_at(world, previous), physics.body_at(world, plank), previous_x, 7.5);
        physics.add_joint(world, hinge);
        previous = plank;
        previous_x = center_x + 0.5;
    }
    val last = joint.revolute(physics.body_at(world, previous), physics.body_at(world, right), -0.5, 7.5);
    physics.add_joint(world, last);
}

def make_slider(world : World) : Unit {
    val rail = physics.add_box(world, body.static_kind(), 8.0, 4.5, 3.0, 0.1, physics.material(1.0, 0.5, 0.0));
    val platform = physics.add_box(world, body.dynamic_kind(), 8.0, 4.5, 0.8, 0.15, physics.material(1.0, 0.4, 0.0));
    val slider = joint.prismatic(physics.body_at(world, rail), physics.body_at(world, platform), 8.0, 4.5, 1.0, 0.0);
    joint.set_limits(slider, true, -2.0, 2.0);
    joint.set_enable_motor(slider, true, 1.2, 30.0);
    physics.add_joint(world, slider);
    physics.add_circle(world, body.dynamic_kind(), 8.0, 5.2, 0.3, physics.material(1.0, 0.4, 0.0));
    val ball = physics.add_circle(world, body.dynamic_kind(), 8.0, 5.2, 0.3, physics.material(1.0, 0.4, 0.0));
    physics.destroy_body(world, ball);
}

def make_world() : World {
    val world = physics.create(0.0, -10.0);
    physics.set_iterations(world, 6, 2);
    val ground = physics.material(1.0, 0.7, 0.0);
    physics.add_box(world, body.static_kind(), 0.0, -0.5, 12.0, 0.5, ground);
    physics.add_box(world, body.static_kind(), -12.0, 5.0, 0.5, 5.5, ground);
    physics.add_box(world, body.static_kind(), 12.0, 5.0, 0.5, 5.5, ground);
    physics.add_box_at(world, body.static_kind(), -7.5, 1.2, 0.32, 3.2, 0.15, physics.material(1.0, 0.6, 0.0));
    make_pyramid(world);
    make_seesaw(world);
    make_bridge(world);
    make_slider(world);
    val ball_material = physics.material(1.0, 0.35, 0.55);
    physics.add_circle(world, body.dynamic_kind(), -9.0, 5.0, 0.45, ball_material);
    physics.add_circle(world, body.dynamic_kind(), -8.4, 6.2, 0.3, ball_material);
    physics.add_circle(world, body.dynamic_kind(), -7.6, 7.0, 0.38, ball_material);
    return world;
}

var world : World = make_world();
var paused : Bool = false;
var show_contacts : Bool = true;
var show_aabbs : Bool = false;
var dragging : Bool = false;
var drag_joint : Int = -1;
var spawn_index : Int = 0;
val showcase = process.environment("GAME_SHOWCASE") != "";
var showcase_joint : Int = -1;
var showcase_body : Int = -1;

def show_int(value : Int) : String {
    return "%d" % (value,);
}

def pad5(value : Int) : String {
    var text = show_int(value);
    while (str.length(text) < 5) {
        text = "0" + text;
    }
    return text;
}

def world_x(screen_x_value : Int) : Double {
    return (cvtDouble(screen_x_value) - OFFSET_X) / SCALE;
}

def world_y(screen_y_value : Int) : Double {
    return (OFFSET_Y - cvtDouble(screen_y_value)) / SCALE;
}

def reset_scene() : Unit {
    world = make_world();
    dragging = false;
    drag_joint = -1;
    spawn_index = 0;
}

def spawn_at(x : Double, y : Double) : Unit {
    spawn_index = spawn_index + 1;
    val safe_y = clamp(y, 0.6, 12.5);
    val safe_x = clamp(x, -11.0, 11.0);
    if (spawn_index % 3 == 0) {
        physics.add_circle(world, body.dynamic_kind(), safe_x, safe_y, 0.32,
            physics.material(1.0, 0.35, 0.55));
    } else {
        physics.add_box_at(world, body.dynamic_kind(), safe_x, safe_y,
            cvtDouble(spawn_index) * 0.23, 0.32, 0.32,
            physics.material(1.0, 0.5, 0.1));
    }
}

def pick_body(x : Double, y : Double) : Int {
    val ids = physics.point_query(world, x, y);
    var picked = 0 - 1;
    for (i in 0:ids.length()) {
        val value = physics.body_at(world, ids[i]);
        if (value.kind == 2 and value.enabled) {
            picked = ids[i];
        }
    }
    return picked;
}

def spawn_with_velocity(x : Double, y : Double, radius : Double, density : Double,
        velocity_x : Double, velocity_y : Double) : Int {
    val id = physics.add_circle(world, body.dynamic_kind(), x, y, radius,
        physics.material(density, 0.4, 0.25));
    body.set_linear_velocity(physics.body_at(world, id), velocity_x, velocity_y);
    return id;
}

def push_near(x : Double, y : Double, impulse_x : Double, impulse_y : Double) : Unit {
    val ids = physics.point_query(world, x, y);
    for (i in 0:ids.length()) {
        val value = physics.body_at(world, ids[i]);
        if (value.kind == 2 and value.enabled) {
            body.apply_impulse_at(value, impulse_x, impulse_y, x, y);
        }
    }
}

# Scripted actions for the recorded showcase.  Activating GAME_SHOWCASE makes
# the sandbox drive itself: drag a ball across the scene, drop a wrecking
# ball on the pyramid, load the bridge, and knock the seesaw.
def showcase_step(frame : Int) : Unit {
    if (frame == 5) {
        showcase_body = physics.add_circle(world, body.dynamic_kind(), -10.5, 0.8, 0.45,
            physics.material(2.0, 0.4, 0.3));
        val drag = joint.mouse(physics.body_at(world, showcase_body), -10.5, 0.8);
        drag.max_force = 4000.0;
        showcase_joint = physics.add_joint(world, drag);
    }
    if (15 <= frame and frame <= 45 and 0 <= showcase_joint) {
        var t = cvtDouble(frame - 15) / 30.0;
        t = clamp(t, 0.0, 1.0);
        joint.set_target(physics.joint_at(world, showcase_joint),
            -10.5,
            0.8 + 4.2 * t);
    }
    if (46 <= frame and frame <= 150 and 0 <= showcase_joint) {
        var t = cvtDouble(frame - 45) / 105.0;
        t = clamp(t, 0.0, 1.0);
        joint.set_target(physics.joint_at(world, showcase_joint),
            -10.5 + 15.0 * t,
            5.0);
    }
    if (frame == 151 and 0 <= showcase_joint) {
        physics.destroy_joint(world, showcase_joint);
        showcase_joint = -1;
    }
    if (frame == 175) {
        spawn_with_velocity(4.0, 9.5, 0.55, 4.0, 0.0, -7.0);
    }
    if (frame == 235) {
        spawn_with_velocity(-5.0, 9.2, 0.35, 2.0, 0.5, 0.0);
        spawn_with_velocity(-4.4, 9.8, 0.35, 2.0, -0.2, 0.0);
        spawn_with_velocity(-3.8, 10.4, 0.35, 2.0, 0.3, 0.0);
    }
    if (frame == 315) {
        spawn_with_velocity(-4.0, 8.5, 0.40, 3.0, 0.0, -5.0);
        spawn_with_velocity(-2.0, 9.0, 0.35, 3.0, 0.0, -6.0);
    }
    if (frame == 385) {
        spawn_with_velocity(8.0, 9.0, 0.30, 2.0, 0.0, -5.0);
        spawn_with_velocity(7.2, 9.6, 0.30, 2.0, 0.0, -5.0);
        spawn_with_velocity(8.8, 10.2, 0.30, 2.0, 0.0, -5.0);
    }
    if (frame == 455) {
        push_near(4.0, 1.2, 12.0, 8.0);
        push_near(3.2, 2.2, -10.0, 7.0);
    }
    if (frame == 520) {
        spawn_with_velocity(-11.0, 3.0, 0.55, 5.0, 9.0, 1.0);
    }
}

display.init();
val screen : Surface = display.set_mode(WIDTH, HEIGHT);
display.set_caption("mulang physics2d");
val face = font.default_font(17);
val title = font.default_font(26);
val camera = debug.camera(SCALE, OFFSET_X, OFFSET_Y);
val frame_limit = parse_int("GAME_FRAMES", 0);
val screenshot = process.environment("GAME_SCREENSHOT");
val record_dir = process.environment("GAME_RECORD_DIR");
var record_every = parse_int("GAME_RECORD_EVERY", 1);
if (record_every < 1) {
    record_every = 1;
}
if (record_dir != "") {
    fs.create_directories(record_dir);
}
val clock = time.clock(60);
val physics_dt : Double = 1.0 / 60.0 if showcase else FIXED_DT;
var accumulator : Double = 0.0;
var frames : Int = 0;
var running : Bool = true;

while (running) {
    val events = event.get();
    for (i in 0:events.length()) {
        val value = events[i];
        if (event.is_quit(value) or event.is_key(value, key.K_ESCAPE)) {
            running = false;
        }
        if (event.is_key(value, key.K_P) and not value.repeat) {
            paused = not paused;
        }
        if (event.is_key(value, key.K_R) and not value.repeat) {
            reset_scene();
        }
        if (event.is_key(value, key.K_C) and not value.repeat) {
            show_contacts = not show_contacts;
        }
        if (event.is_key(value, key.K_A) and not value.repeat) {
            show_aabbs = not show_aabbs;
        }
        if (event.is_key(value, key.K_SPACE) and not value.repeat) {
            spawn_at(world_x(value.x), world_y(value.y));
        }
        if (event.is_mouse_down(value) and not dragging) {
            val x = world_x(value.x);
            val y = world_y(value.y);
            val picked = pick_body(x, y);
            if (0 <= picked) {
                val drag = joint.mouse(physics.body_at(world, picked), x, y);
                joint.set_target(drag, x, y);
                drag_joint = physics.add_joint(world, drag);
                dragging = true;
            } else {
                spawn_at(x, y);
            }
        }
        if (event.is_mouse_move(value) and dragging) {
            joint.set_target(physics.joint_at(world, drag_joint), world_x(value.x), world_y(value.y));
        }
        if (event.is_mouse_up(value) and dragging) {
            physics.destroy_joint(world, drag_joint);
            dragging = false;
            drag_joint = -1;
        }
    }

    if (showcase and not paused) {
        showcase_step(frames);
    }

    if (showcase) {
        # Showcase/recording runs one fixed step per rendered frame, so the
        # output is independent of PNG encoding speed and matches the video
        # frame rate exactly.
        if (record_dir == "") {
            clock.tick();
        }
        if (not paused) {
            physics.step(world, physics_dt);
        }
    } else {
        val elapsed_ms = clock.tick();
        if (not paused) {
            var elapsed = cvtDouble(elapsed_ms) / 1000.0;
            if (0.1 < elapsed) {
                elapsed = 0.1;
            }
            accumulator = accumulator + elapsed;
            while (physics_dt <= accumulator) {
                physics.step(world, physics_dt);
                accumulator = accumulator - physics_dt;
            }
        }
    }

    draw.fill(screen, rgb(18, 24, 38));
    for (x in 0:WIDTH / 40) {
        draw.line(screen, rgba(255, 255, 255, 14), x * 40, 0, x * 40, HEIGHT, 1);
    }
    for (y in 0:HEIGHT / 40) {
        draw.line(screen, rgba(255, 255, 255, 14), 0, y * 40, WIDTH, y * 40, 1);
    }
    draw.line(screen, rgba(255, 255, 255, 35), 0, cvtInt(OFFSET_Y), WIDTH, cvtInt(OFFSET_Y), 1);
    debug.draw_world(screen, world, camera);
    if (show_aabbs) {
        debug.draw_aabbs(screen, world, camera);
    }
    if (show_contacts) {
        debug.draw_contacts(screen, world, camera);
    }

    font.draw(screen, title, "physics2d", WHITE, 22, 16);
    font.draw(screen, face, "drag a body  |  click empty space or space: spawn  |  r reset  |  p pause", rgba(255, 255, 255, 180), 22, 52);
    font.draw(screen, face, "c contacts  |  a aabb  |  esc quit", rgba(255, 255, 255, 150), 22, 76);
    font.draw(screen, face, "bodies " + show_int(physics.active_body_count(world)) + "   contacts " + show_int(physics.contact_count(world)), rgba(255, 255, 255, 180), 22, 100);
    if (paused) {
        font.draw_centered(screen, title, "paused", YELLOW, WIDTH / 2, HEIGHT / 2);
    }
    display.flip();

    if (record_dir != "" and frames % record_every == 0) {
        screen.save(record_dir + "/frame_" + pad5(frames) + ".png");
    }

    frames = frames + 1;
    if (0 < frame_limit and frame_limit <= frames) {
        running = false;
    }
}

if (screenshot != "") {
    screen.save(screenshot);
}
font.destroy(title);
font.destroy(face);
display.quit();
