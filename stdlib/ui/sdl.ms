module ui.sdl;

export data EventKind =
    EventNone
  | EventQuit
  | EventWindowClose
  | EventWindowMoved
  | EventKeyDown
  | EventKeyUp
  | EventMouseMove
  | EventMouseDown
  | EventMouseUp
  | EventMouseWheel
  | EventWindowResized
  | EventTextInput;

export record Window {
    handle : Int
}

export record Renderer {
    handle : Int
}

export record Font {
    handle : Int
}

export record Texture {
    handle : Int,
    w : Int,
    h : Int
}

export record Event {
    kind : EventKind,
    key : Int,
    x : Int,
    y : Int,
    button : Int
}

export def event_none() : EventKind {
    return EventNone();
}

export def event_quit() : EventKind {
    return EventQuit();
}

export def event_window_close() : EventKind {
    return EventWindowClose();
}

export def event_window_moved() : EventKind {
    return EventWindowMoved();
}

export def event_key_down() : EventKind {
    return EventKeyDown();
}

export def event_key_up() : EventKind {
    return EventKeyUp();
}

export def event_mouse_move() : EventKind {
    return EventMouseMove();
}

export def event_mouse_down() : EventKind {
    return EventMouseDown();
}

export def event_mouse_up() : EventKind {
    return EventMouseUp();
}

def event_kind_from_raw(raw_kind : Int) : EventKind {
    if (raw_kind == 1) {
        return EventQuit();
    }
    if (raw_kind == 7) {
        return EventWindowClose();
    }
    if (raw_kind == 8) {
        return EventWindowMoved();
    }
    if (raw_kind == 2) {
        return EventKeyDown();
    }
    if (raw_kind == 3) {
        return EventKeyUp();
    }
    if (raw_kind == 4) {
        return EventMouseMove();
    }
    if (raw_kind == 5) {
        return EventMouseDown();
    }
    if (raw_kind == 6) {
        return EventMouseUp();
    }
    if (raw_kind == 9) {
        return EventMouseWheel();
    }
    if (raw_kind == 10) {
        return EventWindowResized();
    }
    if (raw_kind == 11) {
        return EventTextInput();
    }
    return EventNone();
}

export extern def init() : Unit;
export extern def shutdown() : Unit;

extern def create_window_raw(title : String, width : Int, height : Int) : Int;
extern def destroy_window_raw(window_handle : Int) : Unit;
extern def maximize_window_raw(window_handle : Int) : Unit;

extern def create_renderer_raw(window_handle : Int) : Int;
extern def destroy_renderer_raw(renderer_handle : Int) : Unit;

extern def load_font_raw(path : String, size : Int) : Int;
extern def destroy_font_raw(font_handle : Int) : Unit;
extern def ttf_text_width_raw(font_handle : Int, text : String) : Int;
extern def ttf_text_height_raw(font_handle : Int, text : String) : Int;

extern def poll_event_raw() : Int;
extern def wait_event_raw() : Int;
extern def event_key_raw() : Int;
extern def event_x_raw() : Int;
extern def event_y_raw() : Int;
extern def event_button_raw() : Int;

export extern def delay(ms : Int) : Unit;

extern def set_draw_color_raw(renderer_handle : Int, r : Int, g : Int, b : Int, a : Int) : Unit;
extern def clear_raw(renderer_handle : Int) : Unit;
extern def draw_line_raw(renderer_handle : Int, x1 : Int, y1 : Int, x2 : Int, y2 : Int) : Unit;
extern def draw_circle_raw(renderer_handle : Int, x : Int, y : Int, radius : Int, width : Int) : Unit;
extern def fill_rect_raw(renderer_handle : Int, x : Int, y : Int, w : Int, h : Int) : Unit;
extern def fill_circle_raw(renderer_handle : Int, x : Int, y : Int, radius : Int) : Unit;
extern def draw_text_raw(renderer_handle : Int, x : Int, y : Int, scale : Int, text : String) : Unit;
extern def draw_ttf_text_raw(renderer_handle : Int, font_handle : Int, x : Int, y : Int, text : String) : Unit;
extern def create_ttf_text_texture_raw(renderer_handle : Int, font_handle : Int, r : Int, g : Int, b : Int, a : Int, text : String) : Int;
extern def create_target_texture_raw(renderer_handle : Int, width : Int, height : Int) : Int;
extern def destroy_texture_raw(texture_handle : Int) : Unit;
extern def set_texture_target_raw(renderer_handle : Int, texture_handle : Int) : Unit;
extern def reset_render_target_raw(renderer_handle : Int) : Unit;
extern def draw_texture_raw(renderer_handle : Int, texture_handle : Int, x : Int, y : Int, w : Int, h : Int) : Unit;
extern def present_rgbx_frame_raw(renderer_handle : Int, width : Int, height : Int, scale : Int, pixels : String) : Unit;
extern def present_raw(renderer_handle : Int) : Unit;
extern def save_screenshot_raw(renderer_handle : Int, path : String) : Unit;
extern def set_clip_rect_raw(renderer_handle : Int, x : Int, y : Int, w : Int, h : Int) : Unit;
extern def clear_clip_rect_raw(renderer_handle : Int) : Unit;
extern def event_text_raw() : String;
extern def event_mods_raw() : Int;
extern def ticks_raw() : Int;
extern def clipboard_text_raw() : String;
extern def enable_blend_raw(renderer_handle : Int) : Unit;
extern def set_system_cursor_raw(kind : Int) : Unit;

