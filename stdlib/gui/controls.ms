module gui.controls;

import gui.draw as draw;
import gui.text_cache as text_cache;
import ui.sdl as sdl;
from gui.color import Color, rgb;
from gui.display import Surface;
from ui.sdl import EventNone, EventQuit, EventWindowClose, EventWindowMoved, EventKeyDown, EventKeyUp, EventMouseDown, EventMouseMove, EventMouseUp, EventMouseWheel, EventWindowResized, EventTextInput;

export data Orientation =
    Horizontal
  | Vertical;

export data Align =
    AlignStart
  | AlignCenter
  | AlignEnd
  | AlignStretch;

export data ButtonState =
    ButtonNormal
  | ButtonHover
  | ButtonPressed
  | ButtonDisabled;

export record Insets {
    top : Int,
    right : Int,
    bottom : Int,
    left : Int
}

export record Bounds {
    x : Int,
    y : Int,
    w : Int,
    h : Int
}

export record Style {
    fill : Color,
    border : Color,
    text : Color,
    hover_fill : Color,
    pressed_fill : Color,
    disabled_fill : Color,
    disabled_text : Color,
    border_width : Int,
    padding : Insets,
    gap : Int
}

export record TextLabel {
    bounds : Bounds,
    text : String,
    font : sdl.Font,
    color : Color,
    align_x : Align,
    align_y : Align,
    padding : Insets
}

export type TextLable = TextLabel;

export record Button {
    bounds : Bounds,
    text : String,
    font : sdl.Font,
    style : Style,
    state : ButtonState,
    enabled : Bool
}

export record ScrollBar {
    bounds : Bounds,
    orientation : Orientation,
    min_value : Int,
    max_value : Int,
    value : Int,
    page_size : Int,
    line_size : Int,
    dragging : Bool,
    drag_offset : Int,
    track_color : Color,
    thumb_color : Color,
    hover_color : Color
}

export record Panel {
    bounds : Bounds,
    padding : Insets,
    gap : Int,
    fill : Color,
    border : Color,
    border_width : Int,
    layer_boundary : Bool
}

export def insets(top : Int, right : Int, bottom : Int, left : Int) : Insets {
    return Insets(top = top, right = right, bottom = bottom, left = left);
}

export def inset_all(value : Int) : Insets {
    return insets(value, value, value, value);
}

export def bounds(x : Int, y : Int, w : Int, h : Int) : Bounds {
    return Bounds(x = x, y = y, w = w, h = h);
}

export def relative_bounds(area : Bounds, origin : Bounds) : Bounds {
    return bounds(area.x - origin.x, area.y - origin.y, area.w, area.h);
}

def max_int(a : Int, b : Int) : Int {
    if (a < b) {
        return b;
    }
    return a;
}

def min_int(a : Int, b : Int) : Int {
    if (a < b) {
        return a;
    }
    return b;
}

def clamp(value : Int, low : Int, high : Int) : Int {
    if (value < low) {
        return low;
    }
    if (high < value) {
        return high;
    }
    return value;
}

def inner_x(area : Bounds, padding : Insets) : Int {
    return area.x + padding.left;
}

def inner_y(area : Bounds, padding : Insets) : Int {
    return area.y + padding.top;
}

def inner_w(area : Bounds, padding : Insets) : Int {
    return max_int(0, area.w - padding.left - padding.right);
}

def inner_h(area : Bounds, padding : Insets) : Int {
    return max_int(0, area.h - padding.top - padding.bottom);
}

export def contains(area : Bounds, x : Int, y : Int) : Bool {
    return area.x <= x and x < area.x + area.w and area.y <= y and y < area.y + area.h;
}

def aligned_x(area : Bounds, width : Int, align : Align, padding : Insets) : Int {
    var available : Int = inner_w(area, padding);
    match align {
        case AlignStart => return inner_x(area, padding);
        case AlignCenter => return inner_x(area, padding) + (available - width) / 2;
        case AlignEnd => return inner_x(area, padding) + available - width;
        case AlignStretch => return inner_x(area, padding);
    }
}

def aligned_y(area : Bounds, height : Int, align : Align, padding : Insets) : Int {
    var available : Int = inner_h(area, padding);
    match align {
        case AlignStart => return inner_y(area, padding);
        case AlignCenter => return inner_y(area, padding) + (available - height) / 2;
        case AlignEnd => return inner_y(area, padding) + available - height;
        case AlignStretch => return inner_y(area, padding);
    }
}

