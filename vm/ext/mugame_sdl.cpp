// mugame.sdl: SDL3 backend for the pygame-like Mulang game API.
//
// The module intentionally owns its SDL resources and event state. A Mulang
// program should use either ui.sdl or mugame.sdl, not both, because each native
// module manages SDL initialization independently.

#include "mulang_vm/external_abi.h"
#include "mulang_tensor/backend.h"

#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>
#if MULANG_GAME_HAS_TTF
#include <SDL3_ttf/SDL_ttf.h>
#endif

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace {

constexpr std::int64_t kEventNone = 0;
constexpr std::int64_t kEventQuit = 1;
constexpr std::int64_t kEventWindowClose = 2;
constexpr std::int64_t kEventWindowResize = 3;
constexpr std::int64_t kEventWindowFocusGained = 4;
constexpr std::int64_t kEventWindowFocusLost = 5;
constexpr std::int64_t kEventKeyDown = 6;
constexpr std::int64_t kEventKeyUp = 7;
constexpr std::int64_t kEventTextInput = 8;
constexpr std::int64_t kEventMouseMove = 9;
constexpr std::int64_t kEventMouseDown = 10;
constexpr std::int64_t kEventMouseUp = 11;
constexpr std::int64_t kEventMouseWheel = 12;

enum class ResourceKind {
  Window,
  Renderer,
  Texture,
  Font,
};

struct ClipState {
  bool enabled = false;
  SDL_Rect rect{0, 0, 0, 0};
};

struct ResourceEntry {
  explicit ResourceEntry(ResourceKind value) : kind(value) {}

  ResourceKind kind;
  std::int64_t handle = 0;
  SDL_Window* window = nullptr;
  SDL_Renderer* renderer = nullptr;
  SDL_Texture* texture = nullptr;
  std::int64_t window_handle = 0;
  std::int64_t renderer_handle = 0;
  int width = 0;
  int height = 0;
  bool is_screen = false;
  std::int64_t current_target = 0;
  ClipState clip;
#if MULANG_GAME_HAS_TTF
  TTF_Font* font = nullptr;
#endif
};

struct LastEventState {
  std::int64_t kind = kEventNone;
  std::int64_t key = 0;
  std::int64_t scancode = 0;
  std::int64_t mod = 0;
  std::int64_t repeat = 0;
  std::int64_t x = 0;
  std::int64_t y = 0;
  std::int64_t dx = 0;
  std::int64_t dy = 0;
  std::int64_t button = 0;
  std::int64_t wheel_x = 0;
  std::int64_t wheel_y = 0;
  std::int64_t window_width = 0;
  std::int64_t window_height = 0;
  std::string text;
};

std::unordered_map<std::int64_t, ResourceEntry> g_resources;
std::int64_t g_next_handle = 1;
std::int64_t g_primary_renderer = 0;
bool g_sdl_initialized = false;
#if MULANG_GAME_HAS_TTF
bool g_ttf_initialized = false;
#endif
LastEventState g_last_event;
bool g_have_mouse_position = false;
std::int64_t g_last_mouse_x = 0;
std::int64_t g_last_mouse_y = 0;
std::string g_string_result;

bool fail(MLGExtError* out_error, const char* message) {
  if (out_error != nullptr) {
    out_error->message = message;
  }
  return false;
}

bool fail_sdl(MLGExtError* out_error) {
  const char* message = SDL_GetError();
  if (message == nullptr || *message == '\0') {
    message = "SDL operation failed";
  }
  return fail(out_error, message);
}

bool succeed_unit(MLGExtValue* out_result) {
  if (out_result != nullptr) {
    out_result->tag = MLG_EXT_UNIT;
  }
  return true;
}

bool succeed_int64(MLGExtValue* out_result, std::int64_t value) {
  if (out_result != nullptr) {
    out_result->tag = MLG_EXT_I64;
    out_result->as.i64 = value;
  }
  return true;
}

bool succeed_bool(MLGExtValue* out_result, bool value) {
  if (out_result != nullptr) {
    out_result->tag = MLG_EXT_BOOL;
    out_result->as.boolean = value ? 1 : 0;
  }
  return true;
}

bool succeed_string(MLGExtValue* out_result, const std::string& value) {
  g_string_result.assign(value);
  if (out_result != nullptr) {
    out_result->tag = MLG_EXT_STRING;
    out_result->as.string.data = g_string_result.data();
    out_result->as.string.length = static_cast<std::uint32_t>(g_string_result.size());
  }
  return true;
}

bool expect_argc(uint32_t argc, uint32_t expected, MLGExtError* out_error, const char* message) {
  if (argc == expected) {
    return true;
  }
  return fail(out_error, message);
}

bool read_one(const MLGExtValue& value, std::int64_t* out_value, MLGExtError* out_error) {
  if (value.tag != MLG_EXT_I64) {
    return fail(out_error, "expected an Int argument");
  }
  *out_value = value.as.i64;
  return true;
}

bool read_one(const MLGExtValue& value, int* out_value, MLGExtError* out_error) {
  std::int64_t parsed = 0;
  if (!read_one(value, &parsed, out_error)) {
    return false;
  }
  if (parsed < static_cast<std::int64_t>(std::numeric_limits<int>::min())
      || parsed > static_cast<std::int64_t>(std::numeric_limits<int>::max())) {
    return fail(out_error, "Int argument is out of range");
  }
  *out_value = static_cast<int>(parsed);
  return true;
}

bool read_one(const MLGExtValue& value, Uint8* out_value, MLGExtError* out_error) {
  int parsed = 0;
  if (!read_one(value, &parsed, out_error)) {
    return false;
  }
  if (parsed < 0 || parsed > 255) {
    return fail(out_error, "color component must be within 0..255");
  }
  *out_value = static_cast<Uint8>(parsed);
  return true;
}

bool read_one(const MLGExtValue& value, bool* out_value, MLGExtError* out_error) {
  if (value.tag != MLG_EXT_BOOL) {
    return fail(out_error, "expected a Bool argument");
  }
  *out_value = value.as.boolean != 0;
  return true;
}

bool read_one(const MLGExtValue& value, double* out_value, MLGExtError* out_error) {
  if (value.tag != MLG_EXT_F64) {
    return fail(out_error, "expected a Double argument");
  }
  *out_value = value.as.f64;
  return true;
}

bool read_one(const MLGExtValue& value, std::string* out_value, MLGExtError* out_error) {
  if (value.tag != MLG_EXT_STRING) {
    return fail(out_error, "expected a String argument");
  }
  if (value.as.string.data != nullptr) {
    out_value->assign(value.as.string.data, value.as.string.length);
  } else {
    out_value->clear();
  }
  return true;
}

template <typename... Ts>
bool read_args(const MLGExtValue* args, uint32_t argc, MLGExtError* out_error, Ts&... out) {
  uint32_t index = 0;
  bool ok = true;
  auto read = [&](auto& value) {
    if (!ok) {
      return;
    }
    if (index >= argc) {
      ok = false;
      return;
    }
    ok = read_one(args[index++], &value, out_error);
  };
  (read(out), ...);
  return ok;
}

std::int64_t next_handle() {
  return g_next_handle++;
}

ResourceEntry* find_resource(std::int64_t handle, ResourceKind kind) {
  const auto found = g_resources.find(handle);
  if (found == g_resources.end() || found->second.kind != kind) {
    return nullptr;
  }
  return &found->second;
}

ResourceEntry* require_renderer(std::int64_t handle, MLGExtError* out_error) {
  ResourceEntry* entry = find_resource(handle, ResourceKind::Renderer);
  if (entry == nullptr) {
    fail(out_error, "invalid renderer handle");
  }
  return entry;
}

ResourceEntry* require_window(std::int64_t handle, MLGExtError* out_error) {
  ResourceEntry* entry = find_resource(handle, ResourceKind::Window);
  if (entry == nullptr) {
    fail(out_error, "invalid window handle");
  }
  return entry;
}

std::int64_t register_window(SDL_Window* window) {
  const std::int64_t handle = next_handle();
  ResourceEntry entry(ResourceKind::Window);
  entry.handle = handle;
  entry.window = window;
  g_resources.emplace(handle, entry);
  return handle;
}

std::int64_t register_renderer(SDL_Renderer* renderer, std::int64_t window_handle) {
  const std::int64_t handle = next_handle();
  ResourceEntry entry(ResourceKind::Renderer);
  entry.handle = handle;
  entry.renderer = renderer;
  entry.window_handle = window_handle;
  entry.current_target = 0;
  g_resources.emplace(handle, entry);
  if (g_primary_renderer == 0) {
    g_primary_renderer = handle;
  }
  return handle;
}

std::int64_t register_texture(SDL_Texture* texture, std::int64_t renderer_handle, int width, int height) {
  const std::int64_t handle = next_handle();
  ResourceEntry entry(ResourceKind::Texture);
  entry.handle = handle;
  entry.texture = texture;
  entry.renderer_handle = renderer_handle;
  entry.width = width;
  entry.height = height;
  g_resources.emplace(handle, entry);
  return handle;
}

#if MULANG_GAME_HAS_TTF
std::int64_t register_font(TTF_Font* font) {
  const std::int64_t handle = next_handle();
  ResourceEntry entry(ResourceKind::Font);
  entry.handle = handle;
  entry.font = font;
  g_resources.emplace(handle, entry);
  return handle;
}
#endif

std::vector<std::int64_t> handles_of_kind(ResourceKind kind) {
  std::vector<std::int64_t> handles;
  for (const auto& item : g_resources) {
    if (item.second.kind == kind) {
      handles.push_back(item.first);
    }
  }
  std::sort(handles.begin(), handles.end());
  return handles;
}

std::vector<std::int64_t> renderer_handles_for_window(std::int64_t window_handle) {
  std::vector<std::int64_t> handles;
  for (const auto& item : g_resources) {
    if (item.second.kind == ResourceKind::Renderer && item.second.window_handle == window_handle) {
      handles.push_back(item.first);
    }
  }
  std::sort(handles.begin(), handles.end());
  return handles;
}

std::vector<std::int64_t> texture_handles_for_renderer(std::int64_t renderer_handle) {
  std::vector<std::int64_t> handles;
  for (const auto& item : g_resources) {
    if (item.second.kind == ResourceKind::Texture && item.second.renderer_handle == renderer_handle) {
      handles.push_back(item.first);
    }
  }
  std::sort(handles.begin(), handles.end());
  return handles;
}

void destroy_texture_handle(std::int64_t handle) {
  const auto found = g_resources.find(handle);
  if (found == g_resources.end()) {
    return;
  }
  for (auto& item : g_resources) {
    if (item.second.kind == ResourceKind::Renderer && item.second.current_target == handle) {
      item.second.current_target = -2;
    }
  }
  if (found->second.texture != nullptr) {
    SDL_DestroyTexture(found->second.texture);
  }
  g_resources.erase(found);
}

#if MULANG_GAME_HAS_TTF
void destroy_font_handle(std::int64_t handle) {
  const auto found = g_resources.find(handle);
  if (found == g_resources.end()) {
    return;
  }
  if (found->second.font != nullptr) {
    TTF_CloseFont(found->second.font);
  }
  g_resources.erase(found);
}
#endif

void destroy_renderer_handle(std::int64_t handle) {
  for (std::int64_t texture_handle : texture_handles_for_renderer(handle)) {
    destroy_texture_handle(texture_handle);
  }
  const auto found = g_resources.find(handle);
  if (found == g_resources.end()) {
    return;
  }
  if (found->second.renderer != nullptr) {
    SDL_DestroyRenderer(found->second.renderer);
  }
  g_resources.erase(found);
  if (g_primary_renderer == handle) {
    g_primary_renderer = 0;
    for (const auto& item : g_resources) {
      if (item.second.kind == ResourceKind::Renderer) {
        g_primary_renderer = item.first;
        break;
      }
    }
  }
}

void destroy_window_handle(std::int64_t handle) {
  for (std::int64_t renderer_handle : renderer_handles_for_window(handle)) {
    destroy_renderer_handle(renderer_handle);
  }
  const auto found = g_resources.find(handle);
  if (found == g_resources.end()) {
    return;
  }
  if (found->second.window != nullptr) {
    SDL_DestroyWindow(found->second.window);
  }
  g_resources.erase(found);
}

void destroy_all_resources() {
  for (std::int64_t handle : handles_of_kind(ResourceKind::Texture)) {
    destroy_texture_handle(handle);
  }
#if MULANG_GAME_HAS_TTF
  for (std::int64_t handle : handles_of_kind(ResourceKind::Font)) {
    destroy_font_handle(handle);
  }
#endif
  for (std::int64_t handle : handles_of_kind(ResourceKind::Renderer)) {
    destroy_renderer_handle(handle);
  }
  for (std::int64_t handle : handles_of_kind(ResourceKind::Window)) {
    destroy_window_handle(handle);
  }
  g_resources.clear();
  g_primary_renderer = 0;
}

void clear_last_event() {
  g_last_event = LastEventState{};
}

void set_color(SDL_Renderer* renderer, Uint8 r, Uint8 g, Uint8 b, Uint8 a) {
  SDL_SetRenderDrawColor(renderer, r, g, b, a);
}

bool bind_target(ResourceEntry* renderer_entry, std::int64_t surface_handle, MLGExtError* out_error) {
  SDL_Texture* target = nullptr;
  ResourceEntry* surface_entry = nullptr;
  if (surface_handle != 0) {
    surface_entry = find_resource(surface_handle, ResourceKind::Texture);
    if (surface_entry == nullptr) {
      return fail(out_error, "invalid surface handle");
    }
    if (surface_entry->renderer_handle != renderer_entry->handle) {
      return fail(out_error, "surface belongs to a different renderer");
    }
    target = surface_entry->texture;
  }
  if (renderer_entry->current_target != surface_handle) {
    if (!SDL_SetRenderTarget(renderer_entry->renderer, target)) {
      return fail_sdl(out_error);
    }
    renderer_entry->current_target = surface_handle;
  }
  const ClipState& clip = surface_entry != nullptr ? surface_entry->clip : renderer_entry->clip;
  if (!SDL_SetRenderClipRect(renderer_entry->renderer, clip.enabled ? &clip.rect : nullptr)) {
    return fail_sdl(out_error);
  }
  return true;
}

bool convert_point_from_window(float window_x, float window_y, std::int64_t* out_x, std::int64_t* out_y) {
  float x = window_x;
  float y = window_y;
  ResourceEntry* renderer_entry = find_resource(g_primary_renderer, ResourceKind::Renderer);
  if (renderer_entry != nullptr && renderer_entry->renderer != nullptr) {
    float converted_x = window_x;
    float converted_y = window_y;
    if (SDL_RenderCoordinatesFromWindow(renderer_entry->renderer, window_x, window_y, &converted_x, &converted_y)) {
      x = converted_x;
      y = converted_y;
    }
  }
  *out_x = static_cast<std::int64_t>(std::llround(x));
  *out_y = static_cast<std::int64_t>(std::llround(y));
  return true;
}

void update_mouse_position(std::int64_t x, std::int64_t y) {
  if (g_have_mouse_position) {
    g_last_event.dx = x - g_last_mouse_x;
    g_last_event.dy = y - g_last_mouse_y;
  }
  g_last_mouse_x = x;
  g_last_mouse_y = y;
  g_have_mouse_position = true;
}

void update_last_event(const SDL_Event& event) {
  clear_last_event();
  switch (event.type) {
    case SDL_EVENT_QUIT:
      g_last_event.kind = kEventQuit;
      break;
    case SDL_EVENT_WINDOW_CLOSE_REQUESTED:
      g_last_event.kind = kEventWindowClose;
      break;
    case SDL_EVENT_WINDOW_RESIZED:
      g_last_event.kind = kEventWindowResize;
      g_last_event.window_width = static_cast<std::int64_t>(event.window.data1);
      g_last_event.window_height = static_cast<std::int64_t>(event.window.data2);
      break;
    case SDL_EVENT_WINDOW_FOCUS_GAINED:
      g_last_event.kind = kEventWindowFocusGained;
      break;
    case SDL_EVENT_WINDOW_FOCUS_LOST:
      g_last_event.kind = kEventWindowFocusLost;
      break;
    case SDL_EVENT_KEY_DOWN:
      g_last_event.kind = kEventKeyDown;
      g_last_event.key = static_cast<std::int64_t>(event.key.key);
      g_last_event.scancode = static_cast<std::int64_t>(event.key.scancode);
      g_last_event.mod = static_cast<std::int64_t>(event.key.mod);
      g_last_event.repeat = event.key.repeat ? 1 : 0;
      break;
    case SDL_EVENT_KEY_UP:
      g_last_event.kind = kEventKeyUp;
      g_last_event.key = static_cast<std::int64_t>(event.key.key);
      g_last_event.scancode = static_cast<std::int64_t>(event.key.scancode);
      g_last_event.mod = static_cast<std::int64_t>(event.key.mod);
      break;
    case SDL_EVENT_TEXT_INPUT:
      g_last_event.kind = kEventTextInput;
      if (event.text.text != nullptr) {
        g_last_event.text = event.text.text;
      }
      break;
    case SDL_EVENT_MOUSE_MOTION: {
      g_last_event.kind = kEventMouseMove;
      std::int64_t x = 0;
      std::int64_t y = 0;
      convert_point_from_window(event.motion.x, event.motion.y, &x, &y);
      g_last_event.x = x;
      g_last_event.y = y;
      update_mouse_position(x, y);
      break;
    }
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
    case SDL_EVENT_MOUSE_BUTTON_UP: {
      g_last_event.kind =
          event.type == SDL_EVENT_MOUSE_BUTTON_DOWN ? kEventMouseDown : kEventMouseUp;
      std::int64_t x = 0;
      std::int64_t y = 0;
      convert_point_from_window(event.button.x, event.button.y, &x, &y);
      g_last_event.x = x;
      g_last_event.y = y;
      g_last_event.button = static_cast<std::int64_t>(event.button.button);
      update_mouse_position(x, y);
      break;
    }
    case SDL_EVENT_MOUSE_WHEEL: {
      g_last_event.kind = kEventMouseWheel;
      std::int64_t x = 0;
      std::int64_t y = 0;
      convert_point_from_window(event.wheel.mouse_x, event.wheel.mouse_y, &x, &y);
      g_last_event.x = x;
      g_last_event.y = y;
      g_last_event.wheel_x = static_cast<std::int64_t>(event.wheel.integer_x);
      g_last_event.wheel_y = static_cast<std::int64_t>(event.wheel.integer_y);
      if (g_last_event.wheel_x == 0 && event.wheel.x != 0.0f) {
        g_last_event.wheel_x = static_cast<std::int64_t>(std::llround(event.wheel.x));
      }
      if (g_last_event.wheel_y == 0 && event.wheel.y != 0.0f) {
        g_last_event.wheel_y = static_cast<std::int64_t>(std::llround(event.wheel.y));
      }
      update_mouse_position(x, y);
      break;
    }
    default:
      g_last_event.kind = kEventNone;
      break;
  }
}

std::int64_t poll_event(bool wait, std::int64_t timeout_ms, MLGExtError* out_error) {
  SDL_Event event;
  const bool has_timeout = wait && timeout_ms >= 0;
  const Sint32 wait_ms =
      timeout_ms > std::numeric_limits<Sint32>::max() ? std::numeric_limits<Sint32>::max()
                                                      : static_cast<Sint32>(timeout_ms);
  while (true) {
    bool available = false;
    if (wait) {
      available = has_timeout ? SDL_WaitEventTimeout(&event, wait_ms) : SDL_WaitEvent(&event);
      if (!available) {
        if (has_timeout) {
          clear_last_event();
          return kEventNone;
        }
        fail_sdl(out_error);
        clear_last_event();
        return kEventNone;
      }
    } else {
      available = SDL_PollEvent(&event);
      if (!available) {
        clear_last_event();
        return kEventNone;
      }
    }
    update_last_event(event);
    if (g_last_event.kind != kEventNone) {
      return g_last_event.kind;
    }
  }
}

SDL_Texture* create_target_texture(SDL_Renderer* renderer, int width, int height) {
  SDL_Texture* texture =
      SDL_CreateTexture(renderer, SDL_PIXELFORMAT_RGBA8888, SDL_TEXTUREACCESS_TARGET, width, height);
  if (texture == nullptr) {
    return nullptr;
  }
  if (!SDL_SetTextureBlendMode(texture, SDL_BLENDMODE_BLEND)) {
    SDL_DestroyTexture(texture);
    return nullptr;
  }
  return texture;
}

SDL_Texture* target_texture_from_surface(
    ResourceEntry* renderer_entry,
    SDL_Surface* surface,
    int* out_width,
    int* out_height,
    MLGExtError* out_error) {
  SDL_Surface* converted = surface;
  SDL_Surface* owned = nullptr;
  if (surface->format != SDL_PIXELFORMAT_RGBA8888) {
    owned = SDL_ConvertSurface(surface, SDL_PIXELFORMAT_RGBA8888);
    if (owned == nullptr) {
      fail_sdl(out_error);
      return nullptr;
    }
    converted = owned;
  }
  const int width = converted->w;
  const int height = converted->h;
  if (width <= 0 || height <= 0) {
    SDL_DestroySurface(owned);
    fail(out_error, "image has invalid dimensions");
    return nullptr;
  }
  SDL_Texture* staging = SDL_CreateTextureFromSurface(renderer_entry->renderer, converted);
  SDL_DestroySurface(owned);
  if (staging == nullptr) {
    fail_sdl(out_error);
    return nullptr;
  }
  SDL_Texture* target = create_target_texture(renderer_entry->renderer, width, height);
  if (target == nullptr) {
    SDL_DestroyTexture(staging);
    fail_sdl(out_error);
    return nullptr;
  }
  // Copy straight RGBA into the target; blending here would premultiply
  // anti-aliased colors and make later alpha blits too dark.
  SDL_SetTextureBlendMode(staging, SDL_BLENDMODE_NONE);
  if (!SDL_SetRenderTarget(renderer_entry->renderer, target)) {
    SDL_DestroyTexture(staging);
    SDL_DestroyTexture(target);
    fail_sdl(out_error);
    return nullptr;
  }
  renderer_entry->current_target = -2;
  SDL_SetRenderClipRect(renderer_entry->renderer, nullptr);
  set_color(renderer_entry->renderer, 0, 0, 0, 0);
  SDL_RenderClear(renderer_entry->renderer);
  const bool copied = SDL_RenderTexture(renderer_entry->renderer, staging, nullptr, nullptr);
  SDL_DestroyTexture(staging);
  if (!copied) {
    SDL_DestroyTexture(target);
    fail_sdl(out_error);
    return nullptr;
  }
  *out_width = width;
  *out_height = height;
  return target;
}

bool renderer_output_size(ResourceEntry* renderer_entry, int* out_width, int* out_height, MLGExtError* out_error) {
  if (!SDL_GetRenderOutputSize(renderer_entry->renderer, out_width, out_height)) {
    return fail_sdl(out_error);
  }
  return true;
}

bool logical_size(ResourceEntry* renderer_entry, int* out_width, int* out_height) {
  int width = 0;
  int height = 0;
  SDL_RendererLogicalPresentation mode = SDL_LOGICAL_PRESENTATION_DISABLED;
  if (SDL_GetRenderLogicalPresentation(renderer_entry->renderer, &width, &height, &mode)
      && mode != SDL_LOGICAL_PRESENTATION_DISABLED && width > 0 && height > 0) {
    *out_width = width;
    *out_height = height;
    return true;
  }
  return false;
}

bool draw_span(SDL_Renderer* renderer, float x1, float x2, float y) {
  if (x2 < x1) {
    std::swap(x1, x2);
  }
  return SDL_RenderLine(renderer, x1, y, x2, y);
}

bool fill_rect_impl(
    SDL_Renderer* renderer,
    float x,
    float y,
    float w,
    float h,
    Uint8 r,
    Uint8 g,
    Uint8 b,
    Uint8 a) {
  if (w <= 0.0f || h <= 0.0f) {
    return true;
  }
  SDL_FRect rect{x, y, w, h};
  set_color(renderer, r, g, b, a);
  return SDL_RenderFillRect(renderer, &rect);
}

bool draw_thick_line(
    SDL_Renderer* renderer,
    float x1,
    float y1,
    float x2,
    float y2,
    float width,
    Uint8 r,
    Uint8 g,
    Uint8 b,
    Uint8 a) {
  if (width <= 1.0f) {
    set_color(renderer, r, g, b, a);
    return SDL_RenderLine(renderer, x1, y1, x2, y2);
  }
  const float dx = x2 - x1;
  const float dy = y2 - y1;
  const float length = std::sqrt(dx * dx + dy * dy);
  if (length < 0.0001f) {
    return fill_rect_impl(renderer, x1 - width * 0.5f, y1 - width * 0.5f, width, width, r, g, b, a);
  }
  const float nx = (-dy / length) * width * 0.5f;
  const float ny = (dx / length) * width * 0.5f;
  const SDL_FColor color{
      static_cast<float>(r) / 255.0f,
      static_cast<float>(g) / 255.0f,
      static_cast<float>(b) / 255.0f,
      static_cast<float>(a) / 255.0f};
  const SDL_Vertex vertices[4] = {
      {SDL_FPoint{x1 + nx, y1 + ny}, color, SDL_FPoint{0.0f, 0.0f}},
      {SDL_FPoint{x2 + nx, y2 + ny}, color, SDL_FPoint{0.0f, 0.0f}},
      {SDL_FPoint{x2 - nx, y2 - ny}, color, SDL_FPoint{0.0f, 0.0f}},
      {SDL_FPoint{x1 - nx, y1 - ny}, color, SDL_FPoint{0.0f, 0.0f}},
  };
  const int indices[6] = {0, 1, 2, 0, 2, 3};
  return SDL_RenderGeometry(renderer, nullptr, vertices, 4, indices, 6);
}

bool outline_rect_impl(
    SDL_Renderer* renderer,
    float x,
    float y,
    float w,
    float h,
    float width,
    Uint8 r,
    Uint8 g,
    Uint8 b,
    Uint8 a) {
  if (w <= 0.0f || h <= 0.0f) {
    return true;
  }
  if (width <= 0.0f) {
    return fill_rect_impl(renderer, x, y, w, h, r, g, b, a);
  }
  const float limit = std::min(w, h) * 0.5f;
  if (width >= limit) {
    return fill_rect_impl(renderer, x, y, w, h, r, g, b, a);
  }
  if (!fill_rect_impl(renderer, x, y, w, width, r, g, b, a)) {
    return false;
  }
  if (!fill_rect_impl(renderer, x, y + h - width, w, width, r, g, b, a)) {
    return false;
  }
  if (!fill_rect_impl(renderer, x, y + width, width, h - width - width, r, g, b, a)) {
    return false;
  }
  return fill_rect_impl(renderer, x + w - width, y + width, width, h - width - width, r, g, b, a);
}

bool decode_points(const std::string& encoded, std::vector<SDL_FPoint>* out_points, MLGExtError* out_error) {
  constexpr std::size_t kPointSize = sizeof(std::int64_t) * 2;
  if (encoded.size() % kPointSize != 0) {
    return fail(out_error, "polygon points must be packed Int64 x/y pairs");
  }
  const std::size_t count = encoded.size() / kPointSize;
  if (count < 3) {
    return fail(out_error, "polygon requires at least three points");
  }
  out_points->reserve(count);
  for (std::size_t index = 0; index < count; ++index) {
    std::int64_t x = 0;
    std::int64_t y = 0;
    std::memcpy(&x, encoded.data() + index * kPointSize, sizeof(x));
    std::memcpy(&y, encoded.data() + index * kPointSize + sizeof(x), sizeof(y));
    out_points->push_back(SDL_FPoint{static_cast<float>(x), static_cast<float>(y)});
  }
  return true;
}

bool fill_polygon_impl(
    SDL_Renderer* renderer,
    const std::vector<SDL_FPoint>& points,
    Uint8 r,
    Uint8 g,
    Uint8 b,
    Uint8 a) {
  float min_y = points[0].y;
  float max_y = points[0].y;
  for (const SDL_FPoint& point : points) {
    min_y = std::min(min_y, point.y);
    max_y = std::max(max_y, point.y);
  }
  set_color(renderer, r, g, b, a);
  const int first_y = static_cast<int>(std::floor(min_y));
  const int last_y = static_cast<int>(std::ceil(max_y));
  std::vector<float> intersections;
  for (int y = first_y; y <= last_y; ++y) {
    const float scan = static_cast<float>(y) + 0.5f;
    intersections.clear();
    for (std::size_t index = 0; index < points.size(); ++index) {
      const SDL_FPoint& first = points[index];
      const SDL_FPoint& second = points[(index + 1) % points.size()];
      if ((first.y <= scan && second.y > scan) || (second.y <= scan && first.y > scan)) {
        const float t = (scan - first.y) / (second.y - first.y);
        intersections.push_back(first.x + t * (second.x - first.x));
      }
    }
    std::sort(intersections.begin(), intersections.end());
    for (std::size_t index = 0; index + 1 < intersections.size(); index += 2) {
      if (!draw_span(renderer, intersections[index], intersections[index + 1], static_cast<float>(y))) {
        return false;
      }
    }
  }
  return true;
}

bool ext_init_common(
    const MLGExtValue* args,
    uint32_t argc,
    MLGExtValue* out_result,
    MLGExtError* out_error,
    bool with_driver) {
  if (!expect_argc(argc, with_driver ? 1u : 0u, out_error, "invalid init arguments")) {
    return false;
  }
  if (g_sdl_initialized) {
    return succeed_unit(out_result);
  }
  if (with_driver) {
    std::string driver;
    if (!read_args(args, argc, out_error, driver)) {
      return false;
    }
    if (!driver.empty()) {
      SDL_SetHint(SDL_HINT_VIDEO_DRIVER, driver.c_str());
    }
  }
  SDL_SetMainReady();
  if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_EVENTS)) {
    return fail_sdl(out_error);
  }
