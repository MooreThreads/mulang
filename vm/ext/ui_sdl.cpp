#include "mulang_vm/external_abi.h"

#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>
#if MULANG_VM_HAS_SDL_TTF
#include <SDL3_ttf/SDL_ttf.h>
#endif

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <string>
#include <unordered_map>
#include <vector>

namespace {

enum class ResourceKind {
  Window,
  Renderer,
  Font,
  Texture,
};

enum class EventKind : std::int64_t {
  None = 0,
  Quit = 1,
  KeyDown = 2,
  KeyUp = 3,
  MouseMove = 4,
  MouseDown = 5,
  MouseUp = 6,
  WindowClose = 7,
  WindowMoved = 8,
  MouseWheel = 9,
  WindowResized = 10,
  TextInput = 11,
};

struct ResourceEntry {
  ResourceKind kind;
  SDL_Window* window;
  SDL_Renderer* renderer;
  SDL_Texture* texture;
  std::int64_t window_handle;
  std::int64_t renderer_handle;
  int width;
  int height;
#if MULANG_VM_HAS_SDL_TTF
  TTF_Font* font;
#endif
};

struct LastEventState {
  EventKind kind = EventKind::None;
  std::int64_t key = 0;
  std::int64_t x = 0;
  std::int64_t y = 0;
  std::int64_t button = 0;
};

std::unordered_map<std::int64_t, ResourceEntry> g_resources;
std::int64_t g_next_handle = 1;
bool g_sdl_initialized = false;
#if MULANG_VM_HAS_SDL_TTF
bool g_ttf_initialized = false;
#endif
LastEventState g_last_event;
std::string g_last_text;
int g_last_mods = 0;

constexpr MLGExtValueTag kIntArg[] = { MLG_EXT_I64 };
constexpr MLGExtValueTag kWindowCreateArgs[] = { MLG_EXT_STRING, MLG_EXT_I64, MLG_EXT_I64 };
constexpr MLGExtValueTag kRendererCreateArgs[] = { MLG_EXT_I64 };
constexpr MLGExtValueTag kHandleArg[] = { MLG_EXT_I64 };
constexpr MLGExtValueTag kFontCreateArgs[] = { MLG_EXT_STRING, MLG_EXT_I64 };
constexpr MLGExtValueTag kMeasureTtfTextArgs[] = { MLG_EXT_I64, MLG_EXT_STRING };
constexpr MLGExtValueTag kDrawColorArgs[] = { MLG_EXT_I64, MLG_EXT_I64, MLG_EXT_I64, MLG_EXT_I64, MLG_EXT_I64 };
constexpr MLGExtValueTag kFillRectArgs[] = {
    MLG_EXT_I64, MLG_EXT_I64, MLG_EXT_I64, MLG_EXT_I64, MLG_EXT_I64,
};
constexpr MLGExtValueTag kDrawLineArgs[] = {
    MLG_EXT_I64, MLG_EXT_I64, MLG_EXT_I64, MLG_EXT_I64, MLG_EXT_I64,
};
constexpr MLGExtValueTag kDrawCircleArgs[] = {
    MLG_EXT_I64, MLG_EXT_I64, MLG_EXT_I64, MLG_EXT_I64, MLG_EXT_I64,
};
constexpr MLGExtValueTag kFillCircleArgs[] = {
    MLG_EXT_I64, MLG_EXT_I64, MLG_EXT_I64, MLG_EXT_I64,
};
constexpr MLGExtValueTag kDrawTextArgs[] = {
    MLG_EXT_I64, MLG_EXT_I64, MLG_EXT_I64, MLG_EXT_I64, MLG_EXT_STRING,
};
constexpr MLGExtValueTag kDrawTtfTextArgs[] = {
    MLG_EXT_I64, MLG_EXT_I64, MLG_EXT_I64, MLG_EXT_I64, MLG_EXT_STRING,
};
constexpr MLGExtValueTag kCreateTtfTextTextureArgs[] = {
    MLG_EXT_I64, MLG_EXT_I64, MLG_EXT_I64, MLG_EXT_I64, MLG_EXT_I64, MLG_EXT_I64, MLG_EXT_STRING,
};
constexpr MLGExtValueTag kCreateTargetTextureArgs[] = {
    MLG_EXT_I64, MLG_EXT_I64, MLG_EXT_I64,
};
constexpr MLGExtValueTag kRendererTextureArgs[] = {
    MLG_EXT_I64, MLG_EXT_I64,
};
constexpr MLGExtValueTag kDrawTextureArgs[] = {
    MLG_EXT_I64, MLG_EXT_I64, MLG_EXT_I64, MLG_EXT_I64, MLG_EXT_I64, MLG_EXT_I64,
};
constexpr MLGExtValueTag kPresentRgbxFrameArgs[] = {
    MLG_EXT_I64, MLG_EXT_I64, MLG_EXT_I64, MLG_EXT_I64, MLG_EXT_STRING,
};
constexpr MLGExtValueTag kSaveScreenshotArgs[] = { MLG_EXT_I64, MLG_EXT_STRING };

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

void clear_last_event() {
  g_last_event = LastEventState{};
  g_last_text.clear();
}

bool expect_argc(uint32_t argc, uint32_t expected, MLGExtError* out_error, const char* name) {
  if (argc == expected) {
    return true;
  }
  return fail(out_error, name);
}

bool read_int64_arg(
    const MLGExtValue* args,
    uint32_t argc,
    uint32_t index,
    std::int64_t* out_value,
    MLGExtError* out_error,
    const char* message) {
  if (index >= argc) {
    return fail(out_error, message);
  }
  if (args[index].tag != MLG_EXT_I64) {
    return fail(out_error, message);
  }
  *out_value = args[index].as.i64;
  return true;
}

bool read_string_arg(
    const MLGExtValue* args,
    uint32_t argc,
    uint32_t index,
    std::string* out_value,
    MLGExtError* out_error,
    const char* message) {
  if (index >= argc) {
    return fail(out_error, message);
  }
  if (args[index].tag != MLG_EXT_STRING) {
    return fail(out_error, message);
  }
  out_value->assign(args[index].as.string.data, args[index].as.string.length);
  return true;
}

bool read_u8_color_arg(
    const MLGExtValue* args,
    uint32_t argc,
    uint32_t index,
    Uint8* out_value,
    MLGExtError* out_error) {
  std::int64_t value = 0;
  if (!read_int64_arg(args, argc, index, &value, out_error, "draw color expects Int arguments")) {
    return false;
  }
  if (value < 0 || value > 255) {
    return fail(out_error, "draw color arguments must be within 0..255");
  }
  *out_value = static_cast<Uint8>(value);
  return true;
}

template <typename T>
bool read_int_in_range(
    const MLGExtValue* args,
    uint32_t argc,
    uint32_t index,
    T* out_value,
    MLGExtError* out_error,
    const char* type_message,
    const char* range_message) {
  std::int64_t value = 0;
  if (!read_int64_arg(args, argc, index, &value, out_error, type_message)) {
    return false;
  }
  if (value < static_cast<std::int64_t>(std::numeric_limits<T>::min())
      || value > static_cast<std::int64_t>(std::numeric_limits<T>::max())) {
    return fail(out_error, range_message);
  }
  *out_value = static_cast<T>(value);
  return true;
}

std::int64_t register_window(SDL_Window* window) {
  const std::int64_t handle = g_next_handle++;
  g_resources.emplace(handle, ResourceEntry{ResourceKind::Window, window, nullptr, nullptr, 0, 0, 0, 0
#if MULANG_VM_HAS_SDL_TTF
      ,
      nullptr
#endif
  });
  return handle;
}

std::int64_t register_renderer(SDL_Renderer* renderer, std::int64_t window_handle) {
  const std::int64_t handle = g_next_handle++;
  g_resources.emplace(handle, ResourceEntry{ResourceKind::Renderer, nullptr, renderer, nullptr, window_handle, 0, 0, 0
#if MULANG_VM_HAS_SDL_TTF
      ,
      nullptr
#endif
  });
  return handle;
}

#if MULANG_VM_HAS_SDL_TTF
std::int64_t register_font(TTF_Font* font) {
  const std::int64_t handle = g_next_handle++;
  g_resources.emplace(handle, ResourceEntry{ResourceKind::Font, nullptr, nullptr, nullptr, 0, 0, 0, 0, font});
  return handle;
}
#endif

std::int64_t register_texture(SDL_Texture* texture, std::int64_t renderer_handle, int width, int height) {
  const std::int64_t handle = g_next_handle++;
  g_resources.emplace(handle, ResourceEntry{ResourceKind::Texture, nullptr, nullptr, texture, 0, renderer_handle, width, height
#if MULANG_VM_HAS_SDL_TTF
      ,
      nullptr
#endif
  });
  return handle;
}

ResourceEntry* find_resource(std::int64_t handle, ResourceKind kind) {
  const auto found = g_resources.find(handle);
  if (found == g_resources.end() || found->second.kind != kind) {
    return nullptr;
  }
  return &found->second;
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

std::array<std::uint8_t, 7> glyph_rows(char ch) {
  if (ch >= 'a' && ch <= 'z') {
    ch = static_cast<char>(ch - 'a' + 'A');
  }
  switch (ch) {
    case 'A': return {0x0E, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11};
    case 'B': return {0x1E, 0x11, 0x11, 0x1E, 0x11, 0x11, 0x1E};
    case 'C': return {0x0E, 0x11, 0x10, 0x10, 0x10, 0x11, 0x0E};
    case 'D': return {0x1E, 0x11, 0x11, 0x11, 0x11, 0x11, 0x1E};
    case 'E': return {0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x1F};
    case 'F': return {0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x10};
    case 'G': return {0x0E, 0x11, 0x10, 0x17, 0x11, 0x11, 0x0F};
    case 'H': return {0x11, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11};
    case 'I': return {0x1F, 0x04, 0x04, 0x04, 0x04, 0x04, 0x1F};
    case 'J': return {0x01, 0x01, 0x01, 0x01, 0x11, 0x11, 0x0E};
    case 'K': return {0x11, 0x12, 0x14, 0x18, 0x14, 0x12, 0x11};
    case 'L': return {0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x1F};
    case 'M': return {0x11, 0x1B, 0x15, 0x15, 0x11, 0x11, 0x11};
    case 'N': return {0x11, 0x19, 0x15, 0x13, 0x11, 0x11, 0x11};
    case 'O': return {0x0E, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E};
    case 'P': return {0x1E, 0x11, 0x11, 0x1E, 0x10, 0x10, 0x10};
    case 'Q': return {0x0E, 0x11, 0x11, 0x11, 0x15, 0x12, 0x0D};
    case 'R': return {0x1E, 0x11, 0x11, 0x1E, 0x14, 0x12, 0x11};
    case 'S': return {0x0F, 0x10, 0x10, 0x0E, 0x01, 0x01, 0x1E};
    case 'T': return {0x1F, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04};
    case 'U': return {0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E};
    case 'V': return {0x11, 0x11, 0x11, 0x11, 0x11, 0x0A, 0x04};
    case 'W': return {0x11, 0x11, 0x11, 0x15, 0x15, 0x15, 0x0A};
    case 'X': return {0x11, 0x11, 0x0A, 0x04, 0x0A, 0x11, 0x11};
    case 'Y': return {0x11, 0x11, 0x0A, 0x04, 0x04, 0x04, 0x04};
    case 'Z': return {0x1F, 0x01, 0x02, 0x04, 0x08, 0x10, 0x1F};
    case '0': return {0x0E, 0x11, 0x13, 0x15, 0x19, 0x11, 0x0E};
    case '1': return {0x04, 0x0C, 0x04, 0x04, 0x04, 0x04, 0x0E};
    case '2': return {0x0E, 0x11, 0x01, 0x02, 0x04, 0x08, 0x1F};
    case '3': return {0x1E, 0x01, 0x01, 0x0E, 0x01, 0x01, 0x1E};
    case '4': return {0x02, 0x06, 0x0A, 0x12, 0x1F, 0x02, 0x02};
    case '5': return {0x1F, 0x10, 0x10, 0x1E, 0x01, 0x01, 0x1E};
    case '6': return {0x0E, 0x10, 0x10, 0x1E, 0x11, 0x11, 0x0E};
    case '7': return {0x1F, 0x01, 0x02, 0x04, 0x08, 0x08, 0x08};
    case '8': return {0x0E, 0x11, 0x11, 0x0E, 0x11, 0x11, 0x0E};
    case '9': return {0x0E, 0x11, 0x11, 0x0F, 0x01, 0x01, 0x0E};
    case '_': return {0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x1F};
    case '$': return {0x04, 0x0F, 0x14, 0x0E, 0x05, 0x1E, 0x04};
    case '-': return {0x00, 0x00, 0x00, 0x1F, 0x00, 0x00, 0x00};
    case '.': return {0x00, 0x00, 0x00, 0x00, 0x00, 0x0C, 0x0C};
    case ':': return {0x00, 0x0C, 0x0C, 0x00, 0x0C, 0x0C, 0x00};
    case ' ': return {0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};
    default: return {0x0E, 0x11, 0x01, 0x02, 0x04, 0x00, 0x04};
  }
}

void destroy_renderer_handle(std::int64_t renderer_handle) {
  for (std::int64_t texture_handle : texture_handles_for_renderer(renderer_handle)) {
    const auto texture_found = g_resources.find(texture_handle);
    if (texture_found != g_resources.end() && texture_found->second.texture != nullptr) {
      SDL_DestroyTexture(texture_found->second.texture);
    }
    g_resources.erase(texture_handle);
  }

  const auto found = g_resources.find(renderer_handle);
  if (found == g_resources.end()) {
    return;
  }
  if (found->second.kind == ResourceKind::Renderer && found->second.renderer != nullptr) {
    SDL_DestroyRenderer(found->second.renderer);
  }
  g_resources.erase(found);
}

void destroy_window_handle(std::int64_t window_handle) {
  for (std::int64_t renderer_handle : renderer_handles_for_window(window_handle)) {
    destroy_renderer_handle(renderer_handle);
  }
  const auto found = g_resources.find(window_handle);
  if (found == g_resources.end()) {
    return;
  }
  if (found->second.kind == ResourceKind::Window && found->second.window != nullptr) {
    SDL_DestroyWindow(found->second.window);
  }
  g_resources.erase(found);
}

void destroy_texture_handle(std::int64_t texture_handle) {
  const auto found = g_resources.find(texture_handle);
  if (found == g_resources.end()) {
    return;
  }
  if (found->second.kind == ResourceKind::Texture && found->second.texture != nullptr) {
    SDL_DestroyTexture(found->second.texture);
  }
  g_resources.erase(found);
}

#if MULANG_VM_HAS_SDL_TTF
void destroy_font_handle(std::int64_t font_handle) {
  const auto found = g_resources.find(font_handle);
  if (found == g_resources.end()) {
    return;
  }
  if (found->second.kind == ResourceKind::Font && found->second.font != nullptr) {
    TTF_CloseFont(found->second.font);
  }
  g_resources.erase(found);
}
#endif

void destroy_all_resources() {
  std::vector<std::int64_t> texture_handles;
  std::vector<std::int64_t> renderer_handles;
  std::vector<std::int64_t> window_handles;
#if MULANG_VM_HAS_SDL_TTF
  std::vector<std::int64_t> font_handles;
#endif
  for (const auto& item : g_resources) {
    if (item.second.kind == ResourceKind::Texture) {
      texture_handles.push_back(item.first);
    } else if (item.second.kind == ResourceKind::Renderer) {
      renderer_handles.push_back(item.first);
    } else if (item.second.kind == ResourceKind::Window) {
      window_handles.push_back(item.first);
#if MULANG_VM_HAS_SDL_TTF
    } else if (item.second.kind == ResourceKind::Font) {
      font_handles.push_back(item.first);
#endif
    }
  }
  std::sort(texture_handles.begin(), texture_handles.end());
  std::sort(renderer_handles.begin(), renderer_handles.end());
  std::sort(window_handles.begin(), window_handles.end());
  for (std::int64_t handle : texture_handles) {
    destroy_texture_handle(handle);
  }
#if MULANG_VM_HAS_SDL_TTF
  std::sort(font_handles.begin(), font_handles.end());
  for (std::int64_t handle : font_handles) {
    destroy_font_handle(handle);
  }
#endif
  for (std::int64_t handle : renderer_handles) {
    destroy_renderer_handle(handle);
  }
  for (std::int64_t handle : window_handles) {
    destroy_window_handle(handle);
  }
}

bool ensure_initialized(MLGExtError* out_error) {
  if (g_sdl_initialized) {
    return true;
  }
  return fail(out_error, "SDL is not initialized");
}

EventKind normalize_event(const SDL_Event& event) {
  switch (event.type) {
    case SDL_EVENT_QUIT:
      return EventKind::Quit;
    case SDL_EVENT_WINDOW_CLOSE_REQUESTED:
      return EventKind::WindowClose;
    case SDL_EVENT_WINDOW_MOVED:
      return EventKind::WindowMoved;
    case SDL_EVENT_KEY_DOWN:
      return EventKind::KeyDown;
    case SDL_EVENT_KEY_UP:
      return EventKind::KeyUp;
    case SDL_EVENT_MOUSE_MOTION:
      return EventKind::MouseMove;
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
      return EventKind::MouseDown;
    case SDL_EVENT_MOUSE_BUTTON_UP:
      return EventKind::MouseUp;
    case SDL_EVENT_MOUSE_WHEEL:
      return EventKind::MouseWheel;
    case SDL_EVENT_WINDOW_RESIZED:
      return EventKind::WindowResized;
    case SDL_EVENT_TEXT_INPUT:
      return EventKind::TextInput;
    default:
      return EventKind::None;
  }
}

void update_last_event(const SDL_Event& event) {
  clear_last_event();
  g_last_event.kind = normalize_event(event);
  switch (g_last_event.kind) {
    case EventKind::Quit:
    case EventKind::WindowClose:
    case EventKind::None:
      break;
    case EventKind::WindowMoved:
      g_last_event.x = static_cast<std::int64_t>(event.window.data1);
      g_last_event.y = static_cast<std::int64_t>(event.window.data2);
      break;
    case EventKind::KeyDown:
    case EventKind::KeyUp:
      g_last_event.key = static_cast<std::int64_t>(event.key.key);
      g_last_mods = static_cast<int>(event.key.mod);
      break;
    case EventKind::MouseMove:
      g_last_event.x = static_cast<std::int64_t>(event.motion.x);
      g_last_event.y = static_cast<std::int64_t>(event.motion.y);
      break;
    case EventKind::MouseDown:
    case EventKind::MouseUp:
      g_last_event.button = static_cast<std::int64_t>(event.button.button);
      g_last_event.x = static_cast<std::int64_t>(event.button.x);
      g_last_event.y = static_cast<std::int64_t>(event.button.y);
      break;
    case EventKind::MouseWheel:
      g_last_event.x = static_cast<std::int64_t>(event.wheel.x);
      g_last_event.y = static_cast<std::int64_t>(event.wheel.y);
      break;
    case EventKind::WindowResized:
      g_last_event.x = static_cast<std::int64_t>(event.window.data1);
      g_last_event.y = static_cast<std::int64_t>(event.window.data2);
      break;
    case EventKind::TextInput:
      g_last_text.assign(event.text.text);
      break;
  }
}

bool ext_init(
    const MLGExtValue* args,
    uint32_t argc,
    MLGExtValue* out_result,
    MLGExtError* out_error) {
  (void)args;
  if (!expect_argc(argc, 0, out_error, "init expects no arguments")) {
    return false;
  }
  if (g_sdl_initialized) {
    return succeed_unit(out_result);
  }
  SDL_SetMainReady();
  if (!SDL_Init(SDL_INIT_VIDEO)) {
    return fail_sdl(out_error);
  }
#if MULANG_VM_HAS_SDL_TTF
  if (!TTF_Init()) {
    SDL_Quit();
    return fail_sdl(out_error);
  }
  g_ttf_initialized = true;
#endif
  g_sdl_initialized = true;
  clear_last_event();
  return succeed_unit(out_result);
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
#if MULANG_VM_HAS_SDL_TTF
  if (g_ttf_initialized) {
    TTF_Quit();
    g_ttf_initialized = false;
  }
#endif
  if (g_sdl_initialized) {
    SDL_Quit();
    g_sdl_initialized = false;
  }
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
  if (!ensure_initialized(out_error)
      || !expect_argc(argc, 3, out_error, "create_window expects title, width, and height")
      || !read_string_arg(args, argc, 0, &title, out_error, "create_window expects a String title")
      || !read_int_in_range<int>(
             args,
             argc,
             1,
             &width,
             out_error,
             "create_window expects Int width and height",
             "create_window width is out of range")
      || !read_int_in_range<int>(
             args,
             argc,
             2,
             &height,
             out_error,
             "create_window expects Int width and height",
             "create_window height is out of range")) {
    return false;
  }
  if (width <= 0 || height <= 0) {
    return fail(out_error, "create_window expects positive width and height");
  }
  SDL_Window* window = SDL_CreateWindow(title.c_str(), width, height, SDL_WINDOW_RESIZABLE);
  if (window == nullptr) {
    return fail_sdl(out_error);
  }
  SDL_StartTextInput(window);
  return succeed_int64(out_result, register_window(window));
}

bool ext_destroy_window(
    const MLGExtValue* args,
    uint32_t argc,
    MLGExtValue* out_result,
    MLGExtError* out_error) {
  std::int64_t handle = 0;
  if (!expect_argc(argc, 1, out_error, "destroy_window expects one window handle")
      || !read_int64_arg(args, argc, 0, &handle, out_error, "destroy_window expects an Int handle")) {
    return false;
  }
  if (find_resource(handle, ResourceKind::Window) == nullptr) {
    return fail(out_error, "destroy_window received an invalid window handle");
  }
  destroy_window_handle(handle);
  return succeed_unit(out_result);
}

bool ext_maximize_window(
    const MLGExtValue* args,
    uint32_t argc,
    MLGExtValue* out_result,
    MLGExtError* out_error) {
  std::int64_t handle = 0;
  if (!expect_argc(argc, 1, out_error, "maximize_window expects one window handle")
      || !read_int64_arg(args, argc, 0, &handle, out_error, "maximize_window expects an Int handle")) {
    return false;
  }
  ResourceEntry* window_entry = find_resource(handle, ResourceKind::Window);
  if (window_entry == nullptr) {
    return fail(out_error, "maximize_window received an invalid window handle");
  }
  if (!SDL_MaximizeWindow(window_entry->window)) {
    return fail_sdl(out_error);
  }
  return succeed_unit(out_result);
}

bool ext_create_renderer(
    const MLGExtValue* args,
    uint32_t argc,
    MLGExtValue* out_result,
    MLGExtError* out_error) {
  std::int64_t window_handle = 0;
  if (!ensure_initialized(out_error)
      || !expect_argc(argc, 1, out_error, "create_renderer expects one window handle")
      || !read_int64_arg(args, argc, 0, &window_handle, out_error, "create_renderer expects an Int handle")) {
    return false;
  }
  ResourceEntry* window_entry = find_resource(window_handle, ResourceKind::Window);
  if (window_entry == nullptr) {
    return fail(out_error, "create_renderer received an invalid window handle");
  }
  SDL_Renderer* renderer = SDL_CreateRenderer(window_entry->window, nullptr);
  if (renderer == nullptr) {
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
  if (!expect_argc(argc, 1, out_error, "destroy_renderer expects one renderer handle")
      || !read_int64_arg(args, argc, 0, &handle, out_error, "destroy_renderer expects an Int handle")) {
    return false;
  }
  if (find_resource(handle, ResourceKind::Renderer) == nullptr) {
    return fail(out_error, "destroy_renderer received an invalid renderer handle");
  }
  destroy_renderer_handle(handle);
  return succeed_unit(out_result);
}

bool ext_load_font(
    const MLGExtValue* args,
    uint32_t argc,
    MLGExtValue* out_result,
    MLGExtError* out_error) {
#if MULANG_VM_HAS_SDL_TTF
  std::string path;
  int size = 0;
  if (!ensure_initialized(out_error)
      || !expect_argc(argc, 2, out_error, "load_font expects path and size")
      || !read_string_arg(args, argc, 0, &path, out_error, "load_font expects a String path")
      || !read_int_in_range<int>(
             args,
             argc,
             1,
             &size,
             out_error,
             "load_font expects an Int size",
             "load_font size is out of range")) {
    return false;
  }
  if (size <= 0) {
    return fail(out_error, "load_font size must be positive");
  }
  TTF_Font* font = TTF_OpenFont(path.c_str(), static_cast<float>(size));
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
#if MULANG_VM_HAS_SDL_TTF
  std::int64_t handle = 0;
  if (!expect_argc(argc, 1, out_error, "destroy_font expects one font handle")
      || !read_int64_arg(args, argc, 0, &handle, out_error, "destroy_font expects an Int handle")) {
    return false;
  }
  if (find_resource(handle, ResourceKind::Font) == nullptr) {
    return fail(out_error, "destroy_font received an invalid font handle");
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

bool measure_ttf_text(
    const MLGExtValue* args,
    uint32_t argc,
    MLGExtValue* out_result,
    MLGExtError* out_error,
    bool return_width) {
#if MULANG_VM_HAS_SDL_TTF
  std::int64_t font_handle = 0;
  std::string text;
  if (!expect_argc(argc, 2, out_error, "measure_ttf_text expects font and text")
      || !read_int64_arg(args, argc, 0, &font_handle, out_error, "measure_ttf_text expects an Int font handle")
      || !read_string_arg(args, argc, 1, &text, out_error, "measure_ttf_text expects a String value")) {
    return false;
  }
  ResourceEntry* font_entry = find_resource(font_handle, ResourceKind::Font);
  if (font_entry == nullptr) {
    return fail(out_error, "measure_ttf_text received an invalid font handle");
  }
  int width = 0;
  int height = 0;
  if (!TTF_GetStringSize(font_entry->font, text.c_str(), text.size(), &width, &height)) {
    return fail_sdl(out_error);
  }
  return succeed_int64(out_result, static_cast<std::int64_t>(return_width ? width : height));
#else
  (void)args;
  (void)argc;
  (void)out_result;
  (void)return_width;
  return fail(out_error, "SDL_ttf support is not enabled");
#endif
}

bool ext_ttf_text_width(
    const MLGExtValue* args,
    uint32_t argc,
    MLGExtValue* out_result,
    MLGExtError* out_error) {
  return measure_ttf_text(args, argc, out_result, out_error, true);
}

bool ext_ttf_text_height(
    const MLGExtValue* args,
    uint32_t argc,
    MLGExtValue* out_result,
    MLGExtError* out_error) {
  return measure_ttf_text(args, argc, out_result, out_error, false);
}

bool ext_poll_event(
    const MLGExtValue* args,
    uint32_t argc,
    MLGExtValue* out_result,
    MLGExtError* out_error) {
  (void)args;
  if (!ensure_initialized(out_error)
      || !expect_argc(argc, 0, out_error, "poll_event expects no arguments")) {
    return false;
  }
  SDL_Event event;
  while (SDL_PollEvent(&event)) {
    update_last_event(event);
    if (g_last_event.kind != EventKind::None) {
      return succeed_int64(out_result, static_cast<std::int64_t>(g_last_event.kind));
    }
  }
  clear_last_event();
  return succeed_int64(out_result, static_cast<std::int64_t>(EventKind::None));
}

bool ext_wait_event(
    const MLGExtValue* args,
    uint32_t argc,
    MLGExtValue* out_result,
    MLGExtError* out_error) {
  (void)args;
  if (!ensure_initialized(out_error)
      || !expect_argc(argc, 0, out_error, "wait_event expects no arguments")) {
    return false;
  }

  SDL_Event event;
  while (SDL_WaitEvent(&event)) {
    update_last_event(event);
    if (g_last_event.kind != EventKind::None) {
      return succeed_int64(out_result, static_cast<std::int64_t>(g_last_event.kind));
    }
  }

  clear_last_event();
  return fail_sdl(out_error);
}

bool string_result(MLGExtValue* result, const std::string& value) {
  static std::string storage;
  storage = value;
  result->tag = MLG_EXT_STRING;
  result->as.string = {storage.data(), static_cast<uint32_t>(storage.size())};
  return true;
}

bool ext_set_system_cursor(
    const MLGExtValue* args,
    uint32_t argc,
    MLGExtValue* out_result,
    MLGExtError* out_error) {
  std::int64_t kind = 0;
  if (!expect_argc(argc, 1, out_error, "set_system_cursor expects one cursor kind")
      || !read_int64_arg(args, argc, 0, &kind, out_error, "set_system_cursor expects an Int kind")) {
    return false;
  }
  static SDL_Cursor* cache[16] = {};
  if (kind < 0 || 15 < kind) {
    return fail(out_error, "set_system_cursor received an unknown kind");
  }
  if (cache[kind] == nullptr) {
    static const SDL_SystemCursor table[16] = {
      SDL_SYSTEM_CURSOR_DEFAULT,
      SDL_SYSTEM_CURSOR_TEXT,
      SDL_SYSTEM_CURSOR_WAIT,
      SDL_SYSTEM_CURSOR_CROSSHAIR,
      SDL_SYSTEM_CURSOR_PROGRESS,
      SDL_SYSTEM_CURSOR_EW_RESIZE,
      SDL_SYSTEM_CURSOR_NS_RESIZE,
      SDL_SYSTEM_CURSOR_NWSE_RESIZE,
      SDL_SYSTEM_CURSOR_NESW_RESIZE,
      SDL_SYSTEM_CURSOR_MOVE,
      SDL_SYSTEM_CURSOR_NOT_ALLOWED,
      SDL_SYSTEM_CURSOR_POINTER,
      SDL_SYSTEM_CURSOR_WAIT,
      SDL_SYSTEM_CURSOR_WAIT,
      SDL_SYSTEM_CURSOR_WAIT,
      SDL_SYSTEM_CURSOR_WAIT,
    };
    cache[kind] = SDL_CreateSystemCursor(table[kind]);
    if (cache[kind] == nullptr) {
      return fail_sdl(out_error);
    }
  }
  SDL_SetCursor(cache[kind]);
  return succeed_unit(out_result);
}

bool ext_ticks(
    const MLGExtValue*,
    uint32_t argc,
    MLGExtValue* out_result,
    MLGExtError* out_error) {
  if (!expect_argc(argc, 0, out_error, "ticks expects no arguments")) {
    return false;
  }
  return succeed_int64(out_result, static_cast<std::int64_t>(SDL_GetTicks()));
}

bool ext_event_mods(
    const MLGExtValue*,
    uint32_t argc,
    MLGExtValue* out_result,
    MLGExtError* out_error) {
  if (!expect_argc(argc, 0, out_error, "event_mods expects no arguments")) {
    return false;
  }
  return succeed_int64(out_result, g_last_mods);
}

bool ext_event_text(
    const MLGExtValue*,
    uint32_t argc,
    MLGExtValue* out_result,
    MLGExtError* out_error) {
  if (!expect_argc(argc, 0, out_error, "event_text expects no arguments")) {
    return false;
  }
  return string_result(out_result, g_last_text);
}

bool ext_clipboard_text(
    const MLGExtValue*,
    uint32_t argc,
    MLGExtValue* out_result,
    MLGExtError* out_error) {
  if (!expect_argc(argc, 0, out_error, "clipboard_text expects no arguments")) {
    return false;
  }
  char* text = SDL_GetClipboardText();
  if (text == nullptr) {
    return string_result(out_result, "");
  }
  const bool ok = string_result(out_result, std::string(text));
  SDL_free(text);
  return ok;
}

bool ext_enable_blend(
    const MLGExtValue* args,
    uint32_t argc,
    MLGExtValue* out_result,
    MLGExtError* out_error) {
  std::int64_t renderer_handle = 0;
  if (!expect_argc(argc, 1, out_error, "enable_blend expects one renderer handle")
      || !read_int64_arg(args, argc, 0, &renderer_handle, out_error, "enable_blend expects an Int renderer handle")) {
    return false;
  }
  ResourceEntry* renderer_entry = find_resource(renderer_handle, ResourceKind::Renderer);
  if (renderer_entry == nullptr) {
    return fail(out_error, "enable_blend received an invalid renderer handle");
  }
  if (!SDL_SetRenderDrawBlendMode(renderer_entry->renderer, SDL_BLENDMODE_BLEND)) {
    return fail_sdl(out_error);
  }
  return succeed_unit(out_result);
}

bool ext_event_key(
    const MLGExtValue* args,
    uint32_t argc,
    MLGExtValue* out_result,
    MLGExtError* out_error) {
  (void)args;
  if (!expect_argc(argc, 0, out_error, "event_key expects no arguments")) {
    return false;
  }
  return succeed_int64(out_result, g_last_event.key);
}

bool ext_event_x(
    const MLGExtValue* args,
    uint32_t argc,
    MLGExtValue* out_result,
    MLGExtError* out_error) {
  (void)args;
  if (!expect_argc(argc, 0, out_error, "event_x expects no arguments")) {
    return false;
  }
  return succeed_int64(out_result, g_last_event.x);
}

bool ext_event_y(
    const MLGExtValue* args,
    uint32_t argc,
    MLGExtValue* out_result,
    MLGExtError* out_error) {
  (void)args;
  if (!expect_argc(argc, 0, out_error, "event_y expects no arguments")) {
    return false;
  }
  return succeed_int64(out_result, g_last_event.y);
}

bool ext_event_button(
    const MLGExtValue* args,
    uint32_t argc,
    MLGExtValue* out_result,
    MLGExtError* out_error) {
  (void)args;
  if (!expect_argc(argc, 0, out_error, "event_button expects no arguments")) {
    return false;
  }
  return succeed_int64(out_result, g_last_event.button);
}

bool ext_delay(
    const MLGExtValue* args,
    uint32_t argc,
    MLGExtValue* out_result,
    MLGExtError* out_error) {
  Uint32 delay_ms = 0;
  if (!expect_argc(argc, 1, out_error, "delay expects one argument")
      || !read_int_in_range<Uint32>(
             args,
             argc,
             0,
             &delay_ms,
             out_error,
             "delay expects an Int argument",
             "delay expects a non-negative Int within Uint32 range")) {
    return false;
  }
  SDL_Delay(delay_ms);
  return succeed_unit(out_result);
}

bool ext_set_draw_color(
    const MLGExtValue* args,
    uint32_t argc,
    MLGExtValue* out_result,
    MLGExtError* out_error) {
  std::int64_t renderer_handle = 0;
  Uint8 r = 0;
  Uint8 g = 0;
  Uint8 b = 0;
  Uint8 a = 0;
  if (!expect_argc(argc, 5, out_error, "set_draw_color expects renderer and RGBA components")
      || !read_int64_arg(args, argc, 0, &renderer_handle, out_error, "set_draw_color expects an Int renderer handle")
      || !read_u8_color_arg(args, argc, 1, &r, out_error)
      || !read_u8_color_arg(args, argc, 2, &g, out_error)
      || !read_u8_color_arg(args, argc, 3, &b, out_error)
      || !read_u8_color_arg(args, argc, 4, &a, out_error)) {
    return false;
  }
  ResourceEntry* renderer_entry = find_resource(renderer_handle, ResourceKind::Renderer);
  if (renderer_entry == nullptr) {
    return fail(out_error, "set_draw_color received an invalid renderer handle");
  }
  if (!SDL_SetRenderDrawColor(renderer_entry->renderer, r, g, b, a)) {
    return fail_sdl(out_error);
  }
  return succeed_unit(out_result);
}

bool ext_clear(
    const MLGExtValue* args,
    uint32_t argc,
    MLGExtValue* out_result,
    MLGExtError* out_error) {
  std::int64_t renderer_handle = 0;
  if (!expect_argc(argc, 1, out_error, "clear expects one renderer handle")
      || !read_int64_arg(args, argc, 0, &renderer_handle, out_error, "clear expects an Int renderer handle")) {
    return false;
  }
  ResourceEntry* renderer_entry = find_resource(renderer_handle, ResourceKind::Renderer);
  if (renderer_entry == nullptr) {
    return fail(out_error, "clear received an invalid renderer handle");
  }
  if (!SDL_RenderClear(renderer_entry->renderer)) {
    return fail_sdl(out_error);
  }
  return succeed_unit(out_result);
}

bool ext_fill_rect(
    const MLGExtValue* args,
    uint32_t argc,
    MLGExtValue* out_result,
    MLGExtError* out_error) {
  std::int64_t renderer_handle = 0;
  int x = 0;
  int y = 0;
  int w = 0;
  int h = 0;
  if (!expect_argc(argc, 5, out_error, "fill_rect expects renderer, x, y, w, h")
      || !read_int64_arg(args, argc, 0, &renderer_handle, out_error, "fill_rect expects an Int renderer handle")
      || !read_int_in_range<int>(args, argc, 1, &x, out_error, "fill_rect expects Int coordinates", "fill_rect x is out of range")
      || !read_int_in_range<int>(args, argc, 2, &y, out_error, "fill_rect expects Int coordinates", "fill_rect y is out of range")
      || !read_int_in_range<int>(args, argc, 3, &w, out_error, "fill_rect expects Int coordinates", "fill_rect width is out of range")
      || !read_int_in_range<int>(args, argc, 4, &h, out_error, "fill_rect expects Int coordinates", "fill_rect height is out of range")) {
    return false;
  }
  ResourceEntry* renderer_entry = find_resource(renderer_handle, ResourceKind::Renderer);
  if (renderer_entry == nullptr) {
    return fail(out_error, "fill_rect received an invalid renderer handle");
  }
  SDL_FRect rect;
  rect.x = static_cast<float>(x);
  rect.y = static_cast<float>(y);
  rect.w = static_cast<float>(w);
  rect.h = static_cast<float>(h);
  if (!SDL_RenderFillRect(renderer_entry->renderer, &rect)) {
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
  int x1 = 0;
  int y1 = 0;
  int x2 = 0;
  int y2 = 0;
  if (!expect_argc(argc, 5, out_error, "draw_line expects renderer, x1, y1, x2, y2")
      || !read_int64_arg(args, argc, 0, &renderer_handle, out_error, "draw_line expects an Int renderer handle")
      || !read_int_in_range<int>(args, argc, 1, &x1, out_error, "draw_line expects Int coordinates", "draw_line x1 is out of range")
      || !read_int_in_range<int>(args, argc, 2, &y1, out_error, "draw_line expects Int coordinates", "draw_line y1 is out of range")
      || !read_int_in_range<int>(args, argc, 3, &x2, out_error, "draw_line expects Int coordinates", "draw_line x2 is out of range")
      || !read_int_in_range<int>(args, argc, 4, &y2, out_error, "draw_line expects Int coordinates", "draw_line y2 is out of range")) {
    return false;
  }
  ResourceEntry* renderer_entry = find_resource(renderer_handle, ResourceKind::Renderer);
  if (renderer_entry == nullptr) {
    return fail(out_error, "draw_line received an invalid renderer handle");
  }
  if (!SDL_RenderLine(
          renderer_entry->renderer,
          static_cast<float>(x1),
          static_cast<float>(y1),
          static_cast<float>(x2),
          static_cast<float>(y2))) {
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
  int center_x = 0;
  int center_y = 0;
  int radius = 0;
  if (!expect_argc(argc, 4, out_error, "fill_circle expects renderer, x, y, radius")
      || !read_int64_arg(args, argc, 0, &renderer_handle, out_error, "fill_circle expects an Int renderer handle")
      || !read_int_in_range<int>(args, argc, 1, &center_x, out_error, "fill_circle expects Int coordinates", "fill_circle x is out of range")
      || !read_int_in_range<int>(args, argc, 2, &center_y, out_error, "fill_circle expects Int coordinates", "fill_circle y is out of range")
      || !read_int_in_range<int>(args, argc, 3, &radius, out_error, "fill_circle expects Int radius", "fill_circle radius is out of range")) {
    return false;
  }
  if (radius < 0) {
    return fail(out_error, "fill_circle expects a non-negative radius");
  }
  ResourceEntry* renderer_entry = find_resource(renderer_handle, ResourceKind::Renderer);
  if (renderer_entry == nullptr) {
    return fail(out_error, "fill_circle received an invalid renderer handle");
  }
  const double radius_squared = static_cast<double>(radius) * static_cast<double>(radius);
  for (int dy = -radius; dy <= radius; ++dy) {
    const double span_squared = radius_squared - static_cast<double>(dy) * static_cast<double>(dy);
    const int dx = static_cast<int>(std::floor(std::sqrt(std::max(0.0, span_squared))));
    if (!SDL_RenderLine(
            renderer_entry->renderer,
            static_cast<float>(center_x - dx),
            static_cast<float>(center_y + dy),
            static_cast<float>(center_x + dx),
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
  int center_x = 0;
  int center_y = 0;
  int radius = 0;
  int width = 0;
  if (!expect_argc(argc, 5, out_error, "draw_circle expects renderer, x, y, radius, width")
      || !read_int64_arg(args, argc, 0, &renderer_handle, out_error, "draw_circle expects an Int renderer handle")
      || !read_int_in_range<int>(args, argc, 1, &center_x, out_error, "draw_circle expects Int coordinates", "draw_circle x is out of range")
      || !read_int_in_range<int>(args, argc, 2, &center_y, out_error, "draw_circle expects Int coordinates", "draw_circle y is out of range")
      || !read_int_in_range<int>(args, argc, 3, &radius, out_error, "draw_circle expects Int radius", "draw_circle radius is out of range")
      || !read_int_in_range<int>(args, argc, 4, &width, out_error, "draw_circle expects Int width", "draw_circle width is out of range")) {
    return false;
  }
  if (radius < 0) {
    return fail(out_error, "draw_circle expects a non-negative radius");
  }
  if (width < 0) {
    return fail(out_error, "draw_circle expects a non-negative width");
  }
  ResourceEntry* renderer_entry = find_resource(renderer_handle, ResourceKind::Renderer);
  if (renderer_entry == nullptr) {
    return fail(out_error, "draw_circle received an invalid renderer handle");
  }
  if (width == 0 || width >= radius) {
    const double radius_squared = static_cast<double>(radius) * static_cast<double>(radius);
    for (int dy = -radius; dy <= radius; ++dy) {
      const double span_squared = radius_squared - static_cast<double>(dy) * static_cast<double>(dy);
      const int dx = static_cast<int>(std::floor(std::sqrt(std::max(0.0, span_squared))));
      if (!SDL_RenderLine(
              renderer_entry->renderer,
              static_cast<float>(center_x - dx),
              static_cast<float>(center_y + dy),
              static_cast<float>(center_x + dx),
              static_cast<float>(center_y + dy))) {
        return fail_sdl(out_error);
      }
    }
    return succeed_unit(out_result);
  }

  const int inner_radius = radius - width;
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
    if (!SDL_RenderLine(
            renderer_entry->renderer,
            static_cast<float>(center_x - outer_dx),
            static_cast<float>(center_y + dy),
            static_cast<float>(center_x - inner_dx - 1),
            static_cast<float>(center_y + dy))) {
      return fail_sdl(out_error);
    }
    if (!SDL_RenderLine(
            renderer_entry->renderer,
            static_cast<float>(center_x + inner_dx + 1),
            static_cast<float>(center_y + dy),
            static_cast<float>(center_x + outer_dx),
            static_cast<float>(center_y + dy))) {
      return fail_sdl(out_error);
    }
  }
  return succeed_unit(out_result);
}

bool ext_present(
    const MLGExtValue* args,
    uint32_t argc,
    MLGExtValue* out_result,
    MLGExtError* out_error) {
  std::int64_t renderer_handle = 0;
  if (!expect_argc(argc, 1, out_error, "present expects one renderer handle")
      || !read_int64_arg(args, argc, 0, &renderer_handle, out_error, "present expects an Int renderer handle")) {
    return false;
  }
  ResourceEntry* renderer_entry = find_resource(renderer_handle, ResourceKind::Renderer);
  if (renderer_entry == nullptr) {
    return fail(out_error, "present received an invalid renderer handle");
  }
  if (!SDL_RenderPresent(renderer_entry->renderer)) {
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
  int x = 0;
  int y = 0;
  int w = 0;
  int h = 0;
  if (!expect_argc(argc, 5, out_error, "set_clip_rect expects renderer, x, y, w, h")
      || !read_int64_arg(args, argc, 0, &renderer_handle, out_error, "set_clip_rect expects an Int renderer handle")
      || !read_int_in_range<int>(args, argc, 1, &x, out_error, "set_clip_rect expects Int coordinates", "set_clip_rect x is out of range")
      || !read_int_in_range<int>(args, argc, 2, &y, out_error, "set_clip_rect expects Int coordinates", "set_clip_rect y is out of range")
      || !read_int_in_range<int>(args, argc, 3, &w, out_error, "set_clip_rect expects Int dimensions", "set_clip_rect w is out of range")
      || !read_int_in_range<int>(args, argc, 4, &h, out_error, "set_clip_rect expects Int dimensions", "set_clip_rect h is out of range")) {
    return false;
  }
  ResourceEntry* renderer_entry = find_resource(renderer_handle, ResourceKind::Renderer);
  if (renderer_entry == nullptr) {
    return fail(out_error, "set_clip_rect received an invalid renderer handle");
  }
  SDL_Rect rect;
  rect.x = x;
  rect.y = y;
  rect.w = w;
  rect.h = h;
  if (!SDL_SetRenderClipRect(renderer_entry->renderer, &rect)) {
    return fail_sdl(out_error);
  }
  return succeed_unit(out_result);
}

bool ext_clear_clip_rect(
    const MLGExtValue* args,
    uint32_t argc,
    MLGExtValue* out_result,
    MLGExtError* out_error) {
  std::int64_t renderer_handle = 0;
  if (!expect_argc(argc, 1, out_error, "clear_clip_rect expects one renderer handle")
      || !read_int64_arg(args, argc, 0, &renderer_handle, out_error, "clear_clip_rect expects an Int renderer handle")) {
    return false;
  }
  ResourceEntry* renderer_entry = find_resource(renderer_handle, ResourceKind::Renderer);
  if (renderer_entry == nullptr) {
    return fail(out_error, "clear_clip_rect received an invalid renderer handle");
  }
  if (!SDL_SetRenderClipRect(renderer_entry->renderer, nullptr)) {
    return fail_sdl(out_error);
  }
  return succeed_unit(out_result);
}

bool ext_draw_text(
    const MLGExtValue* args,
    uint32_t argc,
    MLGExtValue* out_result,
    MLGExtError* out_error) {
  std::int64_t renderer_handle = 0;
  int x = 0;
  int y = 0;
  int scale = 0;
  std::string text;
  if (!expect_argc(argc, 5, out_error, "draw_text expects renderer, x, y, scale, text")
      || !read_int64_arg(args, argc, 0, &renderer_handle, out_error, "draw_text expects an Int renderer handle")
      || !read_int_in_range<int>(
             args,
             argc,
             1,
             &x,
             out_error,
             "draw_text expects Int coordinates",
             "draw_text x is out of range")
      || !read_int_in_range<int>(
             args,
             argc,
             2,
             &y,
             out_error,
             "draw_text expects Int coordinates",
             "draw_text y is out of range")
      || !read_int_in_range<int>(
             args,
             argc,
             3,
             &scale,
             out_error,
             "draw_text expects Int scale",
             "draw_text scale is out of range")
      || !read_string_arg(args, argc, 4, &text, out_error, "draw_text expects a String value")) {
    return false;
  }
  if (scale < 1) {
    return fail(out_error, "draw_text scale must be positive");
  }
  ResourceEntry* renderer_entry = find_resource(renderer_handle, ResourceKind::Renderer);
  if (renderer_entry == nullptr) {
    return fail(out_error, "draw_text received an invalid renderer handle");
  }

  int cursor_x = x;
  int cursor_y = y;
  for (char ch : text) {
    if (ch == '\n') {
      cursor_x = x;
      cursor_y += 8 * scale;
      continue;
    }
    const std::array<std::uint8_t, 7> rows = glyph_rows(ch);
    for (int row = 0; row < 7; ++row) {
      for (int col = 0; col < 5; ++col) {
        if ((rows[static_cast<std::size_t>(row)] & (1u << (4 - col))) == 0) {
          continue;
        }
        SDL_FRect rect;
        rect.x = static_cast<float>(cursor_x + col * scale);
        rect.y = static_cast<float>(cursor_y + row * scale);
        rect.w = static_cast<float>(scale);
        rect.h = static_cast<float>(scale);
        if (!SDL_RenderFillRect(renderer_entry->renderer, &rect)) {
          return fail_sdl(out_error);
        }
      }
    }
    cursor_x += 6 * scale;
  }
  return succeed_unit(out_result);
}

bool ext_draw_ttf_text(
    const MLGExtValue* args,
    uint32_t argc,
    MLGExtValue* out_result,
    MLGExtError* out_error) {
#if MULANG_VM_HAS_SDL_TTF
  std::int64_t renderer_handle = 0;
  std::int64_t font_handle = 0;
  int x = 0;
  int y = 0;
  std::string text;
  if (!expect_argc(argc, 5, out_error, "draw_ttf_text expects renderer, font, x, y, text")
      || !read_int64_arg(args, argc, 0, &renderer_handle, out_error, "draw_ttf_text expects an Int renderer handle")
      || !read_int64_arg(args, argc, 1, &font_handle, out_error, "draw_ttf_text expects an Int font handle")
      || !read_int_in_range<int>(
             args,
             argc,
             2,
             &x,
             out_error,
             "draw_ttf_text expects Int coordinates",
             "draw_ttf_text x is out of range")
      || !read_int_in_range<int>(
             args,
             argc,
             3,
             &y,
             out_error,
             "draw_ttf_text expects Int coordinates",
             "draw_ttf_text y is out of range")
      || !read_string_arg(args, argc, 4, &text, out_error, "draw_ttf_text expects a String value")) {
    return false;
  }

  ResourceEntry* renderer_entry = find_resource(renderer_handle, ResourceKind::Renderer);
  if (renderer_entry == nullptr) {
    return fail(out_error, "draw_ttf_text received an invalid renderer handle");
  }
  ResourceEntry* font_entry = find_resource(font_handle, ResourceKind::Font);
  if (font_entry == nullptr) {
    return fail(out_error, "draw_ttf_text received an invalid font handle");
  }

  Uint8 r = 0;
  Uint8 g = 0;
  Uint8 b = 0;
  Uint8 a = 0;
  if (!SDL_GetRenderDrawColor(renderer_entry->renderer, &r, &g, &b, &a)) {
    return fail_sdl(out_error);
  }

  SDL_Color color{r, g, b, a};
  SDL_Surface* surface = TTF_RenderText_Blended(font_entry->font, text.c_str(), text.size(), color);
  if (surface == nullptr) {
    return fail_sdl(out_error);
  }

  SDL_Texture* texture = SDL_CreateTextureFromSurface(renderer_entry->renderer, surface);
  if (texture == nullptr) {
    SDL_DestroySurface(surface);
    return fail_sdl(out_error);
  }

  SDL_FRect dst;
  dst.x = static_cast<float>(x);
  dst.y = static_cast<float>(y);
  dst.w = static_cast<float>(surface->w);
  dst.h = static_cast<float>(surface->h);
  SDL_DestroySurface(surface);

  const bool copied = SDL_RenderTexture(renderer_entry->renderer, texture, nullptr, &dst);
  SDL_DestroyTexture(texture);
  if (!copied) {
    return fail_sdl(out_error);
  }
  return succeed_unit(out_result);
#else
  (void)args;
  (void)argc;
  (void)out_result;
  return fail(out_error, "SDL_ttf support is not enabled");
#endif
}

bool ext_create_ttf_text_texture(
    const MLGExtValue* args,
    uint32_t argc,
    MLGExtValue* out_result,
    MLGExtError* out_error) {
#if MULANG_VM_HAS_SDL_TTF
  std::int64_t renderer_handle = 0;
  std::int64_t font_handle = 0;
  Uint8 r = 0;
  Uint8 g = 0;
  Uint8 b = 0;
  Uint8 a = 0;
  std::string text;
  if (!expect_argc(argc, 7, out_error, "create_ttf_text_texture expects renderer, font, r, g, b, a, text")
      || !read_int64_arg(args, argc, 0, &renderer_handle, out_error, "create_ttf_text_texture expects an Int renderer handle")
      || !read_int64_arg(args, argc, 1, &font_handle, out_error, "create_ttf_text_texture expects an Int font handle")
      || !read_u8_color_arg(args, argc, 2, &r, out_error)
      || !read_u8_color_arg(args, argc, 3, &g, out_error)
      || !read_u8_color_arg(args, argc, 4, &b, out_error)
      || !read_u8_color_arg(args, argc, 5, &a, out_error)
      || !read_string_arg(args, argc, 6, &text, out_error, "create_ttf_text_texture expects a String value")) {
    return false;
  }

  ResourceEntry* renderer_entry = find_resource(renderer_handle, ResourceKind::Renderer);
  if (renderer_entry == nullptr) {
    return fail(out_error, "create_ttf_text_texture received an invalid renderer handle");
  }
  ResourceEntry* font_entry = find_resource(font_handle, ResourceKind::Font);
  if (font_entry == nullptr) {
    return fail(out_error, "create_ttf_text_texture received an invalid font handle");
  }

  SDL_Color color{r, g, b, a};
  SDL_Surface* surface = TTF_RenderText_Blended(font_entry->font, text.c_str(), text.size(), color);
  if (surface == nullptr) {
    return fail_sdl(out_error);
  }

  const int width = surface->w;
  const int height = surface->h;
  SDL_Texture* texture = SDL_CreateTextureFromSurface(renderer_entry->renderer, surface);
  SDL_DestroySurface(surface);
  if (texture == nullptr) {
    return fail_sdl(out_error);
  }

  return succeed_int64(out_result, register_texture(texture, renderer_handle, width, height));
#else
  (void)args;
  (void)argc;
  (void)out_result;
  return fail(out_error, "SDL_ttf support is not enabled");
#endif
}

bool ext_destroy_texture(
    const MLGExtValue* args,
    uint32_t argc,
    MLGExtValue* out_result,
    MLGExtError* out_error) {
  std::int64_t handle = 0;
  if (!expect_argc(argc, 1, out_error, "destroy_texture expects one texture handle")
      || !read_int64_arg(args, argc, 0, &handle, out_error, "destroy_texture expects an Int handle")) {
    return false;
  }
  if (find_resource(handle, ResourceKind::Texture) == nullptr) {
    return fail(out_error, "destroy_texture received an invalid texture handle");
  }
  destroy_texture_handle(handle);
  return succeed_unit(out_result);
}

bool ext_create_target_texture(
    const MLGExtValue* args,
    uint32_t argc,
    MLGExtValue* out_result,
    MLGExtError* out_error) {
  std::int64_t renderer_handle = 0;
  int width = 0;
  int height = 0;
  if (!expect_argc(argc, 3, out_error, "create_target_texture expects renderer, width, height")
      || !read_int64_arg(args, argc, 0, &renderer_handle, out_error, "create_target_texture expects an Int renderer handle")
      || !read_int_in_range<int>(
             args,
             argc,
             1,
             &width,
             out_error,
             "create_target_texture expects Int dimensions",
             "create_target_texture width is out of range")
      || !read_int_in_range<int>(
             args,
             argc,
             2,
             &height,
             out_error,
             "create_target_texture expects Int dimensions",
             "create_target_texture height is out of range")) {
    return false;
  }
  if (width <= 0 || height <= 0) {
    return fail(out_error, "create_target_texture expects positive width and height");
  }

  ResourceEntry* renderer_entry = find_resource(renderer_handle, ResourceKind::Renderer);
  if (renderer_entry == nullptr) {
    return fail(out_error, "create_target_texture received an invalid renderer handle");
  }

  SDL_Texture* texture = SDL_CreateTexture(
      renderer_entry->renderer,
      SDL_PIXELFORMAT_RGBA8888,
      SDL_TEXTUREACCESS_TARGET,
      width,
      height);
  if (texture == nullptr) {
    return fail_sdl(out_error);
  }
  if (!SDL_SetTextureBlendMode(texture, SDL_BLENDMODE_BLEND)) {
    SDL_DestroyTexture(texture);
    return fail_sdl(out_error);
  }
  return succeed_int64(out_result, register_texture(texture, renderer_handle, width, height));
}

bool ext_set_texture_target(
    const MLGExtValue* args,
    uint32_t argc,
    MLGExtValue* out_result,
    MLGExtError* out_error) {
  std::int64_t renderer_handle = 0;
  std::int64_t texture_handle = 0;
  if (!expect_argc(argc, 2, out_error, "set_texture_target expects renderer and texture")
      || !read_int64_arg(args, argc, 0, &renderer_handle, out_error, "set_texture_target expects an Int renderer handle")
      || !read_int64_arg(args, argc, 1, &texture_handle, out_error, "set_texture_target expects an Int texture handle")) {
    return false;
  }

  ResourceEntry* renderer_entry = find_resource(renderer_handle, ResourceKind::Renderer);
  if (renderer_entry == nullptr) {
    return fail(out_error, "set_texture_target received an invalid renderer handle");
  }
  ResourceEntry* texture_entry = find_resource(texture_handle, ResourceKind::Texture);
  if (texture_entry == nullptr) {
    return fail(out_error, "set_texture_target received an invalid texture handle");
  }
  if (texture_entry->renderer_handle != renderer_handle) {
    return fail(out_error, "set_texture_target received a texture for a different renderer");
  }
  if (!SDL_SetRenderTarget(renderer_entry->renderer, texture_entry->texture)) {
    return fail_sdl(out_error);
  }
  return succeed_unit(out_result);
}

bool ext_reset_render_target(
    const MLGExtValue* args,
    uint32_t argc,
    MLGExtValue* out_result,
    MLGExtError* out_error) {
  std::int64_t renderer_handle = 0;
  if (!expect_argc(argc, 1, out_error, "reset_render_target expects one renderer handle")
      || !read_int64_arg(args, argc, 0, &renderer_handle, out_error, "reset_render_target expects an Int renderer handle")) {
    return false;
  }

  ResourceEntry* renderer_entry = find_resource(renderer_handle, ResourceKind::Renderer);
  if (renderer_entry == nullptr) {
    return fail(out_error, "reset_render_target received an invalid renderer handle");
  }
  if (!SDL_SetRenderTarget(renderer_entry->renderer, nullptr)) {
    return fail_sdl(out_error);
  }
  return succeed_unit(out_result);
}

bool ext_draw_texture(
    const MLGExtValue* args,
    uint32_t argc,
    MLGExtValue* out_result,
    MLGExtError* out_error) {
  std::int64_t renderer_handle = 0;
  std::int64_t texture_handle = 0;
  int x = 0;
  int y = 0;
  int width = 0;
  int height = 0;
  if (!expect_argc(argc, 6, out_error, "draw_texture expects renderer, texture, x, y, width, height")
      || !read_int64_arg(args, argc, 0, &renderer_handle, out_error, "draw_texture expects an Int renderer handle")
      || !read_int64_arg(args, argc, 1, &texture_handle, out_error, "draw_texture expects an Int texture handle")
      || !read_int_in_range<int>(
             args,
             argc,
             2,
             &x,
             out_error,
             "draw_texture expects Int coordinates",
             "draw_texture x is out of range")
      || !read_int_in_range<int>(
             args,
             argc,
             3,
             &y,
             out_error,
             "draw_texture expects Int coordinates",
             "draw_texture y is out of range")
      || !read_int_in_range<int>(
             args,
             argc,
             4,
             &width,
             out_error,
             "draw_texture expects Int dimensions",
             "draw_texture width is out of range")
      || !read_int_in_range<int>(
             args,
             argc,
             5,
             &height,
             out_error,
             "draw_texture expects Int dimensions",
             "draw_texture height is out of range")) {
    return false;
  }
  if (width <= 0 || height <= 0) {
    return fail(out_error, "draw_texture expects positive width and height");
  }

  ResourceEntry* renderer_entry = find_resource(renderer_handle, ResourceKind::Renderer);
  if (renderer_entry == nullptr) {
    return fail(out_error, "draw_texture received an invalid renderer handle");
  }
  ResourceEntry* texture_entry = find_resource(texture_handle, ResourceKind::Texture);
  if (texture_entry == nullptr) {
    return fail(out_error, "draw_texture received an invalid texture handle");
  }
  if (texture_entry->renderer_handle != renderer_handle) {
    return fail(out_error, "draw_texture received a texture for a different renderer");
  }

  SDL_FRect dst;
  dst.x = static_cast<float>(x);
  dst.y = static_cast<float>(y);
  dst.w = static_cast<float>(width);
  dst.h = static_cast<float>(height);
  if (!SDL_RenderTexture(renderer_entry->renderer, texture_entry->texture, nullptr, &dst)) {
    return fail_sdl(out_error);
  }
  return succeed_unit(out_result);
}

bool ext_present_rgbx_frame(
    const MLGExtValue* args,
    uint32_t argc,
    MLGExtValue* out_result,
    MLGExtError* out_error) {
  std::int64_t renderer_handle = 0;
  int width = 0;
  int height = 0;
  int scale = 0;
  std::string pixels;
  if (!expect_argc(argc, 5, out_error, "present_rgbx_frame expects renderer, width, height, scale, pixels")
      || !read_int64_arg(args, argc, 0, &renderer_handle, out_error, "present_rgbx_frame expects an Int renderer handle")
      || !read_int_in_range<int>(
             args,
             argc,
             1,
             &width,
             out_error,
             "present_rgbx_frame expects Int dimensions",
             "present_rgbx_frame width is out of range")
      || !read_int_in_range<int>(
             args,
             argc,
             2,
             &height,
             out_error,
             "present_rgbx_frame expects Int dimensions",
             "present_rgbx_frame height is out of range")
      || !read_int_in_range<int>(
             args,
             argc,
             3,
             &scale,
             out_error,
             "present_rgbx_frame expects Int scale",
             "present_rgbx_frame scale is out of range")
      || !read_string_arg(args, argc, 4, &pixels, out_error, "present_rgbx_frame expects a String pixel buffer")) {
    return false;
  }
  if (width <= 0 || height <= 0 || scale <= 0) {
    return fail(out_error, "present_rgbx_frame expects positive width, height, and scale");
  }
  const std::uint64_t expected_size =
      static_cast<std::uint64_t>(width) * static_cast<std::uint64_t>(height) * 4u;
  if (expected_size > std::numeric_limits<std::uint32_t>::max()) {
    return fail(out_error, "present_rgbx_frame pixel buffer is too large");
  }
  if (pixels.size() != static_cast<std::size_t>(expected_size)) {
    return fail(out_error, "present_rgbx_frame pixel buffer size mismatch");
  }

  ResourceEntry* renderer_entry = find_resource(renderer_handle, ResourceKind::Renderer);
  if (renderer_entry == nullptr) {
    return fail(out_error, "present_rgbx_frame received an invalid renderer handle");
  }

  SDL_Texture* texture = SDL_CreateTexture(
      renderer_entry->renderer,
      SDL_PIXELFORMAT_XRGB8888,
      SDL_TEXTUREACCESS_STATIC,
      width,
      height);
  if (texture == nullptr) {
    return fail_sdl(out_error);
  }

  const bool updated = SDL_UpdateTexture(texture, nullptr, pixels.data(), width * 4);
  if (!updated) {
    SDL_DestroyTexture(texture);
    return fail_sdl(out_error);
  }

  SDL_FRect dst;
  dst.x = 0.0f;
  dst.y = 0.0f;
  dst.w = static_cast<float>(width * scale);
  dst.h = static_cast<float>(height * scale);
  const bool copied = SDL_RenderTexture(renderer_entry->renderer, texture, nullptr, &dst);
  SDL_DestroyTexture(texture);
  if (!copied) {
    return fail_sdl(out_error);
  }
  if (!SDL_RenderPresent(renderer_entry->renderer)) {
    return fail_sdl(out_error);
  }
  return succeed_unit(out_result);
}

bool ext_save_screenshot(
    const MLGExtValue* args,
    uint32_t argc,
    MLGExtValue* out_result,
    MLGExtError* out_error) {
  std::int64_t renderer_handle = 0;
  std::string path;
  if (!expect_argc(argc, 2, out_error, "save_screenshot expects renderer and path")
      || !read_int64_arg(args, argc, 0, &renderer_handle, out_error, "save_screenshot expects an Int renderer handle")
      || !read_string_arg(args, argc, 1, &path, out_error, "save_screenshot expects a String path")) {
    return false;
  }
  ResourceEntry* renderer_entry = find_resource(renderer_handle, ResourceKind::Renderer);
  if (renderer_entry == nullptr) {
    return fail(out_error, "save_screenshot received an invalid renderer handle");
  }
  SDL_Surface* surface = SDL_RenderReadPixels(renderer_entry->renderer, nullptr);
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

MLGExtFunctionDecl kFunctions[] = {
    { "init", 0, MLG_EXT_UNIT, nullptr, ext_init, "Initialize SDL video support" },
    { "shutdown", 0, MLG_EXT_UNIT, nullptr, ext_shutdown, "Shut SDL down and release all UI resources" },
    { "create_window_raw", 3, MLG_EXT_I64, kWindowCreateArgs, ext_create_window, "Create a window and return its raw handle" },
    { "destroy_window_raw", 1, MLG_EXT_UNIT, kHandleArg, ext_destroy_window, "Destroy a raw window handle" },
    { "maximize_window_raw", 1, MLG_EXT_UNIT, kHandleArg, ext_maximize_window, "Maximize a raw window handle" },
    { "create_renderer_raw", 1, MLG_EXT_I64, kRendererCreateArgs, ext_create_renderer, "Create a renderer for a raw window handle" },
    { "destroy_renderer_raw", 1, MLG_EXT_UNIT, kHandleArg, ext_destroy_renderer, "Destroy a raw renderer handle" },
    { "load_font_raw", 2, MLG_EXT_I64, kFontCreateArgs, ext_load_font, "Load a TrueType font and return its raw handle" },
    { "destroy_font_raw", 1, MLG_EXT_UNIT, kHandleArg, ext_destroy_font, "Destroy a raw font handle" },
    { "ttf_text_width_raw", 2, MLG_EXT_I64, kMeasureTtfTextArgs, ext_ttf_text_width, "Measure TrueType text width" },
    { "ttf_text_height_raw", 2, MLG_EXT_I64, kMeasureTtfTextArgs, ext_ttf_text_height, "Measure TrueType text height" },
    { "poll_event_raw", 0, MLG_EXT_I64, nullptr, ext_poll_event, "Poll one SDL event and return its normalized kind" },
    { "wait_event_raw", 0, MLG_EXT_I64, nullptr, ext_wait_event, "Wait for one SDL event and return its normalized kind" },
    { "event_key_raw", 0, MLG_EXT_I64, nullptr, ext_event_key, "Return the key code from the last polled event" },
    { "event_mods_raw", 0, MLG_EXT_I64, nullptr, ext_event_mods, "Modifier mask of the last key event" },
    { "ticks_raw", 0, MLG_EXT_I64, nullptr, ext_ticks, "Milliseconds since SDL initialization" },
    { "set_system_cursor_raw", 1, MLG_EXT_UNIT, kIntArg, ext_set_system_cursor, "Switch to a system cursor shape" },
    { "event_text_raw", 0, MLG_EXT_STRING, nullptr, ext_event_text, "Return the UTF-8 text payload of the last text-input event" },
    { "clipboard_text_raw", 0, MLG_EXT_STRING, nullptr, ext_clipboard_text, "Return the current clipboard text" },
    { "enable_blend_raw", 1, MLG_EXT_UNIT, kHandleArg, ext_enable_blend, "Enable alpha blending for draw colors" },
    { "event_x_raw", 0, MLG_EXT_I64, nullptr, ext_event_x, "Return the X coordinate from the last polled event" },
    { "event_y_raw", 0, MLG_EXT_I64, nullptr, ext_event_y, "Return the Y coordinate from the last polled event" },
    { "event_button_raw", 0, MLG_EXT_I64, nullptr, ext_event_button, "Return the mouse button from the last polled event" },
    { "delay", 1, MLG_EXT_UNIT, kIntArg, ext_delay, "Sleep for a number of milliseconds" },
    { "set_draw_color_raw", 5, MLG_EXT_UNIT, kDrawColorArgs, ext_set_draw_color, "Set the current renderer draw color" },
    { "clear_raw", 1, MLG_EXT_UNIT, kHandleArg, ext_clear, "Clear the current render target" },
    { "draw_line_raw", 5, MLG_EXT_UNIT, kDrawLineArgs, ext_draw_line, "Draw a line on the current render target" },
    { "draw_circle_raw", 5, MLG_EXT_UNIT, kDrawCircleArgs, ext_draw_circle, "Draw a circle on the current render target" },
    { "fill_rect_raw", 5, MLG_EXT_UNIT, kFillRectArgs, ext_fill_rect, "Fill a rectangle on the current render target" },
    { "fill_circle_raw", 4, MLG_EXT_UNIT, kFillCircleArgs, ext_fill_circle, "Fill a circle on the current render target" },
    { "draw_text_raw", 5, MLG_EXT_UNIT, kDrawTextArgs, ext_draw_text, "Draw bitmap text on the current render target" },
    { "draw_ttf_text_raw", 5, MLG_EXT_UNIT, kDrawTtfTextArgs, ext_draw_ttf_text, "Draw TrueType text on the current render target" },
    { "create_ttf_text_texture_raw", 7, MLG_EXT_I64, kCreateTtfTextTextureArgs, ext_create_ttf_text_texture, "Create a cached texture from TrueType text" },
    { "create_target_texture_raw", 3, MLG_EXT_I64, kCreateTargetTextureArgs, ext_create_target_texture, "Create an offscreen render target texture" },
    { "destroy_texture_raw", 1, MLG_EXT_UNIT, kHandleArg, ext_destroy_texture, "Destroy a raw texture handle" },
    { "set_texture_target_raw", 2, MLG_EXT_UNIT, kRendererTextureArgs, ext_set_texture_target, "Set a texture as the current renderer target" },
    { "reset_render_target_raw", 1, MLG_EXT_UNIT, kHandleArg, ext_reset_render_target, "Restore the renderer backbuffer as the current target" },
    { "draw_texture_raw", 6, MLG_EXT_UNIT, kDrawTextureArgs, ext_draw_texture, "Draw a texture on the current render target" },
    { "present_rgbx_frame_raw", 5, MLG_EXT_UNIT, kPresentRgbxFrameArgs, ext_present_rgbx_frame, "Submit and present an XRGB8888 frame buffer" },
    { "present_raw", 1, MLG_EXT_UNIT, kHandleArg, ext_present, "Present the renderer backbuffer" },
    { "set_clip_rect_raw", 5, MLG_EXT_UNIT, kFillRectArgs, ext_set_clip_rect, "Restrict rendering to a rectangle" },
    { "clear_clip_rect_raw", 1, MLG_EXT_UNIT, kHandleArg, ext_clear_clip_rect, "Remove the rendering clip rectangle" },
    { "save_screenshot_raw", 2, MLG_EXT_UNIT, kSaveScreenshotArgs, ext_save_screenshot, "Save the current backbuffer to a PNG file" },
};

MLGExtModule kModule = {
    MLG_EXT_ABI_VERSION,
    "ui.sdl",
    kFunctions,
    sizeof(kFunctions) / sizeof(kFunctions[0]),
};

}  // namespace

extern "C" const MLGExtModule* mulang_ext_init_v1(void) {
  return &kModule;
}
