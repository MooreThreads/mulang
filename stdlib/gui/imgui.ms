module gui.imgui;

# Immediate-mode GUI in the Dear ImGui tradition, rewritten for Mulang on top
# of the ui.sdl backend. Every frame the application rebuilds its windows by
# calling widget functions; each call lays out, hit-tests against this frame's
# input snapshot and appends draw commands. Values flow through the caller
# (passed in, returned back), while interaction state persists here keyed by
# widget id. This is the tool-layer track; gui.render / gui.app remain the
# retained foundation the framework can grow into later.

import gui.event as event;
import std.fs as fs;
import std.hash as hash;
import std.math as math;
import std.hash_map as hash_map;
import std.string as str;
import ui.sdl as sdl;
from gui.color import Color, rgb, rgba;
from gui.display import Surface;
from std.list import Option, None, Some;

# ---------------------------------------------------------------------------
# theme and metrics
# ---------------------------------------------------------------------------

record Style {
    window_padding : Int,
    item_spacing : Int,
    frame_padding : Int,
    button_height : Int,
    title_height : Int,
    grab_width : Int,
    corner_radius : Int
}

record Palette {
    window_bg : Color,
    title_bg : Color,
    title_active : Color,
    border : Color,
    text : Color,
    text_dim : Color,
    button : Color,
    button_hover : Color,
    button_active : Color,
    slider_bg : Color,
    grab : Color,
    check : Color,
    separator : Color,
    plot_bg : Color,
    plot_line : Color
}

var style : Style = Style(
    window_padding = 10,
    item_spacing = 8,
    frame_padding = 10,
    button_height = 34,
    title_height = 30,
    grab_width = 14,
    corner_radius = 4
);

var colors : Palette = Palette(
    window_bg = rgb(27, 31, 38),
    title_bg = rgb(38, 49, 63),
    title_active = rgb(49, 63, 82),
    border = rgb(58, 66, 78),
    text = rgb(224, 230, 238),
    text_dim = rgb(140, 150, 163),
    button = rgb(46, 58, 74),
    button_hover = rgb(62, 78, 99),
    button_active = rgb(98, 169, 255),
    slider_bg = rgb(38, 44, 54),
    grab = rgb(98, 169, 255),
    check = rgb(120, 220, 130),
    separator = rgb(58, 66, 78),
    plot_bg = rgb(22, 26, 32),
    plot_line = rgb(98, 169, 255)
);

def int_max(a : Int, b : Int) : Int {
    if (b < a) {
        return a;
    }
    return b;
}

def int_min(a : Int, b : Int) : Int {
    if (a < b) {
        return a;
    }
    return b;
}

def clamp_int(value : Int, low : Int, high : Int) : Int {
    if (value < low) {
        return low;
    }
    if (high < value) {
        return high;
    }
    return value;
}

# popup layer: at most one popup and one modal by name; a modal also dims the
# background and blocks input to normal windows
var popup_name : String = "";
var popup_open_frame : Int = 0 - 1;
var modal_name : String = "";
var surface_w : Int = 800;
var surface_h : Int = 600;

# ---------------------------------------------------------------------------
# style stack
# ---------------------------------------------------------------------------

# push_style snapshots the current metrics and palette so a section can
# override colors or spacing locally; pop_style restores the last snapshot.
var style_stack : Array[Style] = new Array[Style](8, Style(
    window_padding = 0,
    item_spacing = 0,
    frame_padding = 0,
    button_height = 0,
    title_height = 0,
    grab_width = 0,
    corner_radius = 0
));
var palette_stack : Array[Palette] = new Array[Palette](8, Palette(
    window_bg = rgb(0, 0, 0),
    title_bg = rgb(0, 0, 0),
    title_active = rgb(0, 0, 0),
    border = rgb(0, 0, 0),
    text = rgb(0, 0, 0),
    text_dim = rgb(0, 0, 0),
    button = rgb(0, 0, 0),
    button_hover = rgb(0, 0, 0),
    button_active = rgb(0, 0, 0),
    slider_bg = rgb(0, 0, 0),
    grab = rgb(0, 0, 0),
    check = rgb(0, 0, 0),
    separator = rgb(0, 0, 0),
    plot_bg = rgb(0, 0, 0),
    plot_line = rgb(0, 0, 0)
));
var style_depth : Int = 0;

export def push_style() : Bool {
    if (style_stack.length() <= style_depth) {
        return false;
    }
    style_stack[style_depth] = style;
    palette_stack[style_depth] = colors;
    style_depth = style_depth + 1;
    return true;
}

export def pop_style() : Unit {
    if (0 < style_depth) {
        style_depth = style_depth - 1;
        style = style_stack[style_depth];
        colors = palette_stack[style_depth];
    }
}

export def style_depth_get() : Int {
    return style_depth;
}

# ---------------------------------------------------------------------------
# fonts
# ---------------------------------------------------------------------------

val font_candidates : Array[String] = [
    "/usr/share/fonts/truetype/dejavu/DejaVuSansMono.ttf",
    "/usr/share/fonts/truetype/tlwg/TlwgMono.ttf",
    "/usr/share/fonts/truetype/liberation/LiberationMono-Regular.ttf",
    "/usr/share/fonts/truetype/ubuntu/UbuntuMono-R.ttf"
];

var font_ready : Bool = false;
var font_normal : sdl.Font = sdl.Font(handle = 0);
var font_small : sdl.Font = sdl.Font(handle = 0);
var font_path : String = "";

def pick_font() : String {
    var i : Int = 0;
    while (i < font_candidates.length()) {
        if (fs.exists(font_candidates[i])) {
            return font_candidates[i];
        }
        i = i + 1;
    }
    return "";
}

# Loads fonts from the first available candidate; without a font, text renders
# through the built-in 5x7 bitmap fallback.
# Rebuild both fonts at new pixel sizes; text drawn afterwards scales.
# Without a loaded font path this is a no-op and the bitmap fallback stays.
export def reload_fonts(normal_px : Int, small_px : Int) : Unit {
    if (font_path == "") {
        return unit;
    }
    if (font_ready) {
        sdl.destroy_font(font_normal);
        sdl.destroy_font(font_small);
    }
    font_normal = sdl.load_font(font_path, normal_px);
    font_small = sdl.load_font(font_path, small_px);
    font_ready = true;
}

export def init(target : Surface) : Unit {
    surface_w = target.width;
    surface_h = target.height;
    sdl.enable_blend(target.renderer);
    font_ready = false;
    font_path = pick_font();
    reload_fonts(22, 18);
}

export def text_width(value : String, size : Int) : Int {
    if (font_ready) {
        if (size == 0) {
            return sdl.ttf_text_width(font_small, value);
        }
        return sdl.ttf_text_width(font_normal, value);
    }
    return str.length(value) * 12;
}

# ---------------------------------------------------------------------------
# input snapshot
# ---------------------------------------------------------------------------

var mouse_x : Int = 0;
var mouse_y : Int = 0;
var mouse_down : Bool = false;
var mouse_pressed : Bool = false;
var mouse_released : Bool = false;
var mouse_double : Bool = false;
var last_press_ms : Int = 0 - 100000;
var last_press_x : Int = 0;
var last_press_y : Int = 0;

def double_click_window_ms() : Int {
    return 400;
}

def double_click_radius_px() : Int {
    return 6;
}
var wheel_dy : Int = 0;
var wheel_dx : Int = 0;
var key_code : Int = 0;
var key_mods : Int = 0;
var typed_text : String = "";
var frame_index : Int = 0;
var prev_mouse_x : Int = 0;
var prev_mouse_y : Int = 0;

# Accumulated while the host loop polls events; consumed by new_frame.
var pending_x : Int = 0;
var pending_y : Int = 0;
var pending_down : Bool = false;
var pending_press : Bool = false;
var pending_release : Bool = false;
var pending_wheel : Int = 0;
var pending_wheel_x : Int = 0;
var pending_key : Int = 0;
var pending_mods : Int = 0;
var pending_text : String = "";

# Direct injection entry points; process_event uses them for real SDL events
# and unit tests can drive them without a display.
export def process_text(text : String) : Unit {
    pending_text = pending_text + text;
}

export def process_key(key : Int) : Unit {
    pending_key = key;
}

export def process_key_mods(mods : Int) : Unit {
    pending_mods = mods;
}

export def process_event(ev : sdl.Event) : Unit {
    if (event.is_mouse_move(ev)) {
        pending_x = ev.x;
        pending_y = ev.y;
    }
    if (event.is_mouse_down(ev)) {
        if (ev.button == 1) {
            pending_down = true;
            pending_press = true;
            pending_x = ev.x;
            pending_y = ev.y;
        }
    }
    if (event.is_mouse_up(ev)) {
        if (ev.button == 1) {
            pending_down = false;
            pending_release = true;
            pending_x = ev.x;
            pending_y = ev.y;
        }
    }
    if (event.is_mouse_wheel(ev)) {
        pending_wheel = pending_wheel + ev.y;
        pending_wheel_x = pending_wheel_x + ev.x;
    }
}

export def mouse_position_x() : Int { return mouse_x; }
export def mouse_position_y() : Int { return mouse_y; }
export def is_mouse_down() : Bool { return mouse_down; }
export def is_mouse_pressed() : Bool { return mouse_pressed; }
export def is_mouse_released() : Bool { return mouse_released; }
export def is_mouse_double_click() : Bool { return mouse_double; }

export def wheel_delta() : Int { return wheel_dy; }
export def wheel_delta_x() : Int { return wheel_dx; }
export def key_pressed() : Int { return key_code; }
export def key_modifiers() : Int { return key_mods; }

# SDL3 keymod masks: SHIFT = left|right, CTRL = left|right.
def mod_shift_mask() : Int {
    return 3;
}

def mod_ctrl_mask() : Int {
    return 192;
}

export def is_shift_down() : Bool {
    return (key_mods / 1) % 2 == 1 or (key_mods / 2) % 2 == 1;
}

export def is_ctrl_down() : Bool {
    return (key_mods / 64) % 2 == 1 or (key_mods / 128) % 2 == 1;
}
export def typed() : String { return typed_text; }

# ---------------------------------------------------------------------------
# widget identity and persistent storage
# ---------------------------------------------------------------------------

var id_stack : Array[Int] = new Array[Int](16);
var id_depth : Int = 0;

def id_seed() : Int {
    if (id_depth == 0) {
        return hash.seed();
    }
    return id_stack[id_depth - 1];
}

def make_id(label : String) : Int {
    return hash.combine(id_seed(), hash.hash_string(label));
}

export def push_id(id : Int) : Unit {
    if (id_depth < id_stack.length()) {
        id_stack[id_depth] = id;
        id_depth = id_depth + 1;
    }
}

export def pop_id() : Unit {
    if (0 < id_depth) {
        id_depth = id_depth - 1;
    }
}

def int_key_hash(key : Int) : Int {
    return hash.hash_int(key);
}

def int_key_eq(left : Int) : Int -> Bool {
    return $right : Int => left == right;
}

# Interaction state that survives across frames, addressed by id. The value
# itself always lives in the application; only widget internals persist.
var storage_bool : hash_map.HashMap[Int, Bool] = hash_map.create[Int, Bool](64);

def storage_get_bool(id : Int, fallback : Bool) : Bool {
    match hash_map.get[Int, Bool](storage_bool, id, int_key_hash, int_key_eq) {
        case Some { value } => return value;
        case None => return fallback;
    }
}

def storage_set_bool(id : Int, value : Bool) : Unit {
    hash_map.put[Int, Bool](storage_bool, id, value, int_key_hash, int_key_eq);
}

# The single widget currently owned by the pointer (press or drag).
var active_id : Int = 0;

# Active numeric drag: widget id, press position and value at press.
var drag_id : Int = 0;
var drag_x0 : Int = 0;
var drag_value0 : Int = 0;

# ---------------------------------------------------------------------------
# windows
# ---------------------------------------------------------------------------

record ImWindow {
    name : String,
    x : Int,
    y : Int,
    w : Int,
    h : Int,
    collapsed : Bool,
    moving : Bool,
    scroll_y : Int,
    scroll_x : Int,
    content_height : Int,
    content_width : Int,
    seen : Bool,
    popup_kind : Int
}

def empty_window() : ImWindow {
    return ImWindow(
        name = "",
        x = 40,
        y = 40,
        w = 320,
        h = 240,
        collapsed = false,
        moving = false,
        scroll_y = 0,
        scroll_x = 0,
        content_height = 0,
        content_width = 0,
        seen = false,
        popup_kind = 0
    );
}

def with_window(
    window : ImWindow,
    x : Int,
    y : Int,
    w : Int,
    h : Int,
    collapsed : Bool,
    moving : Bool,
    scroll_y : Int,
    scroll_x : Int,
    content_height : Int,
    content_width : Int,
    seen : Bool,
    popup_kind : Int
) : ImWindow {
    return ImWindow(
        name = window.name,
        x = x,
        y = y,
        w = w,
        h = h,
        collapsed = collapsed,
        moving = moving,
        scroll_y = scroll_y,
        scroll_x = scroll_x,
        content_height = content_height,
        content_width = content_width,
        seen = seen,
        popup_kind = popup_kind
    );
}

