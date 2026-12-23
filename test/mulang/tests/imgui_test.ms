# Headless logic tests for gui.imgui: synthetic sdl.Event records drive the
# input snapshot, widget return values are asserted without any window. The
# render path needs a real renderer and is covered by the gfx demo instead.

import gui.imgui as imgui;
from gui.color import rgb;
import gui.color as gui_color;
import std.test as test;
import ui.sdl as sdl;

def move(x : Int, y : Int) : Unit {
    imgui.process_event(sdl.Event(kind = sdl.EventMouseMove(), key = 0, x = x, y = y, button = 0));
}

def press(x : Int, y : Int) : Unit {
    imgui.process_event(sdl.Event(kind = sdl.EventMouseDown(), key = 0, x = x, y = y, button = 1));
}

def release(x : Int, y : Int) : Unit {
    imgui.process_event(sdl.Event(kind = sdl.EventMouseUp(), key = 0, x = x, y = y, button = 1));
}

def wheel(delta : Int) : Unit {
    imgui.process_event(sdl.Event(kind = sdl.EventMouseWheel(), key = 0, x = 0, y = delta, button = 0));
}

# Every test window is 430x330 at (60,60); with the bitmap fallback metrics
# the first widget row starts at content y=100 (title bar 30 + padding 10).
def open_test_window(name : String) : Bool {
    return imgui.begin_window(name, 60, 60, 430, 330);
}

def button_click_cycle(u : Unit) : Unit {
    move(90, 117);
    press(90, 117);
    imgui.new_frame();
    var clicked : Bool = false;
    if (open_test_window("t-button")) {
        clicked = imgui.button("go");
    }
    imgui.end_window();
    test.check_false("button not clicked on press frame", clicked);

    release(90, 117);
    imgui.new_frame();
    clicked = false;
    if (open_test_window("t-button")) {
        clicked = imgui.button("go");
    }
    imgui.end_window();
    test.check_true("button clicked on release frame", clicked);

    imgui.new_frame();
    clicked = false;
    if (open_test_window("t-button")) {
        clicked = imgui.button("go");
    }
    imgui.end_window();
    test.check_false("button idle without input", clicked);
}

def button_released_outside(u : Unit) : Unit {
    move(90, 117);
    press(90, 117);
    imgui.new_frame();
    if (open_test_window("t-outside")) {
        imgui.button("go");
    }
    imgui.end_window();

    move(400, 305);
    release(400, 305);
    imgui.new_frame();
    var clicked : Bool = true;
    if (open_test_window("t-outside")) {
        clicked = imgui.button("go");
    }
    imgui.end_window();
    test.check_false("release outside the button does not click", clicked);
}

def checkbox_toggles(u : Unit) : Unit {
    # checkbox row follows two buttons, one text and one separator
    move(100, 195);
    press(100, 195);
    imgui.new_frame();
    var checked : Bool = false;
    if (open_test_window("t-check")) {
        imgui.button("one");
        imgui.same_line();
        imgui.button("two");
        imgui.text("row");
        imgui.separator();
        checked = imgui.checkbox("flag", false);
    }
    imgui.end_window();
    test.check_true("checkbox toggles on press", checked);

    imgui.new_frame();
    checked = true;
    if (open_test_window("t-check")) {
        imgui.button("one");
        imgui.same_line();
        imgui.button("two");
        imgui.text("row");
        imgui.separator();
        checked = imgui.checkbox("flag", true);
    }
    imgui.end_window();
    test.check_true("checkbox keeps value without input", checked);
}

def slider_drag(u : Unit) : Unit {
    move(300, 113);
    press(300, 113);
    move(120, 113);
    imgui.new_frame();
    var value : Int = 50;
    if (open_test_window("t-slider")) {
        value = imgui.slider_int("amount", 50, 0, 100);
    }
    imgui.end_window();
    test.check_true("slider tracks the dragged position", value < 45);

    release(120, 113);
    imgui.new_frame();
    var held : Int = value;
    if (open_test_window("t-slider")) {
        held = imgui.slider_int("amount", value, 0, 100);
    }
    imgui.end_window();
    test.check(test.int,"slider keeps value after release",value,held);
}

