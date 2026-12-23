# matfig: a small drawing tool for matrix-multiplication schematics.
#
# The control panel sets the shapes (M, K, N), picks the highlighted row i
# and column j and animates the inner sum over k; the canvas draws C = A x B
# with the row of A, the column of B and the target cell of C highlighted,
# plus the dot-product terms underneath. The same figure exports to
# standalone MetaPost from the export panel.
#
#   bin/tau run --manifest-path examples/tau/matfig/tau.toml
#
# MATFIG_FRAMES / MATFIG_SCREENSHOT / MATFIG_EXPORT drive headless checks.

import gui.display as display;
import gui.event as event;
import gui.draw as draw;
import gui.imgui as imgui;
import std.fs as fs;
import std.process as process;
import std.string as str;
import std.time as std_time;
import ui.sdl as sdl;
from gui.color import Color, rgb;

def parse_int(text : String) : Int {
    var value : Int = 0;
    var i : Int = 0;
    while (i < str.length(text)) {
        var code : Int = str.byte_at(text, i);
        if (48 <= code and code <= 57) {
            value = value * 10 + (code - 48);
        }
        i = i + 1;
    }
    return value;
}

def int_max(a : Int, b : Int) : Int {
    if (b < a) { return a; }
    return b;
}

def clamp(value : Int, low : Int, high : Int) : Int {
    if (value < low) { return low; }
    if (high < value) { return high; }
    return value;
}

def now_ms() : Int {
    var t = std_time.now();
    return ((t.hour * 60 + t.minute) * 60 + t.second) * 1000 + t.millisecond;
}

# ---------------------------------------------------------------------------
# model
# ---------------------------------------------------------------------------

var m_dim : Int = 4;
var k_dim : Int = 3;
var n_dim : Int = 5;
var row_i : Int = 1;
var col_j : Int = 2;
var sweep_k : Int = 0 - 1;   # -1 shows the whole row/column highlight
var playing : Bool = false;
var last_step_ms : Int = 0;
var running : Bool = true;
var frames : Int = 0;
var show_values : Bool = true;
var show_terms : Bool = true;
var show_indices : Bool = false;
var host_w : Int = 1280;
var host_h : Int = 800;
var export_path : String = "matfig.mp";
var export_note : String = "";

def a_value(i : Int, k : Int) : Int {
    return ((i * 2 + k * 3) % 7) + 1;
}

def b_value(k : Int, j : Int) : Int {
    return ((k * 4 + j * 5) % 6) + 2;
}

def advance_sweep() : Unit {
    if (not playing) {
        return unit;
    }
    var now : Int = now_ms();
    if (now - last_step_ms < 0) {
        last_step_ms = now;
    }
    if (500 <= now - last_step_ms) {
        last_step_ms = now;
        sweep_k = sweep_k + 1;
        if (k_dim <= sweep_k) {
            sweep_k = 0 - 1;
            playing = false;
        }
    }
}

# ---------------------------------------------------------------------------
# figure geometry, shared by the canvas drawer and the MetaPost writer
# ---------------------------------------------------------------------------

def cell() : Int { return 30; }
def gap() : Int { return 30; }
def pad() : Int { return 18; }
def bracket() : Int { return 10; }

record MatBox {
    x : Int,
    y : Int,
    cols : Int,
    rows : Int
}

def bx(b : MatBox, col : Int) : Int {
    return b.x + col * cell();
}

def by(b : MatBox, row : Int) : Int {
    return b.y + row * cell();
}

def figure_h() : Int {
    return int_max(m_dim, k_dim) * cell() + pad() * 2 + 46;
}

def box_a(ox : Int, oy : Int) : MatBox {
    return MatBox(x = ox + pad() + bracket(), y = oy + pad(), cols = k_dim, rows = m_dim);
}

def box_b(a : MatBox) : MatBox {
    return MatBox(x = a.x + a.cols * cell() + bracket() + gap() + bracket(), y = a.y, cols = n_dim, rows = k_dim);
}

def box_c(b : MatBox) : MatBox {
    return MatBox(x = b.x + b.cols * cell() + bracket() + gap() + bracket(), y = b.y, cols = n_dim, rows = m_dim);
}