export def default_style() : Style {
    return Style(
        fill = rgb(244, 246, 248),
        border = rgb(126, 137, 148),
        text = rgb(24, 28, 32),
        hover_fill = rgb(232, 238, 246),
        pressed_fill = rgb(210, 222, 236),
        disabled_fill = rgb(220, 224, 228),
        disabled_text = rgb(128, 136, 144),
        border_width = 1,
        padding = insets(8, 12, 8, 12),
        gap = 8
    );
}

export def create_label(x : Int, y : Int, text : String, font : sdl.Font, color : Color) : TextLabel {
    var padding : Insets = inset_all(0);
    return TextLabel(
        bounds = Bounds(x = x, y = y, w = sdl.ttf_text_width(font, text), h = sdl.ttf_text_height(font, text)),
        text = text,
        font = font,
        color = color,
        align_x = AlignStart(),
        align_y = AlignStart(),
        padding = padding
    );
}

export def label_with_bounds(label : TextLabel, area : Bounds) : TextLabel {
    return TextLabel(
        bounds = area,
        text = label.text,
        font = label.font,
        color = label.color,
        align_x = label.align_x,
        align_y = label.align_y,
        padding = label.padding
    );
}

export def label_with_align(label : TextLabel, align_x : Align, align_y : Align) : TextLabel {
    return TextLabel(
        bounds = label.bounds,
        text = label.text,
        font = label.font,
        color = label.color,
        align_x = align_x,
        align_y = align_y,
        padding = label.padding
    );
}

export def label_with_padding(label : TextLabel, padding : Insets) : TextLabel {
    return TextLabel(
        bounds = label.bounds,
        text = label.text,
        font = label.font,
        color = label.color,
        align_x = label.align_x,
        align_y = label.align_y,
        padding = padding
    );
}

export def draw_label(surface : Surface, label : TextLabel) : Unit {
    var text_w : Int = sdl.ttf_text_width(label.font, label.text);
    var text_h : Int = sdl.ttf_text_height(label.font, label.text);
    var x : Int = aligned_x(label.bounds, text_w, label.align_x, label.padding);
    var y : Int = aligned_y(label.bounds, text_h, label.align_y, label.padding);
    draw.ttf_text(surface, label.color, label.font, x, y, label.text);
}

export def draw_label_cached(surface : Surface, cache : text_cache.TextTextureCache, label : TextLabel) : draw.TextDrawResult {
    var text_w : Int = sdl.ttf_text_width(label.font, label.text);
    var text_h : Int = sdl.ttf_text_height(label.font, label.text);
    var x : Int = aligned_x(label.bounds, text_w, label.align_x, label.padding);
    var y : Int = aligned_y(label.bounds, text_h, label.align_y, label.padding);
    return draw.cached_ttf_text(surface, cache, label.color, label.font, x, y, label.text);
}

export def create_button(x : Int, y : Int, text : String, font : sdl.Font, style : Style) : Button {
    var w : Int = sdl.ttf_text_width(font, text) + style.padding.left + style.padding.right;
    var h : Int = sdl.ttf_text_height(font, text) + style.padding.top + style.padding.bottom;
    return Button(
        bounds = Bounds(x = x, y = y, w = w, h = h),
        text = text,
        font = font,
        style = style,
        state = ButtonNormal(),
        enabled = true
    );
}

export def button_with_bounds(button : Button, area : Bounds) : Button {
    return Button(
        bounds = area,
        text = button.text,
        font = button.font,
        style = button.style,
        state = button.state,
        enabled = button.enabled
    );
}

export def button_enabled(button : Button, enabled : Bool) : Button {
    var state : ButtonState = ButtonNormal();
    if (not enabled) {
        state = ButtonDisabled();
    }
    return Button(
        bounds = button.bounds,
        text = button.text,
        font = button.font,
        style = button.style,
        state = state,
        enabled = enabled
    );
}

export def button_with_node_state(button : Button, node_id : Int, hovered_node : Int, pressed_node : Int) : Button {
    if (not button.enabled) {
        return button_enabled(button, false);
    }

    var state : ButtonState = ButtonNormal();
    if (hovered_node == node_id) {
        state = ButtonHover();
    }
    if (pressed_node == node_id) {
        state = ButtonPressed();
    }
    return Button(
        bounds = button.bounds,
        text = button.text,
        font = button.font,
        style = button.style,
        state = state,
        enabled = button.enabled
    );
}

