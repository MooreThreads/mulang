module gui.render;

import ui.sdl as sdl;
from gui.controls import Bounds, Panel, contains;
from ui.sdl import EventNone, EventQuit, EventWindowClose, EventWindowMoved, EventKeyDown, EventKeyUp, EventMouseMove, EventMouseDown, EventMouseUp, EventMouseWheel, EventWindowResized, EventTextInput;

export data NodeRole =
    RoleGeneric
  | RolePanel
  | RoleLabel
  | RoleButton
  | RoleScrollBar;

export record GuiNode {
    id : Int,
    parent : Int,
    bounds : Bounds,
    visible : Bool,
    enabled : Bool,
    needs_layout : Bool,
    needs_paint : Bool,
    repaint_boundary : Bool,
    role : NodeRole,
    children : Array[Int],
    child_count : Int
}

export record GuiState {
    hovered_node : Int,
    focused_node : Int,
    captured_node : Int,
    pressed_node : Int,
    needs_layout : Bool,
    needs_paint : Bool
}

export record GuiDispatch {
    state : GuiState,
    target_node : Int,
    clicked_node : Int
}

export def no_node() : Int {
    return 0 - 1;
}

export def create_node(id : Int, parent : Int, area : Bounds, role : NodeRole, child_capacity : Int) : GuiNode {
    return GuiNode(
        id = id,
        parent = parent,
        bounds = area,
        visible = true,
        enabled = true,
        needs_layout = true,
        needs_paint = true,
        repaint_boundary = false,
        role = role,
        children = new Array[Int](child_capacity, no_node()),
        child_count = 0
    );
}

export def create_root(area : Bounds, child_capacity : Int) : GuiNode {
    return create_node(0, no_node(), area, RoleGeneric(), child_capacity);
}

export def create_panel_node(id : Int, parent : Int, panel : Panel, child_capacity : Int) : GuiNode {
    return GuiNode(
        id = id,
        parent = parent,
        bounds = panel.bounds,
        visible = true,
        enabled = true,
        needs_layout = true,
        needs_paint = true,
        repaint_boundary = panel.layer_boundary,
        role = RolePanel(),
        children = new Array[Int](child_capacity, no_node()),
        child_count = 0
    );
}

export def empty_state() : GuiState {
    return GuiState(
        hovered_node = no_node(),
        focused_node = no_node(),
        captured_node = no_node(),
        pressed_node = no_node(),
        needs_layout = true,
        needs_paint = true
    );
}

export def node_with_bounds(node : GuiNode, area : Bounds) : GuiNode {
    return GuiNode(
        id = node.id,
        parent = node.parent,
        bounds = area,
        visible = node.visible,
        enabled = node.enabled,
        needs_layout = true,
        needs_paint = true,
        repaint_boundary = node.repaint_boundary,
        role = node.role,
        children = node.children,
        child_count = node.child_count
    );
}

export def node_visible(node : GuiNode, visible : Bool) : GuiNode {
    return GuiNode(
        id = node.id,
        parent = node.parent,
        bounds = node.bounds,
        visible = visible,
        enabled = node.enabled,
        needs_layout = node.needs_layout,
        needs_paint = true,
        repaint_boundary = node.repaint_boundary,
        role = node.role,
        children = node.children,
        child_count = node.child_count
    );
}

export def node_enabled(node : GuiNode, enabled : Bool) : GuiNode {
    return GuiNode(
        id = node.id,
        parent = node.parent,
        bounds = node.bounds,
        visible = node.visible,
        enabled = enabled,
        needs_layout = node.needs_layout,
        needs_paint = true,
        repaint_boundary = node.repaint_boundary,
        role = node.role,
        children = node.children,
        child_count = node.child_count
    );
}

export def node_repaint_boundary(node : GuiNode, repaint_boundary : Bool) : GuiNode {
    return GuiNode(
        id = node.id,
        parent = node.parent,
        bounds = node.bounds,
        visible = node.visible,
        enabled = node.enabled,
        needs_layout = node.needs_layout,
        needs_paint = node.needs_paint,
        repaint_boundary = repaint_boundary,
        role = node.role,
        children = node.children,
        child_count = node.child_count
    );
}

