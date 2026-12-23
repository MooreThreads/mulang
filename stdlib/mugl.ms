module mugl;

# Offscreen EGL/GLES renderer for GLSL shaders.
#
# The shader source lives in the Mulang program: build_program compiles a
# vertex/fragment pair on the GPU (hardware EGL device first, software
# fallback), render draws one fullscreen triangle and writes RGBA floats in
# 0..1 into a caller-owned F32 Tensor. Upload the result into a mugame
# streaming texture (mugame.gl) to present it.

from std.tensor import F32;

export extern def init(width : Int, height : Int) : Unit;
export extern def build_program(vertex_source : String, fragment_source : String) : Int;
export extern def use_program(handle : Int) : Unit;

# Uniforms optimized away by the shader compiler are set as no-ops.
export extern def uniform_f(name : String, value : Double) : Unit;
export extern def uniform_f2(name : String, x : Double, y : Double) : Unit;
export extern def uniform_f3(name : String, x : Double, y : Double, z : Double) : Unit;
export extern def uniform_f4(name : String, x : Double, y : Double, z : Double, w : Double) : Unit;
# values is a flat Tensor of 4*N floats for `uniform vec4 name[N];`.
export extern def uniform_f4v[N : Int](name : String, values : Tensor[F32, N]) : Unit;

export extern def render[N : Int](var target : Tensor[F32, N]) : Unit;
export extern def info() : String;
export extern def quit() : Unit;