def shift_scroll(window : ImWindow, scroll_y : Int, scroll_x : Int) : ImWindow {
    return ImWindow(
        name = window.name,
        x = window.x,
        y = window.y,
        w = window.w,
        h = window.h,
        collapsed = window.collapsed,
        moving = window.moving,
        scroll_y = scroll_y,
        scroll_x = scroll_x,
        content_height = window.content_height,
        content_width = window.content_width,
        seen = window.seen,
        popup_kind = window.popup_kind
    );
}

var windows : Array[ImWindow] = new Array[ImWindow](16, empty_window());
var window_count : Int = 0;
# Draw order: indices into windows, last drawn on top.
var window_order : Array[Int] = new Array[Int](16);
var order_count : Int = 0;

var current_window : Int = -1;
var hover_window : Int = -1;


export def open_popup(name : String) : Unit {
    popup_name = name;
    popup_open_frame = frame_index;
}

export def close_popup() : Unit {
    popup_name = "";
}

export def open_modal(name : String) : Unit {
    modal_name = name;
}

export def close_modal() : Unit {
    modal_name = "";
}

export def is_modal_open() : Bool {
    return modal_name != "";
}

def find_window(name : String) : Int {
    var i : Int = 0;
    while (i < window_count) {
        if (windows[i].name == name) {
            return i;
        }
        i = i + 1;
    }
    return -1;
}

def bring_to_front(index : Int) : Unit {
    var pos : Int = -1;
    var i : Int = 0;
    while (i < order_count) {
        if (window_order[i] == index) {
            pos = i;
        }
        i = i + 1;
    }
    if (pos < 0 or pos == order_count - 1) {
        return unit;
    }
    i = pos;
    while (i < order_count - 1) {
        window_order[i] = window_order[i + 1];
        i = i + 1;
    }
    window_order[order_count - 1] = index;
}

def ensure_window(name : String, x : Int, y : Int, w : Int, h : Int, kind : Int) : Int {
    var index : Int = find_window(name);
    if (index < 0) {
        if (window_count == windows.length()) {
            return -1;
        }
        index = window_count;
        windows[index] = ImWindow(
            name = name,
            x = x,
            y = y,
            w = w,
            h = h,
            collapsed = false,
            moving = false,
            scroll_y = 0,
            scroll_x = 0,
            content_height = 0,
            content_width = 0,
            seen = true,
            popup_kind = kind
        );
        window_count = window_count + 1;
        if (order_count < window_order.length()) {
            window_order[order_count] = index;
            order_count = order_count + 1;
        }
    } else {
        windows[index] = with_window(
            windows[index],
            windows[index].x,
            windows[index].y,
            windows[index].w,
            windows[index].h,
            windows[index].collapsed,
            windows[index].moving,
            windows[index].scroll_y,
            windows[index].scroll_x,
            windows[index].content_height,
            windows[index].content_width,
            true,
            windows[index].popup_kind
        );
    }
    return index;
}

def window_content_top(index : Int) : Int {
    return windows[index].y + style.title_height + style.window_padding;
}

def window_content_bottom(index : Int) : Int {
    return windows[index].y + windows[index].h - style.window_padding;
}

def window_contains(index : Int, x : Int, y : Int) : Bool {
    var window : ImWindow = windows[index];
    if (x < window.x or window.x + window.w <= x) {
        return false;
    }
    if (y < window.y or window.y + window.h <= y) {
        return false;
    }
    return true;
}

def order_pos(index : Int) : Int {
    var i : Int = 0;
    while (i < order_count) {
        if (window_order[i] == index) {
            return i;
        }
        i = i + 1;
    }
    return 0 - 1;
}

# Topmost window under the pointer, scanning the draw order backwards.
def compute_hover_window() : Int {
    var i : Int = order_count - 1;
    while (i >= 0) {
        var index : Int = window_order[i];
        if (window_contains(index, mouse_x, mouse_y)) {
            return index;
        }
        i = i - 1;
    }
    return -1;
}

# ---------------------------------------------------------------------------
# layout cursor inside the current window
# ---------------------------------------------------------------------------

var cursor_x : Int = 0;
var cursor_y : Int = 0;
var line_min_y : Int = 0;
var same_line_pending : Bool = false;
var last_item_x : Int = 0;
var last_item_y : Int = 0;
var last_item_w : Int = 0;
var last_item_h : Int = 0;
var last_item_hovered : Bool = false;
var child_max_x : Int = 0;

def begin_item(width : Int, height : Int) : Unit {
    var x : Int = cursor_x;
    var y : Int = cursor_y;
    if (same_line_pending) {
        y = last_item_y;
        if (0 < last_item_w) {
            x = last_item_x + last_item_w + style.item_spacing;
        }
        same_line_pending = false;
    }
    line_min_y = int_max(line_min_y, y + height);
    last_item_x = x;
    last_item_y = y;
    last_item_w = width;
    last_item_h = height;
    last_item_hovered = false;
    if (child_max_x < x + width) {
        child_max_x = x + width;
    }
}

var table_cols : Int = 0;
var table_col : Int = 0;
var table_weights : Array[Int] = new Array[Int](16);
var table_row_top : Int = 0;
var table_row_max : Int = 0;
var table_origin_x : Int = 0;

def end_item_line() : Unit {
    cursor_y = line_min_y + style.item_spacing;
    line_min_y = cursor_y;
    if (0 <= table_col and table_col < table_cols) {
        table_row_max = int_max(table_row_max, cursor_y - table_row_top - style.item_spacing);
    }
}

def item_hoverable() : Bool {
    if (current_window < 0) {
        return false;
    }
    if (hover_window != current_window) {
        return false;
    }
    var hovered : Bool = last_item_x <= mouse_x and mouse_x < last_item_x + last_item_w
        and last_item_y <= mouse_y and mouse_y < last_item_y + last_item_h;
    last_item_hovered = hovered;
    return hovered;
}

export def is_item_hovered() : Bool { return last_item_hovered; }

# True on the frame the item just drawn was pressed twice in quick
# succession; query right after the widget call, like is_item_hovered.
export def is_item_double_clicked() : Bool {
    return mouse_double and last_item_hovered;
}

export def is_window_hovered() : Bool { return current_window >= 0 and hover_window == current_window; }

export def item_x() : Int { return last_item_x; }
export def item_y() : Int { return last_item_y; }
export def item_w() : Int { return last_item_w; }
export def item_h() : Int { return last_item_h; }

# ---------------------------------------------------------------------------
# child regions: independently clipped and scrolled sub-areas of a window
# ---------------------------------------------------------------------------

var child_active : Bool = false;
var child_x0 : Int = 0;
var child_y0 : Int = 0;
var child_w : Int = 0;
var child_h : Int = 0;
var child_scroll_x : Int = 0;
var child_scroll_y : Int = 0;
var child_content_w : Int = 0;
var child_content_h : Int = 0;
var child_saved_x : Int = 0;
var child_saved_y : Int = 0;
var child_saved_w : Int = 0;
var child_sb_drag_y : Bool = false;
var child_sb_grab : Int = 0;

def child_in_view(x : Int, y : Int) : Bool {
    return child_x0 <= x and x < child_x0 + child_w and child_y0 <= y and y < child_y0 + child_h;
}

def child_max_scroll_y() : Int {
    return int_max(child_content_h - child_h, 0);
}

def child_max_scroll_x() : Int {
    return int_max(child_content_w - child_w, 0);
}

# Tree node: toggles like a collapsing header but indents everything drawn
# afterwards; wrap the children in `if (tree_node(..)) { .. tree_pop(); }`.
# Each open level pushes the label id, so sibling subtrees with equal names
# keep separate state.
var tree_indent : Int = 0;

def tree_indent_px() : Int {
    return 20;
}

def window_inner_width() : Int {
    var base : Int = 100;
    if (current_window < 0) {
        base = 100;
    } else {
        if (child_active) {
            base = child_w - style.window_padding * 2;
        } else {
            base = windows[current_window].w - style.window_padding * 2;
        }
    }
    return int_max(base - tree_indent * tree_indent_px(), 16);
}

# A child consumes the wheel when the pointer is inside it, so the enclosing
# window must apply its own wheel only after children had their chance; the
# window does that in end_window through this flag.
# Deferred scroll requests: the item rect is measured when the call happens
# but the new offset is applied in end_child / end_window where the content
# extent is final and this frame's layout stays untouched.
var pending_child_scroll : Int = 0 - 1;
var pending_window_scroll : Int = 0 - 1;

# Per-id integer storage for the caret position.
var storage_int : hash_map.HashMap[Int, Int] = hash_map.create[Int, Int](32);

def storage_get_int(id : Int, fallback : Int) : Int {
    match hash_map.get[Int, Int](storage_int, id, int_key_hash, int_key_eq) {
        case Some { value } => return value;
        case None => return fallback;
    }
}

def storage_set_int(id : Int, value : Int) : Unit {
    hash_map.put[Int, Int](storage_int, id, value, int_key_hash, int_key_eq);
}

var wheel_taken : Bool = false;

# Keyboard focus chain: widgets register in layout order each frame; Tab and
# Shift+Tab (consumed in new_frame against the previous frame's table) move
# the focus, Enter activates, a click takes the focus directly.
var focus_id : Int = 0;
var focus_ids : Array[Int] = new Array[Int](128);
var focus_count : Int = 0;
var last_item_activated : Bool = false;
var last_item_focus : Bool = false;

export def is_item_activated() : Bool {
    return last_item_activated;
}

def mark_item_focus(id : Int) : Unit {
    last_item_focus = focus_id == id;
}

def register_focus(id : Int) : Unit {
    if (focus_count < focus_ids.length()) {
        focus_ids[focus_count] = id;
        focus_count = focus_count + 1;
    }
    mark_item_focus(id);
}

def take_focus_when_pressed(id : Int, hovered : Bool) : Unit {
    if (hovered and mouse_pressed) {
        focus_id = id;
    }
}

export def is_item_focused() : Bool {
    return last_item_focus;
}

# window scrollbar drag state (index of the window whose bar holds the pointer)
var win_sb_drag : Int = -1;
var win_sb_grab : Int = 0;
var win_sb_h_drag : Int = -1;
var win_sb_h_grab : Int = 0;

def win_view_h(window : ImWindow) : Int {
    if (window.collapsed) {
        return style.title_height;
    }
    return window.h;
}

def win_max_scroll_y(window : ImWindow) : Int {
    return int_max(window.content_height - (win_view_h(window) - style.title_height), 0);
}

def win_max_scroll_x(window : ImWindow) : Int {
    return int_max(window.content_width - (window.w - style.window_padding * 2), 0);
}

# ---------------------------------------------------------------------------
# draw commands (flat display list rendered per window in z order)
# ---------------------------------------------------------------------------

# cmd kinds: 1 = fill rect, 2 = rect outline, 3 = line, 4 = texture
var cmd_kind : Array[Int] = new Array[Int](2048);
var cmd_win : Array[Int] = new Array[Int](2048);
var cmd_x : Array[Int] = new Array[Int](2048);
var cmd_y : Array[Int] = new Array[Int](2048);
var cmd_w : Array[Int] = new Array[Int](2048);
var cmd_h : Array[Int] = new Array[Int](2048);
var cmd_r : Array[Int] = new Array[Int](2048);
var cmd_g : Array[Int] = new Array[Int](2048);
var cmd_b : Array[Int] = new Array[Int](2048);
var cmd_aux : Array[Int] = new Array[Int](2048);
var cmd_cx : Array[Int] = new Array[Int](2048);
var cmd_cy : Array[Int] = new Array[Int](2048);
var cmd_cw : Array[Int] = new Array[Int](2048);
var cmd_ch : Array[Int] = new Array[Int](2048);
var cmd_count : Int = 0;

var txt_win : Array[Int] = new Array[Int](512);
var txt_x : Array[Int] = new Array[Int](512);
var txt_y : Array[Int] = new Array[Int](512);
var txt_size : Array[Int] = new Array[Int](512);
var txt_r : Array[Int] = new Array[Int](512);
var txt_g : Array[Int] = new Array[Int](512);
var txt_b : Array[Int] = new Array[Int](512);
var txt_value : Array[String] = new Array[String](512, "");
var txt_cx : Array[Int] = new Array[Int](512);
var txt_cy : Array[Int] = new Array[Int](512);
var txt_cw : Array[Int] = new Array[Int](512);
var txt_ch : Array[Int] = new Array[Int](512);
var txt_count : Int = 0;

def push_cmd(kind : Int, x : Int, y : Int, w : Int, h : Int, color : Color) : Unit {
    if (cmd_count < cmd_kind.length()) {
        cmd_kind[cmd_count] = kind;
        cmd_win[cmd_count] = current_window;
        if (child_active) {
            cmd_cx[cmd_count] = child_x0;
            cmd_cy[cmd_count] = child_y0;
            cmd_cw[cmd_count] = child_w;
            cmd_ch[cmd_count] = child_h;
        } else {
            cmd_cx[cmd_count] = 0;
            cmd_cy[cmd_count] = 0;
            cmd_cw[cmd_count] = 0;
            cmd_ch[cmd_count] = 0;
        }
        cmd_x[cmd_count] = x;
        cmd_y[cmd_count] = y;
        cmd_w[cmd_count] = w;
        cmd_h[cmd_count] = h;
        cmd_r[cmd_count] = color.r;
        cmd_g[cmd_count] = color.g;
        cmd_b[cmd_count] = color.b;
        cmd_count = cmd_count + 1;
    }
}