def figure_w() : Int {
    return (k_dim + n_dim + n_dim) * cell() + bracket() * 6 + gap() * 2 + pad() * 2;
}

# cell roles: 0 plain, 1 in the highlighted row/column, 2 the target cell,
# 3 the current sweep pair
def cell_role(which : Int, col : Int, row : Int) : Int {
    if (which == 0) {
        if (row == row_i) {
            if (sweep_k == col) {
                return 3;
            }
            return 1;
        }
        return 0;
    }
    if (which == 1) {
        if (col == col_j) {
            if (sweep_k == row) {
                return 3;
            }
            return 1;
        }
        return 0;
    }
    if (col == col_j and row == row_i) {
        return 2;
    }
    return 0;
}

def role_fill(role : Int) : Color {
    if (role == 1) { return rgb(56, 96, 148); }
    if (role == 2) { return rgb(72, 132, 78); }
    if (role == 3) { return rgb(148, 116, 56); }
    return rgb(31, 36, 44);
}

def role_rgb_mp(role : Int) : String {
    if (role == 1) { return "(0.22,0.38,0.58)"; }
    if (role == 2) { return "(0.28,0.52,0.31)"; }
    if (role == 3) { return "(0.58,0.45,0.22)"; }
    return "(0.12,0.14,0.17)";
}

def matrix_name(which : Int) : String {
    if (which == 0) { return "A"; }
    if (which == 1) { return "B"; }
    return "C";
}

def cell_label(which : Int, col : Int, row : Int) : String {
    if (show_values) {
        if (which == 0) { return "%d" % (a_value(row, col),); }
        if (which == 1) { return "%d" % (b_value(row, col),); }
        var sum : Int = 0;
        var t : Int = 0;
        var limit : Int = k_dim;
        if (0 <= sweep_k) {
            limit = sweep_k + 1;
        }
        while (t < limit) {
            sum = sum + a_value(row_i, t) * b_value(t, col_j);
            t = t + 1;
        }
        return "%d" % (sum,);
    }
    if (which == 0) { return "a"; }
    if (which == 1) { return "b"; }
    return "c";
}

# ---------------------------------------------------------------------------
# canvas drawing
# ---------------------------------------------------------------------------

val color_grid = rgb(52, 59, 70);
val color_text = rgb(224, 230, 238);
val color_dim = rgb(140, 150, 163);
val color_arrow = rgb(186, 128, 238);
val color_sweep = rgb(246, 189, 96);

def draw_cell(b : MatBox, col : Int, row : Int, which : Int) : Unit {
    var role : Int = cell_role(which, col, row);
    var x : Int = bx(b, col);
    var y : Int = by(b, row);
    imgui.draw_fill(x, y, cell(), cell(), role_fill(role));
    imgui.draw_outline(x, y, cell(), cell(), color_grid);
    imgui.draw_text(x + cell() / 2 - 6, y + cell() / 2 - 9, 0, color_text, cell_label(which, col, row));
}

def draw_brackets(b : MatBox) : Unit {
    var x0 : Int = b.x - bracket();
    var x1 : Int = b.x + b.cols * cell();
    var y0 : Int = b.y - 3;
    var y1 : Int = b.y + b.rows * cell() + 3;
    # left bracket: ]
    imgui.draw_line(x0 + bracket() - 2, y0, x0, y0, color_text);
    imgui.draw_line(x0, y0, x0, y1, color_text);
    imgui.draw_line(x0, y1, x0 + bracket() - 2, y1, color_text);
    # right bracket: [
    imgui.draw_line(x1 + 2 - bracket() + 4, y0, x1 + 4, y0, color_text);
    imgui.draw_line(x1 + 4, y0, x1 + 4, y1, color_text);
    imgui.draw_line(x1 + 4, y1, x1 + 2 - bracket() + 4, y1, color_text);
}

def draw_matrix(b : MatBox, which : Int) : Unit {
    var r : Int = 0;
    while (r < b.rows) {
        var c : Int = 0;
        while (c < b.cols) {
            draw_cell(b, c, r, which);
            c = c + 1;
        }
        r = r + 1;
    }
    draw_brackets(b);
    imgui.draw_text(b.x - 6, b.y + b.rows * cell() + 8, 0, color_dim, matrix_name(which));
}

