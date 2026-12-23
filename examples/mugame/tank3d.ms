# tank3d: 3D tank battles rendered with ray marching and SDFs, no models.
#
# The whole world - ground, arena wall, cover blocks, tanks, shells, blasts -
# is one signed distance field evaluated per pixel in a GLSL fragment shader
# compiled and run through the mugl offscreen EGL renderer (the Moore Threads
# GPU when available, llvmpipe software otherwise). Game logic lives entirely
# in this Mulang program: each frame it uploads tank/shell/blast state as one
# uniform array (packed with explicit cvtFloat conversions), renders a single
# fullscreen ray-march pass, and presents the pixels through a mugame
# streaming texture.
#
# Run:      examples/mugame/run.sh tank3d
# Controls: W/S drive, Left/Right turn the hull, Z/X turn the turret,
#           click or Space fires,
#           P pause, R restart, Esc quit.
# Headless: SDL_VIDEODRIVER=dummy GAME_FRAMES=200 GAME_AUTOPLAY=1 \
#           GAME_SCREENSHOT=/tmp/tank3d.png examples/mugame/run.sh tank3d

import mugl;
import std.math as math;
import std.process as process;
import std.string as str;
import std.tensor as tensor;
from std.tensor import F32;
import mugame.display as display;
import mugame.draw as draw;
import mugame.event as event;
import mugame.font as font;
import mugame.gl as gl;
import mugame.key as key;
import mugame.mouse as mouse;
import mugame.time as time;
from mugame.color import rgb, rgba, WHITE, YELLOW;
from mugame.surface import Surface;

val PI : Double = 3.141592653589793;

val VIEW_W : Int = 800;
val VIEW_H : Int = 450;
val PIXELS : Int = VIEW_W * VIEW_H * 4;
val ARENA : Double = 21.0;
val TANK_RADIUS : Double = 1.55;
val MAX_TANKS : Int = 6;
val MAX_BULLETS : Int = 12;
val MAX_BOOMS : Int = 6;
val UNIFORMS : Int = 48;
val STEP : Double = 0.0166667;
val PLAYER_MAX_HP : Double = 180.0;

# Cover blocks: x, z, half-extent-x, half-extent-z, height. Mirrored verbatim
# by sObs() in the shader below; edit both or neither.
val OBS : Array[Double] = [
    0.0, 0.0, 3.2, 3.2, 2.2,
    8.5, 8.5, 2.8, 0.5, 2.6,
    8.5, -8.5, 0.5, 2.8, 2.6,
    -8.5, 8.5, 0.5, 2.8, 2.6,
    -8.5, -8.5, 2.8, 0.5, 2.6,
    0.0, 13.0, 3.0, 0.5, 1.7,
    0.0, -13.0, 3.0, 0.5, 1.7
];
val OBS_COUNT : Int = 7;

record Tank {
    var x : Double,
    var z : Double,
    var yaw : Double,
    var turret : Double,
    var vx : Double,
    var vz : Double,
    var hp : Double,
    var team : Int,
    var alive : Bool,
    var cool : Double,
    var recoil : Double,
    var think : Double,
    var orbit : Double,
    var stuck : Double,
    var unstuck : Double,
    var unstuck_heading : Double
}

record Bullet {
    var x : Double,
    var y : Double,
    var z : Double,
    var vx : Double,
    var vy : Double,
    var vz : Double,
    var team : Int,
    var alive : Bool,
    var life : Double
}

record Boom {
    var x : Double,
    var z : Double,
    var age : Double,
    var radius : Double,
    var alive : Bool
}

def make_tank(x : Double, z : Double, yaw : Double, team : Int) : Tank {
    return Tank(
        x = x, z = z, yaw = yaw, turret = 0.0, vx = 0.0, vz = 0.0, hp = 100.0, team = team,
        alive = true, cool = 0.0, recoil = 0.0, think = 0.0, orbit = 0.0,
        stuck = 0.0, unstuck = 0.0, unstuck_heading = 0.0
    );
}

def make_bullet() : Bullet {
    return Bullet(x = 0.0, y = 0.0, z = 0.0, vx = 0.0, vy = 0.0, vz = 0.0,
                  team = 0, alive = false, life = 0.0);
}

def make_boom() : Boom {
    return Boom(x = 0.0, z = 0.0, age = 0.0, radius = 0.0, alive = false);
}

# ---------- game state ----------

var tanks : Array[Tank] = new Array[Tank](MAX_TANKS, make_tank(0.0, 0.0, 0.0, 0));
var bullets : Array[Bullet] = new Array[Bullet](MAX_BULLETS, make_bullet());
var booms : Array[Boom] = new Array[Boom](MAX_BOOMS, make_boom());
var wave : Int = 1;
var score : Int = 0;
var kills : Int = 0;
var game_time : Double = 0.0;
var game_over : Bool = false;
var paused : Bool = false;
var banner : String = "WAVE 1";
var banner_time : Double = 0.0;
var hit_flash : Double = 0.0;

# camera and aim (aim is the turret target point on the gun-height plane)
var cam_x : Double = 0.0;
var cam_y : Double = 6.0;
var cam_z : Double = 6.0;
var aim_x : Double = 0.0;
var aim_z : Double = 0.0;


def parse_int(name : String, fallback : Int) : Int {
    val text = process.environment(name);
    if (text == "") {
        return fallback;
    }
    var value = 0;
    var index = 0;
    while (index < str.length(text)) {
        val code = str.byte_at(text, index);
        if (code < 48 or 57 < code) {
            return fallback;
        }
        value = value * 10 + (code - 48);
        index = index + 1;
    }
    return value;
}

var rng_state : Int = 20261116;
def next_random() : Int {
    rng_state = (rng_state * 1103515245 + 12345) & 2147483647;
    return rng_state;
}

def clampd(value : Double, lo : Double, hi : Double) : Double {
    if (value < lo) { return lo; }
    if (value > hi) { return hi; }
    return value;
}

def ang_norm(a : Double) : Double {
    var r = a;
    while (r > PI) { r = r - 2.0 * PI; }
    while (r < 0.0 - PI) { r = r + 2.0 * PI; }
    return r;
}

def turn_toward(current : Double, target : Double, max_step : Double) : Double {
    val delta = ang_norm(target - current);
    if (delta > max_step) { return ang_norm(current + max_step); }
    if (delta < 0.0 - max_step) { return ang_norm(current - max_step); }
    return ang_norm(target);
}

def int_hp_bar(frac : Double) : Int {
    return cvtInt(frac * 246.0);
}

def int_mm(value : Double) : Int {
    return cvtInt(value * 62.0 / ARENA);
}

# ---------- world collision helpers (CPU mirror of the shader geometry) ----------