def push_text(x : Int, y : Int, size : Int, color : Color, value : String) : Unit {
    if (txt_count < txt_value.length()) {
        txt_win[txt_count] = current_window;
        if (child_active) {
            txt_cx[txt_count] = child_x0;
            txt_cy[txt_count] = child_y0;
            txt_cw[txt_count] = child_w;
            txt_ch[txt_count] = child_h;
        } else {
            txt_cx[txt_count] = 0;
            txt_cy[txt_count] = 0;
            txt_cw[txt_count] = 0;
            txt_ch[txt_count] = 0;
        }
        txt_x[txt_count] = x;
        txt_y[txt_count] = y;
        txt_size[txt_count] = size;
        txt_r[txt_count] = color.r;
        txt_g[txt_count] = color.g;
        txt_b[txt_count] = color.b;
        txt_value[txt_count] = value;
        txt_count = txt_count + 1;
    }
}

def cmd_fill(x : Int, y : Int, w : Int, h : Int, color : Color) : Unit {
    push_cmd(1, x, y, w, h, color);
}

def cmd_outline(x : Int, y : Int, w : Int, h : Int, color : Color) : Unit {
    push_cmd(2, x, y, w, h, color);
}

def cmd_line(x1 : Int, y1 : Int, x2 : Int, y2 : Int, color : Color) : Unit {
    push_cmd(3, x1, y1, x2, y2, color);
}

# Rounded fill: center block plus per-row insets for the corner bands; a
# radius of zero degenerates to the plain rectangle.
def cmd_fill_rounded(x : Int, y : Int, w : Int, h : Int, color : Color) : Unit {
    var r : Int = style.corner_radius;
    if (r < 1 or w < r * 2 or h < r * 2) {
        cmd_fill(x, y, w, h, color);
        return unit;
    }
    cmd_fill(x, y + r, w, h - r * 2, color);
    var i : Int = 0;
    while (i < r) {
        var dy : Double = cvtDouble(r - 1 - i);
        var inset : Int = r - cvtInt(math.sqrt(cvtDouble(r * r) - dy * dy));
        if (inset < 0) {
            inset = 0;
        }
        cmd_fill(x + inset, y + i, w - inset * 2, 1, color);
        cmd_fill(x + inset, y + h - 1 - i, w - inset * 2, 1, color);
        i = i + 1;
    }
}

def channel_blend(base : Int, target : Int, t : Int) : Int {
    return base + (target - base) * t / 100;
}

def color_blend(base : Color, target : Color, t : Int) : Color {
    return rgb(channel_blend(base.r, target.r, t), channel_blend(base.g, target.g, t), channel_blend(base.b, target.b, t));
}

# Hover tint that ramps over 120ms from the moment the pointer enters the
# item, persisted per widget id; alpha blending is enabled since P0.
def hover_tint(id : Int, base : Color, target : Color) : Color {
    var key : Int = hash.combine(id, hash.hash_string("#hover"));
    var start : Int = storage_get_int(key, 0);
    if (last_item_hovered) {
        if (start == 0) {
            storage_set_int(key, sdl.ticks());
            return base;
        }
        var t : Int = (sdl.ticks() - start) * 100 / 120;
        if (100 < t) {
            t = 100;
        }
        if (t < 0) {
            t = 100;
        }
        return color_blend(base, target, t);
    }
    if (start != 0) {
        storage_set_int(key, 0);
    }
    return base;
}

def focus_ring(x : Int, y : Int, w : Int, h : Int) : Unit {
    cmd_outline(x - 2, y - 2, w + 4, h + 4, rgb(120, 220, 130));
}

var current_child_label : String = "";
var child_id_saved : Int = 0;

export def begin_child(label : String, width : Int, height : Int) : Bool {
    if (current_window < 0) {
        return false;
    }
    current_child_label = label;
    begin_item(width, height);
    child_x0 = last_item_x;
    child_y0 = last_item_y;
    child_w = width;
    child_h = height;
    child_saved_x = cursor_x;
    child_saved_y = cursor_y;
    child_saved_w = window_inner_width();
    var child_id : Int = make_id(label);
    child_id_saved = child_id;
    child_scroll_y = storage_get_int(child_id, 0);
    child_scroll_x = storage_get_int(hash.combine(child_id, hash.hash_string("#x")), 0);
    child_active = true;
    cursor_x = child_x0 + style.window_padding;
    cursor_y = child_y0 + style.window_padding;
    line_min_y = cursor_y;
    push_id(make_id(label));

    cmd_fill(child_x0, child_y0, width, height, colors.window_bg);
    cmd_outline(child_x0, child_y0, width, height, colors.border);

    # wheel routing and the child's own scrollbar interaction
    if (child_in_view(mouse_x, mouse_y) and hover_window == current_window) {
        var sb_x : Int = child_x0 + width - 10;
        var over_sb : Bool = child_max_scroll_y() > 0 and sb_x - 2 <= mouse_x;
        if (wheel_dy != 0 and not over_sb) {
            child_scroll_y = clamp_int(child_scroll_y - wheel_dy * 20, 0, child_max_scroll_y());
            wheel_taken = true;
        }
        if (wheel_dx != 0) {
            child_scroll_x = clamp_int(child_scroll_x + wheel_dx * 20, 0, child_max_scroll_x());
            wheel_taken = true;
        }
        if (mouse_pressed and over_sb) {
            var thumb_h : Int = int_max(child_h * child_h / int_max(child_content_h, 1), 20);
            var travel : Int = int_max(child_h - 4 - thumb_h, 1);
            var thumb_y : Int = child_y0 + 2 + travel * child_scroll_y / int_max(child_max_scroll_y(), 1);
            if (thumb_y <= mouse_y and mouse_y < thumb_y + thumb_h) {
                child_sb_drag_y = true;
                child_sb_grab = mouse_y - thumb_y;
            } else {
                child_scroll_y = clamp_int((mouse_y - thumb_h / 2 - child_y0 - 2) * child_max_scroll_y() / travel, 0, child_max_scroll_y());
                child_sb_drag_y = true;
                child_sb_grab = thumb_h / 2;
            }
        }
    }
    if (child_sb_drag_y) {
        if (mouse_down) {
            var thumb_h2 : Int = int_max(child_h * child_h / int_max(child_content_h, 1), 20);
            var travel2 : Int = int_max(child_h - 4 - thumb_h2, 1);
            child_scroll_y = clamp_int((mouse_y - child_sb_grab - child_y0 - 2) * child_max_scroll_y() / travel2, 0, child_max_scroll_y());
        } else {
            child_sb_drag_y = false;
        }
    }
    cursor_y = child_y0 + style.window_padding - child_scroll_y;
    cursor_x = child_x0 + style.window_padding - child_scroll_x;
    line_min_y = cursor_y;
    # the child's content extent starts from its own padding box
    child_content_w = style.window_padding * 2;
    child_content_h = style.window_padding * 2;
    child_max_x = cursor_x;
    return true;
}

export def end_child() : Unit {
    if (not child_active) {
        return unit;
    }
    child_content_h = int_max(cursor_y + style.window_padding - child_y0 - style.window_padding + child_scroll_y, child_content_h);
    child_content_w = int_max(child_max_x + style.window_padding - child_x0 + child_scroll_x, child_content_w);
    # scrollbars live inside the child clip
    if (0 < child_max_scroll_y()) {
        cmd_fill(child_x0 + child_w - 10, child_y0 + 2, 8, child_h - 4, colors.slider_bg);
        var thumb_h : Int = int_max(child_h * child_h / int_max(child_content_h, 1), 20);
        var travel : Int = int_max(child_h - 4 - thumb_h, 1);
        var thumb_y : Int = child_y0 + 2 + travel * child_scroll_y / int_max(child_max_scroll_y(), 1);
        cmd_fill(child_x0 + child_w - 9, thumb_y, 6, thumb_h, rgb(98, 169, 255));
    }
    if (0 < child_max_scroll_x()) {
        cmd_fill(child_x0 + 2, child_y0 + child_h - 10, child_w - 4, 8, colors.slider_bg);
        var thumb_w : Int = int_max(child_w * child_w / int_max(child_content_w, 1), 20);
        var travel_x : Int = int_max(child_w - 4 - thumb_w, 1);
        var thumb_x : Int = child_x0 + 2 + travel_x * child_scroll_x / int_max(child_max_scroll_x(), 1);
        cmd_fill(thumb_x, child_y0 + child_h - 9, thumb_w, 6, rgb(98, 169, 255));
    }
    # apply a deferred scroll_to_item request now that the extent is final
    if (0 <= pending_child_scroll) {
        child_scroll_y = clamp_int(pending_child_scroll, 0, child_max_scroll_y());
        pending_child_scroll = 0 - 1;
    }
    # persist the child scroll under its own id; the window scroll stays
    # dedicated to the window content so no double offset can occur
    storage_set_int(child_id_saved, child_scroll_y);
    storage_set_int(hash.combine(child_id_saved, hash.hash_string("#x")), child_scroll_x);
    pop_id();
    child_active = false;
    cursor_x = child_saved_x;
    cursor_y = child_saved_y + (child_h + style.item_spacing) - (line_min_y - child_saved_y - child_h - style.item_spacing) * 0;
    line_min_y = cursor_y;
    # keep the widest item for the window content width
    if (child_max_x < child_x0 + child_w) {
        child_max_x = child_x0 + child_w;
    }
    end_item_line();
}

export def tree_node(label : String) : Bool {
    var id : Int = make_id(label);
    var open : Bool = storage_get_bool(id, false);
    begin_item(int_max(text_width(label, 1) + 44, window_inner_width()), 26);
    var hovered : Bool = item_hoverable();
    if (hovered and mouse_pressed) {
        open = not open;
    }
    storage_set_bool(id, open);
    var x : Int = last_item_x;
    var y : Int = last_item_y;
    # direction triangle: right when closed, down when open
    if (open) {
        cmd_line(x, y + 6, x + 10, y + 6, colors.text);
        cmd_line(x, y + 6, x + 5, y + 13, colors.text);
        cmd_line(x + 10, y + 6, x + 5, y + 13, colors.text);
    } else {
        cmd_line(x, y + 4, x + 7, y + 10, colors.text);
        cmd_line(x, y + 4, x + 7, y - 2 + 4, colors.text);
        cmd_line(x + 7, y + 4, x + 7, y + 16, colors.text);
    }
    push_text(x + 24, y + 3, 1, colors.text, label);
    end_item_line();
    push_id(id);
    if (open) {
        tree_indent = tree_indent + 1;
        cursor_x = cursor_x + tree_indent_px();
    }
    return open;
}

export def tree_pop() : Unit {
    if (0 < tree_indent) {
        tree_indent = tree_indent - 1;
        cursor_x = cursor_x - tree_indent_px();
    }
    pop_id();
}

var list_saved_spacing : Int = 8;

# Bring the item just drawn into view: call right after the widget whose
# visibility matters (for example the freshly selected list row). Adjusts
# the child scroll when inside one, otherwise the window scroll.
export def scroll_to_item() : Unit {
    var top : Int = last_item_y;
    var bottom : Int = last_item_y + int_max(last_item_h, 1);
    if (child_active) {
        var view_top : Int = child_y0 + 4;
        var view_bottom : Int = child_y0 + child_h - 4;
        if (bottom < view_top) {
            pending_child_scroll = child_scroll_y - (view_top - bottom);
        } else {
            if (view_bottom < top) {
                pending_child_scroll = child_scroll_y + (top - view_bottom);
            }
        }
        return unit;
    }
    if (current_window < 0) {
        return unit;
    }
    var window : ImWindow = windows[current_window];
    var view_top_w : Int = window.y + style.title_height + 4;
    var view_bottom_w : Int = window.y + win_view_h(window) - 4;
    var sy : Int = window.scroll_y;
    if (bottom < view_top_w) {
        sy = sy - (view_top_w - bottom);
    } else {
        if (view_bottom_w < top) {
            sy = sy + (top - view_bottom_w);
        }
    }
    pending_window_scroll = sy;
}

# Stepping integer field: click or hold the minus / plus zones to change
# the value by step, clamped to low..high. Holding repeats every 120ms.
var step_repeat_id : Int = 0;
var step_repeat_dir : Int = 0;
var step_repeat_next : Int = 0;

def step_repeat_interval_ms() : Int {
    return 120;
}