def draw_operator(symbol : String, x : Int, y : Int) : Unit {
    imgui.draw_text(x, y, 0, color_text, symbol);
}

def draw_terms(a : MatBox, b : MatBox, c : MatBox, y : Int) : Unit {
    if (not show_terms) {
        return unit;
    }
    var x : Int = c.x;
    var prefix : String = "c_%d%d = " % (row_i, col_j);
    imgui.draw_text(x, y, 0, color_dim, prefix);
    x = x + 96;
    var t : Int = 0;
    while (t < k_dim) {
        if (0 <= sweep_k and sweep_k < t) {
            return unit;
        }
        var sep : String = "+";
        if (t == 0) {
            sep = "";
        }
        if (0 < t) {
            imgui.draw_text(x, y, 0, color_text, sep);
            x = x + 22;
        }
        var term : String = "a%d·b%d" % (t, t);
        if (show_values) {
            term = "%d·%d" % (a_value(row_i, t), b_value(t, col_j));
        }
        var color : Color = color_text;
        if (sweep_k == t) {
            color = color_sweep;
        }
        imgui.draw_text(x, y, 0, color, term);
        x = x + 52;
        t = t + 1;
    }
}

def draw_arrows(a : MatBox, b : MatBox, c : MatBox) : Unit {
    # from the right end of A's highlighted row to the target cell of C
    var ax : Int = bx(a, a.cols) + bracket();
    var ay : Int = by(a, row_i) + cell() / 2;
    var bxr : Int = bx(b, col_j) + cell() / 2;
    var byr : Int = by(b, b.rows) + 8;
    var tx : Int = bx(c, col_j) + cell() / 2;
    var ty : Int = by(c, row_i) + cell() / 2;
    imgui.draw_line(ax, ay, tx - 8, ay, color_arrow);
    imgui.draw_line(tx - 8, ay, tx - 8, ty, color_arrow);
    imgui.draw_line(bxr, byr, tx - 8, ty, color_arrow);
}

def draw_figure(cx : Int, cy : Int, w : Int, h : Int) : Unit {
    imgui.draw_fill(cx, cy, w, h, rgb(27, 31, 38));
    var ox : Int = cx + int_max((w - figure_w()) / 2, 8);
    var oy : Int = cy + 8;
    var a : MatBox = box_a(ox, oy);
    var b : MatBox = box_b(a);
    var c : MatBox = box_c(b);
    draw_matrix(a, 0);
    draw_operator("×", a.x + a.cols * cell() + bracket() + gap() / 2 - 6, a.y + m_dim * cell() / 2 - 9);
    draw_matrix(b, 1);
    draw_operator("=", b.x + b.cols * cell() + bracket() + gap() / 2 - 6, a.y + m_dim * cell() / 2 - 9);
    draw_matrix(c, 2);
    draw_arrows(a, b, c);
    draw_terms(a, b, c, cy + h - 40);
    if (show_indices) {
        imgui.draw_text(cx + 10, cy + h - 40, 0, color_dim, "A: %dx%d  B: %dx%d  C: %dx%d" % (m_dim, k_dim, k_dim, n_dim, m_dim, n_dim));
    }
}

# ---------------------------------------------------------------------------
# MetaPost export
# ---------------------------------------------------------------------------

def mp_cell(b : MatBox, col : Int, row : Int, which : Int) : String {
    var role : Int = cell_role(which, col, row);
    var x : Int = bx(b, col);
    var y : Int = by(b, row);
    var yflip : Int = b.y + b.rows * cell() - row * cell();
    var out : String = "";
    out = out + "fill (%d,%d)--(%d,%d)--(%d,%d)--(%d,%d)--cycle withcolor %s;\n" % (x, yflip, x + cell(), yflip, x + cell(), yflip + cell(), x, yflip + cell(), role_rgb_mp(role));
    out = out + "draw (%d,%d)--(%d,%d)--(%d,%d)--(%d,%d)--cycle withcolor (0.20,0.23,0.27);\n" % (x, yflip, x + cell(), yflip, x + cell(), yflip + cell(), x, yflip + cell());
    out = out + "label(\"" + cell_label(which, col, row) + "\", (" + "%d" % (x + cell() / 2,) + "," + "%d" % (yflip + cell() / 2,) + ")) withcolor (0.88,0.90,0.93);\n";
    return out;
}

