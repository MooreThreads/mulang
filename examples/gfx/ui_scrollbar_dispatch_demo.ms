import gui.controls as ui;
import gui.render as render;
import ui.sdl as sdl;
from gui.controls import Vertical;
from gui.render import RoleGeneric, RoleScrollBar;
from ui.sdl import EventMouseDown, EventMouseMove, EventMouseUp;

var none : Int = render.no_node();
var nodes : Array[render.GuiNode] = new Array[render.GuiNode](2, render.create_node(none, none, ui.bounds(0, 0, 0, 0), RoleGeneric(), 0));
var scroll_node : Int = 1;

nodes[0] = render.create_root(ui.bounds(0, 0, 100, 140), 1);
var bar : ui.ScrollBar = ui.create_scrollbar(ui.bounds(10, 10, 20, 100), Vertical(), 0, 100, 20);
nodes[scroll_node] = render.create_node(scroll_node, 0, bar.bounds, RoleScrollBar(), 0);
nodes[0] = render.add_child(nodes[0], scroll_node);

var state : render.GuiState = render.empty_state();
var ev : sdl.Event = sdl.Event(kind = EventMouseDown(), key = 0, x = 15, y = 20, button = 1);
var dispatch : render.GuiDispatch = render.dispatch_event_result(nodes, 0, state, ev);
state = dispatch.state;
bar = ui.scrollbar_handle_event(bar, scroll_node, dispatch.target_node, ev);
print(bar.dragging);
print(bar.drag_offset);
print(state.captured_node);

ev = sdl.Event(kind = EventMouseMove(), key = 0, x = 15, y = 60, button = 0);
dispatch = render.dispatch_event_result(nodes, 0, state, ev);
state = dispatch.state;
bar = ui.scrollbar_handle_event(bar, scroll_node, dispatch.target_node, ev);
print(bar.value);
print(dispatch.target_node);

ev = sdl.Event(kind = EventMouseUp(), key = 0, x = 15, y = 60, button = 1);
dispatch = render.dispatch_event_result(nodes, 0, state, ev);
state = dispatch.state;
bar = ui.scrollbar_handle_event(bar, scroll_node, dispatch.target_node, ev);
print(bar.dragging);
print(bar.drag_offset);
print(state.captured_node);
