# sdl2_font 模块手册

> 模块文件：include/UI/Window/backend/sdl2/sdl2_font.h（全部实现内联在头文件中，无对应 .cpp）
> 职责：TTF_Font 的 ui_font 封装与线程安全的 LRU 字体缓存。
> 交叉链接：[core/ui_device.md §3](../../core/ui_device.md)、[sdl2_device.md §4](sdl2_device.md)、[sdl2_renderer.md §5](sdl2_renderer.md)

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
> 1. `get_glyph()` 把 `char32_t` codepoint `static_cast<Uint16>` 后传给 `TTF_GlyphMetrics`，只有 BMP 内码点有效；超出部分被截断，度量结果不可靠。
> 2. `get_glyph()` 永远返回 true。字体为空或度量失败时填回退值（宽 `size/2`、高 `size`、前进 `size/2`、`texture = nullptr`），调用方无法用返回值判断字形是否真实存在。
> 3. `sdl2_font_cache::get_or_load()` 加载失败返回 `nullptr`，与 `sdl2_device::create_font()` 抛 `ui_error` 的语义不一致。
> 4. 缓存键为 `path + "_" + size` 的字符串拼接，路径本身含下划线时不同 (path, size) 组合可能拼出相同键。
> 5. `evict_lru()` 用线性扫描找最旧条目，淘汰代价 O(n)；`get_max_capacity()` 读容量未加锁，与 `set_max_capacity()` 的加锁写不对称。
> 6. `render_text_solid` / `render_text_blended` 返回 `SDL_Surface*`，所有权归调用方，需 `SDL_FreeSurface`。

## 1 模块定位

`sdl2_font` 继承 [core/ui_device.md §3](../../core/ui_device.md) 的 `ui_font` 接口，包住 SDL_ttf 的 `TTF_Font`，提供文本度量、字形度量与文本渲染面。文本绘制本身由 [sdl2_renderer.md §5](sdl2_renderer.md) 的 `draw_text` 内部完成，字形纹理不经过 `ui_glyph::texture`。

| 相邻模块 | 分工 | 本模块与之的关系 |
|---|---|---|
| [core/ui_device.md](../../core/ui_device.md) | `ui_font`、`ui_glyph`、`size` 定义 | 继承 `ui_font` |
| [sdl2_device.md](sdl2_device.md) | 字体创建入口 | `create_font`/`create_default_font` 产出实例并注入析构回调 |
| [sdl2_renderer.md](sdl2_renderer.md) | 文本绘制 | 消费 `get_ttf_font()` |

设计要点：

1. 度量与渲染分离。`get_glyph` 只出度量，纹理恒为 `nullptr`，渲染时按需由 renderer 建纹理。
2. 析构回调。与 [sdl2_texture.md §4](sdl2_texture.md) 相同的 P2-2 机制，供 device 递减计数。
3. LRU 缓存独立成类。`sdl2_font_cache` 为进程单例，带互斥锁，容量默认 64。

## 2 引入方式与依赖

```cpp
#include <UI/Window/backend/sdl2/sdl2_font.h>
```

头文件内部引入树：

```text
sdl2_font.h
├── #include "../../core/ui_renderer.h"   → include/UI/Window/core/ui_renderer.h（ui_font、ui_glyph、ui_error）
├── <SDL2/SDL.h> <SDL2/SDL_ttf.h>
└── 标准库：<string> <unordered_map> <unordered_set> <list> <memory> <sstream> <mutex> <functional>
```

| 依赖 | 用途 |
|---|---|
| SDL_ttf | `TTF_Font` 度量与文本渲染 |
| mylib_ui_sdl2 | 链接目标（构建目标 mylib_ui_sdl2） |

## 3 类型定义

### 3.1 `struct font_cache_entry`

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| font | `std::shared_ptr<sdl2_font>` | 空 | 缓存的字体对象 |
| last_access | `uint64_t` | 0 | 最近访问序号（`m_access_counter` 递增赋值） |

### 3.2 `class sdl2_font_cache`

进程内单例（`instance()` 返回静态局部对象），`std::unordered_map<std::string, font_cache_entry>` 存储。

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `m_cache` | `std::unordered_map<std::string, font_cache_entry>` | 空 | 键为 `path + "_" + size` |
| `m_max_capacity` | `size_t` | 64 | 容量上限 |
| `m_access_counter` | `uint64_t` | 0 | 访问序号 |
| `m_mutex` | `mutable std::mutex` | 无 | 互斥锁 |

## 4 API 参考

### 4.1 `sdl2_font` 构造与析构

#### `sdl2_font(TTF_Font* font, const std::string& path, int size)`

| 参数 | 类型 | 说明 |
|---|---|---|
| font | `TTF_Font*` | 已打开的字体，不可为空 |
| path | `const std::string&` | 字体路径，仅记录 |
| size | int | 字号 |