def button_fill(button : Button) : Color {
    match button.state {
        case ButtonNormal => return button.style.fill;
        case ButtonHover => return button.style.hover_fill;
        case ButtonPressed => return button.style.pressed_fill;
        case ButtonDisabled => return button.style.disabled_fill;
    }
}

def button_text_color(button : Button) : Color {
    if (button.enabled) {
        return button.style.text;
    }
    return button.style.disabled_text;
}

export def draw_button(surface : Surface, button : Button) : Unit {
    var text_w : Int = sdl.ttf_text_width(button.font, button.text);
    var text_h : Int = sdl.ttf_text_height(button.font, button.text);
    var x : Int = button.bounds.x + (button.bounds.w - text_w) / 2;
    var y : Int = button.bounds.y + (button.bounds.h - text_h) / 2;

    draw.rect(surface, button_fill(button), button.bounds.x, button.bounds.y, button.bounds.w, button.bounds.h, 0);
    draw.rect(surface, button.style.border, button.bounds.x, button.bounds.y, button.bounds.w, button.bounds.h, button.style.border_width);
    draw.ttf_text(surface, button_text_color(button), button.font, x, y, button.text);
}

export def draw_button_cached(surface : Surface, cache : text_cache.TextTextureCache, button : Button) : draw.TextDrawResult {
    var text_w : Int = sdl.ttf_text_width(button.font, button.text);
    var text_h : Int = sdl.ttf_text_height(button.font, button.text);
    var x : Int = button.bounds.x + (button.bounds.w - text_w) / 2;
    var y : Int = button.bounds.y + (button.bounds.h - text_h) / 2;

    draw.rect(surface, button_fill(button), button.bounds.x, button.bounds.y, button.bounds.w, button.bounds.h, 0);
    draw.rect(surface, button.style.border, button.bounds.x, button.bounds.y, button.bounds.w, button.bounds.h, button.style.border_width);
    return draw.cached_ttf_text(surface, cache, button_text_color(button), button.font, x, y, button.text);
}

export def create_scrollbar(area : Bounds, orientation : Orientation, min_value : Int, max_value : Int, page_size : Int) : ScrollBar {
    return ScrollBar(
        bounds = area,
        orientation = orientation,
        min_value = min_value,
        max_value = max_int(min_value, max_value),
        value = min_value,
        page_size = max_int(1, page_size),
        line_size = 24,
        dragging = false,
        drag_offset = 0,
        track_color = rgb(230, 234, 238),
        thumb_color = rgb(125, 137, 150),
        hover_color = rgb(94, 110, 126)
    );
}

export def scrollbar_with_value(bar : ScrollBar, value : Int) : ScrollBar {
    return ScrollBar(
        bounds = bar.bounds,
        orientation = bar.orientation,
        min_value = bar.min_value,
        max_value = bar.max_value,
        value = clamp(value, bar.min_value, bar.max_value),
        page_size = bar.page_size,
        line_size = bar.line_size,
        dragging = bar.dragging,
        drag_offset = bar.drag_offset,
        track_color = bar.track_color,
        thumb_color = bar.thumb_color,
        hover_color = bar.hover_color
    );
}

export def scrollbar_with_bounds(bar : ScrollBar, area : Bounds) : ScrollBar {
    return ScrollBar(
        bounds = area,
        orientation = bar.orientation,
        min_value = bar.min_value,
        max_value = bar.max_value,
        value = bar.value,
        page_size = bar.page_size,
        line_size = bar.line_size,
        dragging = bar.dragging,
        drag_offset = bar.drag_offset,
        track_color = bar.track_color,
        thumb_color = bar.thumb_color,
        hover_color = bar.hover_color
    );
}

def scrollbar_range(bar : ScrollBar) : Int {
    return max_int(1, bar.max_value - bar.min_value);
}

def scrollbar_track_length(bar : ScrollBar) : Int {
    match bar.orientation {
        case Horizontal => return max_int(1, bar.bounds.w);
        case Vertical => return max_int(1, bar.bounds.h);
    }
}