export def input_int(label : String, value : Int, step : Int, low : Int, high : Int) : Int {
    var id : Int = make_id(label);
    var h : Int = style.button_height;
    var value_text : String = "%d" % (value,);
    var label_w : Int = text_width(label, 1);
    var value_w : Int = text_width(value_text, 1);
    var zone : Int = h - 8;
    var w : Int = label_w + value_w + zone * 2 + style.frame_padding * 4 + 16;
    begin_item(w, h);
    var hovered : Bool = item_hoverable();
    register_focus(id);
    take_focus_when_pressed(id, hovered);
    var result : Int = value;
    var minus_x : Int = last_item_x + w - zone * 2 - style.frame_padding;
    var plus_x : Int = last_item_x + w - zone - style.frame_padding;
    var on_minus : Bool = hovered and minus_x <= mouse_x and mouse_x < plus_x;
    var on_plus : Bool = hovered and plus_x <= mouse_x and mouse_x < last_item_x + w;
    if (mouse_pressed and (on_minus or on_plus)) {
        step_repeat_id = id;
        step_repeat_dir = 1;
        if (on_minus) {
            step_repeat_dir = 0 - 1;
        }
        step_repeat_next = sdl.ticks() + 400;
        result = clamp_int(value + step * step_repeat_dir, low, high);
    }
    if (step_repeat_id == id and mouse_down and step_repeat_dir != 0) {
        if (hovered and sdl.ticks() >= step_repeat_next) {
            step_repeat_next = sdl.ticks() + step_repeat_interval_ms();
            result = clamp_int(value + step * step_repeat_dir, low, high);
        }
    }
    if (mouse_released and step_repeat_id == id) {
        step_repeat_id = 0;
        step_repeat_dir = 0;
    }
    cmd_fill(last_item_x, last_item_y, w, h, colors.slider_bg);
    cmd_outline(last_item_x, last_item_y, w, h, colors.border);
    push_text(last_item_x + style.frame_padding, last_item_y + 5, 1, colors.text_dim, label);
    push_text(last_item_x + style.frame_padding + label_w + 12, last_item_y + 5, 1, colors.text, "%d" % (result,));
    var zone_fill : Color = colors.button;
    if (on_minus) {
        zone_fill = colors.button_hover;
    }
    cmd_fill(minus_x, last_item_y + 4, zone - 2, h - 8, zone_fill);
    cmd_fill(plus_x, last_item_y + 4, zone - 2, h - 8, zone_fill);
    # minus and plus glyphs
    var my : Int = last_item_y + h / 2;
    cmd_fill(minus_x + 5, my, zone - 12, 2, colors.text);
    cmd_fill(plus_x + 5, my, zone - 12, 2, colors.text);
    cmd_fill(plus_x + 5 + (zone - 12) / 2 - 1, my - (zone - 12) / 4, 2, (zone - 12) / 2, colors.text);
    if (focus_id == id) {
        focus_ring(last_item_x, last_item_y, w, h);
    }
    end_item_line();
    return result;
}

# Images draw at their native size; image_button adds hit testing and the
# focus chain on top.
export def image(tex : sdl.Texture) : Unit {
    begin_item(int_max(tex.w, 1), int_max(tex.h, 1));
    if (cmd_count < cmd_kind.length()) {
        cmd_kind[cmd_count] = 4;
        cmd_win[cmd_count] = current_window;
        cmd_x[cmd_count] = last_item_x;
        cmd_y[cmd_count] = last_item_y;
        cmd_w[cmd_count] = tex.w;
        cmd_h[cmd_count] = tex.h;
        cmd_aux[cmd_count] = tex.handle;
        if (child_active) {
            cmd_cx[cmd_count] = child_x0;
            cmd_cy[cmd_count] = child_y0;
            cmd_cw[cmd_count] = child_w;
            cmd_ch[cmd_count] = child_h;
        } else {
            cmd_cx[cmd_count] = 0;
            cmd_cy[cmd_count] = 0;
            cmd_cw[cmd_count] = 0;
            cmd_ch[cmd_count] = 0;
        }
        cmd_count = cmd_count + 1;
    }
    end_item_line();
}

export def image_button(label : String, tex : sdl.Texture) : Bool {
    var id : Int = make_id(label);
    begin_item(int_max(tex.w, 1), int_max(tex.h, 1));
    var hovered : Bool = item_hoverable();
    register_focus(id);
    take_focus_when_pressed(id, hovered);
    var clicked : Bool = false;
    if (hovered and mouse_released and last_item_hovered) {
        clicked = true;
    }
    if (focus_id == id and key_code == event.key_return()) {
        clicked = true;
    }
    if (cmd_count < cmd_kind.length()) {
        cmd_kind[cmd_count] = 4;
        cmd_win[cmd_count] = current_window;
        cmd_x[cmd_count] = last_item_x;
        cmd_y[cmd_count] = last_item_y;
        cmd_w[cmd_count] = tex.w;
        cmd_h[cmd_count] = tex.h;
        cmd_aux[cmd_count] = tex.handle;
        if (child_active) {
            cmd_cx[cmd_count] = child_x0;
            cmd_cy[cmd_count] = child_y0;
            cmd_cw[cmd_count] = child_w;
            cmd_ch[cmd_count] = child_h;
        } else {
            cmd_cx[cmd_count] = 0;
            cmd_cy[cmd_count] = 0;
            cmd_cw[cmd_count] = 0;
            cmd_ch[cmd_count] = 0;
        }
        cmd_count = cmd_count + 1;
    }
    if (hovered) {
        cmd_outline(last_item_x - 2, last_item_y - 2, tex.w + 4, tex.h + 4, colors.border);
    }
    if (focus_id == id) {
        focus_ring(last_item_x, last_item_y, tex.w, tex.h);
    }
    end_item_line();
    return clicked;
}

# Tab bar: draw tab_item calls between begin and end; the active tab's
# page is the one whose tab_item returned true. The selection persists per
# bar identity.
var tab_bar_id : Int = 0;
var tab_index : Int = 0;
var tab_first_id : Int = 0;
var tab_active : Int = 0;
var tab_row_top : Int = 0;

export def begin_tab_bar(label : String) : Bool {
    if (current_window < 0) {
        return false;
    }
    tab_bar_id = make_id(label);
    tab_active = storage_get_int(tab_bar_id, 0);
    tab_index = 0;
    tab_first_id = 0;
    tab_row_top = cursor_y;
    return true;
}

export def tab_item(label : String) : Bool {
    var index : Int = tab_index;
    tab_index = tab_index + 1;
    # tab identity is the label hash, stable across frames even when callers
    # draw a different subset of tabs; 0 means "not chosen yet" and selects
    # the first tab drawn
    var tab_id : Int = hash.combine(tab_bar_id, hash.hash_string(label));
    if (index == 0) {
        tab_first_id = tab_id;
    }
    var w : Int = text_width(label, 1) + style.frame_padding * 2 + 8;
    var h : Int = style.button_height - 4;
    begin_item(w, h);
    var hovered : Bool = item_hoverable();
    register_focus(tab_id);
    take_focus_when_pressed(tab_id, hovered);
    # the switch lands next frame: every tab_item of this frame answers
    # against the stored selection, so exactly one page draws per frame
    var selected : Bool = tab_id == tab_active or (tab_active == 0 and index == 0);
    if (hovered and mouse_pressed) {
        tab_active = tab_id;
    }
    if (focus_id == tab_id and key_code == event.key_return()) {
        tab_active = tab_id;
    }
    var fill : Color = colors.window_bg;
    if (selected) {
        fill = colors.title_active;
    } else {
        if (hovered) {
            fill = colors.button_hover;
        }
    }
    cmd_fill(last_item_x, last_item_y, w, h, fill);
    if (selected) {
        cmd_fill(last_item_x, last_item_y + h - 3, w, 3, colors.grab);
    } else {
        cmd_outline(last_item_x, last_item_y, w, h, colors.border);
    }
    push_text(last_item_x + style.frame_padding + 4, last_item_y + 3, 1, colors.text, label);
    if (focus_id == tab_id) {
        focus_ring(last_item_x, last_item_y, w, h);
    }
    end_item_line();
    cursor_y = tab_row_top;
    line_min_y = tab_row_top + h;
    same_line_pending = true;
    return selected;
}

export def end_tab_bar() : Unit {
    if (tab_active == 0) {
        tab_active = tab_first_id;
    }
    storage_set_int(tab_bar_id, tab_active);
    same_line_pending = false;
    cursor_y = tab_row_top + style.button_height + style.item_spacing;
    line_min_y = cursor_y;
}

# Multi-column layout: begin_table starts a grid over the current inner
# width, table_next_column moves to the next cell (wrapping to a new row
# after the last column), table_setup_column sets the next column weight.
# Row height is the tallest cell of the row.
export def begin_table(label : String, columns : Int) : Bool {
    if (current_window < 0 or columns < 1) {
        return false;
    }
    push_id(make_id(label));
    table_cols = columns;
    table_col = 0 - 1;
    var i : Int = 0;
    while (i < table_weights.length()) {
        table_weights[i] = 1;
        i = i + 1;
    }
    table_origin_x = cursor_x;
    table_row_top = cursor_y;
    table_row_max = 0;
    return true;
}

export def table_setup_column(weight : Int) : Unit {
    var next : Int = table_col + 1;
    if (0 <= next and next < table_cols and next < table_weights.length()) {
        if (0 < weight) {
            table_weights[next] = weight;
        }
    }
}

def table_weight_total() : Int {
    var total : Int = 0;
    var i : Int = 0;
    while (i < table_cols and i < table_weights.length()) {
        total = total + table_weights[i];
        i = i + 1;
    }
    if (total < 1) {
        return 1;
    }
    return total;
}

def table_column_x(col : Int) : Int {
    var inner : Int = window_inner_width();
    var total : Int = table_weight_total();
    var acc : Int = 0;
    var i : Int = 0;
    while (i < col and i < table_weights.length()) {
        acc = acc + table_weights[i];
        i = i + 1;
    }
    return table_origin_x + inner * acc / total;
}

export def table_next_column() : Bool {
    if (table_cols < 1) {
        return false;
    }
    table_col = table_col + 1;
    if (table_cols <= table_col) {
        # wrap to a new row sized by the tallest cell of the finished one
        table_col = 0;
        table_row_top = table_row_top + table_row_max + style.item_spacing;
        table_row_max = 0;
    }
    cursor_x = table_column_x(table_col);
    cursor_y = table_row_top;
    line_min_y = cursor_y;
    same_line_pending = false;
    last_item_x = cursor_x;
    last_item_y = cursor_y;
    last_item_w = 0;
    last_item_h = 0;
    return true;
}

# Call instead of drawing further cells when a row should end early.
export def table_end_row() : Unit {
    if (0 <= table_col) {
        table_col = table_cols;
        table_row_top = table_row_top + table_row_max + style.item_spacing;
        table_row_max = 0;
    }
}

export def end_table() : Unit {
    if (0 <= table_col and table_col < table_cols) {
        table_end_row();
    } else {
        if (table_row_max > 0) {
            table_row_top = table_row_top + table_row_max + style.item_spacing;
        }
    }
    cursor_x = table_origin_x;
    cursor_y = table_row_top;
    line_min_y = cursor_y;
    table_cols = 0;
    table_col = 0 - 1;
    pop_id();
}

# Radio button: a ring with a filled dot when active; returns true on the
# click frame so the caller can switch its group value.
export def radio_button(label : String, active : Bool) : Bool {
    var id : Int = make_id(label);
    var ring : Int = 18;
    var w : Int = ring + 8 + text_width(label, 1);
    begin_item(w, ring);
    var hovered : Bool = item_hoverable();
    register_focus(id);
    take_focus_when_pressed(id, hovered);
    var clicked : Bool = false;
    if (hovered and mouse_pressed) {
        clicked = true;
    }
    if (focus_id == id and key_code == event.key_return()) {
        clicked = true;
    }
    var cx : Int = last_item_x + ring / 2;
    var cy : Int = last_item_y + ring / 2;
    var r : Int = ring / 2 - 1;
    # ring as a 12-segment polygon
    var i : Int = 0;
    while (i < 12) {
        var a0 : Double = cvtDouble(i) * 3.14159265 / 6.0;
        var a1 : Double = cvtDouble(i + 1) * 3.14159265 / 6.0;
        cmd_line(cx + cvtInt(math.cos(a0) * cvtDouble(r)), cy + cvtInt(math.sin(a0) * cvtDouble(r)),
                 cx + cvtInt(math.cos(a1) * cvtDouble(r)), cy + cvtInt(math.sin(a1) * cvtDouble(r)),
                 colors.text);
        i = i + 1;
    }
    if (active) {
        # dot: plus-shaped block reads as round at this size
        cmd_fill(cx - 4, cy - 2, 8, 4, colors.check);
        cmd_fill(cx - 2, cy - 4, 4, 8, colors.check);
    }
    push_text(last_item_x + ring + 8, last_item_y + 1, 1, colors.text, label);
    if (focus_id == id) {
        focus_ring(last_item_x, last_item_y, w, ring);
    }
    end_item_line();
    return clicked;
}

# ListBox: a scrolled child with list-tight spacing; draw selectables
# between begin and end.
export def begin_listbox(label : String, width : Int, height : Int) : Bool {
    if (current_window < 0) {
        return false;
    }
    list_saved_spacing = style.item_spacing;
    style = Style(
        window_padding = style.window_padding,
        item_spacing = 2,
        frame_padding = style.frame_padding,
        button_height = style.button_height,
        title_height = style.title_height,
        grab_width = style.grab_width,
        corner_radius = style.corner_radius
    );
    return begin_child(label, width, height);
}

export def end_listbox() : Unit {
    end_child();
    style = Style(
        window_padding = style.window_padding,
        item_spacing = list_saved_spacing,
        frame_padding = style.frame_padding,
        button_height = style.button_height,
        title_height = style.title_height,
        grab_width = style.grab_width,
        corner_radius = style.corner_radius
    );
}


# ---------------------------------------------------------------------------
# frame lifecycle
# ---------------------------------------------------------------------------

def windows_kept(old_index : Int, remap : Array[Int], kept : Int) : Bool {
    if (old_index < 0 or remap.length() <= old_index) {
        return false;
    }
    return remap[old_index] < kept;
}

