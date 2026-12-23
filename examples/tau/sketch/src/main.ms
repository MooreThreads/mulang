# sketch: a small editor for GPU matrix-multiplication schematics.
#
# The canvas holds free-standing shapes: matrix grids with colored cell
# ranges (rows, columns, blocks - the bread and butter of GEMM diagrams),
# arrows, text labels and plain rectangles. The left panel picks the active
# tool, lists the objects and saves/loads/exports the document; the right
# inspector edits the selected shape, including the highlight ranges of a
# matrix. The same geometry drives the canvas and the MetaPost writer, so
# what you see is what mpost renders.
#
#   bin/tau run --manifest-path examples/tau/sketch/tau.toml
#
# SKETCH_FRAMES / SKETCH_SCREENSHOT / SKETCH_EXPORT / SKETCH_SAVE /
# SKETCH_LOAD / SKETCH_BLANK drive headless checks.

import gui.display as display;
import gui.event as event;
import gui.draw as draw;
import gui.imgui as imgui;
import std.fs as fs;
import std.json as json;
import std.math as math;
import std.process as process;
import std.string as str;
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

def int_min(a : Int, b : Int) : Int {
    if (a < b) { return a; }
    return b;
}

def clamp(value : Int, low : Int, high : Int) : Int {
    if (value < low) { return low; }
    if (high < value) { return high; }
    return value;
}

def snap(value : Int) : Int {
    return (value / 5) * 5;
}

# ---------------------------------------------------------------------------
# palette: one table for canvas, inspector swatches and MetaPost
# ---------------------------------------------------------------------------

val palette_names : Array[String] = [
    "slate", "blue", "orange", "green", "red",
    "purple", "yellow", "cyan", "ink", "none"
];

val palette_rgb : Array[Color] = [
    rgb(47, 54, 64), rgb(70, 124, 214), rgb(224, 143, 63), rgb(88, 168, 106),
    rgb(208, 88, 88), rgb(160, 112, 228), rgb(224, 198, 92), rgb(88, 186, 202),
    rgb(226, 232, 240), rgb(126, 132, 142)
];

val palette_mp : Array[String] = [
    "(0.18,0.21,0.25)", "(0.27,0.49,0.84)", "(0.88,0.56,0.25)", "(0.35,0.66,0.42)",
    "(0.82,0.35,0.35)", "(0.63,0.44,0.89)", "(0.88,0.78,0.36)", "(0.35,0.73,0.79)",
    "(0.10,0.10,0.12)", "(0.50,0.52,0.56)"
];

def palette_count() : Int {
    return 10;
}

# ---------------------------------------------------------------------------
# document: shapes and highlight ranges in parallel arrays
# ---------------------------------------------------------------------------

def kind_matrix() : Int { return 0; }
def kind_arrow() : Int { return 1; }
def kind_text() : Int { return 2; }
def kind_rect() : Int { return 3; }
def kind_line() : Int { return 4; }

# arrows and plain lines share their endpoint geometry
def is_linear(kind : Int) : Bool {
    return kind == kind_arrow() or kind == kind_line();
}

var sh_capacity : Int = 256;
var sh_kind : Array[Int] = new Array[Int](256);
var sh_x : Array[Int] = new Array[Int](256);
var sh_y : Array[Int] = new Array[Int](256);
var sh_w : Array[Int] = new Array[Int](256);
var sh_h : Array[Int] = new Array[Int](256);
var sh_rows : Array[Int] = new Array[Int](256);
var sh_cols : Array[Int] = new Array[Int](256);
var sh_ink : Array[Int] = new Array[Int](256);
var sh_fill : Array[Int] = new Array[Int](256);
var sh_size : Array[Int] = new Array[Int](256);
var sh_uid : Array[Int] = new Array[Int](256);
var sh_dash : Array[Int] = new Array[Int](256);
var sh_label : Array[String] = new Array[String](256, "");
var sh_count : Int = 0;
var next_uid : Int = 1;

var hl_capacity : Int = 512;
var hl_owner : Array[Int] = new Array[Int](512);
var hl_r0 : Array[Int] = new Array[Int](512);
var hl_c0 : Array[Int] = new Array[Int](512);
var hl_r1 : Array[Int] = new Array[Int](512);
var hl_c1 : Array[Int] = new Array[Int](512);
var hl_color : Array[Int] = new Array[Int](512);
var hl_count : Int = 0;

var selected : Int = 0 - 1;

def tool_select() : Int { return 0; }
def tool_matrix() : Int { return 1; }
def tool_arrow() : Int { return 2; }
def tool_text() : Int { return 3; }
def tool_rect() : Int { return 4; }
def tool_line() : Int { return 5; }

var tool : Int = 0;
var snap_on : Bool = true;

# drag state: 0 idle, 1 create rect-like, 2 create arrow, 3 move, 4 resize,
# 5 arrow start point, 6 arrow end point
var drag_mode : Int = 0;
var drag_ax : Int = 0;
var drag_ay : Int = 0;
var drag_bx : Int = 0;
var drag_by : Int = 0;
var drag_off_x : Int = 0;
var drag_off_y : Int = 0;

# highlight editor state
var he_r0 : Int = 0;
var he_r1 : Int = 0;
var he_c0 : Int = 0;
var he_c1 : Int = 0;
var he_color : Int = 1;

var host_w : Int = 1480;
var host_h : Int = 860;
var tools_panel_w : Int = 250;
var insp_panel_w : Int = 290;
var drag_divider : Int = 0;      # 0 none, 1 tools gap, 2 inspector gap
var divider_x0 : Int = 0;
var divider_tools0 : Int = 0;
var divider_insp0 : Int = 0;
var doc_path : String = "sketch.json";
var mp_path : String = "sketch.mp";
var io_note : String = "";
var running : Bool = true;
var frames : Int = 0;
var text_input_focused : Bool = false;

def clear_doc() : Unit {
    sh_count = 0;
    hl_count = 0;
    selected = 0 - 1;
}

def add_shape(kind : Int, x : Int, y : Int, w : Int, h : Int) : Int {
    if (sh_count == sh_capacity) {
        return 0 - 1;
    }
    var index : Int = sh_count;
    sh_kind[index] = kind;
    sh_x[index] = x;
    sh_y[index] = y;
    sh_w[index] = w;
    sh_h[index] = h;
    sh_rows[index] = 4;
    sh_cols[index] = 4;
    sh_ink[index] = 8;
    sh_fill[index] = 0;
    sh_size[index] = 0;
    sh_uid[index] = next_uid;
    sh_dash[index] = 0;
    sh_label[index] = "";
    if (kind == kind_text()) {
        sh_label[index] = "text";
    }
    next_uid = next_uid + 1;
    sh_count = sh_count + 1;
    return index;
}

def remove_hls_of(owner : Int) : Unit {
    var i : Int = 0;
    while (i < hl_count) {
        if (hl_owner[i] == owner) {
            var j : Int = i;
            while (j < hl_count - 1) {
                hl_owner[j] = hl_owner[j + 1];
                hl_r0[j] = hl_r0[j + 1];
                hl_c0[j] = hl_c0[j + 1];
                hl_r1[j] = hl_r1[j + 1];
                hl_c1[j] = hl_c1[j + 1];
                hl_color[j] = hl_color[j + 1];
                j = j + 1;
            }
            hl_count = hl_count - 1;
        } else {
            i = i + 1;
        }
    }
}

