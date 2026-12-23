import mugame.display as display;
import mugame.draw as draw;
import mugame.event as event;
import mugame.font as font;
import mugame.image as image;
import mugame.key as key;
import mugame.mouse as mouse;
import mugame.sdl as sdl;
import mugame.time as time;
import mugame.transform as transform;
import mugame.rect as geometry;
import std.debug as debug;
import std.fs as fs;
import mugame.color as color;
import std.process as process;
import std.string as str;
import std.test as test;
from mugame.color import rgb, rgba, WHITE, RED, GREEN;

def native_available() : Bool {
    val home = process.environment("MULANG_HOME");
    return fs.exists(home + "/build/vm/libmulang_ext_mugame_sdl.so")
        or fs.exists(home + "/lib/libmulang_ext_mugame_sdl.so");
}

def require_native() : Unit {
    if (not native_available()) {
        test.skip("mugame native extension is unavailable");
    }
}

def use_headless() : Unit {
    display.init_with_driver("dummy");
}



def case_debug_marks(ignored : Unit) : Unit {
    val watch = debug.stopwatch("mugame-test");
    watch.mark("start");
    test.check_true("debug clock", 0 <= debug.clock_ms());
    debug.mark("point");
    watch.finish();
}

def case_helpers(ignored : Unit) : Unit {
    require_native();
    use_headless();
    test.check(test.int, "rgb clamps high", 255, color.rgb(300, -1, 128).r);
    test.check(test.int, "rgb clamps low", 0, color.rgb(300, -1, 128).g);
    test.check(test.int, "hex red", 17, color.hex(0x112233).r);
    test.check(test.int, "mix red", 255, color.mix(color.RED, color.BLUE, 0).r);
    test.check(test.int, "mix blue", 255, color.mix(color.RED, color.BLUE, 255).b);
    val first = geometry.rect(0, 0, 10, 10);
    val second = geometry.rect(5, 5, 10, 10);
    test.check_true("rect collide", geometry.collide(first, second));
    test.check_true("rect point", geometry.collidepoint(first, 9, 9));
    test.check_false("rect point outside", geometry.collidepoint(first, 10, 9));
    val overlap = geometry.intersection(first, second);
    test.check(test.int, "intersection x", 5, overlap.x);
    test.check(test.int, "intersection w", 5, overlap.w);
    val combined = geometry.union(first, second);
    test.check(test.int, "union w", 15, combined.w);
    test.check_true("contains", geometry.contains(geometry.rect(0, 0, 20, 20), first));

    val screen = display.set_mode(16, 16);
    val window = display.get_window_size();
    test.check(test.int, "window width", 16, window.x);
    test.check_true("key name", 0 < str.length(key.name(key.K_LEFT)));
    val position = mouse.get_pos();
    test.check_true("mouse x", -100000 < position.x and position.x < 100000);
    val buttons = mouse.get_pressed();
    test.check_false("mouse left", buttons.left);
    val waited = event.wait(0);
    test.check_true("wait timeout kind", 0 <= event.kind_code(waited) and event.kind_code(waited) <= 12);

    val tile = image.create(8, 8);
    tile.fill(rgb(255, 0, 0));
    val piece = tile.subsurface(2, 2, 4, 4);
    test.check(test.int, "subsurface width", 4, piece.get_width());
    test.check(test.int, "subsurface pixel", 255, piece.get_at(0, 0).r);
    val duplicate = tile.copy();
    test.check(test.int, "copy pixel", 255, duplicate.get_at(0, 0).r);
    val bounds = tile.get_rect();
    test.check(test.int, "rect width", 8, bounds.w);
    piece.destroy();
    duplicate.destroy();
    tile.destroy();
    display.quit();
}

def case_fill_and_shapes(ignored : Unit) : Unit {
    require_native();
    use_headless();
    val screen = display.set_mode(64, 48);
    draw.fill(screen, rgb(10, 20, 30));
    test.check(test.int, "background red", 10, screen.get_at(0, 0).r);
    test.check(test.int, "background green", 20, screen.get_at(0, 0).g);
    test.check(test.int, "background blue", 30, screen.get_at(0, 0).b);
    draw.fill_rect(screen, rgb(200, 40, 60), 4, 4, 8, 8);
    test.check(test.int, "rect red", 200, screen.get_at(5, 5).r);
    test.check(test.int, "rect green", 40, screen.get_at(5, 5).g);
    test.check(test.int, "rect blue", 60, screen.get_at(5, 5).b);
    test.check(test.int, "outside unchanged", 10, screen.get_at(0, 0).r);
    draw.circle(screen, WHITE, 32, 24, 10, 0);
    test.check(test.int, "circle center", 255, screen.get_at(32, 24).r);
    display.flip();
    display.quit();
}