def scrollbar_thickness(bar : ScrollBar) : Int {
    match bar.orientation {
        case Horizontal => return bar.bounds.h;
        case Vertical => return bar.bounds.w;
    }
}

def scrollbar_thumb_length(bar : ScrollBar) : Int {
    var track : Int = scrollbar_track_length(bar);
    var visible : Int = max_int(1, bar.page_size);
    var total : Int = visible + scrollbar_range(bar);
    var length : Int = track * visible / total;
    return clamp(length, min_int(track, scrollbar_thickness(bar) * 2), track);
}

def scrollbar_thumb_pos(bar : ScrollBar) : Int {
    var track : Int = scrollbar_track_length(bar);
    var thumb : Int = scrollbar_thumb_length(bar);
    var movable : Int = max_int(1, track - thumb);
    return (bar.value - bar.min_value) * movable / scrollbar_range(bar);
}

export def scrollbar_thumb_bounds(bar : ScrollBar) : Bounds {
    var pos : Int = scrollbar_thumb_pos(bar);
    var length : Int = scrollbar_thumb_length(bar);
    match bar.orientation {
        case Horizontal => return Bounds(x = bar.bounds.x + pos, y = bar.bounds.y, w = length, h = bar.bounds.h);
        case Vertical => return Bounds(x = bar.bounds.x, y = bar.bounds.y + pos, w = bar.bounds.w, h = length);
    }
}

def scrollbar_value_from_pos(bar : ScrollBar, pos : Int) : Int {
    var track : Int = scrollbar_track_length(bar);
    var thumb : Int = scrollbar_thumb_length(bar);
    var movable : Int = max_int(1, track - thumb);
    return bar.min_value + clamp(pos, 0, movable) * scrollbar_range(bar) / movable;
}

def scrollbar_with_drag(bar : ScrollBar, value : Int, dragging : Bool, offset : Int) : ScrollBar {
    return ScrollBar(
        bounds = bar.bounds,
        orientation = bar.orientation,
        min_value = bar.min_value,
        max_value = bar.max_value,
        value = clamp(value, bar.min_value, bar.max_value),
        page_size = bar.page_size,
        line_size = bar.line_size,
        dragging = dragging,
        drag_offset = offset,
        track_color = bar.track_color,
        thumb_color = bar.thumb_color,
        hover_color = bar.hover_color
    );
}

def scrollbar_begin_drag(bar : ScrollBar, x : Int, y : Int) : ScrollBar {
    var thumb : Bounds = scrollbar_thumb_bounds(bar);
    var offset : Int = 0;
    var value : Int = bar.value;
    var dragging : Bool = false;

    if (contains(thumb, x, y)) {
        dragging = true;
        match bar.orientation {
            case Horizontal => offset = x - thumb.x;
            case Vertical => offset = y - thumb.y;
        }
    } else {
        if (contains(bar.bounds, x, y)) {
            match bar.orientation {
                case Horizontal => value = scrollbar_value_from_pos(bar, x - bar.bounds.x - scrollbar_thumb_length(bar) / 2);
                case Vertical => value = scrollbar_value_from_pos(bar, y - bar.bounds.y - scrollbar_thumb_length(bar) / 2);
            }
            dragging = true;
            offset = scrollbar_thumb_length(bar) / 2;
        }
    }

    return scrollbar_with_drag(bar, value, dragging, offset);
}

def scrollbar_drag_to(bar : ScrollBar, x : Int, y : Int) : ScrollBar {
    if (not bar.dragging) {
        return bar;
    }

    var pos : Int = 0;
    match bar.orientation {
        case Horizontal => pos = x - bar.bounds.x - bar.drag_offset;
        case Vertical => pos = y - bar.bounds.y - bar.drag_offset;
    }
    return scrollbar_with_value(bar, scrollbar_value_from_pos(bar, pos));
}

def scrollbar_end_drag(bar : ScrollBar) : ScrollBar {
    return scrollbar_with_drag(bar, bar.value, false, 0);
}