def remove_shape(index : Int) : Unit {
    if (index < 0 or sh_count <= index) {
        return unit;
    }
    remove_hls_of(sh_uid[index]);
    var j : Int = index;
    while (j < sh_count - 1) {
        sh_kind[j] = sh_kind[j + 1];
        sh_x[j] = sh_x[j + 1];
        sh_y[j] = sh_y[j + 1];
        sh_w[j] = sh_w[j + 1];
        sh_h[j] = sh_h[j + 1];
        sh_rows[j] = sh_rows[j + 1];
        sh_cols[j] = sh_cols[j + 1];
        sh_ink[j] = sh_ink[j + 1];
        sh_fill[j] = sh_fill[j + 1];
        sh_size[j] = sh_size[j + 1];
        sh_uid[j] = sh_uid[j + 1];
        sh_dash[j] = sh_dash[j + 1];
        sh_label[j] = sh_label[j + 1];
        j = j + 1;
    }
    sh_count = sh_count - 1;
    if (selected == index) {
        selected = 0 - 1;
    } else {
        if (index < selected) {
            selected = selected - 1;
        }
    }
}

def duplicate_shape(index : Int) : Unit {
    if (index < 0 or sh_count <= index) {
        return unit;
    }
    var copy : Int = add_shape(sh_kind[index], sh_x[index] + 20, sh_y[index] + 20, sh_w[index], sh_h[index]);
    if (copy < 0) {
        return unit;
    }
    sh_rows[copy] = sh_rows[index];
    sh_cols[copy] = sh_cols[index];
    sh_ink[copy] = sh_ink[index];
    sh_fill[copy] = sh_fill[index];
    sh_size[copy] = sh_size[index];
    sh_dash[copy] = sh_dash[index];
    sh_label[copy] = sh_label[index];
    var owner : Int = sh_uid[index];
    var new_owner : Int = sh_uid[copy];
    var i : Int = 0;
    while (i < hl_count) {
        if (hl_owner[i] == owner and hl_count < hl_capacity) {
            hl_owner[hl_count] = new_owner;
            hl_r0[hl_count] = hl_r0[i];
            hl_c0[hl_count] = hl_c0[i];
            hl_r1[hl_count] = hl_r1[i];
            hl_c1[hl_count] = hl_c1[i];
            hl_color[hl_count] = hl_color[i];
            hl_count = hl_count + 1;
        }
        i = i + 1;
    }
    selected = copy;
}

def move_shape_front(index : Int) : Unit {
    if (index < 0 or sh_count - 1 <= index) {
        return unit;
    }
    var k : Int = sh_kind[index];
    var x : Int = sh_x[index];
    var y : Int = sh_y[index];
    var w : Int = sh_w[index];
    var h : Int = sh_h[index];
    var rows : Int = sh_rows[index];
    var cols : Int = sh_cols[index];
    var ink : Int = sh_ink[index];
    var fill : Int = sh_fill[index];
    var size : Int = sh_size[index];
    var dash : Int = sh_dash[index];
    var uid : Int = sh_uid[index];
    var label : String = sh_label[index];
    var j : Int = index;
    while (j < sh_count - 1) {
        sh_kind[j] = sh_kind[j + 1];
        sh_x[j] = sh_x[j + 1];
        sh_y[j] = sh_y[j + 1];
        sh_w[j] = sh_w[j + 1];
        sh_h[j] = sh_h[j + 1];
        sh_rows[j] = sh_rows[j + 1];
        sh_cols[j] = sh_cols[j + 1];
        sh_ink[j] = sh_ink[j + 1];
        sh_fill[j] = sh_fill[j + 1];
        sh_size[j] = sh_size[j + 1];
        sh_uid[j] = sh_uid[j + 1];
        sh_dash[j] = sh_dash[j + 1];
        sh_label[j] = sh_label[j + 1];
        j = j + 1;
    }
    sh_kind[sh_count - 1] = k;
    sh_x[sh_count - 1] = x;
    sh_y[sh_count - 1] = y;
    sh_w[sh_count - 1] = w;
    sh_h[sh_count - 1] = h;
    sh_rows[sh_count - 1] = rows;
    sh_cols[sh_count - 1] = cols;
    sh_ink[sh_count - 1] = ink;
    sh_fill[sh_count - 1] = fill;
    sh_size[sh_count - 1] = size;
    sh_uid[sh_count - 1] = uid;
    sh_dash[sh_count - 1] = dash;
    sh_label[sh_count - 1] = label;
    selected = sh_count - 1;
}

def add_hl(owner : Int, r0 : Int, r1 : Int, c0 : Int, c1 : Int, color : Int) : Unit {
    if (hl_count == hl_capacity) {
        return unit;
    }
    hl_owner[hl_count] = owner;
    hl_r0[hl_count] = int_min(r0, r1);
    hl_r1[hl_count] = int_max(r0, r1);
    hl_c0[hl_count] = int_min(c0, c1);
    hl_c1[hl_count] = int_max(c0, c1);
    hl_color[hl_count] = color;
    hl_count = hl_count + 1;
}

def remove_hl(index : Int) : Unit {
    if (index < 0 or hl_count <= index) {
        return unit;
    }
    var j : Int = index;
    while (j < hl_count - 1) {
        hl_owner[j] = hl_owner[j + 1];
        hl_r0[j] = hl_r0[j + 1];
        hl_c0[j] = hl_c0[j + 1];
        hl_r1[j] = hl_r1[j + 1];
        hl_c1[j] = hl_c1[j + 1];
        hl_color[j] = hl_color[j + 1];
        j = j + 1;
    }
    hl_count = hl_count - 1;
}

# the color a matrix cell shows: the last matching highlight, else the base fill
def cell_color(index : Int, row : Int, col : Int) : Int {
    var owner : Int = sh_uid[index];
    var result : Int = sh_fill[index];
    var i : Int = 0;
    while (i < hl_count) {
        if (hl_owner[i] == owner) {
            if (hl_r0[i] <= row and row <= hl_r1[i] and hl_c0[i] <= col and col <= hl_c1[i]) {
                result = hl_color[i];
            }
        }
        i = i + 1;
    }
    return result;
}

# ---------------------------------------------------------------------------
# sample document: C[i,j] = row i of A times column j of B
# ---------------------------------------------------------------------------

def load_sample() : Unit {
    clear_doc();
    var title : Int = add_shape(kind_text(), 330, 16, 0, 0);
    sh_label[title] = "C = A × B";
    sh_size[title] = 24;

    var a : Int = add_shape(kind_matrix(), 70, 110, 280, 140);
    sh_rows[a] = 4;
    sh_cols[a] = 8;
    sh_label[a] = "A (M×K)";
    var b : Int = add_shape(kind_matrix(), 440, 110, 140, 280);
    sh_rows[b] = 8;
    sh_cols[b] = 4;
    sh_label[b] = "B (K×N)";
    var c : Int = add_shape(kind_matrix(), 710, 110, 140, 140);
    sh_rows[c] = 4;
    sh_cols[c] = 4;
    sh_label[c] = "C (M×N)";

    add_hl(sh_uid[a], 1, 1, 0, 7, 1);
    add_hl(sh_uid[b], 0, 7, 2, 2, 2);
    add_hl(sh_uid[c], 1, 1, 2, 2, 3);

    var a1 : Int = add_shape(kind_arrow(), 356, 162, 414, 0 - 12);
    sh_ink[a1] = 1;
    var b1 : Int = add_shape(kind_arrow(), 527, 384, 249, 0 - 212);
    sh_ink[b1] = 2;

    var t1 : Int = add_shape(kind_text(), 150, 282, 0, 0);
    sh_label[t1] = "row i";
    sh_ink[t1] = 1;
    var t2 : Int = add_shape(kind_text(), 560, 398, 0, 0);
    sh_label[t2] = "col j";
    sh_ink[t2] = 2;
    var t3 : Int = add_shape(kind_text(), 742, 282, 0, 0);
    sh_label[t3] = "C[i,j]";
    sh_ink[t3] = 3;
}

