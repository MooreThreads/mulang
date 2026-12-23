module mugame.gl;

# Bridge between the mugl offscreen GL renderer and mugame presentation:
# a streaming texture that receives one frame of RGBA pixels per game tick.

import mugame.sdl as sdl;
from mugame.surface import Surface;
from std.tensor import F32;

# Creates a Surface backed by a streaming texture for per-frame uploads.
export def frame_surface(renderer : sdl.Renderer, width : Int, height : Int) : Surface {
    val texture = sdl.create_streaming_texture(renderer, width, height);
    return Surface(
        renderer = renderer,
        texture = texture,
        width = width,
        height = height,
        is_screen = false
    );
}

# pixels holds width*height*4 contiguous RGBA floats in 0..1, top row first.
export def upload_frame[N : Int](surface : Surface, width : Int, height : Int, pixels : Tensor[F32, N]) : Unit {
    sdl.update_texture_rgba_f32(surface.texture, width, height, pixels);
}