#if MULANG_GAME_HAS_TTF
  g_ttf_initialized = TTF_Init();
#endif
  g_sdl_initialized = true;
  g_have_mouse_position = false;
  clear_last_event();
  return succeed_unit(out_result);
}

bool ext_init(
    const MLGExtValue* args,
    uint32_t argc,
    MLGExtValue* out_result,
    MLGExtError* out_error) {
  return ext_init_common(args, argc, out_result, out_error, false);
}

bool ext_init_with_driver(
    const MLGExtValue* args,
    uint32_t argc,
    MLGExtValue* out_result,
    MLGExtError* out_error) {
  return ext_init_common(args, argc, out_result, out_error, true);
}

bool ext_shutdown(
    const MLGExtValue* args,
    uint32_t argc,
    MLGExtValue* out_result,
    MLGExtError* out_error) {
  (void)args;
  if (!expect_argc(argc, 0, out_error, "shutdown expects no arguments")) {
    return false;
  }
  destroy_all_resources();
#if MULANG_GAME_HAS_TTF
  if (g_ttf_initialized) {
    TTF_Quit();
    g_ttf_initialized = false;
  }
#endif
  if (g_sdl_initialized) {
    SDL_Quit();
    g_sdl_initialized = false;
  }
  g_have_mouse_position = false;
  clear_last_event();
  return succeed_unit(out_result);
}

bool ext_create_window(
    const MLGExtValue* args,
    uint32_t argc,
    MLGExtValue* out_result,
    MLGExtError* out_error) {
  std::string title;
  int width = 0;
  int height = 0;
  bool resizable = true;
  bool high_dpi = false;
  if (!g_sdl_initialized) {
    return fail(out_error, "SDL is not initialized");
  }
  if (!expect_argc(argc, 5, out_error, "create_window expects title, width, height, resizable, high_dpi")
      || !read_args(args, argc, out_error, title, width, height, resizable, high_dpi)) {
    return false;
  }
  if (width <= 0 || height <= 0) {
    return fail(out_error, "window dimensions must be positive");
  }
  SDL_WindowFlags flags = SDL_WINDOW_RESIZABLE;
  if (!resizable) {
    flags = 0;
  }
  if (high_dpi) {
    flags |= SDL_WINDOW_HIGH_PIXEL_DENSITY;
  }
  SDL_Window* window = SDL_CreateWindow(title.c_str(), width, height, flags);
  if (window == nullptr) {
    return fail_sdl(out_error);
  }
  return succeed_int64(out_result, register_window(window));
}