# ---------------------------------------------------------------------------
# geometry helpers shared by the canvas drawer and the MetaPost writer
# ---------------------------------------------------------------------------

def cell_w(index : Int) : Int {
    return int_max(sh_w[index] / int_max(sh_cols[index], 1), 2);
}

def cell_h(index : Int) : Int {
    return int_max(sh_h[index] / int_max(sh_rows[index], 1), 2);
}

def grid_w(index : Int) : Int {
    return cell_w(index) * sh_cols[index];
}

def grid_h(index : Int) : Int {
    return cell_h(index) * sh_rows[index];
}

def arrow_x1(index : Int) : Int { return sh_x[index]; }
def arrow_y1(index : Int) : Int { return sh_y[index]; }
def arrow_x2(index : Int) : Int { return sh_x[index] + sh_w[index]; }
def arrow_y2(index : Int) : Int { return sh_y[index] + sh_h[index]; }

def text_height(index : Int) : Int {
    if (sh_size[index] == 0) {
        return 20;
    }
    return sh_size[index] + 4;
}

def shape_w(index : Int) : Int {
    if (sh_kind[index] == kind_matrix()) {
        return grid_w(index);
    }
    if (is_linear(sh_kind[index])) {
        return int_max(arrow_x1(index), arrow_x2(index)) - int_min(arrow_x1(index), arrow_x2(index));
    }
    if (sh_kind[index] == kind_text()) {
        return imgui.text_width(sh_label[index], sh_size[index]);
    }
    return sh_w[index];
}

def shape_h(index : Int) : Int {
    if (sh_kind[index] == kind_matrix()) {
        return grid_h(index);
    }
    if (is_linear(sh_kind[index])) {
        return int_max(arrow_y1(index), arrow_y2(index)) - int_min(arrow_y1(index), arrow_y2(index));
    }
    if (sh_kind[index] == kind_text()) {
        return text_height(index);
    }
    return sh_h[index];
}

def shape_left(index : Int) : Int {
    if (is_linear(sh_kind[index])) {
        return int_min(arrow_x1(index), arrow_x2(index));
    }
    return sh_x[index];
}

def shape_top(index : Int) : Int {
    if (is_linear(sh_kind[index])) {
        return int_min(arrow_y1(index), arrow_y2(index));
    }
    return sh_y[index];
}

# arrowhead wing points, mirrored by the MetaPost writer
def head_a_x(x1 : Int, y1 : Int, x2 : Int, y2 : Int) : Int {
    var dx : Double = cvtDouble(x2 - x1);
    var dy : Double = cvtDouble(y2 - y1);
    var len : Double = math.sqrt(dx * dx + dy * dy);
    if (len < 1.0) {
        return x2;
    }
    return cvtInt(cvtDouble(x2) - (dx / len) * 11.0 + (0.0 - dy / len) * 5.0);
}

def head_a_y(x1 : Int, y1 : Int, x2 : Int, y2 : Int) : Int {
    var dx : Double = cvtDouble(x2 - x1);
    var dy : Double = cvtDouble(y2 - y1);
    var len : Double = math.sqrt(dx * dx + dy * dy);
    if (len < 1.0) {
        return y2;
    }
    return cvtInt(cvtDouble(y2) - (dy / len) * 11.0 + (dx / len) * 5.0);
}

def head_b_x(x1 : Int, y1 : Int, x2 : Int, y2 : Int) : Int {
    var dx : Double = cvtDouble(x2 - x1);
    var dy : Double = cvtDouble(y2 - y1);
    var len : Double = math.sqrt(dx * dx + dy * dy);
    if (len < 1.0) {
        return x2;
    }
    return cvtInt(cvtDouble(x2) - (dx / len) * 11.0 - (0.0 - dy / len) * 5.0);
}

def head_b_y(x1 : Int, y1 : Int, x2 : Int, y2 : Int) : Int {
    var dx : Double = cvtDouble(x2 - x1);
    var dy : Double = cvtDouble(y2 - y1);
    var len : Double = math.sqrt(dx * dx + dy * dy);
    if (len < 1.0) {
        return y2;
    }
    return cvtInt(cvtDouble(y2) - (dy / len) * 11.0 - (dx / len) * 5.0);
}

# ---------------------------------------------------------------------------
# canvas drawing (board coordinates plus the canvas origin on screen)
# ---------------------------------------------------------------------------

val color_board = rgb(30, 33, 40);
val color_cell_line = rgb(58, 64, 74);
val color_handle = rgb(98, 169, 255);
val color_ghost = rgb(120, 200, 255);
val color_selected = rgb(98, 169, 255);

def draw_dash_h(x1 : Int, x2 : Int, y : Int, color : Color, ox : Int, seg : Int) : Unit {
    var x : Int = ox + int_min(x1, x2);
    var end : Int = ox + int_max(x1, x2);
    while (x < end) {
        var seg_len : Int = int_min(seg, end - x);
        imgui.draw_fill(x, y, seg_len, 1, color);
        x = x + seg * 2;
    }
}

def draw_dash_v(y1 : Int, y2 : Int, x : Int, color : Color, oy : Int, seg : Int) : Unit {
    var y : Int = oy + int_min(y1, y2);
    var end : Int = oy + int_max(y1, y2);
    while (y < end) {
        var seg_len : Int = int_min(seg, end - y);
        imgui.draw_fill(x, y, 1, seg_len, color);
        y = y + seg * 2;
    }
}

def draw_dash_rect(x : Int, y : Int, w : Int, h : Int, color : Color, ox : Int, oy : Int, seg : Int) : Unit {
    draw_dash_h(x, x + w, oy + y, color, ox, seg);
    draw_dash_h(x, x + w, oy + y + h - 1, color, ox, seg);
    draw_dash_v(y, y + h, ox + x, color, oy, seg);
    draw_dash_v(y, y + h, ox + x + w - 1, color, oy, seg);
}

# draw a line as alternating on/off segments of dash px (any angle)
def draw_dash_line(x1 : Int, y1 : Int, x2 : Int, y2 : Int, color : Color, ox : Int, oy : Int, dash : Int) : Unit {
    var dx : Double = cvtDouble(x2 - x1);
    var dy : Double = cvtDouble(y2 - y1);
    var len : Double = math.sqrt(dx * dx + dy * dy);
    if (len < 1.0 or dash <= 0) {
        imgui.draw_line_aa(ox + x1, oy + y1, ox + x2, oy + y2, color);
        return unit;
    }
    var ux : Double = dx / len;
    var uy : Double = dy / len;
    var stride : Double = cvtDouble(dash);
    var t : Double = 0.0;
    var on : Bool = true;
    while (t < len) {
        var t2 : Double = t + stride;
        if (len < t2) {
            t2 = len;
        }
        if (on) {
            imgui.draw_line_aa(ox + x1 + cvtInt(ux * t), oy + y1 + cvtInt(uy * t),
                ox + x1 + cvtInt(ux * t2), oy + y1 + cvtInt(uy * t2), color);
        }
        on = not on;
        t = t2;
    }
}

