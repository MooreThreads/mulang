module gui.graph;

import gui.draw as draw;
import ui.sdl as sdl;
from gui.color import Color;
from gui.display import Surface;

export record Node {
    label : String,
    x : Int,
    y : Int,
    w : Int,
    h : Int
}

export record Edge {
    source : Int,
    to : Int,
    kind : String
}

export def node(label : String, x : Int, y : Int, w : Int, h : Int) : Node {
    return Node(label = label, x = x, y = y, w = w, h = h);
}

export def edge(source : Int, to : Int, kind : String) : Edge {
    return Edge(source = source, to = to, kind = kind);
}

def sign(value : Int) : Int {
    if (value < 0) {
        return -1;
    }
    if (0 < value) {
        return 1;
    }
    return 0;
}

export def draw_arrow(surface : Surface, color : Color, x1 : Int, y1 : Int, x2 : Int, y2 : Int) : Unit {
    draw.line(surface, color, x1, y1, x2, y2);

    var dx : Int = sign(x2 - x1);
    var dy : Int = sign(y2 - y1);
    if (dx == 0 and dy == 0) {
        return unit;
    }

    var ax : Int = x2 - dx * 12;
    var ay : Int = y2 - dy * 12;
    if (dx == 0) {
        draw.line(surface, color, x2, y2, ax - 6, ay);
        draw.line(surface, color, x2, y2, ax + 6, ay);
        return unit;
    }
    if (dy == 0) {
        draw.line(surface, color, x2, y2, ax, ay - 6);
        draw.line(surface, color, x2, y2, ax, ay + 6);
        return unit;
    }
    draw.line(surface, color, x2, y2, ax - dx * 5, ay);
    draw.line(surface, color, x2, y2, ax, ay - dy * 5);
}

export def draw_node(surface : Surface, item : Node, fill : Color, border : Color, text_color : Color) : Unit {
    draw.rect(surface, fill, item.x, item.y, item.w, item.h, 0);
    draw.rect(surface, border, item.x, item.y, item.w, item.h, 2);
    draw.text(surface, text_color, item.x + 8, item.y + 10, 2, item.label);
}

export def draw_node_ttf(surface : Surface, item : Node, fill : Color, border : Color, text_color : Color, font : sdl.Font) : Unit {
    draw.rect(surface, fill, item.x, item.y, item.w, item.h, 0);
    draw.rect(surface, border, item.x, item.y, item.w, item.h, 2);
    draw.ttf_text(surface, text_color, font, item.x + 8, item.y + 12, item.label);
}

export def draw_edge(surface : Surface, nodes : Array[Node], item : Edge, color : Color) : Unit {
    var from_node : Node = nodes[item.source];
    var to_node : Node = nodes[item.to];
    var x1 : Int = from_node.x + from_node.w / 2;
    var y1 : Int = from_node.y + from_node.h;
    var x2 : Int = to_node.x + to_node.w / 2;
    var y2 : Int = to_node.y;

    if (to_node.y < from_node.y) {
        y1 = from_node.y;
        y2 = to_node.y + to_node.h;
    }
    draw_arrow(surface, color, x1, y1, x2, y2);
}