def collide_tank_world(self_index : Int) : Unit {
    val t = tanks[self_index];
    val limit = ARENA - TANK_RADIUS - 1.0;
    val dist = math.sqrt(t.x * t.x + t.z * t.z);
    if (dist > limit) {
        val s = limit / dist;
        t.x = t.x * s;
        t.z = t.z * s;
    }
    for (i in 0:OBS_COUNT) {
        val hx = OBS[i * 5 + 2] + TANK_RADIUS;
        val hz = OBS[i * 5 + 3] + TANK_RADIUS;
        val dx = t.x - OBS[i * 5];
        val dz = t.z - OBS[i * 5 + 1];
        if (dx > 0.0 - hx and dx < hx and dz > 0.0 - hz and dz < hz) {
            # Push out along the shallowest axis.
            val px = hx - math.fabs(dx);
            val pz = hz - math.fabs(dz);
            if (px < pz) {
                if (dx < 0.0) { t.x = t.x - px; } else { t.x = t.x + px; }
            } else {
                if (dz < 0.0) { t.z = t.z - pz; } else { t.z = t.z + pz; }
            }
        }
    }
    # Keep hulls from overlapping each other.
    for (i in 0:MAX_TANKS) {
        if (i != self_index and tanks[i].alive) {
            val dx = t.x - tanks[i].x;
            val dz = t.z - tanks[i].z;
            val dist2 = dx * dx + dz * dz;
            val min_dist = 2.7;
            if (dist2 < min_dist * min_dist and dist2 > 0.0001) {
                val dist = math.sqrt(dist2);
                val push = (min_dist - dist) * 0.5;
                t.x = t.x + dx / dist * push;
                t.z = t.z + dz / dist * push;
            }
        }
    }
}

def point_blocked(x : Double, z : Double, y : Double) : Bool {
    if (y < 0.1) { return false; }
    for (i in 0:OBS_COUNT) {
        if (y < OBS[i * 5 + 4]) {
            val dx = x - OBS[i * 5];
            val dz = z - OBS[i * 5 + 1];
            if (math.fabs(dx) < OBS[i * 5 + 2] and math.fabs(dz) < OBS[i * 5 + 3]) {
                return true;
            }
        }
    }
    return false;
}

def segment_blocked(x1 : Double, z1 : Double, x2 : Double, z2 : Double) : Bool {
    for (step in 1:6) {
        val t = cvtDouble(step) / 6.0;
        if (point_blocked(x1 + (x2 - x1) * t, z1 + (z2 - z1) * t, 1.1)) {
            return true;
        }
    }
    return false;
}

def alive_enemies() : Int {
    var count = 0;
    for (i in 1:MAX_TANKS) {
        if (tanks[i].alive) { count = count + 1; }
    }
    return count;
}

def nearest_enemy_index(x : Double, z : Double) : Int {
    var best = -1;
    var best_dist = 1000000000.0;
    for (i in 1:MAX_TANKS) {
        if (tanks[i].alive) {
            val dx = tanks[i].x - x;
            val dz = tanks[i].z - z;
            val dist = dx * dx + dz * dz;
            if (dist < best_dist) {
                best_dist = dist;
                best = i;
            }
        }
    }
    return best;
}

def spawn_wave() : Unit {
    var count = wave + 1;
    if (count > 5) { count = 5; }
    for (i in 1:MAX_TANKS) {
        tanks[i] = make_tank(0.0, 0.0, 0.0, 1);
        tanks[i].alive = false;
    }
    val last = count + 1;
    for (i in 1:last) {
        # Offset the ring so nobody spawns on top of the player's start.
        val angle = (2.0 * PI * cvtDouble(i - 1)) / cvtDouble(count) + PI / cvtDouble(count)
            + cvtDouble(next_random() % 100) / 400.0;
        tanks[i] = make_tank(math.sin(angle) * 14.5, math.cos(angle) * 14.5, angle + PI, 1);
        tanks[i].hp = 60.0 + cvtDouble(wave) * 8.0;
    }
    banner = "WAVE " + "%d" % (wave,);
    banner_time = 2.0;
}

def reset_all() : Unit {
    rng_state = 20261116;
    tanks[0] = make_tank(0.0, 14.0, PI, 0);
    tanks[0].hp = PLAYER_MAX_HP;
    for (i in 1:MAX_TANKS) {
        tanks[i] = make_tank(0.0, 0.0, 0.0, 1);
        tanks[i].alive = false;
    }
    for (i in 0:MAX_BULLETS) { bullets[i] = make_bullet(); }
    for (i in 0:MAX_BOOMS) { booms[i] = make_boom(); }
    wave = 1;
    score = 0;
    kills = 0;
    game_time = 0.0;
    game_over = false;
    paused = false;
    hit_flash = 0.0;
    aim_x = 0.0;
    aim_z = 0.0;
    cam_x = 0.0;
    cam_y = 6.0;
    cam_z = 6.0;
    spawn_wave();
}

# ---------- combat ----------

def spawn_boom(x : Double, z : Double, radius : Double) : Unit {
    var slot = 0;
    for (i in 0:MAX_BOOMS) {
        if (not booms[i].alive) { slot = i; break; }
    }
    booms[slot] = Boom(x = x, z = z, age = 0.0, radius = radius, alive = true);
    return unit;
}

def kill_check(i : Int) : Unit {
    if (tanks[i].alive and tanks[i].hp <= 0.0) {
        tanks[i].alive = false;
        spawn_boom(tanks[i].x, tanks[i].z, 3.4);
        if (tanks[i].team == 1) {
            kills = kills + 1;
            score = score + 100;
        } else {
            game_over = true;
            banner_time = 0.0 - 1.0;
        }
    }
}

# Fires along the current turret bearing with a ballistic arc that lands the
# shell at gun height on the given target point.
def fire(t : Tank, tx : Double, tz : Double) : Unit {
    if (t.cool > 0.0) { return unit; }
    val absolute = t.yaw + t.turret;
    val fx = math.sin(absolute);
    val fz = math.cos(absolute);
    val mx = t.x + fx * 1.95;
    val mz = t.z + fz * 1.95;
    val dx = tx - mx;
    val dz = tz - mz;
    val flight = clampd(math.sqrt(dx * dx + dz * dz) / 34.0, 0.05, 1.5);
    val vy = ((0.95 - 1.12) + 0.5 * 10.0 * flight * flight) / flight;
    for (i in 0:MAX_BULLETS) {
        if (not bullets[i].alive) {
            bullets[i] = Bullet(
                x = mx, y = 1.12, z = mz,
                vx = fx * 34.0, vy = vy, vz = fz * 34.0,
                team = t.team, alive = true, life = 0.0
            );
            t.cool = 0.55;
            t.recoil = 1.0;
            break;
        }
    }
    return unit;
}

