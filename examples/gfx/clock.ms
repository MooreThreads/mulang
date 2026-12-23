import gui.display as display;
import gui.draw as draw;
import gui.event as event;
import gui.time as time;
import std.math as math;
import std.time as std_time;
from gui.color import Color, rgb, rgba;

def hand_end_x(center_x : Int, length : Int, angle_degrees : Double) : Int {
    return center_x + cvtInt(math.cos(math.radians(angle_degrees - 90.0)) * cvtDouble(length));
}

def hand_end_y(center_y : Int, length : Int, angle_degrees : Double) : Int {
    return center_y + cvtInt(math.sin(math.radians(angle_degrees - 90.0)) * cvtDouble(length));
}

def draw_hand(
    surface : display.Surface,
    color : Color,
    center_x : Int,
    center_y : Int,
    length : Int,
    angle_degrees : Double,
    thickness : Int
) : Unit {
    var end_x : Int = hand_end_x(center_x, length, angle_degrees);
    var end_y : Int = hand_end_y(center_y, length, angle_degrees);
    var half : Int = thickness / 2;
    var offset : Int = 0 - half;

    while (offset < thickness - half) {
        draw.line(surface, color, center_x + offset, center_y, end_x + offset, end_y);
        draw.line(surface, color, center_x, center_y + offset, end_x, end_y + offset);
        offset = offset + 1;
    }
}

def draw_ticks(
    surface : display.Surface,
    center_x : Int,
    center_y : Int,
    radius : Int,
    minute_color : Color,
    hour_color : Color
) : Unit {
    var i : Int = 0;
    while (i < 60) {
        var angle : Double = cvtDouble(i) * 6.0;
        var outer_x : Int = hand_end_x(center_x, radius - 6, angle);
        var outer_y : Int = hand_end_y(center_y, radius - 6, angle);
        if ((i % 5) == 0) {
            var inner_x : Int = hand_end_x(center_x, radius - 22, angle);
            var inner_y : Int = hand_end_y(center_y, radius - 22, angle);
            draw.line(surface, hour_color, inner_x, inner_y, outer_x, outer_y);
        } else {
            var inner_x : Int = hand_end_x(center_x, radius - 14, angle);
            var inner_y : Int = hand_end_y(center_y, radius - 14, angle);
            draw.line(surface, minute_color, inner_x, inner_y, outer_x, outer_y);
        }
        i = i + 1;
    }
}

display.init();

var surface : display.Surface = display.set_mode_with_title("MuLang Clock", 520, 520);
var clock : time.Clock = time.clock(10);
var background : Color = rgb(243, 238, 228);
var face_color : Color = rgb(38, 53, 77);
var minute_mark_color : Color = rgb(113, 129, 150);
var hour_mark_color : Color = rgb(58, 78, 104);
var hour_hand_color : Color = rgb(49, 69, 94);
var minute_hand_color : Color = rgb(74, 94, 120);
var second_hand_color : Color = rgb(210, 78, 74);
var center_color : Color = rgba(38, 53, 77, 255);
var running : Bool = true;
var frames : Int = 0;
var center_x : Int = 260;
var center_y : Int = 260;
var radius : Int = 190;

while (running) {
    var pumping : Bool = true;
    while (pumping) {
        var ev = event.poll();
        if (event.is_none(ev)) {
            pumping = false;
        }
        if (event.is_quit(ev)) {
            running = false;
            pumping = false;
        }
    }

    var now : std_time.LocalTime = std_time.now();
    var second_value : Double = cvtDouble(now.second) + cvtDouble(now.millisecond) / 1000.0;
    var minute_value : Double = cvtDouble(now.minute) + second_value / 60.0;
    var hour_value : Double = cvtDouble(now.hour % 12) + minute_value / 60.0;
    var second_angle : Double = second_value * 6.0;
    var minute_angle : Double = minute_value * 6.0;
    var hour_angle : Double = hour_value * 30.0;

    draw.fill(surface, background);
    draw.circle(surface, face_color, center_x, center_y, radius, 5);
    draw_ticks(surface, center_x, center_y, radius, minute_mark_color, hour_mark_color);
    draw_hand(surface, hour_hand_color, center_x, center_y, radius - 92, hour_angle, 5);
    draw_hand(surface, minute_hand_color, center_x, center_y, radius - 52, minute_angle, 3);
    draw_hand(surface, second_hand_color, center_x, center_y, radius - 34, second_angle, 1);
    draw.circle(surface, center_color, center_x, center_y, 8, 0);
    display.flip(surface);

    frames = frames + 1;
    if (100 < frames) {
        running = false;
    }

    time.tick(clock);
}

display.close(surface);
display.quit();