def draw_arrow_shape(x1 : Int, y1 : Int, x2 : Int, y2 : Int, color : Color, ox : Int, oy : Int, dash : Int) : Unit {
    if (dash <= 0) {
        imgui.draw_line_aa(ox + x1, oy + y1, ox + x2, oy + y2, color);
    } else {
        draw_dash_line(x1, y1, x2, y2, color, ox, oy, dash);
    }
    imgui.draw_line_aa(ox + x2, oy + y2, ox + head_a_x(x1, y1, x2, y2), oy + head_a_y(x1, y1, x2, y2), color);
    imgui.draw_line_aa(ox + x2, oy + y2, ox + head_b_x(x1, y1, x2, y2), oy + head_b_y(x1, y1, x2, y2), color);
}

def draw_shape(index : Int, ox : Int, oy : Int) : Unit {
    var kind : Int = sh_kind[index];
    var ink : Color = palette_rgb[sh_ink[index]];
    if (kind == kind_matrix()) {
        var cw : Int = cell_w(index);
        var ch : Int = cell_h(index);
        var r : Int = 0;
        while (r < sh_rows[index]) {
            var c : Int = 0;
            while (c < sh_cols[index]) {
                var x : Int = ox + sh_x[index] + c * cw;
                var y : Int = oy + sh_y[index] + r * ch;
                var color_id : Int = cell_color(index, r, c);
                if (color_id != 9) {
                    imgui.draw_fill(x, y, cw, ch, palette_rgb[color_id]);
                }
                imgui.draw_outline(x, y, cw, ch, color_cell_line);
                c = c + 1;
            }
            r = r + 1;
        }
        if (0 < sh_dash[index]) {
            draw_dash_rect(sh_x[index], sh_y[index], grid_w(index), grid_h(index), ink, ox, oy, sh_dash[index]);
        } else {
            imgui.draw_outline(ox + sh_x[index], oy + sh_y[index], grid_w(index), grid_h(index), ink);
        }
        if (sh_label[index] != "") {
            imgui.draw_text(ox + sh_x[index], oy + sh_y[index] + grid_h(index) + 6, 0, ink, sh_label[index]);
        }
        return unit;
    }
    if (kind == kind_arrow()) {
        draw_arrow_shape(arrow_x1(index), arrow_y1(index), arrow_x2(index), arrow_y2(index), ink, ox, oy, sh_dash[index]);
        return unit;
    }
    if (kind == kind_line()) {
        draw_dash_line(arrow_x1(index), arrow_y1(index), arrow_x2(index), arrow_y2(index), ink, ox, oy, sh_dash[index]);
        return unit;
    }
    if (kind == kind_text()) {
        imgui.draw_text(ox + sh_x[index], oy + sh_y[index], sh_size[index], ink, sh_label[index]);
        return unit;
    }
    if (sh_fill[index] != 9) {
        imgui.draw_fill(ox + sh_x[index], oy + sh_y[index], sh_w[index], sh_h[index], palette_rgb[sh_fill[index]]);
    }
    if (0 < sh_dash[index]) {
        draw_dash_rect(sh_x[index], sh_y[index], sh_w[index], sh_h[index], ink, ox, oy, sh_dash[index]);
    } else {
        imgui.draw_outline(ox + sh_x[index], oy + sh_y[index], sh_w[index], sh_h[index], ink);
    }
}

def draw_selection(index : Int, ox : Int, oy : Int) : Unit {
    var x : Int = ox + shape_left(index);
    var y : Int = oy + shape_top(index);
    var w : Int = shape_w(index);
    var h : Int = shape_h(index);
    imgui.draw_outline(x - 1, y - 1, w + 2, h + 2, color_selected);
    if (is_linear(sh_kind[index])) {
        # handles sit on the actual start and end points, not the bbox
        imgui.draw_fill(ox + arrow_x1(index) - 4, oy + arrow_y1(index) - 4, 8, 8, color_handle);
        imgui.draw_fill(ox + arrow_x2(index) - 4, oy + arrow_y2(index) - 4, 8, 8, color_handle);
        return unit;
    }
    imgui.draw_fill(x - 5, y - 5, 6, 6, color_handle);
    imgui.draw_fill(x + w - 1, y - 5, 6, 6, color_handle);
    imgui.draw_fill(x - 5, y + h - 1, 6, 6, color_handle);
    if (sh_kind[index] != kind_text()) {
        imgui.draw_fill(x + w - 4, y + h - 4, 8, 8, color_handle);
    }
}

def draw_ghost(ox : Int, oy : Int) : Unit {
    if (drag_mode == 1) {
        var x : Int = int_min(drag_ax, drag_bx);
        var y : Int = int_min(drag_ay, drag_by);
        var w : Int = int_max(drag_ax, drag_bx) - x;
        var h : Int = int_max(drag_ay, drag_by) - y;
        draw_dash_rect(x, y, w, h, color_ghost, ox, oy, 5);
        imgui.draw_text(ox + x, oy + y - 20, 0, color_ghost, "%d×%d" % (w, h));
    }
    if (drag_mode == 2) {
        if (tool == tool_line()) {
            draw_dash_line(drag_ax, drag_ay, drag_bx, drag_by, color_ghost, ox, oy, 0);
        } else {
            draw_arrow_shape(drag_ax, drag_ay, drag_bx, drag_by, color_ghost, ox, oy, 0);
        }
    }
}

# ---------------------------------------------------------------------------
# canvas interaction
# ---------------------------------------------------------------------------

def hit_test(mx : Int, my : Int) : Int {
    var i : Int = sh_count - 1;
    while (0 <= i) {
        var x : Int = shape_left(i);
        var y : Int = shape_top(i);
        if (is_linear(sh_kind[i])) {
            x = x - 4;
            y = y - 4;
        }
        if (x <= mx and mx < x + shape_w(i) + 8 and y <= my and my < y + shape_h(i) + 8) {
            return i;
        }
        i = i - 1;
    }
    return 0 - 1;
}

def over_arrow_start(mx : Int, my : Int) : Bool {
    return arrow_x1(selected) - 8 <= mx and mx < arrow_x1(selected) + 8
        and arrow_y1(selected) - 8 <= my and my < arrow_y1(selected) + 8;
}

def over_arrow_end(mx : Int, my : Int) : Bool {
    return arrow_x2(selected) - 8 <= mx and mx < arrow_x2(selected) + 8
        and arrow_y2(selected) - 8 <= my and my < arrow_y2(selected) + 8;
}

def over_handle(mx : Int, my : Int) : Bool {
    if (selected < 0 or sh_kind[selected] == kind_text()) {
        return false;
    }
    if (is_linear(sh_kind[selected])) {
        return over_arrow_start(mx, my) or over_arrow_end(mx, my);
    }
    var x : Int = shape_left(selected);
    var y : Int = shape_top(selected);
    return x + shape_w(selected) - 8 <= mx and mx < x + shape_w(selected) + 8
        and y + shape_h(selected) - 8 <= my and my < y + shape_h(selected) + 8;
}

def maybe_snap(value : Int) : Int {
    if (snap_on) {
        return snap(value);
    }
    return value;
}

