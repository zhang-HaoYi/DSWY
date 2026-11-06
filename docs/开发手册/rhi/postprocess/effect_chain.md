# effect_chain

> 模块文件：`include/rhi/postprocess/effect_chain.h`（声明） / 无独立 `.cpp`
> 职责：定义 effect_chain 等接口。
> 交叉链接：[rhi 分支总览](../README.md)

## 目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [常见问题](#6-常见问题)

## 1. 模块定位

`include/rhi/postprocess/effect_chain.h` 的职责是：定义 effect_chain 等接口。

| 边界对象 | 本模块负责 | 与相邻模块的关系 |
|---|---|---|
| `effect_chain` | 管理多个后处理效果的顺序应用，使用ping-pong缓冲优化 | 具体后端或调用方按接口使用 |

设计要点：

- `effect_chain`：管理多个后处理效果的顺序应用，使用ping-pong缓冲优化

## 2. 引入方式与依赖

引入路径：

```cpp
#include <rhi/postprocess/effect_chain.h>
```

头文件直接依赖：

| 类型 | 依赖 | 用途 |
|---|---|---|
| `#include` | `post_effect.h` | 由源码声明引入 |
| `#include` | `render_target.h` | 由源码声明引入 |
| `#include` | `fullscreen_quad.h` | 由源码声明引入 |
| `#include` | `../../message/print.hpp` | 由源码声明引入 |
| `#include` | `vector` | 由源码声明引入 |
| `#include` | `memory` | 由源码声明引入 |
| `#include` | `string` | 由源码声明引入 |
| `#include` | `algorithm` | 由源码声明引入 |

该模块为头文件声明，当前 `src/rhi` 中没有同名实现文件；链接目标由包含它的后端或 `mylib_rhi` 决定。

## 3. 类型定义

### `class effect_chain`

管理多个后处理效果的顺序应用，使用ping-pong缓冲优化

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `height_` | `uint32_t width_ = 0; uint32_t` | `0; fullscreen_quad quad_; render_target_pool pool_; render_target::ptr ping_target_; render_target::ptr pong_target_; std::vector<post_effect::ptr> effects_;` | 未提供说明 |

## 4. API 参考

