# A complete small game built with mugame: classic snake.
#
# Run with:
#   MULANG_CLASSPATH=stdlib bin/mlc --write-bytecode /tmp/snake.mlgb examples/mugame/snake.ms
#   build/vm/mulang-vm /tmp/snake.mlgb
#
# Headless validation:
#   GAME_FRAMES=240 GAME_SCREENSHOT=/tmp/snake.png SDL_VIDEODRIVER=dummy build/vm/mulang-vm /tmp/snake.mlgb

import mugame.display as display;
import mugame.draw as draw;
import mugame.event as event;
import mugame.font as font;
import mugame.key as key;
import mugame.time as time;
import std.process as process;
import std.string as str;
from mugame.color import Color, rgb, rgba, WHITE, RED, YELLOW;
from mugame.rect import Point, point;
from mugame.surface import Surface;

val CELL : Int = 24;
val COLS : Int = 24;
val ROWS : Int = 18;
val HUD : Int = 48;
val WIDTH : Int = COLS * CELL;
val HEIGHT : Int = ROWS * CELL + HUD;

var body : Array[Point] = new Array[Point](3, point(0, 0));
var direction : Point = point(1, 0);
var next_direction : Point = point(1, 0);
var food : Point = point(10, 9);
var score : Int = 0;
var step_ms : Int = 120;
var accumulator : Int = 0;
var rng_state : Int = 20261021;
var game_over : Bool = false;
var paused : Bool = false;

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

def next_random() : Int {
    rng_state = (rng_state * 1103515245 + 12345) & 2147483647;
    return rng_state;
}

def occupied(x : Int, y : Int) : Bool {
    for (i in 0:body.length()) {
        if (body[i].x == x and body[i].y == y) {
            return true;
        }
    }
    return false;
}

def spawn_food() : Unit {
    for (attempt in 0:2000) {
        val x = next_random() % COLS;
        val y = next_random() % ROWS;
        if (not occupied(x, y)) {
            food = point(x, y);
            return unit;
        }
    }
    for (y in 0:ROWS) {
        for (x in 0:COLS) {
            if (not occupied(x, y)) {
                food = point(x, y);
                return unit;
            }
        }
    }
    game_over = true;
}

def reset_game() : Unit {
    body = new Array[Point](3, point(0, 0));
    body[0] = point(7, 9);
    body[1] = point(6, 9);
    body[2] = point(5, 9);
    direction = point(1, 0);
    next_direction = point(1, 0);
    score = 0;
    step_ms = 120;
    accumulator = 0;
    game_over = false;
    paused = false;
    spawn_food();
}

def set_direction(dx : Int, dy : Int) : Unit {
    if (dx == 0 - direction.x and dy == 0 - direction.y) {
        return unit;
    }
    if (dx == direction.x and dy == direction.y) {
        return unit;
    }
    next_direction = point(dx, dy);
}

def cell_occupied_for_move(x : Int, y : Int, eating : Bool) : Bool {
    var limit = body.length();
    if (not eating) {
        limit = limit - 1;
    }
    for (i in 0:limit) {
        if (body[i].x == x and body[i].y == y) {
            return true;
        }
    }
    return false;
}

def advance() : Unit {
    val head = body[0];
    val target = point(head.x + next_direction.x, head.y + next_direction.y);
    direction = next_direction;
    if (target.x < 0 or COLS <= target.x or target.y < 0 or ROWS <= target.y) {
        game_over = true;
        return unit;
    }
    val eating = target.x == food.x and target.y == food.y;
    if (cell_occupied_for_move(target.x, target.y, eating)) {
        game_over = true;
        return unit;
    }
    var length = body.length();
    if (eating) {
        length = length + 1;
    }
    val grown = new Array[Point](length, target);
    grown[0] = target;
    for (i in 0:body.length()) {
        if (i + 1 < length) {
            grown[i + 1] = body[i];
        }
    }
    body = grown;
    if (eating) {
        score = score + 10;
        if (60 < step_ms) {
            step_ms = 120 - score / 20;
            if (step_ms < 60) {
                step_ms = 60;
            }
        }
        spawn_food();
    }
}

display.init();
val screen : Surface = display.set_mode(WIDTH, HEIGHT);
display.set_caption("mugame snake");
val hud_face = font.default_font(18);
val overlay_face = font.default_font(36);
val hint = font.render(hud_face, "arrows / wasd | space pause | r restart | esc quit", rgba(255, 255, 255, 150));
val paused_title = font.render(overlay_face, "PAUSED", WHITE);
val over_title = font.render(overlay_face, "GAME OVER", RED);
val over_hint = font.render(hud_face, "press R to restart", WHITE);
var score_text : Surface = font.render(hud_face, "SCORE 000", WHITE);
var last_score : Int = -1;