bool ext_destroy_window(
    const MLGExtValue* args,
    uint32_t argc,
    MLGExtValue* out_result,
    MLGExtError* out_error) {
  std::int64_t handle = 0;
  if (!expect_argc(argc, 1, out_error, "destroy_window expects one handle")
      || !read_args(args, argc, out_error, handle)) {
    return false;
  }
  if (find_resource(handle, ResourceKind::Window) == nullptr) {
    return fail(out_error, "invalid window handle");
  }
  destroy_window_handle(handle);
  return succeed_unit(out_result);
}

bool ext_set_window_title(
    const MLGExtValue* args,
    uint32_t argc,
    MLGExtValue* out_result,
    MLGExtError* out_error) {
  std::int64_t handle = 0;
  std::string title;
  if (!expect_argc(argc, 2, out_error, "set_window_title expects window and title")
      || !read_args(args, argc, out_error, handle, title)) {
    return false;
  }
  ResourceEntry* entry = require_window(handle, out_error);
  if (entry == nullptr) {
    return false;
  }
  if (!SDL_SetWindowTitle(entry->window, title.c_str())) {
    return fail_sdl(out_error);
  }
  return succeed_unit(out_result);
}

bool ext_set_window_size(
    const MLGExtValue* args,
    uint32_t argc,
    MLGExtValue* out_result,
    MLGExtError* out_error) {
  std::int64_t handle = 0;
  int width = 0;
  int height = 0;
  if (!expect_argc(argc, 3, out_error, "set_window_size expects window, width, height")
      || !read_args(args, argc, out_error, handle, width, height)) {
    return false;
  }
  ResourceEntry* entry = require_window(handle, out_error);
  if (entry == nullptr) {
    return false;
  }
  if (width <= 0 || height <= 0) {
    return fail(out_error, "window dimensions must be positive");
  }
  if (!SDL_SetWindowSize(entry->window, width, height)) {
    return fail_sdl(out_error);
  }
  return succeed_unit(out_result);
}

bool ext_set_window_fullscreen(
    const MLGExtValue* args,
    uint32_t argc,
    MLGExtValue* out_result,
    MLGExtError* out_error) {
  std::int64_t handle = 0;
  bool fullscreen = false;
  if (!expect_argc(argc, 2, out_error, "set_window_fullscreen expects window and bool")
      || !read_args(args, argc, out_error, handle, fullscreen)) {
    return false;
  }
  ResourceEntry* entry = require_window(handle, out_error);
  if (entry == nullptr) {
    return false;
  }
  if (!SDL_SetWindowFullscreen(entry->window, fullscreen)) {
    return fail_sdl(out_error);
  }
  return succeed_unit(out_result);
}

bool ext_set_window_resizable(
    const MLGExtValue* args,
    uint32_t argc,
    MLGExtValue* out_result,
    MLGExtError* out_error) {
  std::int64_t handle = 0;
  bool resizable = false;
  if (!expect_argc(argc, 2, out_error, "set_window_resizable expects window and bool")
      || !read_args(args, argc, out_error, handle, resizable)) {
    return false;
  }
  ResourceEntry* entry = require_window(handle, out_error);
  if (entry == nullptr) {
    return false;
  }
  if (!SDL_SetWindowResizable(entry->window, resizable)) {
    return fail_sdl(out_error);
  }
  return succeed_unit(out_result);
}

bool ext_set_window_icon(
    const MLGExtValue* args,
    uint32_t argc,
    MLGExtValue* out_result,
    MLGExtError* out_error) {
  std::int64_t handle = 0;
  std::string path;
  if (!expect_argc(argc, 2, out_error, "set_window_icon expects window and path")
      || !read_args(args, argc, out_error, handle, path)) {
    return false;
  }
  ResourceEntry* entry = require_window(handle, out_error);
  if (entry == nullptr) {
    return false;
  }
  SDL_Surface* surface = SDL_LoadSurface(path.c_str());
  if (surface == nullptr) {
    return fail_sdl(out_error);
  }
  const bool applied = SDL_SetWindowIcon(entry->window, surface);
  SDL_DestroySurface(surface);
  if (!applied) {
    return fail_sdl(out_error);
  }
  return succeed_unit(out_result);
}

bool ext_maximize_window(
    const MLGExtValue* args,
    uint32_t argc,
    MLGExtValue* out_result,
    MLGExtError* out_error) {
  std::int64_t handle = 0;
  if (!expect_argc(argc, 1, out_error, "maximize_window expects one handle")
      || !read_args(args, argc, out_error, handle)) {
    return false;
  }
  ResourceEntry* entry = require_window(handle, out_error);
  if (entry == nullptr) {
    return false;
  }
  if (!SDL_MaximizeWindow(entry->window)) {
    return fail_sdl(out_error);
  }
  return succeed_unit(out_result);
}

bool ext_get_window_width(
    const MLGExtValue* args,
    uint32_t argc,
    MLGExtValue* out_result,
    MLGExtError* out_error) {
  std::int64_t handle = 0;
  if (!expect_argc(argc, 1, out_error, "get_window_width expects one handle")
      || !read_args(args, argc, out_error, handle)) {
    return false;
  }
  ResourceEntry* entry = require_window(handle, out_error);
  if (entry == nullptr) {
    return false;
  }
  int width = 0;
  int height = 0;
  if (!SDL_GetWindowSize(entry->window, &width, &height)) {
    return fail_sdl(out_error);
  }
  return succeed_int64(out_result, width);
}

bool ext_get_window_height(
    const MLGExtValue* args,
    uint32_t argc,
    MLGExtValue* out_result,
    MLGExtError* out_error) {
  std::int64_t handle = 0;
  if (!expect_argc(argc, 1, out_error, "get_window_height expects one handle")
      || !read_args(args, argc, out_error, handle)) {
    return false;
  }
  ResourceEntry* entry = require_window(handle, out_error);
  if (entry == nullptr) {
    return false;
  }
  int width = 0;
  int height = 0;
  if (!SDL_GetWindowSize(entry->window, &width, &height)) {
    return fail_sdl(out_error);
  }
  return succeed_int64(out_result, height);
}

bool ext_create_renderer(
    const MLGExtValue* args,
    uint32_t argc,
    MLGExtValue* out_result,
    MLGExtError* out_error) {
  std::int64_t window_handle = 0;
  bool vsync = false;
  if (!g_sdl_initialized) {
    return fail(out_error, "SDL is not initialized");
  }
  if (!expect_argc(argc, 2, out_error, "create_renderer expects window and vsync")
      || !read_args(args, argc, out_error, window_handle, vsync)) {
    return false;
  }
  ResourceEntry* window_entry = require_window(window_handle, out_error);
  if (window_entry == nullptr) {
    return false;
  }
  SDL_Renderer* renderer = SDL_CreateRenderer(window_entry->window, nullptr);
  if (renderer == nullptr) {
    return fail_sdl(out_error);
  }
  if (!SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_BLEND)
      || !SDL_SetRenderVSync(renderer, vsync ? 1 : 0)) {
    SDL_DestroyRenderer(renderer);
    return fail_sdl(out_error);
  }
  return succeed_int64(out_result, register_renderer(renderer, window_handle));
}

bool ext_destroy_renderer(
    const MLGExtValue* args,
    uint32_t argc,
    MLGExtValue* out_result,
    MLGExtError* out_error) {
  std::int64_t handle = 0;
  if (!expect_argc(argc, 1, out_error, "destroy_renderer expects one handle")
      || !read_args(args, argc, out_error, handle)) {
    return false;
  }
  if (find_resource(handle, ResourceKind::Renderer) == nullptr) {
    return fail(out_error, "invalid renderer handle");
  }
  destroy_renderer_handle(handle);
  return succeed_unit(out_result);
}

bool ext_set_renderer_vsync(
    const MLGExtValue* args,
    uint32_t argc,
    MLGExtValue* out_result,
    MLGExtError* out_error) {
  std::int64_t handle = 0;
  bool vsync = false;
  if (!expect_argc(argc, 2, out_error, "set_renderer_vsync expects renderer and bool")
      || !read_args(args, argc, out_error, handle, vsync)) {
    return false;
  }
  ResourceEntry* entry = require_renderer(handle, out_error);
  if (entry == nullptr) {
    return false;
  }
  if (!SDL_SetRenderVSync(entry->renderer, vsync ? 1 : 0)) {
    return fail_sdl(out_error);
  }
  return succeed_unit(out_result);
}

bool ext_set_logical_size(
    const MLGExtValue* args,
    uint32_t argc,
    MLGExtValue* out_result,
    MLGExtError* out_error) {
  std::int64_t handle = 0;
  int width = 0;
  int height = 0;
  int mode = 0;
  if (!expect_argc(argc, 4, out_error, "set_logical_size expects renderer, width, height, mode")
      || !read_args(args, argc, out_error, handle, width, height, mode)) {
    return false;
  }
  ResourceEntry* entry = require_renderer(handle, out_error);
  if (entry == nullptr) {
    return false;
  }
  SDL_RendererLogicalPresentation presentation = SDL_LOGICAL_PRESENTATION_DISABLED;
  switch (mode) {
    case 0:
      presentation = SDL_LOGICAL_PRESENTATION_DISABLED;
      width = 0;
      height = 0;
      break;
    case 1:
      presentation = SDL_LOGICAL_PRESENTATION_STRETCH;
      break;
    case 2:
      presentation = SDL_LOGICAL_PRESENTATION_LETTERBOX;
      break;
    case 3:
      presentation = SDL_LOGICAL_PRESENTATION_OVERSCAN;
      break;
    case 4:
      presentation = SDL_LOGICAL_PRESENTATION_INTEGER_SCALE;
      break;
    default:
      return fail(out_error, "logical presentation mode must be within 0..4");
  }
  if (mode != 0 && (width <= 0 || height <= 0)) {
    return fail(out_error, "logical dimensions must be positive");
  }
  if (!SDL_SetRenderLogicalPresentation(entry->renderer, width, height, presentation)) {
    return fail_sdl(out_error);
  }
  return succeed_unit(out_result);
}

bool ext_get_renderer_width(
    const MLGExtValue* args,
    uint32_t argc,
    MLGExtValue* out_result,
    MLGExtError* out_error) {
  std::int64_t handle = 0;
  if (!expect_argc(argc, 1, out_error, "get_renderer_width expects one handle")
      || !read_args(args, argc, out_error, handle)) {
    return false;
  }
  ResourceEntry* entry = require_renderer(handle, out_error);
  if (entry == nullptr) {
    return false;
  }
  int width = 0;
  int height = 0;
  if (!renderer_output_size(entry, &width, &height, out_error)) {
    return false;
  }
  return succeed_int64(out_result, width);
}

bool ext_get_renderer_height(
    const MLGExtValue* args,
    uint32_t argc,
    MLGExtValue* out_result,
    MLGExtError* out_error) {
  std::int64_t handle = 0;
  if (!expect_argc(argc, 1, out_error, "get_renderer_height expects one handle")
      || !read_args(args, argc, out_error, handle)) {
    return false;
  }
  ResourceEntry* entry = require_renderer(handle, out_error);
  if (entry == nullptr) {
    return false;
  }
  int width = 0;
  int height = 0;
  if (!renderer_output_size(entry, &width, &height, out_error)) {
    return false;
  }
  return succeed_int64(out_result, height);
}

bool ext_get_logical_width(
    const MLGExtValue* args,
    uint32_t argc,
    MLGExtValue* out_result,
    MLGExtError* out_error) {
  std::int64_t handle = 0;
  if (!expect_argc(argc, 1, out_error, "get_logical_width expects one handle")
      || !read_args(args, argc, out_error, handle)) {
    return false;
  }
  ResourceEntry* entry = require_renderer(handle, out_error);
  if (entry == nullptr) {
    return false;
  }
  int width = 0;
  int height = 0;
  if (!logical_size(entry, &width, &height)) {
    if (!renderer_output_size(entry, &width, &height, out_error)) {
      return false;
    }
  }
  return succeed_int64(out_result, width);
}

bool ext_get_logical_height(
    const MLGExtValue* args,
    uint32_t argc,
    MLGExtValue* out_result,
    MLGExtError* out_error) {
  std::int64_t handle = 0;
  if (!expect_argc(argc, 1, out_error, "get_logical_height expects one handle")
      || !read_args(args, argc, out_error, handle)) {
    return false;
  }
  ResourceEntry* entry = require_renderer(handle, out_error);
  if (entry == nullptr) {
    return false;
  }
  int width = 0;
  int height = 0;
  if (!logical_size(entry, &width, &height)) {
    if (!renderer_output_size(entry, &width, &height, out_error)) {
      return false;
    }
  }
  return succeed_int64(out_result, height);
}

bool ext_set_draw_color(
    const MLGExtValue* args,
    uint32_t argc,
    MLGExtValue* out_result,
    MLGExtError* out_error) {
  std::int64_t handle = 0;
  Uint8 r = 0;
  Uint8 g = 0;
  Uint8 b = 0;
  Uint8 a = 0;
  if (!expect_argc(argc, 5, out_error, "set_draw_color expects renderer and RGBA")
      || !read_args(args, argc, out_error, handle, r, g, b, a)) {
    return false;
  }
  ResourceEntry* entry = require_renderer(handle, out_error);
  if (entry == nullptr) {
    return false;
  }
  set_color(entry->renderer, r, g, b, a);
  return succeed_unit(out_result);
}

bool ext_clear_surface(
    const MLGExtValue* args,
    uint32_t argc,
    MLGExtValue* out_result,
    MLGExtError* out_error) {
  std::int64_t renderer_handle = 0;
  std::int64_t surface_handle = 0;
  Uint8 r = 0;
  Uint8 g = 0;
  Uint8 b = 0;
  Uint8 a = 0;
  if (!expect_argc(argc, 6, out_error, "clear_surface expects renderer, surface, RGBA")
      || !read_args(args, argc, out_error, renderer_handle, surface_handle, r, g, b, a)) {
    return false;
  }
  ResourceEntry* entry = require_renderer(renderer_handle, out_error);
  if (entry == nullptr || !bind_target(entry, surface_handle, out_error)) {
    return false;
  }
  set_color(entry->renderer, r, g, b, a);
  if (!SDL_RenderClear(entry->renderer)) {
    return fail_sdl(out_error);
  }
  return succeed_unit(out_result);
}

bool ext_present(
    const MLGExtValue* args,
    uint32_t argc,
    MLGExtValue* out_result,
    MLGExtError* out_error) {
  std::int64_t handle = 0;
  if (!expect_argc(argc, 1, out_error, "present expects one handle")
      || !read_args(args, argc, out_error, handle)) {
    return false;
  }
  ResourceEntry* entry = require_renderer(handle, out_error);
  if (entry == nullptr || !bind_target(entry, 0, out_error)) {
    return false;
  }
  if (!SDL_RenderPresent(entry->renderer)) {
    return fail_sdl(out_error);
  }
  return succeed_unit(out_result);
}

bool ext_save_png(
    const MLGExtValue* args,
    uint32_t argc,
    MLGExtValue* out_result,
    MLGExtError* out_error) {
  std::int64_t renderer_handle = 0;
  std::int64_t surface_handle = 0;
  std::string path;
  if (!expect_argc(argc, 3, out_error, "save_png expects renderer, surface, path")
      || !read_args(args, argc, out_error, renderer_handle, surface_handle, path)) {
    return false;
  }
  ResourceEntry* entry = require_renderer(renderer_handle, out_error);
  if (entry == nullptr || !bind_target(entry, surface_handle, out_error)) {
    return false;
  }
  int width = 0;
  int height = 0;
  if (surface_handle != 0) {
    ResourceEntry* surface_entry = find_resource(surface_handle, ResourceKind::Texture);
    if (surface_entry == nullptr) {
      return fail(out_error, "invalid surface handle");
    }
    width = surface_entry->width;
    height = surface_entry->height;
  } else if (!renderer_output_size(entry, &width, &height, out_error)) {
    return false;
  }
  SDL_Rect area{0, 0, width, height};
  SDL_Surface* surface = SDL_RenderReadPixels(entry->renderer, &area);
  if (surface == nullptr) {
    return fail_sdl(out_error);
  }
  const bool saved = SDL_SavePNG(surface, path.c_str());
  SDL_DestroySurface(surface);
  if (!saved) {
    return fail_sdl(out_error);
  }
  return succeed_unit(out_result);
}

