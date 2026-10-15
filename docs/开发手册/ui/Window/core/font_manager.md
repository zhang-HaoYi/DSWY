# font_manager 模块手册

> 模块文件：include/UI/Window/core/font_manager.h
> 职责：以 family+size 为键统一管理字体生命周期，屏蔽平台字体路径解析
> 交叉链接：[ui_device.md §4](ui_device.md)、[ui_renderer.md §4](ui_renderer.md)、[text_metrics.md §2](text_metrics.md)

font_manager 是单例字体缓存（头注释标注 S11 改造）。控件不再直接持有 ui_font*，而是按 family 加 size 向它索取；未命中时通过设备创建并缓存。它还区分自有缓存与外部引用两套存储。

> ⚠️ 使用前须知：get_font("default", size) 与 get_default_font(size) 共用同一个缓存键但创建路径不同，谁先调用谁决定该键的实际字体；set_device 不清缓存，换设备后旧字体指针仍被返回；register_font 注册的裸指针不被托管，调用方须保证其存活。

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

字体在 UI 里是共享资源，创建成本高且生命周期应长于单个控件。font_manager 用单例加缓存解决重复创建，用 family+size 的字符串键统一查找，并把字体族名到系统路径的映射内置进来。控件的 style::get_effective_font（见 [style.md §4](style.md)）和多数 model 控件都经由它取默认字体。

## 2 引入方式与依赖

```cpp
#include "UI/Window/core/font_manager.h"
```

依赖 ui_renderer.h、ui_device.h 与 string、memory、unordered_map。字体创建全部委托给 ui_device，本文件不接触平台字体 API。

## 3 类型定义

只有一个单例类 font_manager，无公开数据类型。缓存键格式是 `family + ":" + std::to_string(size)`。

## 4 API 参考

| 函数 | 说明 |
|------|------|
| `static font_manager& instance()` | 全局单例。 |
| `void set_device(ui_device*)` / `ui_device* get_device() const` | 设置或查询设备；未设置时所有创建请求返回 nullptr。 |
| `ui_font* get_font(const std::string& family, int size)` | 按族名或路径取字体，未命中则创建并缓存。 |
| `ui_font* get_default_font(int size = 16)` | 取默认字体，缓存键为 "default:size"。 |
| `void register_font(const std::string& family, int size, ui_font* font)` | 注册外部字体裸指针，不接管所有权。 |
| `void register_font_owned(const std::string& family, int size, std::unique_ptr<ui_font>)` | 注册并接管所有权，存入自有缓存。 |
| `void clear()` | 清空自有缓存与外部引用两个表。 |

## 5 行为详解

get_font 的查找顺序：先查自有缓存，命中且指针非空直接返回；命中但值为 nullptr（早期 device 未就绪时留下的占位）则擦除该条目继续；再查外部引用表，命中返回裸指针；都未命中才创建。

创建时先判断 family 是否是文件路径：包含 `/`、`\` 或子串 ".ttf"、".ttc"、".otf" 即视为路径，直接 device->create_font(family, size)。否则当作字体族名查内置映射表：

| 平台 | 映射 |
|------|------|
| Windows | default 与 微软雅黑 → C:\Windows\Fonts\msyh.ttc；黑体 → simhei.ttf；宋体 → simsun.ttc；Segoe UI → segoeui.ttf；Arial → arial.ttf；Consolas → consola.ttf |
| macOS | default 与 PingFang → /System/Library/Fonts/PingFang.ttc；Helvetica → /System/Library/Fonts/Helvetica.ttc；Arial → /Library/Fonts/Arial.ttf |
| 其他 | default 与 Noto Sans CJK → /usr/share/fonts/truetype/noto/NotoSansCJK-Regular.ttc；DejaVu Sans → /usr/share/fonts/truetype/dejavu/DejaVuSans.ttf |

映射不到的族名降级为 device->create_default_font(size)。创建失败（返回空 unique_ptr）时 get_font 返回 nullptr 且不写缓存。

两个注册入口的差别是所有权：register_font 只存指针到 external_refs_，调用方负责销毁；register_font_owned 把 unique_ptr 放进 cache_，随 manager 或 clear() 释放。查找时自有缓存优先于外部引用，同键冲突时外部注册不生效。

get_default_font 与 get_font("default", size) 的缓存键相同（"default:size"），但创建途径不同：前者走 device->create_default_font，后者经 resolve_font_path("default") 拿到平台默认字体文件再 create_font。键相同意味着先到先得，后一次调用会直接拿到前一次创建的字体。

set_device 只改 device_ 指针，不清理 cache_ 与 external_refs_。换设备后旧设备创建的字体仍缓存在 manager 里并继续被返回，直到 clear()。

## 6 旧版兼容接口

register_font 的裸指针签名本身就是兼容入口，注释标明是兼容版本；需要托管生命周期的新代码应使用 register_font_owned。

## 7 完整示例

以下示例初始化设备后按族名与路径取字体。示例未编译运行。

```cpp
#include "UI/Window/core/font_manager.h"

void setup_fonts(ui_device* dev) {
    auto& fm = font_manager::instance();
    fm.set_device(dev);

    ui_font* title = fm.get_font("微软雅黑", 20);   // 解析为 msyh.ttc
    ui_font* code = fm.get_font("Consolas", 14);   // 解析为 consola.ttf
    ui_font* body = fm.get_default_font(16);       // 设备默认字体

    ui_font* local = fm.get_font("assets/fonts/my.ttf", 12);  // 按路径加载

    (void)title; (void)code; (void)body; (void)local;
}
```

## 8 常见问题

**get_font 返回 nullptr 是什么原因？** 三种可能：没有 set_device、device 的 create_font/create_default_font 失败、或注册的外部字体为空指针。先确认 set_device 已调用。

**为什么 get_font("default", 16) 和 get_default_font(16) 拿到的字体不一样？** 它们的创建路径不同但缓存键相同，实际结果取决于调用顺序。需要确定语义时只用其中一个入口。

**换渲染设备后字体变模糊或崩溃？** set_device 不清缓存，旧字体带着旧设备的原生句柄。切换设备后先调用 clear()，让字体在新设备上重建。

**族名填了却显示成默认字体？** 映射表只认表中列出的名称，大小写与拼写须完全一致。表外名称一律降级为 create_default_font。也可直接传 .ttf/.ttc/.otf 文件路径绕过映射。
