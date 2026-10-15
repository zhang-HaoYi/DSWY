# image 手册

> 模块文件：`include/UI/Window/control/model/image.h`（声明与实现同文件，全部内联）
> 职责：提供图片控件 image，支持纹理注入、多种缩放模式与 tint 染色
> 交叉链接：[base.md §4](../base.md)、[ui_types.md §4](../../core/ui_types.md)、[style.md §3](../../core/style.md)

- [1 模块定位](#1-模块定位)
- [2 引入方式与依赖](#2-引入方式与依赖)
- [3 类型定义](#3-类型定义)
- [4 API 参考](#4-api-参考)
- [5 行为详解](#5-行为详解)
- [6 旧版兼容接口](#6-旧版兼容接口)
- [7 完整示例](#7-完整示例)
- [8 常见问题](#8-常见问题)

## 1 模块定位

image 在指定矩形内绘制一张 ui_texture，支持 stretch、fit、fill、center 四种 ui_scale_mode 缩放模式，可叠加 tint 染色与圆角背景。纹理来源有两种：shared_ptr 共享所有权的现代接口，以及裸指针的旧接口。控件类型为 `control_type::image`，实现全部在头文件内。

## 2 引入方式与依赖

```cpp
#include <UI/Window/control/model/image.h>
```

依赖 `control/base.h`、`control/model/layout.h`、`utils/color.h`、`core/font_manager.h`、`core/style.h`、`core/ui_types.h`（ui_scale_mode）。纹理对象 ui_texture 由渲染后端提供，本控件只保存引用。经 `mylib_ui_core` 目标使用。

## 3 类型定义

`ui::control::image_style`，继承 ui::style：

| 字段 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| fallback_color | color | transparent | 无纹理时的占位底色，透明时 apply_image_theme 取 surface_variant |
| tint_color | color | transparent | 染色，透明表示不染色 |
| apply_image_theme() | 成员函数 |  | alpha 为 0 的 fallback 填 surface_variant，border_radius 取主题 metrics().border_radius_sm |

继承自 ui::style 的 bg_color、border_color 在该样式里默认透明，即无纹理外的常规绘制不铺底色。

## 4 API 参考

### class ui::control::image

| 接口 | 签名 | 说明 |
| --- | --- | --- |
| 静态类型 | `static constexpr control_type get_static_type()` | 返回 control_type::image |
| 工厂 | `static control_base* create()` | 返回 new image |
| 类型 | `control_type get_type() const override` | 返回 control_type::image |
| 设纹理（新） | `void set_texture(std::shared_ptr<ui_texture> tex)` | 共享所有权，同时清空 path_ |
| 设纹理（旧） | `void set_texture(ui_texture* tex)` | 裸指针，不获取所有权，释放旧 shared_ptr |
| 取纹理 | `ui_texture* get_texture() const` | 优先返回 shared_ptr，其次 raw_texture_ |
| 记录路径 | `void load_from_file(const std::string& filepath)` | 仅记录路径，见 ⚠️ |
| 取路径 | `const std::string& path() const` | 最近一次 load_from_file 的路径 |
| 设缩放 | `void set_scale_mode(ui_scale_mode mode)` | 默认 fit |
| 取缩放 | `ui_scale_mode scale_mode() const` |  |
| 设源区域 | `void set_source_rect(const rect& src)` | 见 ⚠️，当前渲染不使用 |
| 取源区域 | `const rect& source_rect() const` |  |
| 有源区域 | `bool has_source_rect() const` |  |
| 清源区域 | `void clear_source_rect()` | 只复位标志 |
| 设样式 | `void set_style(const image_style& s)` | 整体替换 |
| 取样式 | `image_style& get_style()` / `const image_style& get_style() const` | 可直接改字段 |
| 渲染 | `void render(ui_renderer* renderer) override` | 绘制占位或图片 |
| 计算目标区 | `rect calc_dst_rect(ui_texture* tex)`（protected） | 按 scale_mode 返回绘制矩形 |

## 5 行为详解

render 的流程固定。先调用 style_.apply_image_theme() 补默认色并刷新圆角。没有纹理且没有路径时，用 fallback_color 与 border_color 画一个圆角占位矩形后返回。有路径但没有纹理时同样画占位（源码明确暂不支持自动加载）。有纹理时先 calc_dst_rect 得到目标矩形，再画一层 bounds_ 范围的圆角背景（bg_color、border_color，border_width 大于 0 时描边 1 像素），随后 push_scissor(dst) 裁剪并调用 renderer->draw_image(tex, dst, scale_mode_, 0.0f, style_.tint_color)，最后 pop_scissor。

calc_dst_rect 的实现假定纹理宽高与 bounds_ 相同。基于这个假定，stretch 直接返回 bounds_；fit 与 fill 的宽高比比较结果恒相等，走的分支最终仍返回 bounds_；center 返回以 tex_w、tex_h（等于 bounds 宽高）居中的矩形。四种模式在当前实现下给出的目标矩形实际一致。

> ⚠️ load_from_file 只把路径写进 path_ 并清掉已有纹理，不读文件、不建纹理。要显示图片必须调用 set_texture 提供 ui_texture，load_from_file 仅作为路径记录。

> ⚠️ set_source_rect、has_source_rect、clear_source_rect 只维护 source_rect_ 与标志，render 调用 draw_image 时没有传源区域。截取图片局部的功能当前不生效。

> ⚠️ calc_dst_rect 不读取纹理的真实尺寸，注释写明是简化实现。异形容器中 fit 与 fill 不会做真实的等比缩放。

> ⚠️ 裸指针版本不获取所有权。外部释放纹理后 get_texture 返回悬垂指针，生命周期由调用方保证。

## 6 旧版兼容接口

set_texture(ui_texture*) 与 get_texture 的裸指针路径是旧接口，保留兼容。新代码用 shared_ptr 版本，控件持有共享引用，避免外部先释放。两个 set_texture 重载并存时以最后一次调用为准。

## 7 完整示例

```cpp
#include <UI/Window/control/model/image.h>

ui::control::image img;
img.set_position(20, 20);
img.set_size(160, 90);

// 纹理由渲染后端创建，这里假定 device 已能建纹理
std::shared_ptr<ui::ui_texture> tex = device->create_texture_shared("logo.png");
img.set_texture(tex);
img.set_scale_mode(ui::ui_scale_mode::fit);

ui::control::image_style st;
st.tint_color = ui::color(255, 255, 255, 255);
img.set_style(st);

img.render(renderer);   // 按 fit 绘制 logo，无染色遮罩
```

示例未编译运行。

## 8 常见问题

**load_from_file 之后为什么不显示图片？**
该函数只记路径。纹理要通过 set_texture 交给控件，或由外部先加载成 ui_texture 再注入。

**fit 和 fill 有区别吗？**
当前实现里两者都返回 bounds_ 矩形。calc_dst_rect 假定纹理尺寸等于控件尺寸，等比缩放逻辑实际不会被触发。

**tint_color 什么时候生效？**
render 把 style_.tint_color 直接传给 draw_image 的染色参数。透明色表示不染色，实色会按渲染后端的规则叠加。