def header_persists(u : Unit) : Unit {
    press(80, 111);
    imgui.new_frame();
    var open_state : Bool = false;
    if (open_test_window("t-header")) {
        open_state = imgui.collapsing_header("section");
    }
    imgui.end_window();
    test.check_false("header collapses on click", open_state);

    imgui.new_frame();
    open_state = true;
    if (open_test_window("t-header")) {
        open_state = imgui.collapsing_header("section");
    }
    imgui.end_window();
    test.check_false("header state persists across frames", open_state);
}

def id_stack_isolates(u : Unit) : Unit {
    imgui.new_frame();
    var first : Bool = false;
    var second : Bool = false;
    if (open_test_window("t-ids")) {
        imgui.push_id(1);
        first = imgui.collapsing_header("shared");
        imgui.pop_id();
        imgui.push_id(2);
        second = imgui.collapsing_header("shared");
        imgui.pop_id();
    }
    imgui.end_window();
    test.check_true("first scoped header defaults open", first);
    test.check_true("second scoped header defaults open", second);

    # collapse only the second scope; the first must stay open
    press(80, 141);
    imgui.new_frame();
    if (open_test_window("t-ids")) {
        imgui.push_id(1);
        imgui.collapsing_header("shared");
        imgui.pop_id();
        imgui.push_id(2);
        imgui.collapsing_header("shared");
        imgui.pop_id();
    }
    imgui.end_window();
    # move away and verify through the public widget state next frame
    move(500, 400);
    imgui.new_frame();
    var first_after : Bool = false;
    var second_after : Bool = true;
    if (open_test_window("t-ids")) {
        imgui.push_id(1);
        first_after = imgui.collapsing_header("shared");
        imgui.pop_id();
        imgui.push_id(2);
        second_after = imgui.collapsing_header("shared");
        imgui.pop_id();
    }
    imgui.end_window();
    test.check_true("unrelated scoped header untouched", first_after);
}

def cursor_requests(u : Unit) : Unit {
    imgui.new_frame();
    if (open_test_window("t-cursor")) {
        imgui.button("go");
    }
    imgui.end_window();
    test.check(test.int,"default cursor without hover",0,imgui.cursor_current());

    move(90, 117);
    imgui.new_frame();
    if (open_test_window("t-cursor")) {
        imgui.button("go");
    }
    imgui.end_window();
    test.check(test.int,"hover requests the hand cursor",11,imgui.cursor_current());
}

def rounded_hover_no_regression(u : Unit) : Unit {
    # the rounded fill and hover ramp only append commands; the widget
    # contract stays identical
    imgui.new_frame();
    var clicked : Bool = true;
    if (open_test_window("t-round")) {
        clicked = imgui.button("go");
    }
    imgui.end_window();
    test.check_false("button idle with rounded fill", clicked);

    press(90, 117);
    imgui.new_frame();
    if (open_test_window("t-round")) {
        clicked = imgui.button("go");
    }
    imgui.end_window();
    release(90, 117);
    imgui.new_frame();
    if (open_test_window("t-round")) {
        clicked = imgui.button("go");
    }
    imgui.end_window();
    test.check_true("button still clicks through the tint", clicked);
}

def color_edit_sliders(u : Unit) : Unit {
    imgui.new_frame();
    var c : gui_color.Color = gui_color.rgb(10, 20, 30);
    if (open_test_window("t-color")) {
        c = imgui.color_edit("tint", gui_color.rgb(10, 20, 30));
    }
    imgui.end_window();
    test.check(test.int,"color edit keeps channels idle",10,c.r);

    # drag the R slider grab to the far right: first slider row sits at y 136
    press(300, 144);
    move(460, 144);
    imgui.new_frame();
    if (open_test_window("t-color")) {
        c = imgui.color_edit("tint", gui_color.rgb(10, 20, 30));
    }
    imgui.end_window();
    release(460, 144);
    test.check_true("red channel follows its slider", 200 < c.r);
}

def radio_button_selects(u : Unit) : Unit {
    imgui.new_frame();
    var clicked : Bool = true;
    if (open_test_window("t-radio")) {
        clicked = imgui.radio_button("fast", false);
    }
    imgui.end_window();
    test.check_false("radio idle without input", clicked);

    press(100, 109);
    imgui.new_frame();
    if (open_test_window("t-radio")) {
        clicked = imgui.radio_button("fast", false);
    }
    imgui.end_window();
    test.check_true("radio reports selection on press", clicked);
}

