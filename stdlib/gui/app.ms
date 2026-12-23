module gui.app;

import gui.controls as controls;
import gui.render as render;
import std.list as list;
import ui.sdl as sdl;
from std.list import List, Nil, Cons;

export data ControlAction =
    ActionNone
  | ActionClick { node_id : Int }
  | ActionValueChanged { node_id : Int, value : Int };

export data MessageBatch[Msg] =
    Messages { items : List[Msg] };

export record AppDispatch {
    state : render.GuiState,
    dispatch : render.GuiDispatch
}

export record ButtonUpdate {
    action : ControlAction,
    needs_paint : Bool
}

export record ScrollBarUpdate {
    bar : controls.ScrollBar,
    action : ControlAction,
    needs_paint : Bool
}

export def empty_messages[Msg]() : MessageBatch[Msg] {
    return Messages(items = Nil());
}

export def emit_message[Msg](message : Msg) : MessageBatch[Msg] {
    return Messages(items = Cons(head = message, tail = Nil()));
}

export def append_messages[Msg](left : MessageBatch[Msg], right : MessageBatch[Msg]) : MessageBatch[Msg] {
    match left {
        case Messages { items = left_items } => {
            match right {
                case Messages { items = right_items } => {
                    return Messages(items = list.append[Msg](left_items, right_items));
                }
            }
        }
    }
}

export def has_messages[Msg](messages : MessageBatch[Msg]) : Bool {
    match messages {
        case Messages { items } => {
            match items {
                case Nil => return false;
                case Cons { head, tail } => return true;
            }
        }
    }
}

def apply_message_list[Model, Msg](model : Model, messages : List[Msg], update : Model -> Msg -> Model) : Model {
    match messages {
        case Nil => return model;
        case Cons { head, tail } => {
            return apply_message_list[Model, Msg](update(model)(head), tail, update);
        }
    }
}

export def apply_messages[Model, Msg](model : Model, messages : MessageBatch[Msg], update : Model -> Msg -> Model) : Model {
    match messages {
        case Messages { items } => return apply_message_list[Model, Msg](model, items, update);
    }
}

export def dispatch_event(nodes : Array[render.GuiNode], root_index : Int, state : render.GuiState, event : sdl.Event) : AppDispatch {
    var dispatch : render.GuiDispatch = render.dispatch_event_result(nodes, root_index, state, event);
    return AppDispatch(state = dispatch.state, dispatch = dispatch);
}

export def should_present(nodes : Array[render.GuiNode], state : render.GuiState) : Bool {
    return state.needs_layout or state.needs_paint or render.has_dirty_nodes(nodes);
}

export def presented(nodes : Array[render.GuiNode], state : render.GuiState) : render.GuiState {
    render.clear_dirty_nodes(nodes);
    var clean : render.GuiState = render.consume_layout(state);
    return render.consume_paint(clean);
}

export def click_action(dispatch : render.GuiDispatch, node_id : Int) : ControlAction {
    if (dispatch.clicked_node == node_id) {
        return ActionClick(node_id = node_id);
    }
    return ActionNone();
}

export def value_changed_action(node_id : Int, old_value : Int, new_value : Int) : ControlAction {
    if (old_value != new_value) {
        return ActionValueChanged(node_id = node_id, value = new_value);
    }
    return ActionNone();
}

export def click_messages[Msg](action : ControlAction, expected_node : Int, message : Msg) : MessageBatch[Msg] {
    match action {
        case ActionClick { node_id } => {
            if (node_id == expected_node) {
                return emit_message[Msg](message);
            }
            return empty_messages[Msg]();
        }
        case ActionValueChanged { node_id, value } => return empty_messages[Msg]();
        case ActionNone => return empty_messages[Msg]();
    }
}

export def value_messages[Msg](action : ControlAction, expected_node : Int, emit : Int -> Msg) : MessageBatch[Msg] {
    match action {
        case ActionClick { node_id } => return empty_messages[Msg]();
        case ActionValueChanged { node_id, value } => {
            if (node_id == expected_node) {
                return emit_message[Msg](emit(value));
            }
            return empty_messages[Msg]();
        }
        case ActionNone => return empty_messages[Msg]();
    }
}

def button_visual_changed(node_id : Int, old_state : render.GuiState, new_state : render.GuiState) : Bool {
    return (old_state.hovered_node == node_id) != (new_state.hovered_node == node_id)
        or (old_state.pressed_node == node_id) != (new_state.pressed_node == node_id);
}

export def update_button(node_id : Int, old_state : render.GuiState, new_state : render.GuiState, dispatch : render.GuiDispatch) : ButtonUpdate {
    var action : ControlAction = click_action(dispatch, node_id);
    return ButtonUpdate(
        action = action,
        needs_paint = button_visual_changed(node_id, old_state, new_state)
    );
}

export def button_update_messages[Msg](update : ButtonUpdate, node_id : Int, message : Msg) : MessageBatch[Msg] {
    return click_messages[Msg](update.action, node_id, message);
}

export def update_scrollbar(bar : controls.ScrollBar, node_id : Int, target_node : Int, event : sdl.Event) : ScrollBarUpdate {
    var old_value : Int = bar.value;
    var old_dragging : Bool = bar.dragging;
    var next : controls.ScrollBar = controls.scrollbar_handle_event(bar, node_id, target_node, event);
    var action : ControlAction = value_changed_action(node_id, old_value, next.value);
    return ScrollBarUpdate(
        bar = next,
        action = action,
        needs_paint = old_value != next.value or old_dragging != next.dragging
    );
}

export def scrollbar_update_messages[Msg](update : ScrollBarUpdate, node_id : Int, emit : Int -> Msg) : MessageBatch[Msg] {
    return value_messages[Msg](update.action, node_id, emit);
}

export def mark_action_needs_paint(nodes : Array[render.GuiNode], action : ControlAction) : Unit {
    match action {
        case ActionValueChanged { node_id, value } => render.set_node_needs_paint(nodes, node_id);
        case ActionClick { node_id } => render.set_node_needs_paint(nodes, node_id);
        case ActionNone => {}
    }
}
