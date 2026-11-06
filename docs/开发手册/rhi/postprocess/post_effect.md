# post_effect

> 模块文件：`include/rhi/postprocess/post_effect.h`（声明） / 无独立 `.cpp`
> 职责：定义 effect_param、post_effect 等接口。
> 交叉链接：[rhi 分支总览](../README.md)

## 目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [常见问题](#6-常见问题)

## 1. 模块定位

`include/rhi/postprocess/post_effect.h` 的职责是：定义 effect_param、post_effect 等接口。

| 边界对象 | 本模块负责 | 与相邻模块的关系 |
|---|---|---|
| `effect_param` | 后处理效果参数 | 具体后端或调用方按接口使用 |
| `post_effect` | 所有具体效果（色调映射、泛光、色彩校正等）都继承此类 | 具体后端或调用方按接口使用 |

设计要点：

- `effect_param`：后处理效果参数
- `post_effect`：所有具体效果（色调映射、泛光、色彩校正等）都继承此类

## 2. 引入方式与依赖

引入路径：

```cpp
#include <rhi/postprocess/post_effect.h>
```

头文件直接依赖：

| 类型 | 依赖 | 用途 |
|---|---|---|
| `#include` | `render_target.h` | 由源码声明引入 |
| `#include` | `fullscreen_quad.h` | 由源码声明引入 |
| `#include` | `../../message/print.hpp` | 由源码声明引入 |
| `#include` | `string` | 由源码声明引入 |
| `#include` | `memory` | 由源码声明引入 |
| `#include` | `functional` | 由源码声明引入 |
| `#include` | `unordered_map` | 由源码声明引入 |
| `#include` | `any` | 由源码声明引入 |

该模块为头文件声明，当前 `src/rhi` 中没有同名实现文件；链接目标由包含它的后端或 `mylib_rhi` 决定。

## 3. 类型定义

### `effect_quality`

后处理效果质量级别

| 枚举值 | 取值 | 含义或说明 |
|---|---:|---|
| `low` | `0` | 低质量（移动端/性能优先） |
| `medium` | `1` | 中等质量（默认） |
| `high` | `2` | 高质量 |
| `ultra` | `3` | 超高质量（离线渲染） |

### `param_type`

后处理效果参数类型

| 枚举值 | 取值 | 含义或说明 |
|---|---:|---|
| `float_val` | `0` | 未提供说明 |
| `int_val` | `1` | 未提供说明 |
| `bool_val` | `2` | 未提供说明 |
| `vec2_val` | `3` | 未提供说明 |
| `vec3_val` | `4` | 未提供说明 |
| `vec4_val` | `5` | 未提供说明 |
| `string_val` | `6` | 未提供说明 |

### `struct effect_param`

后处理效果参数

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `name` | `std::string` | `见定义` | 参数名称 |
| `type` | `param_type` | `见定义` | 参数类型 |
| `value` | `std::any` | `见定义` | 参数值 |
| `min_val` | `float` | `0.0f` | 最小值（数值类型） |
| `max_val` | `float` | `1.0f` | 最大值（数值类型） |
| `description` | `std::string` | `见定义` | 参数描述 |

### `class post_effect`

所有具体效果（色调映射、泛光、色彩校正等）都继承此类

无公开字段。

## 4. API 参考

### `effect_param`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `static effect_param make_float(const std::string& name, float value, float min_v = 0.0f, float max_v = 1.0f, const std::string& desc = "")` | name: const std::string&, value: float, min_v: float = 0.0f, max_v: float = 1.0f, desc: const std::string& = "" | `effect_param` | 创建浮点参数 |
| `static effect_param make_bool(const std::string& name, bool value, const std::string& desc = "")` | name: const std::string&, value: bool, desc: const std::string& = "" | `effect_param` | 创建布尔参数 |
| `float as_float() const { return std::any_cast<float>(value); }` | value: ) const { return std::any_cast<float>( | `float` | 获取浮点值 |
| `bool as_bool() const { return std::any_cast<bool>(value); }` | value: ) const { return std::any_cast<bool>( | `bool` | 获取布尔值 |

### `post_effect`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `post_effect(const std::string& name = "unnamed_effect") : name_(name), enabled_(true), quality_(effect_quality::medium)` | name: const std::string& = "unnamed_effect") : name_(name), enabled_(true), quality_(effect_quality::medium | `构造` | 未提供说明 |
| `virtual ~post_effect() = default; const std::string& get_name() const` | 无 | `析构` | 未提供说明 |
| `const std::unordered_map<std::string, effect_param>& get_params() const` | 无 | `const std::unordered_map<std::string, effect_param>&` | 获取所有参数 |
| `const std::string& get_name() const { return name_; }` | 无 | `const std::string&` | 获取效果名称 |
| `void set_enabled(bool enabled) { enabled_ = enabled; }` | enabled: bool | `void` | 启用/禁用效果 |
| `bool is_enabled() const { return enabled_; }` | 无 | `bool` | 未提供说明 |
| `void set_quality(effect_quality quality) { quality_ = quality; }` | quality: effect_quality | `void` | 设置质量级别 |
| `effect_quality get_quality() const { return quality_; }` | 无 | `effect_quality` | 未提供说明 |
| `template<typename T> void set_param(const std::string& name, const T& value) { auto it = params_.find(name); if (it != params_.end()) { it->second.value = value; } }` | name: const std::string&, const T& value) { auto it = params_.find(name); if (it !: const T& value) { auto it = params_.find(name); if (it ! = params_.end() | `template<typename T> void` | 未提供说明 |
| `auto it = params_.find(name)` | name: name | `auto it = params_.` | 未提供说明 |
| `const effect_param* get_param(const std::string& name) const { auto it = params_.find(name); return it != params_.end() ? &it->second : nullptr; }` | const std::string& name) const { auto it = params_.find(name); return it !: const std::string& name) const { auto it = params_.find(name); return it ! = params_.end( | `const effect_param*` | 获取参数 |
| `virtual bool initialize(fullscreen_quad* quad) { quad_ = quad; return true; }` | quad: fullscreen_quad* | `bool` | 初始化效果（创建着色器、设置资源等） |
| `virtual void apply(GLuint input_texture_id, GLuint output_fbo, uint32_t width, uint32_t height) = 0` | input_texture_id: GLuint, output_fbo: GLuint, width: uint32_t, height: uint32_t | `void` | 应用效果：从输入纹理读取，渲染到输出帧缓冲区 input_texture_id: 输入场景颜色纹理的OpenGL ID output_fbo: 输出帧缓冲区ID（0表示默认帧缓冲区） width/height: 渲染目标尺寸 |
| `virtual void shutdown() {}` | 无 | `void` | 关闭效果（释放资源） |
| `virtual void on_resize(uint32_t , uint32_t ) {}` | uint32_t: uint32_t, uint32_t: uint32_t | `void` | 窗口大小变化时调用 |
| `protected: void register_param(const effect_param& param) { params_[param.name] = param; }` | param: const effect_param& | `protected: void` | 注册参数 |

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