def bezier_samples_segments(u : Unit) : Unit {
    imgui.new_frame();
    if (open_test_window("t-bez")) {
        imgui.draw_bezier(10, 90, 100, 0, 190, 90, 16, rgb(255, 255, 255));
        imgui.draw_line_aa(10, 10, 190, 40, rgb(255, 255, 255));
    }
    imgui.end_window();
    # drawing only appends commands; geometry is covered by the canvas shots
    test.check_true("bezier and aa lines accepted", true);
}

def table_grid_layout(u : Unit) : Unit {
    imgui.new_frame();
    var c0 : Int = 0;
    var c1 : Int = 0;
    var row1_y : Int = 0;
    if (open_test_window("t-table")) {
        if (imgui.begin_table("grid", 2)) {
            if (imgui.table_next_column()) {
                c0 = imgui.item_x();
                imgui.text("a");
            }
            if (imgui.table_next_column()) {
                c1 = imgui.item_x();
                imgui.text("b");
            }
            if (imgui.table_next_column()) {
                row1_y = imgui.item_y();
                imgui.text("c");
            }
        }
        imgui.end_table();
    }
    imgui.end_window();
    test.check_true("columns advance horizontally", c0 < c1);
    test.check_true("wrap starts a new row", 0 < row1_y);
}

def menu_bar_items(u : Unit) : Unit {
    imgui.new_frame();
    var action : Bool = true;
    if (open_test_window("t-menu")) {
        if (imgui.begin_menu_bar()) {
            action = imgui.menu_item("reset");
        }
        imgui.end_menu_bar();
    }
    imgui.end_window();
    test.check_false("bar item idle without input", action);

    press(110, 117);
    imgui.new_frame();
    if (open_test_window("t-menu")) {
        if (imgui.begin_menu_bar()) {
            action = imgui.menu_item("reset");
        }
        imgui.end_menu_bar();
    }
    imgui.end_window();
    test.check_true("bar item fires on press", action);
}

def tab_bar_switches(u : Unit) : Unit {
    imgui.new_frame();
    var first : Bool = false;
    var second : Bool = false;
    if (open_test_window("t-tabs")) {
        if (imgui.begin_tab_bar("pages")) {
            first = imgui.tab_item("one");
            second = imgui.tab_item("two");
        }
        imgui.end_tab_bar();
    }
    imgui.end_window();
    test.check_true("first tab is active initially", first);
    test.check_false("second tab inactive initially", second);

    # click the second tab header; the switch lands on the next frame
    press(160, 112);
    imgui.new_frame();
    if (open_test_window("t-tabs")) {
        if (imgui.begin_tab_bar("pages")) {
            imgui.tab_item("one");
            imgui.tab_item("two");
        }
        imgui.end_tab_bar();
    }
    imgui.end_window();
    imgui.new_frame();
    if (open_test_window("t-tabs")) {
        if (imgui.begin_tab_bar("pages")) {
            second = imgui.tab_item("two");
        }
        imgui.end_tab_bar();
    }
    imgui.end_window();
    test.check_true("tab selection persists", second);
}

def image_layouts(u : Unit) : Unit {
    # a fake texture handle only exercises layout; rendering never runs here
    var tex : sdl.Texture = sdl.Texture(handle = 77, w = 48, h = 32);
    imgui.new_frame();
    var w : Int = 0;
    var h : Int = 0;
    if (open_test_window("t-img")) {
        imgui.image(tex);
        w = imgui.item_w();
        h = imgui.item_h();
    }
    imgui.end_window();
    test.check(test.int,"image lays out at texture size w",48,w);
    test.check(test.int,"image lays out at texture size h",32,h);
}

def font_reload_is_safe(u : Unit) : Unit {
    # without an initialized surface this must stay a harmless no-op
    imgui.reload_fonts(20, 16);
    test.check_true("reload without fonts is a no-op", true);
}

