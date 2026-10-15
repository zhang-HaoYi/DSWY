# theme 开发手册

> 模块文件：`include/UI/Window/theme.h`（声明 + 全部实现内联在该头文件中，无对应 `.cpp`）
> 职责：控件主题体系，含设计令牌调色板、排版与度量数据、四套内置主题工厂与 `theme_manager` 单例。
> 交叉链接：[README.md](README.md)、[window_theme.md](./window_theme.md)、[utils/color.md](./utils/color.md)

目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [旧版兼容接口](#6-旧版兼容接口)
7. [完整示例](#7-完整示例)
8. [常见问题](#8-常见问题)

## 1. 模块定位

| 模块 | 分工 | 与本模块的关系 |
|---|---|---|
| [window_theme.md](./window_theme.md) | 窗口壳主题 | `theme_manager::set_active` 会联动设置窗口主题 |
| [utils/color.md](./utils/color.md) | 颜色类型 | `theme_palette` 全部字段是 `color` |
| [control/base.md](./control/base.md) 及各控件 | 主题消费方 | 控件渲染时从 `theme_manager::get().palette()` 取色 |

设计要点：

1. 主题是纯数据：调色板（设计令牌）、排版、度量三块拼成 `theme`，工厂函数只做字段覆盖。
2. 明暗与品牌是两个正交维度（`theme_type` 与 `theme_brand`），`toggle_light_dark` 在同品牌内切换。
3. 控件样式结构体的特有颜色默认 `color::transparent()`（如 `button_style` 的 `normal_bg`），渲染时 `a == 0` 的字段从当前主题回填，切换主题无需重建控件。

## 2. 引入方式与依赖

```cpp
#include "UI/Window/theme.h"
```

头文件内部相对引入：

```text
theme.h
├── utils/color.h → include/UI/Window/utils/color.h（color）
├── window_theme.h → include/UI/Window/window_theme.h（窗口壳主题）
└── <string>、<vector>、<functional>、<algorithm>
```

链接目标：无独立编译单元，全部内联；使用方把 `include/` 加入包含路径即可。

## 3. 类型定义

### 3.1 enum class theme_brand

| 枚举值 | 含义 | 典型触发场景 |
|---|---|---|
| `fluent` | Microsoft Fluent Design | Fluent 系列主题、圆角更锐利 |
| `material` | Google Material Design | Material 系列主题、圆角更大 |

### 3.2 enum class theme_type

| 枚举值 | 含义 | 典型触发场景 |
|---|---|---|
| `light` | 浅色 | 默认（`init()` 注册后激活 Fluent Light） |
| `dark` | 深色 | 深色界面，`set_active` 会配套深色窗口壳 |
| `high_contrast` | 高对比 | 枚举已定义，内置工厂未提供该主题 |
| `custom` | 自定义 | `register_theme` 注册的用户主题 |

### 3.3 struct theme_palette（设计令牌）

字段全部为 `color`，无默认值（由主题工厂填充）：

| 字段 | 含义 | 字段 | 含义 |
|---|---|---|---|
| `primary` | 主色 | `on_primary` | 主色上的文字/图标 |
| `primary_container` | 主色容器色 | `on_primary_container` | 容器上的文字 |
| `secondary` | 次要色 | `on_secondary` | 次要色上的文字 |
| `secondary_container` | 次要容器色 | `on_secondary_container` | 容器上的文字 |
| `background` | 窗口背景 | `on_background` | 背景上的文字 |
| `surface` | 面板/卡片表面 | `on_surface` | 表面文字 |
| `surface_variant` | 次要表面（hover 行） | `on_surface_variant` | 次要表面文字 |
| `outline` | 边框/分隔线 | `outline_variant` | 更淡的边框 |
| `error` | 错误色 | `on_error` | 错误色上的文字 |
| `shadow` | 阴影基色（含 alpha） | `scrim` | 遮罩层（含 alpha） |

四套内置主题的调色板（色值 `0xRRGGBB` 或 `0xRRGGBBAA`，与 `builtin_themes` 一致）：

| 令牌 | Fluent Light | Fluent Dark | Material Light | Material Dark |
|---|---|---|---|---|
| `primary` | `0x0078D4` | `0x60CDFF` | `0x6200EE` | `0xBB86FC` |
| `on_primary` | `0xFFFFFF` | `0x001F33` | `0xFFFFFF` | `0x381E72` |
| `primary_container` | `0xDEECF9` | `0x004D7A` | `0xEADDFF` | `0x4F378B` |
| `on_primary_container` | `0x001F33` | `0xDEECF9` | `0x21005E` | `0xEADDFF` |
| `secondary` | `0x605B71` | `0xCEC4DB` | `0x625B71` | `0xCCC2DC` |
| `on_secondary` | `0xFFFFFF` | `0x332D41` | `0xFFFFFF` | `0x332D41` |
| `secondary_container` | `0xE8DEF8` | `0x4A4458` | `0xE8DEF8` | `0x4A4458` |
| `on_secondary_container` | `0x1D192B` | `0xE8DEF8` | `0x1D192B` | `0xE8DEF8` |
| `background` | `0xF5F5F5` | `0x1E1E1E` | `0xFAFAFA` | `0x121212` |
| `on_background` | `0x1A1A1A` | `0xE0E0E0` | `0x1C1B1F` | `0xE6E1E5` |
| `surface` | `0xFFFFFF` | `0x2D2D30` | `0xFFFFFF` | `0x1E1E1E` |
| `on_surface` | `0x1A1A1A` | `0xE0E0E0` | `0x1C1B1F` | `0xE6E1E5` |
| `surface_variant` | `0xE8E8E8` | `0x3C3C3C` | `0xE7E0EC` | `0x2D2D2D` |
| `on_surface_variant` | `0x4A4A4A` | `0xAAAAAA` | `0x49454F` | `0xCAC4D0` |
| `outline` | `0xC0C0C0` | `0x4A4A4A` | `0xCAC4D0` | `0x49454F` |
| `outline_variant` | `0xE0E0E0` | `0x3A3A3A` | `0xE7E0EC` | `0x2D2D2D` |
| `error` | `0xD32F2F` | `0xEF5350` | `0xB3261E` | `0xCF6679` |
| `on_error` | `0xFFFFFF` | `0x601410` | `0xFFFFFF` | `0x601410` |
| `shadow` | `0x00000028` | `0x00000066` | `0x00000030` | `0x00000080` |
| `scrim` | `0x00000066` | `0x000000AA` | `0x00000080` | `0x000000CC` |

### 3.4 struct theme_typography（默认值）

| 字段 | 默认值 | 字段 | 默认值 |
|---|---|---|---|
| `headline_size` / `headline_weight` | 20 / 700 | `subtitle_size` / `subtitle_weight` | 16 / 600 |
| `body_size` / `body_weight` | 14 / 400 | `caption_size` / `caption_weight` | 12 / 400 |
| `button_size` / `button_weight` | 14 / 500 | | |

### 3.5 struct theme_metrics（默认值）

| 字段 | 默认值 | 说明 |
|---|---|---|
| `spacing_unit` | `4` | 基础网格（px） |
| `border_radius_sm` / `md` / `lg` | `4` / `8` / `12` | Fluent 系列改为 `2` / `4` / `8` |
| `elevation_offset[6]` | `{0,1,2,3,4,6}` | 阴影层级偏移 |
| `elevation_opacity[6]` | `{0,0.12,0.16,0.20,0.24,0.28}` | 各层级阴影 alpha 系数 |

### 3.6 struct theme

| 字段 | 类型 | 说明 |
|---|---|---|
| `name` | `std::string` | 主题名（内置四套固定为 "Fluent Light" 等） |
| `brand` | `theme_brand` | 设计语言 |
| `type` | `theme_type` | 明暗/对比度 |
| `palette` / `typography` / `metrics` | 对应结构体 | 见 3.3 至 3.5 |

## 4. API 参考

### 4.1 内置主题工厂（namespace builtin_themes）

```cpp
inline theme make_fluent_light();
inline theme make_fluent_dark();
inline theme make_material_light();
inline theme make_material_dark();
```

工厂之间的派生关系（与实现一致）：`make_fluent_dark` 基于 `make_fluent_light` 覆盖深色字段；`make_material_dark` 基于 `make_material_light`；圆角上 Fluent 系列是 2/4/8，Material 系列是 4/8/12；`make_fluent_light` 的 `typography` 与 `metrics` 取结构体默认值。

### 4.2 theme_manager

```cpp
static theme_manager& get();
void register_theme(const std::string& name, const theme& t);
bool set_active(const std::string& name);
const theme& active() const;
const theme_palette& palette() const;
const theme_typography& typography() const;
const theme_metrics& metrics() const;
const std::vector<std::pair<std::string, theme>>& themes() const;
void on_changed(change_callback cb);
bool set_fluent_light();  bool set_fluent_dark();
bool set_material_light(); bool set_material_dark();
void toggle_light_dark();
void init();
const window_theme& active_window_theme() const;
void set_window_theme(const window_theme& wt);
```

| 方法 | 成功 | 失败/异常 | 流程要点（与实现一致） |
|---|---|---|---|
| `register_theme` | 无返回 | 无 | 同名则覆盖，否则追加到 `m_themes` |
| `set_active` | `true` | `false`（名称不存在） | 命中后保存指向 `m_themes` 元素的指针；`theme_type::dark` 置 `window_theme_manager::fluent_dark()`，否则 `fluent_light()`；`notify()` 触发回调 |
| `active()` | 当前主题引用 | 主题表为空时访问 `m_themes[0]`，未定义行为 | `m_active` 为空时回退第一个元素 |
| `on_changed` | 无 | 空回调被 `notify` 跳过 | 回调在 `set_active` 成功后触发 |
| `toggle_light_dark` | 无 | 无 | 当前为 light 切同品牌 dark，反之亦然 |
| `init()` | 无 | 无 | `m_themes` 非空直接返回；注册四套内置主题并 `set_active("Fluent Light")` |

`change_callback` 签名：`std::function<void(const theme&)>`。

## 5. 行为详解

- `init()` 是幂等的，但只在 `m_themes` 为空时注册。想要"注册内置主题后再加自定义主题"，先 `init()` 再 `register_theme`。
- `set_active` 按名称精确匹配，四个快捷方法对应固定字符串 `"Fluent Light"`、`"Fluent Dark"`、`"Material Light"`、`"Material Dark"`。
- `set_active` 联动的窗口壳主题只区分明暗，不区分品牌：Material 主题也会拿到 `window_theme_manager::fluent_*()` 的窗口壳。需要 Material 窗口壳时用 `set_window_theme(window_theme_manager::material_light())` 覆盖。

> ⚠️ `m_active` 是指向 `m_themes` 内元素的裸指针。先 `set_active` 再 `register_theme` 追加新主题时，`std::vector` 重新分配会让该指针失效，之后 `palette()` 等接口是悬垂访问。注册全部主题后再 `set_active`。

> ⚠️ `active()` 在 `init()` 之前调用且 `m_themes` 为空时访问 `m_themes[0]`，属于未定义行为。使用顺序固定为 `init()` → `register_theme`（如需）→ `set_active`。

## 6. 旧版兼容接口

无。

## 7. 完整示例

```cpp
#include "UI/Window/theme.h"
#include <iostream>

using namespace ui;

int main() {
    auto& tm = theme_manager::get();

    // 1. 先注册全部主题
    tm.init();
    theme custom = builtin_themes::make_material_dark();
    custom.name = "My Dark";
    tm.register_theme("My Dark", custom);

    // 2. 再激活（避免指针因 vector 重新分配失效）
    tm.set_active("My Dark");

    // 3. 读取令牌
    std::cout << (int)tm.palette().primary.r << "\n";   // 187
    std::cout << tm.metrics().border_radius_lg << "\n";             // 12
    tm.on_changed([](const theme& t) { /* 切换主题时刷新控件 */ });
    tm.toggle_light_dark();
    return 0;
}
```

预期输出：

```text
187
12
```

> 示例未编译运行。187 是 Material Dark 主色 `0xBB86FC` 的红通道 `0xBB`。

## 8. 常见问题

**为什么切换主题后控件颜色没变？** 控件自定义颜色非透明时不走主题回填。把颜色改回 `color::transparent()`（结构体默认值）才会跟随主题，约定见 [control/base.md](./control/base.md)。

**`high_contrast` 有内置主题吗？** 没有。枚举定义了该取值，`builtin_themes` 只提供四套主题，高对比需要 `register_theme` 自行注册。
