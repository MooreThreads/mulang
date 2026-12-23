import gui.display as display;
import gui.draw as draw;
import gui.event as event;
import gui.graph as graph;
import gui.time as time;
import std.fs as fs;
import std.string as str;
import ui.sdl as sdl;
from gui.color import rgb, rgba;

record RawEdge {
    source : Int,
    to_label : String,
    kind : String
}

def is_label_char(code : Int) : Bool {
    if (code >= 48 and code <= 57) {
        return true;
    }
    if (code >= 65 and code <= 90) {
        return true;
    }
    if (code >= 97 and code <= 122) {
        return true;
    }
    return code == 95 or code == 36 or code == 46;
}

def compact_label(label : String) : String {
    if (str.length(label) < 29) {
        return label;
    }
    return str.substring(label, 0, 28);
}

def find_node(nodes : Array[graph.Node], count : Int, label : String) : Int {
    var i : Int = 0;
    while (i < count) {
        if (nodes[i].label == compact_label(label) or nodes[i].label == label) {
            return i;
        }
        i = i + 1;
    }
    return -1;
}

def add_branch_targets(
    line : String,
    current : Int,
    raw_edges : Array[RawEdge],
    edge_count : Int
) : Int {
    var count : Int = edge_count;
    var search : Int = 0;
    while (search < str.length(line) and count < raw_edges.length()) {
        var at : Int = str.index_of_from(line, "@", search);
        if (at < 0) {
            return count;
        }

        var start : Int = at + 1;
        var end : Int = start;
        while (end < str.length(line) and is_label_char(str.byte_at(line, end))) {
            end = end + 1;
        }

        if (start < end) {
            var target : String = str.substring(line, start, end - start);
            raw_edges[count] = RawEdge(source = current, to_label = target, kind = "branch");
            count = count + 1;
        }
        search = end + 1;
    }
    return count;
}

def layout_node(index : Int, label : String) : graph.Node {
    var columns : Int = 4;
    var w : Int = 250;
    var h : Int = 58;
    var gap_x : Int = 295;
    var gap_y : Int = 116;
    var col : Int = index % columns;
    var row : Int = index / columns;
    return graph.node(compact_label(label), 40 + col * gap_x, 92 + row * gap_y, w, h);
}

var path : String = "examples/gfx/emit-mtx-shared-matmul-f32.machine.ir";
var content : String = fs.read_text(path);
var max_nodes : Int = 64;
var max_edges : Int = 160;
var nodes : Array[graph.Node] = new Array[graph.Node](max_nodes, graph.node("", 0, 0, 0, 0));
var raw_edges : Array[RawEdge] = new Array[RawEdge](max_edges, RawEdge(source = 0, to_label = "", kind = ""));
var edges : Array[graph.Edge] = new Array[graph.Edge](max_edges, graph.edge(0, 0, ""));
var node_count : Int = 0;
var raw_edge_count : Int = 0;
var edge_count : Int = 0;
var in_blocks : Bool = false;
var current_node : Int = -1;
var start : Int = 0;

while (start < str.length(content)) {
    var end : Int = str.index_of_from(content, "\n", start);
    if (end < 0) {
        end = str.length(content);
    }
    var line : String = str.substring(content, start, end - start);
    var trimmed : String = str.trim(line);

    if (trimmed == "blocks:") {
        in_blocks = true;
    } else {
        if (in_blocks) {
            if (str.ends_with(trimmed, ":")) {
                var label : String = str.substring(trimmed, 0, str.length(trimmed) - 1);
                if (node_count < max_nodes) {
                    nodes[node_count] = layout_node(node_count, label);
                    current_node = node_count;
                    node_count = node_count + 1;
                }
            } else {
                if (current_node >= 0 and str.starts_with(trimmed, "br.")) {
                    raw_edge_count = add_branch_targets(trimmed, current_node, raw_edges, raw_edge_count);
                }
            }
        }
    }
    start = end + 1;
}

var i : Int = 0;
while (i < raw_edge_count and edge_count < max_edges) {
    var to : Int = find_node(nodes, node_count, raw_edges[i].to_label);
    if (to >= 0) {
        edges[edge_count] = graph.edge(raw_edges[i].source, to, raw_edges[i].kind);
        edge_count = edge_count + 1;
    }
    i = i + 1;
}

display.init();
var surface : display.Surface = display.set_mode_with_title("MuLang IR CFG", 1220, 690);
display.maximize(surface);
var font_path : String = "/usr/share/fonts/truetype/tlwg/TlwgMono.ttf";
var title_font : sdl.Font = sdl.load_font(font_path, 32);
var label_font : sdl.Font = sdl.load_font(font_path, 16);
var clock : time.Clock = time.clock(60);
var bg = rgb(19, 22, 27);
var node_fill = rgb(38, 49, 63);
var node_border = rgb(98, 169, 255);
var text_color = rgb(232, 238, 245);
var edge_color = rgba(156, 174, 194, 255);
var back_edge_color = rgba(246, 189, 96, 255);
var title_color = rgb(139, 213, 202);
var running : Bool = true;
var frames : Int = 0;

while (running) {
    var ev = event.poll();
    if (event.is_quit(ev) or event.is_key(ev, event.key_escape())) {
        running = false;
    }

    draw.fill(surface, bg);
    draw.ttf_text(surface, title_color, title_font, 40, 24, "CFG: matmul_shared_f32_kernel");
    draw.ttf_text(surface, text_color, label_font, 40, 66, "nodes");
    draw.ttf_text(surface, text_color, label_font, 120, 66, "edges");

    i = 0;
    while (i < edge_count) {
        if (edges[i].source >= edges[i].to) {
            graph.draw_edge(surface, nodes, edges[i], back_edge_color);
        } else {
            graph.draw_edge(surface, nodes, edges[i], edge_color);
        }
        i = i + 1;
    }

    i = 0;
    while (i < node_count) {
        graph.draw_node_ttf(surface, nodes[i], node_fill, node_border, text_color, label_font);
        i = i + 1;
    }

    display.flip(surface);
    time.tick(clock);
    frames = frames + 1;
    if (1800 < frames) {
        running = false;
    }
}

sdl.destroy_font(label_font);
sdl.destroy_font(title_font);
display.close(surface);
display.quit();