bool ext_create_texture(
    const MLGExtValue* args,
    uint32_t argc,
    MLGExtValue* out_result,
    MLGExtError* out_error) {
  std::int64_t handle = 0;
  int width = 0;
  int height = 0;
  if (!expect_argc(argc, 3, out_error, "create_texture expects renderer, width, height")
      || !read_args(args, argc, out_error, handle, width, height)) {
    return false;
  }
  ResourceEntry* entry = require_renderer(handle, out_error);
  if (entry == nullptr) {
    return false;
  }
  if (width <= 0 || height <= 0) {
    return fail(out_error, "texture dimensions must be positive");
  }
  SDL_Texture* texture = create_target_texture(entry->renderer, width, height);
  if (texture == nullptr) {
    return fail_sdl(out_error);
  }
  return succeed_int64(out_result, register_texture(texture, handle, width, height));
}

bool ext_create_streaming_texture(
    const MLGExtValue* args,
    uint32_t argc,
    MLGExtValue* out_result,
    MLGExtError* out_error) {
  std::int64_t handle = 0;
  int width = 0;
  int height = 0;
  if (!expect_argc(argc, 3, out_error, "create_streaming_texture expects renderer, width, height")
      || !read_args(args, argc, out_error, handle, width, height)) {
    return false;
  }
  ResourceEntry* entry = require_renderer(handle, out_error);
  if (entry == nullptr) {
    return false;
  }
  if (width <= 0 || height <= 0) {
    return fail(out_error, "texture dimensions must be positive");
  }
  // ABGR8888 orders bytes R,G,B,A in memory on little-endian hosts, matching
  // a GLES RGBA readback row for row.
  SDL_Texture* texture = SDL_CreateTexture(
      entry->renderer, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_STREAMING, width, height);
  if (texture == nullptr) {
    return fail_sdl(out_error);
  }
  return succeed_int64(out_result, register_texture(texture, handle, width, height));
}

// Uploads one frame of pixels produced elsewhere (e.g. the mugl renderer).
// The Tensor carries contiguous RGBA floats in 0..1, top row first.
bool ext_update_texture_rgba_f32(
    const MLGExtValue* args,
    uint32_t argc,
    MLGExtValue* out_result,
    MLGExtError* out_error) {
  std::int64_t handle = 0;
  int width = 0;
  int height = 0;
  if (!expect_argc(argc, 4, out_error, "update_texture_rgba_f32 expects texture, width, height, pixels")
      || !read_args(args, argc, out_error, handle, width, height)) {
    return false;
  }
  if (args[3].tag != MLG_EXT_TENSOR || args[3].as.tensor == nullptr) {
    return fail(out_error, "update_texture_rgba_f32 expects a pixels Tensor");
  }
  ResourceEntry* entry = find_resource(handle, ResourceKind::Texture);
  if (entry == nullptr || entry->texture == nullptr) {
    return fail(out_error, "invalid texture handle");
  }
  if (width != entry->width || height != entry->height) {
    return fail(out_error, "pixel size does not match the texture");
  }
  const MLGTensorView* view = args[3].as.tensor;
  if (view->dtype != MLG_TENSOR_F32 || view->rank != 1) {
    return fail(out_error, "pixels Tensor must be rank 1 F32");
  }
  std::int64_t expected = 1;
  for (uint32_t i = 0; i < view->rank; ++i) {
    expected *= view->dims[i];
    if (i > 0 && view->strides[i - 1] != view->dims[i] * view->strides[i]) {
      return fail(out_error, "pixels Tensor must be contiguous");
    }
  }
  if (view->strides[0] != 1 || expected < (std::int64_t)width * height * 4) {
    return fail(out_error, "pixels Tensor must be contiguous and cover the frame");
  }
  static std::vector<unsigned char> staging;
  staging.resize((std::size_t)width * height * 4);
  const float* source = (const float*)view->data + view->offset;
  for (std::size_t i = 0; i < staging.size(); ++i) {
    float value = source[i] * 255.0f + 0.5f;
    if (value < 0.0f) {
      value = 0.0f;
    } else if (value > 255.0f) {
      value = 255.0f;
    }
    staging[i] = (unsigned char)value;
  }
  if (!SDL_UpdateTexture(entry->texture, nullptr, staging.data(), width * 4)) {
    return fail_sdl(out_error);
  }
  return succeed_unit(out_result);
}

bool ext_load_texture(
    const MLGExtValue* args,
    uint32_t argc,
    MLGExtValue* out_result,
    MLGExtError* out_error) {
  std::int64_t handle = 0;
  std::string path;
  std::int64_t color_key = -1;
  if (!expect_argc(argc, 3, out_error, "load_texture expects renderer, path, color key")
      || !read_args(args, argc, out_error, handle, path, color_key)) {
    return false;
  }
  ResourceEntry* entry = require_renderer(handle, out_error);
  if (entry == nullptr) {
    return false;
  }
  SDL_Surface* surface = SDL_LoadSurface(path.c_str());
  if (surface == nullptr) {
    return fail_sdl(out_error);
  }
  if (color_key >= 0) {
    const Uint32 key = static_cast<Uint32>(color_key);
    const Uint8 r = static_cast<Uint8>((key >> 16) & 0xff);
    const Uint8 g = static_cast<Uint8>((key >> 8) & 0xff);
    const Uint8 b = static_cast<Uint8>(key & 0xff);
    if (!SDL_SetSurfaceColorKey(surface, true, SDL_MapSurfaceRGB(surface, r, g, b))) {
      SDL_DestroySurface(surface);
      return fail_sdl(out_error);
    }
  }
  int width = 0;
  int height = 0;
  SDL_Texture* texture = target_texture_from_surface(entry, surface, &width, &height, out_error);
  SDL_DestroySurface(surface);
  if (texture == nullptr) {
    return false;
  }
  return succeed_int64(out_result, register_texture(texture, handle, width, height));
}

bool ext_destroy_texture(
    const MLGExtValue* args,
    uint32_t argc,
    MLGExtValue* out_result,
    MLGExtError* out_error) {
  std::int64_t handle = 0;
  if (!expect_argc(argc, 1, out_error, "destroy_texture expects one handle")
      || !read_args(args, argc, out_error, handle)) {
    return false;
  }
  if (find_resource(handle, ResourceKind::Texture) == nullptr) {
    return fail(out_error, "invalid texture handle");
  }
  destroy_texture_handle(handle);
  return succeed_unit(out_result);
}

bool ext_texture_width(
    const MLGExtValue* args,
    uint32_t argc,
    MLGExtValue* out_result,
    MLGExtError* out_error) {
  std::int64_t handle = 0;
  if (!expect_argc(argc, 1, out_error, "texture_width expects one handle")
      || !read_args(args, argc, out_error, handle)) {
    return false;
  }
  ResourceEntry* entry = find_resource(handle, ResourceKind::Texture);
  if (entry == nullptr) {
    return fail(out_error, "invalid texture handle");
  }
  return succeed_int64(out_result, entry->width);
}

bool ext_texture_height(
    const MLGExtValue* args,
    uint32_t argc,
    MLGExtValue* out_result,
    MLGExtError* out_error) {
  std::int64_t handle = 0;
  if (!expect_argc(argc, 1, out_error, "texture_height expects one handle")
      || !read_args(args, argc, out_error, handle)) {
    return false;
  }
  ResourceEntry* entry = find_resource(handle, ResourceKind::Texture);
  if (entry == nullptr) {
    return fail(out_error, "invalid texture handle");
  }
  return succeed_int64(out_result, entry->height);
}

bool ext_set_texture_alpha(
    const MLGExtValue* args,
    uint32_t argc,
    MLGExtValue* out_result,
    MLGExtError* out_error) {
  std::int64_t handle = 0;
  Uint8 alpha = 0;
  if (!expect_argc(argc, 2, out_error, "set_texture_alpha expects texture and alpha")
      || !read_args(args, argc, out_error, handle, alpha)) {
    return false;
  }
  ResourceEntry* entry = find_resource(handle, ResourceKind::Texture);
  if (entry == nullptr) {
    return fail(out_error, "invalid texture handle");
  }
  if (!SDL_SetTextureAlphaMod(entry->texture, alpha)) {
    return fail_sdl(out_error);
  }
  return succeed_unit(out_result);
}

bool ext_set_texture_color(
    const MLGExtValue* args,
    uint32_t argc,
    MLGExtValue* out_result,
    MLGExtError* out_error) {
  std::int64_t handle = 0;
  Uint8 r = 0;
  Uint8 g = 0;
  Uint8 b = 0;
  if (!expect_argc(argc, 4, out_error, "set_texture_color expects texture and RGB")
      || !read_args(args, argc, out_error, handle, r, g, b)) {
    return false;
  }
  ResourceEntry* entry = find_resource(handle, ResourceKind::Texture);
  if (entry == nullptr) {
    return fail(out_error, "invalid texture handle");
  }
  if (!SDL_SetTextureColorMod(entry->texture, r, g, b)) {
    return fail_sdl(out_error);
  }
  return succeed_unit(out_result);
}

bool ext_set_texture_blend(
    const MLGExtValue* args,
    uint32_t argc,
    MLGExtValue* out_result,
    MLGExtError* out_error) {
  std::int64_t handle = 0;
  int mode = 0;
  if (!expect_argc(argc, 2, out_error, "set_texture_blend expects texture and mode")
      || !read_args(args, argc, out_error, handle, mode)) {
    return false;
  }
  ResourceEntry* entry = find_resource(handle, ResourceKind::Texture);
  if (entry == nullptr) {
    return fail(out_error, "invalid texture handle");
  }
  SDL_BlendMode blend = SDL_BLENDMODE_BLEND;
  switch (mode) {
    case 0: blend = SDL_BLENDMODE_NONE; break;
    case 1: blend = SDL_BLENDMODE_BLEND; break;
    case 2: blend = SDL_BLENDMODE_ADD; break;
    case 3: blend = SDL_BLENDMODE_MOD; break;
    case 4: blend = SDL_BLENDMODE_MUL; break;
    case 5: blend = SDL_BLENDMODE_BLEND_PREMULTIPLIED; break;
    case 6: blend = SDL_BLENDMODE_ADD_PREMULTIPLIED; break;
    default: return fail(out_error, "blend mode must be within 0..6");
  }
  if (!SDL_SetTextureBlendMode(entry->texture, blend)) {
    return fail_sdl(out_error);
  }
  return succeed_unit(out_result);
}

bool ext_set_clip_rect(
    const MLGExtValue* args,
    uint32_t argc,
    MLGExtValue* out_result,
    MLGExtError* out_error) {
  std::int64_t renderer_handle = 0;
  std::int64_t surface_handle = 0;
  int x = 0;
  int y = 0;
  int width = 0;
  int height = 0;
  if (!expect_argc(argc, 6, out_error, "set_clip_rect expects renderer, surface, x, y, w, h")
      || !read_args(args, argc, out_error, renderer_handle, surface_handle, x, y, width, height)) {
    return false;
  }
  if (width < 0 || height < 0) {
    return fail(out_error, "clip dimensions must be non-negative");
  }
  ResourceEntry* renderer_entry = require_renderer(renderer_handle, out_error);
  if (renderer_entry == nullptr) {
    return false;
  }
  ResourceEntry* owner = renderer_entry;
  if (surface_handle != 0) {
    owner = find_resource(surface_handle, ResourceKind::Texture);
    if (owner == nullptr) {
      return fail(out_error, "invalid surface handle");
    }
    if (owner->renderer_handle != renderer_handle) {
      return fail(out_error, "surface belongs to a different renderer");
    }
  }
  owner->clip.enabled = true;
  owner->clip.rect = SDL_Rect{x, y, width, height};
  if (!bind_target(renderer_entry, surface_handle, out_error)) {
    return false;
  }
  return succeed_unit(out_result);
}

bool ext_clear_clip_rect(
    const MLGExtValue* args,
    uint32_t argc,
    MLGExtValue* out_result,
    MLGExtError* out_error) {
  std::int64_t renderer_handle = 0;
  std::int64_t surface_handle = 0;
  if (!expect_argc(argc, 2, out_error, "clear_clip_rect expects renderer and surface")
      || !read_args(args, argc, out_error, renderer_handle, surface_handle)) {
    return false;
  }
  ResourceEntry* renderer_entry = require_renderer(renderer_handle, out_error);
  if (renderer_entry == nullptr) {
    return false;
  }
  ResourceEntry* owner = renderer_entry;
  if (surface_handle != 0) {
    owner = find_resource(surface_handle, ResourceKind::Texture);
    if (owner == nullptr) {
      return fail(out_error, "invalid surface handle");
    }
    if (owner->renderer_handle != renderer_handle) {
      return fail(out_error, "surface belongs to a different renderer");
    }
  }
  owner->clip.enabled = false;
  if (!bind_target(renderer_entry, surface_handle, out_error)) {
    return false;
  }
  return succeed_unit(out_result);
}

bool ext_read_pixel(
    const MLGExtValue* args,
    uint32_t argc,
    MLGExtValue* out_result,
    MLGExtError* out_error) {
  std::int64_t renderer_handle = 0;
  std::int64_t surface_handle = 0;
  int x = 0;
  int y = 0;
  if (!expect_argc(argc, 4, out_error, "read_pixel expects renderer, surface, x, y")
      || !read_args(args, argc, out_error, renderer_handle, surface_handle, x, y)) {
    return false;
  }
  ResourceEntry* entry = require_renderer(renderer_handle, out_error);
  if (entry == nullptr || !bind_target(entry, surface_handle, out_error)) {
    return false;
  }
  int read_x = x;
  int read_y = y;
  if (surface_handle == 0) {
    int width = 0;
    int height = 0;
    int logical_width = 0;
    int logical_height = 0;
    if (logical_size(entry, &logical_width, &logical_height)) {
      SDL_FRect content{0.0f, 0.0f, 0.0f, 0.0f};
      if (SDL_GetRenderLogicalPresentationRect(entry->renderer, &content)
          && logical_width > 0 && logical_height > 0) {
        read_x = static_cast<int>(std::floor(content.x + (static_cast<float>(x) / logical_width) * content.w));
        read_y = static_cast<int>(std::floor(content.y + (static_cast<float>(y) / logical_height) * content.h));
      }
    } else if (!renderer_output_size(entry, &width, &height, out_error)) {
      return false;
    }
  }
  SDL_Rect area{read_x, read_y, 1, 1};
  SDL_Surface* surface = SDL_RenderReadPixels(entry->renderer, &area);
  if (surface == nullptr) {
    return fail_sdl(out_error);
  }
  Uint8 r = 0;
  Uint8 g = 0;
  Uint8 b = 0;
  Uint8 a = 0;
  const bool read = SDL_ReadSurfacePixel(surface, 0, 0, &r, &g, &b, &a);
  SDL_DestroySurface(surface);
  if (!read) {
    return fail_sdl(out_error);
  }
  const std::int64_t packed =
      (static_cast<std::int64_t>(r) << 24) | (static_cast<std::int64_t>(g) << 16)
      | (static_cast<std::int64_t>(b) << 8) | static_cast<std::int64_t>(a);
  return succeed_int64(out_result, packed);
}

bool ext_fill_rect(
    const MLGExtValue* args,
    uint32_t argc,
    MLGExtValue* out_result,
    MLGExtError* out_error) {
  std::int64_t renderer_handle = 0;
  std::int64_t surface_handle = 0;
  int x = 0;
  int y = 0;
  int width = 0;
  int height = 0;
  Uint8 r = 0;
  Uint8 g = 0;
  Uint8 b = 0;
  Uint8 a = 0;
  if (!expect_argc(argc, 10, out_error, "fill_rect expects renderer, surface, x, y, w, h, rgba")
      || !read_args(args, argc, out_error, renderer_handle, surface_handle, x, y, width, height, r, g, b, a)) {
    return false;
  }
  ResourceEntry* entry = require_renderer(renderer_handle, out_error);
  if (entry == nullptr || !bind_target(entry, surface_handle, out_error)) {
    return false;
  }
  if (!fill_rect_impl(entry->renderer, static_cast<float>(x), static_cast<float>(y),
                      static_cast<float>(width), static_cast<float>(height), r, g, b, a)) {
    return fail_sdl(out_error);
  }
  return succeed_unit(out_result);
}

