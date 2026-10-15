# image_popup 手册

> 模块文件：`include/UI/Window/control/model/image_popup.h`（声明与实现同文件，全部内联）
> 职责：提供弹出式图片窗口控件 image_popup，带标题栏与关闭按钮，图片等比缩放居中显示
> 交叉链接：[base.md §4](../base.md)、[font_manager.md §4](../../core/font_manager.md)、[ui_device.md §4](../../core/ui_device.md)

- [1 模块定位](#1-模块定位)
- [2 引入方式与依赖](#2-引入方式与依赖)
- [3 类型定义](#3-类型定义)
- [4 API 参考](#4-api-参考)
- [5 行为详解](#5-行为详解)
- [6 旧版兼容接口](#6-旧版兼容接口)
- [7 完整示例](#7-完整示例)
- [8 常见问题](#8-常见问题)

## 1 模块定位

image_popup 把一张图片放进带标题栏的浮层窗口，典型用途是相机实时预览、截图查看。标题栏含标题文字与右侧关闭按钮，点击 X 只隐藏控件并触发 on_close，不销毁对象。图片数据由外部用 set_image_rgb 或 set_image_rgba 喂入，内部持有 ui_texture（rgba8），尺寸变化时重建纹理，尺寸不变时只做整块数据上传。控件类型为 `control_type::image_popup`，实现全部在头文件内。

## 2 引入方式与依赖

```cpp
#include <UI/Window/control/model/image_popup.h>
```

依赖 `control/base.h`、`utils/color.h`、`core/font_manager.h`、`core/style.h`。纹理创建需要 ui_device：优先用 set_device 注入的设备，缺省走 font_manager::instance().get_device()，与 canvas 的约定一致。经 `mylib_ui_core` 目标使用。

## 3 类型定义

本模块没有独立结构体。回调别名 close_handler 为 `std::function<void()>`。图片像素约定：set_image_rgb 收 3 通道紧密排列的 uint8_t 缓冲，内部补 alpha 255 转成 RGBA；set_image_rgba 收 4 通道缓冲直接拷贝。纹理格式固定为 texture_format::rgba8。

## 4 API 参考

### class ui::control::image_popup

| 接口 | 签名 | 说明 |
| --- | --- | --- |
| 静态类型 | `static constexpr control_type get_static_type()` | 返回 control_type::image_popup |
| 工厂 | `static control_base* create()` | 返回 new image_popup |
| 类型 | `control_type get_type() const override` | 返回 control_type::image_popup |
| 设备注入 | `void set_device(ui_device* dev)` | 缺省用 font_manager 的设备 |
| 喂 RGB | `bool set_image_rgb(const uint8_t* rgb, int w, int h)` | 转 RGBA 后提交 |
| 喂 RGBA | `bool set_image_rgba(const uint8_t* rgba, int w, int h)` | 直接拷贝后提交 |
| 图像尺寸 | `int image_width() const` / `int image_height() const` |  |
| 有无图 | `bool has_image() const` | 纹理是否已建 |
| 关闭回调 | `void on_close(close_handler handler)` | 点 X 时触发 |
| 标题 | `void set_title(const std::string&)` / `const std::string& get_title() const` | 默认"图片" |
| 背景/边框 | `void set_background_color(const color&)` / `set_border_color(const color&)` override |  |
| 标题栏配色 | `void set_titlebar_color` / `set_title_color` / `set_close_color(const color&)` |  |
| 标题栏高 | `void set_titlebar_height(int h)` | 下限 20，默认 28 |
| 渲染 | `void render(ui_renderer* renderer) override` |  |
| 鼠标 | `bool on_mouse_down` / `on_mouse_move` / `on_mouse_up(ui_event&)` override | 关闭按钮与事件拦截 |

## 5 行为详解

set_image_rgb 先把 3 通道像素扩成 RGBA 存进 m_rgba，set_image_rgba 直接整块拷贝，两者最后都走 commit_image。commit_image 取设备（显式注入优先），在没有纹理或尺寸变化时调用 dev->create_texture(w, h, rgba8) 重建，然后置 m_dirty。渲染时若 m_dirty 为 true 就调用纹理的 update_data 上传整块数据，上传成功才清脏标，失败下帧继续重试。

渲染顺序：2 像素描边的整体背景（源码注明 1 像素图元在 GL 下会因半像素对齐丢失），标题栏矩形，标题文字（左侧 10 像素，垂直居中偏上 2 像素），关闭按钮（标题栏右侧正方形，hover 时铺红色高亮底，两条对角线画 X），最后是图片区。图片区在标题栏以下，按 min(区宽/图宽, 区高/图高) 等比缩放并居中，用 draw_texture 绘制。

事件处理：on_mouse_down 在关闭按钮内且 button 为 1 时 set_visible(false) 并触发 on_close；其余情况一律返回 true，弹窗内的按下不会穿透到底层控件。on_mouse_move 只维护关闭按钮的 hover 状态。on_mouse_up 返回 true 拦截抬起。

> ⚠️ 点击关闭按钮只是 set_visible(false)。控件对象、纹理与图片数据都保留，再次 set_visible(true) 可复用；要释放资源需销毁控件本身。

> ⚠️ on_mouse_down 对可见启用状态下的所有按下返回 true。弹窗挡在别的控件上时会吞掉这些控件的点击，这是浮层的预期行为，但不要把它放在不需要拦截的区域。

> ⚠️ 上传是整块重传。每帧喂新图时每帧一次 update_data，分辨率大时带宽敏感；commit_image 失败（无设备）会打 <UI_ImagePopup> 错误日志并返回 false。

## 6 旧版兼容接口

set_background_color 与 set_border_color 覆盖基类接口，颜色落在控件自身成员上。设备获取沿用 canvas 的约定：set_device 显式注入优先，缺省从 font_manager 取，旧代码不调 set_device 也能工作（前提是 font_manager 已注册设备）。

## 7 完整示例

```cpp
#include <UI/Window/control/model/image_popup.h>

ui::control::image_popup popup;
popup.set_position(100, 80);
popup.set_size(640, 480);
popup.set_title("摄像头预览");
popup.on_close([] { /* 弹窗被关闭 */ });

// 假定 cam_frame 是 640x480 的 RGB 缓冲
popup.set_image_rgb(cam_frame, 640, 480);

// 主循环中每帧喂新帧并渲染
popup.set_image_rgb(cam_frame, 640, 480);
popup.render(renderer);

popup.set_visible(false);   // 手动隐藏，不触发 on_close
```

示例未编译运行。

## 8 常见问题

**为什么图片显示不出来？**
先看 has_image。返回 false 说明纹理没建成，通常是 commit_image 找不到 ui_device。用 set_device 显式注入设备再喂图。

**关闭后还能再打开吗？**
能。点 X 只隐藏，set_visible(true) 即可复用，标题与纹理都还在。

**喂图的宽高能变吗？**
能。尺寸变化时纹理自动重建，上传路径相同。变化瞬间会有一次创建开销。