def on_press(mx : Int, my : Int) : Unit {
    if (tool == tool_select()) {
        if (over_handle(mx, my)) {
            if (is_linear(sh_kind[selected])) {
                if (over_arrow_start(mx, my)) {
                    drag_mode = 5;
                } else {
                    drag_mode = 6;
                }
            } else {
                drag_mode = 4;
            }
            return unit;
        }
        var hit : Int = hit_test(mx, my);
        selected = hit;
        if (0 <= hit) {
            drag_mode = 3;
            drag_off_x = mx - sh_x[hit];
            drag_off_y = my - sh_y[hit];
        }
        return unit;
    }
    if (tool == tool_text()) {
        var index : Int = add_shape(kind_text(), maybe_snap(mx), maybe_snap(my), 0, 0);
        if (0 <= index) {
            selected = index;
        }
        tool = tool_select();
        return unit;
    }
    drag_ax = mx;
    drag_ay = my;
    drag_bx = mx;
    drag_by = my;
    if (tool == tool_arrow() or tool == tool_line()) {
        drag_mode = 2;
    } else {
        drag_mode = 1;
    }
}

def on_drag(mx : Int, my : Int) : Unit {
    if (drag_mode == 1 or drag_mode == 2) {
        drag_bx = mx;
        drag_by = my;
        return unit;
    }
    if (drag_mode == 3 and 0 <= selected) {
        sh_x[selected] = maybe_snap(mx - drag_off_x);
        sh_y[selected] = maybe_snap(my - drag_off_y);
        return unit;
    }
    if (drag_mode == 4 and 0 <= selected) {
        sh_w[selected] = int_max(maybe_snap(mx - sh_x[selected]), 10);
        sh_h[selected] = int_max(maybe_snap(my - sh_y[selected]), 10);
        return unit;
    }
    if (drag_mode == 5 and 0 <= selected) {
        # moving the start point keeps the end point in place
        var end_x : Int = arrow_x2(selected);
        var end_y : Int = arrow_y2(selected);
        sh_x[selected] = maybe_snap(mx);
        sh_y[selected] = maybe_snap(my);
        sh_w[selected] = end_x - sh_x[selected];
        sh_h[selected] = end_y - sh_y[selected];
        return unit;
    }
    if (drag_mode == 6 and 0 <= selected) {
        sh_w[selected] = maybe_snap(mx - sh_x[selected]);
        sh_h[selected] = maybe_snap(my - sh_y[selected]);
    }
}

def on_release(mx : Int, my : Int) : Unit {
    if (drag_mode == 1) {
        var x : Int = int_min(drag_ax, mx);
        var y : Int = int_min(drag_ay, my);
        var w : Int = int_max(drag_ax, mx) - x;
        var h : Int = int_max(drag_ay, my) - y;
        if (16 <= w and 16 <= h) {
            var kind : Int = kind_rect();
            if (tool == tool_matrix()) {
                kind = kind_matrix();
            }
            var index : Int = add_shape(kind, maybe_snap(x), maybe_snap(y), maybe_snap(w), maybe_snap(h));
            if (kind == kind_matrix() and 0 <= index) {
                sh_cols[index] = clamp(w / 30, 1, 16);
                sh_rows[index] = clamp(h / 30, 1, 16);
            }
            if (0 <= index) {
                selected = index;
            }
            tool = tool_select();
        }
    }
    if (drag_mode == 2) {
        var dx : Int = mx - drag_ax;
        var dy : Int = my - drag_ay;
        if (256 <= dx * dx + dy * dy) {
            var kind : Int = kind_arrow();
            if (tool == tool_line()) {
                kind = kind_line();
            }
            var index : Int = add_shape(kind, drag_ax, drag_ay, dx, dy);
            if (0 <= index) {
                selected = index;
            }
            tool = tool_select();
        }
    }
    drag_mode = 0;
}

# ---------------------------------------------------------------------------
# MetaPost export
# ---------------------------------------------------------------------------

def doc_w() : Int {
    var w : Int = 400;
    var i : Int = 0;
    while (i < sh_count) {
        w = int_max(w, shape_left(i) + shape_w(i) + 30);
        i = i + 1;
    }
    return w;
}

def doc_h() : Int {
    var h : Int = 300;
    var i : Int = 0;
    while (i < sh_count) {
        var bottom : Int = shape_top(i) + shape_h(i) + 46;
        if (sh_kind[i] == kind_matrix() and sh_label[i] != "") {
            bottom = bottom + 18;
        }
        h = int_max(h, bottom);
        i = i + 1;
    }
    return h;
}

var mp_height : Int = 300;

def mp_flip(y : Int) : Int {
    return mp_height - y;
}

def escape_quotes(text : String) : String {
    var out : String = "";
    var i : Int = 0;
    while (i < str.length(text)) {
        var code : Int = str.byte_at(text, i);
        if (code == 34) {
            out = out + "\\\"";
        } else {
            if (code == 92) {
                out = out + "\\\\";
            } else {
                out = out + str.substring(text, i, 1);
            }
        }
        i = i + 1;
    }
    return out;
}

# MetaPost's default font has no "×" glyph (0xC3 0x97); render it as TeX math
def mp_label(text : String) : String {
    var escaped : String = escape_quotes(text);
    var out : String = "";
    var i : Int = 0;
    while (i < str.length(escaped)) {
        if (str.byte_at(escaped, i) == 195 and i + 1 < str.length(escaped) and str.byte_at(escaped, i + 1) == 151) {
            out = out + "$\\times$";
            i = i + 2;
        } else {
            out = out + str.substring(escaped, i, 1);
            i = i + 1;
        }
    }
    return out;
}

def mp_box(x : Int, y : Int, w : Int, h : Int) : String {
    return "(%d,%d)--(%d,%d)--(%d,%d)--(%d,%d)--cycle"
        % (x, y, x + w, y, x + w, y + h, x, y + h);
}

def mp_dash(index : Int) : String {
    if (0 < sh_dash[index]) {
        return " dashed evenly";
    }
    return "";
}

def mp_matrix(index : Int) : String {
    var out : String = "";
    var cw : Int = cell_w(index);
    var ch : Int = cell_h(index);
    var r : Int = 0;
    while (r < sh_rows[index]) {
        var c : Int = 0;
        while (c < sh_cols[index]) {
            var x : Int = sh_x[index] + c * cw;
            var yb : Int = mp_flip(sh_y[index] + (r + 1) * ch);
            var color_id : Int = cell_color(index, r, c);
            if (color_id != 9) {
                out = out + "fill " + mp_box(x, yb, cw, ch) + " withcolor %s;\n" % (palette_mp[color_id],);
            }
            out = out + "draw " + mp_box(x, yb, cw, ch) + " withcolor (0.75,0.77,0.80);\n";
            c = c + 1;
        }
        r = r + 1;
    }
    var gy : Int = mp_flip(sh_y[index] + grid_h(index));
    out = out + "draw " + mp_box(sh_x[index], gy, grid_w(index), grid_h(index))
        + " withpen pencircle scaled 1.0pt withcolor %s%s;\n" % (palette_mp[sh_ink[index]], mp_dash(index));
    if (sh_label[index] != "") {
        out = out + "label(\"%s\", (%d,%d)) withcolor %s;\n"
            % (mp_label(sh_label[index]), sh_x[index] + grid_w(index) / 2, gy - 12, palette_mp[sh_ink[index]]);
    }
    return out;
}

