module gui.textbox;

import gui.draw as canvas;
import ui.sdl as sdl;
from gui.color import Color;
from gui.display import Surface;

export record TextBox {
    x : Int,
    y : Int,
    w : Int,
    h : Int,
    padding_x : Int,
    padding_y : Int,
    border_width : Int,
    text : String,
    font : sdl.Font,
    fill : Color,
    border : Color,
    text_color : Color
}

def measured_width(font : sdl.Font, text : String, padding_x : Int) : Int {
    return sdl.ttf_text_width(font, text) + padding_x + padding_x;
}

def measured_height(font : sdl.Font, text : String, padding_y : Int) : Int {
    return sdl.ttf_text_height(font, text) + padding_y + padding_y;
}

export def create(
    x : Int,
    y : Int,
    text : String,
    font : sdl.Font,
    fill : Color,
    border : Color,
    text_color : Color,
    padding_x : Int,
    padding_y : Int,
    border_width : Int
) : TextBox {
    return TextBox(
        x = x,
        y = y,
        w = measured_width(font, text, padding_x),
        h = measured_height(font, text, padding_y),
        padding_x = padding_x,
        padding_y = padding_y,
        border_width = border_width,
        text = text,
        font = font,
        fill = fill,
        border = border,
        text_color = text_color
    );
}

export def with_text(box : TextBox, text : String) : TextBox {
    return TextBox(
        x = box.x,
        y = box.y,
        w = measured_width(box.font, text, box.padding_x),
        h = measured_height(box.font, text, box.padding_y),
        padding_x = box.padding_x,
        padding_y = box.padding_y,
        border_width = box.border_width,
        text = text,
        font = box.font,
        fill = box.fill,
        border = box.border,
        text_color = box.text_color
    );
}

export def with_font(box : TextBox, font : sdl.Font) : TextBox {
    return TextBox(
        x = box.x,
        y = box.y,
        w = measured_width(font, box.text, box.padding_x),
        h = measured_height(font, box.text, box.padding_y),
        padding_x = box.padding_x,
        padding_y = box.padding_y,
        border_width = box.border_width,
        text = box.text,
        font = font,
        fill = box.fill,
        border = box.border,
        text_color = box.text_color
    );
}

export def move(box : TextBox, x : Int, y : Int) : TextBox {
    return TextBox(
        x = x,
        y = y,
        w = box.w,
        h = box.h,
        padding_x = box.padding_x,
        padding_y = box.padding_y,
        border_width = box.border_width,
        text = box.text,
        font = box.font,
        fill = box.fill,
        border = box.border,
        text_color = box.text_color
    );
}

export def draw(surface : Surface, box : TextBox) : Unit {
    var text_w : Int = sdl.ttf_text_width(box.font, box.text);
    var text_h : Int = sdl.ttf_text_height(box.font, box.text);
    var text_x : Int = box.x + (box.w - text_w) / 2;
    var text_y : Int = box.y + (box.h - text_h) / 2;

    canvas.rect(surface, box.fill, box.x, box.y, box.w, box.h, 0);
    canvas.rect(surface, box.border, box.x, box.y, box.w, box.h, box.border_width);
    canvas.ttf_text(surface, box.text_color, box.font, text_x, text_y, box.text);
}

export def draw_box(surface : Surface, box : TextBox) : Unit {
    draw(surface, box);
}
