// mugl: offscreen EGL/GLES renderer for mugame games.
//
// Compiles GLSL shaders passed from Mulang source, renders a fullscreen
// triangle into a headless pbuffer and reads pixels back into a caller-owned
// F32 Tensor. The context prefers a hardware EGLDevice (EGL_EXT_device_drm)
// and falls back to software devices or the default display, so it works
// without a window system. Presentation stays in mugame: the game uploads the
// returned pixels into a streaming SDL texture.
#include "mulang_vm/external_abi.h"
#include "mulang_tensor/backend.h"

#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES3/gl3.h>

#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>
#include <unordered_map>
#include <vector>

#ifndef EGL_OPENGL_ES3_BIT
#define EGL_OPENGL_ES3_BIT 0x0040
#endif
#ifndef EGL_PLATFORM_DEVICE_EXT
#define EGL_PLATFORM_DEVICE_EXT 0x313F
#endif
#ifndef EGL_DRM_DEVICE_FILE_EXT
#define EGL_DRM_DEVICE_FILE_EXT 0x3233
#endif

// Older eglext.h builds may lack the EGL_EXT_device_query typedefs.
typedef void *MuglEGLDeviceEXT_;
typedef EGLBoolean (*MuglQueryDevicesFn_)(EGLint, MuglEGLDeviceEXT_ *, EGLint *);
typedef const char *(*MuglQueryDeviceStringFn_)(MuglEGLDeviceEXT_, EGLint);
typedef EGLDisplay (*MuglGetPlatformDisplayFn_)(EGLenum, void *, const EGLint *);

