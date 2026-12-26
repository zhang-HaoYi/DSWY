# rhi_ui_texture_impl 模块手册

> 模块文件：include/UI/Window/backend/rhi/rhi_ui_texture_impl.h
> 实现文件：src/UI/rhi/rhi_ui_texture_impl.cpp
> 职责：RHI 后端的 ui_texture 实现，统一文件加载、像素创建、GL 纹理包装与 RHI 纹理托管
> 交叉链接：[rhi_ui_device.md §4](rhi_ui_device.md)、[glyph_atlas.md §4](glyph_atlas.md)、[../../core/ui_renderer.md §4](../../core/ui_renderer.md)

rhi_ui_texture_impl.h 定义两个 ui_texture 实现。rhi_ui_texture 是全功能版（五种构造来源，GL 与 RHI 双路径）；rhi_backed_ui_texture 是 Phase 4b 的纯 RHI 包装。公有头不暴露 GL 类型，GL 实现留在 .cpp。

> ⚠️ 使用前须知：包装已有 GL 纹理时 owns 参数决定析构是否删除，传错会双重释放或泄漏；create_rhi_texture 失败返回 nullptr 而构造函数本身不报错，判空不能省；get_rhi_texture 对纯 GL 路径返回 nullptr。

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

RHI 后端的纹理来源多样：图片文件、内存像素、空白占位、外部 GL 纹理（字形纹理）、RHI 设备创建的纹理。rhi_ui_texture 把这些来源统一到 ui_texture 接口，内部按优先级区分 RHI 路径（m_rhi_tex）与遗留 GL 路径（m_texture_id）。渲染器经 get_native_handle 取句柄做批次绑定。

## 2 引入方式与依赖

```cpp
#include "UI/Window/backend/rhi/rhi_ui_texture_impl.h"
```

依赖 ../../core/ui_renderer.h、ui_types.h、rhi/resources.h 与 string、memory、cstdint。GL 格式转换 to_gl_format 的实现位于 .cpp。

## 3 类型定义

| 类型 | 说明 |
|------|------|
| `rhi_ui_texture` | 全功能 ui_texture 实现，禁拷贝、支持移动。 |
| `rhi_backed_ui_texture` | Phase 4b 的纯 RHI 包装（构造收 unique_ptr<rhi::texture>），设备可用时渲染器优先使用。 |
| `create_rhi_texture(path)` / `create_rhi_texture_blank(w, h)` | 便捷工厂，无效时返回 nullptr。 |

## 4 API 参考

### 4.1 rhi_ui_texture 构造

| 构造 | 说明 |
|------|------|
| `rhi_ui_texture(const std::string& path)` | 从文件加载（stb_image 路径，见 .cpp）。 |
| `rhi_ui_texture(int w, int h, const uint8_t* pixels, texture_format = rgba8)` | 从原始像素创建。 |
| `rhi_ui_texture(int w, int h, texture_format = rgba8)` | 空纹理占位。 |
| `rhi_ui_texture(uint32_t texture_id, int w, int h, bool owns = false)` | 包装已有 GL 纹理，owns 控制析构是否删除。 |
| `rhi_ui_texture(std::unique_ptr<rhi::texture>, int w, int h, texture_format = rgba8)` | RHI 纹理托管（Step 8 统一双路径）。 |

### 4.2 rhi_ui_texture 成员

| 函数 | 说明 |
|------|------|
| `get_width/get_height/get_format` | 尺寸与格式。 |
| `bool update_data(const void*, int w, int h, texture_format)` | 更新像素（语义见 .cpp）。 |
| `void* get_native_handle()` | 原生句柄。 |
| `uint32_t get_gl_texture_id() const` | GL 纹理 ID（仅 GL 路径有效）。 |
| `bool is_valid()` / `set_owns_texture(bool)` / `const std::string& get_path()` | 有效性、所有权、来源路径。 |
| `rhi::texture* get_rhi_texture() const` | RHI 纹理，纯 GL 路径为 nullptr。 |
| `void bind(int slot = 0)` / `unbind(int slot = 0)` / `set_filter(bool linear)` | GL 绑定与过滤（.cpp）。 |
| `size_t get_memory_size() const` | 内存估算。 |

### 4.3 rhi_backed_ui_texture

构造 `rhi_backed_ui_texture(unique_ptr<rhi::texture>, w, h, fmt)`；get_width/height/format、update_data、get_native_handle、get_gl_texture_id、is_valid、get_rhi_texture、get_memory_size。无 bind 接口。

## 5 行为详解

五种来源的差异集中在所有权与句柄形态。包装 GL 纹理的构造默认 owns=false，析构不删纹理；其余构造创建的资源默认由对象管理。移动语义接管句柄与 m_rhi_tex，源对象置空。

优先级：m_rhi_tex 非空时走 RHI 路径（get_native_handle 返回 RHI 纹理原生句柄，如 ID3D12Resource*），否则走 GL 路径（get_gl_texture_id 返回 GLuint 转的 uint32_t）。渲染器的 get_texture_native_handle 依赖这个约定做批次纹理跟踪。

工厂函数的语义是"构造后自查"：create_rhi_texture 构造对象，is_valid 为 false 时返回 nullptr，对象本身不抛异常。load_from_file 的失败原因（文件缺失、解码失败）留在对象内部，is_valid 为 false。

rhi_backed_ui_texture 与 rhi_ui_texture 的 RHI 分支功能等价，区别是它完全不保留 GL 路径，成员更少。rhi_ui_device::create_texture 产出的是 rhi_ui_texture，字形图集内部用 rhi::texture 直接管理。

## 6 旧版兼容接口

无。GL 纹理 ID 的包装构造（uint32_t 版）本身就是兼容遗留 GL 字形纹理的入口。

## 7 完整示例

以下示例加载图片纹理并查询句柄。示例未编译运行。

```cpp
#include "UI/Window/backend/rhi/rhi_ui_texture_impl.h"

void load_image() {
    auto tex = ui::create_rhi_texture("assets/logo.png");
    if (!tex) return;                     // 失败返回 nullptr

    int w = tex->get_width();
    void* handle = tex->get_native_handle();
    (void)w; (void)handle;

    tex->set_filter(true);                // 线性过滤
}
```

## 8 常见问题

**get_gl_texture_id 返回 0？** 对象走的是 RHI 路径（m_rhi_tex 非空）或是无效纹理。先查 is_valid 与 get_rhi_texture。

**包装外部纹理后外部又释放了一次？** owns 参数没对齐。包装时传 owns=false（默认），由原持有者释放；若希望对象托管，传 true 并让持有者放弃释放。

**update_data 之后尺寸变了？** 尺寸与格式变化时的重建策略在 .cpp 的 create_from_pixels 里，更新后重新查询 get_width/get_height。
