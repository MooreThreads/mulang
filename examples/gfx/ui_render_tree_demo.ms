import gui.render as render;
import ui.sdl as sdl;
from gui.controls import bounds;
from gui.render import RoleButton, RoleGeneric, RolePanel;
from ui.sdl import EventMouseDown, EventMouseMove, EventMouseUp;

var none : Int = render.no_node();
var nodes : Array[render.GuiNode] = new Array[render.GuiNode](3, render.create_node(none, none, bounds(0, 0, 0, 0), RoleGeneric(), 0));

nodes[0] = render.create_root(bounds(0, 0, 320, 200), 1);
nodes[1] = render.create_node(1, 0, bounds(10, 10, 180, 80), RolePanel(), 1);
nodes[2] = render.create_node(2, 1, bounds(24, 24, 120, 36), RoleButton(), 0);
nodes[0] = render.add_child(nodes[0], 1);
nodes[1] = render.add_child(nodes[1], 2);

print(render.has_dirty_nodes(nodes));
render.clear_dirty_nodes(nodes);
print(render.has_dirty_nodes(nodes));
print(render.hit_test(nodes, 0, 30, 30));
print(render.hit_test(nodes, 0, 4, 4));

var state : render.GuiState = render.empty_state();
var dispatch : render.GuiDispatch = render.dispatch_event_result(nodes, 0, state, sdl.Event(kind = EventMouseMove(), key = 0, x = 30, y = 30, button = 0));
state = dispatch.state;
print(state.hovered_node);

dispatch = render.dispatch_event_result(nodes, 0, state, sdl.Event(kind = EventMouseDown(), key = 0, x = 30, y = 30, button = 1));
state = dispatch.state;
print(state.focused_node);
print(state.captured_node);
print(state.pressed_node);

dispatch = render.dispatch_event_result(nodes, 0, state, sdl.Event(kind = EventMouseUp(), key = 0, x = 300, y = 180, button = 1));
state = dispatch.state;
print(dispatch.clicked_node);
print(state.captured_node);
print(state.pressed_node);
print(nodes[2].needs_paint);

dispatch = render.dispatch_event_result(nodes, 0, state, sdl.Event(kind = EventMouseDown(), key = 0, x = 30, y = 30, button = 1));
state = dispatch.state;
dispatch = render.dispatch_event_result(nodes, 0, state, sdl.Event(kind = EventMouseUp(), key = 0, x = 30, y = 30, button = 1));
state = dispatch.state;
print(dispatch.clicked_node);
