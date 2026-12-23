import gui.layer as layer;
import gui.render as render;
import gui.controls as ui;
from gui.color import rgb;
from gui.controls import bounds;
from gui.render import RoleButton, RoleGeneric;

var none : Int = render.no_node();
var nodes : Array[render.GuiNode] = new Array[render.GuiNode](3, render.create_node(none, none, bounds(0, 0, 0, 0), RoleGeneric(), 0));
nodes[0] = render.create_root(bounds(0, 0, 100, 80), 1);
var panel : ui.Panel = ui.panel_with_layer_boundary(ui.create_panel(bounds(8, 8, 84, 48), rgb(240, 240, 240), rgb(120, 120, 120)), true);
nodes[1] = render.create_panel_node(1, 0, panel, 1);
nodes[2] = render.create_node(2, 1, bounds(10, 10, 60, 30), RoleButton(), 0);
nodes[0] = render.add_child(nodes[0], 1);
nodes[1] = render.add_child(nodes[1], 2);

render.clear_dirty_nodes(nodes);
var cache : layer.Layer = layer.clear_dirty(layer.placeholder_for_panel(panel));

print(layer.should_redraw(nodes, 1, cache));

render.set_node_needs_paint(nodes, 2);
print(nodes[2].needs_paint);
print(nodes[1].needs_paint);
print(nodes[0].needs_paint);

cache = layer.sync_dirty(nodes, 1, cache);
print(cache.dirty);
print(layer.should_redraw(nodes, 1, cache));

cache = layer.presented(nodes, 1, cache);
print(cache.dirty);
print(nodes[2].needs_paint);
print(nodes[1].needs_paint);
print(nodes[0].needs_paint);