bool ext_draw_rect(
    const MLGExtValue* args,
    uint32_t argc,
    MLGExtValue* out_result,
    MLGExtError* out_error) {
  std::int64_t renderer_handle = 0;
  std::int64_t surface_handle = 0;
  int x = 0;
  int y = 0;
  int width = 0;
  int height = 0;
  int stroke = 0;
  Uint8 r = 0;
  Uint8 g = 0;
  Uint8 b = 0;
  Uint8 a = 0;
  if (!expect_argc(argc, 11, out_error, "draw_rect expects renderer, surface, x, y, w, h, stroke, rgba")
      || !read_args(args, argc, out_error, renderer_handle, surface_handle, x, y, width, height, stroke, r, g, b, a)) {
    return false;
  }
  ResourceEntry* entry = require_renderer(renderer_handle, out_error);
  if (entry == nullptr || !bind_target(entry, surface_handle, out_error)) {
    return false;
  }
  if (!outline_rect_impl(entry->renderer, static_cast<float>(x), static_cast<float>(y),
                         static_cast<float>(width), static_cast<float>(height),
                         static_cast<float>(stroke), r, g, b, a)) {
    return fail_sdl(out_error);
  }
  return succeed_unit(out_result);
}

bool ext_draw_line(
    const MLGExtValue* args,
    uint32_t argc,
    MLGExtValue* out_result,
    MLGExtError* out_error) {
  std::int64_t renderer_handle = 0;
  std::int64_t surface_handle = 0;
  int x1 = 0;
  int y1 = 0;
  int x2 = 0;
  int y2 = 0;
  int width = 0;
  Uint8 r = 0;
  Uint8 g = 0;
  Uint8 b = 0;
  Uint8 a = 0;
  if (!expect_argc(argc, 11, out_error, "draw_line expects renderer, surface, x1, y1, x2, y2, width, rgba")
      || !read_args(args, argc, out_error, renderer_handle, surface_handle, x1, y1, x2, y2, width, r, g, b, a)) {
    return false;
  }
  ResourceEntry* entry = require_renderer(renderer_handle, out_error);
  if (entry == nullptr || !bind_target(entry, surface_handle, out_error)) {
    return false;
  }
  if (!draw_thick_line(entry->renderer, static_cast<float>(x1), static_cast<float>(y1),
                       static_cast<float>(x2), static_cast<float>(y2),
                       static_cast<float>(width), r, g, b, a)) {
    return fail_sdl(out_error);
  }
  return succeed_unit(out_result);
}

bool ext_draw_point(
    const MLGExtValue* args,
    uint32_t argc,
    MLGExtValue* out_result,
    MLGExtError* out_error) {
  std::int64_t renderer_handle = 0;
  std::int64_t surface_handle = 0;
  int x = 0;
  int y = 0;
  int size = 0;
  Uint8 r = 0;
  Uint8 g = 0;
  Uint8 b = 0;
  Uint8 a = 0;
  if (!expect_argc(argc, 9, out_error, "draw_point expects renderer, surface, x, y, size, rgba")
      || !read_args(args, argc, out_error, renderer_handle, surface_handle, x, y, size, r, g, b, a)) {
    return false;
  }
  ResourceEntry* entry = require_renderer(renderer_handle, out_error);
  if (entry == nullptr || !bind_target(entry, surface_handle, out_error)) {
    return false;
  }
  const int extent = std::max(1, size);
  if (!fill_rect_impl(entry->renderer, static_cast<float>(x - extent / 2),
                      static_cast<float>(y - extent / 2), static_cast<float>(extent),
                      static_cast<float>(extent), r, g, b, a)) {
    return fail_sdl(out_error);
  }
  return succeed_unit(out_result);
}

bool ext_fill_circle(
    const MLGExtValue* args,
    uint32_t argc,
    MLGExtValue* out_result,
    MLGExtError* out_error) {
  std::int64_t renderer_handle = 0;
  std::int64_t surface_handle = 0;
  int center_x = 0;
  int center_y = 0;
  int radius = 0;
  Uint8 r = 0;
  Uint8 g = 0;
  Uint8 b = 0;
  Uint8 a = 0;
  if (!expect_argc(argc, 9, out_error, "fill_circle expects renderer, surface, x, y, radius, rgba")
      || !read_args(args, argc, out_error, renderer_handle, surface_handle, center_x, center_y, radius, r, g, b, a)) {
    return false;
  }
  if (radius < 0) {
    return fail(out_error, "radius must be non-negative");
  }
  ResourceEntry* entry = require_renderer(renderer_handle, out_error);
  if (entry == nullptr || !bind_target(entry, surface_handle, out_error)) {
    return false;
  }
  set_color(entry->renderer, r, g, b, a);
  const double radius_squared = static_cast<double>(radius) * static_cast<double>(radius);
  for (int dy = -radius; dy <= radius; ++dy) {
    const double span_squared = radius_squared - static_cast<double>(dy) * static_cast<double>(dy);
    const int dx = static_cast<int>(std::floor(std::sqrt(std::max(0.0, span_squared))));
    if (!draw_span(entry->renderer, static_cast<float>(center_x - dx), static_cast<float>(center_x + dx),
                   static_cast<float>(center_y + dy))) {
      return fail_sdl(out_error);
    }
  }
  return succeed_unit(out_result);
}

bool ext_draw_circle(
    const MLGExtValue* args,
    uint32_t argc,
    MLGExtValue* out_result,
    MLGExtError* out_error) {
  std::int64_t renderer_handle = 0;
  std::int64_t surface_handle = 0;
  int center_x = 0;
  int center_y = 0;
  int radius = 0;
  int stroke = 0;
  Uint8 r = 0;
  Uint8 g = 0;
  Uint8 b = 0;
  Uint8 a = 0;
  if (!expect_argc(argc, 10, out_error, "draw_circle expects renderer, surface, x, y, radius, stroke, rgba")
      || !read_args(args, argc, out_error, renderer_handle, surface_handle, center_x, center_y, radius, stroke, r, g, b, a)) {
    return false;
  }
  if (radius < 0) {
    return fail(out_error, "radius must be non-negative");
  }
  if (stroke < 0) {
    return fail(out_error, "stroke must be non-negative");
  }
  ResourceEntry* entry = require_renderer(renderer_handle, out_error);
  if (entry == nullptr || !bind_target(entry, surface_handle, out_error)) {
    return false;
  }
  set_color(entry->renderer, r, g, b, a);
  if (stroke == 0 || stroke >= radius) {
    const double radius_squared = static_cast<double>(radius) * static_cast<double>(radius);
    for (int dy = -radius; dy <= radius; ++dy) {
      const double span_squared = radius_squared - static_cast<double>(dy) * static_cast<double>(dy);
      const int dx = static_cast<int>(std::floor(std::sqrt(std::max(0.0, span_squared))));
      if (!draw_span(entry->renderer, static_cast<float>(center_x - dx), static_cast<float>(center_x + dx),
                     static_cast<float>(center_y + dy))) {
        return fail_sdl(out_error);
      }
    }
    return succeed_unit(out_result);
  }
  const int inner_radius = radius - stroke;
  const double outer_squared = static_cast<double>(radius) * static_cast<double>(radius);
  const double inner_squared = static_cast<double>(inner_radius) * static_cast<double>(inner_radius);
  for (int dy = -radius; dy <= radius; ++dy) {
    const double outer_span_squared = outer_squared - static_cast<double>(dy) * static_cast<double>(dy);
    const int outer_dx = static_cast<int>(std::floor(std::sqrt(std::max(0.0, outer_span_squared))));
    int inner_dx = -1;
    if (std::abs(dy) < inner_radius) {
      const double inner_span_squared = inner_squared - static_cast<double>(dy) * static_cast<double>(dy);
      inner_dx = static_cast<int>(std::floor(std::sqrt(std::max(0.0, inner_span_squared))));
    }
    if (inner_dx < 0) {
      if (!draw_span(entry->renderer, static_cast<float>(center_x - outer_dx),
                     static_cast<float>(center_x + outer_dx), static_cast<float>(center_y + dy))) {
        return fail_sdl(out_error);
      }
    } else {
      if (!draw_span(entry->renderer, static_cast<float>(center_x - outer_dx),
                     static_cast<float>(center_x - inner_dx - 1), static_cast<float>(center_y + dy))) {
        return fail_sdl(out_error);
      }
      if (!draw_span(entry->renderer, static_cast<float>(center_x + inner_dx + 1),
                     static_cast<float>(center_x + outer_dx), static_cast<float>(center_y + dy))) {
        return fail_sdl(out_error);
      }
    }
  }
  return succeed_unit(out_result);
}

bool ext_fill_ellipse(
    const MLGExtValue* args,
    uint32_t argc,
    MLGExtValue* out_result,
    MLGExtError* out_error) {
  std::int64_t renderer_handle = 0;
  std::int64_t surface_handle = 0;
  int center_x = 0;
  int center_y = 0;
  int radius_x = 0;
  int radius_y = 0;
  Uint8 r = 0;
  Uint8 g = 0;
  Uint8 b = 0;
  Uint8 a = 0;
  if (!expect_argc(argc, 10, out_error, "fill_ellipse expects renderer, surface, x, y, rx, ry, rgba")
      || !read_args(args, argc, out_error, renderer_handle, surface_handle, center_x, center_y, radius_x, radius_y, r, g, b, a)) {
    return false;
  }
  if (radius_x < 0 || radius_y < 0) {
    return fail(out_error, "ellipse radii must be non-negative");
  }
  ResourceEntry* entry = require_renderer(renderer_handle, out_error);
  if (entry == nullptr || !bind_target(entry, surface_handle, out_error)) {
    return false;
  }
  set_color(entry->renderer, r, g, b, a);
  if (radius_x == 0 || radius_y == 0) {
    return succeed_unit(out_result);
  }
  for (int dy = -radius_y; dy <= radius_y; ++dy) {
    const double ratio = static_cast<double>(dy) / static_cast<double>(radius_y);
    const double span = static_cast<double>(radius_x) * std::sqrt(std::max(0.0, 1.0 - ratio * ratio));
    const int dx = static_cast<int>(std::floor(span));
    if (!draw_span(entry->renderer, static_cast<float>(center_x - dx), static_cast<float>(center_x + dx),
                   static_cast<float>(center_y + dy))) {
      return fail_sdl(out_error);
    }
  }
  return succeed_unit(out_result);
}

bool ext_draw_ellipse(
    const MLGExtValue* args,
    uint32_t argc,
    MLGExtValue* out_result,
    MLGExtError* out_error) {
  std::int64_t renderer_handle = 0;
  std::int64_t surface_handle = 0;
  int center_x = 0;
  int center_y = 0;
  int radius_x = 0;
  int radius_y = 0;
  int stroke = 0;
  Uint8 r = 0;
  Uint8 g = 0;
  Uint8 b = 0;
  Uint8 a = 0;
  if (!expect_argc(argc, 11, out_error, "draw_ellipse expects renderer, surface, x, y, rx, ry, stroke, rgba")
      || !read_args(args, argc, out_error, renderer_handle, surface_handle, center_x, center_y, radius_x, radius_y, stroke, r, g, b, a)) {
    return false;
  }
  if (radius_x < 0 || radius_y < 0) {
    return fail(out_error, "ellipse radii must be non-negative");
  }
  if (stroke < 0) {
    return fail(out_error, "stroke must be non-negative");
  }
  ResourceEntry* entry = require_renderer(renderer_handle, out_error);
  if (entry == nullptr || !bind_target(entry, surface_handle, out_error)) {
    return false;
  }
  set_color(entry->renderer, r, g, b, a);
  if (stroke == 0) {
    if (radius_x == 0 || radius_y == 0) {
      return succeed_unit(out_result);
    }
    for (int dy = -radius_y; dy <= radius_y; ++dy) {
      const double ratio = static_cast<double>(dy) / static_cast<double>(radius_y);
      const double span = static_cast<double>(radius_x) * std::sqrt(std::max(0.0, 1.0 - ratio * ratio));
      const int dx = static_cast<int>(std::floor(span));
      if (!draw_span(entry->renderer, static_cast<float>(center_x - dx),
                     static_cast<float>(center_x + dx), static_cast<float>(center_y + dy))) {
        return fail_sdl(out_error);
      }
    }
    return succeed_unit(out_result);
  }
  if (radius_x == 0 || radius_y == 0) {
    return succeed_unit(out_result);
  }
  const int inner_x = std::max(0, radius_x - stroke);
  const int inner_y = std::max(0, radius_y - stroke);
  for (int dy = -radius_y; dy <= radius_y; ++dy) {
    const double outer_ratio = static_cast<double>(dy) / static_cast<double>(radius_y);
    const double outer_span =
        static_cast<double>(radius_x) * std::sqrt(std::max(0.0, 1.0 - outer_ratio * outer_ratio));
    const int outer_dx = static_cast<int>(std::floor(outer_span));
    int inner_dx = -1;
    if (std::abs(dy) < inner_y && inner_y > 0) {
      const double inner_ratio = static_cast<double>(dy) / static_cast<double>(inner_y);
      const double inner_span =
          static_cast<double>(inner_x) * std::sqrt(std::max(0.0, 1.0 - inner_ratio * inner_ratio));
      inner_dx = static_cast<int>(std::floor(inner_span));
    }
    if (inner_dx < 0) {
      if (!draw_span(entry->renderer, static_cast<float>(center_x - outer_dx),
                     static_cast<float>(center_x + outer_dx), static_cast<float>(center_y + dy))) {
        return fail_sdl(out_error);
      }
    } else {
      if (!draw_span(entry->renderer, static_cast<float>(center_x - outer_dx),
                     static_cast<float>(center_x - inner_dx - 1), static_cast<float>(center_y + dy))) {
        return fail_sdl(out_error);
      }
      if (!draw_span(entry->renderer, static_cast<float>(center_x + inner_dx + 1),
                     static_cast<float>(center_x + outer_dx), static_cast<float>(center_y + dy))) {
        return fail_sdl(out_error);
      }
    }
  }
  return succeed_unit(out_result);
}

bool ext_fill_polygon(
    const MLGExtValue* args,
    uint32_t argc,
    MLGExtValue* out_result,
    MLGExtError* out_error) {
  std::int64_t renderer_handle = 0;
  std::int64_t surface_handle = 0;
  std::string encoded;
  Uint8 r = 0;
  Uint8 g = 0;
  Uint8 b = 0;
  Uint8 a = 0;
  if (!expect_argc(argc, 7, out_error, "fill_polygon expects renderer, surface, points, rgba")
      || !read_args(args, argc, out_error, renderer_handle, surface_handle, encoded, r, g, b, a)) {
    return false;
  }
  std::vector<SDL_FPoint> points;
  if (!decode_points(encoded, &points, out_error)) {
    return false;
  }
  ResourceEntry* entry = require_renderer(renderer_handle, out_error);
  if (entry == nullptr || !bind_target(entry, surface_handle, out_error)) {
    return false;
  }
  if (!fill_polygon_impl(entry->renderer, points, r, g, b, a)) {
    return fail_sdl(out_error);
  }
  return succeed_unit(out_result);
}

bool ext_draw_polygon(
    const MLGExtValue* args,
    uint32_t argc,
    MLGExtValue* out_result,
    MLGExtError* out_error) {
  std::int64_t renderer_handle = 0;
  std::int64_t surface_handle = 0;
  std::string encoded;
  int stroke = 0;
  Uint8 r = 0;
  Uint8 g = 0;
  Uint8 b = 0;
  Uint8 a = 0;
  if (!expect_argc(argc, 8, out_error, "draw_polygon expects renderer, surface, points, stroke, rgba")
      || !read_args(args, argc, out_error, renderer_handle, surface_handle, encoded, stroke, r, g, b, a)) {
    return false;
  }
  if (stroke < 0) {
    return fail(out_error, "stroke must be non-negative");
  }
  std::vector<SDL_FPoint> points;
  if (!decode_points(encoded, &points, out_error)) {
    return false;
  }
  ResourceEntry* entry = require_renderer(renderer_handle, out_error);
  if (entry == nullptr || !bind_target(entry, surface_handle, out_error)) {
    return false;
  }
  if (stroke == 0) {
    if (!fill_polygon_impl(entry->renderer, points, r, g, b, a)) {
      return fail_sdl(out_error);
    }
    return succeed_unit(out_result);
  }
  for (std::size_t index = 0; index < points.size(); ++index) {
    const SDL_FPoint& first = points[index];
    const SDL_FPoint& second = points[(index + 1) % points.size()];
    if (!draw_thick_line(entry->renderer, first.x, first.y, second.x, second.y,
                         static_cast<float>(stroke), r, g, b, a)) {
      return fail_sdl(out_error);
    }
  }
  return succeed_unit(out_result);
}

