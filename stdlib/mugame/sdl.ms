module mugame.sdl;

# Low-level SDL3 bindings for mugame. Applications normally import
# mugame.display / mugame.draw / mugame.event instead of this module.

from std.tensor import F32;

export data EventKind =
    NoEvent
  | Quit
  | WindowClose
  | WindowResize
  | WindowFocusGained
  | WindowFocusLost
  | KeyDown
  | KeyUp
  | TextInput
  | MouseMove
  | MouseDown
  | MouseUp
  | MouseWheel;

export record Window {
    handle : Int
}

export record Renderer {
    handle : Int
}

export record Texture {
    handle : Int,
    width : Int,
    height : Int
}

export record Font {
    handle : Int
}

export record Event {
    kind : EventKind,
    key : Int,
    scancode : Int,
    mod : Int,
    repeat : Bool,
    x : Int,
    y : Int,
    dx : Int,
    dy : Int,
    button : Int,
    wheel_x : Int,
    wheel_y : Int,
    text : String,
    window_width : Int,
    window_height : Int
}

export def no_event() : EventKind {
    return NoEvent();
}

export def event_quit() : EventKind {
    return Quit();
}

export def event_window_close() : EventKind {
    return WindowClose();
}

export def event_window_resize() : EventKind {
    return WindowResize();
}

export def event_window_focus_gained() : EventKind {
    return WindowFocusGained();
}

export def event_window_focus_lost() : EventKind {
    return WindowFocusLost();
}

export def event_key_down() : EventKind {
    return KeyDown();
}

export def event_key_up() : EventKind {
    return KeyUp();
}

export def event_text_input() : EventKind {
    return TextInput();
}

export def event_mouse_move() : EventKind {
    return MouseMove();
}

export def event_mouse_down() : EventKind {
    return MouseDown();
}

export def event_mouse_up() : EventKind {
    return MouseUp();
}

export def event_mouse_wheel() : EventKind {
    return MouseWheel();
}

def kind_from_raw(code : Int) : EventKind {
    if (code == 1) { return Quit(); }
    if (code == 2) { return WindowClose(); }
    if (code == 3) { return WindowResize(); }
    if (code == 4) { return WindowFocusGained(); }
    if (code == 5) { return WindowFocusLost(); }
    if (code == 6) { return KeyDown(); }
    if (code == 7) { return KeyUp(); }
    if (code == 8) { return TextInput(); }
    if (code == 9) { return MouseMove(); }
    if (code == 10) { return MouseDown(); }
    if (code == 11) { return MouseUp(); }
    if (code == 12) { return MouseWheel(); }
    return NoEvent();
}

export def empty_event() : Event {
    return Event(
        kind = NoEvent(),
        key = 0,
        scancode = 0,
        mod = 0,
        repeat = false,
        x = 0,
        y = 0,
        dx = 0,
        dy = 0,
        button = 0,
        wheel_x = 0,
        wheel_y = 0,
        text = "",
        window_width = 0,
        window_height = 0
    );
}

extern def init_raw() : Unit;
extern def init_with_driver_raw(driver : String) : Unit;
export extern def shutdown() : Unit;

extern def create_window_raw(title : String, width : Int, height : Int, resizable : Bool, high_dpi : Bool) : Int;

extern def create_streaming_texture_raw(renderer_handle : Int, width : Int, height : Int) : Int;
extern def update_texture_rgba_f32_raw[N : Int](texture_handle : Int, width : Int, height : Int, pixels : Tensor[F32, N]) : Unit;
extern def destroy_window_raw(window_handle : Int) : Unit;
extern def set_window_title_raw(window_handle : Int, title : String) : Unit;
extern def set_window_size_raw(window_handle : Int, width : Int, height : Int) : Unit;
extern def set_window_fullscreen_raw(window_handle : Int, fullscreen : Bool) : Unit;
extern def set_window_resizable_raw(window_handle : Int, resizable : Bool) : Unit;
extern def set_window_icon_raw(window_handle : Int, path : String) : Unit;
extern def maximize_window_raw(window_handle : Int) : Unit;
extern def get_window_width_raw(window_handle : Int) : Int;
extern def get_window_height_raw(window_handle : Int) : Int;

