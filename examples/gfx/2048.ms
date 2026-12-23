import gui.display as display;
import gui.draw as draw;
import gui.event as event;
import gui.time as time;
import std.time as std_time;
from gui.color import Color, rgb, rgba;

var seed_time : std_time.LocalTime = std_time.now();
var rng_state : Int = seed_time.hour * 3600000 + seed_time.minute * 60000 + seed_time.second * 1000 + seed_time.millisecond + 1;
var board : Array[Int] = new Array[Int](16, 0);
var score : Int = 0;
var won : Bool = false;
var game_over : Bool = false;

def board_index(row : Int, col : Int) : Int {
    return row * 4 + col;
}

def next_random() : Int {
    rng_state = (rng_state * 1103515245 + 12345) & 2147483647;
    return rng_state;
}

def random_choice(limit : Int) : Int {
    if (limit < 1) {
        return 0;
    }
    return next_random() % limit;
}

def cell(row : Int, col : Int) : Int {
    return board[board_index(row, col)];
}

def set_cell(row : Int, col : Int, value : Int) : Unit {
    board[board_index(row, col)] = value;
}

def clear_board() : Unit {
    var i : Int = 0;
    while (i < 16) {
        board[i] = 0;
        i = i + 1;
    }
}

def spawn_tile() : Bool {
    var empty_count : Int = 0;
    var i : Int = 0;
    while (i < 16) {
        if (board[i] == 0) {
            empty_count = empty_count + 1;
        }
        i = i + 1;
    }

    if (empty_count == 0) {
        return false;
    }

    var target : Int = random_choice(empty_count);
    var value : Int = 2;
    if ((next_random() % 10) == 0) {
        value = 4;
    }

    i = 0;
    while (i < 16) {
        if (board[i] == 0) {
            if (target == 0) {
                board[i] = value;
                return true;
            }
            target = target - 1;
        }
        i = i + 1;
    }
    return false;
}

def has_win_tile() : Bool {
    var i : Int = 0;
    while (i < 16) {
        if (2047 < board[i]) {
            return true;
        }
        i = i + 1;
    }
    return false;
}

def slide_line(line : Array[Int]) : Bool {
    var compact : Array[Int] = new Array[Int](4, 0);
    var merged : Array[Int] = new Array[Int](4, 0);
    var count : Int = 0;
    var i : Int = 0;

    while (i < 4) {
        if (line[i] == 0) {
        } else {
            compact[count] = line[i];
            count = count + 1;
        }
        i = i + 1;
    }

    var write : Int = 0;
    i = 0;
    while (i < count) {
        if (i + 1 < count and compact[i] == compact[i + 1]) {
            var value : Int = compact[i] + compact[i + 1];
            merged[write] = value;
            score = score + value;
            if (2047 < value) {
                won = true;
            }
            i = i + 2;
        } else {
            merged[write] = compact[i];
            i = i + 1;
        }
        write = write + 1;
    }

    var changed : Bool = false;
    i = 0;
    while (i < 4) {
        if (line[i] == merged[i]) {
        } else {
            changed = true;
        }
        line[i] = merged[i];
        i = i + 1;
    }
    return changed;
}

def move_left() : Bool {
    var changed : Bool = false;
    var row : Int = 0;
    while (row < 4) {
        var line : Array[Int] = new Array[Int](4, 0);
        var col : Int = 0;
        while (col < 4) {
            line[col] = cell(row, col);
            col = col + 1;
        }
        if (slide_line(line)) {
            changed = true;
        }
        col = 0;
        while (col < 4) {
            set_cell(row, col, line[col]);
            col = col + 1;
        }
        row = row + 1;
    }
    return changed;
}

def move_right() : Bool {
    var changed : Bool = false;
    var row : Int = 0;
    while (row < 4) {
        var line : Array[Int] = new Array[Int](4, 0);
        var col : Int = 0;
        while (col < 4) {
            line[col] = cell(row, 3 - col);
            col = col + 1;
        }
        if (slide_line(line)) {
            changed = true;
        }
        col = 0;
        while (col < 4) {
            set_cell(row, 3 - col, line[col]);
            col = col + 1;
        }
        row = row + 1;
    }
    return changed;
}