bool ext_blit(
    const MLGExtValue* args,
    uint32_t argc,
    MLGExtValue* out_result,
    MLGExtError* out_error) {
  std::int64_t renderer_handle = 0;
  std::int64_t destination = 0;
  std::int64_t source = 0;
  int x = 0;
  int y = 0;
  if (!expect_argc(argc, 5, out_error, "blit expects renderer, destination, source, x, y")
      || !read_args(args, argc, out_error, renderer_handle, destination, source, x, y)) {
    return false;
  }
  ResourceEntry* entry = require_renderer(renderer_handle, out_error);
  if (entry == nullptr) {
    return false;
  }
  ResourceEntry* source_entry = find_resource(source, ResourceKind::Texture);
  if (source_entry == nullptr) {
    return fail(out_error, "invalid source surface");
  }
  if (source_entry->renderer_handle != renderer_handle) {
    return fail(out_error, "source surface belongs to a different renderer");
  }
  if (!bind_target(entry, destination, out_error)) {
    return false;
  }
  SDL_FRect dst{static_cast<float>(x), static_cast<float>(y),
                static_cast<float>(source_entry->width), static_cast<float>(source_entry->height)};
  if (!SDL_RenderTexture(entry->renderer, source_entry->texture, nullptr, &dst)) {
    return fail_sdl(out_error);
  }
  return succeed_unit(out_result);
}

bool ext_blit_rect(
    const MLGExtValue* args,
    uint32_t argc,
    MLGExtValue* out_result,
    MLGExtError* out_error) {
  std::int64_t renderer_handle = 0;
  std::int64_t destination = 0;
  std::int64_t source = 0;
  int sx = 0;
  int sy = 0;
  int sw = 0;
  int sh = 0;
  int dx = 0;
  int dy = 0;
  int dw = 0;
  int dh = 0;
  if (!expect_argc(argc, 11, out_error, "blit_rect expects renderer, destination, source, src rect, dst rect")
      || !read_args(args, argc, out_error, renderer_handle, destination, source, sx, sy, sw, sh, dx, dy, dw, dh)) {
    return false;
  }
  ResourceEntry* entry = require_renderer(renderer_handle, out_error);
  if (entry == nullptr) {
    return false;
  }
  ResourceEntry* source_entry = find_resource(source, ResourceKind::Texture);
  if (source_entry == nullptr) {
    return fail(out_error, "invalid source surface");
  }
  if (source_entry->renderer_handle != renderer_handle) {
    return fail(out_error, "source surface belongs to a different renderer");
  }
  if (sw <= 0 || sh <= 0 || dw <= 0 || dh <= 0) {
    return fail(out_error, "blit rectangles must have positive dimensions");
  }
  if (!bind_target(entry, destination, out_error)) {
    return false;
  }
  SDL_FRect src{static_cast<float>(sx), static_cast<float>(sy),
                static_cast<float>(sw), static_cast<float>(sh)};
  SDL_FRect dst{static_cast<float>(dx), static_cast<float>(dy),
                static_cast<float>(dw), static_cast<float>(dh)};
  if (!SDL_RenderTexture(entry->renderer, source_entry->texture, &src, &dst)) {
    return fail_sdl(out_error);
  }
  return succeed_unit(out_result);
}

bool ext_blit_scaled(
    const MLGExtValue* args,
    uint32_t argc,
    MLGExtValue* out_result,
    MLGExtError* out_error) {
  std::int64_t renderer_handle = 0;
  std::int64_t destination = 0;
  std::int64_t source = 0;
  int dx = 0;
  int dy = 0;
  int dw = 0;
  int dh = 0;
  if (!expect_argc(argc, 7, out_error, "blit_scaled expects renderer, destination, source, dst rect")
      || !read_args(args, argc, out_error, renderer_handle, destination, source, dx, dy, dw, dh)) {
    return false;
  }
  ResourceEntry* entry = require_renderer(renderer_handle, out_error);
  if (entry == nullptr) {
    return false;
  }
  ResourceEntry* source_entry = find_resource(source, ResourceKind::Texture);
  if (source_entry == nullptr) {
    return fail(out_error, "invalid source surface");
  }
  if (source_entry->renderer_handle != renderer_handle) {
    return fail(out_error, "source surface belongs to a different renderer");
  }
  if (dw <= 0 || dh <= 0) {
    return fail(out_error, "destination dimensions must be positive");
  }
  if (!bind_target(entry, destination, out_error)) {
    return false;
  }
  SDL_FRect dst{static_cast<float>(dx), static_cast<float>(dy),
                static_cast<float>(dw), static_cast<float>(dh)};
  if (!SDL_RenderTexture(entry->renderer, source_entry->texture, nullptr, &dst)) {
    return fail_sdl(out_error);
  }
  return succeed_unit(out_result);
}

bool ext_blit_rotated(
    const MLGExtValue* args,
    uint32_t argc,
    MLGExtValue* out_result,
    MLGExtError* out_error) {
  std::int64_t renderer_handle = 0;
  std::int64_t destination = 0;
  std::int64_t source = 0;
  double angle = 0.0;
  int dx = 0;
  int dy = 0;
  int dw = 0;
  int dh = 0;
  int flip = 0;
  if (!expect_argc(argc, 9, out_error, "blit_rotated expects renderer, destination, source, angle, dst rect, flip")
      || !read_args(args, argc, out_error, renderer_handle, destination, source, angle, dx, dy, dw, dh, flip)) {
    return false;
  }
  ResourceEntry* entry = require_renderer(renderer_handle, out_error);
  if (entry == nullptr) {
    return false;
  }
  ResourceEntry* source_entry = find_resource(source, ResourceKind::Texture);
  if (source_entry == nullptr) {
    return fail(out_error, "invalid source surface");
  }
  if (source_entry->renderer_handle != renderer_handle) {
    return fail(out_error, "source surface belongs to a different renderer");
  }
  if (dw <= 0 || dh <= 0) {
    return fail(out_error, "destination dimensions must be positive");
  }
  SDL_FlipMode flip_mode = SDL_FLIP_NONE;
  if (flip == 1) {
    flip_mode = SDL_FLIP_HORIZONTAL;
  } else if (flip == 2) {
    flip_mode = SDL_FLIP_VERTICAL;
  } else if (flip != 0) {
    return fail(out_error, "flip must be 0, 1, or 2");
  }
  if (!bind_target(entry, destination, out_error)) {
    return false;
  }
  SDL_FRect dst{static_cast<float>(dx), static_cast<float>(dy),
                static_cast<float>(dw), static_cast<float>(dh)};
  if (!SDL_RenderTextureRotated(entry->renderer, source_entry->texture, nullptr, &dst,
                                angle, nullptr, flip_mode)) {
    return fail_sdl(out_error);
  }
  return succeed_unit(out_result);
}

bool ext_ttf_available(
    const MLGExtValue* args,
    uint32_t argc,
    MLGExtValue* out_result,
    MLGExtError* out_error) {
  (void)args;
  if (!expect_argc(argc, 0, out_error, "ttf_available expects no arguments")) {
    return false;
  }
#if MULANG_GAME_HAS_TTF
  return succeed_bool(out_result, g_ttf_initialized);
#else
  return succeed_bool(out_result, false);
#endif
}

bool ext_create_font(
    const MLGExtValue* args,
    uint32_t argc,
    MLGExtValue* out_result,
    MLGExtError* out_error) {
#if MULANG_GAME_HAS_TTF
  std::string path;
  int size = 0;
  if (!expect_argc(argc, 2, out_error, "create_font expects path and size")
      || !read_args(args, argc, out_error, path, size)) {
    return false;
  }
  if (size <= 0) {
    return fail(out_error, "font size must be positive");
  }
  if (!g_ttf_initialized) {
    return fail(out_error, "SDL_ttf is not initialized");
  }
  const char* candidates[] = {
      "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
      "/usr/share/fonts/truetype/dejavu/DejaVuSansMono.ttf",
      "/usr/share/fonts/truetype/liberation/LiberationSans-Regular.ttf",
      "/usr/share/fonts/truetype/ubuntu/Ubuntu-R.ttf",
      "/System/Library/Fonts/Supplemental/Arial.ttf",
      "C:\\Windows\\Fonts\\arial.ttf",
  };
  TTF_Font* font = nullptr;
  if (!path.empty()) {
    font = TTF_OpenFont(path.c_str(), static_cast<float>(size));
  } else {
    const char* environment_path = SDL_getenv("MULANG_GAME_FONT");
    if (environment_path != nullptr && *environment_path != '\0') {
      font = TTF_OpenFont(environment_path, static_cast<float>(size));
    }
    for (const char* candidate : candidates) {
      if (font != nullptr) {
        break;
      }
      font = TTF_OpenFont(candidate, static_cast<float>(size));
    }
  }
  if (font == nullptr) {
    return fail_sdl(out_error);
  }
  return succeed_int64(out_result, register_font(font));
#else
  (void)args;
  (void)argc;
  (void)out_result;
  return fail(out_error, "SDL_ttf support is not enabled");
#endif
}

bool ext_destroy_font(
    const MLGExtValue* args,
    uint32_t argc,
    MLGExtValue* out_result,
    MLGExtError* out_error) {
#if MULANG_GAME_HAS_TTF
  std::int64_t handle = 0;
  if (!expect_argc(argc, 1, out_error, "destroy_font expects one handle")
      || !read_args(args, argc, out_error, handle)) {
    return false;
  }
  if (find_resource(handle, ResourceKind::Font) == nullptr) {
    return fail(out_error, "invalid font handle");
  }
  destroy_font_handle(handle);
  return succeed_unit(out_result);
#else
  (void)args;
  (void)argc;
  (void)out_result;
  return fail(out_error, "SDL_ttf support is not enabled");
#endif
}

bool ext_font_metric(
    const MLGExtValue* args,
    uint32_t argc,
    MLGExtValue* out_result,
    MLGExtError* out_error,
    int which) {
#if MULANG_GAME_HAS_TTF
  std::int64_t handle = 0;
  if (!expect_argc(argc, 1, out_error, "font metric expects one handle")
      || !read_args(args, argc, out_error, handle)) {
    return false;
  }
  ResourceEntry* entry = find_resource(handle, ResourceKind::Font);
  if (entry == nullptr) {
    return fail(out_error, "invalid font handle");
  }
  int value = 0;
  if (which == 0) {
    value = TTF_GetFontHeight(entry->font);
  } else if (which == 1) {
    value = TTF_GetFontAscent(entry->font);
  } else {
    value = TTF_GetFontDescent(entry->font);
  }
  return succeed_int64(out_result, value);
#else
  (void)args;
  (void)argc;
  (void)out_result;
  (void)which;
  return fail(out_error, "SDL_ttf support is not enabled");
#endif
}

bool ext_font_height(
    const MLGExtValue* args,
    uint32_t argc,
    MLGExtValue* out_result,
    MLGExtError* out_error) {
  return ext_font_metric(args, argc, out_result, out_error, 0);
}

bool ext_font_ascent(
    const MLGExtValue* args,
    uint32_t argc,
    MLGExtValue* out_result,
    MLGExtError* out_error) {
  return ext_font_metric(args, argc, out_result, out_error, 1);
}

bool ext_font_descent(
    const MLGExtValue* args,
    uint32_t argc,
    MLGExtValue* out_result,
    MLGExtError* out_error) {
  return ext_font_metric(args, argc, out_result, out_error, 2);
}

bool ext_font_text_measure(
    const MLGExtValue* args,
    uint32_t argc,
    MLGExtValue* out_result,
    MLGExtError* out_error,
    bool return_width) {
#if MULANG_GAME_HAS_TTF
  std::int64_t handle = 0;
  std::string text;
  if (!expect_argc(argc, 2, out_error, "font text measurement expects font and text")
      || !read_args(args, argc, out_error, handle, text)) {
    return false;
  }
  ResourceEntry* entry = find_resource(handle, ResourceKind::Font);
  if (entry == nullptr) {
    return fail(out_error, "invalid font handle");
  }
  int width = 0;
  int height = 0;
  if (!TTF_GetStringSize(entry->font, text.c_str(), text.size(), &width, &height)) {
    return fail_sdl(out_error);
  }
  return succeed_int64(out_result, return_width ? width : height);
#else
  (void)args;
  (void)argc;
  (void)out_result;
  (void)return_width;
  return fail(out_error, "SDL_ttf support is not enabled");
#endif
}

bool ext_font_text_width(
    const MLGExtValue* args,
    uint32_t argc,
    MLGExtValue* out_result,
    MLGExtError* out_error) {
  return ext_font_text_measure(args, argc, out_result, out_error, true);
}

bool ext_font_text_height(
    const MLGExtValue* args,
    uint32_t argc,
    MLGExtValue* out_result,
    MLGExtError* out_error) {
  return ext_font_text_measure(args, argc, out_result, out_error, false);
}

bool ext_render_font_texture(
    const MLGExtValue* args,
    uint32_t argc,
    MLGExtValue* out_result,
    MLGExtError* out_error,
    bool wrapped) {
#if MULANG_GAME_HAS_TTF
  std::int64_t renderer_handle = 0;
  std::int64_t font_handle = 0;
  Uint8 r = 0;
  Uint8 g = 0;
  Uint8 b = 0;
  Uint8 a = 0;
  int wrap_width = 0;
  std::string text;
  const uint32_t expected = wrapped ? 8u : 7u;
  if (!expect_argc(argc, expected, out_error, "render_font_texture has invalid arguments")) {
    return false;
  }
  if (wrapped) {
    if (!read_args(args, argc, out_error, renderer_handle, font_handle, r, g, b, a, wrap_width, text)) {
      return false;
    }
  } else if (!read_args(args, argc, out_error, renderer_handle, font_handle, r, g, b, a, text)) {
    return false;
  }
  ResourceEntry* renderer_entry = require_renderer(renderer_handle, out_error);
  if (renderer_entry == nullptr) {
    return false;
  }
  ResourceEntry* font_entry = find_resource(font_handle, ResourceKind::Font);
  if (font_entry == nullptr) {
    return fail(out_error, "invalid font handle");
  }
  if (text.empty()) {
    SDL_Texture* blank = create_target_texture(renderer_entry->renderer, 1, 1);
    if (blank == nullptr) {
      return fail_sdl(out_error);
    }
    if (!SDL_SetRenderTarget(renderer_entry->renderer, blank)) {
      SDL_DestroyTexture(blank);
      return fail_sdl(out_error);
    }
    renderer_entry->current_target = -2;
    set_color(renderer_entry->renderer, 0, 0, 0, 0);
    SDL_RenderClear(renderer_entry->renderer);
    return succeed_int64(out_result, register_texture(blank, renderer_handle, 1, 1));
  }
  SDL_Color color{r, g, b, a};
  SDL_Surface* surface = nullptr;
  if (wrapped) {
    if (wrap_width <= 0) {
      return fail(out_error, "wrap width must be positive");
    }
    surface = TTF_RenderText_Blended_Wrapped(font_entry->font, text.c_str(), text.size(), color, wrap_width);
  } else {
    surface = TTF_RenderText_Blended(font_entry->font, text.c_str(), text.size(), color);
  }
  if (surface == nullptr) {
    return fail_sdl(out_error);
  }
  int width = 0;
  int height = 0;
  SDL_Texture* texture = target_texture_from_surface(renderer_entry, surface, &width, &height, out_error);
  SDL_DestroySurface(surface);
  if (texture == nullptr) {
    return false;
  }
  return succeed_int64(out_result, register_texture(texture, renderer_handle, width, height));
#else
  (void)args;
  (void)argc;
  (void)out_result;
  (void)wrapped;
  return fail(out_error, "SDL_ttf support is not enabled");
#endif
}

bool ext_render_font_texture_plain(
    const MLGExtValue* args,
    uint32_t argc,
    MLGExtValue* out_result,
    MLGExtError* out_error) {
  return ext_render_font_texture(args, argc, out_result, out_error, false);
}

bool ext_render_font_texture_wrapped(
    const MLGExtValue* args,
    uint32_t argc,
    MLGExtValue* out_result,
    MLGExtError* out_error) {
  return ext_render_font_texture(args, argc, out_result, out_error, true);
}

bool ext_poll_event(
    const MLGExtValue* args,
    uint32_t argc,
    MLGExtValue* out_result,
    MLGExtError* out_error) {
  (void)args;
  if (!expect_argc(argc, 0, out_error, "poll_event expects no arguments")) {
    return false;
  }
  if (!g_sdl_initialized) {
    return fail(out_error, "SDL is not initialized");
  }
  return succeed_int64(out_result, poll_event(false, 0, out_error));
}