def update_bullets(dt : Double) : Unit {
    for (i in 0:MAX_BULLETS) {
        if (not bullets[i].alive) { continue; }
        bullets[i].life = bullets[i].life + dt;
        bullets[i].x = bullets[i].x + bullets[i].vx * dt;
        bullets[i].y = bullets[i].y + bullets[i].vy * dt;
        bullets[i].z = bullets[i].z + bullets[i].vz * dt;
        bullets[i].vy = bullets[i].vy - 10.0 * dt;
        if (bullets[i].life > 5.0) {
            bullets[i].alive = false;
            continue;
        }
        val bx = bullets[i].x;
        val by = bullets[i].y;
        val bz = bullets[i].z;
        var boom = false;
        if (by < 0.08) { boom = true; }
        if (bx * bx + bz * bz > (ARENA - 0.9) * (ARENA - 0.9)) { boom = true; }
        if (not boom and point_blocked(bx, bz, by)) { boom = true; }
        if (not boom) {
            for (t in 0:MAX_TANKS) {
                if (tanks[t].alive and tanks[t].team != bullets[i].team) {
                    val dx = bx - tanks[t].x;
                    val dy = by - 0.75;
                    val dz = bz - tanks[t].z;
                    if (dx * dx + dy * dy * 0.6 + dz * dz < 1.45) {
                        if (tanks[t].team == 0) {
                            tanks[t].hp = tanks[t].hp - 20.0;
                            hit_flash = 0.5;
                        } else {
                            tanks[t].hp = tanks[t].hp - 34.0;
                        }
                        boom = true;
                        break;
                    }
                }
            }
        }
        if (boom) {
            bullets[i].alive = false;
            spawn_boom(bx, bz, 2.2);
            for (t in 1:MAX_TANKS) {
                if (tanks[t].alive and tanks[t].team != bullets[i].team) {
                    val dx = tanks[t].x - bx;
                    val dz = tanks[t].z - bz;
                    val dist = math.sqrt(dx * dx + dz * dz);
                    if (dist < 3.0) {
                        tanks[t].hp = tanks[t].hp - 14.0 * (1.0 - dist / 3.0);
                    }
                }
            }
            for (t in 0:MAX_TANKS) { kill_check(t); }
        }
    }
}

def update_booms(dt : Double) : Unit {
    for (i in 0:MAX_BOOMS) {
        if (booms[i].alive) {
            booms[i].age = booms[i].age + dt;
            if (booms[i].age > 0.7) { booms[i].alive = false; }
        }
    }
}

# ---------- input and AI ----------

def ground_aim() : Unit {
    # Ray from the camera through the mouse; intersect the gun-height plane.
    val aspect = cvtDouble(VIEW_W) / cvtDouble(VIEW_H);
    val uvx = (cvtDouble(mouse.get_x()) * 2.0 / cvtDouble(VIEW_W) - 1.0) * aspect;
    val uvy = 1.0 - cvtDouble(mouse.get_y()) * 2.0 / cvtDouble(VIEW_H);
    val tfx = aim_x - cam_x;
    val tfz = aim_z - cam_z;
    val tfl = math.sqrt(tfx * tfx + tfz * tfz);
    var fwx = 0.0;
    var fwz = 1.0;
    if (tfl > 0.001) { fwx = tfx / tfl; fwz = tfz / tfl; }
    val rl = math.sqrt(fwz * fwz + fwx * fwx);
    val rix = fwz / rl;
    val riz = (0.0 - fwx) / rl;
    var dir_x = fwx * 1.9 + uvx * rix;
    var dir_y = uvy;
    var dir_z = fwz * 1.9 + uvx * riz;
    if (dir_y > -0.05) { dir_y = -0.05; }
    val t = (1.12 - cam_y) / dir_y;
    var px = cam_x + dir_x * t;
    var pz = cam_z + dir_z * t;
    val pl = math.sqrt(px * px + pz * pz);
    if (pl > ARENA) {
        px = px * ARENA / pl;
        pz = pz * ARENA / pl;
    }
    aim_x = px;
    aim_z = pz;
}

def decay_cooldowns(t : Tank, dt : Double) : Unit {
    t.cool = clampd(t.cool - dt, 0.0, 10.0);
    t.recoil = clampd(t.recoil - 3.5 * dt, 0.0, 1.0);
    return unit;
}

def clear_path(x : Double, z : Double, heading : Double) : Bool {
    return not segment_blocked(x, z, x + math.sin(heading) * 4.5, z + math.cos(heading) * 4.5);
}

def ai_drive(i : Int, dt : Double) : Unit {
    val self = tanks[i];
    if (not self.alive) { return unit; }
    val old_x = self.x;
    val old_z = self.z;
    var tx = 0.0;
    var tz = 0.0;
    if (self.team == 0) {
        val target = nearest_enemy_index(self.x, self.z);
        if (target < 0) { return unit; }
        tx = tanks[target].x;
        tz = tanks[target].z;
    } else {
        if (not tanks[0].alive) { return unit; }
        tx = tanks[0].x;
        tz = tanks[0].z;
    }
    val dx = tx - self.x;
    val dz = tz - self.z;
    val dist = math.sqrt(dx * dx + dz * dz);
    self.think = self.think - dt;
    if (self.think <= 0.0) {
        self.think = 0.9 + cvtDouble(next_random() % 100) / 100.0;
        val pick = next_random() % 3;
        if (pick == 0) { self.orbit = 1.0; }
        if (pick == 1) { self.orbit = -1.0; }
        if (pick == 2) { self.orbit = 0.0; }
    }
    # Hold a firing band, orbit at mid range, back off when too close.
    var throttle = 0.0;
    var heading = 0.0;
    if (self.unstuck > 0.0) {
        # Escape maneuver overrides normal steering for a moment.
        self.unstuck = self.unstuck - dt;
        heading = self.unstuck_heading;
        throttle = 1.0;
    } else {
        if (dist > 10.0) { throttle = 1.0; }
        if (dist < 7.0) { throttle = -1.0; }
        val bearing = math.atan2(dx, dz);
        heading = bearing;
        if (dist > 8.0 and dist < 14.0 and math.fabs(self.orbit) > 0.1) {
            heading = bearing + self.orbit * 1.2;
        }
        # Probe sideways until an unblocked heading is found.
        var probe = 0;
        while (probe < 4 and not clear_path(self.x, self.z, heading)) {
            probe = probe + 1;
            var delta = 0.9;
            if (probe % 2 == 0) { delta = 0.0 - 0.9; }
            heading = bearing + delta * cvtDouble(probe);
        }
    }
    self.yaw = turn_toward(self.yaw, heading, 1.9 * dt);
    if (math.cos(self.yaw - heading) > 0.25) {
        var speed = 5.5;
        if (throttle < 0.0 and self.unstuck <= 0.0) { speed = 3.5; }
        self.x = self.x + math.sin(self.yaw) * throttle * speed * dt;
        self.z = self.z + math.cos(self.yaw) * throttle * speed * dt;
    }
    collide_tank_world(i);
    self.vx = (self.x - old_x) / dt;
    self.vz = (self.z - old_z) / dt;
    # Detect deadlocks behind cover and queue an escape maneuver.
    val moved = math.sqrt((self.x - old_x) * (self.x - old_x) + (self.z - old_z) * (self.z - old_z));
    if (moved < dt * 1.0) {
        self.stuck = self.stuck + dt;
    } else {
        self.stuck = 0.0;
    }
    if (self.stuck > 0.7) {
        self.stuck = 0.0;
        self.unstuck = 0.9;
        var side = 1.7;
        if (next_random() % 2 == 0) { side = 0.0 - 1.7; }
        self.unstuck_heading = self.yaw + side;
    }
    # Aim where the target will be when the shell arrives.
    val flight = clampd(dist / 34.0, 0.0, 1.2);
    var px = tx;
    var pz = tz;
    if (self.team == 0) {
        val target = nearest_enemy_index(self.x, self.z);
        if (target >= 0) {
            px = tanks[target].x + tanks[target].vx * flight;
            pz = tanks[target].z + tanks[target].vz * flight;
        }
    } else {
        px = tanks[0].x + tanks[0].vx * flight;
        pz = tanks[0].z + tanks[0].vz * flight;
    }
    val desired = ang_norm(math.atan2(px - self.x, pz - self.z) - self.yaw);
    var turret_rate = 3.5;
    if (self.team == 1) { turret_rate = 2.9; }
    self.turret = turn_toward(self.turret, desired, turret_rate * dt);
    val on_target = math.fabs(ang_norm(self.yaw + self.turret - math.atan2(px - self.x, pz - self.z)));
    decay_cooldowns(self, dt);
    if (on_target < 0.15 and self.cool <= 0.0 and dist < 24.0) {
        if (not segment_blocked(self.x, self.z, px, pz)) {
            fire(self, px, pz);
        }
    }
    return unit;
}

