# Register-allocation trace viewer for mtxas `mtxas-ra-trace-v1` JSON dumps,
# rebuilt on the gui.imgui immediate-mode layer. The window, transport
# controls and the step scrubber are plain imgui widgets; the timeline itself
# is a custom canvas drawn with imgui.draw_* commands. The trace path comes
# from the first program argument, $RA_TRACE, or the bundled sample.
# $RA_VIEWER_FRAMES exits after N frames, $RA_VIEWER_STEP sets the initial
# step and $RA_VIEWER_SCREENSHOT saves a PNG on exit (headless QA).

import gui.display as display;
import gui.event as event;
import gui.draw as draw;
import gui.imgui as imgui;
import std.fs as fs;
import std.json as json;
import std.process as process;
import std.string as str;
import std.time as std_time;
import ui.sdl as sdl;
from gui.color import Color, rgb;

# ---------------------------------------------------------------------------
# trace model
# ---------------------------------------------------------------------------

record RaBank {
    name : String,
    units : Int,
    first_reg : Int,
    reg_end : Int
}

record BankRows {
    base : Int,
    bucket : Int,
    count : Int
}

record RaInterval {
    vreg : Int,
    class_name : String,
    backend_class : String,
    starts : Array[Int],
    ends : Array[Int],
    range_count : Int
}

record RaAlloc {
    kind : String,
    label : String,
    bank : String,
    index : Int,
    width : Int,
    units : Int
}

record RaEvent {
    kind : String,
    position : Int,
    vreg : Int,
    has_alloc : Bool,
    alloc : RaAlloc,
    detail : String
}

record RaFunction {
    name : String,
    program_end : Int,
    error : String,
    banks : Array[RaBank],
    bank_count : Int,
    intervals : Array[RaInterval],
    interval_count : Int,
    vreg_index : Array[Int],
    events : Array[RaEvent],
    event_count : Int,
    rows : Array[BankRows],
    events_node : Int
}

record RaTrace {
    backend : String,
    functions : Array[RaFunction],
    function_count : Int
}

def no_alloc() : RaAlloc {
    return RaAlloc(kind = "", label = "", bank = "", index = 0, width = 0, units = 1);
}

def empty_interval() : RaInterval {
    return RaInterval(
        vreg = -1,
        class_name = "",
        backend_class = "",
        starts = new Array[Int](1),
        ends = new Array[Int](1),
        range_count = 0
    );
}

def empty_event() : RaEvent {
    return RaEvent(kind = "", position = -1, vreg = -1, has_alloc = false, alloc = no_alloc(), detail = "");
}

def empty_bank() : RaBank {
    return RaBank(name = "", units = 1, first_reg = 0, reg_end = 0);
}

def empty_rows() : BankRows {
    return BankRows(base = 0, bucket = 1, count = 1);
}

def empty_function() : RaFunction {
    return RaFunction(
        name = "",
        program_end = 1,
        error = "",
        banks = new Array[RaBank](1, empty_bank()),
        bank_count = 1,
        intervals = new Array[RaInterval](1, empty_interval()),
        interval_count = 0,
        vreg_index = new Array[Int](1),
        events = new Array[RaEvent](1, empty_event()),
        event_count = 1,
        rows = new Array[BankRows](1, empty_rows()),
        events_node = 0
    );
}