def mp_arrow(index : Int) : String {
    var x1 : Int = arrow_x1(index);
    var y1 : Int = arrow_y1(index);
    var x2 : Int = arrow_x2(index);
    var y2 : Int = arrow_y2(index);
    var color : String = palette_mp[sh_ink[index]];
    var out : String = "";
    out = out + "draw (%d,%d)--(%d,%d) withpen pencircle scaled 1.2pt withcolor %s%s;\n"
        % (x1, mp_flip(y1), x2, mp_flip(y2), color, mp_dash(index));
    out = out + "draw (%d,%d)--(%d,%d) withpen pencircle scaled 1.2pt withcolor %s;\n"
        % (x2, mp_flip(y2), head_a_x(x1, y1, x2, y2), mp_flip(head_a_y(x1, y1, x2, y2)), color);
    out = out + "draw (%d,%d)--(%d,%d) withpen pencircle scaled 1.2pt withcolor %s;\n"
        % (x2, mp_flip(y2), head_b_x(x1, y1, x2, y2), mp_flip(head_b_y(x1, y1, x2, y2)), color);
    return out;
}

def mp_text(index : Int) : String {
    return "label(\"%s\", (%d,%d)) withcolor %s;\n"
        % (mp_label(sh_label[index]), sh_x[index] + 2, mp_flip(sh_y[index]) - 8, palette_mp[sh_ink[index]]);
}

def mp_rect(index : Int) : String {
    var yb : Int = mp_flip(sh_y[index] + sh_h[index]);
    var out : String = "";
    if (sh_fill[index] != 9) {
        out = out + "fill " + mp_box(sh_x[index], yb, sh_w[index], sh_h[index])
            + " withcolor %s;\n" % (palette_mp[sh_fill[index]],);
    }
    out = out + "draw " + mp_box(sh_x[index], yb, sh_w[index], sh_h[index])
        + " withcolor %s%s;\n" % (palette_mp[sh_ink[index]], mp_dash(index));
    return out;
}

def mp_line(index : Int) : String {
    return "draw (%d,%d)--(%d,%d) withpen pencircle scaled 1.2pt withcolor %s%s;\n"
        % (arrow_x1(index), mp_flip(arrow_y1(index)), arrow_x2(index), mp_flip(arrow_y2(index)), palette_mp[sh_ink[index]], mp_dash(index));
}

def mp_shape(index : Int) : String {
    var kind : Int = sh_kind[index];
    if (kind == kind_matrix()) { return mp_matrix(index); }
    if (kind == kind_arrow()) { return mp_arrow(index); }
    if (kind == kind_text()) { return mp_text(index); }
    if (kind == kind_line()) { return mp_line(index); }
    return mp_rect(index);
}

def generate_metapost() : String {
    mp_height = doc_h();
    var out : String = "";
    out = out + "% sketch generated GPU matmul schematic\n";
    out = out + "% mpost sketch.mp; the figure lands in sketch.1 (EPS)\n";
    out = out + "prologues := 3;\n";
    out = out + "beginfig(1);\n";
    out = out + "pickup pencircle scaled 0.6pt;\n";
    var i : Int = 0;
    while (i < sh_count) {
        out = out + mp_shape(i);
        i = i + 1;
    }
    out = out + "endfig;\n";
    out = out + "end.\n";
    return out;
}

def run_export() : Unit {
    fs.write_text(mp_path, generate_metapost());
    io_note = "wrote " + mp_path;
}

# ---------------------------------------------------------------------------
# JSON save / load
# ---------------------------------------------------------------------------

def save_doc() : Unit {
    var out : String = "{\"shapes\":[";
    var i : Int = 0;
    while (i < sh_count) {
        if (0 < i) {
            out = out + ",";
        }
        out = out + "{\"k\":%d,\"x\":%d,\"y\":%d,\"w\":%d,\"h\":%d,\"rows\":%d,\"cols\":%d,\"ink\":%d,\"fill\":%d,\"size\":%d,\"uid\":%d,\"dash\":%d,\"label\":\"%s\"}"
            % (sh_kind[i], sh_x[i], sh_y[i], sh_w[i], sh_h[i], sh_rows[i], sh_cols[i], sh_ink[i], sh_fill[i], sh_size[i], sh_uid[i], sh_dash[i], escape_quotes(sh_label[i]));
        i = i + 1;
    }
    out = out + "],\"highlights\":[";
    i = 0;
    while (i < hl_count) {
        if (0 < i) {
            out = out + ",";
        }
        out = out + "{\"o\":%d,\"r0\":%d,\"r1\":%d,\"c0\":%d,\"c1\":%d,\"color\":%d}"
            % (hl_owner[i], hl_r0[i], hl_r1[i], hl_c0[i], hl_c1[i], hl_color[i]);
        i = i + 1;
    }
    out = out + "]}";
    fs.write_text(doc_path, out);
    io_note = "saved " + doc_path + " (%d shapes)" % (sh_count,);
}

def j_int(object : Int, key : String, fallback : Int) : Int {
    var node : Int = json.get(object, key);
    if (node == 0) {
        return fallback;
    }
    return json.integer(node);
}

def j_string(object : Int, key : String, fallback : String) : String {
    var node : Int = json.get(object, key);
    if (node == 0) {
        return fallback;
    }
    if (json.kind(node) != "string") {
        return fallback;
    }
    return json.text(node);
}

def load_doc() : Unit {
    if (not fs.exists(doc_path)) {
        io_note = "no such file: " + doc_path;
        return unit;
    }
    var text : String = fs.read_text(doc_path);
    var root : Int = json.parse(text, doc_path);
    if (root == 0) {
        io_note = "parse error: " + json.error();
        return unit;
    }
    clear_doc();
    var shapes : Int = json.get(root, "shapes");
    var n : Int = 0;
    if (shapes != 0) {
        n = int_min(json.size(shapes), sh_capacity);
    }
    var i : Int = 0;
    while (i < n) {
        var o : Int = json.at(shapes, i);
        var index : Int = add_shape(j_int(o, "k", 0), j_int(o, "x", 0), j_int(o, "y", 0), j_int(o, "w", 0), j_int(o, "h", 0));
        if (0 <= index) {
            sh_rows[index] = clamp(j_int(o, "rows", 4), 1, 64);
            sh_cols[index] = clamp(j_int(o, "cols", 4), 1, 64);
            sh_ink[index] = clamp(j_int(o, "ink", 8), 0, 9);
            sh_fill[index] = clamp(j_int(o, "fill", 0), 0, 9);
            sh_size[index] = clamp(j_int(o, "size", 0), 0, 96);
            sh_dash[index] = clamp(j_int(o, "dash", 0), 0, 32);
            sh_label[index] = j_string(o, "label", "");
            var uid : Int = j_int(o, "uid", 0);
            if (next_uid <= uid) {
                next_uid = uid + 1;
            }
            sh_uid[index] = uid;
        }
        i = i + 1;
    }
    var hls : Int = json.get(root, "highlights");
    var m : Int = 0;
    if (hls != 0) {
        m = int_min(json.size(hls), hl_capacity);
    }
    i = 0;
    while (i < m) {
        var o : Int = json.at(hls, i);
        var owner : Int = j_int(o, "o", 0);
        var j : Int = 0;
        var known : Bool = false;
        while (j < sh_count) {
            if (sh_uid[j] == owner) {
                known = true;
            }
            j = j + 1;
        }
        if (known) {
            add_hl(owner, j_int(o, "r0", 0), j_int(o, "r1", 0), j_int(o, "c0", 0), j_int(o, "c1", 0), clamp(j_int(o, "color", 1), 0, 9));
        }
        i = i + 1;
    }
    json.release(root);
    io_note = "loaded " + doc_path + " (%d shapes)" % (sh_count,);
}

# ---------------------------------------------------------------------------
# UI
# ---------------------------------------------------------------------------

def tools_w() : Int { return tools_panel_w; }
def insp_w() : Int { return insp_panel_w; }
def panel_gap() : Int { return 10; }