# Cursor shapes: 0 default, 1 text, 11 hand. Widgets request the hand on
# hover and input_text requests the text caret while active; render applies
# the request once per frame, manual overrides win.
var cursor_kind : Int = 0;
var cursor_applied : Int = 0;
var cursor_locked : Int = 0 - 1;

def cursor_default() : Int {
    return 0;
}

def cursor_text() : Int {
    return 1;
}

def cursor_hand() : Int {
    return 11;
}

def request_cursor(kind : Int) : Unit {
    if (cursor_kind == cursor_default()) {
        cursor_kind = kind;
    }
}

export def set_cursor(kind : Int) : Unit {
    cursor_locked = kind;
}

export def cursor_current() : Int {
    return cursor_kind;
}

def reset_layout_extent() : Unit {
    child_max_x = 0;
}

export def new_frame() : Unit {
    prev_mouse_x = mouse_x;
    prev_mouse_y = mouse_y;
    mouse_x = pending_x;
    mouse_y = pending_y;
    mouse_pressed = pending_press;
    mouse_released = pending_release;
    wheel_dy = pending_wheel;
    wheel_dx = pending_wheel_x;
    key_code = pending_key;
    if (pending_mods != 0) {
        key_mods = pending_mods;
    }
    typed_text = pending_text;
    if (pending_down) {
        mouse_down = true;
    }
    if (pending_release) {
        mouse_down = false;
    }
    mouse_double = false;
    if (mouse_pressed) {
        var now : Int = sdl.ticks();
        var near : Bool = (now - last_press_ms) <= double_click_window_ms()
            and int_max(mouse_x - last_press_x, last_press_x - mouse_x) <= double_click_radius_px()
            and int_max(mouse_y - last_press_y, last_press_y - mouse_y) <= double_click_radius_px();
        mouse_double = near;
        last_press_ms = now;
        last_press_x = mouse_x;
        last_press_y = mouse_y;
    }
    pending_press = false;
    pending_release = false;
    pending_wheel = 0;
    pending_wheel_x = 0;
    pending_key = 0;
    pending_mods = 0;
    pending_text = "";
    frame_index = frame_index + 1;

    cmd_count = 0;
    txt_count = 0;
    id_depth = 0;
    wheel_taken = false;
    cursor_kind = cursor_default();
    if (key_code == event.key_tab() and 0 < focus_count) {
        var idx : Int = 0 - 1;
        var i : Int = 0;
        while (i < focus_count) {
            if (focus_ids[i] == focus_id) {
                idx = i;
            }
            i = i + 1;
        }
        var step : Int = 1;
        if (is_shift_down()) {
            step = 0 - 1;
        }
        if (idx < 0) {
            idx = 0;
            if (step < 0) {
                idx = focus_count - 1;
            }
        } else {
            idx = (idx + step + focus_count) % focus_count;
        }
        focus_id = focus_ids[idx];
    }
    if (key_code == 27 and popup_name != "") {
        popup_name = "";
    }
    focus_count = 0;
    last_item_activated = false;
    if (not mouse_down) {
        win_sb_drag = -1;
        win_sb_h_drag = -1;
    }
    reset_layout_extent();
    # active_id must survive the release frame so widgets can turn a completed
    # press into a click; a fully idle frame clears any stale ownership.
    if (not mouse_down and not pending_down and not mouse_released) {
        active_id = 0;
        drag_id = 0;
    }

    # Drop windows that were not submitted last frame, preserving z order and
    # remapping the order table to the compacted indices.
    var remap : Array[Int] = new Array[Int](windows.length());
    var kept : Int = 0;
    var i : Int = 0;
    while (i < window_count) {
        if (windows[i].seen) {
            windows[kept] = with_window(
                windows[i],
                windows[i].x,
                windows[i].y,
                windows[i].w,
                windows[i].h,
                windows[i].collapsed,
                windows[i].moving,
                windows[i].scroll_y,
                windows[i].scroll_x,
                windows[i].content_height,
                windows[i].content_width,
                false,
                windows[i].popup_kind
            );
            remap[i] = kept;
            kept = kept + 1;
        }
        i = i + 1;
    }
    window_count = kept;
    var kept_order : Int = 0;
    i = 0;
    while (i < order_count) {
        var old_index : Int = window_order[i];
        if (old_index < window_count) {
            if (windows_kept(old_index, remap, kept)) {
                window_order[kept_order] = remap[old_index];
                kept_order = kept_order + 1;
            }
        }
        i = i + 1;
    }
    order_count = kept_order;

    hover_window = compute_hover_window();
    if (modal_name != "") {
        if (hover_window < 0 or windows[hover_window].popup_kind == 0) {
            hover_window = -1;
        }
        if (key_code == 27) {
            modal_name = "";
        }
    }
}

def outline(renderer : sdl.Renderer, x : Int, y : Int, w : Int, h : Int) : Unit {
    if (w < 2 or h < 2) {
        sdl.fill_rect(renderer, x, y, int_max(w, 1), int_max(h, 1));
        return unit;
    }
    sdl.fill_rect(renderer, x, y, w, 1);
    sdl.fill_rect(renderer, x, y + h - 1, w, 1);
    sdl.fill_rect(renderer, x, y + 1, 1, h - 2);
    sdl.fill_rect(renderer, x + w - 1, y + 1, 1, h - 2);
}

def effective_clip(wx : Int, wy : Int, ww : Int, wh : Int, cx : Int, cy : Int, cw : Int, ch : Int, out : Array[Int]) : Unit {
    var x0 : Int = wx;
    var y0 : Int = wy;
    var x1 : Int = wx + ww;
    var y1 : Int = wy + wh;
    if (0 < cw) {
        if (x0 < cx) { x0 = cx; }
        if (y0 < cy) { y0 = cy; }
        if (cx + cw < x1) { x1 = cx + cw; }
        if (cy + ch < y1) { y1 = cy + ch; }
    }
    if (x1 < x0) { x1 = x0; }
    if (y1 < y0) { y1 = y0; }
    out[0] = x0;
    out[1] = y0;
    out[2] = x1 - x0;
    out[3] = y1 - y0;
}

def draw_window_layer(renderer : sdl.Renderer, layer_popups : Bool) : Unit {
    var clip : Array[Int] = new Array[Int](4);
    var clip_set : Int = -1;
    var clip_key_x : Int = 0 - 1;
    var clip_key_y : Int = 0 - 1;
    var clip_key_w : Int = 0 - 1;
    var clip_key_h : Int = 0 - 1;
    var i : Int = 0;
    while (i < order_count) {
        var index : Int = window_order[i];
        var window : ImWindow = windows[index];
        if ((window.popup_kind == 0) == (not layer_popups)) {
            var clip_h : Int = window.h;
            if (window.collapsed) {
                clip_h = style.title_height;
            }
            sdl.set_clip_rect(renderer, window.x, window.y, window.w, clip_h);
            clip_key_x = 0 - 1;

            var c : Int = 0;
            while (c < cmd_count) {
                if (cmd_win[c] == index) {
                    effective_clip(window.x, window.y, window.w, clip_h, cmd_cx[c], cmd_cy[c], cmd_cw[c], cmd_ch[c], clip);
                    if (clip[0] != clip_key_x or clip[1] != clip_key_y or clip[2] != clip_key_w or clip[3] != clip_key_h) {
                        sdl.set_clip_rect(renderer, clip[0], clip[1], clip[2], clip[3]);
                        clip_key_x = clip[0];
                        clip_key_y = clip[1];
                        clip_key_w = clip[2];
                        clip_key_h = clip[3];
                    }
                    sdl.set_draw_color(renderer, cmd_r[c], cmd_g[c], cmd_b[c], 255);
                    if (cmd_kind[c] == 1) {
                        sdl.fill_rect(renderer, cmd_x[c], cmd_y[c], cmd_w[c], cmd_h[c]);
                    }
                    if (cmd_kind[c] == 2) {
                        outline(renderer, cmd_x[c], cmd_y[c], cmd_w[c], cmd_h[c]);
                    }
                    if (cmd_kind[c] == 3) {
                        sdl.draw_line(renderer, cmd_x[c], cmd_y[c], cmd_w[c], cmd_h[c]);
                    }
                    if (cmd_kind[c] == 4) {
                        sdl.draw_texture(renderer, sdl.Texture(handle = cmd_aux[c], w = cmd_w[c], h = cmd_h[c]), cmd_x[c], cmd_y[c]);
                    }
                }
                c = c + 1;
            }
            var t : Int = 0;
            while (t < txt_count) {
                if (txt_win[t] == index and txt_value[t] != "") {
                    effective_clip(window.x, window.y, window.w, clip_h, txt_cx[t], txt_cy[t], txt_cw[t], txt_ch[t], clip);
                    if (clip[0] != clip_key_x or clip[1] != clip_key_y or clip[2] != clip_key_w or clip[3] != clip_key_h) {
                        sdl.set_clip_rect(renderer, clip[0], clip[1], clip[2], clip[3]);
                        clip_key_x = clip[0];
                        clip_key_y = clip[1];
                        clip_key_w = clip[2];
                        clip_key_h = clip[3];
                    }
                    if (font_ready) {
                        sdl.set_draw_color(renderer, txt_r[t], txt_g[t], txt_b[t], 255);
                        if (txt_size[t] == 0) {
                            sdl.draw_ttf_text(renderer, font_small, txt_x[t], txt_y[t], txt_value[t]);
                        } else {
                            sdl.draw_ttf_text(renderer, font_normal, txt_x[t], txt_y[t], txt_value[t]);
                        }
                    } else {
                        sdl.set_draw_color(renderer, txt_r[t], txt_g[t], txt_b[t], 255);
                        sdl.draw_text(renderer, txt_x[t], txt_y[t], 2, txt_value[t]);
                    }
                }
                t = t + 1;
            }
        }
        i = i + 1;
    }
    sdl.clear_clip_rect(renderer);
}

export def render(target : Surface) : Unit {
    var renderer : sdl.Renderer = target.renderer;
    var wanted : Int = cursor_kind;
    if (0 <= cursor_locked) {
        wanted = cursor_locked;
    }
    if (wanted != cursor_applied) {
        sdl.set_system_cursor(wanted);
        cursor_applied = wanted;
    }
    draw_window_layer(renderer, false);
    if (modal_name != "") {
        sdl.set_draw_color(renderer, 0, 0, 0, 130);
        sdl.fill_rect(renderer, 0, 0, target.width, target.height);
    }
    draw_window_layer(renderer, true);
}

export def shutdown() : Unit {
    if (font_ready) {
        sdl.destroy_font(font_normal);
        sdl.destroy_font(font_small);
    }
    font_ready = false;
    window_count = 0;
    order_count = 0;
    cmd_count = 0;
    txt_count = 0;
    active_id = 0;
}

# ---------------------------------------------------------------------------
# windows
# ---------------------------------------------------------------------------


