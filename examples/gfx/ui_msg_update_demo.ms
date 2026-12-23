import gui.app as app;
import gui.controls as ui;
import gui.render as render;
import ui.sdl as sdl;
from gui.controls import ButtonNormal, Vertical, bounds;
from gui.render import RoleButton, RoleGeneric, RoleScrollBar;
from ui.sdl import EventMouseDown, EventMouseMove, EventMouseUp;

data Msg =
    IncrementClicked
  | ScrollChanged { value : Int };

record Model {
    clicks : Int,
    scroll : Int
}

record Screen {
    button : ui.Button,
    scrollbar : ui.ScrollBar,
    status : String
}

def apply_update(model : Model, message : Msg) : Model {
    match message {
        case IncrementClicked => {
            return Model(clicks = model.clicks + 1, scroll = model.scroll);
        }
        case ScrollChanged { value } => {
            return Model(clicks = model.clicks, scroll = value);
        }
    }
}

def update(model : Model) : Msg -> Model {
    return $message : Msg => apply_update(model, message);
}

def view(model : Model) : Screen {
    var style : ui.Style = ui.default_style();
    var button : ui.Button = ui.Button(
        bounds = bounds(10, 10, 60, 30),
        text = "Click",
        font = sdl.Font(handle = 1),
        style = style,
        state = ButtonNormal(),
        enabled = true
    );
    var scrollbar : ui.ScrollBar = ui.scrollbar_with_value(
        ui.create_scrollbar(bounds(10, 50, 20, 80), Vertical(), 0, 100, 20),
        model.scroll
    );
    return Screen(
        button = button,
        scrollbar = scrollbar,
        status = "clicks: %d, scroll: %d" % (model.clicks, model.scroll)
    );
}

var none : Int = render.no_node();
var button_node : Int = 1;
var scroll_node : Int = 2;
var nodes : Array[render.GuiNode] = new Array[render.GuiNode](3, render.create_node(none, none, bounds(0, 0, 0, 0), RoleGeneric(), 0));
nodes[0] = render.create_root(bounds(0, 0, 100, 140), 2);
nodes[button_node] = render.create_node(button_node, 0, bounds(10, 10, 60, 30), RoleButton(), 0);
nodes[scroll_node] = render.create_node(scroll_node, 0, bounds(10, 50, 20, 80), RoleScrollBar(), 0);
nodes[0] = render.add_child(nodes[0], button_node);
nodes[0] = render.add_child(nodes[0], scroll_node);

var model : Model = Model(clicks = 0, scroll = 0);
var screen : Screen = view(model);
print(screen.status);

var state : render.GuiState = render.empty_state();
var old_state : render.GuiState = state;
var app_dispatch : app.AppDispatch = app.dispatch_event(nodes, 0, state, sdl.Event(kind = EventMouseDown(), key = 0, x = 20, y = 20, button = 1));
state = app_dispatch.state;
old_state = state;
app_dispatch = app.dispatch_event(nodes, 0, state, sdl.Event(kind = EventMouseUp(), key = 0, x = 20, y = 20, button = 1));
var button_update : app.ButtonUpdate = app.update_button(button_node, old_state, app_dispatch.state, app_dispatch.dispatch);
var increment : Msg = IncrementClicked();
var messages = app.button_update_messages(button_update, button_node, increment);
model = app.apply_messages(model, messages, update);
screen = view(model);
print(app.has_messages(messages));
print(screen.status);

app_dispatch = app.dispatch_event(nodes, 0, app_dispatch.state, sdl.Event(kind = EventMouseDown(), key = 0, x = 15, y = 55, button = 1));
state = app_dispatch.state;
var scrollbar_update : app.ScrollBarUpdate = app.update_scrollbar(screen.scrollbar, scroll_node, app_dispatch.dispatch.target_node, sdl.Event(kind = EventMouseDown(), key = 0, x = 15, y = 55, button = 1));
var bar : ui.ScrollBar = scrollbar_update.bar;
app_dispatch = app.dispatch_event(nodes, 0, state, sdl.Event(kind = EventMouseMove(), key = 0, x = 15, y = 90, button = 0));
scrollbar_update = app.update_scrollbar(bar, scroll_node, app_dispatch.dispatch.target_node, sdl.Event(kind = EventMouseMove(), key = 0, x = 15, y = 90, button = 0));
var scroll_message : Int -> Msg = ScrollChanged;
messages = app.scrollbar_update_messages(scrollbar_update, scroll_node, scroll_message);
model = app.apply_messages(model, messages, update);
screen = view(model);
print(app.has_messages(messages));
print(screen.status);
