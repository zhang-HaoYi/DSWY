# bloom

> 模块文件：`include/rhi/postprocess/bloom.h`（声明） / 无独立 `.cpp`
> 职责：定义 bloom_effect 等接口。
> 交叉链接：[rhi 分支总览](../README.md)

## 目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [常见问题](#6-常见问题)

## 1. 模块定位

`include/rhi/postprocess/bloom.h` 的职责是：定义 bloom_effect 等接口。

| 边界对象 | 本模块负责 | 与相邻模块的关系 |
|---|---|---|
| `bloom_effect` | 通过提取亮部、高斯模糊、合成三步实现泛光效果 | 具体后端或调用方按接口使用 |

设计要点：

- `bloom_effect`：通过提取亮部、高斯模糊、合成三步实现泛光效果

## 2. 引入方式与依赖

引入路径：

```cpp
#include <rhi/postprocess/bloom.h>
```

头文件直接依赖：

| 类型 | 依赖 | 用途 |
|---|---|---|
| `#include` | `post_effect.h` | 由源码声明引入 |
| `#include` | `fullscreen_quad.h` | 由源码声明引入 |
| `#include` | `render_target.h` | 由源码声明引入 |
| `#include` | `../opengl/gl_shader.h` | 由源码声明引入 |
| `#include` | `../opengl/gl_utils.h` | 由源码声明引入 |
| `#include` | `../../message/print.hpp` | 由源码声明引入 |
| `#include` | `../opengl/glew_init.h` | 由源码声明引入 |
| `#include` | `vector` | 由源码声明引入 |

该模块为头文件声明，当前 `src/rhi` 中没有同名实现文件；链接目标由包含它的后端或 `mylib_rhi` 决定。

## 3. 类型定义

### `class bloom_effect`

通过提取亮部、高斯模糊、合成三步实现泛光效果

无公开字段。

## 4. API 参考

### `bloom_effect`

