# sdl2_device 模块手册

> 模块文件：include/UI/Window/backend/sdl2/sdl2_device.h（全部实现内联在头文件中，无对应 .cpp）
> 职责：SDL2 设备实现，创建纹理与字体资源，维护资源计数统计，持有 sdl2_renderer。
> 交叉链接：[core/ui_device.md §4](../../core/ui_device.md)、[sdl2_renderer.md §1](sdl2_renderer.md)、[sdl2_texture.md §4](sdl2_texture.md)、[sdl2_font.md §4](sdl2_font.md)

## 目录

- [1 模块定位](#1-模块定位)
- [2 引入方式与依赖](#2-引入方式与依赖)
- [3 类型定义](#3-类型定义)
- [4 API 参考](#4-api-参考)
- [5 行为详解](#5-行为详解)
- [6 旧版兼容接口](#6-旧版兼容接口)
- [7 完整示例](#7-完整示例)
- [8 常见问题](#8-常见问题)

> ⚠️ 使用前须知（以下均经源码逐条核验）
> 1. 资源创建失败一律抛 `ui_error`，没有返回 `nullptr` 的失败路径。这与 [rhi_ui_device.md §5](../rhi/rhi_ui_device.md) 失败返回 `nullptr` 的语义相反，跨后端代码必须分别处理。
> 2. 构造函数传入空 `SDL_Renderer*` 立即抛 `ui_error("Cannot create sdl2_device from null SDL_Renderer")`。
> 3. 统计计数（texture_count、font_count、memory_usage）由资源析构回调递减，回调捕获 `shared_ptr` 统计块而非 `this`，资源可在 device 销毁后安全释放（S 修复注释）。计数为 `std::atomic`，支持非主线程析构。
> 4. `create_default_font()` 全部候选加载失败时抛 `ui_error("Failed to load any default font")`。
> 5. `memory_usage` 按 `width * height * 4` 估算，与真实显存占用无关。

## 1 模块定位

`sdl2_device` 继承 [core/ui_device.md §4](../../core/ui_device.md) 的 `ui_device` 接口，是 SDL2 后端的资源工厂：纹理走 [sdl2_texture.md](sdl2_texture.md)，字体走 [sdl2_font.md](sdl2_font.md)，渲染器为内建的 [sdl2_renderer.md](sdl2_renderer.md)。

| 相邻模块 | 分工 | 本模块与之的关系 |
|---|---|---|
| [core/ui_device.md](../../core/ui_device.md) | `ui_device` 接口与 `ui_error` | 继承并实现 |
| [sdl2_texture.md](sdl2_texture.md) | 纹理封装 | `create_texture`/`load_texture` 产出实例并注入析构回调 |
| [sdl2_font.md](sdl2_font.md) | 字体封装 | `create_font`/`create_default_font` 产出实例并注入析构回调 |
| [sdl2_renderer.md](sdl2_renderer.md) | 绘制 | 构造时创建，`get_renderer()` 返回 |

设计要点：

1. 统计与生命周期解耦。资源析构回调捕获 `shared_ptr<sdl2_device_stats>`，进程静态缓存（font_manager、sdl2_font_cache）持有的资源晚于 device 释放时计数仍能正确递减。
2. 原子计数。三个统计字段为 `std::atomic<size_t>`，回调可能来自异步线程。
3. 渲染器内建。构造时创建 `sdl2_renderer` 并持有，`get_renderer()` 返回其裸指针。

## 2 引入方式与依赖

```cpp
#include <UI/Window/backend/sdl2/sdl2_device.h>
```

头文件内部引入树：

```text
sdl2_device.h
├── #include "../../core/ui_device.h"    → include/UI/Window/core/ui_device.h（ui_device、ui_error）
├── #include "sdl2_renderer.h"           → include/UI/Window/backend/sdl2/sdl2_renderer.h
├── #include "sdl2_texture.h"            → include/UI/Window/backend/sdl2/sdl2_texture.h
├── #include "sdl2_font.h"               → include/UI/Window/backend/sdl2/sdl2_font.h
├── <SDL2/SDL.h> <SDL2/SDL_image.h> <SDL2/SDL_ttf.h>
├── 平台头：Windows 为 <Windows.h> <ShlObj.h>（WIN32_LEAN_AND_MEAN、NOMINMAX）
└── 标准库：<atomic> <memory> <unordered_map> <fstream> <vector> <cstdio>
```

| 依赖 | 用途 |
|---|---|
| SDL2 / SDL_image / SDL_ttf | 纹理创建（IMG_Load）、字体打开（TTF_OpenFont*） |
| Windows ShlObj | 仅 Windows，`SHGetFolderPathA(CSIDL_FONTS)` 取系统字体目录 |
| mylib_ui_sdl2 | 链接目标（构建目标 mylib_ui_sdl2） |

## 3 类型定义

私有统计块：

```cpp
struct sdl2_device_stats {
    std::atomic<size_t> texture_count { 0 };
    std::atomic<size_t> font_count { 0 };
    std::atomic<size_t> memory_usage { 0 };
};
```

| 字段 | 类型 | 说明 |
|---|---|---|
| texture_count | `std::atomic<size_t>` | 存活纹理数，创建加一、析构回调减一 |
| font_count | `std::atomic<size_t>` | 存活字体数 |
| memory_usage | `std::atomic<size_t>` | 估算字节数，`load_texture` 按 `w*h*4` 累加，析构回调同量递减 |

成员字段：

| 字段 | 类型 | 说明 |
|---|---|---|
| `m_renderer` | `SDL_Renderer*` | 外部传入的渲染器，不负责销毁 |
| `m_ui_renderer` | `std::unique_ptr<sdl2_renderer>` | 内建渲染器 |
| `m_stats` | `std::shared_ptr<sdl2_device_stats>` | 统计块，被资源回调捕获 |

## 4 API 参考

### 4.1 构造与析构

#### `explicit sdl2_device(SDL_Renderer* renderer)`

| 参数 | 类型 | 说明 |
|---|---|---|
| renderer | `SDL_Renderer*` | 已创建的 SDL 渲染器，不可为空 |

- 成功值：对象构造完成，同时创建 `sdl2_renderer`。
- 失败值：`renderer` 为空时抛 `ui_error("Cannot create sdl2_device from null SDL_Renderer")`。
- 析构为 `= default`，不销毁 `m_renderer`。

### 4.2 纹理创建

#### `std::unique_ptr<ui_texture> create_texture(int width, int height, texture_format format)`

- 成功值：`sdl2_texture` 实例（内部 `SDL_TEXTUREACCESS_STREAMING`）。
- 失败值：SDL 纹理创建失败时 `sdl2_texture` 构造抛 `ui_error`（消息见 [sdl2_texture.md §4](sdl2_texture.md)）。
- 注意：本路径不递增 `texture_count`，统计只覆盖 `load_texture()` 创建的纹理。

#### `std::unique_ptr<ui_texture> load_texture(const std::string& path)`

| 参数 | 类型 | 说明 |
|---|---|---|
| path | `const std::string&` | 图片文件路径（PNG/JPG 等 SDL_image 支持的格式） |

- 成功值：`sdl2_texture` 实例，已设 `SDL_BLENDMODE_BLEND`。
- 失败值：抛 `ui_error`，见下表。
- 处理流程（与实现一致）：
  1. `IMG_Load(path)`，失败抛 `"Failed to load texture: " + path + " - " + IMG_GetError()`。
  2. `SDL_CreateTextureFromSurface` 创建纹理，记录 `surface->w/h`，释放 surface；失败抛 `"Failed to create texture from surface: " + SDL_GetError()`。
  3. `SDL_SetTextureBlendMode(texture, SDL_BLENDMODE_BLEND)`。
  4. `m_stats->texture_count++`，`memory_usage += w*h*4`。
  5. 包装为 `sdl2_texture`，注入析构回调：捕获 `stats = m_stats` 与 `mem = w*h*4`，回调里 `texture_count--`（下限 0）与 `memory_usage` 同量递减（下限保护）。

| 失败点 | 抛出消息 |
|---|---|
| `IMG_Load` 失败 | `Failed to load texture: <path> - <IMG_GetError()>` |
| `SDL_CreateTextureFromSurface` 失败 | `Failed to create texture from surface: <SDL_GetError()>` |

### 4.3 字体创建

#### `std::unique_ptr<ui_font> create_font(const std::string& path, int size)`

| 参数 | 类型 | 说明 |
|---|---|---|
| path | `const std::string&` | 字体文件路径 |
| size | int | 字号 |

- 成功值：`sdl2_font` 实例。
- 失败值：`TTF_OpenFont` 失败抛 `ui_error("Failed to load font: " + path + " - " + TTF_GetError())`。
- 处理流程：打开成功后 `m_stats->font_count++`，构造 `sdl2_font` 并注入析构回调（捕获 `stats = m_stats`，回调里 `font_count--`）。

#### `std::unique_ptr<ui_font> create_default_font(int size)`

| 参数 | 类型 | 说明 |
|---|---|---|
| size | int | 字号 |

- 成功值：第一个成功打开的候选字体。
- 失败值：全部候选失败抛 `ui_error("Failed to load any default font")`。
- 处理流程（与实现一致）：
  1. 按平台构建候选列表 `vector<pair<string, int>>`（路径, face_index）。
  2. 逐候选 `fopen` 探测文件存在（`"r"` 模式），不存在则跳过。
  3. `face_index > 0` 用 `TTF_OpenFontIndex(path, size, face_index)`，`face_index == 0` 用 `TTF_OpenFont(path, size)`。
  4. 成功则 `font_count++`、构造 `sdl2_font`、注入析构回调并返回。
  5. 循环结束抛 `"Failed to load any default font"`。

Windows 候选顺序（先系统字体目录，后 `C:\Windows\Fonts` 备用）：

| 顺序 | 路径 | face_index |
|---|---|---|
| 1 | `<FONTS>\msyh.ttc` | 0（微软雅黑） |
| 2 | `<FONTS>\msyh.ttc` | 1（微软雅黑粗体） |
| 3 | `<FONTS>\simhei.ttf` | 0 |
| 4 | `<FONTS>\simsun.ttc` | 0 |
| 5 | `<FONTS>\simsun.ttc` | 1（宋体粗体） |
| 6 | `<FONTS>\segoeui.ttf` | 0 |
| 7 | `<FONTS>\arial.ttf` | 0 |
| 8 至 12 | `C:\Windows\Fonts\{msyh.ttc, simhei.ttf, simsun.ttc, segoeui.ttf, arial.ttf}` | 0 |

macOS 候选：PingFang.ttc、STHeiti Light.ttc、Helvetica.ttc、Supplemental/Arial.ttf、/Library/Fonts/Arial.ttf。Linux 候选：NotoSansCJK-Regular.ttc（两个路径）、wqy-microhei.ttc、DejaVuSans.ttf（两个路径）、LiberationSans-Regular.ttf、NotoSans-Regular.ttf、Ubuntu-R.ttf。

### 4.4 访问与统计

| 签名 | 返回 | 说明 |
|---|---|---|
| `ui_renderer* get_renderer()` | `m_ui_renderer.get()` | 内建 sdl2_renderer |
| `size_t get_texture_count() const` | `texture_count` | 存活纹理数 |
| `size_t get_font_count() const` | `font_count` | 存活字体数 |
| `size_t get_memory_usage() const` | `memory_usage` | 估算字节数 |
| `std::string get_device_name() const` | `"SDL2 Renderer Device"` | 设备名 |
| `ui_backend_type get_backend_type() const` | `ui_backend_type::sdl2` | 后端标识 |
| `bool is_feature_supported(const std::string& feature) const` | 见下表 | 未知特性返回 false |
| `SDL_Renderer* get_sdl_renderer() const` | `m_renderer` | 底层渲染器 |

特性表：

| feature | 支持 |
|---|---|
| `texture` | true |
| `font` | true |
| `batch_rendering` | false |
| `shader` | false |
| `vsync` | true |
| 其他 | false |

## 5 行为详解

### 5.1 错误语义对照

| 后端 | 纹理创建失败 | 字体创建失败 | 默认字体失败 |
|---|---|---|---|
| sdl2_device（本模块） | 抛 `ui_error` | 抛 `ui_error` | 抛 `ui_error` |
| [rhi_ui_device.md §5](../rhi/rhi_ui_device.md) | 返回 `nullptr` | 返回 `nullptr` | 见该模块手册 |

跨后端调用方必须同时处理「返回空」与「抛异常」两种失败形态。

### 5.2 统计生命周期

| 事件 | texture_count | font_count | memory_usage |
|---|---|---|---|
| `load_texture` 成功 | +1 | 不变 | + w*h*4 |
| `create_texture` | 不变 | 不变 | 不变 |
| `create_font` / `create_default_font` 成功 | 不变 | +1 | 不变 |
| 纹理析构（带回调） | -1（下限 0） | 不变 | - w*h*4（下限保护） |
| 字体析构（带回调） | 不变 | -1（下限 0） | 不变 |

> ⚠️ `create_texture()` 创建的纹理不进统计，`get_texture_count()` 只反映 `load_texture()` 的产物。计数与真实资源的对应关系以本表为准。

### 5.3 并发与内存

- `sdl2_device_stats` 字段为原子类型，增减可来自任意线程。
- 回调捕获 `shared_ptr` 统计块，不触碰 device 本体，资源晚于 device 释放时不会悬垂。
- `m_renderer` 为外部借用，device 析构不销毁它。
- 统计递减带下限保护（`> 0` 才减、`>= mem` 才减），避免异常路径下的负值回绕。

## 6 旧版兼容接口

无 deprecated 接口。析构回调与共享统计块（S、P2-2 修复注释）是现行方案，替代旧的捕获 device 裸 `this` 的写法，后者在资源晚释放场景会悬垂崩溃。

## 7 完整示例

> 以下示例依据源码推导，示例未编译运行。

### 7.1 创建设备并加载纹理

```cpp
#include <UI/Window/backend/sdl2/sdl2_device.h>
#include <cstdio>

int main() {
    SDL_Renderer* renderer = /* 已创建 */ nullptr;
    if (!renderer) return 1;

    try {
        ui::sdl2_device device(renderer);                       // ① 空渲染器抛 ui_error
        auto tex = device.load_texture("assets/icon.png");       // ② 失败抛 ui_error
        std::printf("textures=%zu mem=%zu\n",
                    device.get_texture_count(), device.get_memory_usage());
    } catch (const ui::ui_error& e) {
        std::printf("error: %s\n", e.what());
        return 2;
    }
    return 0;
}
```

### 7.2 默认字体回退链

```cpp
#include <UI/Window/backend/sdl2/sdl2_device.h>

std::unique_ptr<ui::ui_font> load_font(ui::sdl2_device& device) {
    try {
        return device.create_default_font(16);   // ① 按候选表逐个尝试
    } catch (const ui::ui_error&) {
        return device.create_font("my.ttf", 16); // ② 兜底显式路径
    }
}
```

### 7.3 特性查询

```cpp
#include <UI/Window/backend/sdl2/sdl2_device.h>

bool can_shader(ui::sdl2_device& d) {
    return d.is_feature_supported("shader");     // SDL2 后端恒 false
}
```

## 8 常见问题

**为什么跨后端代码要同时处理异常和空指针？**
`sdl2_device` 的创建接口失败抛 `ui_error`，[rhi_ui_device.md §5](../rhi/rhi_ui_device.md) 失败返回 `nullptr`。两种语义都真实存在，跨后端封装必须各留一条失败分支。

**`get_texture_count()` 为什么和我创建的纹理数对不上？**
只有 `load_texture()` 走统计，`create_texture()` 不加计数。另外缓存或控件长期持有的纹理在析构前一直计数。

**默认字体为什么在某些机器上抛异常？**
`create_default_font()` 只按内置候选表逐个探测（Windows 为微软雅黑、黑体、宋体、Segoe UI、Arial），机器上一个都没有就抛 `"Failed to load any default font"`。用 `create_font()` 指定确定存在的路径。

**.ttc 字体的粗体怎么加载？**
候选表用 face_index 区分：msyh.ttc 的 index 1 是粗体，simsun.ttc 的 index 1 是宋体粗体。`face_index > 0` 时走 `TTF_OpenFontIndex`，等于 0 时走 `TTF_OpenFont`。