def begin_window_ex(name : String, x : Int, y : Int, w : Int, h : Int, host : Bool, kind : Int) : Bool {
    var index : Int = ensure_window(name, x, y, w, h, kind);
    if (index < 0) {
        current_window = -1;
        return false;
    }
    current_window = index;
    var window : ImWindow = windows[index];
    if (host or kind > 0) {
        window = with_window(window, x, y, w, h, false, false, window.scroll_y, window.scroll_x, window.content_height, window.content_width, true, kind);
        windows[index] = window;
    }
    push_id(hash.combine(hash.seed(), hash.hash_string(name)));

    # Claim hover for this window when the pointer is inside it and no window
    # above us in draw order has already claimed it. This keeps windows that
    # appear for the first time this frame interactive immediately. While a
    # modal is open only popup-layer windows may claim hover.
    if (kind == 0 and modal_name != "") {
        if (hover_window == index) {
            hover_window = -1;
        }
    } else {
        if (window_contains(index, mouse_x, mouse_y)) {
            if (hover_window < 0 or order_pos(hover_window) <= order_pos(index)) {
                if (kind > 0 or modal_name == "") {
                    hover_window = index;
                }
            }
        }
    }

    if (kind > 0) {
        # popup-family windows: no title bar, no drag, no collapse; scroll the
        # content like a window but draw a plain frame
        windows[index] = window;
        cursor_x = x + style.window_padding;
        cursor_y = y + style.title_height + style.window_padding - window.scroll_y;
        # popups keep a small top inset instead of a title bar
        cursor_y = y + style.window_padding - window.scroll_y;
        line_min_y = cursor_y;
        same_line_pending = false;
        last_item_w = 0;
        last_item_h = 0;
        last_item_x = cursor_x;
        last_item_y = cursor_y;
        cmd_fill(x, y, w, h, colors.window_bg);
        cmd_outline(x, y, w, h, colors.border);
        push_id(hash.combine(hash.seed(), hash.hash_string(name)));
        return true;
    }

    # a click anywhere in the window raises it
    if (mouse_pressed and window_contains(index, mouse_x, mouse_y)) {
        bring_to_front(index);
    }

    var marker_w : Int = style.title_height - 10;
    var marker_x : Int = window.x + window.w - style.window_padding - marker_w;
    var marker_y : Int = window.y + (style.title_height - marker_w) / 2;
    var over_title : Bool = (not host) and hover_window == index
        and window.x + style.window_padding <= mouse_x
        and mouse_x < marker_x - 4
        and window.y <= mouse_y
        and mouse_y < window.y + style.title_height;
    var over_marker : Bool = hover_window == index
        and marker_x <= mouse_x and mouse_x < marker_x + marker_w
        and marker_y <= mouse_y and mouse_y < marker_y + marker_w;

    var collapsed : Bool = window.collapsed;
    var moving : Bool = window.moving;
    var scroll_y : Int = window.scroll_y;
    var scroll_x : Int = window.scroll_x;
    var wx : Int = window.x;
    var wy : Int = window.y;

    if (mouse_pressed and over_marker) {
        collapsed = not collapsed;
    }
    if (mouse_pressed and over_title) {
        moving = true;
    }
    if (moving) {
        if (mouse_down) {
            wx = wx + mouse_x - prev_mouse_x;
            wy = wy + mouse_y - prev_mouse_y;
        } else {
            moving = false;
        }
    }
    if (wheel_dy != 0 and hover_window == index) {
        var view : Int = window_content_bottom(index) - window_content_top(index);
        var max_scroll : Int = window.content_height - view;
        if (max_scroll < 0) {
            max_scroll = 0;
        }
        scroll_y = clamp_int(scroll_y - wheel_dy * 20, 0, max_scroll);
    }

    windows[index] = with_window(window, wx, wy, window.w, window.h, collapsed, moving, scroll_y, scroll_x, window.content_height, window.content_width, true, window.popup_kind);

    cursor_x = wx + style.window_padding;
    cursor_y = window_content_top(index) - scroll_y;
    line_min_y = cursor_y;
    same_line_pending = false;
    last_item_w = 0;
    last_item_h = 0;
    last_item_x = cursor_x;
    last_item_y = cursor_y;

    var body_h : Int = window.h;
    if (collapsed) {
        body_h = style.title_height;
    }
    cmd_fill(wx, wy, window.w, body_h, colors.window_bg);
    var title_color : Color = colors.title_bg;
    if (hover_window == index) {
        title_color = colors.title_active;
    }
    cmd_fill(wx, wy, window.w, style.title_height, title_color);
    cmd_outline(wx, wy, window.w, body_h, colors.border);
    if (collapsed) {
        cmd_fill(marker_x, marker_y + marker_w / 3, marker_w, marker_w / 3, colors.text);
    } else {
        cmd_line(marker_x, marker_y + 2, marker_x + marker_w / 2, marker_y + marker_w - 2, colors.text);
        cmd_line(marker_x + marker_w / 2, marker_y + marker_w - 2, marker_x + marker_w, marker_y + 2, colors.text);
    }
    push_text(wx + style.window_padding, wy + 6, 1, colors.text, name);

    if (collapsed) {
        windows[index] = with_window(windows[index], wx, wy, window.w, window.h, true, false, scroll_y, scroll_x, 0, 0, true, window.popup_kind);
        pop_id();
        current_window = -1;
        return false;
    }
    return true;
}


# A host window re-applies the given bounds every frame so it can track the
# platform window; the user cannot drag or resize it inside imgui.
export def begin_host_window(name : String, x : Int, y : Int, w : Int, h : Int) : Bool {
    return begin_window_ex(name, x, y, w, h, true, 0);
}

export def begin_window(name : String, x : Int, y : Int, w : Int, h : Int) : Bool {
    return begin_window_ex(name, x, y, w, h, false, 0);
}

export def end_window() : Unit {
    if (current_window < 0) {
        return unit;
    }
    var index : Int = current_window;
    var window : ImWindow = windows[index];
    var content_bottom : Int = cursor_y - style.item_spacing + style.window_padding;
    var height : Int = int_max(content_bottom - (window.y + style.title_height), 0);
    var content_right : Int = child_max_x;
    if (content_right < cursor_x + style.window_padding) {
        content_right = cursor_x + style.window_padding;
    }
    var width : Int = int_max(content_right - window.x, 0);
    # window-level wheel applies only when no child consumed it this frame
    if (not wheel_taken and hover_window == index) {
        var sy : Int = window.scroll_y;
        var sx : Int = window.scroll_x;
        if (wheel_dy != 0) {
            sy = clamp_int(sy - wheel_dy * 20, 0, win_max_scroll_y(window));
        }
        if (wheel_dx != 0) {
            sx = clamp_int(sx + wheel_dx * 20, 0, win_max_scroll_x(window));
        }
        window = shift_scroll(window, sy, sx);
        windows[index] = window;
    }
    # scrollbars for overflowing window content, drawn above the content
    var max_sy : Int = win_max_scroll_y(window);
    var max_sx : Int = win_max_scroll_x(window);
    var view_y : Int = window.y + style.title_height;
    var view_h : Int = win_view_h(window) - style.title_height;
    var view_x : Int = window.x + style.window_padding;
    var view_w : Int = window.w - style.window_padding * 2;
    if (0 < max_sy) {
        var thumb_h : Int = int_max(view_h * view_h / int_max(window.content_height, 1), 20);
        var travel : Int = int_max(view_h - 4 - thumb_h, 1);
        var thumb_y : Int = view_y + 2 + travel * window.scroll_y / max_sy;
        var bar_x : Int = window.x + window.w - 10;
        if (hover_window == index and mouse_pressed and bar_x - 2 <= mouse_x and view_y <= mouse_y and mouse_y < view_y + view_h) {
            if (thumb_y <= mouse_y and mouse_y < thumb_y + thumb_h) {
                win_sb_drag = index;
                win_sb_grab = mouse_y - thumb_y;
            } else {
                window = shift_scroll(window, clamp_int((mouse_y - thumb_h / 2 - view_y - 2) * max_sy / travel, 0, max_sy), window.scroll_x);
                windows[index] = window;
                win_sb_drag = index;
                win_sb_grab = thumb_h / 2;
            }
        }
        if (win_sb_drag == index and mouse_down) {
            window = shift_scroll(window, clamp_int((mouse_y - win_sb_grab - view_y - 2) * max_sy / travel, 0, max_sy), window.scroll_x);
            windows[index] = window;
        }
        cmd_fill(bar_x, view_y + 2, 8, view_h - 4, colors.slider_bg);
        thumb_y = view_y + 2 + travel * window.scroll_y / max_sy;
        cmd_fill(bar_x + 1, thumb_y, 6, thumb_h, rgb(98, 169, 255));
    }
    if (0 < max_sx and 0 < view_h) {
        var thumb_w : Int = int_max(view_w * view_w / int_max(window.content_width, 1), 20);
        var travel_x : Int = int_max(view_w - 4 - thumb_w, 1);
        var thumb_x : Int = view_x + 2 + travel_x * window.scroll_x / max_sx;
        var bar_y : Int = window.y + window.h - 10;
        if (hover_window == index and mouse_pressed and view_x <= mouse_x and mouse_x < view_x + view_w and bar_y - 2 <= mouse_y) {
            if (thumb_x <= mouse_x and mouse_x < thumb_x + thumb_w) {
                win_sb_h_drag = index;
                win_sb_h_grab = mouse_x - thumb_x;
            } else {
                window = shift_scroll(window, window.scroll_y, clamp_int((mouse_x - thumb_w / 2 - view_x - 2) * max_sx / travel_x, 0, max_sx));
                windows[index] = window;
                win_sb_h_drag = index;
                win_sb_h_grab = thumb_w / 2;
            }
        }
        if (win_sb_h_drag == index and mouse_down) {
            window = shift_scroll(window, window.scroll_y, clamp_int((mouse_x - win_sb_h_grab - view_x - 2) * max_sx / travel_x, 0, max_sx));
            windows[index] = window;
        }
        cmd_fill(view_x + 2, bar_y, view_w - 4, 8, colors.slider_bg);
        thumb_x = view_x + 2 + travel_x * window.scroll_x / max_sx;
        cmd_fill(thumb_x, bar_y + 1, thumb_w, 6, rgb(98, 169, 255));
    }
    windows[index] = with_window(
        window,
        window.x,
        window.y,
        window.w,
        window.h,
        window.collapsed,
        window.moving,
        window.scroll_y,
        window.scroll_x,
        height,
        width,
        true,
        window.popup_kind
    );
    if (0 <= pending_window_scroll) {
        windows[index] = shift_scroll(windows[index], clamp_int(pending_window_scroll, 0, win_max_scroll_y(windows[index])), windows[index].scroll_x);
        pending_window_scroll = 0 - 1;
    }
    pop_id();
    current_window = -1;
}

# Anchored popup: shown while open_popup(name) is active, closes when a press
# lands outside it. Position and size come from the caller every frame.
export def begin_popup(name : String, x : Int, y : Int, w : Int, h : Int) : Bool {
    if (popup_name != name) {
        return false;
    }
    var index : Int = find_window(name);
    # ignore the press that opened the popup on its own first frame
    if (mouse_pressed and hover_window != index and popup_open_frame != frame_index) {
        popup_name = "";
        return false;
    }
    return begin_window_ex(name, x, y, w, h, true, 1);
}

export def end_popup() : Unit {
    end_window();
}

# Centered modal: dims the background, blocks input to normal windows and
# closes on Escape in addition to close_modal().
export def begin_modal(name : String, w : Int, h : Int) : Bool {
    if (modal_name != name) {
        return false;
    }
    return begin_window_ex(name, (surface_w - w) / 2, (surface_h - h) / 2, w, h, true, 2);
}

export def end_modal() : Unit {
    end_window();
}

# Tooltip: a popup anchored at the pointer that closes on click or once the
# pointer leaves its neighborhood.
export def begin_tooltip(name : String, w : Int, h : Int) : Bool {
    if (popup_name != name) {
        return false;
    }
    var tx : Int = mouse_x + 16;
    var ty : Int = mouse_y + 16;
    if (surface_w - w - 8 < tx) {
        tx = surface_w - w - 8;
    }
    if (surface_h - h - 8 < ty) {
        ty = surface_h - h - 8;
    }
    if (mouse_pressed) {
        popup_name = "";
        return false;
    }
    if (not (tx - 40 <= mouse_x and mouse_x < tx + w + 40 and ty - 40 <= mouse_y and mouse_y < ty + h + 40)) {
        popup_name = "";
        return false;
    }
    return begin_window_ex(name, tx, ty, w, h, true, 3);
}

export def end_tooltip() : Unit {
    end_window();
}

# Menu bar: draw menu_item / begin_menu calls between begin and end. Bar
# items lay out on one row; begin_menu opens a dropdown popup whose entries
# are menu_item calls until end_menu, and picking an entry closes it.
var menu_mode : Int = 0;
var menu_row_top : Int = 0;
var menu_open_id : Int = 0;
var menu_head_x : Int = 0;
var menu_head_y : Int = 0;

export def begin_menu_bar() : Bool {
    if (current_window < 0) {
        return false;
    }
    menu_mode = 1;
    menu_row_top = cursor_y;
    return true;
}

export def end_menu_bar() : Unit {
    same_line_pending = false;
    cursor_y = menu_row_top + style.button_height + style.item_spacing;
    line_min_y = cursor_y;
    menu_mode = 0;
}

def menu_item_layout(label : String, h : Int) : Int {
    var w : Int = text_width(label, 1) + style.frame_padding * 2;
    begin_item(w, h);
    return w;
}

# An action entry: on the bar it triggers on press, inside an open dropdown
# it triggers on press and closes the menu.
export def menu_item(label : String) : Bool {
    var id : Int = make_id(label);
    if (menu_mode == 2) {
        var w : Int = menu_item_layout(label, 28);
        var hovered : Bool = item_hoverable();
        var clicked : Bool = false;
        if (hovered and mouse_pressed) {
            clicked = true;
            close_popup();
            menu_open_id = 0;
        }
        if (hovered) {
            cmd_fill(last_item_x, last_item_y, w, 28, colors.button_hover);
        }
        push_text(last_item_x + style.frame_padding, last_item_y + 3, 1, colors.text, label);
        end_item_line();
        return clicked;
    }
    var wb : Int = menu_item_layout(label, style.button_height);
    var hovered_bar : Bool = item_hoverable();
    register_focus(id);
    take_focus_when_pressed(id, hovered_bar);
    var clicked_bar : Bool = false;
    if (hovered_bar and mouse_pressed) {
        clicked_bar = true;
    }
    if (focus_id == id and key_code == event.key_return()) {
        clicked_bar = true;
    }
    var fill : Color = colors.title_bg;
    if (hovered_bar) {
        fill = colors.button_hover;
    }
    cmd_fill(last_item_x, last_item_y, wb, style.button_height, fill);
    push_text(last_item_x + style.frame_padding, last_item_y + 5, 1, colors.text, label);
    if (focus_id == id) {
        focus_ring(last_item_x, last_item_y, wb, style.button_height);
    }
    end_item_line();
    cursor_y = menu_row_top;
    line_min_y = menu_row_top + style.button_height;
    same_line_pending = true;
    return clicked_bar;
}