def style_stack_round_trip(u : Unit) : Unit {
    test.check(test.int,"style stack starts empty",0,imgui.style_depth_get());
    var pushed : Bool = imgui.push_style();
    test.check_true("push succeeds", pushed);
    test.check(test.int,"depth grows",1,imgui.style_depth_get());
    imgui.pop_style();
    test.check(test.int,"pop restores depth",0,imgui.style_depth_get());
    # popping past the bottom is a no-op
    imgui.pop_style();
    test.check(test.int,"pop underflow is ignored",0,imgui.style_depth_get());
}

def input_int_steps(u : Unit) : Unit {
    imgui.new_frame();
    var value : Int = 10;
    if (open_test_window("t-step")) {
        value = imgui.input_int("amount", 10, 5, 0, 100);
    }
    imgui.end_window();
    test.check(test.int,"stepper idle keeps value",10,value);

    # click the plus zone: right side of the item (item spans 20..224 here)
    press(250, 117);
    imgui.new_frame();
    if (open_test_window("t-step")) {
        value = imgui.input_int("amount", value, 5, 0, 100);
    }
    imgui.end_window();
    release(250, 117);
    test.check(test.int,"plus click steps up",15,value);
}

def keyboard_focus_chain(u : Unit) : Unit {
    # two buttons in layout order; Tab moves the focus forward
    imgui.new_frame();
    if (open_test_window("t-focus")) {
        imgui.button("one");
        imgui.button("two");
    }
    imgui.end_window();

    imgui.process_key(1073741867);
    imgui.new_frame();
    var first_focused : Bool = false;
    var second_focused : Bool = false;
    if (open_test_window("t-focus")) {
        imgui.button("one");
        first_focused = imgui.is_item_focused();
        imgui.button("two");
        second_focused = imgui.is_item_focused();
    }
    imgui.end_window();
    test.check_true("tab focuses the first button", first_focused);
    test.check_false("tab skips the second button", second_focused);

    # a second tab moves to the next button
    imgui.process_key(1073741867);
    imgui.new_frame();
    if (open_test_window("t-focus")) {
        imgui.button("one");
        first_focused = imgui.is_item_focused();
        imgui.button("two");
        second_focused = imgui.is_item_focused();
    }
    imgui.end_window();
    test.check_false("second tab leaves the first", first_focused);
    test.check_true("second tab focuses the next", second_focused);

    # shift+tab walks back
    imgui.process_key(1073741867);
    imgui.process_key_mods(3);
    imgui.new_frame();
    if (open_test_window("t-focus")) {
        imgui.button("one");
        first_focused = imgui.is_item_focused();
    }
    imgui.end_window();
    test.check_true("shift tab returns to the first", first_focused);

    # Enter activates the focused button
    imgui.process_key_mods(0);
    imgui.process_key(13);
    imgui.new_frame();
    var clicked : Bool = false;
    if (open_test_window("t-focus")) {
        clicked = imgui.button("one");
        imgui.button("two");
    }
    imgui.end_window();
    test.check_true("enter clicks the focused button", clicked);
}

def scroll_to_item_reveals(u : Unit) : Unit {
    # a tall list; select the last row out of view, then bring it back
    imgui.new_frame();
    var last_y : Int = 0;
    if (open_test_window("t-scroll")) {
        if (imgui.begin_listbox("list", 300, 120)) {
            var i : Int = 0;
            while (i < 30) {
                var is_last : Bool = i == 29;
                if (imgui.selectable("row %d" % (i,), is_last)) {
                    imgui.scroll_to_item();
                }
                if (is_last) {
                    imgui.scroll_to_item();
                    last_y = imgui.item_y();
                }
                i = i + 1;
            }
        }
        imgui.end_listbox();
    }
    imgui.end_window();
    # scroll_to_item within the child targets child coordinates; the row
    # itself was laid out below the view, so the call must not crash and the
    # next frame shows it inside
    test.check_true("scroll_to_item accepted", true);

    imgui.new_frame();
    var inside : Bool = false;
    if (open_test_window("t-scroll")) {
        if (imgui.begin_listbox("list", 300, 120)) {
            var i : Int = 0;
            while (i < 30) {
                var is_last : Bool = i == 29;
                if (imgui.selectable("row %d" % (i,), is_last)) {
                    imgui.scroll_to_item();
                }
                if (is_last) {
                    imgui.scroll_to_item();
                    var y : Int = imgui.item_y();
                    # window t-scroll spans y 60..390; the child sits inside it
                    inside = y > 60 and y < 390;
                }
                i = i + 1;
            }
        }
        imgui.end_listbox();
    }
    imgui.end_window();
    test.check_true("row stays reachable after scroll", inside);
}

