# tone_mapping

> 模块文件：`include/rhi/postprocess/tone_mapping.h`（声明） / 无独立 `.cpp`
> 职责：定义 tone_mapping_effect 等接口。
> 交叉链接：[rhi 分支总览](../README.md)

## 目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [常见问题](#6-常见问题)

## 1. 模块定位

`include/rhi/postprocess/tone_mapping.h` 的职责是：定义 tone_mapping_effect 等接口。

| 边界对象 | 本模块负责 | 与相邻模块的关系 |
|---|---|---|
| `tone_mapping_effect` | 将HDR高动态范围颜色映射到LDR显示范围 | 具体后端或调用方按接口使用 |

设计要点：

- `tone_mapping_effect`：将HDR高动态范围颜色映射到LDR显示范围

## 2. 引入方式与依赖

引入路径：

```cpp
#include <rhi/postprocess/tone_mapping.h>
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

### `tone_map_mode`

色调映射模式

| 枚举值 | 取值 | 含义或说明 |
|---|---:|---|
| `reinhard` | `0` | Reinhard 色调映射 |
| `reinhard_extended` | `1` | Reinhard 扩展版（可调节白点） |
| `aces` | `2` | ACES 电影级色调映射 |
| `uncharted2` | `3` | Uncharted 2 电影色调映射（Filmic） |
| `aces_fitted` | `4` | ACES 近似拟合版（Narkowicz 2015） |

### `class tone_mapping_effect`

将HDR高动态范围颜色映射到LDR显示范围

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `current_mode_` | `GLuint program_id_ = 0; tone_map_mode` | `tone_map_mode::aces_fitted; std::unique_ptr<opengl::gl_shader> compiled_shader_;` | 未提供说明 |

## 4. API 参考

### `tone_mapping_effect`

继承关系：`public post_effect`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `bool initialize(fullscreen_quad* quad) override` | quad: fullscreen_quad* | `bool` | 未提供说明 |
| `void set_mode(tone_map_mode mode)` | mode: tone_map_mode | `void` | 未提供说明 |
| `compiled_shader_.reset(); return false; } void set_uniforms()` | ); return false; } void set_uniforms(: ); return false; } void set_uniforms( | `compiled_shader_.` | 未提供说明 |
| `void set_uniform_1f(const char* name, float val)` | name: const char*, val: float | `void` | 未提供说明 |
| `public: tone_mapping_effect() : post_effect("tone_mapping") { register_param(effect_param::make_float("exposure", 1.0f, 0.01f, 10.0f, "曝光度")); register_param(effect_param::make_float("gamma", 2.2f, 0.5f, 4.0f, "伽马值")); register_param(effect_param::make_float("white_point", 1.0f, 0.1f, 10.0f, "白点（用于Reinhard扩展版）")); register_param(effect_param::make_bool("enable_gamma", true, "启用伽马校正")); }` | ) : post_effect("tone_mapping") { register_param(effect_param::make_float("exposure", 1.0f, 0.01f, 10.0f, "曝光度")); register_param(effect_param::make_float("gamma", 2.2f, 0.5f, 4.0f, "伽马值")); register_param(effect_param::make_float("white_point", 1.0f, 0.1f, 10.0f, "白点（用于Reinhard扩展版）")); register_param(effect_param::make_bool("enable_gamma", true, "启用伽马校正"): ) : post_effect("tone_mapping") { register_param(effect_param::make_float("exposure", 1.0f, 0.01f, 10.0f, "曝光度")); register_param(effect_param::make_float("gamma", 2.2f, 0.5f, 4.0f, "伽马值")); register_param(effect_param::make_float("white_point", 1.0f, 0.1f, 10.0f, "白点（用于Reinhard扩展版）")); register_param(effect_param::make_bool("enable_gamma", true, "启用伽马校正") | `public:` | 未提供说明 |
| `register_param(effect_param::make_float("exposure", 1.0f, 0.01f, 10.0f, "曝光度"))` | effect_param::make_float("exposure", 1.0f, 0.01f, 10.0f, "曝光度"): effect_param::make_float("exposure", 1.0f, 0.01f, 10.0f, "曝光度") | `构造` | 未提供说明 |
| `register_param(effect_param::make_float("gamma", 2.2f, 0.5f, 4.0f, "伽马值"))` | effect_param::make_float("gamma", 2.2f, 0.5f, 4.0f, "伽马值"): effect_param::make_float("gamma", 2.2f, 0.5f, 4.0f, "伽马值") | `构造` | 未提供说明 |
| `register_param(effect_param::make_float("white_point", 1.0f, 0.1f, 10.0f, "白点（用于Reinhard扩展版）"))` | effect_param::make_float("white_point", 1.0f, 0.1f, 10.0f, "白点（用于Reinhard扩展版）"): effect_param::make_float("white_point", 1.0f, 0.1f, 10.0f, "白点（用于Reinhard扩展版）") | `构造` | 未提供说明 |
| `register_param(effect_param::make_bool("enable_gamma", true, "启用伽马校正"))` | effect_param::make_bool("enable_gamma", true, "启用伽马校正"): effect_param::make_bool("enable_gamma", true, "启用伽马校正") | `构造` | 未提供说明 |
| `bool initialize(fullscreen_quad* quad) override { post_effect::initialize(quad); return compile_shader(); }` | fullscreen_quad* quad) override { post_effect::initialize(quad); return compile_shader(: fullscreen_quad* quad) override { post_effect::initialize(quad); return compile_shader( | `bool` | 未提供说明 |
| `post_effect::initialize(quad)` | quad: quad | `构造` | 未提供说明 |
| `return compile_shader()` | 无 | `return` | 未提供说明 |
| `void apply(GLuint input_texture_id, GLuint output_fbo, uint32_t width, uint32_t height) override { if (!enabled_ \|\| program_id_ == 0) return; glBindFramebuffer(GL_FRAMEBUFFER, output_fbo); glViewport(0, 0, width, height); glDisable(GL_DEPTH_TEST); glDisable(GL_CULL_FACE); glDisable(GL_BLEND); glUseProgram(program_id_); set_uniforms(); glActiveTexture(GL_TEXTURE0); glBindTexture(GL_TEXTURE_2D, input_texture_id); set_uniform_1i("u_screen_texture", 0); set_uniform_1i("u_tone_map_mode", static_cast<int>(current_mode_)); quad_->render(); glBindTexture(GL_TEXTURE_2D, 0); glUseProgram(0); glBindFramebuffer(GL_FRAMEBUFFER, 0); }` | input_texture_id: GLuint, output_fbo: GLuint, width: uint32_t, uint32_t height) override { if (!enabled_ \|\| program_id_ =: uint32_t height) override { if (!enabled_ \|\| program_id_ = = 0) return; glBindFramebuffer(GL_FRAMEBUFFER, output_fbo); glViewport(0: output_fbo); glViewport(0, 0: 0, width: width, GL_TEXTURE_2D: height); glDisable(GL_DEPTH_TEST); glDisable(GL_CULL_FACE); glDisable(GL_BLEND); glUseProgram(program_id_); set_uniforms(); glActiveTexture(GL_TEXTURE0); glBindTexture(, input_texture_id); set_uniform_1i("u_screen_texture": input_texture_id); set_uniform_1i("u_screen_texture", 0); set_uniform_1i("u_tone_map_mode": 0); set_uniform_1i("u_tone_map_mode", static_cast<int>(current_mode_)); quad_->render(); glBindTexture(GL_TEXTURE_2D, 0); glUseProgram(0); glBindFramebuffer(GL_FRAMEBUFFER, 0: static_cast<int>(current_mode_)); quad_->render(); glBindTexture(GL_TEXTURE_2D, 0); glUseProgram(0); glBindFramebuffer(GL_FRAMEBUFFER, 0 | `void` | 未提供说明 |
| `glBindFramebuffer(GL_FRAMEBUFFER, output_fbo)` | GL_FRAMEBUFFER: GL_FRAMEBUFFER, output_fbo: output_fbo | `构造` | 未提供说明 |
| `glViewport(0, 0, width, height)` | 0: 0, 0: 0, width: width, height: height | `构造` | 未提供说明 |
| `glDisable(GL_DEPTH_TEST)` | GL_DEPTH_TEST: GL_DEPTH_TEST | `构造` | 未提供说明 |
| `glDisable(GL_CULL_FACE)` | GL_CULL_FACE: GL_CULL_FACE | `构造` | 未提供说明 |
| `glDisable(GL_BLEND)` | GL_BLEND: GL_BLEND | `构造` | 未提供说明 |
| `glUseProgram(program_id_)` | program_id_: program_id_ | `构造` | 未提供说明 |
| `set_uniforms()` | 无 | `构造` | 未提供说明 |
| `glActiveTexture(GL_TEXTURE0)` | GL_TEXTURE0: GL_TEXTURE0 | `构造` | 未提供说明 |
| `glBindTexture(GL_TEXTURE_2D, input_texture_id)` | GL_TEXTURE_2D: GL_TEXTURE_2D, input_texture_id: input_texture_id | `构造` | 未提供说明 |
| `set_uniform_1i("u_screen_texture", 0)` | "u_screen_texture": "u_screen_texture", 0: 0 | `构造` | 未提供说明 |
| `set_uniform_1i("u_tone_map_mode", static_cast<int>(current_mode_))` | "u_tone_map_mode": "u_tone_map_mode", static_cast<int>(current_mode_): static_cast<int>(current_mode_) | `构造` | 未提供说明 |
| `quad_->render()` | 无 | `quad_->` | 未提供说明 |
| `glBindTexture(GL_TEXTURE_2D, 0)` | GL_TEXTURE_2D: GL_TEXTURE_2D, 0: 0 | `构造` | 未提供说明 |
| `glUseProgram(0)` | 0: 0 | `构造` | 未提供说明 |
| `glBindFramebuffer(GL_FRAMEBUFFER, 0)` | GL_FRAMEBUFFER: GL_FRAMEBUFFER, 0: 0 | `构造` | 未提供说明 |
| `void shutdown() override { compiled_shader_.reset(); program_id_ = 0; }` | ) override { compiled_shader_.reset(: ) override { compiled_shader_.reset( | `void` | 未提供说明 |
| `compiled_shader_.reset()` | 无 | `compiled_shader_.` | 未提供说明 |
| `tone_map_mode get_mode() const { return current_mode_; }` | 无 | `tone_map_mode` | 未提供说明 |
| `private: bool compile_shader() { const char* vertex_src = fullscreen_quad::default_vertex_shader(); const char* fragment_src = R"GLSL( in vec2 v_tex_coord; out vec4 frag_color; uniform sampler2D u_screen_texture; uniform int u_tone_map_mode; uniform float u_exposure; uniform float u_gamma; uniform float u_white_point; uniform bool u_enable_gamma; vec3 reinhard(vec3 c) { return c / (c + 1.0); } vec3 reinhard_ext(vec3 c, float w) { vec3 n = c * (1.0 + c / (w * w)); return n / (1.0 + c); } vec3 aces_fitted(vec3 c) { return clamp((c * (2.51 * c + 0.03)) / (c * (2.43 * c + 0.59) + 0.14), 0.0, 1.0); } vec3 uncharted2(vec3 c) { float A = 0.15, B = 0.50, C = 0.10, D = 0.20, E = 0.02, F = 0.30; vec3 f(vec3 x) { return ((x*(A*x+C*B)+D*E)/(x*(A*x+B)+D*F)) - E/F; } return f(c * 2.0) / f(vec3(11.2)); } void main() { vec3 c = texture(u_screen_texture, v_tex_coord).rgb; c *= u_exposure; if (u_tone_map_mode == 0) c = reinhard(c); else if (u_tone_map_mode == 1) c = reinhard_ext(c, u_white_point); else if (u_tone_map_mode == 3) c = uncharted2(c); else c = aces_fitted(c); if (u_enable_gamma && u_gamma > 0.0) c = pow(c, vec3(1.0 / u_gamma)); frag_color = vec4(c, 1.0); } )GLSL"; std::string combined = std::string(vertex_src) + "\n#pragma fragment\n" + fragment_src; try { compiled_shader_ = std::make_unique<opengl::gl_shader>(combined, "main"); if (compiled_shader_ && compiled_shader_->is_linked()) { program_id_ = compiled_shader_->get_gl_program(); print(MES::_inf, "<PostProcess::ToneMapping> 着色器编译成功"); return true; } } catch (const std::exception& e) { print(MES::_err, "<PostProcess::ToneMapping> 着色器编译失败: " + std::string(e.what())); } compiled_shader_.reset(); return false; }` | A: ) { const char* vertex_src = fullscreen_quad::default_vertex_shader(); const char* fragment_src = R"GLSL( in vec2 v_tex_coord; out vec4 frag_color; uniform sampler2D u_screen_texture; uniform int u_tone_map_mode; uniform float u_exposure; uniform float u_gamma; uniform float u_white_point; uniform bool u_enable_gamma; vec3 reinhard(vec3 c) { return c / (c + 1.0); } vec3 reinhard_ext(vec3 c, float w) { vec3 n = c * (1.0 + c / (w * w)); return n / (1.0 + c); } vec3 aces_fitted(vec3 c) { return clamp((c * (2.51 * c + 0.03)) / (c * (2.43 * c + 0.59) + 0.14), 0.0, 1.0); } vec3 uncharted2(vec3 c) { float = 0.15, B: B = 0.50, C: C = 0.10, D: D = 0.20, E: E = 0.02, c: F = 0.30; vec3 f(vec3 x) { return ((x*(A*x+C*B)+D*E)/(x*(A*x+B)+D*F)) - E/F; } return f(c * 2.0) / f(vec3(11.2)); } void main() { vec3 c = texture(u_screen_texture, v_tex_coord).rgb; c *= u_exposure; if (u_tone_map_mode == 0) c = reinhard(c); else if (u_tone_map_mode == 1) c = reinhard_ext(c, u_white_point); else if (u_tone_map_mode == 3) c = uncharted2(c); else c = aces_fitted(c); if (u_enable_gamma && u_gamma > 0.0) = pow(c, frag_color: vec3(1.0 / u_gamma)); = vec4(c, program_id_: 1.0); } )GLSL"; std::string combined = std::string(vertex_src) + "\n#pragma fragment\n" + fragment_src; try { compiled_shader_ = std::make_unique<opengl::gl_shader>(combined, "main"); if (compiled_shader_ && compiled_shader_->is_linked()) { = compiled_shader_->get_gl_program(); print(MES::_inf, "<PostProcess::ToneMapping> 着色器编译成功"); return true; } } catch (const std::exception& e) { print(MES::_err, "<PostProcess::ToneMapping> 着色器编译失败: " + std::string(e.what())); } compiled_shader_.reset( | `private: bool` | 未提供说明 |
| `const char* vertex_src = fullscreen_quad::default_vertex_shader()` | 无 | `const char* vertex_src =` | 未提供说明 |
| `vec3 reinhard(vec3 c) { return c / (c + 1.0); }` | vec3 c) { return c / (c + 1.0: vec3 c) { return c / (c + 1.0 | `vec3` | 未提供说明 |
| `vec3 reinhard_ext(vec3 c, float w) { vec3 n = c * (1.0 + c / (w * w)); return n / (1.0 + c); }` | c: vec3, n: float w) { vec3 = c * (1.0 + c / (w * w)); return n / (1.0 + c | `vec3` | 未提供说明 |
| `vec3 aces_fitted(vec3 c) { return clamp((c * (2.51 * c + 0.03)) / (c * (2.43 * c + 0.59) + 0.14), 0.0, 1.0); }` | vec3 c) { return clamp((c * (2.51 * c + 0.03)) / (c * (2.43 * c + 0.59) + 0.14): vec3 c) { return clamp((c * (2.51 * c + 0.03)) / (c * (2.43 * c + 0.59) + 0.14), 0.0: 0.0, 1.0: 1.0 | `vec3` | 未提供说明 |
| `return clamp((c * (2.51 * c + 0.03)) / (c * (2.43 * c + 0.59) + 0.14), 0.0, 1.0)` | (c * (2.51 * c + 0.03)) / (c * (2.43 * c + 0.59) + 0.14): (c * (2.51 * c + 0.03)) / (c * (2.43 * c + 0.59) + 0.14), 0.0: 0.0, 1.0: 1.0 | `return` | 未提供说明 |
| `vec3 uncharted2(vec3 c) { float A = 0.15, B = 0.50, C = 0.10, D = 0.20, E = 0.02, F = 0.30; vec3 f(vec3 x) { return ((x*(A*x+C*B)+D*E)/(x*(A*x+B)+D*F)) - E/F; } return f(c * 2.0) / f(vec3(11.2)); }` | F: vec3 c) { float A = 0.15, B = 0.50, C = 0.10, D = 0.20, E = 0.02, = 0.30; vec3 f(vec3 x) { return ((x*(A*x+C*B)+D*E)/(x*(A*x+B)+D*F)) - E/F; } return f(c * 2.0) / f(vec3(11.2) | `vec3` | 未提供说明 |
| `vec3 f(vec3 x) { return ((x*(A*x+C*B)+D*E)/(x*(A*x+B)+D*F)) - E/F; }` | vec3 x) { return ((x*(A*x+C*B)+D*E)/(x*(A*x+B)+D*F): vec3 x) { return ((x*(A*x+C*B)+D*E)/(x*(A*x+B)+D*F) | `vec3` | 未提供说明 |
| `return f(c * 2.0) / f(vec3(11.2))` | c * 2.0) / f(vec3(11.2): c * 2.0) / f(vec3(11.2) | `return` | 未提供说明 |
| `void main() { vec3 c = texture(u_screen_texture, v_tex_coord).rgb; c *= u_exposure; if (u_tone_map_mode == 0) c = reinhard(c); else if (u_tone_map_mode == 1) c = reinhard_ext(c, u_white_point); else if (u_tone_map_mode == 3) c = uncharted2(c); else c = aces_fitted(c); if (u_enable_gamma && u_gamma > 0.0) c = pow(c, vec3(1.0 / u_gamma)); frag_color = vec4(c, 1.0); }` | c: ) { vec3 = texture(u_screen_texture, c: v_tex_coord).rgb; c *= u_exposure; if (u_tone_map_mode == 0) c = reinhard(c); else if (u_tone_map_mode == 1) = reinhard_ext(c, frag_color: u_white_point); else if (u_tone_map_mode == 3) c = uncharted2(c); else c = aces_fitted(c); if (u_enable_gamma && u_gamma > 0.0) c = pow(c, vec3(1.0 / u_gamma)); = vec4(c, 1.0 | `void` | 未提供说明 |
| `if (u_tone_map_mode == 0) c = reinhard(c)` | c: u_tone_map_mode == 0) = reinhard(c | `构造` | 未提供说明 |
| `else if (u_tone_map_mode == 1) c = reinhard_ext(c, u_white_point)` | c: u_tone_map_mode == 1) = reinhard_ext(c, u_white_point: u_white_point | `else` | 未提供说明 |
| `else if (u_tone_map_mode == 3) c = uncharted2(c)` | c: u_tone_map_mode == 3) = uncharted2(c | `else` | 未提供说明 |
| `else c = aces_fitted(c)` | c: c | `else c =` | 未提供说明 |
| `if (u_enable_gamma && u_gamma > 0.0) c = pow(c, vec3(1.0 / u_gamma))` | c: u_enable_gamma && u_gamma > 0.0) = pow(c, vec3(1.0 / u_gamma) | `构造` | 未提供说明 |
| `frag_color = vec4(c, 1.0)` | c: c, 1.0: 1.0 | `frag_color =` | 未提供说明 |
| `program_id_ = compiled_shader_->get_gl_program()` | 无 | `program_id_ = compiled_shader_->` | 未提供说明 |
| `print(MES::_inf, "<PostProcess::ToneMapping> 着色器编译成功")` | _inf: MES::, "<PostProcess::ToneMapping> 着色器编译成功": "<PostProcess::ToneMapping> 着色器编译成功" | `构造` | 未提供说明 |
| `print(MES::_err, "<PostProcess::ToneMapping> 着色器编译失败: " + std::string(e.what()))` | _err: MES::, "<PostProcess::ToneMapping> 着色器编译失败: " + std::string(e.what()): "<PostProcess::ToneMapping> 着色器编译失败: " + std::string(e.what()) | `构造` | 未提供说明 |
| `void set_uniforms() { set_uniform_1f("u_exposure", get_param("exposure")->as_float()); set_uniform_1f("u_gamma", get_param("gamma")->as_float()); set_uniform_1f("u_white_point", get_param("white_point")->as_float()); set_uniform_1i("u_enable_gamma", get_param("enable_gamma")->as_bool() ? 1 : 0); }` | ) { set_uniform_1f("u_exposure": ) { set_uniform_1f("u_exposure", get_param("exposure")->as_float()); set_uniform_1f("u_gamma", get_param("gamma")->as_float()); set_uniform_1f("u_white_point", get_param("white_point")->as_float()); set_uniform_1i("u_enable_gamma", get_param("enable_gamma")->as_bool() ? 1 : 0: get_param("exposure")->as_float()); set_uniform_1f("u_gamma", get_param("gamma")->as_float()); set_uniform_1f("u_white_point", get_param("white_point")->as_float()); set_uniform_1i("u_enable_gamma", get_param("enable_gamma")->as_bool() ? 1 : 0 | `void` | 未提供说明 |
| `set_uniform_1f("u_exposure", get_param("exposure")->as_float())` | "u_exposure": "u_exposure", get_param("exposure")->as_float(): get_param("exposure")->as_float() | `构造` | 未提供说明 |
| `set_uniform_1f("u_gamma", get_param("gamma")->as_float())` | "u_gamma": "u_gamma", get_param("gamma")->as_float(): get_param("gamma")->as_float() | `构造` | 未提供说明 |
| `set_uniform_1f("u_white_point", get_param("white_point")->as_float())` | "u_white_point": "u_white_point", get_param("white_point")->as_float(): get_param("white_point")->as_float() | `构造` | 未提供说明 |
| `set_uniform_1i("u_enable_gamma", get_param("enable_gamma")->as_bool() ? 1 : 0)` | "u_enable_gamma": "u_enable_gamma", get_param("enable_gamma")->as_bool() ? 1 : 0: get_param("enable_gamma")->as_bool() ? 1 : 0 | `构造` | 未提供说明 |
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