def update_player(dt : Double, autoplay : Bool) : Unit {
    val player = tanks[0];
    if (not player.alive) { return unit; }
    if (autoplay) {
        ai_drive(0, dt);
        return unit;
    }
    var throttle = 0.0;
    var steering = 0.0;
    var turret_steering = 0.0;
    if (key.is_pressed(key.K_W) or key.is_pressed(key.K_UP)) { throttle = throttle + 1.0; }
    if (key.is_pressed(key.K_S) or key.is_pressed(key.K_DOWN)) { throttle = throttle - 1.0; }
    if (key.is_pressed(key.K_LEFT)) { steering = steering + 1.0; }
    if (key.is_pressed(key.K_RIGHT)) { steering = steering - 1.0; }
    if (key.is_pressed(key.K_Z)) { turret_steering = turret_steering - 1.0; }
    if (key.is_pressed(key.K_X)) { turret_steering = turret_steering + 1.0; }
    player.yaw = ang_norm(player.yaw + steering * 1.9 * dt);
    var speed = 7.0;
    if (throttle < 0.0) { speed = 4.0; }
    player.x = player.x + math.sin(player.yaw) * throttle * speed * dt;
    player.z = player.z + math.cos(player.yaw) * throttle * speed * dt;
    player.vx = math.sin(player.yaw) * throttle * speed;
    player.vz = math.cos(player.yaw) * throttle * speed;
    player.turret = ang_norm(player.turret + turret_steering * 3.5 * dt);
    # Keep the firing target in front of the barrel so keyboard aiming uses
    # the same ballistic path as the AI and the mouse controls used before.
    val absolute = player.yaw + player.turret;
    aim_x = player.x + math.sin(absolute) * 24.0;
    aim_z = player.z + math.cos(absolute) * 24.0;
    if (key.is_pressed(key.K_SPACE)) { fire(player, aim_x, aim_z); }
    decay_cooldowns(player, dt);
    collide_tank_world(0);
    return unit;
}

def update_camera(dt : Double) : Unit {
    val player = tanks[0];
    # The chase camera follows the hull.  Keeping it independent from the
    # turret makes Z/X aiming readable while the driving direction stays fixed.
    var anchor_yaw = player.yaw;
    val want_x = player.x - math.sin(anchor_yaw) * 8.2;
    val want_z = player.z - math.cos(anchor_yaw) * 8.2;
    var want_y = 4.4;
    if (point_blocked(want_x, want_z, want_y)) { want_y = 7.2; }
    if (math.sqrt(want_x * want_x + want_z * want_z) > ARENA - 1.2) { want_y = 6.4; }
    var k = clampd(6.0 * dt, 0.0, 1.0);
    if (game_time < 0.1) { k = 1.0; }
    cam_x = cam_x + (want_x - cam_x) * k;
    cam_y = cam_y + (want_y - cam_y) * k;
    cam_z = cam_z + (want_z - cam_z) * k;
    return unit;
}

# ---------- GLSL ----------

def vs_src() : String {
    return "#version 300 es\n"
        + "void main() {\n"
        + "  vec2 p = vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2));\n"
        + "  gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);\n"
        + "}\n";
}

