module gui.text_cache;

import std.hash as hash;
import std.hash_map as hash_map;
import ui.sdl as sdl;
from gui.color import Color;
from gui.display import Surface;
from std.list import List, Nil, Cons, Option, None, Some;
from std.hash_map import HashMap;
from ui.sdl import Texture;

export record TextTextureKey {
    renderer_handle : Int,
    font_handle : Int,
    text : String,
    r : Int,
    g : Int,
    b : Int,
    a : Int
}

export record TextTextureCache {
    entries : HashMap[TextTextureKey, Texture]
}

export record TextTextureResult {
    cache : TextTextureCache,
    texture : sdl.Texture
}

def empty_texture() : sdl.Texture {
    return sdl.Texture(handle = 0 - 1, w = 0, h = 0);
}

export def text_texture_key(surface : Surface, font : sdl.Font, color : Color, text : String) : TextTextureKey {
    return TextTextureKey(
        renderer_handle = surface.renderer.handle,
        font_handle = font.handle,
        text = text,
        r = color.r,
        g = color.g,
        b = color.b,
        a = color.a
    );
}

export def text_texture_key_eq(left : TextTextureKey) : TextTextureKey -> Bool {
    return $right : TextTextureKey =>
        left.renderer_handle == right.renderer_handle
        and left.font_handle == right.font_handle
        and left.text == right.text
        and left.r == right.r
        and left.g == right.g
        and left.b == right.b
        and left.a == right.a;
}

export def text_texture_key_hash(key : TextTextureKey) : Int {
    var result : Int = hash.seed();
    result = hash.combine(result, hash.hash_int(key.renderer_handle));
    result = hash.combine(result, hash.hash_int(key.font_handle));
    result = hash.combine(result, hash.hash_string(key.text));
    result = hash.combine(result, hash.hash_int(key.r));
    result = hash.combine(result, hash.hash_int(key.g));
    result = hash.combine(result, hash.hash_int(key.b));
    result = hash.combine(result, hash.hash_int(key.a));
    return result;
}

def key_eq(left : TextTextureKey) : TextTextureKey -> Bool {
    return text_texture_key_eq(left);
}

def key_hash(key : TextTextureKey) : Int {
    return text_texture_key_hash(key);
}

export def create(capacity : Int) : TextTextureCache {
    return TextTextureCache(entries = hash_map.create[TextTextureKey, Texture](capacity));
}

def with_entries(entries : HashMap[TextTextureKey, Texture]) : TextTextureCache {
    return TextTextureCache(entries = entries);
}

def make_texture(surface : Surface, font : sdl.Font, color : Color, text : String) : Texture {
    return sdl.create_ttf_text_texture(surface.renderer, font, color.r, color.g, color.b, color.a, text);
}

export def get_or_create(surface : Surface, cache : TextTextureCache, font : sdl.Font, color : Color, text : String) : TextTextureResult {
    var key : TextTextureKey = text_texture_key(surface, font, color, text);
    match hash_map.get[TextTextureKey, Texture](cache.entries, key, key_hash, key_eq) {
        case Some { value } => return TextTextureResult(cache = cache, texture = value);
        case None => {}
    }

    var next : Texture = make_texture(surface, font, color, text);
    hash_map.put[TextTextureKey, Texture](cache.entries, key, next, key_hash, key_eq);
    return TextTextureResult(cache = cache, texture = next);
}

def destroy_entries(entries : List[Texture]) : Unit {
    match entries {
        case Nil => {}
        case Cons { head, tail } => {
            sdl.destroy_texture(head);
            destroy_entries(tail);
        }
    }
}

export def destroy(cache : TextTextureCache) : Unit {
    destroy_entries(hash_map.values[TextTextureKey, Texture](cache.entries));
}