export def mark_needs_layout(node : GuiNode) : GuiNode {
    return GuiNode(
        id = node.id,
        parent = node.parent,
        bounds = node.bounds,
        visible = node.visible,
        enabled = node.enabled,
        needs_layout = true,
        needs_paint = true,
        repaint_boundary = node.repaint_boundary,
        role = node.role,
        children = node.children,
        child_count = node.child_count
    );
}

export def mark_needs_paint(node : GuiNode) : GuiNode {
    return GuiNode(
        id = node.id,
        parent = node.parent,
        bounds = node.bounds,
        visible = node.visible,
        enabled = node.enabled,
        needs_layout = node.needs_layout,
        needs_paint = true,
        repaint_boundary = node.repaint_boundary,
        role = node.role,
        children = node.children,
        child_count = node.child_count
    );
}

export def clear_dirty(node : GuiNode) : GuiNode {
    return GuiNode(
        id = node.id,
        parent = node.parent,
        bounds = node.bounds,
        visible = node.visible,
        enabled = node.enabled,
        needs_layout = false,
        needs_paint = false,
        repaint_boundary = node.repaint_boundary,
        role = node.role,
        children = node.children,
        child_count = node.child_count
    );
}

export def add_child(parent : GuiNode, child_id : Int) : GuiNode {
    if (parent.child_count < parent.children.length()) {
        parent.children[parent.child_count] = child_id;
        return GuiNode(
            id = parent.id,
            parent = parent.parent,
            bounds = parent.bounds,
            visible = parent.visible,
            enabled = parent.enabled,
            needs_layout = true,
            needs_paint = true,
            repaint_boundary = parent.repaint_boundary,
            role = parent.role,
            children = parent.children,
            child_count = parent.child_count + 1
        );
    }
    return parent;
}

def is_valid_node(nodes : Array[GuiNode], index : Int) : Bool {
    return 0 <= index and index < nodes.length();
}

export def set_node_needs_layout(nodes : Array[GuiNode], index : Int) : Unit {
    var current : Int = index;
    while (is_valid_node(nodes, current)) {
        nodes[current] = mark_needs_layout(nodes[current]);
        current = nodes[current].parent;
    }
}

export def set_node_needs_paint(nodes : Array[GuiNode], index : Int) : Unit {
    var current : Int = index;
    while (is_valid_node(nodes, current)) {
        nodes[current] = mark_needs_paint(nodes[current]);
        if (nodes[current].repaint_boundary) {
            current = no_node();
        } else {
            current = nodes[current].parent;
        }
    }
}

export def set_subtree_needs_paint(nodes : Array[GuiNode], index : Int) : Unit {
    if (is_valid_node(nodes, index)) {
        set_node_needs_paint(nodes, index);
        var node : GuiNode = nodes[index];
        var i : Int = 0;
        while (i < node.child_count) {
            set_subtree_needs_paint(nodes, node.children[i]);
            i = i + 1;
        }
    }
}

export def clear_node_dirty(nodes : Array[GuiNode], index : Int) : Unit {
    if (0 <= index and index < nodes.length()) {
        nodes[index] = clear_dirty(nodes[index]);
    }
}

export def clear_subtree_dirty(nodes : Array[GuiNode], index : Int) : Unit {
    if (0 <= index and index < nodes.length()) {
        var node : GuiNode = nodes[index];
        nodes[index] = clear_dirty(node);
        var i : Int = 0;
        while (i < node.child_count) {
            clear_subtree_dirty(nodes, node.children[i]);
            i = i + 1;
        }
    }
}

export def has_dirty_nodes(nodes : Array[GuiNode]) : Bool {
    var i : Int = 0;
    while (i < nodes.length()) {
        if (nodes[i].needs_layout or nodes[i].needs_paint) {
            return true;
        }
        i = i + 1;
    }
    return false;
}

export def clear_dirty_nodes(nodes : Array[GuiNode]) : Unit {
    var i : Int = 0;
    while (i < nodes.length()) {
        nodes[i] = clear_dirty(nodes[i]);
        i = i + 1;
    }
}