def fs_src() : String {
    return "#version 300 es\n"
        + "precision highp float;\n"
        + "uniform vec4 uScene[48];\n"
        + "out vec4 outColor;\n"
        + "const float ARENA = 21.0;\n"
        + "float sSphere(vec3 p, float r) { return length(p) - r; }\n"
        + "float sBox(vec3 p, vec3 b) { vec3 q = abs(p) - b; return length(max(q, 0.0)) + min(max(q.x, max(q.y, q.z)), 0.0); }\n"
        + "float sRBox(vec3 p, vec3 b, float r) { return sBox(p, b) - r; }\n"
        + "float hash31(vec3 p) { p = fract(p * 0.1031); p += dot(p, p.yzx + 33.33); return fract((p.x + p.y) * p.z); }\n"
        + "float noise3(vec3 p) {\n"
        + "  vec3 i = floor(p), f = fract(p); f = f * f * (3.0 - 2.0 * f);\n"
        + "  return mix(mix(mix(hash31(i), hash31(i + vec3(1,0,0)), f.x),\n"
        + "                 mix(hash31(i + vec3(0,1,0)), hash31(i + vec3(1,1,0)), f.x), f.y),\n"
        + "             mix(mix(hash31(i + vec3(0,0,1)), hash31(i + vec3(1,0,1)), f.x),\n"
        + "                 mix(hash31(i + vec3(0,1,1)), hash31(i + vec3(1,1,1)), f.x), f.y), f.z);\n"
        + "}\n"
        + "float fbm3(vec3 p) {\n"
        + "  float v = 0.0; float a = 0.5;\n"
        + "  for (int k = 0; k < 4; k++) { v += a * noise3(p); p = p * 2.03 + vec3(0.0, 0.37, 0.0); a *= 0.5; }\n"
        + "  return v;\n"
        + "}\n"
        + "float sCylY(vec3 p, float r, float h) { return max(length(p.xz) - r, abs(p.y) - h); }\n"
        + "float sCapsuleX(vec3 p, float x0, float x1, float r) {\n"
        + "  float t = clamp((p.x - x0) / (x1 - x0), 0.0, 1.0);\n"
        + "  return length(p - vec3(x0 + (x1 - x0) * t, 0.0, 0.0)) - r;\n"
        + "}\n"
        + "float sTank(vec3 wp, int i) {\n"
        + "  vec4 a = uScene[4 + 2 * i]; vec4 b = uScene[5 + 2 * i];\n"
        + "  vec3 q = wp - vec3(a.x, 0.0, a.y);\n"
        + "  float c = cos(a.z), s = sin(a.z);\n"
        + "  q.xz = mat2(c, s, -s, c) * q.xz;\n"
        + "  vec3 t = q;\n"
        + "  // The game angle uses +Z as forward; the barrel SDF is authored along +X.\n"
        + "  float ct = cos(a.w - 1.5707963), st = sin(a.w - 1.5707963);\n"
        + "  t.xz = mat2(ct, st, -st, ct) * t.xz;\n"
        + "  float d = sRBox(q - vec3(0.0, 0.62, 0.0), vec3(1.02, 0.26, 0.70), 0.10);\n"
        + "  d = min(d, sRBox(q - vec3(1.03, 0.38, 0.0), vec3(0.18, 0.34, 0.83), 0.12));\n"
        + "  d = min(d, sRBox(q - vec3(-1.03, 0.38, 0.0), vec3(0.18, 0.34, 0.83), 0.12));\n"
        + "  d = min(d, sRBox(q - vec3(0.0, 0.30, 0.70), vec3(1.12, 0.25, 0.24), 0.08));\n"
        + "  d = min(d, sRBox(q - vec3(0.0, 0.30, -0.70), vec3(1.12, 0.25, 0.24), 0.08));\n"
        + "  d = min(d, sRBox(t - vec3(0.0, 1.06, 0.0), vec3(0.48, 0.17, 0.48), 0.12));\n"
        + "  d = min(d, sCylY(t - vec3(0.0, 1.22, 0.0), 0.27, 0.12));\n"
        + "  d = min(d, sCapsuleX(t - vec3(0.0, 1.08, 0.0), 0.30, 1.95 - b.w * 0.35, 0.085));\n"
        + "  d = min(d, sSphere(t - vec3(1.92 - b.w * 0.35, 1.08, 0.0), 0.13));\n"
        + "  return d;\n"
        + "}\n"
        + "float sObs(vec3 p) {\n"
        + "  float d = 1e9;\n"
        + "  d = min(d, sRBox(p - vec3(0.0, 1.10, 0.0), vec3(3.2, 1.10, 3.2), 0.18));\n"
        + "  d = min(d, sRBox(p - vec3(8.5, 1.30, 8.5), vec3(2.8, 1.30, 0.5), 0.12));\n"
        + "  d = min(d, sRBox(p - vec3(8.5, 1.30, -8.5), vec3(0.5, 1.30, 2.8), 0.12));\n"
        + "  d = min(d, sRBox(p - vec3(-8.5, 1.30, 8.5), vec3(0.5, 1.30, 2.8), 0.12));\n"
        + "  d = min(d, sRBox(p - vec3(-8.5, 1.30, -8.5), vec3(2.8, 1.30, 0.5), 0.12));\n"
        + "  d = min(d, sRBox(p - vec3(0.0, 0.85, 13.0), vec3(3.0, 0.85, 0.5), 0.10));\n"
        + "  d = min(d, sRBox(p - vec3(0.0, 0.85, -13.0), vec3(3.0, 0.85, 0.5), 0.10));\n"
        + "  return d;\n"
        + "}\n"
        + "vec2 map(vec3 p) {\n"
        + "  float d = p.y; float m = 0.0;\n"
        + "  float wall = max(abs(length(p.xz) - ARENA) - 0.8, p.y - 1.5);\n"
        + "  if (wall < d) { d = wall; m = 1.0; }\n"
        + "  float o = sObs(p);\n"
        + "  if (o < d) { d = o; m = 2.0; }\n"
        + "  for (int i = 0; i < 6; i++) {\n"
        + "    if (uScene[5 + 2 * i].z > 0.5) {\n"
        + "      vec4 a = uScene[4 + 2 * i];\n"
        + "      float bound = length(p - vec3(a.x, 0.9, a.y)) - 2.3;\n"
        + "      if (bound < d) {\n"
        + "        float td = sTank(p, i);\n"
        + "        if (td < d) { d = td; m = 10.0 + float(i); }\n"
        + "      }\n"
        + "    }\n"
        + "  }\n"
        + "  for (int i = 0; i < 12; i++) {\n"
        + "    vec4 b = uScene[16 + i];\n"
        + "    if (b.w > 0.5) {\n"
        + "      float bd = sSphere(p - b.xyz, 0.13);\n"
        + "      if (bd < d) { d = bd; m = 5.0; }\n"
        + "    }\n"
        + "  }\n"
        + "  for (int i = 0; i < 6; i++) {\n"
        + "    vec4 e = uScene[28 + i];\n"
        + "    if (e.z >= 0.0) {\n"
        + "      float age = clamp(e.z / 0.7, 0.0, 1.0);\n"
        + "      float pulse = 1.0 + 0.10 * sin(uScene[0].w * 34.0 + float(i) * 2.7);\n"
        + "      float flame_r = e.w * (0.72 - age * 0.34) * pulse;\n"
        + "      vec3 flame_p = vec3(e.x, 0.48 + e.z * 1.15, e.y);\n"
        + "      float flame = sSphere(p - flame_p, flame_r);\n"
        + "      float lobe = sSphere(p - (flame_p + vec3(0.0, flame_r * 0.48, 0.0)), flame_r * 0.62);\n"
        + "      float fire_noise = fbm3((p - flame_p) * 2.8 + vec3(0.0, -e.z * 3.2, 0.0));\n"
        + "      float fire_d = min(flame, lobe) + (fire_noise - 0.48) * e.w * 0.18;\n"
        + "      if (fire_d < d) { d = fire_d; m = 6.0; }\n"
        + "      float smoke_r = e.w * (0.12 + age * 0.30);\n"
        + "      vec3 smoke_p = vec3(e.x + sin(float(i) * 4.1 + e.z * 7.0) * e.w * 0.20,\n"
        + "                          0.95 + e.z * 2.6, e.y + cos(float(i) * 3.3 + e.z * 6.0) * e.w * 0.16);\n"
        + "      float smoke = sSphere(p - smoke_p, smoke_r);\n"
        + "      float smoke2 = sSphere(p - (smoke_p + vec3(e.w * 0.18, smoke_r * 0.55, -e.w * 0.12)), smoke_r * 0.72);\n"
        + "      float smoke_noise = fbm3((p - smoke_p) * 1.7 + vec3(0.0, -e.z * 1.6, 0.0));\n"
        + "      float smoke_d = min(smoke, smoke2) + (smoke_noise - 0.50) * e.w * 0.24;\n"
        + "      if (smoke_d < d) { d = smoke_d; m = 7.0; }\n"
        + "    }\n"
        + "  }\n"
        + "  return vec2(d, m);\n"
        + "}\n"
        + "vec3 normalAt(vec3 p) {\n"
        + "  vec2 e = vec2(0.0015, 0.0);\n"
        + "  return normalize(vec3(map(p + e.xyy).x - map(p - e.xyy).x,\n"
        + "                        map(p + e.yxy).x - map(p - e.yxy).x,\n"
        + "                        map(p + e.yyx).x - map(p - e.yyx).x));\n"
        + "}\n"
        + "float shadow(vec3 p, vec3 l) {\n"
        + "  float res = 1.0; float t = 0.15;\n"
        + "  for (int i = 0; i < 16; i++) {\n"
        + "    float h = map(p + l * t).x;\n"
        + "    res = min(res, 9.0 * h / t);\n"
        + "    t += clamp(h, 0.12, 0.6);\n"
        + "    if (res < 0.02 || t > 7.0) { break; }\n"
        + "  }\n"
        + "  return clamp(res, 0.0, 1.0);\n"
        + "}\n"
        + "float ao(vec3 p, vec3 n) {\n"
        + "  float occ = 0.0; float sca = 1.0;\n"
        + "  for (int i = 1; i < 5; i++) {\n"
        + "    float h = 0.12 * float(i);\n"
        + "    occ += (h - map(p + n * h).x) * sca;\n"
        + "    sca *= 0.72;\n"
        + "  }\n"
        + "  return clamp(1.0 - 2.2 * occ, 0.0, 1.0);\n"
        + "}\n"
        + "float hash21(vec2 p) { p = fract(p * vec2(123.34, 456.21)); p += dot(p, p + 45.32); return fract(p.x * p.y); }\n"
        + "vec3 sky(vec3 rd) {\n"
        + "  float h = clamp(rd.y, 0.0, 1.0);\n"
        + "  vec3 col = mix(vec3(0.035, 0.065, 0.12), vec3(0.18, 0.40, 0.70), pow(h, 0.48));\n"
        + "  vec3 sun = normalize(vec3(-0.45, 0.78, 0.30));\n"
        + "  float sunDot = max(dot(rd, sun), 0.0);\n"
        + "  col += vec3(1.0, 0.72, 0.38) * pow(sunDot, 260.0) * 3.0;\n"
        + "  col += vec3(0.95, 0.46, 0.18) * pow(sunDot, 8.0) * 0.16;\n"
        + "  return col;\n"
        + "}\n"
        + "vec3 shade(vec3 p, vec3 n, vec3 ro, float m) {\n"
        + "  vec3 sun = normalize(vec3(-0.45, 0.78, 0.30));\n"
        + "  vec3 base = vec3(0.5);\n"
        + "  float shininess = 8.0;\n"
        + "  if (m < 0.5) {\n"
        + "    float plate = mod(floor(p.x / 3.0) + floor(p.z / 3.0), 2.0);\n"
        + "    float grit = hash21(floor(p.xz * 1.8));\n"
        + "    base = mix(vec3(0.07, 0.14, 0.15), vec3(0.12, 0.22, 0.20), plate);\n"
        + "    base *= 0.86 + 0.20 * grit;\n"
        + "    float grid = min(abs(fract(p.x / 3.0) - 0.5), abs(fract(p.z / 3.0) - 0.5));\n"
        + "    if (grid > 0.47) { base *= 0.48; }\n"
        + "  } else if (m < 1.5) {\n"
        + "    base = vec3(0.16, 0.19, 0.24);\n"
        + "    if (p.y > 1.35) { base = vec3(0.48, 0.12, 0.08); }\n"
        + "  } else if (m < 2.5) {\n"
        + "    float grit = hash21(floor(p.xz * 2.0));\n"
        + "    base = mix(vec3(0.22, 0.25, 0.28), vec3(0.34, 0.35, 0.34), grit);\n"
        + "    if (p.y > 1.42) { base *= 0.72; }\n"
        + "  } else if (m < 5.5) {\n"
        + "    return vec3(1.8, 0.72, 0.12);\n"
        + "  } else if (m < 6.5) {\n"
        + "    float fire = clamp(p.y * 0.55, 0.0, 1.0);\n"
        + "    float turbulence = fbm3(p * 3.0 + vec3(0.0, -uScene[0].w * 2.4, 0.0));\n"
        + "    vec3 outer = mix(vec3(0.75, 0.025, 0.002), vec3(2.8, 0.80, 0.04), fire);\n"
        + "    return outer + vec3(2.0, 1.15, 0.32) * (1.0 - fire * 0.55) * (0.72 + turbulence * 0.50);\n"
        + "  } else if (m < 7.5) {\n"
        + "    float smoke_height = clamp((p.y - 0.45) * 0.28, 0.0, 1.0);\n"
        + "    float smoke_noise = fbm3(p * 1.6 + vec3(0.0, -uScene[0].w * 0.45, 0.0));\n"
        + "    return mix(vec3(0.19, 0.16, 0.14), vec3(0.025, 0.032, 0.042), smoke_height) * (0.72 + smoke_noise * 0.42);\n"
        + "  } else {\n"
        + "    int ti = int(m - 10.0 + 0.5);\n"
        + "    vec4 info = uScene[5 + 2 * ti];\n"
        + "    float hp = clamp(info.y, 0.0, 1.0);\n"
        + "    if (info.x < 0.5) {\n"
        + "      base = mix(vec3(0.035, 0.07, 0.055), vec3(0.16, 0.43, 0.20), hp);\n"
        + "    } else {\n"
        + "      base = mix(vec3(0.09, 0.025, 0.02), vec3(0.62, 0.08, 0.035), hp);\n"
        + "    }\n"
        + "    vec4 ta = uScene[4 + 2 * ti];\n"
        + "    vec3 lp = p - vec3(ta.x, 0.0, ta.y);\n"
        + "    float cy = cos(ta.z), sy = sin(ta.z);\n"
        + "    lp.xz = mat2(cy, sy, -sy, cy) * lp.xz;\n"
        + "    float stripe = 1.0 - smoothstep(0.01, 0.06, abs(abs(lp.x) - 0.84));\n"
        + "    float panel = 1.0 - smoothstep(0.0, 0.03, abs(lp.y - 0.77));\n"
        + "    base += (info.x < 0.5 ? vec3(0.18, 0.75, 0.28) : vec3(0.95, 0.16, 0.04)) * stripe * panel;\n"
        + "    if (abs(lp.x) > 0.90 && lp.y < 0.75) { base *= 0.34; }\n"
        + "    shininess = 64.0;\n"
        + "  }\n"
        + "  float dif = max(dot(n, sun), 0.0);\n"
        + "  float sh = shadow(p + n * 0.03, sun);\n"
        + "  float amb = 0.5 + 0.5 * n.y;\n"
        + "  float occ = ao(p, n);\n"
        + "  vec3 col = base * (0.30 * amb * occ + 1.30 * dif * sh);\n"
        + "  vec3 refl = reflect(-sun, n);\n"
        + "  col += vec3(1.0, 0.88, 0.68) * pow(max(dot(refl, sun), 0.0), shininess) * 0.55 * sh;\n"
        + "  vec3 to_eye = normalize(p - ro);\n"
        + "  col += base * 0.26 * pow(1.0 - max(dot(n, -to_eye), 0.0), 3.0);\n"
        + "  return col;\n"
        + "}\n"
        + "void main() {\n"
        + "  vec2 res = uScene[2].xy;\n"
        + "  vec2 uv = (gl_FragCoord.xy * 2.0 - res) / res.y;\n"
        + "  vec3 ro = uScene[0].xyz;\n"
        + "  vec3 ta = uScene[1].xyz;\n"
        + "  vec3 fw = normalize(ta - ro);\n"
        + "  vec3 ri = normalize(cross(fw, vec3(0.0, 1.0, 0.0)));\n"
        + "  vec3 up = cross(ri, fw);\n"
        + "  vec3 rd = normalize(fw * 1.9 + uv.x * ri + uv.y * up);\n"
        + "  float t = 0.0;\n"
        + "  float m = -1.0;\n"
        + "  for (int i = 0; i < 128; i++) {\n"
        + "    vec2 hit = map(ro + rd * t);\n"
        + "    if (hit.x < 0.001 * t) { m = hit.y; break; }\n"
        + "    t += hit.x;\n"
        + "    if (t > 70.0) { break; }\n"
        + "  }\n"
        + "  vec3 col = sky(rd);\n"
        + "  if (m > -0.5) {\n"
        + "    vec3 p = ro + rd * t;\n"
        + "    col = shade(p, normalAt(p), ro, m);\n"
        + "  }\n"
        + "  col += vec3(0.24, 0.018, 0.008) * uScene[1].w;\n"
        + "  col = vec3(1.0) - exp(-col * 1.15);\n"
        + "  col = pow(clamp(col, 0.0, 1.0), vec3(0.4545));\n"
        + "  float vig = 1.0 - 0.22 * dot(uv * 0.55, uv * 0.55);\n"
        + "  outColor = vec4(col * vig, 1.0);\n"
        + "}\n";
}