# A submenu entry: on the bar it opens a dropdown popup anchored below; the
# caller draws menu_item (or nested begin_menu) calls until end_menu.
export def begin_menu(label : String) : Bool {
    var id : Int = make_id(label);
    if (menu_mode == 2) {
        # nested submenu inside a dropdown: v1 renders as an entry that
        # returns false; callers should keep menus flat for now
        var wn : Int = menu_item_layout(label, 28);
        push_text(last_item_x + style.frame_padding, last_item_y + 3, 1, colors.text_dim, label + " >");
        end_item_line();
        return false;
    }
    var wb : Int = menu_item_layout(label, style.button_height);
    var hovered : Bool = item_hoverable();
    register_focus(id);
    take_focus_when_pressed(id, hovered);
    if (hovered and mouse_pressed) {
        if (menu_open_id == id) {
            menu_open_id = 0;
            close_popup();
        } else {
            menu_open_id = id;
            open_popup(label + "#menu");
        }
    }
    var fill : Color = colors.title_bg;
    if (hovered or menu_open_id == id) {
        fill = colors.button_hover;
    }
    cmd_fill(last_item_x, last_item_y, wb, style.button_height, fill);
    push_text(last_item_x + style.frame_padding, last_item_y + 5, 1, colors.text, label);
    # small triangle marking the dropdown
    var ax : Int = last_item_x + wb - 14;
    var ay : Int = last_item_y + style.button_height / 2 - 3;
    cmd_line(ax, ay, ax + 8, ay, colors.text);
    cmd_line(ax, ay, ax + 4, ay + 6, colors.text);
    cmd_line(ax + 8, ay, ax + 4, ay + 6, colors.text);
    menu_head_x = last_item_x;
    menu_head_y = last_item_y;
    end_item_line();
    cursor_y = menu_row_top;
    line_min_y = menu_row_top + style.button_height;
    same_line_pending = true;
    if (menu_open_id == id) {
        var open : Bool = begin_popup(label + "#menu", menu_head_x, menu_head_y + style.button_height, 240, 160);
        if (not open) {
            menu_open_id = 0;
            return false;
        }
        menu_mode = 2;
        return true;
    }
    return false;
}

export def end_menu() : Unit {
    menu_mode = 1;
    end_popup();
}

# Combobox: the header draws like a button and the dropdown is a popup
# holding a scrolled list; draw selectables between begin and end and call
# close_combobox after a choice.
var combo_open_id : Int = 0;
var combo_head_x : Int = 0;
var combo_head_y : Int = 0;
var combo_head_w : Int = 0;

export def close_combobox() : Unit {
    combo_open_id = 0;
    close_popup();
}

export def begin_combobox(label : String, current : String, width : Int, list_height : Int) : Bool {
    var id : Int = make_id(label);
    var h : Int = style.button_height;
    begin_item(width, h);
    var hovered : Bool = item_hoverable();
    register_focus(id);
    take_focus_when_pressed(id, hovered);
    if ((hovered and mouse_pressed) or (focus_id == id and key_code == event.key_return() and combo_open_id != id)) {
        if (hovered and mouse_pressed and combo_open_id == id) {
            combo_open_id = 0;
            close_popup();
        } else {
            combo_open_id = id;
            open_popup(label + "#combo");
        }
    }
    if (focus_id == id and key_code == event.key_return() and combo_open_id == id and not hovered) {
        combo_open_id = 0;
        close_popup();
    }
    var fill : Color = colors.button;
    if (hovered) {
        fill = colors.button_hover;
    }
    if (combo_open_id == id) {
        fill = colors.button_active;
    }
    cmd_fill(last_item_x, last_item_y, width, h, fill);
    cmd_outline(last_item_x, last_item_y, width, h, colors.border);
    var label_w : Int = text_width(label, 1);
    push_text(last_item_x + style.frame_padding, last_item_y + 5, 1, colors.text_dim, label);
    push_text(last_item_x + style.frame_padding + label_w + 12, last_item_y + 5, 1, colors.text, current);
    # small triangle marking the dropdown
    var ax : Int = last_item_x + width - 18;
    var ay : Int = last_item_y + h / 2 - 3;
    cmd_line(ax, ay, ax + 10, ay, colors.text);
    cmd_line(ax, ay, ax + 5, ay + 7, colors.text);
    cmd_line(ax + 10, ay, ax + 5, ay + 7, colors.text);
    combo_head_x = last_item_x;
    combo_head_y = last_item_y;
    combo_head_w = width;
    end_item_line();
    if (combo_open_id == id) {
        var open : Bool = begin_popup(label + "#combo", combo_head_x, combo_head_y + h, combo_head_w, list_height + 24);
        if (not open) {
            combo_open_id = 0;
            return false;
        }
        if (not begin_child(label + "#combo-list", combo_head_w - 20, list_height)) {
            end_popup();
            combo_open_id = 0;
            return false;
        }
        return true;
    }
    return false;
}

export def end_combobox() : Unit {
    end_child();
    end_popup();
}

# ---------------------------------------------------------------------------
# widgets
# ---------------------------------------------------------------------------

export def text(value : String) : Unit {
    begin_item(text_width(value, 1), 26);
    push_text(last_item_x, last_item_y, 1, colors.text, value);
    end_item_line();
}

export def text_small(value : String) : Unit {
    begin_item(text_width(value, 0), 22);
    push_text(last_item_x, last_item_y, 0, colors.text_dim, value);
    end_item_line();
}

export def separator() : Unit {
    begin_item(window_inner_width(), 1);
    cmd_fill(last_item_x, last_item_y + 5, window_inner_width(), 1, colors.separator);
    end_item_line();
}

export def same_line() : Unit {
    same_line_pending = true;
}

export def button(label : String) : Bool {
    var id : Int = make_id(label);
    var w : Int = text_width(label, 1) + style.frame_padding * 2;
    var h : Int = style.button_height;
    begin_item(w, h);
    var hovered : Bool = item_hoverable();
    register_focus(id);
    take_focus_when_pressed(id, hovered);
    if (hovered) {
        request_cursor(cursor_hand());
    }
    if (hovered and mouse_pressed) {
        active_id = id;
    }
    var held : Bool = active_id == id and mouse_down;
    var clicked : Bool = false;
    if (active_id == id and mouse_released) {
        if (hovered or last_item_hovered) {
            clicked = true;
        }
        active_id = 0;
    }
    if (focus_id == id and key_code == event.key_return()) {
        clicked = true;
    }

    var fill : Color = colors.button;
    if (hovered) {
        fill = colors.button_hover;
    }
    if (held) {
        fill = colors.button_active;
    }
    cmd_fill(last_item_x, last_item_y, w, h, fill);
    cmd_outline(last_item_x, last_item_y, w, h, colors.border);
    push_text(last_item_x + style.frame_padding, last_item_y + 5, 1, colors.text, label);
    end_item_line();
    return clicked;
}

export def checkbox(label : String, checked : Bool) : Bool {
    var id : Int = make_id(label);
    var box : Int = 22;
    var w : Int = box + 6 + text_width(label, 1);
    begin_item(w, box);
    var hovered : Bool = item_hoverable();
    register_focus(id);
    take_focus_when_pressed(id, hovered);
    var result : Bool = checked;
    if (hovered and mouse_pressed) {
        result = not checked;
    }
    if (focus_id == id and key_code == event.key_return()) {
        result = not checked;
    }
    var box_x : Int = last_item_x;
    var box_y : Int = last_item_y;
    cmd_fill(box_x, box_y, box, box, colors.slider_bg);
    cmd_outline(box_x, box_y, box, box, colors.border);
    if (result) {
        cmd_line(box_x + 3, box_y + box / 2, box_x + box / 2 - 1, box_y + box - 4, colors.check);
        cmd_line(box_x + box / 2 - 1, box_y + box - 4, box_x + box - 3, box_y + 4, colors.check);
    }
    push_text(box_x + box + 6, box_y + 2, 1, colors.text, label);
    if (focus_id == id) {
        focus_ring(box_x - 2, box_y - 2, box + 4, box + 4);
    }
    end_item_line();
    return result;
}

export def collapsing_header(label : String) : Bool {
    var id : Int = make_id(label);
    var open : Bool = storage_get_bool(id, true);
    var h : Int = 22;
    begin_item(int_max(text_width(label, 1) + 26, window_inner_width()), h);
    var hovered : Bool = item_hoverable();
    if (hovered and mouse_pressed) {
        open = not open;
        storage_set_bool(id, open);
    }
    var x : Int = last_item_x;
    var y : Int = last_item_y;
    if (open) {
        cmd_line(x, y + 3, x + 8, y + 11, colors.text);
        cmd_line(x + 8, y + 11, x + 16, y + 3, colors.text);
    } else {
        cmd_line(x, y + 3, x + 8, y + 11, colors.text);
        cmd_line(x, y + 11, x + 8, y + 19, colors.text);
    }
    push_text(x + 22, y + 3, 1, colors.text, label);
    end_item_line();
    return open;
}

def slider_layout(label : String, value_text : String) : Int {
    # returns the track x offset baseline; used by both sliders
    return last_item_x;
}

export def slider_int(label : String, value : Int, low : Int, high : Int) : Int {
    var id : Int = make_id(label);
    var w : Int = window_inner_width();
    begin_item(w, 46);
    var hovered : Bool = item_hoverable();
    register_focus(id);
    take_focus_when_pressed(id, hovered);
    if (hovered and mouse_pressed) {
        active_id = id;
    }
    var result : Int = value;
    if (active_id == id and mouse_down) {
        var usable : Int = int_max(w - style.grab_width, 1);
        var t : Int = clamp_int(mouse_x - last_item_x - style.grab_width / 2, 0, usable);
        result = low + t * (high - low) / usable;
    }
    if (active_id == id and mouse_released) {
        active_id = 0;
    }
    var x : Int = last_item_x;
    var y : Int = last_item_y;
    cmd_fill(x, y + 6, w, 8, colors.slider_bg);
    var span : Int = high - low;
    var grab_x : Int = x;
    if (0 < span) {
        grab_x = x + clamp_int((result - low) * (w - style.grab_width) / span, 0, w - style.grab_width);
    }
    cmd_fill(grab_x, y + 2, style.grab_width, 16, colors.grab);
    var value_text : String = "%d" % (result,);
    push_text(x, y + 32, 0, colors.text_dim, label);
    push_text(x + w - text_width(value_text, 0), y + 32, 0, colors.text, value_text);
    end_item_line();
    return result;
}

def mod100(value : Int) : Int {
    var m : Int = value % 100;
    if (m < 0) {
        m = m + 100;
    }
    return m;
}

# Compact inline numeric control: drag left/right to adjust within low..high.
# Fits a toolbar row where a full-width slider would not.
export def drag_int(label : String, value : Int, low : Int, high : Int) : Int {
    var id : Int = make_id(label);
    var value_text : String = "%d" % (value,);
    var track_w : Int = 56;
    var w : Int = text_width(label, 1) + track_w + text_width(value_text, 1) + style.frame_padding * 4;
    var h : Int = style.button_height;
    begin_item(w, h);
    var hovered : Bool = item_hoverable();
    register_focus(id);
    take_focus_when_pressed(id, hovered);
    if (hovered and mouse_pressed) {
        drag_id = id;
        drag_x0 = mouse_x;
        drag_value0 = value;
    }
    var result : Int = value;
    if (drag_id == id and mouse_down) {
        result = clamp_int(drag_value0 + (mouse_x - drag_x0) / 3, low, high);
    }
    if (drag_id == id and mouse_released) {
        drag_id = 0;
    }
    var fill : Color = colors.button;
    if (hovered) {
        fill = colors.button_hover;
    }
    if (drag_id == id) {
        fill = colors.button_active;
    }
    cmd_fill(last_item_x, last_item_y, w, h, fill);
    cmd_outline(last_item_x, last_item_y, w, h, colors.border);
    push_text(last_item_x + style.frame_padding, last_item_y + 6, 1, colors.text_dim, label);
    # mini slider track so the control reads as draggable
    var track_x : Int = last_item_x + style.frame_padding + text_width(label, 1) + 6;
    var track_y : Int = last_item_y + (h - 8) / 2;
    cmd_fill(track_x, track_y + 1, track_w, 6, rgb(20, 24, 30));
    cmd_outline(track_x, track_y + 1, track_w, 6, colors.border);
    var span : Int = int_max(high - low, 1);
    var frac : Int = clamp_int((result - low) * (track_w - 10) / span, 0, track_w - 10);
    cmd_fill(track_x + frac, track_y - 3, 10, 16, colors.grab);
    push_text(last_item_x + w - style.frame_padding - text_width(value_text, 1), last_item_y + 6, 1, colors.text, value_text);
    end_item_line();
    return result;
}

export def slider_double(label : String, value : Double, low : Double, high : Double) : Double {
    var id : Int = make_id(label);
    var w : Int = window_inner_width();
    begin_item(w, 46);
    var hovered : Bool = item_hoverable();
    register_focus(id);
    take_focus_when_pressed(id, hovered);
    if (hovered and mouse_pressed) {
        active_id = id;
    }
    var result : Double = value;
    if (active_id == id and mouse_down) {
        var usable : Int = int_max(w - style.grab_width, 1);
        var t : Int = clamp_int(mouse_x - last_item_x - style.grab_width / 2, 0, usable);
        result = low + cvtDouble(t) / cvtDouble(usable) * (high - low);
    }
    if (active_id == id and mouse_released) {
        active_id = 0;
    }
    var x : Int = last_item_x;
    var y : Int = last_item_y;
    cmd_fill(x, y + 6, w, 8, colors.slider_bg);
    var span : Double = high - low;
    var grab_x : Int = x;
    if (0.0 < span) {
        var frac : Double = (result - low) / span;
        if (frac < 0.0) {
            frac = 0.0;
        }
        if (1.0 < frac) {
            frac = 1.0;
        }
        grab_x = x + cvtInt(frac * cvtDouble(w - style.grab_width));
    }
    cmd_fill(grab_x, y + 2, style.grab_width, 16, colors.grab);
    var shown : Int = cvtInt(result * 100.0);
    var cents : Int = mod100(shown);
    var cents_text : String = "%d" % (cents,);
    if (cents < 10) {
        cents_text = "0" + cents_text;
    }
    var value_text : String = "%d.%s" % (shown / 100, cents_text);
    push_text(x, y + 32, 0, colors.text_dim, label);
    push_text(x + w - text_width(value_text, 0), y + 32, 0, colors.text, value_text);
    end_item_line();
    return result;
}