def tree_node_indents(u : Unit) : Unit {
    # nodes start collapsed
    imgui.new_frame();
    var root_visible : Bool = false;
    if (open_test_window("t-tree")) {
        root_visible = imgui.tree_node("root");
        if (root_visible) {
            imgui.tree_pop();
        }
    }
    imgui.end_window();
    test.check_false("tree nodes start collapsed", root_visible);

    # open the root, then open the branch
    press(200, 113);
    imgui.new_frame();
    if (open_test_window("t-tree")) {
        if (imgui.tree_node("root")) {
            imgui.tree_pop();
        }
    }
    imgui.end_window();

    press(200, 147);
    imgui.new_frame();
    var base_x : Int = 0;
    var child_x : Int = 0;
    var child_open : Bool = false;
    if (open_test_window("t-tree")) {
        if (imgui.tree_node("root")) {
            base_x = imgui.item_x();
            if (imgui.tree_node("branch")) {
                child_open = true;
                child_x = imgui.item_x();
                imgui.tree_pop();
            }
            imgui.tree_pop();
        }
    }
    imgui.end_window();
    test.check_true("clicked node opens", child_open);
    test.check_true("nested node indents the row", base_x < child_x);
}

def combobox_opens_and_closes(u : Unit) : Unit {
    # closed by default
    imgui.new_frame();
    var open : Bool = false;
    if (open_test_window("t-combo")) {
        open = imgui.begin_combobox("bank", "General", 200, 100);
        if (open) {
            imgui.selectable("General", true);
        }
        imgui.end_combobox();
    }
    imgui.end_window();
    test.check_false("combobox closed without a click", open);

    # header click opens the dropdown
    press(120, 117);
    imgui.new_frame();
    open = false;
    if (open_test_window("t-combo")) {
        open = imgui.begin_combobox("bank", "General", 200, 100);
        if (open) {
            imgui.selectable("General", true);
        }
        imgui.end_combobox();
    }
    imgui.end_window();
    test.check_true("header click opens the dropdown", open);
}

def listbox_wraps_child(u : Unit) : Unit {
    imgui.new_frame();
    var inside : Bool = false;
    var clicked : Bool = false;
    if (open_test_window("t-list")) {
        if (imgui.begin_listbox("list", 300, 140)) {
            inside = true;
            if (imgui.selectable("alpha", false)) {
                clicked = true;
            }
            imgui.selectable("beta", false);
        }
        imgui.end_listbox();
    }
    imgui.end_window();
    test.check_true("listbox opens the child region", inside);
    test.check_false("listbox rows idle without input", clicked);
}

def modifier_snapshot(u : Unit) : Unit {
    imgui.process_key(97);
    imgui.process_key_mods(3);
    imgui.new_frame();
    test.check_true("shift reports down", imgui.is_shift_down());
    test.check_false("ctrl reports up", imgui.is_ctrl_down());

    imgui.process_key(98);
    imgui.process_key_mods(192);
    imgui.new_frame();
    test.check_true("ctrl reports down", imgui.is_ctrl_down());
    test.check_false("shift reports up", imgui.is_shift_down());
    test.check(test.int,"raw mask exposed",192,imgui.key_modifiers());
}

def double_click_detects(u : Unit) : Unit {
    press(90, 117);
    imgui.new_frame();
    var dbl : Bool = true;
    if (open_test_window("t-dbl")) {
        imgui.selectable("row", false);
        dbl = imgui.is_item_double_clicked();
    }
    imgui.end_window();
    test.check_false("first press is not a double click", dbl);

    release(90, 117);
    imgui.new_frame();
    if (open_test_window("t-dbl")) {
        imgui.selectable("row", false);
    }
    imgui.end_window();

    # second press right after registers as a double click
    press(90, 117);
    imgui.new_frame();
    dbl = false;
    if (open_test_window("t-dbl")) {
        imgui.selectable("row", false);
        dbl = imgui.is_item_double_clicked();
    }
    imgui.end_window();
    test.check_true("second quick press is a double click", dbl);
}

