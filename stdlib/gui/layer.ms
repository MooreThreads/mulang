module gui.layer;

import ui.sdl as sdl;
from gui.color import Color;
from gui.controls import Bounds, Panel;
from gui.display import Surface;
import gui.render as render;

export record Layer {
    texture : sdl.Texture,
    width : Int,
    height : Int,
    dirty : Bool
}

export record CachedDrawResult[T] {
    value : T,
    layer : Layer
}

def invalid_handle() : Int {
    return 0 - 1;
}

def empty_texture(width : Int, height : Int) : sdl.Texture {
    return sdl.Texture(handle = invalid_handle(), w = width, h = height);
}

export def placeholder(width : Int, height : Int) : Layer {
    return Layer(
        texture = empty_texture(width, height),
        width = width,
        height = height,
        dirty = true
    );
}

export def placeholder_for_bounds(area : Bounds) : Layer {
    return placeholder(area.w, area.h);
}

export def placeholder_for_panel(panel : Panel) : Layer {
    return placeholder_for_bounds(panel.bounds);
}

export def is_ready(layer : Layer) : Bool {
    return 0 <= layer.texture.handle;
}

export def create(surface : Surface, width : Int, height : Int) : Layer {
    return Layer(
        texture = sdl.create_target_texture(surface.renderer, width, height),
        width = width,
        height = height,
        dirty = true
    );
}

export def create_full_surface(surface : Surface) : Layer {
    return create(surface, surface.width, surface.height);
}

export def create_for_bounds(surface : Surface, area : Bounds) : Layer {
    return create(surface, area.w, area.h);
}

export def create_for_panel(surface : Surface, panel : Panel) : Layer {
    return create_for_bounds(surface, panel.bounds);
}

export def mark_dirty(layer : Layer) : Layer {
    return Layer(texture = layer.texture, width = layer.width, height = layer.height, dirty = true);
}

export def clear_dirty(layer : Layer) : Layer {
    return Layer(texture = layer.texture, width = layer.width, height = layer.height, dirty = false);
}

export def begin(surface : Surface, layer : Layer, clear_color : Color) : Unit {
    sdl.set_texture_target(surface.renderer, layer.texture);
    sdl.set_draw_color(surface.renderer, clear_color.r, clear_color.g, clear_color.b, clear_color.a);
    sdl.clear(surface.renderer);
}

export def finish(surface : Surface) : Unit {
    sdl.reset_render_target(surface.renderer);
}

export def draw(surface : Surface, layer : Layer, x : Int, y : Int) : Unit {
    sdl.draw_texture(surface.renderer, layer.texture, x, y);
}

export def draw_in_bounds(surface : Surface, layer : Layer, area : Bounds) : Unit {
    draw(surface, layer, area.x, area.y);
}

export def draw_panel(surface : Surface, layer : Layer, panel : Panel) : Unit {
    draw_in_bounds(surface, layer, panel.bounds);
}

export def should_redraw(nodes : Array[render.GuiNode], node_id : Int, layer : Layer) : Bool {
    if (layer.dirty) {
        return true;
    }
    if (node_id < 0 or nodes.length() <= node_id) {
        return layer.dirty;
    }
    return nodes[node_id].needs_layout or nodes[node_id].needs_paint;
}

export def draw_cached_in_bounds[T](
    surface : Surface,
    nodes : Array[render.GuiNode],
    node_id : Int,
    cached_layer : Layer,
    area : Bounds,
    clear_color : Color,
    state : T,
    draw_local : T -> T
) : CachedDrawResult[T] {
    if (should_redraw(nodes, node_id, cached_layer)) {
        begin(surface, cached_layer, clear_color);
        var next_state : T = draw_local(state);
        finish(surface);
        var clean_layer : Layer = clear_dirty(cached_layer);
        draw_in_bounds(surface, clean_layer, area);
        return CachedDrawResult[T](value = next_state, layer = clean_layer);
    }

    draw_in_bounds(surface, cached_layer, area);
    return CachedDrawResult[T](value = state, layer = cached_layer);
}

export def draw_panel_cached[T](
    surface : Surface,
    nodes : Array[render.GuiNode],
    node_id : Int,
    panel_layer : Layer,
    panel : Panel,
    state : T,
    draw_local : T -> T
) : CachedDrawResult[T] {
    return draw_cached_in_bounds[T](
        surface,
        nodes,
        node_id,
        panel_layer,
        panel.bounds,
        panel.fill,
        state,
        draw_local
    );
}

export def sync_dirty(nodes : Array[render.GuiNode], node_id : Int, layer : Layer) : Layer {
    if (should_redraw(nodes, node_id, layer)) {
        return mark_dirty(layer);
    }
    return clear_dirty(layer);
}

export def presented(nodes : Array[render.GuiNode], node_id : Int, layer : Layer) : Layer {
    render.clear_subtree_dirty(nodes, node_id);
    return clear_dirty(layer);
}

export def destroy(layer : Layer) : Unit {
    if (is_ready(layer)) {
        sdl.destroy_texture(layer.texture);
    }
}
