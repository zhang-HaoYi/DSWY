# rhi_ui_font_impl 模块手册

> 模块文件：include/UI/Window/backend/rhi/rhi_ui_font_impl.h（声明）+ src/ui_rhi/rhi_ui_font_impl.cpp（实现）
> 职责：基于 stb_truetype 的 RHI 字体实现，负责字体加载、字形栅格化、SDF 生成与系统字体扫描。
> 交叉链接：[core/ui_device.md §3](../../core/ui_device.md)、[glyph_atlas.md §1](glyph_atlas.md)、[rhi_ui_renderer.md §1](rhi_ui_renderer.md)、[rhi_ui_device.md §4](rhi_ui_device.md)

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
> 1. 类注释声明的已知限制：不支持 .ttc 字体集合、不支持 WOFF/WOFF2 压缩字体、不支持彩色字体、不支持可变字体。
> 2. `find_system_default_font()` 的 Windows 首选列表把 msyh.ttc（微软雅黑）排第一，而 src/ui_rhi/rhi_ui_font_impl.cpp 的注释提示 msyh.ttc 可能与 stb_truetype 不兼容，`load_default_font()` 的实现优先尝试 .ttf、其次 .ttc。默认字体能否加载取决于机器上实际存在的字体文件。
> 3. `system_font_scanner` 的扩展名过滤接受 .woff/.woff2，扫描结果里会出现加载层并不支持的字体，按其路径 `load()` 会失败。
> 4. `get_line_height()` 返回 `int(m_font_size * 1.2f)`，小数部分被截断（例如 15 号字体行高 18）。
> 5. `set_fallback_fonts()` 保存裸指针，备用字体对象的生命周期由调用方保证；悬垂后 `get_glyph()` 会跟随访问。
> 6. `get_native_handle()` 返回 `stbtt_fontinfo*`（以 `void*` 形式），`m_font_info` 为 `nullptr` 时返回 `nullptr`。

## 1 模块定位

`rhi_ui_font_impl` 继承 [core/ui_device.md §3](../../core/ui_device.md) 的 `ui_font` 接口，把 stb_truetype 的字体解析、字形栅格化与 [glyph_atlas.md](glyph_atlas.md) 的图集管理接在一起，供 [rhi_ui_renderer.md §5](rhi_ui_renderer.md) 绘制文本时取字形。本头文件还内联提供一套跨平台系统字体扫描工具（`get_system_font_directories`、`find_system_default_font`、`system_font_scanner`），供字体加载与默认字体查找共用。

| 相邻模块 | 分工 | 本模块与之的关系 |
|---|---|---|
| [core/ui_device.md](../../core/ui_device.md) | `ui_font` 基类 | 实现 `get_glyph`、`measure_text` 等虚函数 |
| [glyph_atlas.md](glyph_atlas.md) | 字形图集与图集纹理 | 持有 `glyph_atlas` 与 `atlas_texture`，字形写入图集 |
| [rhi_ui_device.md](rhi_ui_device.md) | 设备层字体创建 | `create_font()` 最终产出本类实例 |
| [rhi_ui_renderer.md](rhi_ui_renderer.md) | 文本绘制 | 通过 `get_atlas()` / `get_atlas_texture()` 取图集渲染 |

设计要点：

1. 按需栅格化。字形在 `get_glyph()` 首次访问时栅格化并缓存到 `m_glyphs`，同时尝试写入图集。
2. 双通道字形存放。优先放图集（`in_atlas = true`），图集不可用时降级用遗留 GL 纹理 ID（`legacy_gl_texture_id`）。
3. 备用字体链。当前字体缺字时按 `m_fallback_fonts` 的排列顺序依次尝试。
4. 可选 SDF 模式。开启后字形以有符号距离场形式存储，支持放大时无损缩放。

## 2 引入方式与依赖

```cpp
#include <UI/Window/backend/rhi/rhi_ui_font_impl.h>
```

头文件内部引入树：

