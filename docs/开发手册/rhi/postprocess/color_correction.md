# color_correction

> 模块文件：`include/rhi/postprocess/color_correction.h`（声明） / 无独立 `.cpp`
> 职责：定义 color_correction_effect 等接口。
> 交叉链接：[rhi 分支总览](../README.md)

## 目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [常见问题](#6-常见问题)

## 1. 模块定位

`include/rhi/postprocess/color_correction.h` 的职责是：定义 color_correction_effect 等接口。

| 边界对象 | 本模块负责 | 与相邻模块的关系 |
|---|---|---|
| `color_correction_effect` | 包含伽马校正、亮度、对比度、饱和度、色调、LUT等调整 | 具体后端或调用方按接口使用 |

设计要点：

- `color_correction_effect`：包含伽马校正、亮度、对比度、饱和度、色调、LUT等调整

## 2. 引入方式与依赖

引入路径：

```cpp
#include <rhi/postprocess/color_correction.h>
```

头文件直接依赖：

| 类型 | 依赖 | 用途 |
|---|---|---|
| `#include` | `post_effect.h` | 由源码声明引入 |
| `#include` | `fullscreen_quad.h` | 由源码声明引入 |
| `#include` | `../opengl/gl_shader.h` | 由源码声明引入 |
| `#include` | `../opengl/gl_utils.h` | 由源码声明引入 |
| `#include` | `../../message/print.hpp` | 由源码声明引入 |
| `#include` | `../opengl/glew_init.h` | 由源码声明引入 |

该模块为头文件声明，当前 `src/rhi` 中没有同名实现文件；链接目标由包含它的后端或 `mylib_rhi` 决定。

## 3. 类型定义

### `class color_correction_effect`

包含伽马校正、亮度、对比度、饱和度、色调、LUT等调整

无公开字段。

## 4. API 参考

### `color_correction_effect`