bool ext_wait_event(
    const MLGExtValue* args,
    uint32_t argc,
    MLGExtValue* out_result,
    MLGExtError* out_error) {
  std::int64_t timeout = 0;
  if (!expect_argc(argc, 1, out_error, "wait_event expects a timeout")
      || !read_args(args, argc, out_error, timeout)) {
    return false;
  }
  if (!g_sdl_initialized) {
    return fail(out_error, "SDL is not initialized");
  }
  return succeed_int64(out_result, poll_event(true, timeout, out_error));
}

bool ext_pump_events(
    const MLGExtValue* args,
    uint32_t argc,
    MLGExtValue* out_result,
    MLGExtError* out_error) {
  (void)args;
  if (!expect_argc(argc, 0, out_error, "pump_events expects no arguments")) {
    return false;
  }
  SDL_PumpEvents();
  return succeed_unit(out_result);
}

bool ext_event_int(
    const MLGExtValue* args,
    uint32_t argc,
    MLGExtValue* out_result,
    MLGExtError* out_error,
    std::int64_t LastEventState::*field) {
  (void)args;
  if (!expect_argc(argc, 0, out_error, "event accessor expects no arguments")) {
    return false;
  }
  return succeed_int64(out_result, g_last_event.*field);
}

bool ext_event_key(const MLGExtValue* args, uint32_t argc, MLGExtValue* out_result, MLGExtError* out_error) {
  return ext_event_int(args, argc, out_result, out_error, &LastEventState::key);
}

bool ext_event_scancode(const MLGExtValue* args, uint32_t argc, MLGExtValue* out_result, MLGExtError* out_error) {
  return ext_event_int(args, argc, out_result, out_error, &LastEventState::scancode);
}

bool ext_event_mod(const MLGExtValue* args, uint32_t argc, MLGExtValue* out_result, MLGExtError* out_error) {
  return ext_event_int(args, argc, out_result, out_error, &LastEventState::mod);
}

bool ext_event_repeat(const MLGExtValue* args, uint32_t argc, MLGExtValue* out_result, MLGExtError* out_error) {
  std::int64_t value = 0;
  if (!ext_event_int(args, argc, out_result, out_error, &LastEventState::repeat)) {
    return false;
  }
  if (out_result != nullptr) {
    value = out_result->as.i64;
    out_result->tag = MLG_EXT_BOOL;
    out_result->as.boolean = value != 0 ? 1 : 0;
  }
  return true;
}

bool ext_event_x(const MLGExtValue* args, uint32_t argc, MLGExtValue* out_result, MLGExtError* out_error) {
  return ext_event_int(args, argc, out_result, out_error, &LastEventState::x);
}

bool ext_event_y(const MLGExtValue* args, uint32_t argc, MLGExtValue* out_result, MLGExtError* out_error) {
  return ext_event_int(args, argc, out_result, out_error, &LastEventState::y);
}

bool ext_event_dx(const MLGExtValue* args, uint32_t argc, MLGExtValue* out_result, MLGExtError* out_error) {
  return ext_event_int(args, argc, out_result, out_error, &LastEventState::dx);
}

bool ext_event_dy(const MLGExtValue* args, uint32_t argc, MLGExtValue* out_result, MLGExtError* out_error) {
  return ext_event_int(args, argc, out_result, out_error, &LastEventState::dy);
}

bool ext_event_button(const MLGExtValue* args, uint32_t argc, MLGExtValue* out_result, MLGExtError* out_error) {
  return ext_event_int(args, argc, out_result, out_error, &LastEventState::button);
}

bool ext_event_wheel_x(const MLGExtValue* args, uint32_t argc, MLGExtValue* out_result, MLGExtError* out_error) {
  return ext_event_int(args, argc, out_result, out_error, &LastEventState::wheel_x);
}

bool ext_event_wheel_y(const MLGExtValue* args, uint32_t argc, MLGExtValue* out_result, MLGExtError* out_error) {
  return ext_event_int(args, argc, out_result, out_error, &LastEventState::wheel_y);
}

bool ext_event_text(const MLGExtValue* args, uint32_t argc, MLGExtValue* out_result, MLGExtError* out_error) {
  (void)args;
  if (!expect_argc(argc, 0, out_error, "event_text expects no arguments")) {
    return false;
  }
  return succeed_string(out_result, g_last_event.text);
}

bool ext_event_window_width(const MLGExtValue* args, uint32_t argc, MLGExtValue* out_result, MLGExtError* out_error) {
  return ext_event_int(args, argc, out_result, out_error, &LastEventState::window_width);
}

bool ext_event_window_height(const MLGExtValue* args, uint32_t argc, MLGExtValue* out_result, MLGExtError* out_error) {
  return ext_event_int(args, argc, out_result, out_error, &LastEventState::window_height);
}

bool ext_get_ticks(
    const MLGExtValue* args,
    uint32_t argc,
    MLGExtValue* out_result,
    MLGExtError* out_error) {
  (void)args;
  if (!expect_argc(argc, 0, out_error, "get_ticks expects no arguments")) {
    return false;
  }
  return succeed_int64(out_result, static_cast<std::int64_t>(SDL_GetTicks()));
}

bool ext_get_ticks_ns(
    const MLGExtValue* args,
    uint32_t argc,
    MLGExtValue* out_result,
    MLGExtError* out_error) {
  (void)args;
  if (!expect_argc(argc, 0, out_error, "get_ticks_ns expects no arguments")) {
    return false;
  }
  return succeed_int64(out_result, static_cast<std::int64_t>(SDL_GetTicksNS()));
}

bool ext_delay(
    const MLGExtValue* args,
    uint32_t argc,
    MLGExtValue* out_result,
    MLGExtError* out_error) {
  int milliseconds = 0;
  if (!expect_argc(argc, 1, out_error, "delay expects milliseconds")
      || !read_args(args, argc, out_error, milliseconds)) {
    return false;
  }
  if (milliseconds < 0) {
    return fail(out_error, "delay expects a non-negative duration");
  }
  SDL_Delay(static_cast<Uint32>(milliseconds));
  return succeed_unit(out_result);
}

bool ext_key_pressed(
    const MLGExtValue* args,
    uint32_t argc,
    MLGExtValue* out_result,
    MLGExtError* out_error) {
  int key = 0;
  if (!expect_argc(argc, 1, out_error, "key_pressed expects a key code")
      || !read_args(args, argc, out_error, key)) {
    return false;
  }
  SDL_PumpEvents();
  SDL_Keymod modifiers = SDL_KMOD_NONE;
  const SDL_Scancode scancode = SDL_GetScancodeFromKey(static_cast<SDL_Keycode>(key), &modifiers);
  int count = 0;
  const bool* state = SDL_GetKeyboardState(&count);
  if (state == nullptr || scancode < 0 || scancode >= count) {
    return succeed_bool(out_result, false);
  }
  return succeed_bool(out_result, state[scancode]);
}

bool ext_key_scancode(
    const MLGExtValue* args,
    uint32_t argc,
    MLGExtValue* out_result,
    MLGExtError* out_error) {
  int key = 0;
  if (!expect_argc(argc, 1, out_error, "key_scancode expects a key code")
      || !read_args(args, argc, out_error, key)) {
    return false;
  }
  SDL_Keymod modifiers = SDL_KMOD_NONE;
  return succeed_int64(
      out_result,
      static_cast<std::int64_t>(SDL_GetScancodeFromKey(static_cast<SDL_Keycode>(key), &modifiers)));
}

bool ext_key_name(
    const MLGExtValue* args,
    uint32_t argc,
    MLGExtValue* out_result,
    MLGExtError* out_error) {
  int key = 0;
  if (!expect_argc(argc, 1, out_error, "key_name expects a key code")
      || !read_args(args, argc, out_error, key)) {
    return false;
  }
  const char* name = SDL_GetKeyName(static_cast<SDL_Keycode>(key));
  return succeed_string(out_result, name != nullptr ? name : "");
}

bool ext_mouse_x(
    const MLGExtValue* args,
    uint32_t argc,
    MLGExtValue* out_result,
    MLGExtError* out_error) {
  (void)args;
  if (!expect_argc(argc, 0, out_error, "mouse_x expects no arguments")) {
    return false;
  }
  float window_x = 0.0f;
  float window_y = 0.0f;
  SDL_GetMouseState(&window_x, &window_y);
  std::int64_t x = 0;
  std::int64_t y = 0;
  convert_point_from_window(window_x, window_y, &x, &y);
  return succeed_int64(out_result, x);
}

bool ext_mouse_y(
    const MLGExtValue* args,
    uint32_t argc,
    MLGExtValue* out_result,
    MLGExtError* out_error) {
  (void)args;
  if (!expect_argc(argc, 0, out_error, "mouse_y expects no arguments")) {
    return false;
  }
  float window_x = 0.0f;
  float window_y = 0.0f;
  SDL_GetMouseState(&window_x, &window_y);
  std::int64_t x = 0;
  std::int64_t y = 0;
  convert_point_from_window(window_x, window_y, &x, &y);
  return succeed_int64(out_result, y);
}

bool ext_mouse_buttons(
    const MLGExtValue* args,
    uint32_t argc,
    MLGExtValue* out_result,
    MLGExtError* out_error) {
  (void)args;
  if (!expect_argc(argc, 0, out_error, "mouse_buttons expects no arguments")) {
    return false;
  }
  float x = 0.0f;
  float y = 0.0f;
  return succeed_int64(out_result, static_cast<std::int64_t>(SDL_GetMouseState(&x, &y)));
}

bool ext_mouse_set_visible(
    const MLGExtValue* args,
    uint32_t argc,
    MLGExtValue* out_result,
    MLGExtError* out_error) {
  bool visible = true;
  if (!expect_argc(argc, 1, out_error, "mouse_set_visible expects a Bool")
      || !read_args(args, argc, out_error, visible)) {
    return false;
  }
  if (visible) {
    SDL_ShowCursor();
  } else {
    SDL_HideCursor();
  }
  return succeed_unit(out_result);
}

bool ext_mouse_set_relative(
    const MLGExtValue* args,
    uint32_t argc,
    MLGExtValue* out_result,
    MLGExtError* out_error) {
  std::int64_t handle = 0;
  bool enabled = false;
  if (!expect_argc(argc, 2, out_error, "mouse_set_relative expects window and Bool")
      || !read_args(args, argc, out_error, handle, enabled)) {
    return false;
  }
  ResourceEntry* entry = require_window(handle, out_error);
  if (entry == nullptr) {
    return false;
  }
  if (!SDL_SetWindowRelativeMouseMode(entry->window, enabled)) {
    return fail_sdl(out_error);
  }
  return succeed_unit(out_result);
}

bool ext_mouse_warp(
    const MLGExtValue* args,
    uint32_t argc,
    MLGExtValue* out_result,
    MLGExtError* out_error) {
  std::int64_t handle = 0;
  int x = 0;
  int y = 0;
  if (!expect_argc(argc, 3, out_error, "mouse_warp expects window, x, y")
      || !read_args(args, argc, out_error, handle, x, y)) {
    return false;
  }
  ResourceEntry* entry = require_window(handle, out_error);
  if (entry == nullptr) {
    return false;
  }
  float window_x = static_cast<float>(x);
  float window_y = static_cast<float>(y);
  ResourceEntry* renderer_entry = find_resource(g_primary_renderer, ResourceKind::Renderer);
  if (renderer_entry != nullptr) {
    SDL_RenderCoordinatesToWindow(renderer_entry->renderer, static_cast<float>(x), static_cast<float>(y),
                                  &window_x, &window_y);
  }
  SDL_WarpMouseInWindow(entry->window, window_x, window_y);
  return succeed_unit(out_result);
}

bool ext_start_text_input(
    const MLGExtValue* args,
    uint32_t argc,
    MLGExtValue* out_result,
    MLGExtError* out_error) {
  std::int64_t handle = 0;
  if (!expect_argc(argc, 1, out_error, "start_text_input expects a window")
      || !read_args(args, argc, out_error, handle)) {
    return false;
  }
  ResourceEntry* entry = require_window(handle, out_error);
  if (entry == nullptr) {
    return false;
  }
  if (!SDL_StartTextInput(entry->window)) {
    return fail_sdl(out_error);
  }
  return succeed_unit(out_result);
}

bool ext_stop_text_input(
    const MLGExtValue* args,
    uint32_t argc,
    MLGExtValue* out_result,
    MLGExtError* out_error) {
  std::int64_t handle = 0;
  if (!expect_argc(argc, 1, out_error, "stop_text_input expects a window")
      || !read_args(args, argc, out_error, handle)) {
    return false;
  }
  ResourceEntry* entry = require_window(handle, out_error);
  if (entry == nullptr) {
    return false;
  }
  if (!SDL_StopTextInput(entry->window)) {
    return fail_sdl(out_error);
  }
  return succeed_unit(out_result);
}

constexpr MLGExtValueTag kOneInt[] = {MLG_EXT_I64};
constexpr MLGExtValueTag kOneString[] = {MLG_EXT_STRING};
constexpr MLGExtValueTag kOneBool[] = {MLG_EXT_BOOL};
constexpr MLGExtValueTag kTwoInt[] = {MLG_EXT_I64, MLG_EXT_I64};
constexpr MLGExtValueTag kIntString[] = {MLG_EXT_I64, MLG_EXT_STRING};
constexpr MLGExtValueTag kStringInt[] = {MLG_EXT_STRING, MLG_EXT_I64};
constexpr MLGExtValueTag kIntStringInt[] = {MLG_EXT_I64, MLG_EXT_STRING, MLG_EXT_I64};
constexpr MLGExtValueTag kIntBool[] = {MLG_EXT_I64, MLG_EXT_BOOL};
constexpr MLGExtValueTag kIntIntInt[] = {MLG_EXT_I64, MLG_EXT_I64, MLG_EXT_I64};
constexpr MLGExtValueTag kIntIntIntTensor[] = {MLG_EXT_I64, MLG_EXT_I64, MLG_EXT_I64, MLG_EXT_TENSOR};
constexpr MLGExtValueTag kIntIntIntInt[] = {MLG_EXT_I64, MLG_EXT_I64, MLG_EXT_I64, MLG_EXT_I64};
constexpr MLGExtValueTag kWindowArgs[] = {MLG_EXT_STRING, MLG_EXT_I64, MLG_EXT_I64, MLG_EXT_BOOL, MLG_EXT_BOOL};
constexpr MLGExtValueTag kRendererArgs[] = {MLG_EXT_I64, MLG_EXT_BOOL};
constexpr MLGExtValueTag kRgbaArgs[] = {MLG_EXT_I64, MLG_EXT_I64, MLG_EXT_I64, MLG_EXT_I64, MLG_EXT_I64};
constexpr MLGExtValueTag kSurfaceRgbaArgs[] = {
    MLG_EXT_I64, MLG_EXT_I64, MLG_EXT_I64, MLG_EXT_I64, MLG_EXT_I64, MLG_EXT_I64};
constexpr MLGExtValueTag kFillRectArgs[] = {
    MLG_EXT_I64, MLG_EXT_I64, MLG_EXT_I64, MLG_EXT_I64, MLG_EXT_I64, MLG_EXT_I64,
    MLG_EXT_I64, MLG_EXT_I64, MLG_EXT_I64, MLG_EXT_I64};
constexpr MLGExtValueTag kDrawRectArgs[] = {
    MLG_EXT_I64, MLG_EXT_I64, MLG_EXT_I64, MLG_EXT_I64, MLG_EXT_I64, MLG_EXT_I64,
    MLG_EXT_I64, MLG_EXT_I64, MLG_EXT_I64, MLG_EXT_I64, MLG_EXT_I64};
constexpr MLGExtValueTag kCircleArgs[] = {
    MLG_EXT_I64, MLG_EXT_I64, MLG_EXT_I64, MLG_EXT_I64, MLG_EXT_I64,
    MLG_EXT_I64, MLG_EXT_I64, MLG_EXT_I64, MLG_EXT_I64};
constexpr MLGExtValueTag kCircleStrokeArgs[] = {
    MLG_EXT_I64, MLG_EXT_I64, MLG_EXT_I64, MLG_EXT_I64, MLG_EXT_I64, MLG_EXT_I64,
    MLG_EXT_I64, MLG_EXT_I64, MLG_EXT_I64, MLG_EXT_I64};
