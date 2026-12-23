import gui.display as display;
import gui.draw as draw;
import gui.event as event;
import gui.time as time;
from gui.color import rgb, rgba;

display.init();

var surface : display.Surface = display.set_mode_with_title("MuLang GUI Demo", 640, 360);
var clock : time.Clock = time.clock(60);
var background = rgb(18, 24, 38);
var line_color = rgb(120, 170, 255);
var circle_color = rgb(245, 201, 92);
var square_color = rgb(232, 92, 70);
var frame_color = rgba(80, 180, 120, 255);
var running : Bool = true;
var x : Int = 40;
var y : Int = 130;
var dx : Int = 4;
var circle_x : Int = 500;
var circle_y : Int = 90;
var dragging : Bool = false;
var drag_offset_x : Int = 0;
var drag_offset_y : Int = 0;
var frames : Int = 0;

while (running) {
    var ev = event.poll();

    if (event.is_quit(ev)) {
        running = false;
    }

    if (event.is_mouse_down(ev)) {
        if (ev.button == 1 and x < ev.x + 1 and ev.x < x + 90 and y < ev.y + 1 and ev.y < y + 90) {
            dragging = true;
            drag_offset_x = ev.x - x;
            drag_offset_y = ev.y - y;
        }
    }

    if (event.is_mouse_move(ev) and dragging) {
        x = ev.x - drag_offset_x;
        y = ev.y - drag_offset_y;
    }

    if (event.is_mouse_up(ev) and ev.button == 1) {
        dragging = false;
    }

    if (not dragging) {
        x = x + dx;
        if (x < 20) {
            x = 20;
            dx = 0 - dx;
        }
        if (510 < x) {
            x = 510;
            dx = 0 - dx;
        }
    }

    draw.fill(surface, background);
    draw.line(surface, line_color, x + 45, y + 45, circle_x, circle_y);
    draw.circle(surface, circle_color, circle_x, circle_y, 36, 4);
    draw.square(surface, square_color, x, y, 90, 0);
    draw.rect(surface, frame_color, 48, 280, 180, 24, 3);
    display.flip(surface);

    frames = frames + 1;
    if (600 < frames) {
        running = false;
    }

    time.tick(clock);
}

display.close(surface);
display.quit();
