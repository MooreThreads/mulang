module mugame.transform;

import mugame.surface as surface;
import std.math as math;
from mugame.surface import Surface;

def flip_once(source : Surface, mode : Int) : Surface {
    val result = surface.create(source.renderer, source.width, source.height);
    source.set_blend(0);
    result.blit_rotated(source, 0.0, 0, 0, source.width, source.height, mode);
    source.set_blend(1);
    return result;
}

export def scale(source : Surface, width : Int, height : Int) : Surface {
    val result = surface.create(source.renderer, width, height);
    source.set_blend(0);
    result.blit_scaled(source, 0, 0, width, height);
    source.set_blend(1);
    return result;
}

export def smoothscale(source : Surface, width : Int, height : Int) : Surface {
    return scale(source, width, height);
}

export def flip(source : Surface, horizontal : Bool, vertical : Bool) : Surface {
    var result = source.copy();
    if (horizontal) {
        val next = flip_once(result, 1);
        result.destroy();
        result = next;
    }
    if (vertical) {
        val next = flip_once(result, 2);
        result.destroy();
        result = next;
    }
    return result;
}

export def rotate(source : Surface, angle : Double) : Surface {
    val radians = math.radians(angle);
    val cosine = math.fabs(math.cos(radians));
    val sine = math.fabs(math.sin(radians));
    var width = cvtInt(cvtDouble(source.width) * cosine + cvtDouble(source.height) * sine);
    var height = cvtInt(cvtDouble(source.width) * sine + cvtDouble(source.height) * cosine);
    if (width < 1) {
        width = 1;
    }
    if (height < 1) {
        height = 1;
    }
    val result = surface.create(source.renderer, width, height);
    source.set_blend(0);
    result.blit_rotated(source, angle, 0, 0, width, height, 0);
    source.set_blend(1);
    return result;
}