- 成功值：对象构造完成。
- 失败值：`font` 为空抛 `ui_error("Cannot create sdl2_font from null TTF_Font")`。

#### `~sdl2_font()`

`TTF_CloseFont(m_font)` 并置空，随后调用 `m_on_destroy`（若已设置）。

#### `void set_destroy_callback(std::function<void()> cb)`

| 参数 | 类型 | 说明 |
|---|---|---|
| cb | `std::function<void()>` | 析构回调，`std::move` 存入 |

### 4.2 度量

#### `size measure_text(const std::string& text)`

- 成功值：`{w, h}`，取自 `TTF_SizeUTF8`。
- 失败值：`m_font` 为空、text 为空、或 `TTF_SizeUTF8` 非 0 时返回 `{0, 0}`。

#### `bool get_glyph(char32_t codepoint, ui_glyph& glyph)`

| 参数 | 类型 | 说明 |
|---|---|---|
| codepoint | `char32_t` | 码点，转 `Uint16` 后使用 |
| glyph | `ui_glyph&` | 输出度量 |

- 返回值：恒为 `true`。
- 处理流程（与实现一致）：
  1. `m_font` 为空：填回退值（`width = size/2`、`height = size`、`x_offset = 0`、`y_offset = 0`、`advance_x = float(size/2)`、`advance_y = 0`、`texture = nullptr`）返回 true。
  2. `TTF_GlyphMetrics(m_font, static_cast<Uint16>(codepoint), &minx, &maxx, &miny, &maxy, &advance)` 非 0：填同款回退值返回 true。
  3. 成功：`width = maxx - minx`、`height = maxy - miny`、`x_offset = minx`、`y_offset = miny`、`advance_x = float(advance)`、`advance_y = 0`、`texture = nullptr`。

#### 其余度量接口

| 签名 | 返回 | 说明 |
|---|---|---|
| `int get_font_size() const` | `m_size` | 构造传入字号 |
| `const std::string& get_font_path() const` | `m_path` | 字体路径 |
| `int get_line_height() const` | `TTF_FontLineSkip` | 字体为空返回 0 |
| `int get_ascent() const` | `TTF_FontAscent` | 字体为空返回 0 |
| `int get_descent() const` | `TTF_FontDescent` | 字体为空返回 0 |
| `void* get_native_handle() const` | `m_font`（`void*`） | TTF_Font 句柄 |
| `TTF_Font* get_ttf_font() const` | `m_font` | SDL_ttf 专用访问 |
| `bool is_valid() const` | `m_font != nullptr` | 有效性 |

### 4.3 文本渲染

| 签名 | 返回 | 说明 |
|---|---|---|
| `SDL_Surface* render_text_solid(const std::string& text, const color& c)` | `TTF_RenderUTF8_Solid` 结果 | 空文本或无字体返回 `nullptr` |
| `SDL_Surface* render_text_blended(const std::string& text, const color& c)` | `TTF_RenderUTF8_Blended` 结果 | 同上 |

颜色按 `{c.r, c.g, c.b, c.a}` 转 `SDL_Color`。返回的 `SDL_Surface*` 由调用方 `SDL_FreeSurface`。

### 4.4 `sdl2_font_cache` 接口

#### `std::shared_ptr<sdl2_font> get_or_load(const std::string& path, int size)`

| 参数 | 类型 | 说明 |
|---|---|---|
| path | `const std::string&` | 字体路径 |
| size | int | 字号 |

- 成功值：缓存命中或新加载的 `shared_ptr<sdl2_font>`。
- 失败值：`TTF_OpenFont` 失败返回 `nullptr`，不抛异常。
- 处理流程（与实现一致）：
  1. 加锁，构造键 `path + "_" + size`。
  2. 命中缓存：刷新 `last_access = ++m_access_counter` 并返回。
  3. `m_cache.size() >= m_max_capacity` 时先 `evict_lru()`。
  4. `TTF_OpenFont` 打开字体，失败返回 `nullptr`。
  5. 包装 `shared_ptr<sdl2_font>`，记 `last_access`，写入缓存并返回。

#### 其余接口

| 签名 | 返回 | 说明 |
|---|---|---|
| `void clear()` | 无 | 清空缓存并重置访问计数，加锁 |
| `void remove(const std::string& path, int size)` | 无 | 按键删除单条，加锁 |
| `size_t size() const` | 条目数 | 加锁 |
| `void set_max_capacity(size_t max_cap)` | 无 | 设置容量上限，加锁 |
| `size_t get_max_capacity() const` | `m_max_capacity` | 未加锁 |

## 5 行为详解

### 5.1 字形码点范围