export def hit_test(nodes : Array[GuiNode], root_index : Int, x : Int, y : Int) : Int {
    if (root_index < 0 or nodes.length() <= root_index) {
        return no_node();
    }

    var node : GuiNode = nodes[root_index];
    if (not node.visible or not node.enabled or not contains(node.bounds, x, y)) {
        return no_node();
    }

    var i : Int = node.child_count - 1;
    while (0 <= i) {
        var child_id : Int = node.children[i];
        var child_hit : Int = hit_test(nodes, child_id, x, y);
        if (0 <= child_hit) {
            return child_hit;
        }
        i = i - 1;
    }

    return root_index;
}

def mark_hover_change(nodes : Array[GuiNode], old_node : Int, new_node : Int) : Bool {
    if (old_node == new_node) {
        return false;
    }
    set_node_needs_paint(nodes, old_node);
    set_node_needs_paint(nodes, new_node);
    return true;
}

export def dispatch_event_result(nodes : Array[GuiNode], root_index : Int, state : GuiState, event : sdl.Event) : GuiDispatch {
    var hovered : Int = state.hovered_node;
    var focused : Int = state.focused_node;
    var captured : Int = state.captured_node;
    var pressed : Int = state.pressed_node;
    var dirty_layout : Bool = state.needs_layout;
    var dirty_paint : Bool = state.needs_paint;
    var target_node : Int = no_node();
    var clicked_node : Int = no_node();

    match event.kind {
        case EventMouseMove => {
            var target : Int = hit_test(nodes, root_index, event.x, event.y);
            if (0 <= captured) {
                target = captured;
            }
            target_node = target;
            if (mark_hover_change(nodes, hovered, target)) {
                dirty_paint = true;
            }
            hovered = target;
        }
        case EventMouseDown => {
            var target : Int = hit_test(nodes, root_index, event.x, event.y);
            target_node = target;
            captured = target;
            pressed = target;
            focused = target;
            if (0 <= target) {
                set_node_needs_paint(nodes, target);
                dirty_paint = true;
            }
            if (mark_hover_change(nodes, hovered, target)) {
                dirty_paint = true;
            }
            hovered = target;
        }
        case EventMouseUp => {
            var target : Int = hit_test(nodes, root_index, event.x, event.y);
            target_node = target;
            if (0 <= pressed) {
                set_node_needs_paint(nodes, pressed);
                dirty_paint = true;
            }
            if (0 <= pressed and pressed == target) {
                clicked_node = pressed;
            }
            if (mark_hover_change(nodes, hovered, target)) {
                dirty_paint = true;
            }
            hovered = target;
            captured = no_node();
            pressed = no_node();
        }
        case EventKeyDown => {
            if (0 <= focused) {
                set_node_needs_paint(nodes, focused);
                dirty_paint = true;
            }
        }
        case EventKeyUp => {
            if (0 <= focused) {
                set_node_needs_paint(nodes, focused);
                dirty_paint = true;
            }
        }
        case EventNone => {}
        case EventQuit => {}
        case EventWindowClose => {}
        case EventWindowMoved => {}
        case EventMouseWheel => {}
        case EventWindowResized => {}
        case EventTextInput => {}
    }

    return GuiDispatch(
        state = GuiState(
            hovered_node = hovered,
            focused_node = focused,
            captured_node = captured,
            pressed_node = pressed,
            needs_layout = dirty_layout,
            needs_paint = dirty_paint
        ),
        target_node = target_node,
        clicked_node = clicked_node
    );
}

export def dispatch_event(nodes : Array[GuiNode], root_index : Int, state : GuiState, event : sdl.Event) : GuiState {
    return dispatch_event_result(nodes, root_index, state, event).state;
}

export def consume_layout(state : GuiState) : GuiState {
    return GuiState(
        hovered_node = state.hovered_node,
        focused_node = state.focused_node,
        captured_node = state.captured_node,
        pressed_node = state.pressed_node,
        needs_layout = false,
        needs_paint = state.needs_paint
    );
}

export def consume_paint(state : GuiState) : GuiState {
    return GuiState(
        hovered_node = state.hovered_node,
        focused_node = state.focused_node,
        captured_node = state.captured_node,
        pressed_node = state.pressed_node,
        needs_layout = state.needs_layout,
        needs_paint = false
    );
}
