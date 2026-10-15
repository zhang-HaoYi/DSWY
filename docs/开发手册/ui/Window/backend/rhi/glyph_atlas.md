# glyph_atlas 模块手册

> 模块文件：include/UI/Window/backend/rhi/glyph_atlas.h
> 实现文件：src/ui_rhi/glyph_atlas.cpp
> 职责：字形图集管理器，shelf packing 打包字形并维护 CPU 像素缓冲与 GPU 纹理
> 交叉链接：[rhi_ui_font_impl.md §5](rhi_ui_font_impl.md)、[rhi_ui_texture_impl.md §4](rhi_ui_texture_impl.md)、[shaders/ui_sdf_text_shader.md §5](shaders/ui_sdf_text_shader.md)

glyph_atlas 把多个字形打包装进一张纹理，文本渲染只需切换 UV 不需换纹理。打包用 shelf 算法（水平行分配），CPU 侧维护 RGBA 像素缓冲，脏时整体上传 GPU。

> ⚠️ 使用前须知：atlas_texture::update_data 恒返回 false，图集纹理不支持外部直接改写；pack_glyph 的 pixel_data 约定是 RGBA 格式；flush_to_gpu 需要活跃的 RHI 设备（rhi::set_active_device 设置），否则报错返回 false。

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

逐字形一张小纹理会让 draw_text 频繁切换纹理。图集把字形按行打包进一张大纹理，rhi_ui_font_impl 栅格化字形后经 pack_glyph 写入，渲染器按 UV 采样。默认 1024x1024 起步，可增长到 4096。

## 2 引入方式与依赖

```cpp
#include "UI/Window/backend/rhi/glyph_atlas.h"
```

依赖 ../../core/ui_renderer.h、ui_types.h、rhi/resources.h（rhi::texture）与 memory、vector、unordered_map、mutex、cstdint。

## 3 类型定义

| 类型 | 说明 |
|------|------|
| `atlas_texture` | ui_texture 实现，包装 rhi::texture。set_texture 注入纹理与尺寸；update_data 恒返回 false；get_rhi_texture 返回底层纹理。 |
| `glyph_uv` | u0、v0（左上）、u1、v1（右下）。 |
| `atlas_glyph_entry` | uv、x/y（像素位置）、width/height、x_offset/y_offset、advance_x。 |
| `glyph_atlas::config` | initial_width/height（1024）、max_width/height（4096）、padding（2）、allow_growth（true）。 |
| `glyph_atlas` | 图集管理器，禁拷贝。 |

## 4 API 参考

| 函数 | 说明 |
|------|------|
| `explicit glyph_atlas(const config& = {})` | 构造（实现于 .cpp）。 |
| `bool pack_glyph(char32_t, w, h, x_offset, y_offset, advance_x, const uint8_t* pixel_data, atlas_glyph_entry& out)` | 打包 RGBA 字形，成功写 out 并返回 true。 |
| `const atlas_glyph_entry* get_glyph(char32_t) const` | 查已打包字形，未命中返回 nullptr。 |
| `rhi::texture* get_texture() const` | 取图集纹理（可能为空，flush 后创建）。 |
| `int get_width()/get_height() const` | 图集尺寸。 |
| `float get_usage_ratio() const` | 已用空间百分比。 |
| `size_t get_glyph_count() const` | 已打包字形数。 |
| `void clear()` | 清空图集与字形表。 |
| `bool flush_to_gpu()` | 把脏数据上传 GPU，有上传返回 true。 |
| `const uint8_t* get_pixels() const` | 只读 CPU 像素缓冲。 |

## 5 行为详解

pack_glyph 流程（.cpp）：先按 config.padding 计算带间距的 padded_width/height，在现有 shelf 里试分配（try_allocate_in_shelf），失败则建新 shelf（create_new_shelf），仍放不下且 allow_growth 时增长图集（grow_atlas，重排后 rebuild_texture）。成功后把 RGBA 像素写进 m_pixels 对应区域，登记 atlas_glyph_entry，置脏标。

shelf 结构记录行的 y、height、current_x（下一个空位）与行内最大字形高。分配是首次适应，行高固定为该行首字形高度，字形高度超过行高会换行。

flush_to_gpu 检查活跃 RHI 设备：无设备打印 "<GlyphAtlas> flush_to_gpu: 无活动 RHI 设备" 并返回 false；有设备则创建或更新纹理（失败打印含后端类型的错误）。成功上传后清脏标并打印统计日志。get_texture 返回的指针在增长重建后会变化。

atlas_texture 的 update_data 恒返回 false，图集的写入只能经 pack_glyph 加 flush_to_gpu，外部直接覆写会破坏打包布局与 UV。

## 6 旧版兼容接口

无。

## 7 完整示例

以下示例打包两个字形并上传。示例未编译运行。

```cpp
#include "UI/Window/backend/rhi/glyph_atlas.h"

void pack_demo(const uint8_t* rgba_a, const uint8_t* rgba_b) {
    ui::glyph_atlas atlas;
    ui::atlas_glyph_entry entry;

    if (atlas.pack_glyph(U'A', 8, 12, 0, -2, 8, rgba_a, entry)) {
        // entry.uv 可用于绘制
    }
    atlas.pack_glyph(U'B', 8, 12, 0, -2, 8, rgba_b, entry);

    if (atlas.flush_to_gpu()) {
        auto* tex = atlas.get_texture();
        (void)tex;
    }
}
```

## 8 常见问题

**flush_to_gpu 返回 false？** 当前没有活跃的 RHI 设备。先 rhi::set_active_device(...) 再上传。

**字形边缘互相渗透？** config.padding 默认 2 像素，大字号或 SDF spread 大时不够。构造时调大 padding。

**增长后旧的纹理指针还能用？** 不能。grow_atlas 会 rebuild_texture，旧指针失效，每次取纹理都走 get_texture。
