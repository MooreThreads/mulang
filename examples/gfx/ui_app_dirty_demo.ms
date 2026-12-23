import gui.app as app;
import gui.render as render;
from gui.controls import bounds;
from gui.render import RoleButton, RoleGeneric, RolePanel;

var none : Int = render.no_node();
var nodes : Array[render.GuiNode] = new Array[render.GuiNode](3, render.create_node(none, none, bounds(0, 0, 0, 0), RoleGeneric(), 0));
nodes[0] = render.create_root(bounds(0, 0, 100, 80), 1);
nodes[1] = render.create_node(1, 0, bounds(8, 8, 84, 48), RolePanel(), 1);
nodes[2] = render.create_node(2, 1, bounds(10, 10, 60, 30), RoleButton(), 0);
nodes[0] = render.add_child(nodes[0], 1);
nodes[1] = render.add_child(nodes[1], 2);

var state : render.GuiState = render.empty_state();
print(app.should_present(nodes, state));
state = app.presented(nodes, state);
print(app.should_present(nodes, state));

render.set_node_needs_paint(nodes, 1);
print(app.should_present(nodes, state));
state = app.presented(nodes, state);
print(app.should_present(nodes, state));

render.set_subtree_needs_paint(nodes, 1);
print(nodes[1].needs_paint);
print(nodes[2].needs_paint);
print(app.should_present(nodes, state));
state = app.presented(nodes, state);
print(nodes[1].needs_paint);
print(nodes[2].needs_paint);
print(app.should_present(nodes, state));

render.set_node_needs_paint(nodes, 2);
print(nodes[2].needs_paint);
print(nodes[1].needs_paint);
print(nodes[0].needs_paint);
state = app.presented(nodes, state);

nodes[1] = render.node_repaint_boundary(nodes[1], true);
render.set_node_needs_paint(nodes, 2);
print(nodes[2].needs_paint);
print(nodes[1].needs_paint);
print(nodes[0].needs_paint);
state = app.presented(nodes, state);

render.set_node_needs_layout(nodes, 2);
print(nodes[2].needs_layout);
print(nodes[1].needs_layout);
print(nodes[0].needs_layout);