namespace {

bool fail(MLGExtError* out_error, const char* message) {
  if (out_error != nullptr) {
    out_error->message = message;
  }
  return false;
}

bool succeed_unit(MLGExtValue* out_result) {
  if (out_result != nullptr) {
    out_result->tag = MLG_EXT_UNIT;
  }
  return true;
}

std::string g_log;      // stable storage for shader/driver messages
std::string g_info;     // stable storage for renderer info

struct GlState {
  EGLDisplay display = EGL_NO_DISPLAY;
  EGLContext context = EGL_NO_CONTEXT;
  EGLSurface surface = EGL_NO_SURFACE;
  bool initialized = false;
  int width = 0;
  int height = 0;
  GLuint current_program = 0;
  std::vector<unsigned char> staging;
  std::unordered_map<std::int64_t, GLuint> programs;
  std::int64_t next_program = 1;
};

GlState g_state;

bool fail_gl(MLGExtError* out_error, const char* what) {
  g_log = std::string(what) + " (egl error 0x" + std::to_string(eglGetError()) + ")";
  if (out_error != nullptr) {
    out_error->message = g_log.c_str();
  }
  return false;
}

// Row-major contiguous storage check for a borrowed view.
bool view_contiguous(const MLGTensorView* view) {
  std::int64_t expected = 1;
  for (std::uint32_t i = view->rank; i-- > 0;) {
    if (view->strides[i] != expected) {
      return false;
    }
    expected *= view->dims[i];
  }
  return true;
}

std::int64_t view_elements(const MLGTensorView* view) {
  std::int64_t total = 1;
  for (std::uint32_t i = 0; i < view->rank; ++i) {
    total *= view->dims[i];
  }
  return total;
}

EGLDisplay open_device_display() {
  MuglQueryDevicesFn_ query_devices =
      (MuglQueryDevicesFn_)eglGetProcAddress("eglQueryDevicesEXT");
  MuglGetPlatformDisplayFn_ get_platform_display =
      (MuglGetPlatformDisplayFn_)eglGetProcAddress("eglGetPlatformDisplayEXT");
  MuglQueryDeviceStringFn_ query_device_string =
      (MuglQueryDeviceStringFn_)eglGetProcAddress("eglQueryDeviceStringEXT");
  if (query_devices == nullptr || get_platform_display == nullptr) {
    return EGL_NO_DISPLAY;
  }
  MuglEGLDeviceEXT_ devices[8];
  EGLint count = 0;
  if (!query_devices(8, devices, &count) || count <= 0) {
    return EGL_NO_DISPLAY;
  }
  // Hardware EGLDevices first, software (EGL_MESA_device_software) as fallback.
  for (int pass = 0; pass < 2; ++pass) {
    const bool want_software = pass == 1;
    for (int i = 0; i < count; ++i) {
      const char* extensions = query_device_string != nullptr
          ? query_device_string(devices[i], EGL_EXTENSIONS)
          : nullptr;
      const bool software = extensions != nullptr &&
          std::strstr(extensions, "EGL_MESA_device_software") != nullptr;
      if (software != want_software) {
        continue;
      }
      EGLDisplay candidate = get_platform_display(EGL_PLATFORM_DEVICE_EXT, devices[i], nullptr);
      if (candidate == EGL_NO_DISPLAY) {
        continue;
      }
      if (!eglInitialize(candidate, nullptr, nullptr)) {
        eglTerminate(candidate);
        continue;
      }
      return candidate;
    }
  }
  return EGL_NO_DISPLAY;
}

bool ext_init(const MLGExtValue* args, std::uint32_t argc, MLGExtValue* out_result, MLGExtError* out_error) {
  if (argc != 2 || args[0].tag != MLG_EXT_I64 || args[1].tag != MLG_EXT_I64) {
    return fail(out_error, "init expects width, height");
  }
  if (g_state.initialized) {
    return fail(out_error, "mugl is already initialized");
  }
  const std::int64_t width = args[0].as.i64;
  const std::int64_t height = args[1].as.i64;
  if (width <= 0 || height <= 0 || width > 4096 || height > 4096) {
    return fail(out_error, "init dimensions must be in 1..4096");
  }

  EGLDisplay display = open_device_display();
  if (display == EGL_NO_DISPLAY) {
    display = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    if (display != EGL_NO_DISPLAY && !eglInitialize(display, nullptr, nullptr)) {
      eglTerminate(display);
      display = EGL_NO_DISPLAY;
    }
  }
  if (display == EGL_NO_DISPLAY) {
    return fail_gl(out_error, "no usable EGL display (tried EGLDevice and default display)");
  }
  g_state.display = display;

  if (!eglBindAPI(EGL_OPENGL_ES_API)) {
    return fail_gl(out_error, "eglBindAPI(OpenGL ES) failed");
  }

  const EGLint config_attributes[] = {
      EGL_SURFACE_TYPE, EGL_PBUFFER_BIT,
      EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT,
      EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8,
      EGL_NONE};
  EGLConfig config = nullptr;
  EGLint matches = 0;
  if (!eglChooseConfig(display, config_attributes, &config, 1, &matches) || matches < 1) {
    return fail_gl(out_error, "no pbuffer GLES3 config");
  }

  const EGLint surface_attributes[] = {
      EGL_WIDTH, (EGLint)width, EGL_HEIGHT, (EGLint)height, EGL_NONE};
  g_state.surface = eglCreatePbufferSurface(display, config, surface_attributes);
  if (g_state.surface == EGL_NO_SURFACE) {
    return fail_gl(out_error, "eglCreatePbufferSurface failed");
  }

  const EGLint context_attributes[] = {EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE};
  g_state.context = eglCreateContext(display, config, EGL_NO_CONTEXT, context_attributes);
  if (g_state.context == EGL_NO_CONTEXT) {
    return fail_gl(out_error, "GLES 3 context creation failed");
  }
  if (!eglMakeCurrent(display, g_state.surface, g_state.surface, g_state.context)) {
    return fail_gl(out_error, "eglMakeCurrent failed");
  }

  g_state.width = (int)width;
  g_state.height = (int)height;
  g_state.staging.assign((std::size_t)width * height * 4, 0);
  g_state.initialized = true;
  glViewport(0, 0, g_state.width, g_state.height);
  glDisable(GL_DEPTH_TEST);

  const char* vendor = (const char*)glGetString(GL_VENDOR);
  const char* renderer = (const char*)glGetString(GL_RENDERER);
  const char* version = (const char*)glGetString(GL_VERSION);
  g_info = std::string(vendor ? vendor : "?") + " / " +
           std::string(renderer ? renderer : "?") + " / " +
           std::string(version ? version : "?");
  return succeed_unit(out_result);
}

bool require_context(MLGExtError* out_error) {
  if (!g_state.initialized) {
    return fail(out_error, "mugl is not initialized");
  }
  return true;
}

GLuint lookup_program(std::int64_t handle, MLGExtError* out_error) {
  auto found = g_state.programs.find(handle);
  if (found == g_state.programs.end()) {
    fail(out_error, "unknown mugl program handle");
    return 0;
  }
  return found->second;
}

bool shader_info_log(GLuint shader, const char* what) {
  char log[4096];
  GLint length = 0;
  glGetShaderInfoLog(shader, sizeof(log), &length, log);
  g_log = std::string(what) + " shader compile failed:\n" + std::string(log, (std::size_t)length);
  return false;
}

bool ext_build_program(const MLGExtValue* args, std::uint32_t argc, MLGExtValue* out_result, MLGExtError* out_error) {
  if (argc != 2 || args[0].tag != MLG_EXT_STRING || args[1].tag != MLG_EXT_STRING) {
    return fail(out_error, "build_program expects vertex source, fragment source");
  }
  if (!require_context(out_error)) {
    return false;
  }
  const char* sources[2] = {args[0].as.string.data, args[1].as.string.data};
  const int lengths[2] = {(int)args[0].as.string.length, (int)args[1].as.string.length};

  GLuint vertex = glCreateShader(GL_VERTEX_SHADER);
  glShaderSource(vertex, 1, sources, lengths);
  glCompileShader(vertex);
  GLint ok = 0;
  glGetShaderiv(vertex, GL_COMPILE_STATUS, &ok);
  if (!ok) {
    shader_info_log(vertex, "vertex");
    glDeleteShader(vertex);
    return fail(out_error, g_log.c_str());
  }
  GLuint fragment = glCreateShader(GL_FRAGMENT_SHADER);
  glShaderSource(fragment, 1, sources + 1, lengths + 1);
  glCompileShader(fragment);
  glGetShaderiv(fragment, GL_COMPILE_STATUS, &ok);
  if (!ok) {
    shader_info_log(fragment, "fragment");
    glDeleteShader(vertex);
    glDeleteShader(fragment);
    return fail(out_error, g_log.c_str());
  }

  GLuint program = glCreateProgram();
  glAttachShader(program, vertex);
  glAttachShader(program, fragment);
  glLinkProgram(program);
  glDeleteShader(vertex);
  glDeleteShader(fragment);
  glGetProgramiv(program, GL_LINK_STATUS, &ok);
  if (!ok) {
    char log[4096];
    GLint length = 0;
    glGetProgramInfoLog(program, sizeof(log), &length, log);
    g_log = "program link failed:\n" + std::string(log, (std::size_t)length);
    glDeleteProgram(program);
    return fail(out_error, g_log.c_str());
  }

  const std::int64_t handle = g_state.next_program++;
  g_state.programs[handle] = program;
  if (out_result != nullptr) {
    out_result->tag = MLG_EXT_I64;
    out_result->as.i64 = handle;
  }
  return true;
}

bool ext_use_program(const MLGExtValue* args, std::uint32_t argc, MLGExtValue* out_result, MLGExtError* out_error) {
  if (argc != 1 || args[0].tag != MLG_EXT_I64) {
    return fail(out_error, "use_program expects a program handle");
  }
  if (!require_context(out_error)) {
    return false;
  }
  GLuint program = lookup_program(args[0].as.i64, out_error);
  if (program == 0) {
    return false;
  }
  glUseProgram(program);
  g_state.current_program = program;
  return succeed_unit(out_result);
}

bool uniform_location(const char* name, GLint* location, MLGExtError* out_error) {
  if (!require_context(out_error)) {
    return false;
  }
  if (g_state.current_program == 0) {
    return fail(out_error, "no mugl program in use");
  }
  *location = glGetUniformLocation(g_state.current_program, name);
  // -1 means the shader optimized the uniform away; setting it is a no-op.
  return true;
}

bool ext_uniform_f(const MLGExtValue* args, std::uint32_t argc, MLGExtValue* out_result, MLGExtError* out_error) {
  if (argc != 2 || args[0].tag != MLG_EXT_STRING || args[1].tag != MLG_EXT_F64) {
    return fail(out_error, "uniform_f expects name, value");
  }
  GLint location = -1;
  if (!uniform_location(args[0].as.string.data, &location, out_error)) {
    return false;
  }
  if (location >= 0) {
    glUniform1f(location, (GLfloat)args[1].as.f64);
  }
  return succeed_unit(out_result);
}

bool ext_uniform_f2(const MLGExtValue* args, std::uint32_t argc, MLGExtValue* out_result, MLGExtError* out_error) {
  if (argc != 3 || args[0].tag != MLG_EXT_STRING || args[1].tag != MLG_EXT_F64 ||
      args[2].tag != MLG_EXT_F64) {
    return fail(out_error, "uniform_f2 expects name, x, y");
  }
  GLint location = -1;
  if (!uniform_location(args[0].as.string.data, &location, out_error)) {
    return false;
  }
  if (location >= 0) {
    glUniform2f(location, (GLfloat)args[1].as.f64, (GLfloat)args[2].as.f64);
  }
  return succeed_unit(out_result);
}

bool ext_uniform_f3(const MLGExtValue* args, std::uint32_t argc, MLGExtValue* out_result, MLGExtError* out_error) {
  if (argc != 4 || args[0].tag != MLG_EXT_STRING || args[1].tag != MLG_EXT_F64 ||
      args[2].tag != MLG_EXT_F64 || args[3].tag != MLG_EXT_F64) {
    return fail(out_error, "uniform_f3 expects name, x, y, z");
  }
  GLint location = -1;
  if (!uniform_location(args[0].as.string.data, &location, out_error)) {
    return false;
  }
  if (location >= 0) {
    glUniform3f(location, (GLfloat)args[1].as.f64, (GLfloat)args[2].as.f64, (GLfloat)args[3].as.f64);
  }
  return succeed_unit(out_result);
}

bool ext_uniform_f4(const MLGExtValue* args, std::uint32_t argc, MLGExtValue* out_result, MLGExtError* out_error) {
  if (argc != 5 || args[0].tag != MLG_EXT_STRING || args[1].tag != MLG_EXT_F64 ||
      args[2].tag != MLG_EXT_F64 || args[3].tag != MLG_EXT_F64 || args[4].tag != MLG_EXT_F64) {
    return fail(out_error, "uniform_f4 expects name, x, y, z, w");
  }
  GLint location = -1;
  if (!uniform_location(args[0].as.string.data, &location, out_error)) {
    return false;
  }
  if (location >= 0) {
    glUniform4f(location, (GLfloat)args[1].as.f64, (GLfloat)args[2].as.f64,
                (GLfloat)args[3].as.f64, (GLfloat)args[4].as.f64);
  }
  return succeed_unit(out_result);
}

// Uploads ceil(elements/4) vec4 uniform components in one call; the shader
// declares `uniform vec4 name[N];` and Mulang passes a flat F32 Tensor.
bool ext_uniform_f4v(const MLGExtValue* args, std::uint32_t argc, MLGExtValue* out_result, MLGExtError* out_error) {
  if (argc != 2 || args[0].tag != MLG_EXT_STRING || args[1].tag != MLG_EXT_TENSOR) {
    return fail(out_error, "uniform_f4v expects name, values");
  }
  if (!require_context(out_error)) {
    return false;
  }
  const MLGTensorView* view = args[1].as.tensor;
  if (view == nullptr || view->dtype != MLG_TENSOR_F32 || view->rank == 0 || view->rank > 2) {
    return fail(out_error, "uniform_f4v expects a rank 1 or 2 F32 Tensor");
  }
  if (!view_contiguous(view)) {
    return fail(out_error, "uniform_f4v expects a contiguous Tensor");
  }
  const std::int64_t elements = view_elements(view);
  if (elements == 0 || elements % 4 != 0) {
    return fail(out_error, "uniform_f4v Tensor size must be a positive multiple of 4");
  }
  GLint location = -1;
  if (!uniform_location(args[0].as.string.data, &location, out_error)) {
    return false;
  }
  if (location >= 0) {
    const GLfloat* data = (const GLfloat*)view->data + view->offset;
    glUniform4fv(location, (GLsizei)(elements / 4), data);
  }
  return succeed_unit(out_result);
}

// Renders one frame into the pbuffer and stages RGBA/255 (bottom row last)
// into the target F32 Tensor. All validation happens before any write.
bool ext_render(const MLGExtValue* args, std::uint32_t argc, MLGExtValue* out_result, MLGExtError* out_error) {
  if (argc != 1 || args[0].tag != MLG_EXT_MUT_TENSOR) {
    return fail(out_error, "render expects a mutable Tensor");
  }
  if (!require_context(out_error)) {
    return false;
  }
  if (g_state.current_program == 0) {
    return fail(out_error, "no mugl program in use");
  }
  const MLGTensorView* view = args[0].as.tensor;
  if (view == nullptr || view->dtype != MLG_TENSOR_F32 || view->rank != 1 || !view_contiguous(view)) {
    return fail(out_error, "render expects a contiguous rank 1 F32 Tensor");
  }
  const std::int64_t needed = (std::int64_t)g_state.width * g_state.height * 4;
  if (view->offset + (std::uint64_t)needed > view->storage_elements ||
      view_elements(view) < needed) {
    return fail(out_error, "render target Tensor is too small for the framebuffer");
  }

  glDrawArrays(GL_TRIANGLES, 0, 3);
  glReadPixels(0, 0, g_state.width, g_state.height, GL_RGBA, GL_UNSIGNED_BYTE, g_state.staging.data());
  const GLenum error = glGetError();
  if (error != GL_NO_ERROR) {
    g_log = "glReadPixels failed with 0x" + std::to_string(error);
    return fail(out_error, g_log.c_str());
  }

  GLfloat* destination = (GLfloat*)view->data + view->offset;
  const int width = g_state.width;
  for (int row = 0; row < g_state.height; ++row) {
    const unsigned char* source = g_state.staging.data() + (std::size_t)row * width * 4;
    GLfloat* target_row = destination + (std::size_t)(g_state.height - 1 - row) * width * 4;
    for (int column = 0; column < width * 4; ++column) {
      target_row[column] = (GLfloat)source[column] * (1.0f / 255.0f);
    }
  }
  return succeed_unit(out_result);
}

bool ext_info(const MLGExtValue*, std::uint32_t, MLGExtValue* out_result, MLGExtError*) {
  if (out_result != nullptr) {
    out_result->tag = MLG_EXT_STRING;
    out_result->as.string.data = g_info.c_str();
    out_result->as.string.length = (std::uint32_t)g_info.size();
  }
  return true;
}

bool ext_quit(const MLGExtValue*, std::uint32_t, MLGExtValue* out_result, MLGExtError*) {
  if (g_state.initialized) {
    for (const auto& entry : g_state.programs) {
      glDeleteProgram(entry.second);
    }
    g_state.programs.clear();
    g_state.current_program = 0;
    eglMakeCurrent(g_state.display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    eglDestroyContext(g_state.display, g_state.context);
    eglDestroySurface(g_state.display, g_state.surface);
    eglTerminate(g_state.display);
  }
  g_state = GlState{};
  return succeed_unit(out_result);
}

const MLGExtValueTag init_tags[] = {MLG_EXT_I64, MLG_EXT_I64};
const MLGExtValueTag string_string_tags[] = {MLG_EXT_STRING, MLG_EXT_STRING};
const MLGExtValueTag handle_tags[] = {MLG_EXT_I64};
const MLGExtValueTag string_f64_tags[] = {MLG_EXT_STRING, MLG_EXT_F64};
const MLGExtValueTag string_f2_tags[] = {MLG_EXT_STRING, MLG_EXT_F64, MLG_EXT_F64};
const MLGExtValueTag string_f3_tags[] = {MLG_EXT_STRING, MLG_EXT_F64, MLG_EXT_F64, MLG_EXT_F64};
const MLGExtValueTag string_f4_tags[] = {MLG_EXT_STRING, MLG_EXT_F64, MLG_EXT_F64, MLG_EXT_F64, MLG_EXT_F64};
const MLGExtValueTag string_tensor_tags[] = {MLG_EXT_STRING, MLG_EXT_TENSOR};
const MLGExtValueTag mut_tensor_tags[] = {MLG_EXT_MUT_TENSOR};

MLGExtFunctionDecl kFunctions[] = {
    {"init", 2, MLG_EXT_UNIT, init_tags, ext_init,
     "init(width, height): open an offscreen GLES 3 context at this resolution"},
    {"build_program", 2, MLG_EXT_I64, string_string_tags, ext_build_program,
     "build_program(vertex_source, fragment_source): compile GLSL and return a program handle"},
    {"use_program", 1, MLG_EXT_UNIT, handle_tags, ext_use_program,
     "use_program(handle): make the program current for uniforms and render"},
    {"uniform_f", 2, MLG_EXT_UNIT, string_f64_tags, ext_uniform_f,
     "uniform_f(name, value): set a float uniform; missing uniforms are ignored"},
    {"uniform_f2", 3, MLG_EXT_UNIT, string_f2_tags, ext_uniform_f2,
     "uniform_f2(name, x, y): set a vec2 uniform"},
    {"uniform_f3", 4, MLG_EXT_UNIT, string_f3_tags, ext_uniform_f3,
     "uniform_f3(name, x, y, z): set a vec3 uniform"},
    {"uniform_f4", 5, MLG_EXT_UNIT, string_f4_tags, ext_uniform_f4,
     "uniform_f4(name, x, y, z, w): set a vec4 uniform"},
    {"uniform_f4v", 2, MLG_EXT_UNIT, string_tensor_tags, ext_uniform_f4v,
     "uniform_f4v(name, values): set a vec4 array uniform from a flat F32 Tensor"},
    {"render", 1, MLG_EXT_UNIT, mut_tensor_tags, ext_render,
     "render(target): draw one frame and write RGBA/255 floats into target"},
    {"info", 0, MLG_EXT_STRING, nullptr, ext_info,
     "info(): GPU vendor / renderer / version string"},
    {"quit", 0, MLG_EXT_UNIT, nullptr, ext_quit,
     "quit(): release the EGL context and all programs"},
};

MLGExtModule kModule = {
    MLG_EXT_ABI_VERSION,
    "mugl",
    kFunctions,
    sizeof(kFunctions) / sizeof(kFunctions[0]),
};

}  // namespace

extern "C" const MLGExtModule* mulang_ext_init_v1(void) {
  return &kModule;
}