def move_up() : Bool {
    var changed : Bool = false;
    var col : Int = 0;
    while (col < 4) {
        var line : Array[Int] = new Array[Int](4, 0);
        var row : Int = 0;
        while (row < 4) {
            line[row] = cell(row, col);
            row = row + 1;
        }
        if (slide_line(line)) {
            changed = true;
        }
        row = 0;
        while (row < 4) {
            set_cell(row, col, line[row]);
            row = row + 1;
        }
        col = col + 1;
    }
    return changed;
}

def move_down() : Bool {
    var changed : Bool = false;
    var col : Int = 0;
    while (col < 4) {
        var line : Array[Int] = new Array[Int](4, 0);
        var row : Int = 0;
        while (row < 4) {
            line[row] = cell(3 - row, col);
            row = row + 1;
        }
        if (slide_line(line)) {
            changed = true;
        }
        row = 0;
        while (row < 4) {
            set_cell(3 - row, col, line[row]);
            row = row + 1;
        }
        col = col + 1;
    }
    return changed;
}

def has_moves() : Bool {
    var i : Int = 0;
    while (i < 16) {
        if (board[i] == 0) {
            return true;
        }
        i = i + 1;
    }

    var row : Int = 0;
    while (row < 4) {
        var col : Int = 0;
        while (col < 3) {
            if (cell(row, col) == cell(row, col + 1)) {
                return true;
            }
            col = col + 1;
        }
        row = row + 1;
    }

    row = 0;
    while (row < 3) {
        var col : Int = 0;
        while (col < 4) {
            if (cell(row, col) == cell(row + 1, col)) {
                return true;
            }
            col = col + 1;
        }
        row = row + 1;
    }

    return false;
}

def reset_game() : Unit {
    clear_board();
    score = 0;
    won = false;
    game_over = false;
    spawn_tile();
    spawn_tile();
}

def digit_mask(digit : Int) : Int {
    if (digit == 0) {
        return 63;
    }
    if (digit == 1) {
        return 6;
    }
    if (digit == 2) {
        return 91;
    }
    if (digit == 3) {
        return 79;
    }
    if (digit == 4) {
        return 102;
    }
    if (digit == 5) {
        return 109;
    }
    if (digit == 6) {
        return 125;
    }
    if (digit == 7) {
        return 7;
    }
    if (digit == 8) {
        return 127;
    }
    return 111;
}

def draw_digit(surface : display.Surface, color : Color, x : Int, y : Int, scale : Int, digit : Int) : Unit {
    var mask : Int = digit_mask(digit);
    if ((mask & 1) == 1) {
        draw.rect(surface, color, x + scale, y, scale * 3, scale, 0);
    }
    if ((mask & 2) == 2) {
        draw.rect(surface, color, x + scale * 4, y + scale, scale, scale * 2, 0);
    }
    if ((mask & 4) == 4) {
        draw.rect(surface, color, x + scale * 4, y + scale * 3, scale, scale * 2, 0);
    }
    if ((mask & 8) == 8) {
        draw.rect(surface, color, x + scale, y + scale * 5, scale * 3, scale, 0);
    }
    if ((mask & 16) == 16) {
        draw.rect(surface, color, x, y + scale * 3, scale, scale * 2, 0);
    }
    if ((mask & 32) == 32) {
        draw.rect(surface, color, x, y + scale, scale, scale * 2, 0);
    }
    if ((mask & 64) == 64) {
        draw.rect(surface, color, x + scale, y + scale * 2, scale * 3, scale, 0);
    }
}

def draw_number_centered(surface : display.Surface, color : Color, value : Int, center_x : Int, center_y : Int, scale : Int) : Unit {
    var digits : Array[Int] = new Array[Int](8, 0);
    var count : Int = 0;
    var temp : Int = value;
    if (temp == 0) {
        digits[0] = 0;
        count = 1;
    } else {
        while (0 < temp) {
            digits[count] = temp % 10;
            count = count + 1;
            temp = temp / 10;
        }
    }

    var step : Int = scale * 6;
    var start_x : Int = center_x - (count * step - scale) / 2;
    var start_y : Int = center_y - scale * 3;
    var i : Int = 0;
    while (i < count) {
        draw_digit(surface, color, start_x + i * step, start_y, scale, digits[count - i - 1]);
        i = i + 1;
    }
}