def case_alpha_blend(ignored : Unit) : Unit {
    require_native();
    use_headless();
    val screen = display.set_mode(32, 32);
    draw.fill(screen, rgb(0, 0, 0));
    draw.fill_rect(screen, rgba(255, 255, 255, 128), 0, 0, 32, 32);
    val red = screen.get_at(16, 16).r;
    test.check_true("alpha blend is partial", 100 < red and red < 200);
    display.quit();
}

def case_offscreen_blit(ignored : Unit) : Unit {
    require_native();
    use_headless();
    val screen = display.set_mode(64, 64);
    draw.fill(screen, rgb(0, 0, 0));
    val tile = image.create(16, 16);
    tile.fill(rgb(0, 255, 0));
    screen.blit(tile, 10, 10);
    test.check(test.int, "blit red", 0, screen.get_at(11, 11).r);
    test.check(test.int, "blit green", 255, screen.get_at(11, 11).g);
    test.check(test.int, "blit blue", 0, screen.get_at(11, 11).b);
    tile.set_alpha(0);
    screen.blit(tile, 40, 40);
    test.check(test.int, "transparent tile", 0, screen.get_at(41, 41).g);
    tile.destroy();
    display.quit();
}

def case_clip_rect(ignored : Unit) : Unit {
    require_native();
    use_headless();
    val screen = display.set_mode(64, 64);
    draw.fill(screen, rgb(0, 0, 0));
    screen.set_clip(10, 10, 8, 8);
    draw.fill_rect(screen, rgb(255, 0, 0), 0, 0, 64, 64);
    test.check(test.int, "inside clip", 255, screen.get_at(12, 12).r);
    test.check(test.int, "outside clip", 0, screen.get_at(2, 2).r);
    screen.clear_clip();
    draw.fill_rect(screen, rgb(0, 0, 255), 0, 0, 4, 4);
    test.check(test.int, "clip cleared", 255, screen.get_at(1, 1).b);
    display.quit();
}

def case_image_roundtrip(ignored : Unit) : Unit {
    require_native();
    use_headless();
    val directory = test.temp_dir();
    val path = directory + "/frame.png";
    val screen = display.set_mode(80, 60);
    draw.fill(screen, rgb(12, 34, 56));
    draw.fill_rect(screen, rgb(200, 100, 50), 20, 20, 24, 16);
    display.flip();
    screen.save(path);
    test.check_true("screenshot exists", fs.exists(path));
    val loaded = image.load(path);
    test.check(test.int, "loaded width", 80, loaded.get_width());
    test.check(test.int, "loaded height", 60, loaded.get_height());
    draw.fill(screen, rgb(0, 0, 0));
    screen.blit(loaded, 0, 0);
    test.check(test.int, "loaded pixel red", 200, screen.get_at(21, 21).r);
    loaded.destroy();
    display.quit();
}



def case_alpha_roundtrip(ignored : Unit) : Unit {
    require_native();
    use_headless();
    val directory = test.temp_dir();
    val path = directory + "/alpha.png";
    val screen = display.set_mode(8, 8);
    val sprite = image.create(4, 4);
    sprite.fill(rgba(255, 0, 0, 128));
    sprite.save(path);
    val loaded = image.load(path);
    draw.fill(screen, WHITE);
    screen.blit(loaded, 0, 0);
    test.check(test.int, "straight alpha red", 255, screen.get_at(1, 1).r);
    test.check_true("straight alpha green", 120 <= screen.get_at(1, 1).g and screen.get_at(1, 1).g <= 135);
    sprite.destroy();
    loaded.destroy();
    display.quit();
}

def case_color_key(ignored : Unit) : Unit {
    require_native();
    use_headless();
    val directory = test.temp_dir();
    val path = directory + "/sprite.png";
    val screen = display.set_mode(32, 32);
    draw.fill(screen, rgb(255, 0, 255));
    draw.fill_rect(screen, rgb(255, 0, 0), 8, 8, 8, 8);
    screen.save(path);
    val sprite = image.load_colorkey(path, rgb(255, 0, 255));
    draw.fill(screen, rgb(0, 0, 0));
    screen.blit(sprite, 0, 0);
    test.check(test.int, "color key transparent", 0, screen.get_at(0, 0).r);
    test.check(test.int, "sprite kept", 255, screen.get_at(9, 9).r);
    sprite.destroy();
    display.quit();
}