export def scrollbar_handle_event(bar : ScrollBar, node_id : Int, target_node : Int, event : sdl.Event) : ScrollBar {
    match event.kind {
        case EventMouseDown => {
            if (target_node == node_id) {
                return scrollbar_begin_drag(bar, event.x, event.y);
            }
            return bar;
        }
        case EventMouseMove => {
            return scrollbar_drag_to(bar, event.x, event.y);
        }
        case EventMouseUp => {
            if (bar.dragging) {
                return scrollbar_end_drag(bar);
            }
            return bar;
        }
        case EventNone => return bar;
        case EventQuit => return bar;
        case EventWindowClose => return bar;
        case EventWindowMoved => return bar;
        case EventKeyDown => return bar;
        case EventKeyUp => return bar;
        case EventMouseWheel => return bar;
        case EventWindowResized => return bar;
        case EventTextInput => return bar;
    }
}

export def scrollbar_scroll_lines(bar : ScrollBar, lines : Int) : ScrollBar {
    return scrollbar_with_value(bar, bar.value + lines * bar.line_size);
}

export def draw_scrollbar(surface : Surface, bar : ScrollBar) : Unit {
    var thumb : Bounds = scrollbar_thumb_bounds(bar);
    var fill : Color = bar.thumb_color;
    if (bar.dragging) {
        fill = bar.hover_color;
    }

    draw.rect(surface, bar.track_color, bar.bounds.x, bar.bounds.y, bar.bounds.w, bar.bounds.h, 0);
    draw.rect(surface, fill, thumb.x, thumb.y, thumb.w, thumb.h, 0);
}

export def create_panel(area : Bounds, fill : Color, border : Color) : Panel {
    return Panel(
        bounds = area,
        padding = inset_all(8),
        gap = 8,
        fill = fill,
        border = border,
        border_width = 1,
        layer_boundary = false
    );
}

export def panel_with_padding(panel : Panel, padding : Insets) : Panel {
    return Panel(
        bounds = panel.bounds,
        padding = padding,
        gap = panel.gap,
        fill = panel.fill,
        border = panel.border,
        border_width = panel.border_width,
        layer_boundary = panel.layer_boundary
    );
}

export def panel_with_gap(panel : Panel, gap : Int) : Panel {
    return Panel(
        bounds = panel.bounds,
        padding = panel.padding,
        gap = gap,
        fill = panel.fill,
        border = panel.border,
        border_width = panel.border_width,
        layer_boundary = panel.layer_boundary
    );
}

export def panel_with_layer_boundary(panel : Panel, layer_boundary : Bool) : Panel {
    return Panel(
        bounds = panel.bounds,
        padding = panel.padding,
        gap = panel.gap,
        fill = panel.fill,
        border = panel.border,
        border_width = panel.border_width,
        layer_boundary = layer_boundary
    );
}

export def panel_relative_to(panel : Panel, origin : Bounds) : Panel {
    return Panel(
        bounds = relative_bounds(panel.bounds, origin),
        padding = panel.padding,
        gap = panel.gap,
        fill = panel.fill,
        border = panel.border,
        border_width = panel.border_width,
        layer_boundary = panel.layer_boundary
    );
}

export def button_relative_to(button : Button, origin : Bounds) : Button {
    return button_with_bounds(button, relative_bounds(button.bounds, origin));
}

export def label_relative_to(label : TextLabel, origin : Bounds) : TextLabel {
    return label_with_bounds(label, relative_bounds(label.bounds, origin));
}

export def scrollbar_relative_to(bar : ScrollBar, origin : Bounds) : ScrollBar {
    return scrollbar_with_bounds(bar, relative_bounds(bar.bounds, origin));
}

export def draw_panel(surface : Surface, panel : Panel) : Unit {
    draw.rect(surface, panel.fill, panel.bounds.x, panel.bounds.y, panel.bounds.w, panel.bounds.h, 0);
    draw.rect(surface, panel.border, panel.bounds.x, panel.bounds.y, panel.bounds.w, panel.bounds.h, panel.border_width);
}

export def layout_hbox(panel : Panel, count : Int) : Array[Bounds] {
    var result : Array[Bounds] = new Array[Bounds](count, Bounds(x = 0, y = 0, w = 0, h = 0));
    if (count < 1) {
        return result;
    }

    var total_gap : Int = panel.gap * (count - 1);
    var each_w : Int = max_int(0, (inner_w(panel.bounds, panel.padding) - total_gap) / count);
    var each_h : Int = inner_h(panel.bounds, panel.padding);
    var x : Int = inner_x(panel.bounds, panel.padding);
    var y : Int = inner_y(panel.bounds, panel.padding);
    var i : Int = 0;
    while (i < count) {
        result[i] = Bounds(x = x, y = y, w = each_w, h = each_h);
        x = x + each_w + panel.gap;
        i = i + 1;
    }
    return result;
}

