# sdl2_texture 模块手册

> 模块文件：include/UI/Window/backend/sdl2/sdl2_texture.h（全部实现内联在头文件中，无对应 .cpp）
> 职责：SDL_Texture 的 ui_texture 封装，负责像素上传、格式映射与析构计数回调。
> 交叉链接：[core/ui_renderer.md §3](../../core/ui_renderer.md)、[sdl2_device.md §4](sdl2_device.md)、[sdl2_renderer.md §5](sdl2_renderer.md)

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
> 1. 两个构造函数在失败时都抛 `ui_error`，没有返回错误码的构造路径。
> 2. 包装已有 `SDL_Texture*` 的构造同样由析构函数 `SDL_DestroyTexture` 释放。包装外部纹理后调用方不得再手动释放，否则双重释放。
> 3. `update_data()` 的 `pitch` 固定为 `width * 4`，上传 rgb8（每像素 3 字节）等非 4 字节格式时行距错误，内容会错位。
> 4. `to_sdl_format()` 对 `rgba16f`、`rgba32f`、`r8` 及未知枚举一律回落 `SDL_PIXELFORMAT_RGBA32`，格式与数据不匹配。
> 5. `update_data()` 在尺寸或格式变化时先销毁旧纹理再重建，重建失败返回 false 且此后 `is_valid()` 为 false；失败分支不更新 `m_width/m_height/m_format` 缓存。

## 1 模块定位

`sdl2_texture` 继承 [core/ui_renderer.md §3](../../core/ui_renderer.md) 的 `ui_texture` 接口，把 SDL_Texture 的创建、像素更新、销毁包成统一的纹理对象，供 [sdl2_renderer.md §5](sdl2_renderer.md) 绑定绘制。[sdl2_device.md §4](sdl2_device.md) 创建纹理时注入析构回调，用于统计计数递减。

| 相邻模块 | 分工 | 本模块与之的关系 |
|---|---|---|
| [core/ui_renderer.md](../../core/ui_renderer.md) | `ui_texture` 与 `texture_format` 定义 | 继承 `ui_texture` |
| [sdl2_device.md](sdl2_device.md) | 纹理创建入口 | `load_texture()` 产出本类实例并注入析构回调 |
| [sdl2_renderer.md](sdl2_renderer.md) | 纹理绘制 | 通过 `get_sdl_texture()` 取底层句柄 |

设计要点：

1. 双构造。既可以从参数新建 SDL_Texture，也可以包装已有的 SDL_Texture。
2. 流式纹理。新建的纹理统一 `SDL_TEXTUREACCESS_STREAMING` + `SDL_BLENDMODE_BLEND`。
3. 析构回调。`set_destroy_callback()` 注入的函数在析构时调用，device 用它维护计数器（P2-2）。

## 2 引入方式与依赖

```cpp
#include <UI/Window/backend/sdl2/sdl2_texture.h>
```

头文件内部引入树：

```text
sdl2_texture.h
├── #include "../../core/ui_renderer.h"   → include/UI/Window/core/ui_renderer.h（ui_texture、texture_format、ui_error）
├── <SDL2/SDL.h>                           → SDL_Texture、SDL_CreateTexture 等
├── <SDL2/SDL_image.h>                     → SDL_image（本头内未直接调用）
└── 标准库：<string> <stdexcept> <functional>
```

| 依赖 | 用途 |
|---|---|
| SDL2 | 纹理创建、更新、销毁、像素格式掩码换算 |
| SDL_image | 头内引入，实际使用方为其他 sdl2 模块 |
| mylib_ui_sdl2 | 链接目标（构建目标 mylib_ui_sdl2） |

## 3 类型定义

本模块不定义新类型。`texture_format` 取自 [core/ui_renderer.md §3](../../core/ui_renderer.md)，与 SDL 像素格式的映射如下：

| texture_format | SDL 像素格式 | 说明 |
|---|---|---|
| `rgba8` | `SDL_PIXELFORMAT_RGBA32` | 精确映射 |
| `rgb8` | `SDL_PIXELFORMAT_RGB24` | 精确映射，但 `update_data` 的 pitch 按 4 字节/像素计算 |
| `rgba16f` | `SDL_PIXELFORMAT_RGBA32` | 回落，数据格式不匹配 |
| `rgba32f` | `SDL_PIXELFORMAT_RGBA32` | 回落，数据格式不匹配 |
| `r8` | `SDL_PIXELFORMAT_RGBA32` | 回落，数据格式不匹配 |
| 其他 | `SDL_PIXELFORMAT_RGBA32` | default 分支回落 |