### `effect_chain`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `~effect_chain()` | 无 | `析构` | 未提供说明 |
| `bool initialize(uint32_t width, uint32_t height)` | width: uint32_t, height: uint32_t | `bool` | 初始化效果链 |
| `void remove_effect(const std::string& name)` | name: const std::string& | `void` | 移除效果 |
| `effects_.clear(); print(MES::_inf, "<PostProcess::EffectChain> 清空所有效果"); } void move_effect(const std::string& name, size_t new_index)` | _inf: ); print(MES::, name: "<PostProcess::EffectChain> 清空所有效果"); } void move_effect(const std::string&, new_index: size_t | `effects_.` | 未提供说明 |
| `post_effect::ptr get_effect(const std::string& name) const` | name: const std::string& | `post_effect::ptr` | 获取效果 |
| `size_t get_effect_count() const` | 无 | `size_t` | 获取效果数量 |
| `void on_resize(uint32_t width, uint32_t height)` | width: uint32_t, height: uint32_t | `void` | 窗口大小变化 |
| `void enable_all()` | 无 | `void` | 启用所有效果 |
| `public: effect_chain() = default` | 无 | `public:` | 未提供说明 |
| `shutdown()` | 无 | `构造` | 未提供说明 |
| `bool initialize(uint32_t width, uint32_t height) { width_ = width; height_ = height; if (!quad_.initialize()) { print(MES::_err, "<PostProcess::EffectChain> 全屏四边形初始化失败"); return false; } ping_target_ = pool_.acquire(width, height); pong_target_ = pool_.acquire(width, height); if (!ping_target_ \|\| !pong_target_) { print(MES::_err, "<PostProcess::EffectChain> 渲染目标创建失败"); return false; } print(MES::_inf, "<PostProcess::EffectChain> 初始化完成: " + std::to_string(width) + "x" + std::to_string(height)); return true; }` | width: uint32_t, height_: uint32_t height) { width_ = width; = height; if (!quad_.initialize()) { print(MES::_err, ping_target_: "<PostProcess::EffectChain> 全屏四边形初始化失败"); return false; } = pool_.acquire(width, pong_target_: height); = pool_.acquire(width, _err: height); if (!ping_target_ \|\| !pong_target_) { print(MES::, _inf: "<PostProcess::EffectChain> 渲染目标创建失败"); return false; } print(MES::, "<PostProcess::EffectChain> 初始化完成: " + std::to_string(width) + "x" + std::to_string(height): "<PostProcess::EffectChain> 初始化完成: " + std::to_string(width) + "x" + std::to_string(height) | `bool` | 初始化效果链 |
| `print(MES::_err, "<PostProcess::EffectChain> 全屏四边形初始化失败")` | _err: MES::, "<PostProcess::EffectChain> 全屏四边形初始化失败": "<PostProcess::EffectChain> 全屏四边形初始化失败" | `构造` | 未提供说明 |
| `ping_target_ = pool_.acquire(width, height)` | width: width, height: height | `ping_target_ = pool_.` | 创建两个ping-pong渲染目标 |
| `print(MES::_err, "<PostProcess::EffectChain> 渲染目标创建失败")` | _err: MES::, "<PostProcess::EffectChain> 渲染目标创建失败": "<PostProcess::EffectChain> 渲染目标创建失败" | `构造` | 未提供说明 |
| `print(MES::_inf, "<PostProcess::EffectChain> 初始化完成: " + std::to_string(width) + "x" + std::to_string(height))` | _inf: MES::, "<PostProcess::EffectChain> 初始化完成: " + std::to_string(width) + "x" + std::to_string(height): "<PostProcess::EffectChain> 初始化完成: " + std::to_string(width) + "x" + std::to_string(height) | `构造` | 未提供说明 |
| `void shutdown() { for (auto& effect : effects_) { effect->shutdown(); } effects_.clear(); quad_.destroy(); pool_.release_all(); }` | ) { for (auto& effect : effects_) { effect->shutdown(); } effects_.clear(); quad_.destroy(); pool_.release_all(: ) { for (auto& effect : effects_) { effect->shutdown(); } effects_.clear(); quad_.destroy(); pool_.release_all( | `void` | 关闭效果链 |
| `effects_.clear()` | 无 | `effects_.` | 未提供说明 |
| `quad_.destroy()` | 无 | `quad_.` | 未提供说明 |
| `pool_.release_all()` | 无 | `pool_.` | 未提供说明 |
| `void add_effect(post_effect::ptr effect) { if (!effect) return; effect->initialize(&quad_); effects_.push_back(effect); print(MES::_inf, "<PostProcess::EffectChain> 添加效果: " + effect->get_name()); }` | post_effect::ptr effect) { if (!effect) return; effect->initialize(&quad_); effects_.push_back(effect); print(MES::_inf, "<PostProcess::EffectChain> 添加效果: " + effect->get_name(): post_effect::ptr effect) { if (!effect) return; effect->initialize(&quad_); effects_.push_back(effect); print(MES::_inf, "<PostProcess::EffectChain> 添加效果: " + effect->get_name() | `void` | 添加效果到链末尾 |
| `effect->initialize(&quad_)` | quad_: & | `effect->` | 未提供说明 |
| `effects_.push_back(effect)` | effect: effect | `effects_.` | 未提供说明 |
| `print(MES::_inf, "<PostProcess::EffectChain> 添加效果: " + effect->get_name())` | _inf: MES::, "<PostProcess::EffectChain> 添加效果: " + effect->get_name(): "<PostProcess::EffectChain> 添加效果: " + effect->get_name() | `构造` | 未提供说明 |
| `void remove_effect(const std::string& name) { auto it = std::find_if(effects_.begin(), effects_.end(), [&name](const post_effect::ptr& e) { return e->get_name() == name; }); if (it != effects_.end()) { (*it)->shutdown(); effects_.erase(it); print(MES::_inf, "<PostProcess::EffectChain> 移除效果: " + name); } }` | it: const std::string& name) { auto = std::find_if(effects_.begin(), effects_.end(): effects_.end(), [&name](const post_effect::ptr& e) { return e->get_name() == name; }); if (it !: [&name](const post_effect::ptr& e) { return e->get_name() == name; }); if (it ! = effects_.end()) { (*it)->shutdown(); effects_.erase(it); print(MES::_inf, "<PostProcess::EffectChain> 移除效果: " + name | `void` | 移除效果 |
| `auto it = std::find_if(effects_.begin(), effects_.end(), [&name](const post_effect::ptr& e) { return e->get_name() == name; })` | effects_.begin(): effects_.begin(), effects_.end(): effects_.end(), [&name](const post_effect::ptr& e) { return e->get_name() =: [&name](const post_effect::ptr& e) { return e->get_name() = = name; } | `auto it =` | 未提供说明 |
| `effects_.erase(it)` | it: it | `effects_.` | 未提供说明 |
| `print(MES::_inf, "<PostProcess::EffectChain> 移除效果: " + name)` | _inf: MES::, name: "<PostProcess::EffectChain> 移除效果: " + | `构造` | 未提供说明 |
| `void clear_effects() { for (auto& effect : effects_) { effect->shutdown(); } effects_.clear(); print(MES::_inf, "<PostProcess::EffectChain> 清空所有效果"); }` | ) { for (auto& effect : effects_) { effect->shutdown(); } effects_.clear(); print(MES::_inf, "<PostProcess::EffectChain> 清空所有效果": ) { for (auto& effect : effects_) { effect->shutdown(); } effects_.clear(); print(MES::_inf, "<PostProcess::EffectChain> 清空所有效果" | `void` | 清空所有效果 |
| `print(MES::_inf, "<PostProcess::EffectChain> 清空所有效果")` | _inf: MES::, "<PostProcess::EffectChain> 清空所有效果": "<PostProcess::EffectChain> 清空所有效果" | `构造` | 未提供说明 |
| `void move_effect(const std::string& name, size_t new_index) { auto it = std::find_if(effects_.begin(), effects_.end(), [&name](const post_effect::ptr& e) { return e->get_name() == name; }); if (it == effects_.end()) return; auto effect = *it; effects_.erase(it); if (new_index >= effects_.size()) { effects_.push_back(effect); } else { effects_.insert(effects_.begin() + new_index, effect); } }` | name: const std::string&, it: size_t new_index) { auto = std::find_if(effects_.begin(), effects_.end(): effects_.end(), [&name](const post_effect::ptr& e) { return e->get_name() == name; }); if (it == effects_.end()) return; auto effect = *it; effects_.erase(it); if (new_index >: [&name](const post_effect::ptr& e) { return e->get_name() == name; }); if (it == effects_.end()) return; auto effect = *it; effects_.erase(it); if (new_index > = effects_.size()) { effects_.push_back(effect); } else { effects_.insert(effects_.begin() + new_index, effect | `void` | 移动效果位置 |
| `effects_.insert(effects_.begin() + new_index, effect)` | new_index: effects_.begin() +, effect: effect | `effects_.` | 未提供说明 |
| `post_effect::ptr get_effect(const std::string& name) const { for (auto& e : effects_) { if (e->get_name() == name) return e; } return nullptr; }` | const std::string& name) const { for (auto& e : effects_) { if (e->get_name() =: const std::string& name) const { for (auto& e : effects_) { if (e->get_name() = = name | `post_effect::ptr` | 获取效果 |
| `const std::vector<post_effect::ptr>& get_effects() const { return effects_; }` | 无 | `const std::vector<post_effect::ptr>&` | 获取所有效果 |
| `size_t get_effect_count() const { return effects_.size(); }` | ) const { return effects_.size(: ) const { return effects_.size( | `size_t` | 获取效果数量 |
| `return effects_.size()` | 无 | `return effects_.` | 未提供说明 |
| `size_t get_enabled_count() const { size_t count = 0; for (auto& e : effects_) { if (e->is_enabled()) count++; } return count; }` | count: ) const { size_t = 0; for (auto& e : effects_) { if (e->is_enabled() | `size_t` | 计算启用的效果数 |
| `void process(GLuint input_texture_id, GLuint output_fbo = 0) { if (effects_.empty()) { blit_to_output(input_texture_id, output_fbo); return; } std::vector<post_effect*> enabled_effects; for (auto& e : effects_) { if (e->is_enabled()) { enabled_effects.push_back(e.get()); } } if (enabled_effects.empty()) { blit_to_output(input_texture_id, output_fbo); return; } bool use_ping = true; GLuint current_input = input_texture_id; for (size_t i = 0; i < enabled_effects.size(); ++i) { bool is_last = (i == enabled_effects.size() - 1); render_target::ptr target = use_ping ? ping_target_ : pong_target_; GLuint target_fbo = is_last ? output_fbo : target->get_fbo_id(); enabled_effects[i]->apply(current_input, target_fbo, width_, height_); if (!is_last) { current_input = target->get_color_texture_id(); use_ping = !use_ping; } } }` | input_texture_id: GLuint, output_fbo: GLuint = 0) { if (effects_.empty()) { blit_to_output(input_texture_id, current_input: output_fbo); return; } std::vector<post_effect*> enabled_effects; for (auto& e : effects_) { if (e->is_enabled()) { enabled_effects.push_back(e.get()); } } if (enabled_effects.empty()) { blit_to_output(input_texture_id, output_fbo); return; } bool use_ping = true; GLuint current_input = input_texture_id; for (size_t i = 0; i < enabled_effects.size(); ++i) { bool is_last = (i == enabled_effects.size() - 1); render_target::ptr target = use_ping ? ping_target_ : pong_target_; GLuint target_fbo = is_last ? output_fbo : target->get_fbo_id(); enabled_effects[i]->apply(current_input, target_fbo, width_, height_); if (!is_last) { = target->get_color_texture_id( | `void` | 处理渲染：将输入纹理经过所有效果处理后输出到output_fbo input_texture_id: 场景渲染结果的OpenGL纹理ID output_fbo: 最终输出帧缓冲区（0=默认帧缓冲区） |
| `blit_to_output(input_texture_id, output_fbo)` | input_texture_id: input_texture_id, output_fbo: output_fbo | `构造` | 没有效果，直接复制到输出 |
| `enabled_effects.push_back(e.get())` | e.get(): e.get() | `enabled_effects.` | 未提供说明 |
| `GLuint target_fbo = is_last ? output_fbo : target->get_fbo_id()` | 无 | `GLuint target_fbo = is_last ? output_fbo : target->` | 未提供说明 |
| `enabled_effects[i]->apply(current_input, target_fbo, width_, height_)` | current_input: current_input, target_fbo: target_fbo, width_: width_, height_: height_ | `enabled_effects[i]->` | 未提供说明 |
| `current_input = target->get_color_texture_id()` | 无 | `current_input = target->` | 未提供说明 |
| `void on_resize(uint32_t width, uint32_t height) { width_ = width; height_ = height; pool_.resize_all(width, height); for (auto& effect : effects_) { effect->on_resize(width, height); } }` | width: uint32_t, height_: uint32_t height) { width_ = width; = height; pool_.resize_all(width, height: height); for (auto& effect : effects_) { effect->on_resize(width, | `void` | 窗口大小变化 |
| `pool_.resize_all(width, height)` | width: width, height: height | `pool_.` | 未提供说明 |
| `effect->on_resize(width, height)` | width: width, height: height | `effect->` | 未提供说明 |
| `void disable_all() { for (auto& e : effects_) { e->set_enabled(false); } }` | false: ) { for (auto& e : effects_) { e->set_enabled( | `void` | 禁用所有效果 |
| `e->set_enabled(false)` | false: false | `e->` | 未提供说明 |
| `void enable_all() { for (auto& e : effects_) { e->set_enabled(true); } }` | true: ) { for (auto& e : effects_) { e->set_enabled( | `void` | 启用所有效果 |
| `e->set_enabled(true)` | true: true | `e->` | 未提供说明 |
| `private: void blit_to_output(GLuint input_texture_id, GLuint output_fbo) { if (output_fbo == 0) { quad_.render_with_texture(quad_.get_shader_program(), input_texture_id, 0, "u_screen_texture"); } else { GLint prev_read_fbo, prev_draw_fbo; glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &prev_read_fbo); glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &prev_draw_fbo); glBindFramebuffer(GL_READ_FRAMEBUFFER, ping_target_->get_fbo_id()); glFramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, input_texture_id, 0); glBindFramebuffer(GL_DRAW_FRAMEBUFFER, output_fbo); glBlitFramebuffer(0, 0, width_, height_, 0, 0, width_, height_, GL_COLOR_BUFFER_BIT, GL_NEAREST); glBindFramebuffer(GL_READ_FRAMEBUFFER, prev_read_fbo); glBindFramebuffer(GL_DRAW_FRAMEBUFFER, prev_draw_fbo); } }` | input_texture_id: GLuint, GLuint output_fbo) { if (output_fbo =: GLuint output_fbo) { if (output_fbo = = 0) { quad_.render_with_texture(quad_.get_shader_program(), input_texture_id: input_texture_id, 0: 0, GL_READ_FRAMEBUFFER_BINDING: "u_screen_texture"); } else { GLint prev_read_fbo, prev_draw_fbo; glGetIntegerv(, GL_DRAW_FRAMEBUFFER_BINDING: &prev_read_fbo); glGetIntegerv(, GL_READ_FRAMEBUFFER: &prev_draw_fbo); glBindFramebuffer(, prev_draw_fbo: ping_target_->get_fbo_id()); glFramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, input_texture_id, 0); glBindFramebuffer(GL_DRAW_FRAMEBUFFER, output_fbo); glBlitFramebuffer(0, 0, width_, height_, 0, 0, width_, height_, GL_COLOR_BUFFER_BIT, GL_NEAREST); glBindFramebuffer(GL_READ_FRAMEBUFFER, prev_read_fbo); glBindFramebuffer(GL_DRAW_FRAMEBUFFER, | `private: void` | 直接将输入纹理blit到输出 |
| `quad_.render_with_texture(quad_.get_shader_program(), input_texture_id, 0, "u_screen_texture")` | quad_.get_shader_program(): quad_.get_shader_program(), input_texture_id: input_texture_id, 0: 0, "u_screen_texture": "u_screen_texture" | `quad_.` | 输出到默认帧缓冲区，使用全屏四边形 |
| `glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &prev_read_fbo)` | GL_READ_FRAMEBUFFER_BINDING: GL_READ_FRAMEBUFFER_BINDING, prev_read_fbo: & | `构造` | 未提供说明 |
| `glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &prev_draw_fbo)` | GL_DRAW_FRAMEBUFFER_BINDING: GL_DRAW_FRAMEBUFFER_BINDING, prev_draw_fbo: & | `构造` | 未提供说明 |
| `glBindFramebuffer(GL_READ_FRAMEBUFFER, ping_target_->get_fbo_id())` | GL_READ_FRAMEBUFFER: GL_READ_FRAMEBUFFER, ping_target_->get_fbo_id(): ping_target_->get_fbo_id() | `构造` | 未提供说明 |
| `glFramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, input_texture_id, 0)` | GL_READ_FRAMEBUFFER: GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0: GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D: GL_TEXTURE_2D, input_texture_id: input_texture_id, 0: 0 | `构造` | 先将输入纹理附加到ping FBO的color attachment |
| `glBindFramebuffer(GL_DRAW_FRAMEBUFFER, output_fbo)` | GL_DRAW_FRAMEBUFFER: GL_DRAW_FRAMEBUFFER, output_fbo: output_fbo | `构造` | 未提供说明 |
| `glBlitFramebuffer(0, 0, width_, height_, 0, 0, width_, height_, GL_COLOR_BUFFER_BIT, GL_NEAREST)` | 0: 0, 0: 0, width_: width_, height_: height_, 0: 0, 0: 0, width_: width_, height_: height_, GL_COLOR_BUFFER_BIT: GL_COLOR_BUFFER_BIT, GL_NEAREST: GL_NEAREST | `构造` | 未提供说明 |
| `glBindFramebuffer(GL_READ_FRAMEBUFFER, prev_read_fbo)` | GL_READ_FRAMEBUFFER: GL_READ_FRAMEBUFFER, prev_read_fbo: prev_read_fbo | `构造` | 未提供说明 |
| `glBindFramebuffer(GL_DRAW_FRAMEBUFFER, prev_draw_fbo)` | GL_DRAW_FRAMEBUFFER: GL_DRAW_FRAMEBUFFER, prev_draw_fbo: prev_draw_fbo | `构造` | 未提供说明 |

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