def tile_color(value : Int) : Color {
    if (value == 0) {
        return rgba(205, 193, 180, 180);
    }
    if (value == 2) {
        return rgb(238, 228, 218);
    }
    if (value == 4) {
        return rgb(237, 224, 200);
    }
    if (value == 8) {
        return rgb(242, 177, 121);
    }
    if (value == 16) {
        return rgb(245, 149, 99);
    }
    if (value == 32) {
        return rgb(246, 124, 95);
    }
    if (value == 64) {
        return rgb(246, 94, 59);
    }
    if (value == 128) {
        return rgb(237, 207, 114);
    }
    if (value == 256) {
        return rgb(237, 204, 97);
    }
    if (value == 512) {
        return rgb(237, 200, 80);
    }
    if (value == 1024) {
        return rgb(237, 197, 63);
    }
    return rgb(237, 194, 46);
}

def digit_color(value : Int) : Color {
    if (value == 0) {
        return rgb(119, 110, 101);
    }
    if (value < 8) {
        return rgb(119, 110, 101);
    }
    return rgb(249, 246, 242);
}

def number_scale(value : Int) : Int {
    if (value < 10) {
        return 7;
    }
    if (value < 100) {
        return 6;
    }
    if (value < 1000) {
        return 4;
    }
    return 3;
}

def render(surface : display.Surface) : Unit {
    var background : Color = rgb(250, 248, 239);
    var board_frame : Color = rgb(187, 173, 160);
    var title_color : Color = rgb(119, 110, 101);
    var score_box : Color = rgb(187, 173, 160);
    var win_frame : Color = rgb(237, 194, 46);
    var lose_frame : Color = rgb(180, 70, 70);
    var board_x : Int = 20;
    var board_y : Int = 160;
    var gap : Int = 10;
    var size : Int = 110;
    var board_size : Int = gap + 4 * size + 4 * gap;

    draw.fill(surface, background);
    draw.rect(surface, score_box, 20, 20, 180, 100, 0);
    draw.rect(surface, score_box, 340, 20, 180, 100, 0);
    draw_number_centered(surface, title_color, 2048, 110, 70, 6);
    draw_number_centered(surface, rgb(249, 246, 242), score, 430, 70, 5);
    draw.rect(surface, board_frame, board_x, board_y, board_size, board_size, 0);

    var row : Int = 0;
    while (row < 4) {
        var col : Int = 0;
        while (col < 4) {
            var value : Int = cell(row, col);
            var x : Int = board_x + gap + col * (size + gap);
            var y : Int = board_y + gap + row * (size + gap);
            draw.rect(surface, tile_color(value), x, y, size, size, 0);
            if (value == 0) {
            } else {
                draw_number_centered(surface, digit_color(value), value, x + size / 2, y + size / 2, number_scale(value));
            }
            col = col + 1;
        }
        row = row + 1;
    }

    if (won) {
        draw.rect(surface, win_frame, board_x - 4, board_y - 4, board_size + 8, board_size + 8, 4);
    }
    if (game_over) {
        draw.rect(surface, lose_frame, board_x - 8, board_y - 8, board_size + 16, board_size + 16, 4);
    }
    display.flip(surface);
}

display.init();
reset_game();

var surface : display.Surface = display.set_mode_with_title("MuLang 2048", 540, 660);
var clock : time.Clock = time.clock(10);
var running : Bool = true;

while (running) {
    var pumping : Bool = true;
    while (pumping) {
        var ev = event.poll();
        if (event.is_none(ev)) {
            pumping = false;
        }

        if (event.is_quit(ev) or event.is_key(ev, event.key_escape())) {
            running = false;
            pumping = false;
        }

        if (event.is_key(ev, event.key_r())) {
            reset_game();
        }

        if (game_over) {
        } else {
            var attempted : Bool = false;
            var changed : Bool = false;

            if (event.is_key(ev, event.key_left()) or event.is_key(ev, event.key_a())) {
                attempted = true;
                changed = move_left();
            }
            if (event.is_key(ev, event.key_right()) or event.is_key(ev, event.key_d())) {
                attempted = true;
                changed = move_right();
            }
            if (event.is_key(ev, event.key_up()) or event.is_key(ev, event.key_w())) {
                attempted = true;
                changed = move_up();
            }
            if (event.is_key(ev, event.key_down()) or event.is_key(ev, event.key_s())) {
                attempted = true;
                changed = move_down();
            }

            if (attempted and changed) {
                spawn_tile();
            }
            if (attempted and has_win_tile()) {
                won = true;
            }
            if (attempted and not has_moves()) {
                game_over = true;
            }
        }
    }

    render(surface);
    time.tick(clock);
}

display.close(surface);
display.quit();
