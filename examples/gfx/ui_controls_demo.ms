import gui.app as app;
import gui.controls as ui;
import gui.display as display;
import gui.draw as draw;
import gui.event as event;
import gui.layer as layer;
import gui.render as render_tree;
import gui.text_cache as text_cache;
import ui.sdl as sdl;
from gui.color import rgb;
from gui.controls import AlignCenter, Horizontal, Vertical;
from gui.render import RoleButton, RoleGeneric, RoleScrollBar;

data Msg =
    Clicked
  | VScrollChanged { value : Int }
  | HScrollChanged { value : Int };

record Model {
    clicks : Int,
    vscroll : Int,
    hscroll : Int
}

record View {
    root : ui.Panel,
    title : ui.TextLabel,
    button_panel : ui.Panel,
    primary : ui.Button,
    secondary : ui.Button,
    disabled : ui.Button,
    lower : ui.Panel,
    status : ui.TextLabel
}

def apply_update(model : Model, message : Msg) : Model {
    match message {
        case Clicked => {
            return Model(clicks = model.clicks + 1, vscroll = model.vscroll, hscroll = model.hscroll);
        }
        case VScrollChanged { value } => {
            return Model(clicks = model.clicks, vscroll = value, hscroll = model.hscroll);
        }
        case HScrollChanged { value } => {
            return Model(clicks = model.clicks, vscroll = model.vscroll, hscroll = value);
        }
    }
}

def update(model : Model) : Msg -> Model {
    return $message : Msg => apply_update(model, message);
}

def view(model : Model, title_font : sdl.Font, body_font : sdl.Font, style : ui.Style) : View {
    var root : ui.Panel = ui.create_panel(ui.bounds(24, 24, 672, 372), rgb(247, 249, 251), rgb(142, 151, 160));
    root = ui.panel_with_padding(root, ui.inset_all(18));
    root = ui.panel_with_gap(root, 14);

    var rows : Array[ui.Bounds] = ui.layout_vbox(root, 3);
    var title : ui.TextLabel = ui.create_label(0, 0, "UI Controls", title_font, rgb(22, 28, 34));
    title = ui.label_with_bounds(title, rows[0]);
    title = ui.label_with_align(title, AlignCenter(), AlignCenter());

    var button_panel : ui.Panel = ui.create_panel(rows[1], rgb(237, 241, 245), rgb(184, 192, 200));
    button_panel = ui.panel_with_padding(button_panel, ui.inset_all(12));
    button_panel = ui.panel_with_gap(button_panel, 12);
    button_panel = ui.panel_with_layer_boundary(button_panel, true);
    var button_slots : Array[ui.Bounds] = ui.layout_hbox(button_panel, 3);

    var primary : ui.Button = ui.create_button(0, 0, "Click", body_font, style);
    var secondary : ui.Button = ui.create_button(0, 0, "Hover", body_font, style);
    var disabled : ui.Button = ui.create_button(0, 0, "Disabled", body_font, style);
    primary = ui.button_with_bounds(primary, button_slots[0]);
    secondary = ui.button_with_bounds(secondary, button_slots[1]);
    disabled = ui.button_with_bounds(disabled, button_slots[2]);
    disabled = ui.button_enabled(disabled, false);

    var lower : ui.Panel = ui.create_panel(rows[2], rgb(237, 241, 245), rgb(184, 192, 200));
    lower = ui.panel_with_padding(lower, ui.inset_all(12));
    lower = ui.panel_with_layer_boundary(lower, true);
    var lower_slots : Array[ui.Bounds] = ui.layout_border(lower, 0, 18, 0, 0);
    var status : ui.TextLabel = ui.create_label(
        0,
        0,
        "clicks: %d, v: %d, h: %d" % (model.clicks, model.vscroll, model.hscroll),
        body_font,
        rgb(22, 28, 34)
    );
    status = ui.label_with_bounds(status, lower_slots[4]);
    status = ui.label_with_align(status, AlignCenter(), AlignCenter());

    return View(
        root = root,
        title = title,
        button_panel = button_panel,
        primary = primary,
        secondary = secondary,
        disabled = disabled,
        lower = lower,
        status = status
    );
}

def draw_button_panel_local(
    surface : display.Surface,
    cache : text_cache.TextTextureCache,
    current_view : View,
    primary_view : ui.Button,
    secondary_view : ui.Button,
    disabled_view : ui.Button
) : text_cache.TextTextureCache {
    var local_panel : ui.Panel = ui.panel_relative_to(current_view.button_panel, current_view.button_panel.bounds);
    ui.draw_panel(surface, local_panel);

    var next_cache : text_cache.TextTextureCache = cache;
    var text_draw : text_cache.TextTextureResult =
        ui.draw_button_cached(
            surface,
            next_cache,
            ui.button_relative_to(primary_view, current_view.button_panel.bounds)
        );
    next_cache = text_draw.cache;
    text_draw =
        ui.draw_button_cached(
            surface,
            next_cache,
            ui.button_relative_to(secondary_view, current_view.button_panel.bounds)
        );
    next_cache = text_draw.cache;
    text_draw =
        ui.draw_button_cached(
            surface,
            next_cache,
            ui.button_relative_to(disabled_view, current_view.button_panel.bounds)
        );
    return text_draw.cache;
}