```text
rhi_ui_font_impl.h
├── #include "../../core/ui_context.h"          → include/UI/Window/core/ui_context.h
├── #include "../../core/ui_device.h"           → include/UI/Window/core/ui_device.h（ui_font 基类）
├── #include "rhi_ui_renderer.h"                → include/UI/Window/backend/rhi/rhi_ui_renderer.h
├── #include "glyph_atlas.h"                    → include/UI/Window/backend/rhi/glyph_atlas.h（图集）
├── #include "../../../../rhi/active_device.h"  → include/rhi/active_device.h
├── #include "../../../../message/print.hpp"    → include/message/print.hpp（扫描日志）
├── <stb_truetype.h>                            → 第三方 stb_truetype
├── 平台头：Windows 为 <Windows.h> <ShlObj.h>（WIN32_LEAN_AND_MEAN、NOMINMAX）；
│           其余平台为 <dirent.h> <sys/stat.h> <cstdlib>
└── 标准库：<memory> <vector> <unordered_map> <fstream> <sstream> <mutex> <algorithm>
```

| 依赖 | 用途 |
|---|---|
| stb_truetype | 字体解析与字形栅格化（实现文件使用） |
| glyph_atlas | 字形图集分配与 GPU 上传 |
| Windows ShlObj（`SHGetFolderPathA(CSIDL_FONTS)`） | 仅 Windows 且仅用于系统字体目录枚举 |
| mylib_ui_rhi | 链接目标（构建目标 mylib_ui_rhi） |

## 3 类型定义

### 3.1 `struct font_info`

字体元信息，由 `system_font_scanner` 填充。

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| name | `std::string` | 空 | 文件名去掉扩展名（`extract_font_name` 的结果） |
| path | `std::string` | 空 | 字体文件完整路径 |
| is_bold | bool | false | 文件名含 "Bold" 或 "bold" 时为 true |
| is_italic | bool | false | 文件名含 "Italic" 或 "italic" 时为 true |

### 3.2 `struct rhi_ui_font_impl::glyph_data`

单个字形的栅格化结果与存放位置。

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| atlas_entry | `atlas_glyph_entry` | 默认构造 | 图集内位置信息 |
| in_atlas | bool | false | 是否已写入图集 |
| legacy_gl_texture_id | `void*` | `nullptr` | 遗留 GL 纹理 ID，图集不可用时的降级路径 |
| width / height | int | 0 | 字形位图尺寸 |
| x_offset / y_offset | int | 0 | 绘制偏移 |
| advance_x / advance_y | int | 0 | 前进量 |

### 3.3 便捷函数

```cpp
inline std::vector<std::string> get_system_font_directories();
inline bool find_system_default_font(std::string& out_path);
inline const std::vector<font_info>& get_system_fonts();
inline bool find_system_font(const std::string& name, font_info& result);
```

| 函数 | 返回 | 说明 |
|---|---|---|
| `get_system_font_directories()` | 目录列表 | Windows：`SHGetFolderPathA(CSIDL_FONTS)` 结果加 `C:\Windows\Fonts`；macOS：`/System/Library/Fonts`、`/System/Library/Fonts/Supplemental`、`/Library/Fonts`、`$HOME/Library/Fonts`；Linux：`/usr/share/fonts`、`/usr/local/share/fonts`、`$HOME/.fonts` |
| `find_system_default_font(out_path)` | 找到返回 true | 按平台候选列表逐目录逐名称探测文件是否存在（`std::ifstream` 打开测试），找到第一个即返回 |
| `get_system_fonts()` | `const std::vector<font_info>&` | 转发 `system_font_scanner::instance().get_fonts()`，首次调用触发扫描 |
| `find_system_font(name, result)` | 找到返回 true | 按 `font_info::name` 精确匹配 |

Windows 默认字体候选顺序（外层遍历目录，内层按下表顺序探测）：

| 顺序 | 文件名 | 注释标注 |
|---|---|---|
| 1 | msyh.ttc | 微软雅黑，支持中文 |
| 2 | msyhbd.ttc | 微软雅黑粗体 |
| 3 | simhei.ttf | 黑体，支持中文 |
| 4 | simsun.ttc | 宋体，支持中文 |
| 5 | segoeui.ttf | Segoe UI，仅英文 |
| 6 | arial.ttf | Arial，仅英文 |
| 7 | consola.ttf | Consolas，仅英文 |
| 8 | times.ttf | Times New Roman，仅英文 |
| 9 | tahoma.ttf | Tahoma，仅英文 |