def mp_brackets(b : MatBox) : String {
    var x0 : Int = b.x - bracket();
    var x1 : Int = b.x + b.cols * cell();
    var y0 : Int = b.y - 3;
    var y1 : Int = b.y + b.rows * cell() + 3;
    var out : String = "";
    out = out + "draw (%d,%d)--(%d,%d)--(%d,%d);\n" % (x0 + bracket() - 2, y0, x0, y0, x0, y1);
    out = out + "draw (%d,%d)--(%d,%d);\n" % (x0, y1, x0 + bracket() - 2, y1);
    out = out + "draw (%d,%d)--(%d,%d)--(%d,%d);\n" % (x1 + 4 - bracket() + 4, y0, x1 + 4, y0, x1 + 4, y1);
    out = out + "draw (%d,%d)--(%d,%d);\n" % (x1 + 4, y1, x1 + 4 - bracket() + 4, y1);
    return out;
}

def mp_matrix(b : MatBox, which : Int) : String {
    var out : String = "";
    var r : Int = 0;
    while (r < b.rows) {
        var c : Int = 0;
        while (c < b.cols) {
            out = out + mp_cell(b, c, r, which);
            c = c + 1;
        }
        r = r + 1;
    }
    out = out + mp_brackets(b);
    out = out + "label(\"" + matrix_name(which) + "\", (%d,%d));\n" % (b.x + b.cols * cell() / 2, b.y + b.rows * cell() + 12);
    return out;
}

def mp_terms(c : MatBox, y : Int) : String {
    if (not show_terms) {
        return "";
    }
    var out : String = "";
    out = out + "label.lft(\"c_{" + "%d" % (row_i,) + "," + "%d" % (col_j,) + "} =\", (" + "%d" % (c.x - 96,) + "," + "%d" % (y,) + "));\n";
    var t : Int = 0;
    var x : Int = c.x + 90;
    while (t < k_dim) {
        if (0 <= sweep_k and sweep_k < t) {
            return out;
        }
        if (0 < t) {
            out = out + "label(\"+\", (%d,%d));\n" % (x, y);
            x = x + 24;
        }
        var term : String = "a·b";
        if (show_values) {
            term = "%d·%d" % (a_value(row_i, t), b_value(t, col_j));
        }
        out = out + "label(\"" + term + "\", (%d,%d));\n" % (x, y);
        x = x + 56;
        t = t + 1;
    }
    return out;
}

def generate_metapost() : String {
    var a : MatBox = box_a(0, 0);
    var b : MatBox = box_b(a);
    var c : MatBox = box_c(b);
    var out : String = "";
    out = out + "% matfig generated matrix-multiplication schematic\n";
    out = out + "% mpost matfig.mp; the figure lands in matfig.1 (EPS)\n";
    out = out + "prologues := 3;\n";
    out = out + "beginfig(1);\n";
    out = out + "pickup pencircle scaled 0.6pt;\n";
    out = out + mp_matrix(a, 0);
    out = out + mp_matrix(b, 1);
    out = out + mp_matrix(c, 2);
    out = out + mp_terms(c, 0 - 18);
    out = out + "endfig;\n";
    out = out + "end.\n";
    return out;
}

def run_export() : Unit {
    fs.write_text(export_path, generate_metapost());
    export_note = "wrote " + export_path;
}

# ---------------------------------------------------------------------------
# UI
# ---------------------------------------------------------------------------

def playing_text() : String {
    if (playing) {
        return "pause";
    }
    return "play";
}