成员字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `m_renderer` | `SDL_Renderer*` | `nullptr` | 所属渲染器，重建纹理时使用 |
| `m_texture` | `SDL_Texture*` | `nullptr` | 底层纹理 |
| `m_width` / `m_height` | int | 0 | 当前尺寸 |
| `m_format` | `texture_format` | `texture_format::rgba8` | 当前格式 |
| `m_on_destroy` | `std::function<void()>` | 空 | 析构回调（P2-2） |

## 4 API 参考

### 4.1 构造与析构

#### `sdl2_texture(SDL_Renderer* renderer, int width, int height, texture_format format)`

| 参数 | 类型 | 说明 |
|---|---|---|
| renderer | `SDL_Renderer*` | 非空渲染器 |
| width / height | int | 纹理尺寸 |
| format | `texture_format` | 像素格式 |

- 成功值：对象构造完成，内部纹理由 `create_sdl_texture()` 创建。
- 失败值：纹理创建失败时抛 `ui_error`，消息为 `"Failed to create SDL2 texture: " + SDL_GetError()`。

#### `sdl2_texture(SDL_Renderer* renderer, SDL_Texture* texture, int width, int height)`

| 参数 | 类型 | 说明 |
|---|---|---|
| renderer | `SDL_Renderer*` | 所属渲染器 |
| texture | `SDL_Texture*` | 已有纹理，接管销毁权 |
| width / height | int | 纹理尺寸 |

- 成功值：包装完成，`m_format` 固定为 `texture_format::rgba8`。
- 失败值：`texture` 为空时抛 `ui_error`，消息为 `"Cannot create sdl2_texture from null SDL_Texture"`。

#### `~sdl2_texture()`

- `m_texture` 非空时 `SDL_DestroyTexture` 并置空。
- 随后若 `m_on_destroy` 已设置则调用它（先销毁纹理后回调）。

#### `void set_destroy_callback(std::function<void()> cb)`

| 参数 | 类型 | 说明 |
|---|---|---|
| cb | `std::function<void()>` | 析构时调用的一次性回调，`std::move` 存入 |

### 4.2 属性与句柄

| 签名 | 返回 | 说明 |
|---|---|---|
| `int get_width() const` | `m_width` | 当前宽度 |
| `int get_height() const` | `m_height` | 当前高度 |
| `texture_format get_format() const` | `m_format` | 当前格式 |
| `void* get_native_handle() const` | `m_texture`（`void*`） | 基类句柄 |
| `SDL_Texture* get_sdl_texture() const` | `m_texture` | SDL 专用访问 |
| `bool is_valid() const` | `m_texture != nullptr` | 有效性 |

### 4.3 像素上传

#### `bool update_data(const void* data, int width, int height, texture_format format)`

```cpp
bool update_data(const void* data, int width, int height, texture_format format) override;
```

| 参数 | 类型 | 说明 |
|---|---|---|
| data | `const void*` | 像素数据，不可为空 |
| width / height | int | 数据尺寸 |
| format | `texture_format` | 数据格式 |

- 成功值：`true`（`SDL_UpdateTexture` 返回 0）。
- 失败值：`false`，触发点见下表。
- 处理流程（与实现一致）：
  1. `m_texture` 或 `data` 为空直接返回 false。
  2. 尺寸或格式变化时 `SDL_DestroyTexture` 旧纹理，用 `create_sdl_texture()` 重建；重建失败返回 false（此时不更新尺寸与格式缓存）。
  3. `to_sdl_format(format)` 换算 SDL 格式，`SDL_PixelFormatEnumToMasks` 取通道掩码，失败返回 false。
  4. `SDL_CreateRGBSurfaceFrom(data, width, height, depth, pitch=width*4, masks...)` 包装像素，失败返回 false。
  5. `SDL_UpdateTexture(m_texture, nullptr, surface->pixels, surface->pitch)`，随后 `SDL_FreeSurface`，返回 `result == 0`。

| 失败点 | 返回 | 附带状态 |
|---|---|---|
| `m_texture` 或 `data` 为空 | false | 无变化 |
| 重建纹理失败 | false | 旧纹理已销毁，`is_valid()` 为 false |
| `SDL_PixelFormatEnumToMasks` 失败 | false | 无变化 |
| `SDL_CreateRGBSurfaceFrom` 失败 | false | 无变化 |
| `SDL_UpdateTexture` 非 0 | false | 无变化 |

### 4.4 静态工具

#### `static SDL_Texture* create_sdl_texture(SDL_Renderer* renderer, int width, int height, texture_format format)`

- 失败值：`renderer` 为空或 `SDL_CreateTexture` 失败时 `nullptr`。
- 创建参数：`SDL_TEXTUREACCESS_STREAMING`；创建成功后 `SDL_SetTextureBlendMode(texture, SDL_BLENDMODE_BLEND)`。

