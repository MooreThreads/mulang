# A minimal mugame demo: a bouncing ball with a fading trail.
#
# Run with:
#   MULANG_CLASSPATH=stdlib bin/mlc --write-bytecode /tmp/ball.mlgb examples/mugame/bouncing_ball.ms
#   build/vm/mulang-vm /tmp/ball.mlgb
#
# Headless validation:
#   GAME_FRAMES=120 GAME_SCREENSHOT=/tmp/ball.png SDL_VIDEODRIVER=dummy build/vm/mulang-vm /tmp/ball.mlgb

import mugame.display as display;
import mugame.draw as draw;
import mugame.event as event;
import mugame.font as font;
import mugame.key as key;
import mugame.time as time;
import std.math as math;
import std.process as process;
import std.string as str;
from mugame.color import Color, rgb, rgba, WHITE, YELLOW;
from mugame.surface import Surface;

val WIDTH : Int = 640;
val HEIGHT : Int = 480;
val BALL_RADIUS : Int = 18;

var ball_x : Double = 0.0;
var ball_y : Double = 0.0;
var velocity_x : Double = 0.0;
var velocity_y : Double = 0.0;
var paused : Bool = false;
var frames : Int = 0;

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

def reset_ball() : Unit {
    ball_x = cvtDouble(WIDTH) / 2.0;
    ball_y = cvtDouble(HEIGHT) / 2.0;
    velocity_x = 260.0;
    velocity_y = 190.0;
}

display.init();
val screen : Surface = display.set_mode(WIDTH, HEIGHT);
display.set_caption("mugame bouncing ball");
val face = font.default_font(20);
val hint = font.render(face, "click to push  |  space pause  |  r reset  |  esc quit", rgba(255, 255, 255, 160));

val frame_limit = parse_int("GAME_FRAMES", 0);
val screenshot = process.environment("GAME_SCREENSHOT");
val clock = time.clock(60);
reset_ball();

var running : Bool = true;
while (running) {
    val events = event.get();
    for (i in 0:events.length()) {
        val value = events[i];
        if (event.is_quit(value) or event.is_key(value, key.K_ESCAPE)) {
            running = false;
        }
        if (event.is_key(value, key.K_SPACE) and not value.repeat) {
            paused = not paused;
        }
        if (event.is_key(value, key.K_R) and not value.repeat) {
            reset_ball();
            paused = false;
        }
        if (event.is_mouse_down(value)) {
            ball_x = cvtDouble(value.x);
            ball_y = cvtDouble(value.y);
            velocity_x = 300.0 if 0 < value.x - WIDTH / 2 else -300.0;
            velocity_y = 220.0 if 0 < value.y - HEIGHT / 2 else -220.0;
        }
    }

    val elapsed = clock.tick();
    if (not paused) {
        val seconds = cvtDouble(elapsed) / 1000.0;
        ball_x = ball_x + velocity_x * seconds;
        ball_y = ball_y + velocity_y * seconds;
        if (ball_x < cvtDouble(BALL_RADIUS)) {
            ball_x = cvtDouble(BALL_RADIUS);
            velocity_x = 0.0 - velocity_x;
        }
        if (cvtDouble(WIDTH - BALL_RADIUS) < ball_x) {
            ball_x = cvtDouble(WIDTH - BALL_RADIUS);
            velocity_x = 0.0 - velocity_x;
        }
        if (ball_y < cvtDouble(BALL_RADIUS)) {
            ball_y = cvtDouble(BALL_RADIUS);
            velocity_y = 0.0 - velocity_y;
        }
        if (cvtDouble(HEIGHT - BALL_RADIUS) < ball_y) {
            ball_y = cvtDouble(HEIGHT - BALL_RADIUS);
            velocity_y = 0.0 - velocity_y;
        }
    }

    # A translucent fill leaves a soft trail without keeping a history buffer.
    draw.fill_rect(screen, rgba(16, 22, 34, 48), 0, 0, WIDTH, HEIGHT);
    for (x in 0:WIDTH / 40) {
        draw.line(screen, rgba(255, 255, 255, 18), x * 40, 0, x * 40, HEIGHT, 1);
    }
    for (y in 0:HEIGHT / 40) {
        draw.line(screen, rgba(255, 255, 255, 18), 0, y * 40, WIDTH, y * 40, 1);
    }
    draw.circle(screen, rgba(245, 201, 92, 40), cvtInt(ball_x), cvtInt(ball_y), BALL_RADIUS + 8, 0);
    draw.circle(screen, YELLOW, cvtInt(ball_x), cvtInt(ball_y), BALL_RADIUS, 0);
    draw.circle(screen, WHITE, cvtInt(ball_x), cvtInt(ball_y), BALL_RADIUS, 2);
    screen.blit(hint, 14, HEIGHT - 30);
    if (paused) {
        font.draw_centered(screen, face, "paused", WHITE, WIDTH / 2, HEIGHT / 2);
    }
    display.flip();

    frames = frames + 1;
    if (0 < frame_limit and frame_limit <= frames) {
        running = false;
    }
}

if (screenshot != "") {
    screen.save(screenshot);
}
hint.destroy();
font.destroy(face);
display.quit();