extern def create_renderer_raw(window_handle : Int, vsync : Bool) : Int;
extern def destroy_renderer_raw(renderer_handle : Int) : Unit;
extern def set_renderer_vsync_raw(renderer_handle : Int, vsync : Bool) : Unit;
extern def set_logical_size_raw(renderer_handle : Int, width : Int, height : Int, mode : Int) : Unit;
extern def get_renderer_width_raw(renderer_handle : Int) : Int;
extern def get_renderer_height_raw(renderer_handle : Int) : Int;
extern def get_logical_width_raw(renderer_handle : Int) : Int;
extern def get_logical_height_raw(renderer_handle : Int) : Int;
extern def set_draw_color_raw(renderer_handle : Int, r : Int, g : Int, b : Int, a : Int) : Unit;
extern def clear_surface_raw(renderer_handle : Int, surface_handle : Int, r : Int, g : Int, b : Int, a : Int) : Unit;
extern def present_raw(renderer_handle : Int) : Unit;
extern def save_png_raw(renderer_handle : Int, surface_handle : Int, path : String) : Unit;

extern def create_texture_raw(renderer_handle : Int, width : Int, height : Int) : Int;
extern def load_texture_raw(renderer_handle : Int, path : String, color_key : Int) : Int;
extern def destroy_texture_raw(texture_handle : Int) : Unit;
extern def texture_width_raw(texture_handle : Int) : Int;
extern def texture_height_raw(texture_handle : Int) : Int;
extern def set_texture_alpha_raw(texture_handle : Int, alpha : Int) : Unit;
extern def set_texture_color_raw(texture_handle : Int, r : Int, g : Int, b : Int) : Unit;
extern def set_texture_blend_raw(texture_handle : Int, mode : Int) : Unit;
extern def set_clip_rect_raw(renderer_handle : Int, surface_handle : Int, x : Int, y : Int, width : Int, height : Int) : Unit;
extern def clear_clip_rect_raw(renderer_handle : Int, surface_handle : Int) : Unit;
extern def read_pixel_raw(renderer_handle : Int, surface_handle : Int, x : Int, y : Int) : Int;

extern def fill_rect_raw(renderer_handle : Int, surface_handle : Int, x : Int, y : Int, width : Int, height : Int, r : Int, g : Int, b : Int, a : Int) : Unit;
extern def draw_rect_raw(renderer_handle : Int, surface_handle : Int, x : Int, y : Int, width : Int, height : Int, stroke : Int, r : Int, g : Int, b : Int, a : Int) : Unit;
extern def draw_line_raw(renderer_handle : Int, surface_handle : Int, x1 : Int, y1 : Int, x2 : Int, y2 : Int, width : Int, r : Int, g : Int, b : Int, a : Int) : Unit;
extern def draw_point_raw(renderer_handle : Int, surface_handle : Int, x : Int, y : Int, size : Int, r : Int, g : Int, b : Int, a : Int) : Unit;
extern def fill_circle_raw(renderer_handle : Int, surface_handle : Int, x : Int, y : Int, radius : Int, r : Int, g : Int, b : Int, a : Int) : Unit;
extern def draw_circle_raw(renderer_handle : Int, surface_handle : Int, x : Int, y : Int, radius : Int, stroke : Int, r : Int, g : Int, b : Int, a : Int) : Unit;
extern def fill_ellipse_raw(renderer_handle : Int, surface_handle : Int, x : Int, y : Int, radius_x : Int, radius_y : Int, r : Int, g : Int, b : Int, a : Int) : Unit;
extern def draw_ellipse_raw(renderer_handle : Int, surface_handle : Int, x : Int, y : Int, radius_x : Int, radius_y : Int, stroke : Int, r : Int, g : Int, b : Int, a : Int) : Unit;
extern def fill_polygon_raw(renderer_handle : Int, surface_handle : Int, points : String, r : Int, g : Int, b : Int, a : Int) : Unit;
extern def draw_polygon_raw(renderer_handle : Int, surface_handle : Int, points : String, stroke : Int, r : Int, g : Int, b : Int, a : Int) : Unit;

