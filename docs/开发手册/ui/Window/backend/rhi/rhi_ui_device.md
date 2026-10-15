# rhi_ui_device 模块手册

> 模块文件：include/UI/Window/backend/rhi/rhi_ui_device.h
> 职责：RHI 后端的 ui_device 实现，管理纹理与字体资源的创建与统计
> 交叉链接：[rhi_ui_texture_impl.md §4](rhi_ui_texture_impl.md)、[rhi_ui_font_impl.md §4](rhi_ui_font_impl.md)、[../../core/ui_device.md §4](../../core/ui_device.md)

rhi_ui_device 继承 ui_device，资源创建全部落到 rhi_ui_texture 与 rhi_ui_font_impl。计数器受互斥锁保护，构造时向日志打印设备初始化信息。

> ⚠️ 使用前须知：纹理与字体计数只增不减，销毁资源不回调设备，统计数字随时间单调增长；create_default_font 与 create_font 失败返回 nullptr，而同名 SDL2 设备的对应接口抛异常，两个后端语义不一致；get_backend_type 固定返回 opengl，即使注入的渲染器服务于 DX12。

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

设备是资源工厂：控件要图片就 load_texture，要文字就 create_font。RHI 路径的设备把 stb 加载（纹理）与 stb_truetype（字体）接到 ui_device 接口，同时统计数量与内存占用，给 [../../core/font_manager.md](../../core/font_manager.md) 提供 create_default_font 入口。

## 2 引入方式与依赖

```cpp
#include "UI/Window/backend/rhi/rhi_ui_device.h"
```

依赖 ../../core/ui_device.h、ui_renderer.h、rhi_ui_texture_impl.h、rhi_ui_font_impl.h、message/print.hpp 与 memory、unordered_map、string、mutex。

## 3 类型定义

类 rhi_ui_device，无公开数据类型。私有：m_renderer（裸指针，不拥有）、m_default_font（rhi_ui_font_impl 内嵌实例）、m_default_font_loaded、m_device_name（"RHI UI Device"）、两把互斥锁与计数器（m_texture_count、m_total_memory、m_font_count）。

## 4 API 参考

| 函数 | 说明 |
|------|------|
| `rhi_ui_device()` | 构造并打印 "<RHI_Device> 设备初始化完成"。 |
| `create_texture(w, h, format)` | w/h 须大于 0，否则打印错误返回 nullptr；成功计数并累加内存。 |
| `load_texture(path)` | rhi_ui_texture(path)，无效返回 nullptr。 |
| `create_font(path, size)` | rhi_ui_font_impl::load，失败返回 nullptr。 |
| `create_default_font(size)` | load("", size)，失败返回 nullptr。 |
| `get_default_font()` | 懒加载字号 16 的 m_default_font，返回内部指针（不拥有）。 |
| `get_renderer()` | 返回 set_renderer 注入的渲染器。 |
| `get_texture_count()/get_font_count()/get_memory_usage()` | 统计（加锁读取）。 |
| `get_device_name()` | "RHI UI Device"。 |
| `get_backend_type()` | 固定 ui_backend_type::opengl。 |
| `is_feature_supported(feature)` | texture_2d、font_rendering、image_loading、alpha_blending 为 true，其余 false。 |
| `set_renderer(ui_renderer*)` | 注入渲染器，设备不拥有。 |
| `get_default_font_impl()` | 返回 &m_default_font，供需要实现细节的调用方。 |

## 5 行为详解

资源创建的失败语义是返回 nullptr 并在必要处打印日志，不抛异常。create_texture 对宽高校验（打印 "<RHI_Device> 创建纹理失败: 无效参数"）。内存统计按 rhi_ui_texture::get_memory_size 累加，只算纹理，字体不计内存。

计数器只在创建时递增，没有递减路径。与 [sdl2_device.md §5](../sdl2/sdl2_device.md) 的共享统计块加析构回调方案不同，RHI 设备不跟踪资源销毁，长时运行的程序里 get_texture_count 会持续偏高。统计加锁只保护单次读写，读到的仍是"只增"的近似值。

get_default_font 的懒加载只执行一次（m_default_font_loaded 标志），之后固定返回同一实例地址。font_manager 的裸指针注册场景里要注意该指针生命周期与设备一致。

get_backend_type 返回 opengl 是设备视角的固定值。真正区分 DX12 的是 [rhi_ui_context.md §5](rhi_ui_context.md) 的 get_backend_type（检查注入的 RHI 设备后端）。

## 6 旧版兼容接口

无。

## 7 完整示例

以下示例创建设备并加载资源。示例未编译运行。

```cpp
#include "UI/Window/backend/rhi/rhi_ui_device.h"

void use_device(ui::rhi_ui_device& dev) {
    auto tex = dev.load_texture("assets/bg.png");
    auto font = dev.create_font("assets/fonts/mono.ttf", 14);
    auto def = dev.create_default_font(16);

    ui::ui_font* quick = dev.get_default_font();   // 内部实例
    (void)tex; (void)font; (void)def; (void)quick;

    size_t n = dev.get_texture_count();            // 只增不减的近似值
    (void)n;
}
```

## 8 常见问题

**get_texture_count 越来越大但没有泄漏？** 计数无递减路径，统计只反映累计创建量。判断泄漏请以外部工具为准。

**create_font 返回 nullptr 和 SDL2 后端抛异常，该信哪个？** 两个后端语义不一致是现状。RHI 路径判空，SDL2 路径按 [sdl2_device.md §8](../sdl2/sdl2_device.md) 的说明捕获 ui_error。

**get_default_font 每次返回的地址一样吗？** 一样，内部懒加载的 m_default_font 实例地址固定。