export def layout_vbox(panel : Panel, count : Int) : Array[Bounds] {
    var result : Array[Bounds] = new Array[Bounds](count, Bounds(x = 0, y = 0, w = 0, h = 0));
    if (count < 1) {
        return result;
    }

    var total_gap : Int = panel.gap * (count - 1);
    var each_w : Int = inner_w(panel.bounds, panel.padding);
    var each_h : Int = max_int(0, (inner_h(panel.bounds, panel.padding) - total_gap) / count);
    var x : Int = inner_x(panel.bounds, panel.padding);
    var y : Int = inner_y(panel.bounds, panel.padding);
    var i : Int = 0;
    while (i < count) {
        result[i] = Bounds(x = x, y = y, w = each_w, h = each_h);
        y = y + each_h + panel.gap;
        i = i + 1;
    }
    return result;
}

export def layout_grid(panel : Panel, rows : Int, cols : Int) : Array[Bounds] {
    var count : Int = rows * cols;
    var result : Array[Bounds] = new Array[Bounds](count, Bounds(x = 0, y = 0, w = 0, h = 0));
    if (rows < 1 or cols < 1) {
        return result;
    }

    var cell_w : Int = max_int(0, (inner_w(panel.bounds, panel.padding) - panel.gap * (cols - 1)) / cols);
    var cell_h : Int = max_int(0, (inner_h(panel.bounds, panel.padding) - panel.gap * (rows - 1)) / rows);
    var row : Int = 0;
    while (row < rows) {
        var col : Int = 0;
        while (col < cols) {
            var index : Int = row * cols + col;
            result[index] = Bounds(
                x = inner_x(panel.bounds, panel.padding) + col * (cell_w + panel.gap),
                y = inner_y(panel.bounds, panel.padding) + row * (cell_h + panel.gap),
                w = cell_w,
                h = cell_h
            );
            col = col + 1;
        }
        row = row + 1;
    }
    return result;
}

export def layout_stack(panel : Panel, count : Int) : Array[Bounds] {
    var result : Array[Bounds] = new Array[Bounds](count, Bounds(x = 0, y = 0, w = 0, h = 0));
    var item : Bounds = Bounds(
        x = inner_x(panel.bounds, panel.padding),
        y = inner_y(panel.bounds, panel.padding),
        w = inner_w(panel.bounds, panel.padding),
        h = inner_h(panel.bounds, panel.padding)
    );
    var i : Int = 0;
    while (i < count) {
        result[i] = item;
        i = i + 1;
    }
    return result;
}

export def layout_border(panel : Panel, top_h : Int, right_w : Int, bottom_h : Int, left_w : Int) : Array[Bounds] {
    var result : Array[Bounds] = new Array[Bounds](5, Bounds(x = 0, y = 0, w = 0, h = 0));
    var x : Int = inner_x(panel.bounds, panel.padding);
    var y : Int = inner_y(panel.bounds, panel.padding);
    var w : Int = inner_w(panel.bounds, panel.padding);
    var h : Int = inner_h(panel.bounds, panel.padding);
    var safe_top : Int = clamp(top_h, 0, h);
    var safe_bottom : Int = clamp(bottom_h, 0, max_int(0, h - safe_top));
    var middle_h : Int = max_int(0, h - safe_top - safe_bottom - panel.gap - panel.gap);
    var safe_left : Int = clamp(left_w, 0, w);
    var safe_right : Int = clamp(right_w, 0, max_int(0, w - safe_left));
    var middle_w : Int = max_int(0, w - safe_left - safe_right - panel.gap - panel.gap);
    var middle_y : Int = y + safe_top + panel.gap;

    result[0] = Bounds(x = x, y = y, w = w, h = safe_top);
    result[1] = Bounds(x = x + w - safe_right, y = middle_y, w = safe_right, h = middle_h);
    result[2] = Bounds(x = x, y = y + h - safe_bottom, w = w, h = safe_bottom);
    result[3] = Bounds(x = x, y = middle_y, w = safe_left, h = middle_h);
    result[4] = Bounds(x = x + safe_left + panel.gap, y = middle_y, w = middle_w, h = middle_h);
    return result;
}