export def create_window(title : String, width : Int, height : Int) : Window {
    return Window(handle = create_window_raw(title, width, height));
}

export def destroy_window(window : Window) : Unit {
    destroy_window_raw(window.handle);
}

export def maximize_window(window : Window) : Unit {
    maximize_window_raw(window.handle);
}

export def create_renderer(window : Window) : Renderer {
    return Renderer(handle = create_renderer_raw(window.handle));
}

export def destroy_renderer(renderer : Renderer) : Unit {
    destroy_renderer_raw(renderer.handle);
}

export def load_font(path : String, size : Int) : Font {
    return Font(handle = load_font_raw(path, size));
}

export def destroy_font(font : Font) : Unit {
    destroy_font_raw(font.handle);
}

export def ttf_text_width(font : Font, text : String) : Int {
    return ttf_text_width_raw(font.handle, text);
}

export def ttf_text_height(font : Font, text : String) : Int {
    return ttf_text_height_raw(font.handle, text);
}

def event_from_raw(raw_kind : Int) : Event {
    return Event(
        kind = event_kind_from_raw(raw_kind),
        key = event_key_raw(),
        x = event_x_raw(),
        y = event_y_raw(),
        button = event_button_raw()
    );
}

export def poll_event() : Event {
    return event_from_raw(poll_event_raw());
}

export def wait_event() : Event {
    return event_from_raw(wait_event_raw());
}

export def set_draw_color(renderer : Renderer, r : Int, g : Int, b : Int, a : Int) : Unit {
    set_draw_color_raw(renderer.handle, r, g, b, a);
}

export def clear(renderer : Renderer) : Unit {
    clear_raw(renderer.handle);
}

export def draw_line(renderer : Renderer, x1 : Int, y1 : Int, x2 : Int, y2 : Int) : Unit {
    draw_line_raw(renderer.handle, x1, y1, x2, y2);
}

export def draw_circle(renderer : Renderer, x : Int, y : Int, radius : Int, width : Int) : Unit {
    draw_circle_raw(renderer.handle, x, y, radius, width);
}

export def fill_rect(renderer : Renderer, x : Int, y : Int, w : Int, h : Int) : Unit {
    fill_rect_raw(renderer.handle, x, y, w, h);
}

export def fill_circle(renderer : Renderer, x : Int, y : Int, radius : Int) : Unit {
    fill_circle_raw(renderer.handle, x, y, radius);
}

export def draw_text(renderer : Renderer, x : Int, y : Int, scale : Int, text : String) : Unit {
    draw_text_raw(renderer.handle, x, y, scale, text);
}

export def draw_ttf_text(renderer : Renderer, font : Font, x : Int, y : Int, text : String) : Unit {
    draw_ttf_text_raw(renderer.handle, font.handle, x, y, text);
}

export def create_ttf_text_texture(renderer : Renderer, font : Font, r : Int, g : Int, b : Int, a : Int, text : String) : Texture {
    return Texture(
        handle = create_ttf_text_texture_raw(renderer.handle, font.handle, r, g, b, a, text),
        w = ttf_text_width(font, text),
        h = ttf_text_height(font, text)
    );
}

export def create_target_texture(renderer : Renderer, width : Int, height : Int) : Texture {
    return Texture(
        handle = create_target_texture_raw(renderer.handle, width, height),
        w = width,
        h = height
    );
}

export def destroy_texture(texture : Texture) : Unit {
    destroy_texture_raw(texture.handle);
}

export def set_texture_target(renderer : Renderer, texture : Texture) : Unit {
    set_texture_target_raw(renderer.handle, texture.handle);
}

export def reset_render_target(renderer : Renderer) : Unit {
    reset_render_target_raw(renderer.handle);
}

export def draw_texture(renderer : Renderer, texture : Texture, x : Int, y : Int) : Unit {
    draw_texture_raw(renderer.handle, texture.handle, x, y, texture.w, texture.h);
}

export def present_rgbx_frame(renderer : Renderer, width : Int, height : Int, scale : Int, pixels : String) : Unit {
    present_rgbx_frame_raw(renderer.handle, width, height, scale, pixels);
}

export def present(renderer : Renderer) : Unit {
    present_raw(renderer.handle);
}

export def save_screenshot(renderer : Renderer, path : String) : Unit {
    save_screenshot_raw(renderer.handle, path);
}

export def set_clip_rect(renderer : Renderer, x : Int, y : Int, w : Int, h : Int) : Unit {
    set_clip_rect_raw(renderer.handle, x, y, w, h);
}

export def clear_clip_rect(renderer : Renderer) : Unit {
    clear_clip_rect_raw(renderer.handle);
}

export def event_text() : String {
    return event_text_raw();
}

export def event_mods() : Int {
    return event_mods_raw();
}

export def ticks() : Int {
    return ticks_raw();
}

export def clipboard_text() : String {
    return clipboard_text_raw();
}

export def enable_blend(renderer : Renderer) : Unit {
    enable_blend_raw(renderer.handle);
}

export def set_system_cursor(kind : Int) : Unit {
    set_system_cursor_raw(kind);
}