# the panels share the host width with the canvas (10px margins and gaps);
# a panel may grow until its edge touches the neighbouring panel's edge
def tools_w_max() : Int { return int_max(host_w - insp_panel_w - 40, 0); }
def insp_w_max() : Int { return int_max(host_w - tools_panel_w - 40, 0); }

def refit_panels() : Unit {
    var room : Int = int_max(host_w - 40, 0);
    var total : Int = tools_panel_w + insp_panel_w;
    if (room < total and 0 < total) {
        tools_panel_w = tools_panel_w * room / total;
        insp_panel_w = insp_panel_w * room / total;
    }
}
def canvas_x() : Int { return 10 + tools_w() + 10; }
def canvas_w() : Int { return int_max(host_w - canvas_x() - insp_w() - 20, 0); }
def insp_x() : Int { return int_max(host_w - insp_w() - 10, canvas_x() + canvas_w() + 10); }

def tool_name(id : Int) : String {
    if (id == tool_select()) { return "select"; }
    if (id == tool_matrix()) { return "matrix"; }
    if (id == tool_arrow()) { return "arrow"; }
    if (id == tool_text()) { return "text"; }
    if (id == tool_line()) { return "line"; }
    return "rect";
}

def kind_name(kind : Int) : String {
    if (kind == kind_matrix()) { return "matrix"; }
    if (kind == kind_arrow()) { return "arrow"; }
    if (kind == kind_text()) { return "text"; }
    if (kind == kind_line()) { return "line"; }
    return "rect";
}

def shape_list_label(index : Int) : String {
    var kind : Int = sh_kind[index];
    if (kind == kind_matrix()) {
        return "%d: %s (%d×%d)" % (sh_uid[index], sh_label[index], sh_rows[index], sh_cols[index]);
    }
    if (kind == kind_arrow()) {
        return "%d: arrow" % (sh_uid[index],);
    }
    if (kind == kind_line()) {
        return "%d: line" % (sh_uid[index],);
    }
    if (kind == kind_text()) {
        return "%d: \"%s\"" % (sh_uid[index], sh_label[index]);
    }
    return "%d: rect" % (sh_uid[index],);
}

def palette_row(title : String, current : Int) : Int {
    imgui.text_small(title);
    var result : Int = current;
    var i : Int = 0;
    while (i < 5) {
        if (imgui.radio_button(palette_names[i], current == i)) {
            result = i;
        }
        imgui.same_line();
        i = i + 1;
    }
    i = 5;
    while (i < palette_count()) {
        if (imgui.radio_button(palette_names[i], current == i)) {
            result = i;
        }
        if (i < palette_count() - 1) {
            imgui.same_line();
        }
        i = i + 1;
    }
    return result;
}

# ---------------------------------------------------------------------------
# draggable dividers between the side panels and the canvas
# ---------------------------------------------------------------------------

def over_left_divider() : Bool {
    var mx : Int = imgui.mouse_position_x();
    var my : Int = imgui.mouse_position_y();
    return 10 <= my and my < host_h - 10
        and 10 + tools_w() <= mx and mx < canvas_x();
}

def over_right_divider() : Bool {
    var mx : Int = imgui.mouse_position_x();
    var my : Int = imgui.mouse_position_y();
    return 10 <= my and my < host_h - 10
        and canvas_x() + canvas_w() <= mx and mx < insp_x();
}

def build_dividers() : Unit {
    var over_left : Bool = over_left_divider();
    var over_right : Bool = over_right_divider();
    if (over_left and imgui.is_mouse_pressed()) {
        drag_divider = 1;
        divider_x0 = imgui.mouse_position_x();
        divider_tools0 = tools_panel_w;
    }
    if (over_right and imgui.is_mouse_pressed()) {
        drag_divider = 2;
        divider_x0 = imgui.mouse_position_x();
        divider_insp0 = insp_panel_w;
    }
    if (drag_divider != 0) {
        if (imgui.is_mouse_down()) {
            var dx : Int = imgui.mouse_position_x() - divider_x0;
            if (drag_divider == 1) {
                var high : Int = tools_w_max();
                tools_panel_w = clamp(divider_tools0 + dx, int_min(180, high), high);
            } else {
                var high2 : Int = insp_w_max();
                insp_panel_w = clamp(divider_insp0 - dx, int_min(220, high2), high2);
            }
        } else {
            drag_divider = 0;
        }
    }
    # SDL_SYSTEM_CURSOR_EW_RESIZE while over a divider or dragging one
    if (over_left or over_right or drag_divider != 0) {
        imgui.set_cursor(5);
    } else {
        imgui.set_cursor(0 - 1);
    }
}

def build_hl_editor() : Unit {
    imgui.text_small("highlights");
    he_r0 = imgui.input_int("r0", he_r0, 1, 0, 63);
    imgui.same_line();
    he_r1 = imgui.input_int("r1", he_r1, 1, 0, 63);
    he_c0 = imgui.input_int("c0", he_c0, 1, 0, 63);
    imgui.same_line();
    he_c1 = imgui.input_int("c1", he_c1, 1, 0, 63);
    he_color = palette_row("hl color", he_color);
    if (imgui.button("add highlight")) {
        add_hl(sh_uid[selected], he_r0, he_r1, he_c0, he_c1, he_color);
    }
    var owner : Int = sh_uid[selected];
    if (imgui.begin_child("hl list", insp_w() - 20, 130)) {
        var i : Int = 0;
        while (i < hl_count) {
            if (hl_owner[i] == owner) {
                imgui.text_small("r%d-%d c%d-%d %s"
                    % (hl_r0[i], hl_r1[i], hl_c0[i], hl_c1[i], palette_names[hl_color[i]]));
                imgui.same_line();
                imgui.push_id(i);
                if (imgui.button("x")) {
                    remove_hl(i);
                }
                imgui.pop_id();
            }
            i = i + 1;
        }
    }
    imgui.end_child();
}

# flow helper: does one more item of this label width fit on the current
# row of the tools panel?
def tools_fits_more(next_label : String) : Bool {
    return imgui.item_x() + imgui.item_w() + imgui.text_width(next_label, 0) + 40
        <= 10 + tools_w() - 8;
}

def build_tools() : Unit {
    text_input_focused = false;
    if (imgui.begin_host_window("tools", 10, 10, tools_w(), host_h - 20)) {
        imgui.text("GPU matmul sketch");
        imgui.separator();
        # tool radios flow with the panel width
        var tid : Int = 0;
        while (tid < 6) {
            if (imgui.radio_button(tool_name(tid), tool == tid)) {
                tool = tid;
            }
            if (tid < 5 and tools_fits_more(tool_name(tid + 1))) {
                imgui.same_line();
            }
            tid = tid + 1;
        }
        snap_on = imgui.checkbox("snap to 5px", snap_on);
        imgui.separator();
        imgui.text_small("objects");
        if (imgui.begin_child("objects", int_max(tools_w() - 20, 40), 200)) {
            var i : Int = 0;
            while (i < sh_count) {
                if (imgui.selectable(shape_list_label(i), selected == i)) {
                    selected = i;
                    tool = tool_select();
                }
                i = i + 1;
            }
            if (sh_count == 0) {
                imgui.text_small("(empty)");
            }
        }
        imgui.end_child();
        imgui.separator();
        imgui.text_small("document");
        doc_path = imgui.input_text("path", doc_path, int_max(tools_w() - 60, 60));
        if (imgui.is_item_focused()) {
            text_input_focused = true;
        }
        if (imgui.button("save")) {
            save_doc();
        }
        if (tools_fits_more("load")) {
            imgui.same_line();
        }
        if (imgui.button("load")) {
            load_doc();
        }
        if (tools_fits_more("new")) {
            imgui.same_line();
        }
        if (imgui.button("new")) {
            clear_doc();
            io_note = "cleared";
        }
        if (imgui.button("export .mp")) {
            run_export();
        }
        if (tools_fits_more("sample")) {
            imgui.same_line();
        }
        if (imgui.button("sample")) {
            load_sample();
            io_note = "sample loaded";
        }
        imgui.text_small(io_note);
        # resize handle on the panel's right edge
        var strip : Color = color_cell_line;
        if (over_left_divider() or drag_divider == 1) {
            strip = color_handle;
        }
        imgui.draw_fill(10 + tools_w() - 5, 12, 3, host_h - 24, strip);
    }
    imgui.end_window();
}