extern def blit_raw(renderer_handle : Int, destination_handle : Int, source_handle : Int, x : Int, y : Int) : Unit;
extern def blit_rect_raw(renderer_handle : Int, destination_handle : Int, source_handle : Int, source_x : Int, source_y : Int, source_width : Int, source_height : Int, x : Int, y : Int, width : Int, height : Int) : Unit;
extern def blit_scaled_raw(renderer_handle : Int, destination_handle : Int, source_handle : Int, x : Int, y : Int, width : Int, height : Int) : Unit;
extern def blit_rotated_raw(renderer_handle : Int, destination_handle : Int, source_handle : Int, angle : Double, x : Int, y : Int, width : Int, height : Int, flip : Int) : Unit;

extern def ttf_available_raw() : Bool;
extern def create_font_raw(path : String, size : Int) : Int;
extern def destroy_font_raw(font_handle : Int) : Unit;
extern def font_height_raw(font_handle : Int) : Int;
extern def font_ascent_raw(font_handle : Int) : Int;
extern def font_descent_raw(font_handle : Int) : Int;
extern def font_text_width_raw(font_handle : Int, text : String) : Int;
extern def font_text_height_raw(font_handle : Int, text : String) : Int;
extern def render_font_texture_raw(renderer_handle : Int, font_handle : Int, r : Int, g : Int, b : Int, a : Int, text : String) : Int;
extern def render_font_texture_wrapped_raw(renderer_handle : Int, font_handle : Int, r : Int, g : Int, b : Int, a : Int, wrap_width : Int, text : String) : Int;

extern def poll_event_raw() : Int;
extern def wait_event_raw(timeout_ms : Int) : Int;
extern def pump_events_raw() : Unit;
extern def event_key_raw() : Int;
extern def event_scancode_raw() : Int;
extern def event_mod_raw() : Int;
extern def event_repeat_raw() : Bool;
extern def event_x_raw() : Int;
extern def event_y_raw() : Int;
extern def event_dx_raw() : Int;
extern def event_dy_raw() : Int;
extern def event_button_raw() : Int;
extern def event_wheel_x_raw() : Int;
extern def event_wheel_y_raw() : Int;
extern def event_text_raw() : String;
extern def event_window_width_raw() : Int;
extern def event_window_height_raw() : Int;

extern def get_ticks_raw() : Int;
extern def get_ticks_ns_raw() : Int;
extern def delay_raw(milliseconds : Int) : Unit;
extern def key_pressed_raw(key : Int) : Bool;
extern def key_scancode_raw(key : Int) : Int;
extern def key_name_raw(key : Int) : String;

extern def mouse_x_raw() : Int;
extern def mouse_y_raw() : Int;
extern def mouse_buttons_raw() : Int;
extern def mouse_set_visible_raw(visible : Bool) : Unit;
extern def mouse_set_relative_raw(window_handle : Int, enabled : Bool) : Unit;
extern def mouse_warp_raw(window_handle : Int, x : Int, y : Int) : Unit;

extern def start_text_input_raw(window_handle : Int) : Unit;
extern def stop_text_input_raw(window_handle : Int) : Unit;

def event_from_raw(code : Int) : Event {
    return Event(
        kind = kind_from_raw(code),
        key = event_key_raw(),
        scancode = event_scancode_raw(),
        mod = event_mod_raw(),
        repeat = event_repeat_raw(),
        x = event_x_raw(),
        y = event_y_raw(),
        dx = event_dx_raw(),
        dy = event_dy_raw(),
        button = event_button_raw(),
        wheel_x = event_wheel_x_raw(),
        wheel_y = event_wheel_y_raw(),
        text = event_text_raw(),
        window_width = event_window_width_raw(),
        window_height = event_window_height_raw()
    );
}

export def init() : Unit {
    init_raw();
}

export def init_with_driver(driver : String) : Unit {
    init_with_driver_raw(driver);
}