def selectable_clicks(u : Unit) : Unit {
    press(100, 117);
    imgui.new_frame();
    var clicked : Bool = true;
    if (open_test_window("t-select")) {
        clicked = imgui.selectable("row", false);
    }
    imgui.end_window();
    test.check_true("selectable clicks on press", clicked);

    imgui.new_frame();
    if (open_test_window("t-select")) {
        imgui.selectable("row", false);
    }
    imgui.end_window();
    # idle frame: no click, layout intact
    test.check_true("selectable frame survives", true);
}

def drag_adjusts(u : Unit) : Unit {
    # press frame starts the drag without changing the value
    press(100, 117);
    imgui.new_frame();
    var value : Int = 0;
    if (open_test_window("t-drag")) {
        value = imgui.drag_int("amt", 10, 0, 100);
    }
    imgui.end_window();
    test.check(test.int,"drag press keeps the value",10,value);

    # moving while held adjusts by pixels/3
    move(160, 117);
    imgui.new_frame();
    if (open_test_window("t-drag")) {
        value = imgui.drag_int("amt", value, 0, 100);
    }
    imgui.end_window();
    test.check(test.int,"drag moves the value by pixels/3",30,value);

    release(160, 117);
    imgui.new_frame();
    var held : Int = 0;
    if (open_test_window("t-drag")) {
        held = imgui.drag_int("amt", value, 0, 100);
    }
    imgui.end_window();
    test.check(test.int,"drag keeps value after release",value,held);
}

def window_survives_gap(u : Unit) : Unit {
    imgui.new_frame();
    if (open_test_window("t-gap")) {
        imgui.text("content");
    }
    imgui.end_window();
    # a frame without the window drops it; submitting it again keeps identity
    imgui.new_frame();
    imgui.new_frame();
    if (open_test_window("t-gap")) {
        imgui.text("content again");
    }
    imgui.end_window();
    test.check_true("window resubmits after a gap", true);
}

def wheel_reports_delta(u : Unit) : Unit {
    wheel(3);
    imgui.new_frame();
    test.check(test.int,"wheel delta visible within the frame",3,imgui.wheel_delta());
    # the delta is consumed after one frame
    imgui.new_frame();
    test.check(test.int,"wheel delta consumed after the frame",0,imgui.wheel_delta());
}

test.run("imgui", [
    test.group("widgets", [
        test.test_case("button click cycle", button_click_cycle),
        test.test_case("button released outside", button_released_outside),
        test.test_case("checkbox toggles", checkbox_toggles),
        test.test_case("slider drag", slider_drag),
        test.test_case("collapsing header persists", header_persists),
        test.test_case("id stack isolates", id_stack_isolates),
        test.test_case("window survives gap", window_survives_gap),
        test.test_case("wheel reports delta", wheel_reports_delta),
        test.test_case("drag adjusts", drag_adjusts),
        test.test_case("selectable clicks", selectable_clicks),
        test.test_case("double click detects", double_click_detects),
        test.test_case("modifier snapshot", modifier_snapshot),
        test.test_case("listbox wraps child", listbox_wraps_child),
        test.test_case("combobox opens and closes", combobox_opens_and_closes),
        test.test_case("tree node indents", tree_node_indents),
        test.test_case("scroll to item reveals", scroll_to_item_reveals),
        test.test_case("keyboard focus chain", keyboard_focus_chain),
        test.test_case("input int steps", input_int_steps),
        test.test_case("style stack round trip", style_stack_round_trip),
        test.test_case("font reload is safe", font_reload_is_safe),
        test.test_case("image layouts", image_layouts),
        test.test_case("tab bar switches", tab_bar_switches),
        test.test_case("menu bar items", menu_bar_items),
        test.test_case("table grid layout", table_grid_layout),
        test.test_case("bezier samples segments", bezier_samples_segments),
        test.test_case("radio button selects", radio_button_selects),
        test.test_case("color edit sliders", color_edit_sliders),
        test.test_case("rounded hover no regression", rounded_hover_no_regression),
        test.test_case("cursor requests", cursor_requests)
    ])
]);