def int_min(a : Int, b : Int) : Int {
    if (a < b) { return a; }
    return b;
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

# ---------------------------------------------------------------------------
# json access helpers; every accessor guards the node kind because a mismatched
# std.json accessor raises a fatal VM error
# ---------------------------------------------------------------------------

var doc_handle : Int = 0;

def j_size(node : Int) : Int {
    if (node != 0) {
        var kind : String = json.kind(node);
        if (kind == "array" or kind == "object") {
            return json.size(node);
        }
    }
    return 0;
}

def j_str_field(node : Int, key : String, fallback : String) : String {
    var child : Int = json.get(node, key);
    if (child != 0) {
        if (json.kind(child) == "string") {
            return json.text(child);
        }
    }
    return fallback;
}

def j_int_field(node : Int, key : String, fallback : Int) : Int {
    var child : Int = json.get(node, key);
    if (child != 0) {
        var kind : String = json.kind(child);
        if (kind == "integer" or kind == "float") {
            return json.integer(child);
        }
    }
    return fallback;
}

def j_int_at(array_node : Int, index : Int) : Int {
    var child : Int = json.at(array_node, index);
    if (child != 0) {
        var kind : String = json.kind(child);
        if (kind == "integer" or kind == "float") {
            return json.integer(child);
        }
    }
    return 0;
}

def load_alloc(node : Int) : RaAlloc {
    var units : Int = j_int_field(node, "units_per_register", 1);
    if (units < 1) {
        units = 1;
    }
    return RaAlloc(
        kind = j_str_field(node, "kind", ""),
        label = j_str_field(node, "label", "?"),
        bank = j_str_field(node, "bank", ""),
        index = j_int_field(node, "index", 0),
        width = j_int_field(node, "width", 1),
        units = units
    );
}

def load_event(node : Int) : RaEvent {
    var vreg : Int = -1;
    var vreg_node : Int = json.get(node, "vreg");
    if (vreg_node != 0) {
        var kind : String = json.kind(vreg_node);
        if (kind == "integer" or kind == "float") {
            vreg = json.integer(vreg_node);
        }
    }
    var alloc : RaAlloc = no_alloc();
    var has_alloc : Bool = false;
    var alloc_node : Int = json.get(node, "allocation");
    if (alloc_node != 0) {
        if (json.kind(alloc_node) == "object") {
            alloc = load_alloc(alloc_node);
            has_alloc = true;
        }
    }
    return RaEvent(
        kind = j_str_field(node, "kind", "?"),
        position = j_int_field(node, "position", -1),
        vreg = vreg,
        has_alloc = has_alloc,
        alloc = alloc,
        detail = j_str_field(node, "detail", "")
    );
}

def bank_position(banks : Array[String], count : Int, name : String) : Int {
    var i : Int = 0;
    while (i < count) {
        if (banks[i] == name) {
            return i;
        }
        i = i + 1;
    }
    return -1;
}

# One row per physical register over the bank's full range so as many
# registers as possible stay visible; buckets compress huge banks (Local
# reserves 4096 units) and banks only seen in allocations fall back to the
# used span.
def compute_rows(events : Array[RaEvent], event_count : Int, bank : RaBank, max_rows : Int) : BankRows {
    var base : Int = 0;
    var span : Int = 1;
    if (0 < bank.reg_end) {
        base = bank.first_reg;
        span = bank.reg_end - bank.first_reg;
    } else {
        var min_reg : Int = -1;
        var max_reg : Int = -1;
        var i : Int = 0;
        while (i < event_count) {
            var e : RaEvent = events[i];
            if (e.has_alloc) {
                if (e.alloc.bank == bank.name) {
                    var reg : Int = e.alloc.index / e.alloc.units;
                    if (min_reg < 0) {
                        min_reg = reg;
                        max_reg = reg;
                    } else {
                        min_reg = int_min(min_reg, reg);
                        max_reg = int_max(max_reg, reg);
                    }
                }
            }
            i = i + 1;
        }
        if (min_reg < 0) {
            return BankRows(base = 0, bucket = 1, count = 1);
        }
        base = min_reg;
        span = max_reg - min_reg + 1;
    }
    if (span < 1) {
        span = 1;
    }
    var bucket : Int = (span + max_rows - 1) / max_rows;
    if (bucket < 1) {
        bucket = 1;
    }
    return BankRows(base = base, bucket = bucket, count = (span + bucket - 1) / bucket);
}

def load_function(node : Int) : RaFunction {
    var banks : Array[String] = new Array[String](24);
    var bank_units : Array[Int] = new Array[Int](24);
    var bank_first : Array[Int] = new Array[Int](24);
    var bank_end : Array[Int] = new Array[Int](24);
    var bank_count : Int = 0;

    var banks_node : Int = json.get(node, "banks");
    var raw_banks : Int = j_size(banks_node);
    var i : Int = 0;
    while (i < raw_banks and bank_count < 24) {
        var entry : Int = json.at(banks_node, i);
        if (entry != 0) {
            if (json.kind(entry) == "object") {
                var units : Int = j_int_field(entry, "units_per_register", 1);
                if (units < 1) {
                    units = 1;
                }
                banks[bank_count] = j_str_field(entry, "name", "?");
                bank_units[bank_count] = units;
                bank_first[bank_count] = j_int_field(entry, "first", 0) / units;
                bank_end[bank_count] = j_int_field(entry, "end", 0) / units;
                bank_count = bank_count + 1;
            }
        }
        i = i + 1;
    }

    var intervals_node : Int = json.get(node, "intervals");
    var interval_count : Int = j_size(intervals_node);
    var intervals : Array[RaInterval] = new Array[RaInterval](int_max(interval_count, 1), empty_interval());
    var max_vreg : Int = -1;
    i = 0;
    while (i < interval_count) {
        var entry : Int = json.at(intervals_node, i);
        var vreg : Int = -1;
        var class_name : String = "";
        var backend_class : String = "";
        var starts : Array[Int] = new Array[Int](1);
        var ends : Array[Int] = new Array[Int](1);
        var range_count : Int = 0;
        if (entry != 0) {
            vreg = j_int_field(entry, "vreg", -1);
            class_name = j_str_field(entry, "class", "");
            backend_class = j_str_field(entry, "backend_class", "");
            var ranges_node : Int = json.get(entry, "ranges");
            range_count = j_size(ranges_node);
            starts = new Array[Int](int_max(range_count, 1));
            ends = new Array[Int](int_max(range_count, 1));
            var k : Int = 0;
            while (k < range_count) {
                var pair : Int = json.at(ranges_node, k);
                if (pair != 0) {
                    starts[k] = j_int_at(pair, 0);
                    ends[k] = j_int_at(pair, 1);
                }
                k = k + 1;
            }
        }
        intervals[i] = RaInterval(
            vreg = vreg,
            class_name = class_name,
            backend_class = backend_class,
            starts = starts,
            ends = ends,
            range_count = range_count
        );
        if (max_vreg < vreg) {
            max_vreg = vreg;
        }
        i = i + 1;
    }

    var vreg_index : Array[Int] = new Array[Int](max_vreg + 2);
    i = 0;
    while (i < max_vreg + 2) {
        vreg_index[i] = -1;
        i = i + 1;
    }
    i = 0;
    while (i < interval_count) {
        var vreg : Int = intervals[i].vreg;
        if (0 <= vreg) {
            if (vreg < max_vreg + 2) {
                vreg_index[vreg] = i;
            }
        }
        i = i + 1;
    }

    var events_node : Int = json.get(node, "events");
    var event_count : Int = j_size(events_node);
    var events : Array[RaEvent] = new Array[RaEvent](int_max(event_count, 1), empty_event());
    i = 0;
    while (i < event_count) {
        var entry : Int = json.at(events_node, i);
        if (entry != 0) {
            events[i] = load_event(entry);
        } else {
            events[i] = empty_event();
        }
        if (events[i].has_alloc) {
            if (bank_position(banks, bank_count, events[i].alloc.bank) < 0 and bank_count < 24) {
                banks[bank_count] = events[i].alloc.bank;
                bank_units[bank_count] = events[i].alloc.units;
                bank_first[bank_count] = 0;
                bank_end[bank_count] = 0;
                bank_count = bank_count + 1;
            }
        }
        i = i + 1;
    }

    var bank_records : Array[RaBank] = new Array[RaBank](int_max(bank_count, 1), empty_bank());
    i = 0;
    while (i < bank_count) {
        bank_records[i] = RaBank(name = banks[i], units = bank_units[i], first_reg = bank_first[i], reg_end = bank_end[i]);
        i = i + 1;
    }

    var rows : Array[BankRows] = new Array[BankRows](int_max(bank_count, 1), empty_rows());
    i = 0;
    while (i < bank_count) {
        rows[i] = compute_rows(events, event_count, bank_records[i], 2048);
        i = i + 1;
    }

    return RaFunction(
        name = j_str_field(node, "name", "?"),
        program_end = int_max(j_int_field(node, "program_end", 1), 1),
        error = j_str_field(node, "error", ""),
        banks = bank_records,
        bank_count = int_max(bank_count, 1),
        intervals = intervals,
        interval_count = interval_count,
        vreg_index = vreg_index,
        events = events,
        event_count = int_max(event_count, 1),
        rows = rows,
        events_node = events_node
    );
}

var trace : RaTrace = RaTrace(backend = "?", functions = new Array[RaFunction](1, empty_function()), function_count = 0);
var trace_path : String = "";

# Pixels per program point, adjusted live with the zoom drag control. Long
# functions simply overflow horizontally and scroll instead of being squeezed.
var zoom_px : Int = 56;

def px_per_point() : Int {
    return int_max(zoom_px, 1);
}


def try_load_trace(path : String) : String {
    var text : String = fs.read_text(path);
    var doc : Int = json.parse(text, path);
    if (doc == 0) {
        return "cannot parse " + path + ": " + json.error();
    }
    var schema : String = j_str_field(doc, "schema", "");
    if (schema != "mtxas-ra-trace-v1") {
        return "unsupported trace schema '" + schema + "' in " + path;
    }
    var functions_node : Int = json.get(doc, "functions");
    var function_count : Int = j_size(functions_node);
    if (function_count < 1) {
        return "trace " + path + " contains no functions";
    }
    var functions : Array[RaFunction] = new Array[RaFunction](function_count, empty_function());
    var i : Int = 0;
    while (i < function_count) {
        var entry : Int = json.at(functions_node, i);
        if (entry != 0) {
            functions[i] = load_function(entry);
        }
        i = i + 1;
    }
    if (doc_handle != 0) {
        json.release(doc_handle);
    }
    doc_handle = doc;
    trace = RaTrace(
        backend = j_str_field(doc, "backend", "?"),
        functions = functions,
        function_count = function_count
    );
    return "";
}

def load_trace(path : String) : Unit {
    var error : String = try_load_trace(path);
    if (error != "") {
        print("ra viewer: " + error);
        process.exit(2);
    }
}

# ---------------------------------------------------------------------------
# length-framed program arguments (see vm/src/main.cpp)
# ---------------------------------------------------------------------------

var arg_text : String = "";
var arg_pos : Int = 0;

def next_arg() : String {
    if (str.length(arg_text) <= arg_pos) {
        return "";
    }
    var number_end : Int = str.index_of_from(arg_text, "\n", arg_pos);
    if (number_end < 0) {
        return "";
    }
    var count : Int = parse_int(str.substring(arg_text, arg_pos, number_end - arg_pos));
    arg_pos = number_end + 1;
    var value : String = str.substring(arg_text, arg_pos, count);
    arg_pos = arg_pos + count;
    return value;
}

def trace_argument() : String {
    arg_text = process.arguments();
    if (arg_text == "") {
        return "";
    }
    var count : Int = parse_int(next_arg());
    var i : Int = 0;
    while (i < count) {
        var value : String = next_arg();
        if (value != "") {
            return value;
        }
        i = i + 1;
    }
    return "";
}

# ---------------------------------------------------------------------------
# viewer state
# ---------------------------------------------------------------------------

var cur_fn : Int = 0;
var cur_bank : Int = 0;
var cur_step : Int = 0;
var playing : Bool = false;
var speed : Int = 2;
var selected_vreg : Int = -1;
var auto_frames : Int = 0;
var last_step_ms : Int = 0;
var running : Bool = true;
var frames : Int = 0;

var commit_vreg : Array[Int] = new Array[Int](1);
var commit_alloc : Array[RaAlloc] = new Array[RaAlloc](1, no_alloc());
var commit_count : Int = 0;
var replayed : Int = -1;

def reset_commit() : Unit {
    commit_count = 0;
    replayed = -1;
}

def apply_event(index : Int) : Unit {
    var e : RaEvent = trace.functions[cur_fn].events[index];
    if (e.has_alloc) {
        if (e.kind == "assign" or e.kind == "reserve_range" or e.kind == "error") {
            var found : Int = -1;
            var i : Int = 0;
            while (i < commit_count) {
                if (commit_vreg[i] == e.vreg) {
                    found = i;
                }
                i = i + 1;
            }
            if (found >= 0) {
                commit_alloc[found] = e.alloc;
            } else {
                commit_vreg[commit_count] = e.vreg;
                commit_alloc[commit_count] = e.alloc;
                commit_count = commit_count + 1;
            }
        }
    }
}

def replay_to(target : Int) : Unit {
    if (target < replayed) {
        reset_commit();
    }
    var i : Int = replayed + 1;
    while (i <= target) {
        apply_event(i);
        i = i + 1;
    }
    replayed = target;
}

def select_function(index : Int) : Unit {
    cur_fn = clamp(index, 0, trace.function_count - 1);
    cur_bank = 0;
    selected_vreg = -1;
    var fn : RaFunction = trace.functions[cur_fn];
    commit_vreg = new Array[Int](fn.event_count + 1);
    commit_alloc = new Array[RaAlloc](fn.event_count + 1, no_alloc());
    reset_commit();
    cur_step = 0;
    replay_to(cur_step);
}

def now_ms() : Int {
    var t = std_time.now();
    return ((t.hour * 60 + t.minute) * 60 + t.second) * 1000 + t.millisecond;
}

def step_speed_ms() : Int {
    var speeds : Array[Int] = [600, 300, 140, 60, 20];
    var index : Int = clamp(speed, 0, 4);
    return speeds[index];
}

def bank_name() : String {
    return trace.functions[cur_fn].banks[cur_bank].name;
}

def interval_of(fn : RaFunction, vreg : Int) : Int {
    if (0 <= vreg) {
        if (vreg < fn.vreg_index.length()) {
            return fn.vreg_index[vreg];
        }
    }
    return -1;
}

def advance_playback() : Unit {
    if (not playing) {
        return unit;
    }
    var fn : RaFunction = trace.functions[cur_fn];
    if (fn.event_count - 1 <= cur_step) {
        playing = false;
        return unit;
    }
    var now : Int = now_ms();
    if (now - last_step_ms < 0) {
        last_step_ms = now;
    }
    if (step_speed_ms() <= now - last_step_ms) {
        cur_step = cur_step + 1;
        replay_to(cur_step);
        last_step_ms = now;
    }
}

# ---------------------------------------------------------------------------
# theme
# ---------------------------------------------------------------------------

val color_panel = rgb(27, 31, 38);
val color_grid = rgb(34, 39, 47);
val color_grid_alt = rgb(31, 36, 44);
val color_dim = rgb(140, 150, 163);
val color_scan = rgb(246, 189, 96);
val color_error = rgb(235, 87, 87);
val color_reserved = rgb(96, 104, 118);
val color_select = rgb(255, 255, 255);

var palette_r : Array[Int] = [79, 63, 229, 49, 242, 36, 174, 129, 236, 94, 205, 255, 121, 0, 182, 118];
var palette_g : Array[Int] = [148, 195, 152, 165, 148, 158, 122, 199, 100, 201, 92, 159, 185, 172, 137, 200];
var palette_b : Array[Int] = [205, 74, 62, 239, 43, 187, 60, 124, 181, 98, 176, 64, 48, 237, 170, 97];

def vreg_color(vreg : Int) : Color {
    var idx : Int = vreg % 16;
    if (idx < 0) {
        idx = idx + 16;
    }
    return rgb(palette_r[idx], palette_g[idx], palette_b[idx]);
}

def kind_color(kind : String) : Color {
    if (kind == "assign") { return rgb(120, 220, 130); }
    if (kind == "error") { return color_error; }
    if (kind == "scan") { return rgb(98, 169, 255); }
    if (kind == "allocate_fresh") { return rgb(110, 190, 255); }
    if (kind == "reuse_zero_hazard" or kind == "reuse_hazard_tolerant") { return rgb(83, 200, 190); }
    if (kind == "reserve_exact") { return rgb(240, 173, 78); }
    if (kind == "recolor") { return rgb(186, 128, 238); }
    if (kind == "deactivate" or kind == "reactivate") { return rgb(230, 210, 120); }
    if (kind == "expire" or kind == "expire_inactive") { return color_dim; }
    if (kind == "reserve_range") { return rgb(150, 160, 176); }
    return rgb(224, 230, 238);
}

# ---------------------------------------------------------------------------
# timeline canvas geometry
# ---------------------------------------------------------------------------

# host window size, updated from WindowResized events
var host_w : Int = 1300;
var host_h : Int = 810;

# vertical offsets measured from the layout: content top to canvas and the
# info rows below it
def info_top_offset() : Int {
    return 268;
}

def info_bottom_offset() : Int {
    return 230;
}

def canvas_w() : Int {
    return host_w - 40;
}

def canvas_h() : Int {
    return int_max(host_h - 20 - info_top_offset() - info_bottom_offset(), 200);
}

# the left 64px gutter holds register labels; the timeline itself starts after
def gutter_w() : Int {
    return 76;
}

def text_w(value : String) : Int {
    return imgui.text_width(value, 0);
}

def timeline_w() : Int {
    return canvas_w() - gutter_w();
}

# Pixels per register row, adjusted with the rows drag control. Bigger values
# are more readable and make the register list overflow into the scroll view
# instead of being squeezed into single-pixel lines.
var rows_px : Int = 8;

def row_height() : Int {
    return int_max(rows_px, 1);
}

# Timeline scroll state: registers beyond the visible rows scroll inside the
# canvas; a mouse drag pans (and stops being a click), the wheel scrolls.
var canvas_origin_y : Int = 0;
var tl_scroll_y : Int = 0;
var tl_scroll_x : Int = 0;
var tl_drag : Bool = false;
var tl_drag_y0 : Int = 0;
var tl_drag_x0 : Int = 0;
var tl_scroll0 : Int = 0;
var tl_scroll_x0 : Int = 0;
var tl_drag_moved : Bool = false;

def tl_content_height() : Int {
    var rows : BankRows = trace.functions[cur_fn].rows[cur_bank];
    return rows.count * row_height();
}

def tl_max_scroll() : Int {
    return int_max(tl_content_height() - canvas_h(), 0);
}

def tl_clamp_scroll(value : Int) : Int {
    return clamp(value, 0, tl_max_scroll());
}

def tl_content_width() : Int {
    var fn : RaFunction = trace.functions[cur_fn];
    return (fn.program_end + 1) * px_per_point();
}

def tl_max_scroll_x() : Int {
    return int_max(tl_content_width() - timeline_w(), 0);
}

def tl_clamp_scroll_x(value : Int) : Int {
    return clamp(value, 0, tl_max_scroll_x());
}

# Fit the zoom so a freshly selected function fills the canvas exactly once;
# the user can then zoom in and pan horizontally.
def point_x(position : Int, cx : Int) : Int {
    return cx + gutter_w() + position * px_per_point() - tl_scroll_x;
}

def fit_zoom() : Unit {
    zoom_px = clamp(timeline_w() / (trace.functions[cur_fn].program_end + 1), 1, 200);
    tl_scroll_x = 0;
}


# Scrollbar geometry shared by drawing and interaction, plus its drag state:
# pressing the thumb grabs it at the touched offset, pressing the track jumps
# the thumb under the pointer first, and both keep dragging until release.
def sb_track_w() : Int {
    return 8;
}

def sb_track_x(cx : Int) : Int {
    return cx + canvas_w() - sb_track_w() - 2;
}

def sb_thumb_h() : Int {
    return int_max(canvas_h() * canvas_h() / int_max(tl_content_height(), 1), 20);
}

def sb_travel() : Int {
    return int_max(canvas_h() - 4 - sb_thumb_h(), 1);
}

def sb_thumb_y(cy : Int) : Int {
    return cy + 2 + sb_travel() * tl_scroll_y / int_max(tl_max_scroll(), 1);
}

def sb_scroll_for_thumb(thumb_y : Int) : Int {
    return tl_clamp_scroll((thumb_y - canvas_origin_y - 2) * tl_max_scroll() / sb_travel());
}

var sb_drag : Bool = false;
var sb_grab : Int = 0;

def sb_h_thumb_w() : Int {
    return int_max(timeline_w() * timeline_w() / int_max(tl_content_width(), 1), 20);
}

def sb_h_travel() : Int {
    return int_max(timeline_w() - sb_h_thumb_w(), 1);
}

def sb_h_thumb_x(cx : Int) : Int {
    return cx + gutter_w() + sb_h_travel() * tl_scroll_x / int_max(tl_max_scroll_x(), 1);
}

def sb_h_scroll_for_thumb(thumb_x : Int, cx : Int) : Int {
    return tl_clamp_scroll_x((thumb_x - cx - gutter_w()) * tl_max_scroll_x() / sb_h_travel());
}

var sb_h_drag : Bool = false;
var sb_h_grab : Int = 0;

def row_of_register(reg : Int) : Int {
    var rows : BankRows = trace.functions[cur_fn].rows[cur_bank];
    var row : Int = (reg - rows.base) / rows.bucket;
    if (row < 0 or rows.count <= row) {
        return -1;
    }
    return row;
}

# Wide allocations cover several registers (e.g. R[0:1] spans two rows);
# callers read the clamped row range through these two globals.
var span_row0 : Int = 0;
var span_row1 : Int = 0;

def alloc_row_span(alloc : RaAlloc) : Bool {
    var rows : BankRows = trace.functions[cur_fn].rows[cur_bank];
    var reg0 : Int = alloc.index / alloc.units;
    var reg1 : Int = (alloc.index + int_max(alloc.width, 1) - 1) / alloc.units;
    var last_visible : Int = rows.base + rows.count * rows.bucket - 1;
    if (reg1 < rows.base or last_visible < reg0) {
        return false;
    }
    span_row0 = int_max((reg0 - rows.base) / rows.bucket, 0);
    span_row1 = int_min((reg1 - rows.base) / rows.bucket, rows.count - 1);
    return true;
}

def row_top(row : Int) : Int {
    return canvas_origin_y + row * row_height() + 1 - tl_scroll_y;
}

def draw_commit(cx : Int, fn : RaFunction, vreg : Int, alloc : RaAlloc) : Unit {
    if (alloc.bank != bank_name()) {
        return unit;
    }
    if (not alloc_row_span(alloc)) {
        return unit;
    }
    var rh : Int = row_height();
    var y : Int = row_top(span_row0);
    var h : Int = int_max((span_row1 - span_row0 + 1) * rh - 1, 1);
    if (y + h < canvas_origin_y or canvas_origin_y + canvas_h() < y) {
        return unit;
    }
    if (vreg < 0) {
        var x0 : Int = point_x(0, cx);
        var x1 : Int = point_x(fn.program_end, cx);
        imgui.draw_fill(x0, y, x1 - x0, h, color_reserved);
        return unit;
    }
    var interval_index : Int = interval_of(fn, vreg);
    if (interval_index < 0) {
        return unit;
    }
    var iv : RaInterval = fn.intervals[interval_index];
    var color : Color = vreg_color(vreg);
    var view_x0 : Int = cx + gutter_w();
    var view_x1 : Int = cx + canvas_w();
    var k : Int = 0;
    while (k < iv.range_count) {
        var x0 : Int = point_x(iv.starts[k], cx);
        var x1 : Int = point_x(iv.ends[k] + 1, cx);
        if (view_x0 <= x1 and x0 <= view_x1) {
            imgui.draw_fill(x0, y, int_max(x1 - x0 - 1, 2), h, color);
        }
        k = k + 1;
    }
    if (selected_vreg == vreg) {
        var k2 : Int = 0;
        while (k2 < iv.range_count) {
            var x0 : Int = point_x(iv.starts[k2], cx);
            var x1 : Int = point_x(iv.ends[k2] + 1, cx);
            imgui.draw_outline(x0, y, int_max(x1 - x0 - 1, 2), h, color_select);
            k2 = k2 + 1;
        }
    }
}

def draw_tentative(cx : Int, fn : RaFunction, e : RaEvent) : Unit {
    var interval_index : Int = interval_of(fn, e.vreg);
    if (interval_index < 0) {
        return unit;
    }
    if (not alloc_row_span(e.alloc)) {
        return unit;
    }
    var iv : RaInterval = fn.intervals[interval_index];
    var rh : Int = row_height();
    var y : Int = row_top(span_row0);
    var h : Int = int_max((span_row1 - span_row0 + 1) * rh - 1, 1);
    if (y + h < canvas_origin_y or canvas_origin_y + canvas_h() < y) {
        return unit;
    }
    var k : Int = 0;
    while (k < iv.range_count) {
        var x0 : Int = point_x(iv.starts[k], cx);
        var x1 : Int = point_x(iv.ends[k] + 1, cx);
        imgui.draw_outline(x0 - 1, y - 1, int_max(x1 - x0 + 1, 4), h + 2, kind_color(e.kind));
        k = k + 1;
    }
}

def draw_timeline(cx : Int, cy : Int) : Unit {
    var fn : RaFunction = trace.functions[cur_fn];
    var rows : BankRows = fn.rows[cur_bank];
    var rh : Int = row_height();
    var w : Int = canvas_w();

    imgui.draw_fill(cx, cy, w, canvas_h(), color_panel);

    var label_stride : Int = 1;
    if (rh < 20) {
        label_stride = 20 / rh + 1;
    }
    var row : Int = tl_scroll_y / rh;
    var last_row : Int = int_min((tl_scroll_y + canvas_h()) / rh + 1, rows.count - 1);
    while (row <= last_row) {
        var y : Int = cy + row * rh - tl_scroll_y;
        if (6 <= rh and row % 2 == 1) {
            imgui.draw_fill(cx + gutter_w(), y, timeline_w(), rh, color_grid_alt);
        }
        if (row % label_stride == 0) {
            var reg : Int = rows.base + row * rows.bucket;
            var name : String = "R%d" % (reg,);
            if (1 < rows.bucket) {
                name = "R%d+" % (reg,);
            }
            imgui.draw_text(cx + gutter_w() - 6 - text_w(name), y + (rh - 18) / 2, 0, color_dim, name);
        }
        row = row + 1;
    }
    imgui.draw_fill(cx + gutter_w() - 1, cy, 1, canvas_h(), color_grid);

    # scrollbar when the register file overflows the canvas
    if (0 < tl_max_scroll()) {
        imgui.draw_fill(sb_track_x(cx), cy + 2, sb_track_w(), canvas_h() - 4, color_grid);
        imgui.draw_fill(sb_track_x(cx) + 1, sb_thumb_y(cy), sb_track_w() - 2, sb_thumb_h(), rgb(98, 169, 255));
    }
    # horizontal scrollbar when the timeline overflows horizontally
    if (0 < tl_max_scroll_x()) {
        imgui.draw_fill(cx + gutter_w(), cy + canvas_h() - 10, timeline_w(), 8, color_grid);
        imgui.draw_fill(sb_h_thumb_x(cx), cy + canvas_h() - 9, sb_h_thumb_w(), 6, rgb(98, 169, 255));
    }

    var i : Int = 0;
    while (i < commit_count) {
        draw_commit(cx, fn, commit_vreg[i], commit_alloc[i]);
        i = i + 1;
    }

    var e : RaEvent = fn.events[cur_step];
    if (e.has_alloc) {
        if (e.kind != "assign" and e.kind != "reserve_range" and e.kind != "error") {
            draw_tentative(cx, fn, e);
        }
    }

    if (0 <= e.position) {
        var sx : Int = point_x(e.position, cx);
        imgui.draw_line(sx, cy, sx, cy + canvas_h(), color_scan);
    }

    var tick : Int = (tl_scroll_x / px_per_point()) * px_per_point();
    while (tick < tl_scroll_x + timeline_w() + px_per_point()) {
        var tx : Int = cx + gutter_w() + tick - tl_scroll_x;
        if (cx + gutter_w() <= tx and tx <= cx + w - 40) {
            var pos : Int = tick / px_per_point();
            imgui.draw_line(tx, cy + canvas_h() - 4, tx, cy + canvas_h(), color_grid);
            imgui.draw_text(tx + 3, cy + canvas_h() + 2, 0, color_dim, "%d" % (pos,));
        }
        tick = tick + 6 * px_per_point();
    }
}

# ---------------------------------------------------------------------------
# canvas selection
# ---------------------------------------------------------------------------

def select_at(x : Int, y : Int) : Unit {
    var fn : RaFunction = trace.functions[cur_fn];
    var position : Int = (x - gutter_w() + tl_scroll_x) / px_per_point();
    var rows : BankRows = fn.rows[cur_bank];
    var rh : Int = row_height();
    var row : Int = (y + tl_scroll_y) / rh;
    if (row < 0 or rows.count <= row) {
        selected_vreg = -1;
        return unit;
    }
    var hit : Int = -1;
    var i : Int = 0;
    while (i < commit_count and hit < 0) {
        var vreg : Int = commit_vreg[i];
        var alloc : RaAlloc = commit_alloc[i];
        if (alloc.bank == bank_name()) {
            if (alloc_row_span(alloc) and span_row0 <= row and row <= span_row1) {
                if (vreg < 0) {
                    hit = -2;
                } else {
                    var interval_index : Int = interval_of(fn, vreg);
                    if (0 <= interval_index) {
                        var iv : RaInterval = fn.intervals[interval_index];
                        var k : Int = 0;
                        while (k < iv.range_count) {
                            if (iv.starts[k] <= position and position <= iv.ends[k] + 1) {
                                hit = vreg;
                            }
                            k = k + 1;
                        }
                    }
                }
            }
        }
        i = i + 1;
    }
    if (hit == -2) {
        selected_vreg = -1;
    } else {
        selected_vreg = hit;
    }
}

# ---------------------------------------------------------------------------
# word wrapping for the detail text
# ---------------------------------------------------------------------------

var wrap_output : Array[String] = new Array[String](32);
var wrap_count : Int = 0;
var wrap_source : String = "";

def wrap_push(start : Int, length : Int) : Unit {
    if (wrap_count < wrap_output.length()) {
        if (0 < length) {
            wrap_output[wrap_count] = str.substring(wrap_source, start, length);
            wrap_count = wrap_count + 1;
        }
    }
}

def wrap_text(text : String, max_chars : Int) : Unit {
    wrap_count = 0;
    wrap_source = text;
    var line_start : Int = 0;
    var last_space : Int = -1;
    var i : Int = 0;
    var total : Int = str.length(text);
    while (i < total) {
        var code : Int = str.byte_at(text, i);
        if (code == 32) {
            last_space = i;
        }
        if (max_chars <= i - line_start) {
            if (line_start < last_space) {
                wrap_push(line_start, last_space - line_start);
                line_start = last_space + 1;
            } else {
                wrap_push(line_start, i - line_start);
                line_start = i;
            }
            last_space = -1;
        }
        i = i + 1;
    }
    wrap_push(line_start, total - line_start);
}

def wrap_chars() : Int {
    return 92;
}

# ---------------------------------------------------------------------------
# trace file open dialog
# ---------------------------------------------------------------------------

var dlg_open : Bool = false;
var dlg_dir : String = "";
var dlg_names : Array[String] = new Array[String](256, "");
var dlg_is_dir : Array[Bool] = new Array[Bool](256);
var dlg_count : Int = 0;
var dlg_selected : String = "";
var dlg_show_all : Bool = false;
var dlg_error : String = "";
var dlg_dir_dirty : Bool = true;
var dlg_path_input : String = "";
var dlg_name_input : String = "";

# length-framed field reader over fs.entries output
var pe_text : String = "";
var pe_pos : Int = 0;

def pe_field() : String {
    if (str.length(pe_text) <= pe_pos) {
        return "";
    }
    var number_end : Int = str.index_of_from(pe_text, "\n", pe_pos);
    if (number_end < 0) {
        return "";
    }
    var count : Int = parse_int(str.substring(pe_text, pe_pos, number_end - pe_pos));
    pe_pos = number_end + 1;
    var value : String = str.substring(pe_text, pe_pos, count);
    pe_pos = pe_pos + count;
    return value;
}

def join_path(dir : String, name : String) : String {
    if (str.ends_with(dir, "/")) {
        return dir + name;
    }
    return dir + "/" + name;
}

def parent_of(dir : String) : String {
    var path : String = dir;
    if (1 < str.length(path) and str.ends_with(path, "/")) {
        path = str.substring(path, 0, str.length(path) - 1);
    }
    var cut : Int = str.length(path) - 1;
    while (cut > 0 and str.byte_at(path, cut) != 47) {
        cut = cut - 1;
    }
    if (cut <= 0) {
        return "/";
    }
    return str.substring(path, 0, cut);
}

def dir_of(path : String) : String {
    if (str.index_of_from(path, "/", 0) < 0) {
        return ".";
    }
    return parent_of(path);
}

def dialog_goto(dir : String) : Unit {
    dlg_dir = dir;
    dlg_dir_dirty = true;
}

def dialog_open_at(path : String) : Unit {
    dlg_open = true;
    dlg_selected = "";
    dlg_error = "";
    dlg_path_input = "";
    dlg_name_input = "";
    dialog_goto(dir_of(path));
    imgui.open_modal("open trace file");
}

def dialog_refresh() : Unit {
    if (not dlg_dir_dirty) {
        return unit;
    }
    dlg_dir_dirty = false;
    dlg_count = 0;
    dlg_selected = "";
    pe_text = fs.entries(dlg_dir);
    pe_pos = 0;
    var total : Int = parse_int(pe_field());
    # directories first, then matching files, both already name-sorted
    var file_names : Array[String] = new Array[String](256, "");
    var file_count : Int = 0;
    var i : Int = 0;
    while (i < total) {
        var name : String = pe_field();
        if (name != "" and str.byte_at(name, 0) != 46) {
            var full : String = join_path(dlg_dir, name);
            if (fs.is_directory(full)) {
                if (dlg_count < dlg_names.length()) {
                    dlg_names[dlg_count] = name;
                    dlg_is_dir[dlg_count] = true;
                    dlg_count = dlg_count + 1;
                }
            } else {
                if (dlg_show_all or str.ends_with(name, ".json")) {
                    if (file_count < file_names.length()) {
                        file_names[file_count] = name;
                        file_count = file_count + 1;
                    }
                }
            }
        }
        i = i + 1;
    }
    i = 0;
    while (i < file_count and dlg_count < dlg_names.length()) {
        dlg_names[dlg_count] = file_names[i];
        dlg_is_dir[dlg_count] = false;
        dlg_count = dlg_count + 1;
        i = i + 1;
    }
}

def dialog_close() : Unit {
    dlg_open = false;
    imgui.close_modal();
}

def dialog_open_selected() : Unit {
    var path : String = "";
    # a typed absolute path wins; otherwise the selected or typed name
    if (str.index_of_from(dlg_name_input, "/", 0) >= 0) {
        path = dlg_name_input;
    } else {
        if (dlg_name_input != "") {
            path = join_path(dlg_dir, dlg_name_input);
        } else {
            if (dlg_selected == "") {
                return unit;
            }
            path = join_path(dlg_dir, dlg_selected);
        }
    }
    print("ra viewer: loading " + path);
    var error : String = try_load_trace(path);
    if (error != "") {
        dlg_error = error;
        return unit;
    }
    dialog_close();
    trace_path = path;
    select_function(0);
    fit_zoom();
    tl_scroll_y = 0;
}

def build_dialog_window() : Unit {
    dialog_refresh();
    if (imgui.begin_modal("open trace file", 780, 580)) {
        imgui.text_small("directory: " + dlg_dir);

        # path field: typing an absolute path and pressing open loads directly
        dlg_path_input = imgui.input_text("path", dlg_path_input, 560);
        if (imgui.is_item_hovered() and dlg_path_input != "" and str.index_of_from(dlg_path_input, "/", 0) >= 0) {
            imgui.text_small("open will load this path");
        }

        if (imgui.button("up")) {
            dialog_goto(parent_of(dlg_dir));
        }
        imgui.same_line();
        if (imgui.button("home")) {
            dialog_goto(process.environment("HOME"));
        }
        imgui.same_line();
        var show_all_before : Bool = dlg_show_all;
        dlg_show_all = imgui.checkbox("all files", dlg_show_all);
        if (dlg_show_all != show_all_before) {
            dlg_dir_dirty = true;
        }

        # scrolling file list in its own child region
        if (imgui.begin_child("files", 740, 330)) {
            var i : Int = 0;
            while (i < dlg_count) {
                var label : String = dlg_names[i];
                if (dlg_is_dir[i]) {
                    label = label + "/";
                }
                if (imgui.selectable(label, dlg_names[i] == dlg_selected)) {
                    if (dlg_is_dir[i]) {
                        dialog_goto(join_path(dlg_dir, dlg_names[i]));
                    } else {
                        dlg_selected = dlg_names[i];
                        dlg_name_input = dlg_names[i];
                    }
                }
                i = i + 1;
            }
        }
        imgui.end_child();

        dlg_name_input = imgui.input_text("file", dlg_name_input, 400);
        imgui.same_line();
        if (imgui.button("open")) {
            if (dlg_path_input != "") {
                dlg_name_input = dlg_path_input;
            }
            dialog_open_selected();
        }
        imgui.same_line();
        if (imgui.button("cancel")) {
            dialog_close();
        }
        imgui.same_line();
        imgui.text_small("%d items" % (dlg_count,));
        if (dlg_error != "") {
            imgui.text_color("error: " + dlg_error, color_error);
        }
    }
    imgui.end_modal();
}

# ---------------------------------------------------------------------------
# the imgui window
# ---------------------------------------------------------------------------

def seek(step : Int) : Unit {
    var fn : RaFunction = trace.functions[cur_fn];
    cur_step = clamp(step, 0, fn.event_count - 1);
    replay_to(cur_step);
}

def playing_text() : String {
    if (playing) {
        return "pause";
    }
    return "play";
}

def selected_text() : String {
    if (0 <= selected_vreg) {
        return "%%%d" % (selected_vreg,);
    }
    return "none";
}

def find_commit_label(vreg : Int) : String {
    var i : Int = 0;
    while (i < commit_count) {
        if (commit_vreg[i] == vreg) {
            return commit_alloc[i].label;
        }
        i = i + 1;
    }
    return "";
}
def build_window() : Unit {
    var fn : RaFunction = trace.functions[cur_fn];
    if (imgui.begin_host_window("RA trace - " + fn.name, 10, 10, host_w - 20, host_h - 20)) {
        imgui.text_small("backend %s   fn %d/%d   events %d   intervals %d" % (trace.backend, cur_fn + 1, trace.function_count, fn.event_count, fn.interval_count));

        if (imgui.button("open...")) {
            dialog_open_at(trace_path);
        }
        imgui.same_line();
        if (imgui.button("|<")) { seek(0); }
        imgui.same_line();
        if (imgui.button("<")) { seek(cur_step - 1); }
        imgui.same_line();
        if (imgui.button(playing_text())) {
            playing = not playing;
            last_step_ms = now_ms();
        }
        imgui.same_line();
        if (imgui.button(">")) { seek(cur_step + 1); }
        imgui.same_line();
        if (imgui.button(">|")) { seek(fn.event_count - 1); }
        imgui.same_line();
        if (imgui.button("bank: %s" % (bank_name(),))) {
            cur_bank = (cur_bank + 1) % fn.bank_count;
            tl_scroll_y = 0;
        }
        if (imgui.button("speed -")) { speed = int_max(speed - 1, 0); }
        imgui.same_line();
        if (imgui.button("speed +")) { speed = int_min(speed + 1, 4); }
        imgui.same_line();
        imgui.text_small("%d ms/step" % (step_speed_ms(),));
        imgui.same_line();
        zoom_px = imgui.drag_int("zoom", zoom_px, 1, 200);
        tl_scroll_x = tl_clamp_scroll_x(tl_scroll_x);
        imgui.same_line();
        imgui.text_small("%d px/pt" % (px_per_point(),));
        imgui.same_line();
        rows_px = imgui.drag_int("rows", rows_px, 1, 40);
        imgui.same_line();
        imgui.text_small("%d px/reg" % (row_height(),));

        cur_step = imgui.slider_int("step", cur_step, 0, fn.event_count - 1);
        replay_to(cur_step);

        var hovered : Bool = imgui.canvas("timeline", canvas_w(), canvas_h());
        var cx : Int = imgui.item_x();
        canvas_origin_y = imgui.item_y();
        draw_timeline(cx, canvas_origin_y);
        var bar_bottom : Int = canvas_origin_y + canvas_h() - 12;
        var over_h_bar : Bool = 0 < tl_max_scroll_x()
            and cx + gutter_w() <= imgui.mouse_position_x()
            and imgui.mouse_position_x() < cx + canvas_w()
            and bar_bottom <= imgui.mouse_position_y()
            and imgui.mouse_position_y() < canvas_origin_y + canvas_h();
        var over_bar : Bool = (not over_h_bar) and 0 < tl_max_scroll()
            and sb_track_x(cx) - 2 <= imgui.mouse_position_x()
            and canvas_origin_y <= imgui.mouse_position_y()
            and imgui.mouse_position_y() < canvas_origin_y + canvas_h();
        if (hovered and imgui.is_mouse_pressed() and over_bar) {
            var ty : Int = sb_thumb_y(canvas_origin_y);
            var my : Int = imgui.mouse_position_y();
            if (ty <= my and my < ty + sb_thumb_h()) {
                sb_drag = true;
                sb_grab = my - ty;
            } else {
                tl_scroll_y = sb_scroll_for_thumb(my - sb_thumb_h() / 2);
                sb_drag = true;
                sb_grab = sb_thumb_h() / 2;
            }
        }
        if (sb_drag) {
            if (imgui.is_mouse_down()) {
                tl_scroll_y = sb_scroll_for_thumb(imgui.mouse_position_y() - sb_grab);
            } else {
                sb_drag = false;
            }
        }
        if (hovered and imgui.is_mouse_pressed() and over_h_bar) {
            var tx : Int = sb_h_thumb_x(cx);
            var mx : Int = imgui.mouse_position_x();
            if (tx <= mx and mx < tx + sb_h_thumb_w()) {
                sb_h_drag = true;
                sb_h_grab = mx - tx;
            } else {
                tl_scroll_x = sb_h_scroll_for_thumb(mx - sb_h_thumb_w() / 2, cx);
                sb_h_drag = true;
                sb_h_grab = sb_h_thumb_w() / 2;
            }
        }
        if (sb_h_drag) {
            if (imgui.is_mouse_down()) {
                tl_scroll_x = sb_h_scroll_for_thumb(imgui.mouse_position_x() - sb_h_grab, cx);
            } else {
                sb_h_drag = false;
            }
        }
        if (hovered and imgui.is_mouse_pressed() and (not over_bar) and (not over_h_bar)) {
            tl_drag = true;
            tl_drag_y0 = imgui.mouse_position_y();
            tl_drag_x0 = imgui.mouse_position_x();
            tl_scroll0 = tl_scroll_y;
            tl_scroll_x0 = tl_scroll_x;
            tl_drag_moved = false;
        }
        if (tl_drag and (not sb_drag) and (not sb_h_drag)) {
            if (imgui.is_mouse_down()) {
                var dy : Int = imgui.mouse_position_y() - tl_drag_y0;
                var dx : Int = imgui.mouse_position_x() - tl_drag_x0;
                if (4 < dy or dy < -4 or 4 < dx or dx < -4) {
                    tl_drag_moved = true;
                }
                if (tl_drag_moved) {
                    tl_scroll_y = tl_clamp_scroll(tl_scroll0 - dy);
                    tl_scroll_x = tl_clamp_scroll_x(tl_scroll_x0 - dx);
                }
            } else {
                if (not tl_drag_moved) {
                    select_at(imgui.mouse_position_x() - cx, imgui.mouse_position_y() - canvas_origin_y);
                }
                tl_drag = false;
            }
        }
        if (hovered and imgui.wheel_delta() != 0) {
            tl_scroll_y = tl_clamp_scroll(tl_scroll_y - imgui.wheel_delta() * 20);
        }
        if (hovered and imgui.wheel_delta_x() != 0) {
            tl_scroll_x = tl_clamp_scroll_x(tl_scroll_x + imgui.wheel_delta_x() * 20);
        }

        var e : RaEvent = fn.events[cur_step];
        imgui.text_color("#%d %s @ %d" % (cur_step, e.kind, e.position), kind_color(e.kind));
        wrap_text(e.detail, wrap_chars());
        var i : Int = 0;
        while (i < wrap_count and i < 3) {
            imgui.text_small(wrap_output[i]);
            i = i + 1;
        }

        var event_node : Int = json.at(fn.events_node, cur_step);
        var active_node : Int = json.get(event_node, "active");
        var inactive_node : Int = json.get(event_node, "inactive");
        var active_count : Int = j_size(active_node);
        var inactive_count : Int = j_size(inactive_node);
        imgui.text_small("active: %d   inactive: %d   selected: %s" % (active_count, inactive_count, selected_text()));
        var shown : Int = int_min(active_count, 4);
        i = 0;
        while (i < shown) {
            var entry : Int = json.at(active_node, i);
            var vreg : Int = j_int_field(entry, "vreg", -1);
            var alloc_label : String = j_str_field(json.get(entry, "allocation"), "label", "?");
            imgui.text_small("%%%d -> %s" % (vreg, alloc_label));
            i = i + 1;
        }

        if (0 <= selected_vreg) {
            var interval_index : Int = interval_of(fn, selected_vreg);
            if (0 <= interval_index) {
                var iv : RaInterval = fn.intervals[interval_index];
                imgui.text_small("vreg %%%d %s %s -> %s" % (iv.vreg, iv.class_name, iv.backend_class, find_commit_label(selected_vreg)));
            }
        }

        if (fn.error != "") {
            wrap_text(fn.error, wrap_chars());
            if (0 < wrap_count) {
                imgui.text_color("error: " + wrap_output[0], color_error);
            }
        }
    }
    imgui.end_window();
}


# ---------------------------------------------------------------------------
# main loop
# ---------------------------------------------------------------------------

def handle_key(key : Int) : Unit {
    var fn : RaFunction = trace.functions[cur_fn];
    if (key == event.key_escape()) {
        running = false;
    }
    if (key == event.key_left()) {
        seek(cur_step - 1);
    }
    if (key == event.key_right()) {
        seek(cur_step + 1);
    }
    if (key == 32) {
        playing = not playing;
        last_step_ms = now_ms();
    }
    if (key == event.key_home()) {
        seek(0);
    }
    if (key == event.key_end()) {
        seek(fn.event_count - 1);
    }
    if (key == 98) {
        cur_bank = (cur_bank + 1) % fn.bank_count;
        tl_scroll_y = 0;
    }
    if (key == 111) {
        dialog_open_at(trace_path);
    }
    if (key == 102) {
        select_function((cur_fn + 1) % trace.function_count);
    }
    if (key == 45 or key == 95) {
        speed = int_max(speed - 1, 0);
    }
    if (key == 61 or key == 43) {
        speed = int_min(speed + 1, 4);
    }
}

def draw_frame(surface : display.Surface) : Unit {
    draw.fill(surface, rgb(16, 18, 22));
    imgui.render(surface);
    display.flip(surface);
}

def main() : Unit {
    var path : String = trace_argument();
    if (path == "") {
        path = process.environment("RA_TRACE");
    }
    if (path == "") {
        path = "examples/gfx/ra/predicate-spill.ra-trace.json";
    }
    print("ra viewer: loading " + path);
    load_trace(path);
    trace_path = path;
    var frames_text : String = process.environment("RA_VIEWER_FRAMES");
    if (frames_text != "") {
        auto_frames = parse_int(frames_text);
    }
    var screenshot_path : String = process.environment("RA_VIEWER_SCREENSHOT");

    display.init();
    var surface : display.Surface = display.set_mode_with_title("Mulang RA Viewer - " + trace.backend, 1300, 810);
    if (process.environment("RA_VIEWER_MAXIMIZE") != "") {
        display.maximize(surface);
    }
    imgui.init(surface);
    select_function(0);
    fit_zoom();
    var step_override : String = process.environment("RA_VIEWER_STEP");
    if (step_override != "") {
        seek(parse_int(step_override));
    }
    last_step_ms = now_ms();

    while (running) {
        var ev = event.poll();
        while (not event.is_none(ev)) {
            if (event.is_quit(ev) or event.is_window_close(ev)) {
                running = false;
            }
            if (event.is_window_resized(ev)) {
                host_w = int_max(ev.x, 400);
                host_h = int_max(ev.y, 300);
            }
            if (event.is_key_down(ev)) {
                handle_key(ev.key);
            }
            imgui.process_event(ev);
            ev = event.poll();
        }
        advance_playback();
        imgui.new_frame();
        build_window();
        if (dlg_open) {
            build_dialog_window();
        }
        draw_frame(surface);
        sdl.delay(16);
        frames = frames + 1;
        if (0 < auto_frames and auto_frames < frames) {
            running = false;
        }
    }

    if (screenshot_path != "") {
        imgui.new_frame();
        build_window();
        if (dlg_open) {
            build_dialog_window();
        }
        draw_frame(surface);
        sdl.save_screenshot(surface.renderer, screenshot_path);
    }
    imgui.shutdown();
    display.close(surface);
    display.quit();
    if (doc_handle != 0) {
        json.release(doc_handle);
    }
    print("ra viewer: closed after %d frames" % (frames,));
    print("ra viewer: step=%d selected=%d playing=%s" % (cur_step, selected_vreg, playing));
    print("ra viewer: zoom=%d rows=%d scroll=%d,%d bank=%s" % (zoom_px, rows_px, tl_scroll_y, tl_scroll_x, bank_name()));
    print("ra viewer: trace=%s" % (trace_path,));
}

main();
