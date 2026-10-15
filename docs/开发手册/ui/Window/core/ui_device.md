# ui_device 模块手册

> 模块文件：include/UI/Window/core/ui_device.h
> 职责：定义 GPU 资源设备抽象，负责纹理与字体的创建和资源统计
> 交叉链接：[ui_renderer.md §4](ui_renderer.md)、[ui_context.md §4](ui_context.md)、[font_manager.md §4](font_manager.md)

ui_device.h 是资源创建层的契约。控件和管理器通过它创建纹理、加载图片、创建字体并拿到渲染器，不接触任何平台 API。具体实现随渲染后端（SDL2、RHI 等）提供。

> ⚠️ 使用前须知：get_default_font 带默认实现返回 nullptr，后端不覆盖时调用方拿到空指针；ui_device_creator 是标注为保留兼容的别名，新的注册机制应直接对接后端注册表。

## 目录

- [1 模块定位](#1-模块定位)
- [2 引入方式与依赖](#2-引入方式与依赖)
- [3 类型定义](#3-类型定义)
- [4 API 参考](#4-api-参考)
- [5 行为详解](#5-行为详解)
- [6 旧版兼容接口](#6-旧版兼容接口)
- [7 完整示例](#7-完整示例)
- [8 常见问题](#8-常见问题)

## 1 模块定位

ui_device 处在 ui_context 与 ui_renderer 之间：上下文持有设备，设备产出纹理与字体并暴露渲染器。资源统计（纹理数、字体数、显存或内存占用）与设备信息（名称、后端类型、特性查询）也归它管。[font_manager.md](font_manager.md) 正是持有 ui_device* 来按需创建字体的。

## 2 引入方式与依赖

```cpp
#include "UI/Window/core/ui_device.h"
```

依赖 ui_types.h、ui_renderer.h、memory。ui_device_creator 别名用到 std::function，由上层头文件传递包含。

## 3 类型定义

| 类型 | 说明 |
|------|------|
| `ui_device` | 纯虚设备接口，见第 4 节。 |
| `ui_device_creator` | std::function<std::unique_ptr<ui_device>()>，注释标注为向后兼容保留。 |

## 4 API 参考

### 4.1 资源创建

| 函数 | 说明 |
|------|------|
| `std::unique_ptr<ui_texture> create_texture(int w, int h, texture_format)` | 创建空纹理。 |
| `std::unique_ptr<ui_texture> load_texture(const std::string& path)` | 从文件加载纹理。 |
| `std::unique_ptr<ui_font> create_font(const std::string& path, int size)` | 从字体文件创建。 |
| `std::unique_ptr<ui_font> create_default_font(int size)` | 创建后端默认字体。 |
| `ui_font* get_default_font()` | 返回默认字体裸指针（不拥有所有权），默认实现返回 nullptr。 |

### 4.2 渲染器与统计

| 函数 | 说明 |
|------|------|
| `ui_renderer* get_renderer()` | 取渲染器。 |
| `size_t get_texture_count() const` / `get_font_count() const` | 当前资源计数。 |
| `size_t get_memory_usage() const` | 内存占用（字节）。 |

### 4.3 设备信息

| 函数 | 说明 |
|------|------|
| `std::string get_device_name() const` | 设备名称。 |
| `ui_backend_type get_backend_type() const` | 后端类型。 |
| `bool is_feature_supported(const std::string& feature) const` | 按名称查询特性是否支持，特性字符串集合由后端定义。 |

## 5 行为详解

所有创建函数返回 unique_ptr，所有权交给调用方。只有 get_default_font 返回裸指针且不接管所有权，它的用途是给不需要管理生命周期的快速路径（例如 [text_metrics.md](text_metrics.md) 的度量调用）提供字体。默认实现返回 nullptr，调用前判空。

资源统计的口径由后端实现定义。get_memory_usage 对离散 GPU 后端可能只统计暂存与软件副本，具体以后端手册为准。is_feature_supported 的 feature 是自由字符串，本层不定义命名规范。

ui_device_creator 仅是类型别名，注册与查找逻辑在后端注册表（backend_registry）中，见 [../backend](../backend) 分支。

## 6 旧版兼容接口

`using ui_device_creator = std::function<std::unique_ptr<ui_device>()>;` 保留用于向后兼容，注释建议新代码不再依赖。

## 7 完整示例

以下示例通过设备创建纹理与字体并查询统计。示例未编译运行。

```cpp
#include "UI/Window/core/ui_device.h"

void load_assets(ui_device* dev) {
    auto texture = dev->load_texture("assets/logo.png");
    auto font = dev->create_font("assets/fonts/consola.ttf", 14);

    if (dev->is_feature_supported("rounded_rect_sdf")) {
        // 走 shader SDF 圆角路径
    }

    size_t textures = dev->get_texture_count();
    (void)textures;
}
```

## 8 常见问题

**get_default_font 为什么返回 nullptr？** 它是带默认实现的可选接口，返回 nullptr 表示后端未提供默认字体。改用 create_default_font(size) 或先经 font_manager 注册。

**create_texture 之后需要手动释放吗？** 不需要。返回的是 unique_ptr，离开作用域自动释放，后端在析构里回收 GPU 资源。

**is_feature_supported 有哪些标准特性名？** 本层没有规定。各后端自定义字符串，请查对应后端的手册。