def case_transform(ignored : Unit) : Unit {
    require_native();
    use_headless();
    val screen = display.set_mode(64, 64);
    draw.fill(screen, rgb(0, 0, 0));
    val tile = image.create(8, 8);
    tile.fill(rgb(255, 0, 0));
    val scaled = transform.scale(tile, 16, 12);
    test.check(test.int, "scaled width", 16, scaled.get_width());
    test.check(test.int, "scaled height", 12, scaled.get_height());
    val stripe = image.create(2, 1);
    stripe.fill_rect(RED, 0, 0, 1, 1);
    stripe.fill_rect(GREEN, 1, 0, 1, 1);
    val flipped = transform.flip(stripe, true, false);
    test.check(test.int, "flipped width", 2, flipped.get_width());
    test.check(test.int, "flipped left green", 255, flipped.get_at(0, 0).g);
    test.check(test.int, "flipped right red", 255, flipped.get_at(1, 0).r);
    stripe.destroy();
    val rotated = transform.rotate(tile, 45.0);
    test.check_true("rotated has area", 0 < rotated.get_width() and 0 < rotated.get_height());
    screen.blit(scaled, 4, 4);
    test.check(test.int, "scaled blit", 255, screen.get_at(10, 10).r);
    val alpha_tile = image.create(2, 2);
    alpha_tile.fill(rgba(255, 0, 0, 128));
    val alpha_scaled = transform.scale(alpha_tile, 4, 4);
    draw.fill(screen, WHITE);
    screen.blit(alpha_scaled, 0, 0);
    test.check(test.int, "scaled alpha red", 255, screen.get_at(1, 1).r);
    alpha_scaled.destroy();
    alpha_tile.destroy();
    scaled.destroy();
    flipped.destroy();
    rotated.destroy();
    tile.destroy();
    display.quit();
}

def case_font(ignored : Unit) : Unit {
    require_native();
    use_headless();
    if (not sdl.ttf_available()) {
        test.skip("SDL_ttf is unavailable");
    }
    val path = "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf";
    if (not fs.exists(path)) {
        test.skip("DejaVuSans is unavailable");
    }
    val screen = display.set_mode(128, 64);
    draw.fill(screen, rgb(0, 0, 0));
    val face = font.load(path, 20);
    test.check_true("font height", 0 < font.height(face));
    val text = font.render(face, "Mugame", WHITE);
    test.check_true("text width", 0 < text.get_width());
    test.check_true("text height", 0 < text.get_height());
    val blank = font.render(face, "", WHITE);
    test.check(test.int, "empty text width", 1, blank.get_width());
    test.check(test.int, "empty text height", 1, blank.get_height());
    blank.destroy();
    screen.blit(text, 4, 4);
    draw.fill_rect(screen, rgb(255, 255, 255), 0, 0, 2, 2);
    test.check(test.int, "draw over text", 255, screen.get_at(0, 0).r);
    text.destroy();
    font.destroy(face);
    display.quit();
}

def case_clock(ignored : Unit) : Unit {
    require_native();
    use_headless();
    val clock = time.clock(60);
    val first = clock.tick();
    test.check(test.int, "first tick", 0, first);
    time.delay(4);
    val second = clock.tick();
    test.check_true("second tick nonnegative", 0 <= second);
    test.check_true("ticks advance", 0 < time.get_ticks());
    test.check_true("fps nonnegative", 0 <= clock.get_fps());
    display.quit();
}

def case_events(ignored : Unit) : Unit {
    require_native();
    use_headless();
    val screen = display.set_mode(32, 32);
    val events = event.get();
    test.check_true("event array", 0 <= events.length());
    val value = event.poll();
    test.check_true("poll kind is in range", 0 <= event.kind_code(value) and event.kind_code(value) <= 12);
    display.quit();
}

test.run("mugame", [
    test.group("native", [
        test.test_case("debug marks", case_debug_marks),
        test.test_case("helpers", case_helpers),
        test.test_case("fill and shapes", case_fill_and_shapes),
        test.test_case("alpha blend", case_alpha_blend),
        test.test_case("offscreen blit", case_offscreen_blit),
        test.test_case("clip rect", case_clip_rect),
        test.test_case("image roundtrip", case_image_roundtrip),
        test.test_case("color key", case_color_key),
        test.test_case("alpha roundtrip", case_alpha_roundtrip),
        test.test_case("transform", case_transform),
        test.test_case("font", case_font),
        test.test_case("clock", case_clock),
        test.test_case("events", case_events)
    ])
]);