val frame_limit = parse_int("GAME_FRAMES", 0);
val screenshot = process.environment("GAME_SCREENSHOT");
val clock = time.clock(60);
reset_game();

var running : Bool = true;
var frames : Int = 0;
while (running) {
    val events = event.get();
    for (i in 0:events.length()) {
        val value = events[i];
        if (event.is_quit(value) or event.is_key(value, key.K_ESCAPE)) {
            running = false;
        }
        if (event.is_key(value, key.K_R) and not value.repeat) {
            reset_game();
        }
        if (event.is_key(value, key.K_SPACE) and not value.repeat) {
            paused = not paused;
        }
        if (event.is_key(value, key.K_LEFT) or event.is_key(value, key.K_A)) {
            set_direction(-1, 0);
        }
        if (event.is_key(value, key.K_RIGHT) or event.is_key(value, key.K_D)) {
            set_direction(1, 0);
        }
        if (event.is_key(value, key.K_UP) or event.is_key(value, key.K_W)) {
            set_direction(0, -1);
        }
        if (event.is_key(value, key.K_DOWN) or event.is_key(value, key.K_S)) {
            set_direction(0, 1);
        }
    }

    var elapsed = clock.tick();
    if (250 < elapsed) {
        elapsed = 250;
    }
    if (not paused and not game_over) {
        accumulator = accumulator + elapsed;
        var stepping = true;
        while (stepping and not game_over) {
            if (step_ms <= accumulator) {
                accumulator = accumulator - step_ms;
                advance();
            } else {
                stepping = false;
            }
        }
    }

    if (score != last_score) {
        score_text.destroy();
        score_text = font.render(hud_face, "SCORE %d" % (score,), WHITE);
        last_score = score;
    }

    draw.fill(screen, rgb(14, 20, 31));
    draw.fill_rect(screen, rgb(20, 29, 44), 0, 0, WIDTH, HUD);
    draw.line(screen, rgba(255, 255, 255, 30), 0, HUD, WIDTH, HUD, 2);
    screen.blit(score_text, 16, 14);
    screen.blit(hint, WIDTH - hint.get_width() - 16, 16);

    for (x in 0:COLS) {
        draw.line(screen, rgba(255, 255, 255, 10), x * CELL, HUD, x * CELL, HEIGHT, 1);
    }
    for (y in 0:ROWS) {
        draw.line(screen, rgba(255, 255, 255, 10), 0, HUD + y * CELL, WIDTH, HUD + y * CELL, 1);
    }

    val food_x = food.x * CELL + CELL / 2;
    val food_y = HUD + food.y * CELL + CELL / 2;
    draw.circle(screen, rgba(230, 70, 70, 60), food_x, food_y, CELL / 2 + 4, 0);
    draw.circle(screen, RED, food_x, food_y, CELL / 2 - 3, 0);
    draw.circle(screen, rgba(255, 220, 120, 180), food_x - 3, food_y - 3, 3, 0);

    for (i in 0:body.length()) {
        val segment = body[i];
        val x = segment.x * CELL + 2;
        val y = HUD + segment.y * CELL + 2;
        if (i == 0) {
            draw.fill_rect(screen, rgb(120, 230, 140), x, y, CELL - 4, CELL - 4);
            draw.rect(screen, rgb(210, 255, 210), x, y, CELL - 4, CELL - 4, 2);
            val eye_x = segment.x * CELL + CELL / 2 + direction.x * 4;
            val eye_y = HUD + segment.y * CELL + CELL / 2 + direction.y * 4;
            draw.circle(screen, rgb(20, 40, 30), eye_x - 4, eye_y - 3, 2, 0);
            draw.circle(screen, rgb(20, 40, 30), eye_x + 4, eye_y - 3, 2, 0);
        } else {
            val shade = 190 - (i * 4) % 60;
            draw.fill_rect(screen, rgb(40, shade, 100), x, y, CELL - 4, CELL - 4);
        }
    }

    if (paused or game_over) {
        draw.fill_rect(screen, rgba(8, 12, 20, 190), 0, HUD, WIDTH, HEIGHT - HUD);
        if (game_over) {
            screen.blit(over_title, WIDTH / 2 - over_title.get_width() / 2, HUD + 160);
            screen.blit(over_hint, WIDTH / 2 - over_hint.get_width() / 2, HUD + 220);
        } else {
            screen.blit(paused_title, WIDTH / 2 - paused_title.get_width() / 2, HUD + 180);
        }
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
score_text.destroy();
hint.destroy();
paused_title.destroy();
over_title.destroy();
over_hint.destroy();
font.destroy(hud_face);
font.destroy(overlay_face);
display.quit();
