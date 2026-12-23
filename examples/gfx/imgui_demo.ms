# Dear-ImGui-style immediate mode demo using gui.imgui. Every frame the whole
# window content is rebuilt by widget calls; values live in this file's model
# variables and round-trip through the widgets. Exit via the quit button, Esc,
# or $IMGUI_DEMO_FRAMES frames; $IMGUI_DEMO_SCREENSHOT saves a PNG on exit.

import gui.display as display;
import gui.draw as draw;
import gui.event as event;
import gui.imgui as imgui;
import std.math as math;
import std.process as process;
import std.string as str;
import ui.sdl as sdl;
from gui.color import rgb;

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

def fixed_rem(shown : Int) : Int {
    return shown % 100;
}

def format_fixed2(value : Double) : String {
    var shown : Int = cvtInt(value * 100.0);
    var negative : Bool = shown < 0;
    if (negative) {
        shown = 0 - shown;
    }
    var cents : Int = shown % 100;
    var cents_text : String = "%d" % (cents,);
    if (cents < 10) {
        cents_text = "0" + cents_text;
    }
    var body : String = "%d.%s" % (shown / 100, cents_text);
    if (negative) {
        return "-" + body;
    }
    return body;
}

# application model (the values imgui widgets round-trip through)
var counter : Int = 0;
var show_plot : Bool = true;
var sync_window : Bool = false;
var volume : Int = 65;
var gain : Double = 0.35;
var waveform : Array[Double] = new Array[Double](96);
var frame : Int = 0;

def fill_waveform(t : Int) : Unit {
    var i : Int = 0;
    while (i < waveform.length()) {
        var phase : Double = cvtDouble(i) * 0.2 + cvtDouble(t) * 0.05;
        waveform[i] = math.sin(phase) * 0.6 + math.sin(phase * 3.7) * 0.25;
        i = i + 1;
    }
}

def build_demo_window() : Unit {
    if (imgui.begin_window("demo controls", 60, 60, 430, 330)) {
        imgui.text("immediate mode widgets in mulang");
        imgui.separator();

        if (imgui.button("count +1")) {
            counter = counter + 1;
        }        imgui.same_line();
        if (imgui.button("reset")) {
            counter = 0;
        }
        imgui.text_small("counter: %d   frame: %d" % (counter, frame));

        imgui.separator();
        show_plot = imgui.checkbox("show waveform", show_plot);        sync_window = imgui.checkbox("second window", sync_window);        volume = imgui.slider_int("volume", volume, 0, 100);        gain = imgui.slider_double("gain", gain, 0.0, 1.0);
        imgui.text_small("gain value: %s" % (format_fixed2(gain),));
        imgui.progress(cvtDouble(volume) / 100.0);

        if (imgui.collapsing_header("about")) {
            imgui.text_small("drag the title bar to move this window");
            imgui.text_small("scroll wheel scrolls, the marker collapses");
            imgui.text_small("clicks raise the topmost window");
        }
    }
    imgui.end_window();
}

def build_status_window() : Unit {
    if (not sync_window) {
        return unit;
    }
    if (imgui.begin_window("status", 520, 60, 330, 220)) {
        imgui.text("counter: %d" % (counter,));
        imgui.text("volume: %d" % (volume,));
        imgui.text("gain: %s" % (format_fixed2(gain),));
        imgui.separator();
        if (show_plot) {
            imgui.plot_lines("waveform", waveform, waveform.length(), 90);
        } else {
            imgui.text_small("waveform hidden");
        }
    }
    imgui.end_window();
}

def run() : Unit {
    var auto_frames : Int = 0;
    var frames_text : String = process.environment("IMGUI_DEMO_FRAMES");
    if (frames_text != "") {
        auto_frames = parse_int(frames_text);
    }
    var screenshot : String = process.environment("IMGUI_DEMO_SCREENSHOT");

    display.init();
    var surface : display.Surface = display.set_mode_with_title("Mulang imgui demo", 1000, 640);
    imgui.init(surface);

    var running : Bool = true;
    while (running) {
        var ev = event.poll();
        while (not event.is_none(ev)) {
            if (event.is_quit(ev) or event.is_window_close(ev) or event.is_key(ev, event.key_escape())) {
                running = false;
            }
            imgui.process_event(ev);
            ev = event.poll();
        }

        fill_waveform(frame);
        imgui.new_frame();
        build_demo_window();
        build_status_window();

        draw.fill(surface, rgb(16, 18, 22));
        imgui.render(surface);
        display.flip(surface);
        sdl.delay(16);
        frame = frame + 1;
        if (0 < auto_frames and auto_frames < frame) {
            running = false;
        }
    }

    if (screenshot != "") {
        sdl.save_screenshot(surface.renderer, screenshot);
    }
    imgui.shutdown();
    display.close(surface);
    display.quit();
    print("imgui demo: closed after %d frames" % (frame,));
    print("imgui demo: counter=%d volume=%d show_plot=%s second=%s" % (counter, volume, show_plot, sync_window));
}

run();