macOS 候选：`/System/Library/Fonts/Helvetica.ttc`、`/System/Library/Fonts/Supplemental/Arial.ttf`、`/Library/Fonts/Arial.ttf`。Linux 候选：DejaVuSans（两个路径）、LiberationSans-Regular、NotoSans-Regular、Ubuntu-R。

### 3.4 `class system_font_scanner`

系统字体扫描器，进程内单例（`instance()` 返回静态局部对象）。

| 接口 | 返回 | 说明 |
|---|---|---|
| `void scan()` | 无 | `m_scanned` 为 true 时直接返回；否则遍历 `get_font_directories()` 递归扫描，完成后打印 `<FontScanner> 发现 N 个字体文件` |
| `const std::vector<font_info>& get_fonts()` | 字体列表 | 先 `scan()` 再返回 |
| `bool find_font(const std::string& name, font_info& result)` | 命中 true | 先 `scan()`，按 name 精确匹配，命中拷贝到 result |
| `size_t get_font_count()` | 数量 | 先 `scan()` |
| `void rescan()` | 无 | 置 `m_scanned = false`、清空列表后重新 `scan()` |

递归规则：目录进入递归（跳过 `.` 与 `..`），文件按 `is_font_file()` 过滤。`is_font_file()` 取扩展名转小写后与 `.ttf`、`.ttc`、`.otf`、`.woff`、`.woff2` 比较。

## 4 API 参考

### 4.1 加载

#### `bool load(const std::string& font_path, int size)`

```cpp
bool load(const std::string& font_path, int size);
```

| 参数 | 类型 | 说明 |
|---|---|---|
| font_path | `const std::string&` | 字体文件路径 |
| size | int | 字号，写入 `m_font_size` |

- 成功值：`true`。
- 失败值：文件读取或 stb_truetype 解析失败时 `false`（实现见 src/ui_rhi/rhi_ui_font_impl.cpp）。
- 处理流程：读取文件到 `m_font_buffer`，用 stb_truetype 解析出 `m_font_info`，置 `m_initialized`。默认字体回退由 `load_default_font()` 负责（优先 .ttf，其次 .ttc）。

#### `bool load_from_memory(const void* data, size_t data_size, int font_size)`

```cpp
bool load_from_memory(const void* data, size_t data_size, int font_size);
```

| 参数 | 类型 | 说明 |
|---|---|---|
| data | `const void*` | 字体文件内存镜像 |
| data_size | `size_t` | 镜像字节数 |
| font_size | int | 字号 |

- 成功值：`true`；解析失败返回 `false`。
- 与 `load()` 的差别仅在数据来源，解析与后续字形管线一致。

### 4.2 字形与度量（override 自 ui_font）

| 签名 | 返回 | 说明 |
|---|---|---|
| `bool get_glyph(char32_t codepoint, ui_glyph& glyph)` | 命中 true | 查 `m_glyphs`，未命中调用 `rasterize_glyph()`；仍缺失时走 `set_fallback_glyph()` 依次尝试备用链 |
| `size measure_text(const std::string& text)` | 文本尺寸 | 按字形前进量累计，实现见 .cpp |
| `int get_font_size() const` | `m_font_size` | 当前字号 |
| `int get_line_height() const` | `int(m_font_size * 1.2f)` | 行高，小数截断 |
| `const std::string& get_font_path() const` | `m_font_path` | 加载路径 |
| `int get_ascent() const` | 基线以上高度 | 实现于 src/ui_rhi/rhi_ui_font_impl.cpp，取自 stbtt 字体度量 |
| `int get_descent() const` | 基线以下深度 | 同上 |
| `void* get_native_handle() const` | `m_font_info`（`stbtt_fontinfo*`） | 未加载时为 `nullptr` |

### 4.3 图集访问

| 签名 | 返回 | 说明 |
|---|---|---|
| `glyph_atlas* get_atlas() const` | 图集裸指针 | 构造时创建，随字体对象析构销毁 |
| `atlas_texture* get_atlas_texture() const` | 图集纹理裸指针 | 可能为 `nullptr`（图集尚未创建纹理时） |