export def create_window(title : String, width : Int, height : Int, resizable : Bool) : Window {
    return Window(handle = create_window_raw(title, width, height, resizable, false));
}

export def create_window_high_dpi(title : String, width : Int, height : Int, resizable : Bool) : Window {
    return Window(handle = create_window_raw(title, width, height, resizable, true));
}

export def destroy_window(window : Window) : Unit {
    destroy_window_raw(window.handle);
}

export def set_window_title(window : Window, title : String) : Unit {
    set_window_title_raw(window.handle, title);
}

export def set_window_size(window : Window, width : Int, height : Int) : Unit {
    set_window_size_raw(window.handle, width, height);
}

export def set_window_fullscreen(window : Window, fullscreen : Bool) : Unit {
    set_window_fullscreen_raw(window.handle, fullscreen);
}

export def set_window_resizable(window : Window, resizable : Bool) : Unit {
    set_window_resizable_raw(window.handle, resizable);
}

export def set_window_icon(window : Window, path : String) : Unit {
    set_window_icon_raw(window.handle, path);
}

export def maximize_window(window : Window) : Unit {
    maximize_window_raw(window.handle);
}

export def get_window_width(window : Window) : Int {
    return get_window_width_raw(window.handle);
}

export def get_window_height(window : Window) : Int {
    return get_window_height_raw(window.handle);
}

export def create_renderer(window : Window, vsync : Bool) : Renderer {
    return Renderer(handle = create_renderer_raw(window.handle, vsync));
}

export def destroy_renderer(renderer : Renderer) : Unit {
    destroy_renderer_raw(renderer.handle);
}

export def set_renderer_vsync(renderer : Renderer, vsync : Bool) : Unit {
    set_renderer_vsync_raw(renderer.handle, vsync);
}

export def set_logical_size(renderer : Renderer, width : Int, height : Int, mode : Int) : Unit {
    set_logical_size_raw(renderer.handle, width, height, mode);
}

export def get_renderer_width(renderer : Renderer) : Int {
    return get_renderer_width_raw(renderer.handle);
}

export def get_renderer_height(renderer : Renderer) : Int {
    return get_renderer_height_raw(renderer.handle);
}

export def get_logical_width(renderer : Renderer) : Int {
    return get_logical_width_raw(renderer.handle);
}

export def get_logical_height(renderer : Renderer) : Int {
    return get_logical_height_raw(renderer.handle);
}

export def set_draw_color(renderer : Renderer, r : Int, g : Int, b : Int, a : Int) : Unit {
    set_draw_color_raw(renderer.handle, r, g, b, a);
}

export def clear_surface(renderer : Renderer, surface : Texture, r : Int, g : Int, b : Int, a : Int) : Unit {
    clear_surface_raw(renderer.handle, surface.handle, r, g, b, a);
}

export def present(renderer : Renderer) : Unit {
    present_raw(renderer.handle);
}

export def save_png(renderer : Renderer, surface : Texture, path : String) : Unit {
    save_png_raw(renderer.handle, surface.handle, path);
}

export def create_texture(renderer : Renderer, width : Int, height : Int) : Texture {
    return Texture(
        handle = create_texture_raw(renderer.handle, width, height),
        width = width,
        height = height
    );
}

export def create_streaming_texture(renderer : Renderer, width : Int, height : Int) : Texture {
    return Texture(
        handle = create_streaming_texture_raw(renderer.handle, width, height),
        width = width,
        height = height
    );
}

export def update_texture_rgba_f32[N : Int](texture : Texture, width : Int, height : Int, pixels : Tensor[F32, N]) : Unit {
    update_texture_rgba_f32_raw(texture.handle, width, height, pixels);
}

export def load_texture(renderer : Renderer, path : String, color_key : Int) : Texture {
    var handle : Int = load_texture_raw(renderer.handle, path, color_key);
    return Texture(
        handle = handle,
        width = texture_width_raw(handle),
        height = texture_height_raw(handle)
    );
}

export def destroy_texture(texture : Texture) : Unit {
    if (texture.handle != 0) {
        destroy_texture_raw(texture.handle);
    }
}