继承关系：`public post_effect`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `bool initialize(fullscreen_quad* quad) override` | quad: fullscreen_quad* | `bool` | 未提供说明 |
| `bool compile_composite_shader()` | 无 | `bool` | 未提供说明 |
| `void extract_bright(GLuint input_texture) { bloom_target_->bind(); glDisable(GL_DEPTH_TEST); glDisable(GL_BLEND); glUseProgram(extract_program_); glActiveTexture(GL_TEXTURE0); glBindTexture(GL_TEXTURE_2D, input_texture); glUniform1i(glGetUniformLocation(extract_program_, "u_screen_texture"), 0); glUniform1f(glGetUniformLocation(extract_program_, "u_threshold"), get_param("threshold")->as_float())` | extract_program_: GLuint input_texture) { bloom_target_->bind(); glDisable(GL_DEPTH_TEST); glDisable(GL_BLEND); glUseProgram(extract_program_); glActiveTexture(GL_TEXTURE0); glBindTexture(GL_TEXTURE_2D, input_texture); glUniform1i(glGetUniformLocation(, extract_program_: "u_screen_texture"), 0); glUniform1f(glGetUniformLocation(, "u_threshold"), get_param("threshold")->as_float(): "u_threshold"), get_param("threshold")->as_float() | `void` | 第一步：提取亮部到bloom_target_ |
| `glUniform1f(glGetUniformLocation(extract_program_, "u_soft_knee"), get_param("soft_knee")->as_float()); quad_->render(); glUseProgram(0); bloom_target_->unbind(); } void blur_bright()` | glGetUniformLocation(extract_program_, "u_soft_knee"): glGetUniformLocation(extract_program_, "u_soft_knee"), get_param("soft_knee")->as_float()); quad_->render(); glUseProgram(0); bloom_target_->unbind(); } void blur_bright(: get_param("soft_knee")->as_float()); quad_->render(); glUseProgram(0); bloom_target_->unbind(); } void blur_bright( | `构造` | 未提供说明 |
| `public: bloom_effect() : post_effect("bloom") { register_param(effect_param::make_float("threshold", 0.8f, 0.0f, 5.0f, "亮度提取阈值")); register_param(effect_param::make_float("intensity", 0.5f, 0.0f, 3.0f, "泛光强度")); register_param(effect_param::make_float("radius", 5.0f, 1.0f, 20.0f, "模糊半径")); register_param(effect_param::make_float("soft_knee", 0.5f, 0.0f, 1.0f, "软阈值过渡")); }` | ) : post_effect("bloom") { register_param(effect_param::make_float("threshold", 0.8f, 0.0f, 5.0f, "亮度提取阈值")); register_param(effect_param::make_float("intensity", 0.5f, 0.0f, 3.0f, "泛光强度")); register_param(effect_param::make_float("radius", 5.0f, 1.0f, 20.0f, "模糊半径")); register_param(effect_param::make_float("soft_knee", 0.5f, 0.0f, 1.0f, "软阈值过渡"): ) : post_effect("bloom") { register_param(effect_param::make_float("threshold", 0.8f, 0.0f, 5.0f, "亮度提取阈值")); register_param(effect_param::make_float("intensity", 0.5f, 0.0f, 3.0f, "泛光强度")); register_param(effect_param::make_float("radius", 5.0f, 1.0f, 20.0f, "模糊半径")); register_param(effect_param::make_float("soft_knee", 0.5f, 0.0f, 1.0f, "软阈值过渡") | `public:` | 未提供说明 |
| `register_param(effect_param::make_float("threshold", 0.8f, 0.0f, 5.0f, "亮度提取阈值"))` | effect_param::make_float("threshold", 0.8f, 0.0f, 5.0f, "亮度提取阈值"): effect_param::make_float("threshold", 0.8f, 0.0f, 5.0f, "亮度提取阈值") | `构造` | 未提供说明 |
| `register_param(effect_param::make_float("intensity", 0.5f, 0.0f, 3.0f, "泛光强度"))` | effect_param::make_float("intensity", 0.5f, 0.0f, 3.0f, "泛光强度"): effect_param::make_float("intensity", 0.5f, 0.0f, 3.0f, "泛光强度") | `构造` | 未提供说明 |
| `register_param(effect_param::make_float("radius", 5.0f, 1.0f, 20.0f, "模糊半径"))` | effect_param::make_float("radius", 5.0f, 1.0f, 20.0f, "模糊半径"): effect_param::make_float("radius", 5.0f, 1.0f, 20.0f, "模糊半径") | `构造` | 未提供说明 |
| `register_param(effect_param::make_float("soft_knee", 0.5f, 0.0f, 1.0f, "软阈值过渡"))` | effect_param::make_float("soft_knee", 0.5f, 0.0f, 1.0f, "软阈值过渡"): effect_param::make_float("soft_knee", 0.5f, 0.0f, 1.0f, "软阈值过渡") | `构造` | 未提供说明 |
| `bool initialize(fullscreen_quad* quad) override { post_effect::initialize(quad); return compile_shaders(); }` | fullscreen_quad* quad) override { post_effect::initialize(quad); return compile_shaders(: fullscreen_quad* quad) override { post_effect::initialize(quad); return compile_shaders( | `bool` | 未提供说明 |
| `post_effect::initialize(quad)` | quad: quad | `构造` | 未提供说明 |
| `return compile_shaders()` | 无 | `return` | 未提供说明 |
| `void apply(GLuint input_texture_id, GLuint output_fbo, uint32_t width, uint32_t height) override { if (!enabled_ \|\| extract_program_ == 0) return; ensure_targets(width, height); extract_bright(input_texture_id); blur_bright(); composite(input_texture_id, output_fbo, width, height); }` | input_texture_id: GLuint, output_fbo: GLuint, width: uint32_t, uint32_t height) override { if (!enabled_ \|\| extract_program_ =: uint32_t height) override { if (!enabled_ \|\| extract_program_ = = 0) return; ensure_targets(width, input_texture_id: height); extract_bright(input_texture_id); blur_bright(); composite(, output_fbo: output_fbo, width: width, height: height | `void` | 未提供说明 |
| `ensure_targets(width, height)` | width: width, height: height | `构造` | 确保中间渲染目标尺寸正确 |
| `extract_bright(input_texture_id)` | input_texture_id: input_texture_id | `构造` | 第一步：提取亮部到bloom_target_ |
| `blur_bright()` | 无 | `构造` | 第二步：对亮部进行高斯模糊（水平+垂直两遍） |
| `composite(input_texture_id, output_fbo, width, height)` | input_texture_id: input_texture_id, output_fbo: output_fbo, width: width, height: height | `构造` | 第三步：将模糊后的亮部合成回原场景 |
| `void shutdown() override { extract_shader_.reset(); blur_shader_.reset(); composite_shader_.reset(); extract_program_ = 0; blur_program_ = 0; composite_program_ = 0; bloom_target_.reset(); blur_temp_.reset(); }` | composite_program_: ) override { extract_shader_.reset(); blur_shader_.reset(); composite_shader_.reset(); extract_program_ = 0; blur_program_ = 0; = 0; bloom_target_.reset(); blur_temp_.reset( | `void` | 未提供说明 |
| `extract_shader_.reset()` | 无 | `extract_shader_.` | 未提供说明 |
| `void on_resize(uint32_t width, uint32_t height) override { ensure_targets(width, height); }` | width: uint32_t, width: uint32_t height) override { ensure_targets(, height: height | `void` | 未提供说明 |
| `private: bool compile_shaders() { if (!compile_extract_shader()) return false; if (!compile_blur_shader()) return false; if (!compile_composite_shader()) return false; print(MES::_inf, "<PostProcess::Bloom> 所有着色器编译成功"); return true; }` | _inf: ) { if (!compile_extract_shader()) return false; if (!compile_blur_shader()) return false; if (!compile_composite_shader()) return false; print(MES::, "<PostProcess::Bloom> 所有着色器编译成功": "<PostProcess::Bloom> 所有着色器编译成功" | `private: bool` | 未提供说明 |
| `print(MES::_inf, "<PostProcess::Bloom> 所有着色器编译成功")` | _inf: MES::, "<PostProcess::Bloom> 所有着色器编译成功": "<PostProcess::Bloom> 所有着色器编译成功" | `构造` | 未提供说明 |
| `bool compile_extract_shader() { const char* vs = fullscreen_quad::default_vertex_shader(); const char* fs = R"GLSL( in vec2 v_tex_coord; out vec4 frag_color; uniform sampler2D u_screen_texture; uniform float u_threshold; uniform float u_soft_knee; void main() { vec3 color = texture(u_screen_texture, v_tex_coord).rgb; float brightness = dot(color, vec3(0.2126, 0.7152, 0.0722)); float knee = u_threshold * u_soft_knee; float soft = brightness - u_threshold + knee; soft = clamp(soft, 0.0, 2.0 * knee); soft = soft * soft / (4.0 * knee + 0.00001); float contribution = max(soft, brightness - u_threshold); contribution /= max(brightness, 0.00001); frag_color = vec4(color * contribution, 1.0); } )GLSL"; std::string combined = std::string(vs) + "\n#pragma fragment\n" + fs; try { extract_shader_ = std::make_unique<opengl::gl_shader>(combined, "main"); extract_program_ = extract_shader_->get_gl_program(); return true; } catch (const std::exception& e) { print(MES::_err, "<PostProcess::Bloom> 提取着色器编译失败: " + std::string(e.what())); return false; } }` | extract_shader_: ) { const char* vs = fullscreen_quad::default_vertex_shader(); const char* fs = R"GLSL( in vec2 v_tex_coord; out vec4 frag_color; uniform sampler2D u_screen_texture; uniform float u_threshold; uniform float u_soft_knee; void main() { vec3 color = texture(u_screen_texture, v_tex_coord).rgb; float brightness = dot(color, vec3(0.2126, 0.7152, 0.0722)); float knee = u_threshold * u_soft_knee; float soft = brightness - u_threshold + knee; soft = clamp(soft, 0.0, 2.0 * knee); soft = soft * soft / (4.0 * knee + 0.00001); float contribution = max(soft, brightness - u_threshold); contribution /= max(brightness, 0.00001); frag_color = vec4(color * contribution, 1.0); } )GLSL"; std::string combined = std::string(vs) + "\n#pragma fragment\n" + fs; try { = std::make_unique<opengl::gl_shader>(combined, extract_program_: "main"); = extract_shader_->get_gl_program(); return true; } catch (const std::exception& e) { print(MES::_err, "<PostProcess::Bloom> 提取着色器编译失败: " + std::string(e.what()) | `bool` | 未提供说明 |
| `const char* vs = fullscreen_quad::default_vertex_shader()` | 无 | `const char* vs =` | 未提供说明 |
| `void main() { vec3 color = texture(u_screen_texture, v_tex_coord).rgb; float brightness = dot(color, vec3(0.2126, 0.7152, 0.0722)); float knee = u_threshold * u_soft_knee; float soft = brightness - u_threshold + knee; soft = clamp(soft, 0.0, 2.0 * knee); soft = soft * soft / (4.0 * knee + 0.00001); float contribution = max(soft, brightness - u_threshold); contribution /= max(brightness, 0.00001); frag_color = vec4(color * contribution, 1.0); }` | color: ) { vec3 = texture(u_screen_texture, brightness: v_tex_coord).rgb; float = dot(color, soft: vec3(0.2126, 0.7152, 0.0722)); float knee = u_threshold * u_soft_knee; float soft = brightness - u_threshold + knee; = clamp(soft, 0.0: 0.0, contribution: 2.0 * knee); soft = soft * soft / (4.0 * knee + 0.00001); float = max(soft, brightness - u_threshold); contribution /: brightness - u_threshold); contribution / = max(brightness, frag_color: 0.00001); = vec4(color * contribution, 1.0: 1.0 | `void` | 未提供说明 |
| `float brightness = dot(color, vec3(0.2126, 0.7152, 0.0722))` | color: color, vec3(0.2126, 0.7152, 0.0722): vec3(0.2126, 0.7152, 0.0722) | `float brightness =` | 未提供说明 |
| `soft = clamp(soft, 0.0, 2.0 * knee)` | soft: soft, 0.0: 0.0, knee: 2.0 * | `soft =` | 未提供说明 |
| `float contribution = max(soft, brightness - u_threshold)` | soft: soft, u_threshold: brightness - | `float contribution =` | 未提供说明 |
| `contribution /= max(brightness, 0.00001)` | brightness: brightness, 0.00001: 0.00001 | `contribution /=` | 未提供说明 |
| `frag_color = vec4(color * contribution, 1.0)` | contribution: color *, 1.0: 1.0 | `frag_color =` | 未提供说明 |
| `extract_program_ = extract_shader_->get_gl_program()` | 无 | `extract_program_ = extract_shader_->` | 未提供说明 |
| `print(MES::_err, "<PostProcess::Bloom> 提取着色器编译失败: " + std::string(e.what()))` | _err: MES::, "<PostProcess::Bloom> 提取着色器编译失败: " + std::string(e.what()): "<PostProcess::Bloom> 提取着色器编译失败: " + std::string(e.what()) | `构造` | 未提供说明 |
| `bool compile_blur_shader() { const char* vs = fullscreen_quad::default_vertex_shader(); const char* fs = R"GLSL( in vec2 v_tex_coord; out vec4 frag_color; uniform sampler2D u_screen_texture; uniform bool u_horizontal; uniform float u_radius; uniform vec2 u_texel_size; const float GAUSSIAN_WEIGHTS[5] = float[](0.227027, 0.1945946, 0.1216216, 0.054054, 0.016216); void main() { vec2 offset = u_horizontal ? vec2(u_texel_size.x, 0.0) : vec2(0.0, u_texel_size.y); vec3 result = texture(u_screen_texture, v_tex_coord).rgb * GAUSSIAN_WEIGHTS[0]; for (int i = 1; i < 5; ++i) { result += texture(u_screen_texture, v_tex_coord + offset * float(i) * u_radius).rgb * GAUSSIAN_WEIGHTS[i]; result += texture(u_screen_texture, v_tex_coord - offset * float(i) * u_radius).rgb * GAUSSIAN_WEIGHTS[i]; } frag_color = vec4(result, 1.0); } )GLSL"; std::string combined = std::string(vs) + "\n#pragma fragment\n" + fs; try { blur_shader_ = std::make_unique<opengl::gl_shader>(combined, "main"); blur_program_ = blur_shader_->get_gl_program(); return true; } catch (const std::exception& e) { print(MES::_err, "<PostProcess::Bloom> 模糊着色器编译失败: " + std::string(e.what())); return false; } }` | blur_program_: ) { const char* vs = fullscreen_quad::default_vertex_shader(); const char* fs = R"GLSL( in vec2 v_tex_coord; out vec4 frag_color; uniform sampler2D u_screen_texture; uniform bool u_horizontal; uniform float u_radius; uniform vec2 u_texel_size; const float GAUSSIAN_WEIGHTS[5] = float[](0.227027, 0.1945946, 0.1216216, 0.054054, 0.016216); void main() { vec2 offset = u_horizontal ? vec2(u_texel_size.x, 0.0) : vec2(0.0, u_texel_size.y); vec3 result = texture(u_screen_texture, v_tex_coord).rgb * GAUSSIAN_WEIGHTS[0]; for (int i = 1; i < 5; ++i) { result += texture(u_screen_texture, v_tex_coord + offset * float(i) * u_radius).rgb * GAUSSIAN_WEIGHTS[i]; result += texture(u_screen_texture, v_tex_coord - offset * float(i) * u_radius).rgb * GAUSSIAN_WEIGHTS[i]; } frag_color = vec4(result, 1.0); } )GLSL"; std::string combined = std::string(vs) + "\n#pragma fragment\n" + fs; try { blur_shader_ = std::make_unique<opengl::gl_shader>(combined, "main"); = blur_shader_->get_gl_program(); return true; } catch (const std::exception& e) { print(MES::_err, "<PostProcess::Bloom> 模糊着色器编译失败: " + std::string(e.what()): "<PostProcess::Bloom> 模糊着色器编译失败: " + std::string(e.what()) | `bool` | 未提供说明 |
| `void main() { vec2 offset = u_horizontal ? vec2(u_texel_size.x, 0.0) : vec2(0.0, u_texel_size.y); vec3 result = texture(u_screen_texture, v_tex_coord).rgb * GAUSSIAN_WEIGHTS[0]; for (int i = 1; i < 5; ++i) { result += texture(u_screen_texture, v_tex_coord + offset * float(i) * u_radius).rgb * GAUSSIAN_WEIGHTS[i]; result += texture(u_screen_texture, v_tex_coord - offset * float(i) * u_radius).rgb * GAUSSIAN_WEIGHTS[i]; } frag_color = vec4(result, 1.0); }` | offset: ) { vec2 = u_horizontal ? vec2(u_texel_size.x, 0.0) : vec2(0.0: 0.0) : vec2(0.0, result: u_texel_size.y); vec3 = texture(u_screen_texture, frag_color: v_tex_coord).rgb * GAUSSIAN_WEIGHTS[0]; for (int i = 1; i < 5; ++i) { result += texture(u_screen_texture, v_tex_coord + offset * float(i) * u_radius).rgb * GAUSSIAN_WEIGHTS[i]; result += texture(u_screen_texture, v_tex_coord - offset * float(i) * u_radius).rgb * GAUSSIAN_WEIGHTS[i]; } = vec4(result, 1.0 | `void` | 未提供说明 |
| `vec2 offset = u_horizontal ? vec2(u_texel_size.x, 0.0) : vec2(0.0, u_texel_size.y)` | x: u_texel_size., 0.0) : vec2(0.0: 0.0) : vec2(0.0, y: u_texel_size. | `vec2 offset = u_horizontal ?` | 未提供说明 |
| `frag_color = vec4(result, 1.0)` | result: result, 1.0: 1.0 | `frag_color =` | 未提供说明 |
| `print(MES::_err, "<PostProcess::Bloom> 模糊着色器编译失败: " + std::string(e.what()))` | _err: MES::, "<PostProcess::Bloom> 模糊着色器编译失败: " + std::string(e.what()): "<PostProcess::Bloom> 模糊着色器编译失败: " + std::string(e.what()) | `构造` | 未提供说明 |
| `bool compile_composite_shader() { const char* vs = fullscreen_quad::default_vertex_shader(); const char* fs = R"GLSL( in vec2 v_tex_coord; out vec4 frag_color; uniform sampler2D u_screen_texture; uniform sampler2D u_bloom_texture; uniform float u_intensity; void main() { vec3 scene = texture(u_screen_texture, v_tex_coord).rgb; vec3 bloom = texture(u_bloom_texture, v_tex_coord).rgb; vec3 combined = scene + bloom * u_intensity; frag_color = vec4(combined, 1.0); } )GLSL"; std::string combined = std::string(vs) + "\n#pragma fragment\n" + fs; try { composite_shader_ = std::make_unique<opengl::gl_shader>(combined, "main"); composite_program_ = composite_shader_->get_gl_program(); return true; } catch (const std::exception& e) { print(MES::_err, "<PostProcess::Bloom> 合成着色器编译失败: " + std::string(e.what())); return false; } }` | composite_shader_: ) { const char* vs = fullscreen_quad::default_vertex_shader(); const char* fs = R"GLSL( in vec2 v_tex_coord; out vec4 frag_color; uniform sampler2D u_screen_texture; uniform sampler2D u_bloom_texture; uniform float u_intensity; void main() { vec3 scene = texture(u_screen_texture, v_tex_coord).rgb; vec3 bloom = texture(u_bloom_texture, v_tex_coord).rgb; vec3 combined = scene + bloom * u_intensity; frag_color = vec4(combined, 1.0); } )GLSL"; std::string combined = std::string(vs) + "\n#pragma fragment\n" + fs; try { = std::make_unique<opengl::gl_shader>(combined, composite_program_: "main"); = composite_shader_->get_gl_program(); return true; } catch (const std::exception& e) { print(MES::_err, "<PostProcess::Bloom> 合成着色器编译失败: " + std::string(e.what()) | `bool` | 未提供说明 |
| `void main() { vec3 scene = texture(u_screen_texture, v_tex_coord).rgb; vec3 bloom = texture(u_bloom_texture, v_tex_coord).rgb; vec3 combined = scene + bloom * u_intensity; frag_color = vec4(combined, 1.0); }` | scene: ) { vec3 = texture(u_screen_texture, bloom: v_tex_coord).rgb; vec3 = texture(u_bloom_texture, frag_color: v_tex_coord).rgb; vec3 combined = scene + bloom * u_intensity; = vec4(combined, 1.0: 1.0 | `void` | 未提供说明 |
| `frag_color = vec4(combined, 1.0)` | combined: combined, 1.0: 1.0 | `frag_color =` | 未提供说明 |
| `print(MES::_err, "<PostProcess::Bloom> 合成着色器编译失败: " + std::string(e.what()))` | _err: MES::, "<PostProcess::Bloom> 合成着色器编译失败: " + std::string(e.what()): "<PostProcess::Bloom> 合成着色器编译失败: " + std::string(e.what()) | `构造` | 未提供说明 |
| `void ensure_targets(uint32_t width, uint32_t height) { if (!bloom_target_ \|\| bloom_target_->get_width() != width \|\| bloom_target_->get_height() != height) { bloom_target_ = std::make_unique<render_target>(); bloom_target_->create(width, height); } if (!blur_temp_ \|\| blur_temp_->get_width() != width \|\| blur_temp_->get_height() != height) { blur_temp_ = std::make_unique<render_target>(); blur_temp_->create(width, height); } }` | width: uint32_t, blur_temp_: uint32_t height) { if (!bloom_target_ \|\| bloom_target_->get_width() != width \|\| bloom_target_->get_height() != height) { bloom_target_ = std::make_unique<render_target>(); bloom_target_->create(width, height); } if (!blur_temp_ \|\| blur_temp_->get_width() != width \|\| blur_temp_->get_height() != height) { = std::make_unique<render_target>(); blur_temp_->create(width, height | `void` | 未提供说明 |
| `bloom_target_->create(width, height)` | width: width, height: height | `bloom_target_->` | 未提供说明 |
| `void extract_bright(GLuint input_texture) { bloom_target_->bind(); glDisable(GL_DEPTH_TEST); glDisable(GL_BLEND); glUseProgram(extract_program_); glActiveTexture(GL_TEXTURE0); glBindTexture(GL_TEXTURE_2D, input_texture); glUniform1i(glGetUniformLocation(extract_program_, "u_screen_texture"), 0); glUniform1f(glGetUniformLocation(extract_program_, "u_threshold"), get_param("threshold")->as_float()); glUniform1f(glGetUniformLocation(extract_program_, "u_soft_knee"), get_param("soft_knee")->as_float()); quad_->render(); glUseProgram(0); bloom_target_->unbind(); }` | extract_program_: GLuint input_texture) { bloom_target_->bind(); glDisable(GL_DEPTH_TEST); glDisable(GL_BLEND); glUseProgram(extract_program_); glActiveTexture(GL_TEXTURE0); glBindTexture(GL_TEXTURE_2D, input_texture); glUniform1i(glGetUniformLocation(, extract_program_: "u_screen_texture"), 0); glUniform1f(glGetUniformLocation(, "u_threshold"), get_param("threshold")->as_float()); glUniform1f(glGetUniformLocation(extract_program_, "u_soft_knee"), get_param("soft_knee")->as_float()); quad_->render(); glUseProgram(0); bloom_target_->unbind(: "u_threshold"), get_param("threshold")->as_float()); glUniform1f(glGetUniformLocation(extract_program_, "u_soft_knee"), get_param("soft_knee")->as_float()); quad_->render(); glUseProgram(0); bloom_target_->unbind( | `void` | 未提供说明 |
| `bloom_target_->bind()` | 无 | `bloom_target_->` | 未提供说明 |
| `glDisable(GL_DEPTH_TEST)` | GL_DEPTH_TEST: GL_DEPTH_TEST | `构造` | 未提供说明 |
| `glDisable(GL_BLEND)` | GL_BLEND: GL_BLEND | `构造` | 未提供说明 |
| `glUseProgram(extract_program_)` | extract_program_: extract_program_ | `构造` | 未提供说明 |
| `glActiveTexture(GL_TEXTURE0)` | GL_TEXTURE0: GL_TEXTURE0 | `构造` | 未提供说明 |
| `glBindTexture(GL_TEXTURE_2D, input_texture)` | GL_TEXTURE_2D: GL_TEXTURE_2D, input_texture: input_texture | `构造` | 未提供说明 |
| `glUniform1i(glGetUniformLocation(extract_program_, "u_screen_texture"), 0)` | glGetUniformLocation(extract_program_, "u_screen_texture"): glGetUniformLocation(extract_program_, "u_screen_texture"), 0: 0 | `构造` | 未提供说明 |
| `glUniform1f(glGetUniformLocation(extract_program_, "u_threshold"), get_param("threshold")->as_float())` | glGetUniformLocation(extract_program_, "u_threshold"): glGetUniformLocation(extract_program_, "u_threshold"), get_param("threshold")->as_float(): get_param("threshold")->as_float() | `构造` | 未提供说明 |
| `glUniform1f(glGetUniformLocation(extract_program_, "u_soft_knee"), get_param("soft_knee")->as_float())` | glGetUniformLocation(extract_program_, "u_soft_knee"): glGetUniformLocation(extract_program_, "u_soft_knee"), get_param("soft_knee")->as_float(): get_param("soft_knee")->as_float() | `构造` | 未提供说明 |
| `quad_->render()` | 无 | `quad_->` | 未提供说明 |
| `glUseProgram(0)` | 0: 0 | `构造` | 未提供说明 |
| `bloom_target_->unbind()` | 无 | `bloom_target_->` | 未提供说明 |
| `void blur_bright() { float radius = get_param("radius")->as_float(); uint32_t w = bloom_target_->get_width(); uint32_t h = bloom_target_->get_height(); glUseProgram(blur_program_); GLint loc_tex = glGetUniformLocation(blur_program_, "u_screen_texture"); GLint loc_horiz = glGetUniformLocation(blur_program_, "u_horizontal"); GLint loc_radius = glGetUniformLocation(blur_program_, "u_radius"); GLint loc_texel = glGetUniformLocation(blur_program_, "u_texel_size"); blur_temp_->bind(); glDisable(GL_DEPTH_TEST); glDisable(GL_BLEND); glActiveTexture(GL_TEXTURE0); glBindTexture(GL_TEXTURE_2D, bloom_target_->get_color_texture_id()); if (loc_tex >= 0) glUniform1i(loc_tex, 0); if (loc_horiz >= 0) glUniform1i(loc_horiz, 1); if (loc_radius >= 0) glUniform1f(loc_radius, radius); if (loc_texel >= 0) glUniform2f(loc_texel, 1.0f / w, 1.0f / h); quad_->render(); blur_temp_->unbind(); bloom_target_->bind(); glActiveTexture(GL_TEXTURE0); glBindTexture(GL_TEXTURE_2D, blur_temp_->get_color_texture_id()); if (loc_tex >= 0) glUniform1i(loc_tex, 0); if (loc_horiz >= 0) glUniform1i(loc_horiz, 0); if (loc_radius >= 0) glUniform1f(loc_radius, radius); if (loc_texel >= 0) glUniform2f(loc_texel, 1.0f / w, 1.0f / h); quad_->render(); bloom_target_->unbind(); glUseProgram(0); }` | ) { float radius = get_param("radius")->as_float(); uint32_t w = bloom_target_->get_width(); uint32_t h = bloom_target_->get_height(); glUseProgram(blur_program_); GLint loc_tex = glGetUniformLocation(blur_program_, "u_screen_texture"); GLint loc_horiz = glGetUniformLocation(blur_program_, "u_horizontal"); GLint loc_radius = glGetUniformLocation(blur_program_, "u_radius"); GLint loc_texel = glGetUniformLocation(blur_program_, "u_texel_size"); blur_temp_->bind(); glDisable(GL_DEPTH_TEST); glDisable(GL_BLEND); glActiveTexture(GL_TEXTURE0); glBindTexture(GL_TEXTURE_2D, bloom_target_->get_color_texture_id()); if (loc_tex >= 0) glUniform1i(loc_tex, 0); if (loc_horiz >= 0) glUniform1i(loc_horiz, 1); if (loc_radius >= 0) glUniform1f(loc_radius, radius); if (loc_texel >= 0) glUniform2f(loc_texel, 1.0f / w, 1.0f / h); quad_->render(); blur_temp_->unbind(); bloom_target_->bind(); glActiveTexture(GL_TEXTURE0); glBindTexture(GL_TEXTURE_2D, blur_temp_->get_color_texture_id()); if (loc_tex >= 0) glUniform1i(loc_tex, 0); if (loc_horiz >= 0) glUniform1i(loc_horiz, 0); if (loc_radius >= 0) glUniform1f(loc_radius, radius); if (loc_texel >: ) { float radius = get_param("radius")->as_float(); uint32_t w = bloom_target_->get_width(); uint32_t h = bloom_target_->get_height(); glUseProgram(blur_program_); GLint loc_tex = glGetUniformLocation(blur_program_, "u_screen_texture"); GLint loc_horiz = glGetUniformLocation(blur_program_, "u_horizontal"); GLint loc_radius = glGetUniformLocation(blur_program_, "u_radius"); GLint loc_texel = glGetUniformLocation(blur_program_, "u_texel_size"); blur_temp_->bind(); glDisable(GL_DEPTH_TEST); glDisable(GL_BLEND); glActiveTexture(GL_TEXTURE0); glBindTexture(GL_TEXTURE_2D, bloom_target_->get_color_texture_id()); if (loc_tex >= 0) glUniform1i(loc_tex, 0); if (loc_horiz >= 0) glUniform1i(loc_horiz, 1); if (loc_radius >= 0) glUniform1f(loc_radius, radius); if (loc_texel >= 0) glUniform2f(loc_texel, 1.0f / w, 1.0f / h); quad_->render(); blur_temp_->unbind(); bloom_target_->bind(); glActiveTexture(GL_TEXTURE0); glBindTexture(GL_TEXTURE_2D, blur_temp_->get_color_texture_id()); if (loc_tex >= 0) glUniform1i(loc_tex, 0); if (loc_horiz >= 0) glUniform1i(loc_horiz, 0); if (loc_radius >= 0) glUniform1f(loc_radius, radius); if (loc_texel > = 0) glUniform2f(loc_texel, 1.0f / w, 1.0f / h); quad_->render(); bloom_target_->unbind(); glUseProgram(0 | `void` | 未提供说明 |
| `float radius = get_param("radius")->as_float()` | "radius")->as_float(: "radius")->as_float( | `float radius =` | 未提供说明 |
| `uint32_t w = bloom_target_->get_width()` | 无 | `uint32_t w = bloom_target_->` | 未提供说明 |
| `uint32_t h = bloom_target_->get_height()` | 无 | `uint32_t h = bloom_target_->` | 未提供说明 |
| `glUseProgram(blur_program_)` | blur_program_: blur_program_ | `构造` | 未提供说明 |
| `GLint loc_tex = glGetUniformLocation(blur_program_, "u_screen_texture")` | blur_program_: blur_program_, "u_screen_texture": "u_screen_texture" | `GLint loc_tex =` | 未提供说明 |
| `GLint loc_horiz = glGetUniformLocation(blur_program_, "u_horizontal")` | blur_program_: blur_program_, "u_horizontal": "u_horizontal" | `GLint loc_horiz =` | 未提供说明 |
| `GLint loc_radius = glGetUniformLocation(blur_program_, "u_radius")` | blur_program_: blur_program_, "u_radius": "u_radius" | `GLint loc_radius =` | 未提供说明 |
| `GLint loc_texel = glGetUniformLocation(blur_program_, "u_texel_size")` | blur_program_: blur_program_, "u_texel_size": "u_texel_size" | `GLint loc_texel =` | 未提供说明 |
| `glBindTexture(GL_TEXTURE_2D, bloom_target_->get_color_texture_id())` | GL_TEXTURE_2D: GL_TEXTURE_2D, bloom_target_->get_color_texture_id(): bloom_target_->get_color_texture_id() | `构造` | 未提供说明 |
| `if (loc_tex >= 0) glUniform1i(loc_tex, 0)` | loc_tex >: loc_tex > = 0) glUniform1i(loc_tex, 0 | `构造` | 未提供说明 |
| `if (loc_horiz >= 0) glUniform1i(loc_horiz, 1)` | loc_horiz >: loc_horiz > = 0) glUniform1i(loc_horiz, 1 | `构造` | 未提供说明 |
| `if (loc_radius >= 0) glUniform1f(loc_radius, radius)` | loc_radius >: loc_radius > = 0) glUniform1f(loc_radius, radius | `构造` | 未提供说明 |
| `if (loc_texel >= 0) glUniform2f(loc_texel, 1.0f / w, 1.0f / h)` | loc_texel >: loc_texel > = 0) glUniform2f(loc_texel, 1.0f / w, 1.0f / h | `构造` | 未提供说明 |
| `glBindTexture(GL_TEXTURE_2D, blur_temp_->get_color_texture_id())` | GL_TEXTURE_2D: GL_TEXTURE_2D, blur_temp_->get_color_texture_id(): blur_temp_->get_color_texture_id() | `构造` | 未提供说明 |
| `void composite(GLuint input_texture, GLuint output_fbo, uint32_t width, uint32_t height) { glBindFramebuffer(GL_FRAMEBUFFER, output_fbo); glViewport(0, 0, width, height); glDisable(GL_DEPTH_TEST); glDisable(GL_BLEND); glUseProgram(composite_program_); glActiveTexture(GL_TEXTURE0); glBindTexture(GL_TEXTURE_2D, input_texture); glUniform1i(glGetUniformLocation(composite_program_, "u_screen_texture"), 0); glActiveTexture(GL_TEXTURE1); glBindTexture(GL_TEXTURE_2D, bloom_target_->get_color_texture_id()); glUniform1i(glGetUniformLocation(composite_program_, "u_bloom_texture"), 1); glUniform1f(glGetUniformLocation(composite_program_, "u_intensity"), get_param("intensity")->as_float()); quad_->render(); glUseProgram(0); glBindFramebuffer(GL_FRAMEBUFFER, 0); }` | input_texture: GLuint, output_fbo: GLuint, width: uint32_t, GL_FRAMEBUFFER: uint32_t height) { glBindFramebuffer(, output_fbo); glViewport(0: output_fbo); glViewport(0, 0: 0, width: width, GL_TEXTURE_2D: height); glDisable(GL_DEPTH_TEST); glDisable(GL_BLEND); glUseProgram(composite_program_); glActiveTexture(GL_TEXTURE0); glBindTexture(, input_texture); glUniform1i(glGetUniformLocation(composite_program_, "u_screen_texture"): input_texture); glUniform1i(glGetUniformLocation(composite_program_, "u_screen_texture"), GL_TEXTURE_2D: 0); glActiveTexture(GL_TEXTURE1); glBindTexture(, composite_program_: bloom_target_->get_color_texture_id()); glUniform1i(glGetUniformLocation(, composite_program_: "u_bloom_texture"), 1); glUniform1f(glGetUniformLocation(, "u_intensity"), get_param("intensity")->as_float()); quad_->render(); glUseProgram(0); glBindFramebuffer(GL_FRAMEBUFFER, 0: "u_intensity"), get_param("intensity")->as_float()); quad_->render(); glUseProgram(0); glBindFramebuffer(GL_FRAMEBUFFER, 0 | `void` | 未提供说明 |
| `glBindFramebuffer(GL_FRAMEBUFFER, output_fbo)` | GL_FRAMEBUFFER: GL_FRAMEBUFFER, output_fbo: output_fbo | `构造` | 未提供说明 |
| `glViewport(0, 0, width, height)` | 0: 0, 0: 0, width: width, height: height | `构造` | 未提供说明 |
| `glUseProgram(composite_program_)` | composite_program_: composite_program_ | `构造` | 未提供说明 |
| `glUniform1i(glGetUniformLocation(composite_program_, "u_screen_texture"), 0)` | glGetUniformLocation(composite_program_, "u_screen_texture"): glGetUniformLocation(composite_program_, "u_screen_texture"), 0: 0 | `构造` | 未提供说明 |
| `glActiveTexture(GL_TEXTURE1)` | GL_TEXTURE1: GL_TEXTURE1 | `构造` | 未提供说明 |
| `glUniform1i(glGetUniformLocation(composite_program_, "u_bloom_texture"), 1)` | glGetUniformLocation(composite_program_, "u_bloom_texture"): glGetUniformLocation(composite_program_, "u_bloom_texture"), 1: 1 | `构造` | 未提供说明 |
| `glUniform1f(glGetUniformLocation(composite_program_, "u_intensity"), get_param("intensity")->as_float())` | glGetUniformLocation(composite_program_, "u_intensity"): glGetUniformLocation(composite_program_, "u_intensity"), get_param("intensity")->as_float(): get_param("intensity")->as_float() | `构造` | 未提供说明 |
| `glBindFramebuffer(GL_FRAMEBUFFER, 0)` | GL_FRAMEBUFFER: GL_FRAMEBUFFER, 0: 0 | `构造` | 未提供说明 |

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