继承关系：`public post_effect`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `bool initialize(fullscreen_quad* quad) override` | quad: fullscreen_quad* | `bool` | 未提供说明 |
| `set_uniform_1f("u_saturation", get_param("saturation")->as_float()); set_uniform_1f("u_gamma", get_param("gamma")->as_float()); set_uniform_1f("u_hue_shift", get_param("hue_shift")->as_float()); set_uniform_1i("u_enable_gamma", get_param("enable_gamma")->as_bool() ? 1 : 0); set_uniform_1i("u_enable_hue", get_param("enable_hue")->as_bool() ? 1 : 0); glActiveTexture(GL_TEXTURE0); glBindTexture(GL_TEXTURE_2D, input_texture_id); set_uniform_1i("u_screen_texture", 0); quad_->render(); glBindTexture(GL_TEXTURE_2D, 0); glUseProgram(0); glBindFramebuffer(GL_FRAMEBUFFER, 0); } void shutdown() override` | "u_saturation": "u_saturation", get_param("saturation")->as_float()); set_uniform_1f("u_gamma", get_param("gamma")->as_float()); set_uniform_1f("u_hue_shift", get_param("hue_shift")->as_float()); set_uniform_1i("u_enable_gamma", get_param("enable_gamma")->as_bool() ? 1 : 0); set_uniform_1i("u_enable_hue", get_param("enable_hue")->as_bool() ? 1 : 0); glActiveTexture(GL_TEXTURE0); glBindTexture(GL_TEXTURE_2D, input_texture_id); set_uniform_1i("u_screen_texture", 0); quad_->render(); glBindTexture(GL_TEXTURE_2D, 0); glUseProgram(0); glBindFramebuffer(GL_FRAMEBUFFER, 0); } void shutdown(: get_param("saturation")->as_float()); set_uniform_1f("u_gamma", get_param("gamma")->as_float()); set_uniform_1f("u_hue_shift", get_param("hue_shift")->as_float()); set_uniform_1i("u_enable_gamma", get_param("enable_gamma")->as_bool() ? 1 : 0); set_uniform_1i("u_enable_hue", get_param("enable_hue")->as_bool() ? 1 : 0); glActiveTexture(GL_TEXTURE0); glBindTexture(GL_TEXTURE_2D, input_texture_id); set_uniform_1i("u_screen_texture", 0); quad_->render(); glBindTexture(GL_TEXTURE_2D, 0); glUseProgram(0); glBindFramebuffer(GL_FRAMEBUFFER, 0); } void shutdown( | `构造` | 未提供说明 |
| `public: color_correction_effect() : post_effect("color_correction") { register_param(effect_param::make_float("brightness", 0.0f, -1.0f, 1.0f, "亮度偏移")); register_param(effect_param::make_float("contrast", 1.0f, 0.0f, 3.0f, "对比度系数")); register_param(effect_param::make_float("saturation", 1.0f, 0.0f, 3.0f, "饱和度系数")); register_param(effect_param::make_float("gamma", 2.2f, 0.5f, 4.0f, "伽马值")); register_param(effect_param::make_float("hue_shift", 0.0f, -1.0f, 1.0f, "色调偏移")); register_param(effect_param::make_bool("enable_gamma", true, "启用伽马校正")); register_param(effect_param::make_bool("enable_hue", false, "启用色调偏移")); }` | ) : post_effect("color_correction") { register_param(effect_param::make_float("brightness", 0.0f, -1.0f, 1.0f, "亮度偏移")); register_param(effect_param::make_float("contrast", 1.0f, 0.0f, 3.0f, "对比度系数")); register_param(effect_param::make_float("saturation", 1.0f, 0.0f, 3.0f, "饱和度系数")); register_param(effect_param::make_float("gamma", 2.2f, 0.5f, 4.0f, "伽马值")); register_param(effect_param::make_float("hue_shift", 0.0f, -1.0f, 1.0f, "色调偏移")); register_param(effect_param::make_bool("enable_gamma", true, "启用伽马校正")); register_param(effect_param::make_bool("enable_hue", false, "启用色调偏移"): ) : post_effect("color_correction") { register_param(effect_param::make_float("brightness", 0.0f, -1.0f, 1.0f, "亮度偏移")); register_param(effect_param::make_float("contrast", 1.0f, 0.0f, 3.0f, "对比度系数")); register_param(effect_param::make_float("saturation", 1.0f, 0.0f, 3.0f, "饱和度系数")); register_param(effect_param::make_float("gamma", 2.2f, 0.5f, 4.0f, "伽马值")); register_param(effect_param::make_float("hue_shift", 0.0f, -1.0f, 1.0f, "色调偏移")); register_param(effect_param::make_bool("enable_gamma", true, "启用伽马校正")); register_param(effect_param::make_bool("enable_hue", false, "启用色调偏移") | `public:` | 未提供说明 |
| `register_param(effect_param::make_float("brightness", 0.0f, -1.0f, 1.0f, "亮度偏移"))` | effect_param::make_float("brightness", 0.0f, -1.0f, 1.0f, "亮度偏移"): effect_param::make_float("brightness", 0.0f, -1.0f, 1.0f, "亮度偏移") | `构造` | 未提供说明 |
| `register_param(effect_param::make_float("contrast", 1.0f, 0.0f, 3.0f, "对比度系数"))` | effect_param::make_float("contrast", 1.0f, 0.0f, 3.0f, "对比度系数"): effect_param::make_float("contrast", 1.0f, 0.0f, 3.0f, "对比度系数") | `构造` | 未提供说明 |
| `register_param(effect_param::make_float("saturation", 1.0f, 0.0f, 3.0f, "饱和度系数"))` | effect_param::make_float("saturation", 1.0f, 0.0f, 3.0f, "饱和度系数"): effect_param::make_float("saturation", 1.0f, 0.0f, 3.0f, "饱和度系数") | `构造` | 未提供说明 |
| `register_param(effect_param::make_float("gamma", 2.2f, 0.5f, 4.0f, "伽马值"))` | effect_param::make_float("gamma", 2.2f, 0.5f, 4.0f, "伽马值"): effect_param::make_float("gamma", 2.2f, 0.5f, 4.0f, "伽马值") | `构造` | 未提供说明 |
| `register_param(effect_param::make_float("hue_shift", 0.0f, -1.0f, 1.0f, "色调偏移"))` | effect_param::make_float("hue_shift", 0.0f, -1.0f, 1.0f, "色调偏移"): effect_param::make_float("hue_shift", 0.0f, -1.0f, 1.0f, "色调偏移") | `构造` | 未提供说明 |
| `register_param(effect_param::make_bool("enable_gamma", true, "启用伽马校正"))` | effect_param::make_bool("enable_gamma", true, "启用伽马校正"): effect_param::make_bool("enable_gamma", true, "启用伽马校正") | `构造` | 未提供说明 |
| `register_param(effect_param::make_bool("enable_hue", false, "启用色调偏移"))` | effect_param::make_bool("enable_hue", false, "启用色调偏移"): effect_param::make_bool("enable_hue", false, "启用色调偏移") | `构造` | 未提供说明 |
| `bool initialize(fullscreen_quad* quad) override { post_effect::initialize(quad); return compile_shader(); }` | fullscreen_quad* quad) override { post_effect::initialize(quad); return compile_shader(: fullscreen_quad* quad) override { post_effect::initialize(quad); return compile_shader( | `bool` | 未提供说明 |
| `post_effect::initialize(quad)` | quad: quad | `构造` | 未提供说明 |
| `return compile_shader()` | 无 | `return` | 未提供说明 |
| `void apply(GLuint input_texture_id, GLuint output_fbo, uint32_t width, uint32_t height) override { if (!enabled_ \|\| program_id_ == 0) return; glBindFramebuffer(GL_FRAMEBUFFER, output_fbo); glViewport(0, 0, width, height); glDisable(GL_DEPTH_TEST); glDisable(GL_CULL_FACE); glDisable(GL_BLEND); glUseProgram(program_id_); set_uniform_1f("u_brightness", get_param("brightness")->as_float()); set_uniform_1f("u_contrast", get_param("contrast")->as_float()); set_uniform_1f("u_saturation", get_param("saturation")->as_float()); set_uniform_1f("u_gamma", get_param("gamma")->as_float()); set_uniform_1f("u_hue_shift", get_param("hue_shift")->as_float()); set_uniform_1i("u_enable_gamma", get_param("enable_gamma")->as_bool() ? 1 : 0); set_uniform_1i("u_enable_hue", get_param("enable_hue")->as_bool() ? 1 : 0); glActiveTexture(GL_TEXTURE0); glBindTexture(GL_TEXTURE_2D, input_texture_id); set_uniform_1i("u_screen_texture", 0); quad_->render(); glBindTexture(GL_TEXTURE_2D, 0); glUseProgram(0); glBindFramebuffer(GL_FRAMEBUFFER, 0); }` | input_texture_id: GLuint, output_fbo: GLuint, width: uint32_t, uint32_t height) override { if (!enabled_ \|\| program_id_ =: uint32_t height) override { if (!enabled_ \|\| program_id_ = = 0) return; glBindFramebuffer(GL_FRAMEBUFFER, output_fbo); glViewport(0: output_fbo); glViewport(0, 0: 0, width: width, height); glDisable(GL_DEPTH_TEST); glDisable(GL_CULL_FACE); glDisable(GL_BLEND); glUseProgram(program_id_); set_uniform_1f("u_brightness": height); glDisable(GL_DEPTH_TEST); glDisable(GL_CULL_FACE); glDisable(GL_BLEND); glUseProgram(program_id_); set_uniform_1f("u_brightness", get_param("brightness")->as_float()); set_uniform_1f("u_contrast", get_param("contrast")->as_float()); set_uniform_1f("u_saturation", get_param("saturation")->as_float()); set_uniform_1f("u_gamma", get_param("gamma")->as_float()); set_uniform_1f("u_hue_shift", get_param("hue_shift")->as_float()); set_uniform_1i("u_enable_gamma", get_param("enable_gamma")->as_bool() ? 1 : 0); set_uniform_1i("u_enable_hue", get_param("enable_hue")->as_bool() ? 1 : 0); glActiveTexture(GL_TEXTURE0); glBindTexture(GL_TEXTURE_2D, input_texture_id); set_uniform_1i("u_screen_texture", 0); quad_->render(); glBindTexture(GL_TEXTURE_2D, 0); glUseProgram(0); glBindFramebuffer(GL_FRAMEBUFFER, 0: get_param("brightness")->as_float()); set_uniform_1f("u_contrast", get_param("contrast")->as_float()); set_uniform_1f("u_saturation", get_param("saturation")->as_float()); set_uniform_1f("u_gamma", get_param("gamma")->as_float()); set_uniform_1f("u_hue_shift", get_param("hue_shift")->as_float()); set_uniform_1i("u_enable_gamma", get_param("enable_gamma")->as_bool() ? 1 : 0); set_uniform_1i("u_enable_hue", get_param("enable_hue")->as_bool() ? 1 : 0); glActiveTexture(GL_TEXTURE0); glBindTexture(GL_TEXTURE_2D, input_texture_id); set_uniform_1i("u_screen_texture", 0); quad_->render(); glBindTexture(GL_TEXTURE_2D, 0); glUseProgram(0); glBindFramebuffer(GL_FRAMEBUFFER, 0 | `void` | 未提供说明 |
| `glBindFramebuffer(GL_FRAMEBUFFER, output_fbo)` | GL_FRAMEBUFFER: GL_FRAMEBUFFER, output_fbo: output_fbo | `构造` | 未提供说明 |
| `glViewport(0, 0, width, height)` | 0: 0, 0: 0, width: width, height: height | `构造` | 未提供说明 |
| `glDisable(GL_DEPTH_TEST)` | GL_DEPTH_TEST: GL_DEPTH_TEST | `构造` | 未提供说明 |
| `glDisable(GL_CULL_FACE)` | GL_CULL_FACE: GL_CULL_FACE | `构造` | 未提供说明 |
| `glDisable(GL_BLEND)` | GL_BLEND: GL_BLEND | `构造` | 未提供说明 |
| `glUseProgram(program_id_)` | program_id_: program_id_ | `构造` | 未提供说明 |
| `set_uniform_1f("u_brightness", get_param("brightness")->as_float())` | "u_brightness": "u_brightness", get_param("brightness")->as_float(): get_param("brightness")->as_float() | `构造` | 未提供说明 |
| `set_uniform_1f("u_contrast", get_param("contrast")->as_float())` | "u_contrast": "u_contrast", get_param("contrast")->as_float(): get_param("contrast")->as_float() | `构造` | 未提供说明 |
| `set_uniform_1f("u_saturation", get_param("saturation")->as_float())` | "u_saturation": "u_saturation", get_param("saturation")->as_float(): get_param("saturation")->as_float() | `构造` | 未提供说明 |
| `set_uniform_1f("u_gamma", get_param("gamma")->as_float())` | "u_gamma": "u_gamma", get_param("gamma")->as_float(): get_param("gamma")->as_float() | `构造` | 未提供说明 |
| `set_uniform_1f("u_hue_shift", get_param("hue_shift")->as_float())` | "u_hue_shift": "u_hue_shift", get_param("hue_shift")->as_float(): get_param("hue_shift")->as_float() | `构造` | 未提供说明 |
| `set_uniform_1i("u_enable_gamma", get_param("enable_gamma")->as_bool() ? 1 : 0)` | "u_enable_gamma": "u_enable_gamma", get_param("enable_gamma")->as_bool() ? 1 : 0: get_param("enable_gamma")->as_bool() ? 1 : 0 | `构造` | 未提供说明 |
| `set_uniform_1i("u_enable_hue", get_param("enable_hue")->as_bool() ? 1 : 0)` | "u_enable_hue": "u_enable_hue", get_param("enable_hue")->as_bool() ? 1 : 0: get_param("enable_hue")->as_bool() ? 1 : 0 | `构造` | 未提供说明 |
| `glActiveTexture(GL_TEXTURE0)` | GL_TEXTURE0: GL_TEXTURE0 | `构造` | 未提供说明 |
| `glBindTexture(GL_TEXTURE_2D, input_texture_id)` | GL_TEXTURE_2D: GL_TEXTURE_2D, input_texture_id: input_texture_id | `构造` | 未提供说明 |
| `set_uniform_1i("u_screen_texture", 0)` | "u_screen_texture": "u_screen_texture", 0: 0 | `构造` | 未提供说明 |
| `quad_->render()` | 无 | `quad_->` | 未提供说明 |
| `glBindTexture(GL_TEXTURE_2D, 0)` | GL_TEXTURE_2D: GL_TEXTURE_2D, 0: 0 | `构造` | 未提供说明 |
| `glUseProgram(0)` | 0: 0 | `构造` | 未提供说明 |
| `glBindFramebuffer(GL_FRAMEBUFFER, 0)` | GL_FRAMEBUFFER: GL_FRAMEBUFFER, 0: 0 | `构造` | 未提供说明 |
| `void shutdown() override { compiled_shader_.reset(); program_id_ = 0; }` | ) override { compiled_shader_.reset(: ) override { compiled_shader_.reset( | `void` | 未提供说明 |
| `compiled_shader_.reset()` | 无 | `compiled_shader_.` | 未提供说明 |
| `private: bool compile_shader() { const char* vertex_src = fullscreen_quad::default_vertex_shader(); const char* fragment_src = R"GLSL( #version 460 core in vec2 v_tex_coord; out vec4 frag_color; uniform sampler2D u_screen_texture; uniform float u_brightness; uniform float u_contrast; uniform float u_saturation; uniform float u_gamma; uniform float u_hue_shift; uniform bool u_enable_gamma; uniform bool u_enable_hue; vec3 rgb_to_hsv(vec3 c) { vec4 K = vec4(0.0, -1.0 / 3.0, 2.0 / 3.0, -1.0); vec4 p = mix(vec4(c.bg, K.wz), vec4(c.gb, K.xy), step(c.b, c.g)); vec4 q = mix(vec4(p.xyw, c.r), vec4(c.r, p.yzx), step(p.x, c.r)); float d = q.x - min(q.w, q.y); float e = 1.0e-10; return vec3(abs(q.z + (q.w - q.y) / (6.0 * d + e)), d / (q.x + e), q.x); } vec3 hsv_to_rgb(vec3 c) { vec4 K = vec4(1.0, 2.0 / 3.0, 1.0 / 3.0, 3.0); vec3 p = abs(fract(c.xxx + K.xyz) * 6.0 - K.www); return c.z * mix(K.xxx, clamp(p - K.xxx, 0.0, 1.0), c.y); } void main() { vec3 color = texture(u_screen_texture, v_tex_coord).rgb; color += u_brightness; color = (color - 0.5) * u_contrast + 0.5; color = clamp(color, 0.0, 1.0); float luminance = dot(color, vec3(0.2126, 0.7152, 0.0722)); color = mix(vec3(luminance), color, u_saturation); if (u_enable_hue) { vec3 hsv = rgb_to_hsv(color); hsv.x = fract(hsv.x + u_hue_shift); color = hsv_to_rgb(hsv); } if (u_enable_gamma && u_gamma > 0.0) { color = pow(color, vec3(1.0 / u_gamma)); } frag_color = vec4(color, 1.0); } )GLSL"; std::string combined = std::string(vertex_src) + "\n#pragma fragment\n" + fragment_src; try { compiled_shader_ = std::make_unique<opengl::gl_shader>(combined, "main"); if (compiled_shader_ && compiled_shader_->is_linked()) { program_id_ = compiled_shader_->get_gl_program(); print(MES::_inf, "<PostProcess::ColorCorrection> 着色器编译成功"); return true; } } catch (const std::exception& e) { print(MES::_err, "<PostProcess::ColorCorrection> 着色器编译失败: " + std::string(e.what())); } compiled_shader_.reset(); return false; }` | color: ) { const char* vertex_src = fullscreen_quad::default_vertex_shader(); const char* fragment_src = R"GLSL( #version 460 core in vec2 v_tex_coord; out vec4 frag_color; uniform sampler2D u_screen_texture; uniform float u_brightness; uniform float u_contrast; uniform float u_saturation; uniform float u_gamma; uniform float u_hue_shift; uniform bool u_enable_gamma; uniform bool u_enable_hue; vec3 rgb_to_hsv(vec3 c) { vec4 K = vec4(0.0, -1.0 / 3.0, 2.0 / 3.0, -1.0); vec4 p = mix(vec4(c.bg, K.wz), vec4(c.gb, K.xy), step(c.b, c.g)); vec4 q = mix(vec4(p.xyw, c.r), vec4(c.r, p.yzx), step(p.x, c.r)); float d = q.x - min(q.w, q.y); float e = 1.0e-10; return vec3(abs(q.z + (q.w - q.y) / (6.0 * d + e)), d / (q.x + e), q.x); } vec3 hsv_to_rgb(vec3 c) { vec4 K = vec4(1.0, 2.0 / 3.0, 1.0 / 3.0, 3.0); vec3 p = abs(fract(c.xxx + K.xyz) * 6.0 - K.www); return c.z * mix(K.xxx, clamp(p - K.xxx, 0.0, 1.0), c.y); } void main() { vec3 color = texture(u_screen_texture, v_tex_coord).rgb; color += u_brightness; color = (color - 0.5) * u_contrast + 0.5; color = clamp(color, 0.0, 1.0); float luminance = dot(color, vec3(0.2126, 0.7152, 0.0722)); color = mix(vec3(luminance), color, u_saturation); if (u_enable_hue) { vec3 hsv = rgb_to_hsv(color); hsv.x = fract(hsv.x + u_hue_shift); color = hsv_to_rgb(hsv); } if (u_enable_gamma && u_gamma > 0.0) { = pow(color, frag_color: vec3(1.0 / u_gamma)); } = vec4(color, program_id_: 1.0); } )GLSL"; std::string combined = std::string(vertex_src) + "\n#pragma fragment\n" + fragment_src; try { compiled_shader_ = std::make_unique<opengl::gl_shader>(combined, "main"); if (compiled_shader_ && compiled_shader_->is_linked()) { = compiled_shader_->get_gl_program(); print(MES::_inf, "<PostProcess::ColorCorrection> 着色器编译成功"); return true; } } catch (const std::exception& e) { print(MES::_err, "<PostProcess::ColorCorrection> 着色器编译失败: " + std::string(e.what())); } compiled_shader_.reset( | `private: bool` | 未提供说明 |
| `const char* vertex_src = fullscreen_quad::default_vertex_shader()` | 无 | `const char* vertex_src =` | 未提供说明 |
| `vec3 rgb_to_hsv(vec3 c) { vec4 K = vec4(0.0, -1.0 / 3.0, 2.0 / 3.0, -1.0); vec4 p = mix(vec4(c.bg, K.wz), vec4(c.gb, K.xy), step(c.b, c.g)); vec4 q = mix(vec4(p.xyw, c.r), vec4(c.r, p.yzx), step(p.x, c.r)); float d = q.x - min(q.w, q.y); float e = 1.0e-10; return vec3(abs(q.z + (q.w - q.y) / (6.0 * d + e)), d / (q.x + e), q.x); }` | K: vec3 c) { vec4 = vec4(0.0, -1.0 / 3.0: -1.0 / 3.0, 2.0 / 3.0: 2.0 / 3.0, p: -1.0); vec4 = mix(vec4(c.bg, K.wz), vec4(c.gb, K.xy): vec4(c.gb, K.xy), q: step(c.b, c.g)); vec4 = mix(vec4(p.xyw, c.r), vec4(c.r, p.yzx): vec4(c.r, p.yzx), d: step(p.x, c.r)); float = q.x - min(q.w, e: q.y); float = 1.0e-10; return vec3(abs(q.z + (q.w - q.y) / (6.0 * d + e)), d / (q.x + e): d / (q.x + e), x: q. | `vec3` | RGB转HSV色调偏移 |
| `vec4 K = vec4(0.0, -1.0 / 3.0, 2.0 / 3.0, -1.0)` | 0.0: 0.0, -1.0 / 3.0: -1.0 / 3.0, 2.0 / 3.0: 2.0 / 3.0, -1.0: -1.0 | `vec4 K =` | 未提供说明 |
| `vec4 p = mix(vec4(c.bg, K.wz), vec4(c.gb, K.xy), step(c.b, c.g))` | vec4(c.bg, K.wz): vec4(c.bg, K.wz), vec4(c.gb, K.xy): vec4(c.gb, K.xy), step(c.b, c.g): step(c.b, c.g) | `vec4 p =` | 未提供说明 |
| `vec4 q = mix(vec4(p.xyw, c.r), vec4(c.r, p.yzx), step(p.x, c.r))` | vec4(p.xyw, c.r): vec4(p.xyw, c.r), vec4(c.r, p.yzx): vec4(c.r, p.yzx), step(p.x, c.r): step(p.x, c.r) | `vec4 q =` | 未提供说明 |
| `float d = q.x - min(q.w, q.y)` | w: q., y: q. | `float d = q.x -` | 未提供说明 |
| `return vec3(abs(q.z + (q.w - q.y) / (6.0 * d + e)), d / (q.x + e), q.x)` | abs(q.z + (q.w - q.y) / (6.0 * d + e)): abs(q.z + (q.w - q.y) / (6.0 * d + e)), d / (q.x + e): d / (q.x + e), x: q. | `return` | 未提供说明 |
| `vec3 hsv_to_rgb(vec3 c) { vec4 K = vec4(1.0, 2.0 / 3.0, 1.0 / 3.0, 3.0); vec3 p = abs(fract(c.xxx + K.xyz) * 6.0 - K.www); return c.z * mix(K.xxx, clamp(p - K.xxx, 0.0, 1.0), c.y); }` | K: vec3 c) { vec4 = vec4(1.0, 2.0 / 3.0: 2.0 / 3.0, 1.0 / 3.0: 1.0 / 3.0, p: 3.0); vec3 = abs(fract(c.xxx + K.xyz) * 6.0 - K.www); return c.z * mix(K.xxx, clamp(p - K.xxx, 0.0, 1.0): clamp(p - K.xxx, 0.0, 1.0), y: c. | `vec3` | 未提供说明 |
| `vec4 K = vec4(1.0, 2.0 / 3.0, 1.0 / 3.0, 3.0)` | 1.0: 1.0, 2.0 / 3.0: 2.0 / 3.0, 1.0 / 3.0: 1.0 / 3.0, 3.0: 3.0 | `vec4 K =` | 未提供说明 |
| `vec3 p = abs(fract(c.xxx + K.xyz) * 6.0 - K.www)` | www: fract(c.xxx + K.xyz) * 6.0 - K. | `vec3 p =` | 未提供说明 |
| `return c.z * mix(K.xxx, clamp(p - K.xxx, 0.0, 1.0), c.y)` | xxx: K., clamp(p - K.xxx, 0.0, 1.0): clamp(p - K.xxx, 0.0, 1.0), y: c. | `return c.z *` | 未提供说明 |
| `void main() { vec3 color = texture(u_screen_texture, v_tex_coord).rgb; color += u_brightness; color = (color - 0.5) * u_contrast + 0.5; color = clamp(color, 0.0, 1.0); float luminance = dot(color, vec3(0.2126, 0.7152, 0.0722)); color = mix(vec3(luminance), color, u_saturation); if (u_enable_hue) { vec3 hsv = rgb_to_hsv(color); hsv.x = fract(hsv.x + u_hue_shift); color = hsv_to_rgb(hsv); } if (u_enable_gamma && u_gamma > 0.0) { color = pow(color, vec3(1.0 / u_gamma)); } frag_color = vec4(color, 1.0); }` | color: ) { vec3 = texture(u_screen_texture, color: v_tex_coord).rgb; color += u_brightness; color = (color - 0.5) * u_contrast + 0.5; = clamp(color, 0.0: 0.0, luminance: 1.0); float = dot(color, color: vec3(0.2126, 0.7152, 0.0722)); = mix(vec3(luminance), color: color, frag_color: u_saturation); if (u_enable_hue) { vec3 hsv = rgb_to_hsv(color); hsv.x = fract(hsv.x + u_hue_shift); color = hsv_to_rgb(hsv); } if (u_enable_gamma && u_gamma > 0.0) { color = pow(color, vec3(1.0 / u_gamma)); } = vec4(color, 1.0 | `void` | 未提供说明 |
| `color = clamp(color, 0.0, 1.0)` | color: color, 0.0: 0.0, 1.0: 1.0 | `color =` | 未提供说明 |
| `float luminance = dot(color, vec3(0.2126, 0.7152, 0.0722))` | color: color, vec3(0.2126, 0.7152, 0.0722): vec3(0.2126, 0.7152, 0.0722) | `float luminance =` | 饱和度调整 |
| `color = mix(vec3(luminance), color, u_saturation)` | vec3(luminance): vec3(luminance), color: color, u_saturation: u_saturation | `color =` | 未提供说明 |
| `vec3 hsv = rgb_to_hsv(color)` | color: color | `vec3 hsv =` | 未提供说明 |
| `hsv.x = fract(hsv.x + u_hue_shift)` | u_hue_shift: hsv.x + | `hsv.x =` | 未提供说明 |
| `color = hsv_to_rgb(hsv)` | hsv: hsv | `color =` | 未提供说明 |
| `color = pow(color, vec3(1.0 / u_gamma))` | color: color, vec3(1.0 / u_gamma): vec3(1.0 / u_gamma) | `color =` | 未提供说明 |
| `frag_color = vec4(color, 1.0)` | color: color, 1.0: 1.0 | `frag_color =` | 未提供说明 |
| `program_id_ = compiled_shader_->get_gl_program()` | 无 | `program_id_ = compiled_shader_->` | 未提供说明 |
| `print(MES::_inf, "<PostProcess::ColorCorrection> 着色器编译成功")` | _inf: MES::, "<PostProcess::ColorCorrection> 着色器编译成功": "<PostProcess::ColorCorrection> 着色器编译成功" | `构造` | 未提供说明 |
| `print(MES::_err, "<PostProcess::ColorCorrection> 着色器编译失败: " + std::string(e.what()))` | _err: MES::, "<PostProcess::ColorCorrection> 着色器编译失败: " + std::string(e.what()): "<PostProcess::ColorCorrection> 着色器编译失败: " + std::string(e.what()) | `构造` | 未提供说明 |
| `void set_uniform_1f(const char* name, float val) { GLint loc = glGetUniformLocation(program_id_, name); if (loc >= 0) glUniform1f(loc, val); }` | name: const char*, loc: float val) { GLint = glGetUniformLocation(program_id_, name); if (loc >: name); if (loc > = 0) glUniform1f(loc, val | `void` | 未提供说明 |
| `GLint loc = glGetUniformLocation(program_id_, name)` | program_id_: program_id_, name: name | `GLint loc =` | 未提供说明 |
| `if (loc >= 0) glUniform1f(loc, val)` | loc >: loc > = 0) glUniform1f(loc, val | `构造` | 未提供说明 |
| `void set_uniform_1i(const char* name, int val) { GLint loc = glGetUniformLocation(program_id_, name); if (loc >= 0) glUniform1i(loc, val); }` | name: const char*, loc: int val) { GLint = glGetUniformLocation(program_id_, name); if (loc >: name); if (loc > = 0) glUniform1i(loc, val | `void` | 未提供说明 |

## 5. 行为详解

该模块没有独立实现文件。内联方法的行为以头文件定义为准，后端行为由各后端实现决定。

边界与并发约定：

| 项目 | 约定 |
|---|---|
| 线程 | 源码未声明跨线程安全；调用方按模块自己的生命周期使用 |
| 资源 | 指针或句柄的生命周期由创建方管理 |

## 6. 常见问题

**为什么返回值需要逐项检查？**  
源码没有统一异常通道，失败分支通过 `false`、`nullptr` 或空对象返回。

**头文件中的默认参数是否可以省略？**  
签名中带有默认值的参数可以省略，省略后的行为等同于在调用处显式传入该默认值。

## 待确认清单

当前模块未发现必须跨模块确认的事项。若后端实现与本手册的通用约定不一致，以对应后端实现为准。