export def texture_width(texture : Texture) : Int {
    return texture.width;
}

export def texture_height(texture : Texture) : Int {
    return texture.height;
}

export def set_texture_alpha(texture : Texture, alpha : Int) : Unit {
    set_texture_alpha_raw(texture.handle, alpha);
}

export def set_texture_color(texture : Texture, r : Int, g : Int, b : Int) : Unit {
    set_texture_color_raw(texture.handle, r, g, b);
}

export def set_texture_blend(texture : Texture, mode : Int) : Unit {
    set_texture_blend_raw(texture.handle, mode);
}

export def set_clip_rect(renderer : Renderer, surface : Texture, x : Int, y : Int, width : Int, height : Int) : Unit {
    set_clip_rect_raw(renderer.handle, surface.handle, x, y, width, height);
}

export def clear_clip_rect(renderer : Renderer, surface : Texture) : Unit {
    clear_clip_rect_raw(renderer.handle, surface.handle);
}

export def read_pixel(renderer : Renderer, surface : Texture, x : Int, y : Int) : Int {
    return read_pixel_raw(renderer.handle, surface.handle, x, y);
}

export def fill_rect(renderer : Renderer, surface : Texture, x : Int, y : Int, width : Int, height : Int, r : Int, g : Int, b : Int, a : Int) : Unit {
    fill_rect_raw(renderer.handle, surface.handle, x, y, width, height, r, g, b, a);
}

export def draw_rect(renderer : Renderer, surface : Texture, x : Int, y : Int, width : Int, height : Int, stroke : Int, r : Int, g : Int, b : Int, a : Int) : Unit {
    draw_rect_raw(renderer.handle, surface.handle, x, y, width, height, stroke, r, g, b, a);
}

export def draw_line(renderer : Renderer, surface : Texture, x1 : Int, y1 : Int, x2 : Int, y2 : Int, width : Int, r : Int, g : Int, b : Int, a : Int) : Unit {
    draw_line_raw(renderer.handle, surface.handle, x1, y1, x2, y2, width, r, g, b, a);
}

export def draw_point(renderer : Renderer, surface : Texture, x : Int, y : Int, size : Int, r : Int, g : Int, b : Int, a : Int) : Unit {
    draw_point_raw(renderer.handle, surface.handle, x, y, size, r, g, b, a);
}

export def fill_circle(renderer : Renderer, surface : Texture, x : Int, y : Int, radius : Int, r : Int, g : Int, b : Int, a : Int) : Unit {
    fill_circle_raw(renderer.handle, surface.handle, x, y, radius, r, g, b, a);
}

export def draw_circle(renderer : Renderer, surface : Texture, x : Int, y : Int, radius : Int, stroke : Int, r : Int, g : Int, b : Int, a : Int) : Unit {
    draw_circle_raw(renderer.handle, surface.handle, x, y, radius, stroke, r, g, b, a);
}

export def fill_ellipse(renderer : Renderer, surface : Texture, x : Int, y : Int, radius_x : Int, radius_y : Int, r : Int, g : Int, b : Int, a : Int) : Unit {
    fill_ellipse_raw(renderer.handle, surface.handle, x, y, radius_x, radius_y, r, g, b, a);
}

export def draw_ellipse(renderer : Renderer, surface : Texture, x : Int, y : Int, radius_x : Int, radius_y : Int, stroke : Int, r : Int, g : Int, b : Int, a : Int) : Unit {
    draw_ellipse_raw(renderer.handle, surface.handle, x, y, radius_x, radius_y, stroke, r, g, b, a);
}

export def fill_polygon(renderer : Renderer, surface : Texture, points : String, r : Int, g : Int, b : Int, a : Int) : Unit {
    fill_polygon_raw(renderer.handle, surface.handle, points, r, g, b, a);
}

export def draw_polygon(renderer : Renderer, surface : Texture, points : String, stroke : Int, r : Int, g : Int, b : Int, a : Int) : Unit {
    draw_polygon_raw(renderer.handle, surface.handle, points, stroke, r, g, b, a);
}