| codepoint | 行为 |
|---|---|
| BMP 内（≤ 0xFFFF） | `TTF_GlyphMetrics` 正常查询 |
| 超出 BMP | `static_cast<Uint16>` 截断低 16 位，查询的是错误码点的度量 |

emoji、CJK 扩展区等超出 BMP 的字符度量不可靠，但 `get_glyph` 仍返回 true。

### 5.2 失败路径

| 失败点 | measure_text | get_glyph | render_text_* |
|---|---|---|---|
| `m_font` 为空 | `{0, 0}` | 回退值，返回 true | `nullptr` |
| 文本为空 | `{0, 0}` | 不适用 | `nullptr` |
| SDL_ttf 调用失败 | `{0, 0}` | 回退值，返回 true | `nullptr` |

### 5.3 LRU 淘汰

| 事件 | 行为 |
|---|---|
| 缓存命中 | `last_access` 刷新为新序号 |
| 插入前容量满 | `evict_lru()` 线性扫 `m_cache` 找最小 `last_access`，删除一条 |
| `set_max_capacity` 调小 | 不立即淘汰，下次插入时按新上限裁剪 |

`m_access_counter` 单调递增，`clear()` 时归零。

### 5.4 并发与内存

- `get_or_load`、`clear`、`remove`、`size`、`set_max_capacity` 在 `m_mutex` 下执行；`get_max_capacity()` 读 `m_max_capacity` 未加锁。
- 缓存以 `shared_ptr` 持有字体，缓存条目存活期间 `TTF_Font` 不关闭；进程静态单例的缓存条目可能晚于 device 销毁，析构回调捕获共享统计块的机制（见 [sdl2_device.md §5](sdl2_device.md)）保证此时计数递减仍安全。
- `sdl2_font` 本体不加锁，多线程同时度量同一实例由调用方协调。

## 6 旧版兼容接口

无 deprecated 接口。LRU 缓存与析构回调是现行机制，无历史替代写法。

## 7 完整示例

> 以下示例依据源码推导，示例未编译运行。

### 7.1 度量文本与字形

```cpp
#include <UI/Window/backend/sdl2/sdl2_font.h>

int main() {
    TTF_Font* ttf = /* TTF_OpenFont 的结果 */ nullptr;
    if (!ttf) return 1;
    ui::sdl2_font font(ttf, "simhei.ttf", 16);   // ① 空 TTF_Font 抛 ui_error

    ui::size sz = font.measure_text("hello");    // ② 失败返回 {0,0}
    ui::ui_glyph g;
    font.get_glyph(U'A', g);                     // ③ 恒返回 true，度量在 g 中
    return (sz.width > 0 && g.advance_x > 0) ? 0 : 2;
}
```

### 7.2 使用 LRU 字体缓存

```cpp
#include <UI/Window/backend/sdl2/sdl2_font.h>

std::shared_ptr<ui::sdl2_font> get_font() {
    auto& cache = ui::sdl2_font_cache::instance();
    cache.set_max_capacity(128);                              // ① 调容量
    auto f = cache.get_or_load("C:/Windows/Fonts/simhei.ttf", 16);  // ② 失败返 nullptr
    return f;
}
```

### 7.3 渲染文本并释放表面

```cpp
#include <UI/Window/backend/sdl2/sdl2_font.h>

SDL_Surface* make_text(ui::sdl2_font& font, const std::string& s) {
    SDL_Surface* surf = font.render_text_blended(s, ui::color{255, 255, 255, 255});
    if (!surf) return nullptr;                    // 空文本或渲染失败
    // 使用完毕由调用方 SDL_FreeSurface(surf)
    return surf;
}
```

## 8 常见问题

**`get_glyph()` 返回 true 就代表字形存在吗？**
不代表。字体为空或 `TTF_GlyphMetrics` 失败时函数填回退度量并同样返回 true，`texture` 恒为 `nullptr`。判断字形是否真实可用要看度量值本身或上层字形表。

**中文或 emoji 的字形宽度为什么不对？**
`get_glyph` 把码点截断为 16 位，超出 BMP 的字符查询的是截断后码点的度量。CJK 基本区在 BMP 内不受影响，emoji 与扩展区会出错。

**`create_font()` 抛异常，`get_or_load()` 却返回 `nullptr`？**
两者是不同入口的既定语义：device 创建路径失败抛 `ui_error`，缓存路径失败返回空指针。缓存调用方必须检查 `nullptr`。

**缓存里的字体什么时候真正释放？**
`shared_ptr` 引用计数归零时。缓存条目、控件、静态持有者任一存在就不释放；`clear()` 或 `remove()` 只是丢掉缓存引用。

**`render_text_blended` 的结果谁来释放？**
调用方负责 `SDL_FreeSurface`。函数本身只在空文本或无字体时返回 `nullptr`。
