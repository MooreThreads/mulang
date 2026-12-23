import gui.app as app;
import gui.controls as ui;
import gui.render as render;
import ui.sdl as sdl;
from gui.app import ActionClick, ActionNone, ActionValueChanged;
from gui.controls import Vertical, bounds;
from gui.render import RoleButton, RoleGeneric, RoleScrollBar;
from ui.sdl import EventMouseDown, EventMouseMove, EventMouseUp;

var none : Int = render.no_node();
var button_node : Int = 1;
var scroll_node : Int = 2;
var nodes : Array[render.GuiNode] = new Array[render.GuiNode](3, render.create_node(none, none, bounds(0, 0, 0, 0), RoleGeneric(), 0));
nodes[0] = render.create_root(bounds(0, 0, 100, 140), 2);
nodes[button_node] = render.create_node(button_node, 0, bounds(10, 10, 60, 30), RoleButton(), 0);
nodes[scroll_node] = render.create_node(scroll_node, 0, bounds(10, 50, 20, 80), RoleScrollBar(), 0);
nodes[0] = render.add_child(nodes[0], button_node);
nodes[0] = render.add_child(nodes[0], scroll_node);

var state : render.GuiState = render.empty_state();
var old_state : render.GuiState = state;
var app_dispatch : app.AppDispatch = app.dispatch_event(nodes, 0, state, sdl.Event(kind = EventMouseDown(), key = 0, x = 20, y = 20, button = 1));
var button_update : app.ButtonUpdate = app.update_button(button_node, old_state, app_dispatch.state, app_dispatch.dispatch);
print(button_update.needs_paint);
state = app_dispatch.state;
old_state = state;
app_dispatch = app.dispatch_event(nodes, 0, state, sdl.Event(kind = EventMouseUp(), key = 0, x = 20, y = 20, button = 1));
button_update = app.update_button(button_node, old_state, app_dispatch.state, app_dispatch.dispatch);
print(button_update.needs_paint);
state = app_dispatch.state;

var click : app.ControlAction = button_update.action;
match click {
    case ActionClick { node_id } => print(node_id);
    case ActionValueChanged { node_id, value } => print(0 - 2);
    case ActionNone => print(0 - 1);
}

var changed : app.ControlAction = app.value_changed_action(7, 10, 42);
match changed {
    case ActionClick { node_id } => print(0 - 3);
    case ActionValueChanged { node_id, value } => {
        print(node_id);
        print(value);
    }
    case ActionNone => print(0 - 4);
}

var same : app.ControlAction = app.value_changed_action(7, 42, 42);
match same {
    case ActionClick { node_id } => print(0 - 5);
    case ActionValueChanged { node_id, value } => print(0 - 6);
    case ActionNone => print(0);
}

var bar : ui.ScrollBar = ui.create_scrollbar(bounds(10, 50, 20, 80), Vertical(), 0, 100, 20);
app_dispatch = app.dispatch_event(nodes, 0, state, sdl.Event(kind = EventMouseDown(), key = 0, x = 15, y = 55, button = 1));
state = app_dispatch.state;
var update : app.ScrollBarUpdate = app.update_scrollbar(bar, scroll_node, app_dispatch.dispatch.target_node, sdl.Event(kind = EventMouseDown(), key = 0, x = 15, y = 55, button = 1));
bar = update.bar;
app_dispatch = app.dispatch_event(nodes, 0, state, sdl.Event(kind = EventMouseMove(), key = 0, x = 15, y = 90, button = 0));
update = app.update_scrollbar(bar, scroll_node, app_dispatch.dispatch.target_node, sdl.Event(kind = EventMouseMove(), key = 0, x = 15, y = 90, button = 0));
print(update.needs_paint);
match update.action {
    case ActionClick { node_id } => print(0 - 7);
    case ActionValueChanged { node_id, value } => {
        print(node_id);
        print(value);
    }
    case ActionNone => print(0 - 8);
}