def build_panel() : Unit {
    if (imgui.begin_window("matfig", 10, 10, 300, host_h - 20)) {
        imgui.text("C = A x B schematic");
        imgui.separator();
        m_dim = imgui.slider_int("M rows", m_dim, 1, 8);
        k_dim = imgui.slider_int("K inner", k_dim, 1, 8);
        n_dim = imgui.slider_int("N cols", n_dim, 1, 8);
        row_i = clamp(imgui.slider_int("row i", row_i, 0, m_dim - 1), 0, m_dim - 1);
        col_j = clamp(imgui.slider_int("col j", col_j, 0, n_dim - 1), 0, n_dim - 1);
        imgui.separator();
        if (imgui.button(playing_text())) {
            playing = not playing;
            last_step_ms = now_ms();
            if (playing and sweep_k == 0 - 1) {
                sweep_k = 0;
            }
        }
        imgui.same_line();
        if (imgui.button("reset k")) {
            sweep_k = 0 - 1;
            playing = false;
        }
        sweep_k = clamp(imgui.slider_int("k", sweep_k, 0 - 1, k_dim - 1), 0 - 1, k_dim - 1);
        imgui.separator();
        show_values = imgui.checkbox("numeric values", show_values);
        show_terms = imgui.checkbox("dot-product terms", show_terms);
        show_indices = imgui.checkbox("shape caption", show_indices);
        imgui.separator();
        imgui.text_small("MetaPost export");
        export_path = imgui.input_text("path", export_path, 220);
        if (imgui.button("export .mp")) {
            run_export();
        }
        imgui.same_line();
        imgui.text_small(export_note);
        imgui.separator();
        if (imgui.begin_child("source", 264, 300)) {
            imgui.text_small(generate_metapost());
        }
        imgui.end_child();
    }
    imgui.end_window();
}

def sweep_suffix() : String {
    if (0 <= sweep_k) {
        return "   k = %d" % (sweep_k,);
    }
    return "";
}

def build_canvas() : Unit {
    var w : Int = host_w - 300 - 30;
    var h : Int = host_h - 20;
    if (imgui.begin_host_window("figure", 320, 10, w, h)) {
        imgui.text_small("row %d of A  ×  col %d of B  ->  C[%d,%d]%s" % (row_i, col_j, row_i, col_j, sweep_suffix()));
        var hovered : Bool = imgui.canvas("mat", w - 20, h - 80);
        var cx : Int = imgui.item_x();
        var cy : Int = imgui.item_y();
        draw_figure(cx, cy, w - 20, h - 80);

    }
    imgui.end_window();
}

def handle_key(key : Int) : Unit {
    if (key == event.key_escape()) {
        running = false;
    }
    if (key == 101) {
        run_export();
    }
    if (key == 32) {
        playing = not playing;
        if (playing and sweep_k == 0 - 1) {
            sweep_k = 0;
        }
        last_step_ms = now_ms();
    }
}

# ---------------------------------------------------------------------------
# main loop
# ---------------------------------------------------------------------------

def main() : Unit {
    var auto_frames : Int = 0;
    var frames_text : String = process.environment("MATFIG_FRAMES");
    if (frames_text != "") {
        auto_frames = parse_int(frames_text);
    }
    var screenshot : String = process.environment("MATFIG_SCREENSHOT");
    var export_at_start : String = process.environment("MATFIG_EXPORT");
    if (export_at_start != "") {
        export_path = export_at_start;
        run_export();
    }

    display.init();
    var surface : display.Surface = display.set_mode_with_title("matfig - matrix schematic", host_w, host_h);
    imgui.init(surface);

    while (running) {
        var ev = event.poll();
        while (not event.is_none(ev)) {
            if (event.is_quit(ev) or event.is_window_close(ev)) {
                running = false;
            }
            if (event.is_key_down(ev)) {
                handle_key(ev.key);
            }
            if (event.is_window_resized(ev)) {
                host_w = int_max(ev.x, 500);
                host_h = int_max(ev.y, 300);
            }
            imgui.process_event(ev);
            ev = event.poll();
        }
        advance_sweep();
        imgui.new_frame();
        build_panel();
        build_canvas();
        draw.fill(surface, rgb(16, 18, 22));
        imgui.render(surface);
        display.flip(surface);
        sdl.delay(16);
        frames = frames + 1;
        if (0 < auto_frames and auto_frames < frames) {
            running = false;
        }
    }

    if (screenshot != "") {
        imgui.new_frame();
        build_panel();
        build_canvas();
        draw.fill(surface, rgb(16, 18, 22));
        imgui.render(surface);
        display.flip(surface);
        sdl.save_screenshot(surface.renderer, screenshot);
    }
    imgui.shutdown();
    display.close(surface);
    display.quit();
    print("matfig: closed after %d frames" % (frames,));
}

main();