def draw_lower_panel_local(
    surface : display.Surface,
    cache : text_cache.TextTextureCache,
    current_view : View,
    status_view : ui.TextLabel,
    vbar_view : ui.ScrollBar,
    hbar_view : ui.ScrollBar
) : text_cache.TextTextureCache {
    var local_panel : ui.Panel = ui.panel_relative_to(current_view.lower, current_view.lower.bounds);
    ui.draw_panel(surface, local_panel);

    var text_draw : text_cache.TextTextureResult =
        ui.draw_label_cached(
            surface,
            cache,
            ui.label_relative_to(status_view, current_view.lower.bounds)
        );
    ui.draw_scrollbar(surface, ui.scrollbar_relative_to(vbar_view, current_view.lower.bounds));
    ui.draw_scrollbar(surface, ui.scrollbar_relative_to(hbar_view, current_view.lower.bounds));
    return text_draw.cache;
}

display.init();

var surface : display.Surface = display.set_mode_with_title("MuLang UI Controls", 720, 420);
var font_path : String = "/usr/share/fonts/truetype/tlwg/TlwgMono.ttf";
var title_font : sdl.Font = sdl.load_font(font_path, 28);
var body_font : sdl.Font = sdl.load_font(font_path, 17);
var text_cache_store : text_cache.TextTextureCache = text_cache.create(16);
var style : ui.Style = ui.default_style();
var running : Bool = true;
var model : Model = Model(clicks = 0, vscroll = 0, hscroll = 0);

var button_panel_node : Int = 1;
var primary_node : Int = 2;
var secondary_node : Int = 3;
var disabled_node : Int = 4;
var lower_node : Int = 5;
var vbar_node : Int = 6;
var hbar_node : Int = 7;

var initial_view : View = view(model, title_font, body_font, style);
var lower_slots : Array[ui.Bounds] = ui.layout_border(initial_view.lower, 0, 18, 0, 0);
var vbar : ui.ScrollBar = ui.create_scrollbar(lower_slots[1], Vertical(), 0, 100, 30);
var hbar : ui.ScrollBar = ui.create_scrollbar(ui.bounds(lower_slots[4].x, lower_slots[4].y + lower_slots[4].h - 18, lower_slots[4].w, 18), Horizontal(), 0, 100, 35);
vbar = ui.scrollbar_with_value(vbar, model.vscroll);
hbar = ui.scrollbar_with_value(hbar, model.hscroll);

var gui_nodes : Array[render_tree.GuiNode] = new Array[render_tree.GuiNode](8, render_tree.create_node(render_tree.no_node(), render_tree.no_node(), ui.bounds(0, 0, 0, 0), RoleGeneric(), 0));
gui_nodes[0] = render_tree.create_root(ui.bounds(0, 0, surface.width, surface.height), 2);
gui_nodes[button_panel_node] = render_tree.create_panel_node(button_panel_node, 0, initial_view.button_panel, 3);
gui_nodes[primary_node] = render_tree.create_node(primary_node, button_panel_node, initial_view.primary.bounds, RoleButton(), 0);
gui_nodes[secondary_node] = render_tree.create_node(secondary_node, button_panel_node, initial_view.secondary.bounds, RoleButton(), 0);
gui_nodes[disabled_node] = render_tree.node_enabled(render_tree.create_node(disabled_node, button_panel_node, initial_view.disabled.bounds, RoleButton(), 0), false);
gui_nodes[lower_node] = render_tree.create_panel_node(lower_node, 0, initial_view.lower, 2);
gui_nodes[vbar_node] = render_tree.create_node(vbar_node, lower_node, vbar.bounds, RoleScrollBar(), 0);
gui_nodes[hbar_node] = render_tree.create_node(hbar_node, lower_node, hbar.bounds, RoleScrollBar(), 0);
gui_nodes[0] = render_tree.add_child(gui_nodes[0], button_panel_node);
gui_nodes[0] = render_tree.add_child(gui_nodes[0], lower_node);
gui_nodes[button_panel_node] = render_tree.add_child(gui_nodes[button_panel_node], primary_node);
gui_nodes[button_panel_node] = render_tree.add_child(gui_nodes[button_panel_node], secondary_node);
gui_nodes[button_panel_node] = render_tree.add_child(gui_nodes[button_panel_node], disabled_node);
gui_nodes[lower_node] = render_tree.add_child(gui_nodes[lower_node], vbar_node);
gui_nodes[lower_node] = render_tree.add_child(gui_nodes[lower_node], hbar_node);
var gui_state : render_tree.GuiState = render_tree.empty_state();
var button_panel_layer : layer.Layer = layer.create_for_panel(surface, initial_view.button_panel);
var lower_panel_layer : layer.Layer = layer.create_for_panel(surface, initial_view.lower);