def build_inspector() : Unit {
    if (imgui.begin_host_window("inspector", insp_x(), 10, insp_w(), host_h - 20)) {
        if (selected < 0) {
            imgui.text_small("nothing selected");
        } else {
            imgui.text("%s #%d" % (kind_name(sh_kind[selected]), sh_uid[selected]));
            imgui.separator();
            sh_x[selected] = imgui.input_int("x", sh_x[selected], 1, 0 - 4000, 4000);
            imgui.same_line();
            sh_y[selected] = imgui.input_int("y", sh_y[selected], 1, 0 - 4000, 4000);
            if (is_linear(sh_kind[selected])) {
                sh_w[selected] = imgui.input_int("dx", sh_w[selected], 1, 0 - 4000, 4000);
                imgui.same_line();
                sh_h[selected] = imgui.input_int("dy", sh_h[selected], 1, 0 - 4000, 4000);
            } else {
                if (sh_kind[selected] != kind_text()) {
                    sh_w[selected] = imgui.input_int("w", sh_w[selected], 1, 10, 4000);
                    imgui.same_line();
                    sh_h[selected] = imgui.input_int("h", sh_h[selected], 1, 10, 4000);
                }
            }
            if (sh_kind[selected] == kind_matrix()) {
                sh_rows[selected] = imgui.input_int("rows", sh_rows[selected], 1, 1, 64);
                imgui.same_line();
                sh_cols[selected] = imgui.input_int("cols", sh_cols[selected], 1, 1, 64);
                sh_label[selected] = imgui.input_text("label", sh_label[selected], insp_w() - 60);
                if (imgui.is_item_focused()) {
                    text_input_focused = true;
                }
                sh_fill[selected] = palette_row("base fill", sh_fill[selected]);
                imgui.separator();
                build_hl_editor();
                imgui.separator();
            }
            if (sh_kind[selected] == kind_text()) {
                sh_label[selected] = imgui.input_text("label", sh_label[selected], insp_w() - 60);
                if (imgui.is_item_focused()) {
                    text_input_focused = true;
                }
                sh_size[selected] = imgui.slider_int("size", sh_size[selected], 0, 48);
            }
            sh_ink[selected] = palette_row("ink", sh_ink[selected]);
            if (sh_kind[selected] != kind_text()) {
                if (imgui.checkbox("dashed", 0 < sh_dash[selected])) {
                    if (sh_dash[selected] == 0) {
                        sh_dash[selected] = 8;
                    }
                } else {
                    sh_dash[selected] = 0;
                }
            }
            imgui.separator();
            if (imgui.button("duplicate")) {
                duplicate_shape(selected);
            }
            imgui.same_line();
            if (imgui.button("to front")) {
                move_shape_front(selected);
            }
            imgui.same_line();
            if (imgui.button("delete")) {
                remove_shape(selected);
            }
        }
        # resize handle on the panel's left edge
        var strip : Color = color_cell_line;
        if (over_right_divider() or drag_divider == 2) {
            strip = color_handle;
        }
        imgui.draw_fill(insp_x() + 2, 12, 3, host_h - 24, strip);
    }
    imgui.end_window();
}

def build_canvas() : Unit {
    if (imgui.begin_host_window("board", canvas_x(), 10, canvas_w(), host_h - 20)) {
        var w : Int = int_max(canvas_w() - 20, 0);
        var h : Int = host_h - 100;
        var hovered : Bool = imgui.canvas("sheet", w, h);
        var cx : Int = imgui.item_x();
        var cy : Int = imgui.item_y();
        imgui.draw_fill(cx, cy, w, h, color_board);

        var i : Int = 0;
        while (i < sh_count) {
            draw_shape(i, cx, cy);
            i = i + 1;
        }
        if (0 <= selected and selected < sh_count) {
            draw_selection(selected, cx, cy);
        }
        draw_ghost(cx, cy);

        var mx : Int = imgui.mouse_position_x() - cx;
        var my : Int = imgui.mouse_position_y() - cy;
        if (hovered and imgui.is_mouse_pressed()) {
            on_press(mx, my);
        }
        if (drag_mode != 0) {
            if (imgui.is_mouse_down()) {
                on_drag(mx, my);
            } else {
                on_release(mx, my);
            }
        }

        var status : String = "tool: %s   shapes: %d" % (tool_name(tool), sh_count);
        if (0 <= selected and selected < sh_count) {
            status = status + "   sel: %s" % (shape_list_label(selected),);
        }
        imgui.text_small(status);
    }
    imgui.end_window();
}

def handle_key(key : Int) : Unit {
    if (key == event.key_escape()) {
        selected = 0 - 1;
    }
    if (key == 101) {
        run_export();
    }
    # SDLK_DELETE: drop the selected shape, unless a text field is editing
    # (Del then edits the text instead)
    if (key == 127 and 0 <= selected and not text_input_focused) {
        remove_shape(selected);
    }
}

# ---------------------------------------------------------------------------
# main loop
# ---------------------------------------------------------------------------

def main() : Unit {
    var auto_frames : Int = 0;
    var frames_text : String = process.environment("SKETCH_FRAMES");
    if (frames_text != "") {
        auto_frames = parse_int(frames_text);
    }
    var screenshot : String = process.environment("SKETCH_SCREENSHOT");
    var export_at_start : String = process.environment("SKETCH_EXPORT");
    var save_at_start : String = process.environment("SKETCH_SAVE");
    var load_at_start : String = process.environment("SKETCH_LOAD");
    var blank : String = process.environment("SKETCH_BLANK");

    if (load_at_start != "") {
        doc_path = load_at_start;
        load_doc();
    } else {
        if (blank == "") {
            load_sample();
        }
    }
    if (save_at_start != "") {
        doc_path = save_at_start;
        save_doc();
    }
    if (export_at_start != "") {
        mp_path = export_at_start;
        run_export();
    }

    display.init();
    var surface : display.Surface = display.set_mode_with_title("sketch - GPU matmul diagrams", host_w, host_h);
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
                host_w = int_max(ev.x, 700);
                host_h = int_max(ev.y, 400);
                refit_panels();
            }
            imgui.process_event(ev);
            ev = event.poll();
        }
        imgui.new_frame();
        build_tools();
        build_inspector();
        build_dividers();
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
        build_tools();
        build_inspector();
        build_dividers();
        build_canvas();
        draw.fill(surface, rgb(16, 18, 22));
        imgui.render(surface);
        display.flip(surface);
        sdl.save_screenshot(surface.renderer, screenshot);
    }
    imgui.shutdown();
    display.close(surface);
    display.quit();
    print("sketch: closed after %d frames (%d shapes)" % (frames, sh_count));
}

main();