# ---------- frame packing ----------

def pack_scene() : Array[Float] {
    var scene = new Array[Float](UNIFORMS * 4, 0.0f);
    scene[0] = cvtFloat(cam_x);
    scene[1] = cvtFloat(cam_y);
    scene[2] = cvtFloat(cam_z);
    scene[3] = cvtFloat(game_time);
    # Keep the camera target close to the vehicle.  A strong aim blend made
    # the horizon swing when the mouse moved to the screen edge.
    scene[4] = cvtFloat(tanks[0].x + math.sin(tanks[0].yaw) * 1.5);
    scene[5] = cvtFloat(1.0);
    scene[6] = cvtFloat(tanks[0].z + math.cos(tanks[0].yaw) * 1.5);
    scene[7] = cvtFloat(clampd(hit_flash, 0.0, 1.0));
    scene[8] = cvtFloat(cvtDouble(VIEW_W));
    scene[9] = cvtFloat(cvtDouble(VIEW_H));
    scene[12] = cvtFloat(aim_x);
    scene[13] = cvtFloat(aim_z);
    for (i in 0:MAX_TANKS) {
        val base = 16 + i * 8;
        scene[base] = cvtFloat(tanks[i].x);
        scene[base + 1] = cvtFloat(tanks[i].z);
        scene[base + 2] = cvtFloat(tanks[i].yaw);
        scene[base + 3] = cvtFloat(tanks[i].turret);
        scene[base + 4] = cvtFloat(cvtDouble(tanks[i].team));
        var max_hp = 100.0;
        if (tanks[i].team == 0) { max_hp = PLAYER_MAX_HP; }
        scene[base + 5] = cvtFloat(clampd(tanks[i].hp / max_hp, 0.0, 1.0));
        if (tanks[i].alive) { scene[base + 6] = 1.0f; } else { scene[base + 6] = 0.0f; }
        scene[base + 7] = cvtFloat(tanks[i].recoil);
    }
    for (i in 0:MAX_BULLETS) {
        val base = 64 + i * 4;
        scene[base] = cvtFloat(bullets[i].x);
        scene[base + 1] = cvtFloat(bullets[i].y);
        scene[base + 2] = cvtFloat(bullets[i].z);
        if (bullets[i].alive) { scene[base + 3] = 1.0f; } else { scene[base + 3] = 0.0f; }
    }
    for (i in 0:MAX_BOOMS) {
        val base = 112 + i * 4;
        scene[base] = cvtFloat(booms[i].x);
        scene[base + 1] = cvtFloat(booms[i].z);
        if (booms[i].alive) { scene[base + 2] = cvtFloat(booms[i].age); } else { scene[base + 2] = -1.0f; }
        scene[base + 3] = cvtFloat(booms[i].radius);
    }
    return scene;
}