def hex_digit(value : Int) : String {
    var digits : String = "0123456789ABCDEF";
    var v : Int = value % 16;
    if (v < 0) {
        v = v + 16;
    }
    return str.substring(digits, v, 1);
}

def hex_byte(value : Int) : String {
    return hex_digit(value / 16) + hex_digit(value);
}

# Color editor: a swatch preview, one slider per channel with the grab
# tinted to that channel through the style stack, and a hex readout.
def palette_with_grab(grab : Color) : Palette {
    return Palette(
        window_bg = colors.window_bg,
        title_bg = colors.title_bg,
        title_active = colors.title_active,
        border = colors.border,
        text = colors.text,
        text_dim = colors.text_dim,
        button = colors.button,
        button_hover = colors.button_hover,
        button_active = colors.button_active,
        slider_bg = colors.slider_bg,
        grab = grab,
        check = colors.check,
        separator = colors.separator,
        plot_bg = colors.plot_bg,
        plot_line = colors.plot_line
    );
}

export def color_edit(label : String, value : Color) : Color {
    var r : Int = value.r;
    var g : Int = value.g;
    var b : Int = value.b;
    var a : Int = value.a;
    begin_item(window_inner_width(), 26);
    var swatch_w : Int = 84;
    cmd_fill(last_item_x, last_item_y, swatch_w, 26, rgba(r, g, b, a));
    cmd_outline(last_item_x, last_item_y, swatch_w, 26, colors.border);
    push_text(last_item_x + swatch_w + 10, last_item_y + 3, 1, colors.text, "#%s%s%s%s" % (hex_byte(a), hex_byte(r), hex_byte(g), hex_byte(b)));
    push_text(last_item_x + swatch_w + 10, last_item_y + 3, 1, rgb(0, 0, 0), "");
    end_item_line();
    push_style();
    colors = palette_with_grab(rgb(235, 87, 87));
    r = slider_int(label + " R", r, 0, 255);
    colors = palette_with_grab(rgb(120, 220, 130));
    g = slider_int(label + " G", g, 0, 255);
    colors = palette_with_grab(rgb(98, 169, 255));
    b = slider_int(label + " B", b, 0, 255);
    colors = palette_with_grab(rgb(200, 200, 210));
    a = slider_int(label + " A", a, 0, 255);
    pop_style();
    return rgba(r, g, b, a);
}

export def plot_lines(label : String, values : Array[Double], count : Int, height : Int) : Unit {
    var w : Int = window_inner_width();
    begin_item(w, height);
    var x : Int = last_item_x;
    var y : Int = last_item_y;
    cmd_fill(x, y, w, height, colors.plot_bg);
    cmd_outline(x, y, w, height, colors.border);
    if (1 < count and 1 < w) {
        var min_v : Double = values[0];
        var max_v : Double = values[0];
        var i : Int = 1;
        while (i < count) {
            if (values[i] < min_v) {
                min_v = values[i];
            }
            if (max_v < values[i]) {
                max_v = values[i];
            }
            i = i + 1;
        }
        var span : Double = max_v - min_v;
        if (span == 0.0) {
            span = 1.0;
        }
        i = 0;
        while (i + 1 < count) {
            var x0 : Int = x + i * (w - 2) / int_max(count - 1, 1);
            var x1 : Int = x + (i + 1) * (w - 2) / int_max(count - 1, 1);
            var y0 : Int = y + height - 3 - cvtInt((values[i] - min_v) / span * cvtDouble(height - 6));
            var y1 : Int = y + height - 3 - cvtInt((values[i + 1] - min_v) / span * cvtDouble(height - 6));
            cmd_line(x0, y0, x1, y1, colors.plot_line);
            i = i + 1;
        }
    }
    end_item_line();
    text_small(label);
}

# Full-width list row: highlighted when selected or hovered, returns true on
# the click frame. The backbone of menus, lists and file browsers.
export def selectable(label : String, selected : Bool) : Bool {
    var id : Int = make_id(label);
    var w : Int = window_inner_width();
    var h : Int = 28;
    begin_item(w, h);
    var hovered : Bool = item_hoverable();
    register_focus(id);
    take_focus_when_pressed(id, hovered);
    if (hovered) {
        request_cursor(cursor_hand());
    }
    var clicked : Bool = false;
    if (hovered and mouse_pressed) {
        clicked = true;
    }
    mark_item_focus(id);
    last_item_activated = focus_id == id and key_code == event.key_return();
    var fill : Color = colors.window_bg;
    if (selected) {
        fill = colors.button_active;
    } else {
        if (hovered) {
            fill = colors.button_hover;
        }
    }
    fill = hover_tint(id, fill, colors.button_hover);
    if (selected or hovered) {
        cmd_fill_rounded(last_item_x, last_item_y, w, h, fill);
    }
    push_text(last_item_x + style.frame_padding, last_item_y + 3, 1, colors.text, label);
    end_item_line();
    return clicked;
}

# ---------------------------------------------------------------------------
# custom canvas
# ---------------------------------------------------------------------------

# Lays out an empty interactive rectangle and reports whether the pointer is
# over it. Draw into it afterwards with the public draw_* commands using
# absolute window coordinates; the window clip keeps the output inside.
export def canvas(label : String, width : Int, height : Int) : Bool {
    begin_item(width, height);
    cmd_outline(last_item_x, last_item_y, width, height, colors.border);
    var hovered : Bool = item_hoverable();
    end_item_line();
    return hovered;
}

# Absolute-coordinate draw commands into the current window's command list.
export def draw_fill(x : Int, y : Int, w : Int, h : Int, color : Color) : Unit {
    cmd_fill(x, y, w, h, color);
}

export def draw_outline(x : Int, y : Int, w : Int, h : Int, color : Color) : Unit {
    cmd_outline(x, y, w, h, color);
}

export def draw_line(x1 : Int, y1 : Int, x2 : Int, y2 : Int, color : Color) : Unit {
    cmd_line(x1, y1, x2, y2, color);
}

export def draw_text(x : Int, y : Int, size : Int, color : Color, value : String) : Unit {
    push_text(x, y, size, color, value);
}

# Quadratic bezier sampled into line segments.
export def draw_bezier(x0 : Int, y0 : Int, cx : Int, cy : Int, x1 : Int, y1 : Int, segments : Int, color : Color) : Unit {
    var steps : Int = int_max(segments, 2);
    var i : Int = 0;
    var px : Int = x0;
    var py : Int = y0;
    while (i < steps) {
        var t1 : Double = cvtDouble(i + 1) / cvtDouble(steps);
        var t0 : Double = 1.0 - t1;
        var mx : Double = t0 * t0 * cvtDouble(x0) + 2.0 * t0 * t1 * cvtDouble(cx) + t1 * t1 * cvtDouble(x1);
        var my : Double = t0 * t0 * cvtDouble(y0) + 2.0 * t0 * t1 * cvtDouble(cy) + t1 * t1 * cvtDouble(y1);
        var nx : Int = cvtInt(mx);
        var ny : Int = cvtInt(my);
        draw_line(px, py, nx, ny, color);
        px = nx;
        py = ny;
        i = i + 1;
    }
}

# Softened stroke for diagonals: the core line plus two translucent offsets
# perpendicular to it; axis-aligned lines stay crisp single strokes.
export def draw_line_aa(x1 : Int, y1 : Int, x2 : Int, y2 : Int, color : Color) : Unit {
    if (x1 == x2 or y1 == y2) {
        draw_line(x1, y1, x2, y2, color);
        return unit;
    }
    draw_line(x1, y1, x2, y2, color);
    var dx : Int = x2 - x1;
    var dy : Int = y2 - y1;
    var len_sq : Double = cvtDouble(dx * dx + dy * dy);
    if (len_sq < 1.0) {
        return unit;
    }
    var len : Double = math.sqrt(len_sq);
    var ox : Int = cvtInt(cvtDouble(0 - dy) / len);
    var oy : Int = cvtInt(cvtDouble(dx) / len);
    var soft : Color = rgba(color.r, color.g, color.b, 80);
    draw_line(x1 + ox, y1 + oy, x2 + ox, y2 + oy, soft);
    draw_line(x1 - ox, y1 - oy, x2 - ox, y2 - oy, soft);
}

# Byte offset of the previous / next UTF-8 character boundary.
def utf8_prev(value : String, caret : Int) : Int {
    var i : Int = caret - 1;
    while (0 < i) {
        var code : Int = str.byte_at(value, i);
        if (code < 128 or 191 < code) {
            return i;
        }
        i = i - 1;
    }
    return 0;
}

def utf8_next(value : String, caret : Int) : Int {
    var total : Int = str.length(value);
    if (total <= caret) {
        return caret;
    }
    var i : Int = caret + 1;
    while (i < total) {
        var code : Int = str.byte_at(value, i);
        if (code < 128 or 191 < code) {
            return i;
        }
        i = i + 1;
    }
    return total;
}

# Single-line text field: click to place the caret, then type, Backspace,
# Delete, Left/Right and Home/End edit the value. Selection and IME
# composition need modifier events and are not part of this first version.
export def input_text(label : String, value : String, width : Int) : String {
    var id : Int = make_id(label);
    var h : Int = style.button_height;
    var w : Int = width;
    begin_item(w, h);
    var hovered : Bool = item_hoverable();
    register_focus(id);
    if (hovered and mouse_pressed) {
        active_id = id;
        focus_id = id;
        # place the caret at the clicked character
        var best : Int = str.length(value);
        var i : Int = 0;
        while (i <= str.length(value)) {
            if (last_item_x + 8 + text_width(str.substring(value, 0, i), 1) <= mouse_x) {
                best = i;
            }
            i = utf8_next(value, i);
            if (i == 0) {
                i = str.length(value) + 1;
            }
        }
        storage_set_int(id, best);
    }
    if (active_id == id and mouse_pressed and not hovered) {
        if (hover_window != current_window) {
            active_id = 0;
        }
    }
    var caret : Int = clamp_int(storage_get_int(id, str.length(value)), 0, str.length(value));
    var result : String = value;
    if (active_id == id) {
        request_cursor(cursor_text());
        caret = clamp_int(caret, 0, str.length(result));
        if (typed_text != "") {
            result = str.substring(result, 0, caret) + typed_text + str.substring(result, caret, str.length(result) - caret);
            caret = caret + str.length(typed_text);
        }
        if (key_code == 8 and 0 < caret) {
            var prev : Int = utf8_prev(result, caret);
            result = str.substring(result, 0, prev) + str.substring(result, caret, str.length(result) - caret);
            caret = prev;
        }
        if (key_code == 127 and caret < str.length(result)) {
            var nxt : Int = utf8_next(result, caret);
            result = str.substring(result, 0, caret) + str.substring(result, nxt, str.length(result) - nxt);
        }
        if (key_code == event.key_left()) {
            caret = utf8_prev(result, caret);
        }
        if (key_code == event.key_right()) {
            caret = utf8_next(result, caret);
        }
        if (key_code == event.key_home()) {
            caret = 0;
        }
        if (key_code == event.key_end()) {
            caret = str.length(result);
        }
        caret = clamp_int(caret, 0, str.length(result));
        storage_set_int(id, caret);
    }
    var fill : Color = colors.slider_bg;
    if (active_id == id) {
        fill = colors.button_hover;
    }
    cmd_fill(last_item_x, last_item_y, w, h, fill);
    cmd_outline(last_item_x, last_item_y, w, h, colors.border);
    push_text(last_item_x + 8, last_item_y + 5, 1, colors.text, result);
    if (active_id == id) {
        var caret_x : Int = last_item_x + 8 + text_width(str.substring(result, 0, caret), 1);
        cmd_fill(caret_x, last_item_y + 4, 2, h - 8, colors.grab);
    }
    push_text(last_item_x + w + 8, last_item_y + 5, 0, colors.text_dim, label);
    end_item_line();
    return result;
}

export def text_color(value : String, color : Color) : Unit {
    begin_item(text_width(value, 1), 18);
    push_text(last_item_x, last_item_y, 1, color, value);
    end_item_line();
}

export def progress(fraction : Double) : Unit {
    var w : Int = window_inner_width();
    begin_item(w, 18);
    cmd_fill(last_item_x, last_item_y, w, 18, colors.slider_bg);
    var frac : Double = fraction;
    if (frac < 0.0) {
        frac = 0.0;
    }
    if (1.0 < frac) {
        frac = 1.0;
    }
    cmd_fill(last_item_x, last_item_y, cvtInt(frac * cvtDouble(w)), 18, colors.grab);
    cmd_outline(last_item_x, last_item_y, w, 18, colors.border);
    end_item_line();
}