constexpr MLGExtValueTag kEllipseArgs[] = {
    MLG_EXT_I64, MLG_EXT_I64, MLG_EXT_I64, MLG_EXT_I64, MLG_EXT_I64,
    MLG_EXT_I64, MLG_EXT_I64, MLG_EXT_I64, MLG_EXT_I64, MLG_EXT_I64};
constexpr MLGExtValueTag kEllipseStrokeArgs[] = {
    MLG_EXT_I64, MLG_EXT_I64, MLG_EXT_I64, MLG_EXT_I64, MLG_EXT_I64, MLG_EXT_I64,
    MLG_EXT_I64, MLG_EXT_I64, MLG_EXT_I64, MLG_EXT_I64, MLG_EXT_I64};
constexpr MLGExtValueTag kPolygonArgs[] = {
    MLG_EXT_I64, MLG_EXT_I64, MLG_EXT_STRING, MLG_EXT_I64, MLG_EXT_I64, MLG_EXT_I64, MLG_EXT_I64};
constexpr MLGExtValueTag kPolygonStrokeArgs[] = {
    MLG_EXT_I64, MLG_EXT_I64, MLG_EXT_STRING, MLG_EXT_I64,
    MLG_EXT_I64, MLG_EXT_I64, MLG_EXT_I64, MLG_EXT_I64};
constexpr MLGExtValueTag kBlitArgs[] = {MLG_EXT_I64, MLG_EXT_I64, MLG_EXT_I64, MLG_EXT_I64, MLG_EXT_I64};
constexpr MLGExtValueTag kBlitRectArgs[] = {
    MLG_EXT_I64, MLG_EXT_I64, MLG_EXT_I64, MLG_EXT_I64, MLG_EXT_I64, MLG_EXT_I64,
    MLG_EXT_I64, MLG_EXT_I64, MLG_EXT_I64, MLG_EXT_I64, MLG_EXT_I64};
constexpr MLGExtValueTag kBlitScaledArgs[] = {
    MLG_EXT_I64, MLG_EXT_I64, MLG_EXT_I64, MLG_EXT_I64, MLG_EXT_I64, MLG_EXT_I64, MLG_EXT_I64};
constexpr MLGExtValueTag kBlitRotatedArgs[] = {
    MLG_EXT_I64, MLG_EXT_I64, MLG_EXT_I64, MLG_EXT_F64, MLG_EXT_I64, MLG_EXT_I64,
    MLG_EXT_I64, MLG_EXT_I64, MLG_EXT_I64};
constexpr MLGExtValueTag kFontRenderArgs[] = {
    MLG_EXT_I64, MLG_EXT_I64, MLG_EXT_I64, MLG_EXT_I64, MLG_EXT_I64, MLG_EXT_I64, MLG_EXT_STRING};
constexpr MLGExtValueTag kFontRenderWrappedArgs[] = {
    MLG_EXT_I64, MLG_EXT_I64, MLG_EXT_I64, MLG_EXT_I64, MLG_EXT_I64, MLG_EXT_I64,
    MLG_EXT_I64, MLG_EXT_STRING};
constexpr MLGExtValueTag kMouseWarpArgs[] = {MLG_EXT_I64, MLG_EXT_I64, MLG_EXT_I64};
constexpr MLGExtValueTag kTwoIntString[] = {MLG_EXT_I64, MLG_EXT_I64, MLG_EXT_STRING};

MLGExtFunctionDecl kFunctions[] = {
    {"init_raw", 0, MLG_EXT_UNIT, nullptr, ext_init, "Initialize SDL video, events, and TTF"},
    {"init_with_driver_raw", 1, MLG_EXT_UNIT, kOneString, ext_init_with_driver, "Initialize SDL with an explicit video driver"},
    {"shutdown", 0, MLG_EXT_UNIT, nullptr, ext_shutdown, "Release all SDL resources"},
    {"create_window_raw", 5, MLG_EXT_I64, kWindowArgs, ext_create_window, "Create a window"},
    {"destroy_window_raw", 1, MLG_EXT_UNIT, kOneInt, ext_destroy_window, "Destroy a window"},
    {"set_window_title_raw", 2, MLG_EXT_UNIT, kIntString, ext_set_window_title, "Set the window title"},
    {"set_window_size_raw", 3, MLG_EXT_UNIT, kIntIntInt, ext_set_window_size, "Resize a window"},
    {"set_window_fullscreen_raw", 2, MLG_EXT_UNIT, kIntBool, ext_set_window_fullscreen, "Toggle fullscreen"},
    {"set_window_resizable_raw", 2, MLG_EXT_UNIT, kIntBool, ext_set_window_resizable, "Set window resizability"},
    {"set_window_icon_raw", 2, MLG_EXT_UNIT, kIntString, ext_set_window_icon, "Set the window icon from an image"},
    {"maximize_window_raw", 1, MLG_EXT_UNIT, kOneInt, ext_maximize_window, "Maximize a window"},
    {"get_window_width_raw", 1, MLG_EXT_I64, kOneInt, ext_get_window_width, "Return window width"},
    {"get_window_height_raw", 1, MLG_EXT_I64, kOneInt, ext_get_window_height, "Return window height"},
    {"create_renderer_raw", 2, MLG_EXT_I64, kRendererArgs, ext_create_renderer, "Create a renderer"},
    {"destroy_renderer_raw", 1, MLG_EXT_UNIT, kOneInt, ext_destroy_renderer, "Destroy a renderer"},
    {"set_renderer_vsync_raw", 2, MLG_EXT_UNIT, kIntBool, ext_set_renderer_vsync, "Set renderer vsync"},
    {"set_logical_size_raw", 4, MLG_EXT_UNIT, kIntIntIntInt, ext_set_logical_size, "Set logical presentation"},
    {"get_renderer_width_raw", 1, MLG_EXT_I64, kOneInt, ext_get_renderer_width, "Return renderer output width"},
    {"get_renderer_height_raw", 1, MLG_EXT_I64, kOneInt, ext_get_renderer_height, "Return renderer output height"},
    {"get_logical_width_raw", 1, MLG_EXT_I64, kOneInt, ext_get_logical_width, "Return logical width"},
    {"get_logical_height_raw", 1, MLG_EXT_I64, kOneInt, ext_get_logical_height, "Return logical height"},
    {"set_draw_color_raw", 5, MLG_EXT_UNIT, kRgbaArgs, ext_set_draw_color, "Set the renderer draw color"},
    {"clear_surface_raw", 6, MLG_EXT_UNIT, kSurfaceRgbaArgs, ext_clear_surface, "Clear a surface"},
    {"present_raw", 1, MLG_EXT_UNIT, kOneInt, ext_present, "Present the renderer"},
    {"save_png_raw", 3, MLG_EXT_UNIT, kTwoIntString, ext_save_png, "Save a surface to PNG"},
    {"create_texture_raw", 3, MLG_EXT_I64, kIntIntInt, ext_create_texture, "Create an offscreen surface"},
    {"create_streaming_texture_raw", 3, MLG_EXT_I64, kIntIntInt, ext_create_streaming_texture, "Create a streaming texture for per-frame pixel uploads"},
    {"update_texture_rgba_f32_raw", 4, MLG_EXT_UNIT, kIntIntIntTensor, ext_update_texture_rgba_f32, "Upload RGBA float pixels into a streaming texture"},
    {"load_texture_raw", 3, MLG_EXT_I64, kIntStringInt, ext_load_texture, "Load an image surface"},
    {"destroy_texture_raw", 1, MLG_EXT_UNIT, kOneInt, ext_destroy_texture, "Destroy a surface"},
    {"texture_width_raw", 1, MLG_EXT_I64, kOneInt, ext_texture_width, "Return surface width"},
    {"texture_height_raw", 1, MLG_EXT_I64, kOneInt, ext_texture_height, "Return surface height"},
    {"set_texture_alpha_raw", 2, MLG_EXT_UNIT, kTwoInt, ext_set_texture_alpha, "Set texture alpha"},
    {"set_texture_color_raw", 4, MLG_EXT_UNIT, kIntIntIntInt, ext_set_texture_color, "Set texture tint"},
    {"set_texture_blend_raw", 2, MLG_EXT_UNIT, kTwoInt, ext_set_texture_blend, "Set texture blend mode"},
    {"set_clip_rect_raw", 6, MLG_EXT_UNIT, kSurfaceRgbaArgs, ext_set_clip_rect, "Set surface clip rectangle"},
    {"clear_clip_rect_raw", 2, MLG_EXT_UNIT, kTwoInt, ext_clear_clip_rect, "Clear surface clip rectangle"},
    {"read_pixel_raw", 4, MLG_EXT_I64, kIntIntIntInt, ext_read_pixel, "Read a packed RGBA pixel"},
    {"fill_rect_raw", 10, MLG_EXT_UNIT, kFillRectArgs, ext_fill_rect, "Fill a rectangle"},
    {"draw_rect_raw", 11, MLG_EXT_UNIT, kDrawRectArgs, ext_draw_rect, "Draw a rectangle outline"},
    {"draw_line_raw", 11, MLG_EXT_UNIT, kDrawRectArgs, ext_draw_line, "Draw a line"},
    {"draw_point_raw", 9, MLG_EXT_UNIT, kCircleArgs, ext_draw_point, "Draw a point"},
    {"fill_circle_raw", 9, MLG_EXT_UNIT, kCircleArgs, ext_fill_circle, "Fill a circle"},
    {"draw_circle_raw", 10, MLG_EXT_UNIT, kCircleStrokeArgs, ext_draw_circle, "Draw a circle outline"},
    {"fill_ellipse_raw", 10, MLG_EXT_UNIT, kEllipseArgs, ext_fill_ellipse, "Fill an ellipse"},
    {"draw_ellipse_raw", 11, MLG_EXT_UNIT, kEllipseStrokeArgs, ext_draw_ellipse, "Draw an ellipse outline"},
    {"fill_polygon_raw", 7, MLG_EXT_UNIT, kPolygonArgs, ext_fill_polygon, "Fill a polygon"},
    {"draw_polygon_raw", 8, MLG_EXT_UNIT, kPolygonStrokeArgs, ext_draw_polygon, "Draw a polygon outline"},
    {"blit_raw", 5, MLG_EXT_UNIT, kBlitArgs, ext_blit, "Blit a surface"},
    {"blit_rect_raw", 11, MLG_EXT_UNIT, kBlitRectArgs, ext_blit_rect, "Blit a source rectangle"},
    {"blit_scaled_raw", 7, MLG_EXT_UNIT, kBlitScaledArgs, ext_blit_scaled, "Blit a scaled surface"},
    {"blit_rotated_raw", 9, MLG_EXT_UNIT, kBlitRotatedArgs, ext_blit_rotated, "Blit a rotated surface"},
    {"ttf_available_raw", 0, MLG_EXT_BOOL, nullptr, ext_ttf_available, "Whether SDL_ttf is ready"},
    {"create_font_raw", 2, MLG_EXT_I64, kStringInt, ext_create_font, "Load a TrueType font"},
    {"destroy_font_raw", 1, MLG_EXT_UNIT, kOneInt, ext_destroy_font, "Destroy a font"},
    {"font_height_raw", 1, MLG_EXT_I64, kOneInt, ext_font_height, "Return font line height"},
    {"font_ascent_raw", 1, MLG_EXT_I64, kOneInt, ext_font_ascent, "Return font ascent"},
    {"font_descent_raw", 1, MLG_EXT_I64, kOneInt, ext_font_descent, "Return font descent"},
    {"font_text_width_raw", 2, MLG_EXT_I64, kIntString, ext_font_text_width, "Measure text width"},
    {"font_text_height_raw", 2, MLG_EXT_I64, kIntString, ext_font_text_height, "Measure text height"},
    {"render_font_texture_raw", 7, MLG_EXT_I64, kFontRenderArgs, ext_render_font_texture_plain, "Render text to a surface"},
    {"render_font_texture_wrapped_raw", 8, MLG_EXT_I64, kFontRenderWrappedArgs, ext_render_font_texture_wrapped, "Render wrapped text to a surface"},
    {"poll_event_raw", 0, MLG_EXT_I64, nullptr, ext_poll_event, "Poll one event"},
    {"wait_event_raw", 1, MLG_EXT_I64, kOneInt, ext_wait_event, "Wait for an event with a timeout"},
    {"pump_events_raw", 0, MLG_EXT_UNIT, nullptr, ext_pump_events, "Pump the event queue"},
    {"event_key_raw", 0, MLG_EXT_I64, nullptr, ext_event_key, "Last event key code"},
    {"event_scancode_raw", 0, MLG_EXT_I64, nullptr, ext_event_scancode, "Last event scancode"},
    {"event_mod_raw", 0, MLG_EXT_I64, nullptr, ext_event_mod, "Last event modifier mask"},
    {"event_repeat_raw", 0, MLG_EXT_BOOL, nullptr, ext_event_repeat, "Last key event repeat flag"},
    {"event_x_raw", 0, MLG_EXT_I64, nullptr, ext_event_x, "Last event X coordinate"},
    {"event_y_raw", 0, MLG_EXT_I64, nullptr, ext_event_y, "Last event Y coordinate"},
    {"event_dx_raw", 0, MLG_EXT_I64, nullptr, ext_event_dx, "Last event X delta"},
    {"event_dy_raw", 0, MLG_EXT_I64, nullptr, ext_event_dy, "Last event Y delta"},
    {"event_button_raw", 0, MLG_EXT_I64, nullptr, ext_event_button, "Last mouse button"},
    {"event_wheel_x_raw", 0, MLG_EXT_I64, nullptr, ext_event_wheel_x, "Last wheel X delta"},
    {"event_wheel_y_raw", 0, MLG_EXT_I64, nullptr, ext_event_wheel_y, "Last wheel Y delta"},
    {"event_text_raw", 0, MLG_EXT_STRING, nullptr, ext_event_text, "Last text input"},
    {"event_window_width_raw", 0, MLG_EXT_I64, nullptr, ext_event_window_width, "Last window resize width"},
    {"event_window_height_raw", 0, MLG_EXT_I64, nullptr, ext_event_window_height, "Last window resize height"},
    {"get_ticks_raw", 0, MLG_EXT_I64, nullptr, ext_get_ticks, "Milliseconds since SDL initialization"},
    {"get_ticks_ns_raw", 0, MLG_EXT_I64, nullptr, ext_get_ticks_ns, "Nanoseconds since SDL initialization"},
    {"delay_raw", 1, MLG_EXT_UNIT, kOneInt, ext_delay, "Sleep for milliseconds"},
    {"key_pressed_raw", 1, MLG_EXT_BOOL, kOneInt, ext_key_pressed, "Query keyboard state"},
    {"key_scancode_raw", 1, MLG_EXT_I64, kOneInt, ext_key_scancode, "Map key code to scancode"},
    {"key_name_raw", 1, MLG_EXT_STRING, kOneInt, ext_key_name, "Return a key name"},
    {"mouse_x_raw", 0, MLG_EXT_I64, nullptr, ext_mouse_x, "Mouse X coordinate"},
    {"mouse_y_raw", 0, MLG_EXT_I64, nullptr, ext_mouse_y, "Mouse Y coordinate"},
    {"mouse_buttons_raw", 0, MLG_EXT_I64, nullptr, ext_mouse_buttons, "Mouse button mask"},
    {"mouse_set_visible_raw", 1, MLG_EXT_UNIT, kOneBool, ext_mouse_set_visible, "Show or hide the cursor"},
    {"mouse_set_relative_raw", 2, MLG_EXT_UNIT, kIntBool, ext_mouse_set_relative, "Set relative mouse mode"},
    {"mouse_warp_raw", 3, MLG_EXT_UNIT, kMouseWarpArgs, ext_mouse_warp, "Warp the mouse inside a window"},
    {"start_text_input_raw", 1, MLG_EXT_UNIT, kOneInt, ext_start_text_input, "Start text input"},
    {"stop_text_input_raw", 1, MLG_EXT_UNIT, kOneInt, ext_stop_text_input, "Stop text input"},
};

MLGExtModule kModule = {
    MLG_EXT_ABI_VERSION,
    "mugame.sdl",
    kFunctions,
    sizeof(kFunctions) / sizeof(kFunctions[0]),
};

}  // namespace

extern "C" const MLGExtModule* mulang_ext_init_v1(void) {
  return &kModule;
}