# ---------- startup and main loop ----------

val frame_limit = parse_int("GAME_FRAMES", 0);
val autoplay = process.environment("GAME_AUTOPLAY") != "";
val screenshot = process.environment("GAME_SCREENSHOT");

mugl.init(VIEW_W, VIEW_H);
val program = mugl.build_program(vs_src(), fs_src());
mugl.use_program(program);

display.init();
val screen = display.set_mode(VIEW_W, VIEW_H);
display.set_caption("mulang tank3d - SDF ray marching");
val frame = gl.frame_surface(screen.renderer, VIEW_W, VIEW_H);
var pixels = tensor.empty[F32, 1440000]([1440000]);

val hud_face = font.default_font(17);
val big_face = font.default_font(34);
val hint = font.render(hud_face, "W/S move | Left/Right hull | Z/X turret | Space fire | P pause | R restart", rgba(255, 255, 255, 150));
var banner_text : Surface = font.render(big_face, "WAVE 1", WHITE);
var banner_last : String = "WAVE 1";
var score_text : Surface = font.render(hud_face, "", WHITE);
var score_last : String = "";

reset_all();
val clock = time.clock(60);
var running : Bool = true;
var frames : Int = 0;
var accumulator : Double = 0.0;

while (running) {
    val events = event.get();
    for (i in 0:events.length()) {
        val value = events[i];
        if (event.is_quit(value) or event.is_key(value, key.K_ESCAPE)) {
            running = false;
        }
        if (event.is_key(value, key.K_R) and not value.repeat) {
            reset_all();
        }
        if (event.is_key(value, key.K_P) and not value.repeat) {
            paused = not paused;
        }
        if (event.is_mouse_down(value)) {
            if (tanks[0].alive and not paused and not autoplay) { fire(tanks[0], aim_x, aim_z); }
        }
    }

    var elapsed = clock.tick();
    if (elapsed > 250) { elapsed = 250; }
    if (not paused and not game_over) {
        accumulator = accumulator + cvtDouble(elapsed) / 1000.0;
        var steps = 0;
        var stepping = true;
        while (stepping) {
            steps = steps + 1;
            if (accumulator >= STEP and steps < 6) {
                accumulator = accumulator - STEP;
                game_time = game_time + STEP;
                update_player(STEP, autoplay);
                for (e in 1:MAX_TANKS) {
                    if (tanks[e].alive) { ai_drive(e, STEP); }
                }
                update_bullets(STEP);
                update_booms(STEP);
                hit_flash = clampd(hit_flash - STEP * 1.4, 0.0, 1.0);
                banner_time = banner_time - STEP;
                if (alive_enemies() == 0 and not game_over) {
                    wave = wave + 1;
                    score = score + 250;
                    if (tanks[0].alive) {
                        tanks[0].hp = clampd(tanks[0].hp + 45.0, 0.0, PLAYER_MAX_HP);
                    }
                    spawn_wave();
                }
            } else {
                stepping = false;
            }
        }
    }
    if (autoplay) {
        val target = nearest_enemy_index(tanks[0].x, tanks[0].z);
        if (target >= 0) {
            aim_x = tanks[target].x;
            aim_z = tanks[target].z;
        }
    }
    update_camera(cvtDouble(elapsed) / 1000.0);

    # render the 3D scene through the SDF ray marcher
    val scene = pack_scene();
    mugl.uniform_f4v("uScene[0]", tensor.from_array[F32, 192](scene));
    mugl.render(pixels);
    gl.upload_frame(frame, VIEW_W, VIEW_H, pixels);
    screen.blit(frame, 0, 0);

    # HUD: hp bar, score line, crosshair, minimap, banner
    if (tanks[0].alive) {
        val hp_frac = clampd(tanks[0].hp / PLAYER_MAX_HP, 0.0, 1.0);
        draw.fill_rect(screen, rgba(0, 0, 0, 190), 12, VIEW_H - 48, 254, 30);
        draw.fill_rect(screen, rgba(35, 45, 38, 230), 16, VIEW_H - 44, 246, 22);
        draw.fill_rect(screen, rgb(65, 210, 90), 18, VIEW_H - 42, int_hp_bar(hp_frac), 18);
        draw.rect(screen, WHITE, 12, VIEW_H - 48, 254, 30, 2);
    }

    # World-space enemy health bars.  The projection mirrors the shader's
    # camera basis, so bars stay above tanks while the chase camera moves.
    val target_x = tanks[0].x + math.sin(tanks[0].yaw) * 1.5;
    val target_y = 1.0;
    val target_z = tanks[0].z + math.cos(tanks[0].yaw) * 1.5;
    val fdx = target_x - cam_x;
    val fdy = target_y - cam_y;
    val fdz = target_z - cam_z;
    val fl = math.sqrt(fdx * fdx + fdy * fdy + fdz * fdz);
    val fwx = fdx / fl;
    val fwy = fdy / fl;
    val fwz = fdz / fl;
    val rix = fwz;
    val riz = 0.0 - fwx;
    val upx = 0.0 - riz * fwy;
    val upy = riz * fwx - rix * fwz;
    val upz = rix * fwy;
    for (i in 1:MAX_TANKS) {
        if (tanks[i].alive) {
            val dx = tanks[i].x - cam_x;
            # Tank SDF tops out around y=1.4; leave a clear floating gap above
            # the turret so the bar reads as an overhead status indicator.
            val dy = 2.70 - cam_y;
            val dz = tanks[i].z - cam_z;
            val depth = dx * fwx + dy * fwy + dz * fwz;
            if (depth > 0.2) {
                val uvx = 1.9 * (dx * rix + dz * riz) / depth;
                val uvy = 1.9 * (dx * upx + dy * upy + dz * upz) / depth;
                val bx = cvtInt(cvtDouble(VIEW_W) * 0.5 + uvx * cvtDouble(VIEW_H) * 0.5);
                val by = cvtInt(cvtDouble(VIEW_H) * 0.5 - uvy * cvtDouble(VIEW_H) * 0.5);
                if (bx > -50 and bx < VIEW_W + 50 and by > -20 and by < VIEW_H) {
                    val frac = clampd(tanks[i].hp / (60.0 + cvtDouble(wave) * 8.0), 0.0, 1.0);
                    val bar_y = by - 4;
                    draw.fill_rect(screen, rgba(0, 0, 0, 220), bx - 32, bar_y - 8, 64, 10);
                    draw.fill_rect(screen, rgb(225, 55, 45), bx - 30, bar_y - 6, cvtInt(60.0 * frac), 6);
                    draw.rect(screen, WHITE, bx - 32, bar_y - 8, 64, 10, 1);
                }
            }
        }
    }
    val score_line = "SCORE " + "%d" % (score,) + "   WAVE " + "%d" % (wave,)
        + "   ENEMIES " + "%d" % (alive_enemies(),);
    if (score_line != score_last) {
        score_text.destroy();
        score_text = font.render(hud_face, score_line, WHITE);
        score_last = score_line;
    }
    screen.blit(score_text, 14, 14);
    screen.blit(hint, VIEW_W - hint.get_width() - 14, VIEW_H - 26);

    if (not autoplay and tanks[0].alive) {
        # Fixed reticle: turret direction is controlled with Z/X, not the mouse.
        draw.circle(screen, rgba(255, 255, 255, 220), VIEW_W / 2, VIEW_H / 2, 3, 0);
        draw.circle(screen, rgba(255, 255, 255, 160), VIEW_W / 2, VIEW_H / 2, 11, 1);
        draw.circle(screen, rgba(255, 90, 70, 200), VIEW_W / 2, VIEW_H / 2, 17, 1);
    }

    # minimap
    val mm_cx = VIEW_W - 74;
    val mm_cy = 74;
    draw.circle(screen, rgba(10, 14, 18, 170), mm_cx, mm_cy, 62, 0);
    draw.circle(screen, rgba(255, 255, 255, 90), mm_cx, mm_cy, 62, 1);
    for (o in 0:OBS_COUNT) {
        draw.fill_rect(screen, rgba(150, 150, 145, 200), mm_cx + int_mm(OBS[o * 5]) - 2, mm_cy - int_mm(OBS[o * 5 + 1]) - 2, 4, 4);
    }
    for (i in 0:MAX_TANKS) {
        if (tanks[i].alive) {
            if (tanks[i].team == 0) {
                draw.circle(screen, rgb(90, 235, 120), mm_cx + int_mm(tanks[i].x), mm_cy - int_mm(tanks[i].z), 3, 0);
            } else {
                draw.circle(screen, rgb(255, 90, 70), mm_cx + int_mm(tanks[i].x), mm_cy - int_mm(tanks[i].z), 3, 0);
            }
        }
    }
    for (i in 0:MAX_BULLETS) {
        if (bullets[i].alive) {
            draw.circle(screen, YELLOW, mm_cx + int_mm(bullets[i].x), mm_cy - int_mm(bullets[i].z), 1, 0);
        }
    }

    if (game_over) { banner = "GAME OVER  -  press R"; }
    if (paused and not game_over) { banner = "PAUSED"; }
    if (banner_time > 0.0 or game_over or paused) {
        if (banner != banner_last) {
            banner_text.destroy();
            banner_text = font.render(big_face, banner, WHITE);
            banner_last = banner;
        }
        val banner_x = VIEW_W / 2 - banner_text.get_width() / 2;
        draw.fill_rect(screen, rgba(8, 10, 14, 150), banner_x - 22, 58, banner_text.get_width() + 44, 54);
        screen.blit(banner_text, banner_x, 64);
    }

    display.flip();
    frames = frames + 1;
    if (frame_limit > 0 and frame_limit <= frames) {
        running = false;
    }
}

if (screenshot != "") {
    screen.save(screenshot);
}
var alive_flag = 0;
if (tanks[0].alive) { alive_flag = 1; }
print("tank3d: frames " + "%d" % (frames,) + "  score " + "%d" % (score,)
    + "  wave " + "%d" % (wave,) + "  kills " + "%d" % (kills,)
    + "  player_alive " + "%d" % (alive_flag,));
banner_text.destroy();
score_text.destroy();
hint.destroy();
font.destroy(hud_face);
font.destroy(big_face);
frame.destroy();
display.quit();
mugl.quit();