export def blit(renderer : Renderer, destination : Texture, source : Texture, x : Int, y : Int) : Unit {
    blit_raw(renderer.handle, destination.handle, source.handle, x, y);
}

export def blit_rect(renderer : Renderer, destination : Texture, source : Texture, source_x : Int, source_y : Int, source_width : Int, source_height : Int, x : Int, y : Int, width : Int, height : Int) : Unit {
    blit_rect_raw(renderer.handle, destination.handle, source.handle, source_x, source_y, source_width, source_height, x, y, width, height);
}

export def blit_scaled(renderer : Renderer, destination : Texture, source : Texture, x : Int, y : Int, width : Int, height : Int) : Unit {
    blit_scaled_raw(renderer.handle, destination.handle, source.handle, x, y, width, height);
}

export def blit_rotated(renderer : Renderer, destination : Texture, source : Texture, angle : Double, x : Int, y : Int, width : Int, height : Int, flip : Int) : Unit {
    blit_rotated_raw(renderer.handle, destination.handle, source.handle, angle, x, y, width, height, flip);
}

export def ttf_available() : Bool {
    return ttf_available_raw();
}

export def create_font(path : String, size : Int) : Font {
    return Font(handle = create_font_raw(path, size));
}

export def destroy_font(font : Font) : Unit {
    destroy_font_raw(font.handle);
}

export def font_height(font : Font) : Int {
    return font_height_raw(font.handle);
}

export def font_ascent(font : Font) : Int {
    return font_ascent_raw(font.handle);
}

export def font_descent(font : Font) : Int {
    return font_descent_raw(font.handle);
}

export def font_text_width(font : Font, text : String) : Int {
    return font_text_width_raw(font.handle, text);
}

export def font_text_height(font : Font, text : String) : Int {
    return font_text_height_raw(font.handle, text);
}

export def render_font_texture(renderer : Renderer, font : Font, r : Int, g : Int, b : Int, a : Int, text : String) : Texture {
    var handle : Int = render_font_texture_raw(renderer.handle, font.handle, r, g, b, a, text);
    return Texture(
        handle = handle,
        width = texture_width_raw(handle),
        height = texture_height_raw(handle)
    );
}

export def render_font_texture_wrapped(renderer : Renderer, font : Font, r : Int, g : Int, b : Int, a : Int, wrap_width : Int, text : String) : Texture {
    var handle : Int = render_font_texture_wrapped_raw(renderer.handle, font.handle, r, g, b, a, wrap_width, text);
    return Texture(
        handle = handle,
        width = texture_width_raw(handle),
        height = texture_height_raw(handle)
    );
}

export def poll_event() : Event {
    return event_from_raw(poll_event_raw());
}

export def wait_event(timeout_ms : Int) : Event {
    return event_from_raw(wait_event_raw(timeout_ms));
}

export def pump_events() : Unit {
    pump_events_raw();
}

export def get_ticks() : Int {
    return get_ticks_raw();
}

export def get_ticks_ns() : Int {
    return get_ticks_ns_raw();
}

export def delay(milliseconds : Int) : Unit {
    delay_raw(milliseconds);
}

export def key_pressed(key : Int) : Bool {
    return key_pressed_raw(key);
}

export def key_scancode(key : Int) : Int {
    return key_scancode_raw(key);
}

export def key_name(key : Int) : String {
    return key_name_raw(key);
}

export def mouse_x() : Int {
    return mouse_x_raw();
}

export def mouse_y() : Int {
    return mouse_y_raw();
}

export def mouse_buttons() : Int {
    return mouse_buttons_raw();
}

export def mouse_set_visible(visible : Bool) : Unit {
    mouse_set_visible_raw(visible);
}

export def mouse_set_relative(window : Window, enabled : Bool) : Unit {
    mouse_set_relative_raw(window.handle, enabled);
}

export def mouse_warp(window : Window, x : Int, y : Int) : Unit {
    mouse_warp_raw(window.handle, x, y);
}

export def start_text_input(window : Window) : Unit {
    start_text_input_raw(window.handle);
}

export def stop_text_input(window : Window) : Unit {
    stop_text_input_raw(window.handle);
}