### 4.4 备用字体链

```cpp
void set_fallback_fonts(std::vector<rhi_ui_font_impl*> fallbacks);
const std::vector<rhi_ui_font_impl*>& get_fallback_fonts() const;
```

| 参数 | 类型 | 说明 |
|---|---|---|
| fallbacks | `std::vector<rhi_ui_font_impl*>` | 按优先级排列的备用字体，裸指针，所有权不变 |

- 当前字体对某码点无字形时，`set_fallback_glyph()` 按顺序在备用链中查找。
- 备用字体对象由调用方管理生命周期，链内指针悬垂后无任何防护。

### 4.5 SDF 模式

| 签名 | 返回 | 说明 |
|---|---|---|
| `void set_sdf_mode(bool enabled)` | 无 | 切换字形纹理为有符号距离场，支持无损缩放 |
| `bool get_sdf_mode() const` | `m_sdf_mode` | 默认 false |

SDF 生成的内部入口：

```cpp
static std::vector<uint8_t> generate_sdf(
    const uint8_t* alpha_bitmap, int width, int height, int spread = 8);
```

| 参数 | 类型 | 说明 |
|---|---|---|
| alpha_bitmap | `const uint8_t*` | 输入灰度位图 |
| width / height | int | 位图尺寸 |
| spread | int | 距离场传播范围（像素），默认 8，越大缩放余量越大 |

### 4.6 私有辅助（实现说明用）

| 函数 | 作用 |
|---|---|
| `void cleanup()` | 释放 `m_font_buffer`、`m_font_info` 与字形资源，析构函数调用 |
| `bool load_default_font()` | 默认字体查找与加载，优先 .ttf 其次 .ttc |
| `void find_all_system_fonts(std::vector<std::string>& out_fonts)` | 收集系统字体路径列表 |
| `void set_fallback_glyph(char32_t codepoint, ui_glyph& glyph)` | 备用链查找 |
| `void fill_glyph_from_data(const glyph_data& gd, ui_glyph& glyph)` | 由 `glyph_data` 填充对外的 `ui_glyph` |
| `void preload_common_glyphs()` | 预栅格化常用字形 |
| `bool rasterize_glyph(char32_t codepoint, glyph_data& gd)` | stb_truetype 栅格化单字形 |

## 5 行为详解

### 5.1 字形获取链路

1. `get_glyph(codepoint)` 查 `m_glyphs` 缓存。
2. 未命中调用 `rasterize_glyph()` 栅格化，结果记入 `m_glyphs`，按可用性写入图集或遗留 GL 纹理。
3. 栅格化失败且 `m_fallback_fonts` 非空时，按序在备用字体中重复 1、2。
4. 全部失败由 `get_glyph` 返回 false（上层按缺失字形处理）。

### 5.2 平台差异

| 平台 | 字体目录来源 | 默认字体候选 |
|---|---|---|
| Windows | `SHGetFolderPathA(CSIDL_FONTS)` 加 `C:\Windows\Fonts` | msyh.ttc、msyhbd.ttc、simhei.ttf、simsun.ttc、segoeui.ttf、arial.ttf、consola.ttf、times.ttf、tahoma.ttf |
| macOS | 系统与用户字体目录 4 处 | Helvetica.ttc、Arial.ttf |
| Linux | `/usr/share/fonts`、`/usr/local/share/fonts`、`$HOME/.fonts` | DejaVuSans、LiberationSans-Regular、NotoSans-Regular、Ubuntu-R |

目录遍历为递归：Windows 用 `FindFirstFileA`/`FindNextFileA`，其余平台用 `opendir`/`readdir` + `stat`。任一目录打不开时静默跳过。

### 5.3 扫描结果与加载能力的差距

| 格式 | 扫描 `is_font_file()` 接受 | 加载层支持 |
|---|---|---|
| .ttf | 是 | 是 |
| .ttc | 是 | 类注释声明不支持字体集合 |
| .otf | 是 | 未在注释中声明 |
| .woff / .woff2 | 是 | 注释明确不支持 |
| 彩色字体 / 可变字体 | 按扩展名收录 | 注释明确不支持 |

### 5.4 并发与内存