#### `static Uint32 to_sdl_format(texture_format format)`

映射见 §3 表格，永不失败，未知格式回落 `SDL_PIXELFORMAT_RGBA32`。

## 5 行为详解

### 5.1 所有权语义

| 构造方式 | 纹理来源 | 析构行为 |
|---|---|---|
| 新建构造 | `create_sdl_texture()` | `SDL_DestroyTexture` |
| 包装构造 | 外部传入 | 同样 `SDL_DestroyTexture` |

两种模式的销毁行为一致，没有「借用不销毁」的包装模式。

### 5.2 上传格式的已知偏差

| 格式 | pitch 计算 | 每像素字节 | 结果 |
|---|---|---|---|
| `rgba8` | `width * 4` | 4 | 正确 |
| `rgb8` | `width * 4` | 3 | 行距多算 1 字节/像素，图像错位 |
| `r8` / 浮点格式 | `width * 4` | 1 或 4/8 | 格式已回落 RGBA32，数据本身不匹配 |

`SDL_CreateRGBSurfaceFrom` 的 `pitch` 参数固定为 `width * 4`，与 `to_sdl_format()` 的实际位深无关。

### 5.3 重建路径

`update_data()` 在尺寸或格式变化时重建。重建失败后 `m_texture` 为 `nullptr`，`is_valid()` 返回 false，后续任何 `update_data()` 都在第一步返回 false。`m_width/m_height/m_format` 仍保留重建前的值，与实际状态不再对应。

## 6 旧版兼容接口

无 deprecated 接口。析构回调 `set_destroy_callback()` 是 P2-2 引入的现行机制，替代旧的全局计数方式。

## 7 完整示例

> 以下示例依据源码推导，示例未编译运行。

### 7.1 新建纹理并上传 rgba8 数据

```cpp
#include <UI/Window/backend/sdl2/sdl2_texture.h>
#include <vector>

int main() {
    SDL_Renderer* renderer = /* 已创建的 SDL 渲染器 */ nullptr;
    if (!renderer) return 1;

    ui::sdl2_texture tex(renderer, 64, 64, ui::texture_format::rgba8);  // ① 失败抛 ui_error
    std::vector<uint8_t> pixels(64 * 64 * 4, 0xFF);
    if (!tex.update_data(pixels.data(), 64, 64, ui::texture_format::rgba8)) {  // ②
        return 2;
    }
    // ③ 渲染器通过 tex.get_sdl_texture() 绑定绘制
    return 0;
}
```

### 7.2 包装已有纹理并挂析构回调

```cpp
#include <UI/Window/backend/sdl2/sdl2_texture.h>

void wrap_existing(SDL_Renderer* renderer, SDL_Texture* owned_by_caller) {
    ui::sdl2_texture tex(renderer, owned_by_caller, 32, 32);  // ① 接管销毁权
    tex.set_destroy_callback([] { /* device 计数递减 */ });   // ② P2-2
    // 离开作用域时 tex 析构：SDL_DestroyTexture + 回调
}
```

### 7.3 错误处理范式

```cpp
#include <UI/Window/backend/sdl2/sdl2_texture.h>

int create_texture(SDL_Renderer* renderer) {
    try {
        ui::sdl2_texture tex(renderer, 16, 16, ui::texture_format::rgba8);
        return tex.is_valid() ? 0 : 2;
    } catch (const ui::ui_error& e) {
        // "Failed to create SDL2 texture: ..." 或 "Cannot create sdl2_texture from null SDL_Texture"
        return 1;
    }
}
```

## 8 常见问题

**包装已有 SDL_Texture 之后还需要手动释放吗？**
需要立刻停止手动释放。包装构造的纹理同样在 `~sdl2_texture()` 中 `SDL_DestroyTexture`，调用方再释放一次就是双重释放。包装前先确认原持有方已放弃所有权。

**为什么上传 rgb8 数据后画面错位？**
`update_data()` 的 pitch 固定按 `width * 4` 计算，rgb8 每像素 3 字节，行距多算了字节。上传 rgb8 前先把数据扩展为 rgba8。

**为什么 rgba32f 数据上传后颜色不对？**
`to_sdl_format()` 对 `rgba32f` 回落 `SDL_PIXELFORMAT_RGBA32`，上传通道按 8 位 RGBA 解释，浮点数据会被按字节重排。SDL 后端只保证 rgba8 路径正确。

**`update_data()` 返回 false 后纹理还能用吗？**
看失败点。尺寸或格式变化导致重建失败时 `m_texture` 已被销毁，`is_valid()` 为 false，必须重建整个 `sdl2_texture`；其余失败点纹理保持原状。