def render() : Unit {
    var current_view : View = view(model, title_font, body_font, style);
    var primary_view : ui.Button = ui.button_with_node_state(current_view.primary, primary_node, gui_state.hovered_node, gui_state.pressed_node);
    var secondary_view : ui.Button = ui.button_with_node_state(current_view.secondary, secondary_node, gui_state.hovered_node, gui_state.pressed_node);
    var disabled_view : ui.Button = ui.button_with_node_state(current_view.disabled, disabled_node, gui_state.hovered_node, gui_state.pressed_node);

    draw.fill(surface, rgb(31, 36, 42));
    ui.draw_panel(surface, current_view.root);
    var text_draw : text_cache.TextTextureResult = ui.draw_label_cached(surface, text_cache_store, current_view.title);
    text_cache_store = text_draw.cache;
    var draw_buttons : text_cache.TextTextureCache -> text_cache.TextTextureCache =
        $cache : text_cache.TextTextureCache =>
            draw_button_panel_local(surface, cache, current_view, primary_view, secondary_view, disabled_view);

    var layer_draw : layer.CachedDrawResult[text_cache.TextTextureCache] =
        layer.draw_panel_cached[text_cache.TextTextureCache](
            surface,
            gui_nodes,
            button_panel_node,
            button_panel_layer,
            current_view.button_panel,
            text_cache_store,
            draw_buttons
        );
    text_cache_store = layer_draw.value;
    button_panel_layer = layer_draw.layer;
    var draw_lower : text_cache.TextTextureCache -> text_cache.TextTextureCache =
        $cache : text_cache.TextTextureCache =>
            draw_lower_panel_local(surface, cache, current_view, current_view.status, vbar, hbar);
    layer_draw =
        layer.draw_panel_cached[text_cache.TextTextureCache](
            surface,
            gui_nodes,
            lower_node,
            lower_panel_layer,
            current_view.lower,
            text_cache_store,
            draw_lower
        );
    text_cache_store = layer_draw.value;
    lower_panel_layer = layer_draw.layer;
    display.flip(surface);
}

def present_if_dirty() : Unit {
    if (app.should_present(gui_nodes, gui_state)) {
        render();
        gui_state = app.presented(gui_nodes, gui_state);
    }
}

render();
gui_state = app.presented(gui_nodes, gui_state);

while (running) {
    var ev : sdl.Event = event.wait();
    var old_gui_state : render_tree.GuiState = gui_state;
    var app_dispatch : app.AppDispatch = app.dispatch_event(gui_nodes, 0, gui_state, ev);
    var dispatch : render_tree.GuiDispatch = app_dispatch.dispatch;
    gui_state = app_dispatch.state;

    if (event.is_quit(ev)) {
        running = false;
    }

    var vbar_update : app.ScrollBarUpdate = app.update_scrollbar(vbar, vbar_node, dispatch.target_node, ev);
    var hbar_update : app.ScrollBarUpdate = app.update_scrollbar(hbar, hbar_node, dispatch.target_node, ev);
    vbar = vbar_update.bar;
    hbar = hbar_update.bar;
    if (vbar_update.needs_paint) {
        render_tree.set_node_needs_paint(gui_nodes, vbar_node);
    }
    if (hbar_update.needs_paint) {
        render_tree.set_node_needs_paint(gui_nodes, hbar_node);
    }

    var primary_update : app.ButtonUpdate = app.update_button(primary_node, old_gui_state, gui_state, dispatch);
    var secondary_update : app.ButtonUpdate = app.update_button(secondary_node, old_gui_state, gui_state, dispatch);
    var disabled_update : app.ButtonUpdate = app.update_button(disabled_node, old_gui_state, gui_state, dispatch);
    if (primary_update.needs_paint) {
        render_tree.set_node_needs_paint(gui_nodes, primary_node);
    }
    if (secondary_update.needs_paint) {
        render_tree.set_node_needs_paint(gui_nodes, secondary_node);
    }
    if (disabled_update.needs_paint) {
        render_tree.set_node_needs_paint(gui_nodes, disabled_node);
    }

    var vscroll_message : Int -> Msg = VScrollChanged;
    var hscroll_message : Int -> Msg = HScrollChanged;
    var messages = app.button_update_messages(primary_update, primary_node, Clicked());
    messages = app.append_messages(messages, app.scrollbar_update_messages(vbar_update, vbar_node, vscroll_message));
    messages = app.append_messages(messages, app.scrollbar_update_messages(hbar_update, hbar_node, hscroll_message));
    if (app.has_messages(messages)) {
        render_tree.set_node_needs_paint(gui_nodes, lower_node);
        model = app.apply_messages(model, messages, update);
    }

    if (running) {
        present_if_dirty();
    }
}

layer.destroy(button_panel_layer);
layer.destroy(lower_panel_layer);
text_cache.destroy(text_cache_store);
sdl.destroy_font(title_font);
sdl.destroy_font(body_font);
display.close(surface);
display.quit();