- 头文件含 `mutable std::mutex m_mutex`，加锁范围以 src/ui_rhi/rhi_ui_font_impl.cpp 为准；`system_font_scanner` 本身无锁，多线程首次调用 `scan()` 依赖静态局部对象初始化的线程安全。
- `m_font_buffer` 由 `load()` 分配、`cleanup()` 与析构释放；`m_font_info` 指向该缓冲内的解析结果，`get_native_handle()` 的有效性与字体对象相同步。
- `glyph_atlas` 由 `std::unique_ptr` 持有，`atlas_texture` 为 `std::shared_ptr`。

## 6 旧版兼容接口

无 deprecated 接口。`legacy_gl_texture_id`（`glyph_data` 字段）是图集不可用时的降级通道，仍属现行实现路径。

## 7 完整示例

> 以下示例依据源码推导，示例未编译运行。

### 7.1 加载字体并度量文本

```cpp
#include <UI/Window/backend/rhi/rhi_ui_font_impl.h>

int main() {
    ui::rhi_ui_font_impl font;
    if (!font.load("C:/Windows/Fonts/simhei.ttf", 16)) {  // ① 显式加载 .ttf，避开 .ttc 风险
        return 1;
    }
    ui::size sz = font.measure_text("你好 world");         // ② 按字形前进量累计
    int line_h = font.get_line_height();                  // ③ int(16 * 1.2f) = 19
    return (sz.width > 0 && line_h == 19) ? 0 : 2;
}
```

### 7.2 扫描系统字体并按名称查找

```cpp
#include <UI/Window/backend/rhi/rhi_ui_font_impl.h>
#include <cstdio>

int main() {
    for (const auto& f : ui::get_system_fonts()) {        // ① 首次访问触发递归扫描
        std::printf("%s -> %s\n", f.name.c_str(), f.path.c_str());
    }
    ui::font_info info;
    if (ui::find_system_font("simhei", info)) {           // ② 名称精确匹配（不含扩展名）
        std::printf("bold=%d italic=%d\n", info.is_bold, info.is_italic);
    }
    ui::system_font_scanner::instance().rescan();         // ③ 安装新字体后重扫
    return 0;
}
```

### 7.3 SDF 模式与备用字体链

```cpp
#include <UI/Window/backend/rhi/rhi_ui_font_impl.h>

void setup_fonts(ui::rhi_ui_font_impl& main_font,
                 ui::rhi_ui_font_impl& fallback) {
    main_font.set_sdf_mode(true);                          // ① 放大时无损缩放
    main_font.set_fallback_fonts({&fallback});             // ② 裸指针，生命周期由调用方保证
    ui::ui_glyph g;
    if (!main_font.get_glyph(U'生', g)) {                  // ③ 主字体缺失时走备用链
        // 两个字体都没有该字形
    }
}
```

## 8 常见问题

**为什么默认字体可能加载失败？**
`find_system_default_font()` 的 Windows 首选是 msyh.ttc，而实现注释说明 .ttc 集合与 stb_truetype 可能不兼容，`load_default_font()` 因此先找 .ttf 再退 .ttc。需要稳定结果时用 `load()` 显式指定一个 .ttf 路径。

**`system_font_scanner` 扫出来的字体都能加载吗？**
不能。`is_font_file()` 按扩展名收录 .woff/.woff2 与 .ttc，但加载层注释声明不支持 WOFF 与 .ttc 集合。对扫描结果执行 `load()` 前应按扩展名过滤。

**`get_line_height()` 为什么和 1.2 倍字号对不上？**
返回值是 `int(m_font_size * 1.2f)` 的截断结果。字号 15 时 `15 * 1.2f = 18.0f`，返回 18；涉及浮点误差或小数倍时以截断后的整数为准。

**备用字体链里的对象要怎么管理？**
`set_fallback_fonts()` 只保存裸指针，不增减引用计数。备用字体必须比主字体活得久，或在主字体析构前先清空链。

**SDF 模式打开后字形会变模糊吗？**
SDF 字形以距离场存储，放大时由着色器重建边缘，`generate_sdf()` 默认 spread=8 像素。超出 spread 余量的极端放大同样会失真。
