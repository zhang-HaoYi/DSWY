# examples / 灵枢 · tui —— 终端 TUI 分册

> **定位**：`--TUI`/`--tui` 的全屏终端界面（T3 骨架 + T4 五页框架）。T3 交付最小可运行骨架（初始化终端、全屏画布、统一事件轮询、RAII 恢复退出）；T4 在其上扩展为「当前页 + 页面切换」结构：五页枚举与注册表、整屏布局（标题栏 + 左导航右内容分栏 + 状态条）、焦点管理与可单测的键位路由。页面真实内容留给 T5-T7 经注册点填充。
> 模块文件：`examples/灵枢/src/ui/lingshu_tui.h`、`lingshu_tui.cpp`（主循环）、`lingshu_tui_pages.h`、`lingshu_tui_pages.cpp`（五页框架）；角色接缝 `examples/灵枢/src/roles/role_tui.h/.cpp`（就绪链见 [roles.md](./roles.md) §6）
> 职责：TUI 上下文承载、页面注册表与键位路由、整屏绘制、主循环与终端恢复；不含后端探活/拉起（归角色层）、不含业务页面（归 T5-T7）。
> 交叉：解析与互斥 [cli.md](./cli.md)、角色接缝 [roles.md](./roles.md)、总览 [README.md](./README.md)；库侧 [Terminal 手册](../../ui/Terminal/README.md)（键码 [terminal_ui.md](../../ui/Terminal/terminal_ui.md) §3.4.1、列表 [list_view.md](../../ui/Terminal/control/list_view.md)、分割面板 [split_panel.md](../../ui/Terminal/control/split_panel.md)）。

## 目录

- [1 模块定位与约束](#1-模块定位与约束)
- [2 API 参考](#2-api-参考)
- [3 页面框架与接缝](#3-页面框架与接缝)
- [4 主循环与画面](#4-主循环与画面)
- [5 整屏布局与选型理由](#5-整屏布局与选型理由)
- [6 键位表](#6-键位表)
- [7 构建与链接](#7-构建与链接)
- [8 T5-T7 扩展指南（最小开始）](#8-t5-t7-扩展指南最小开始)
- [9 测试、人工验收与易错点](#9-测试人工验收与易错点)

## 1 模块定位与约束

| 约束 | 口径 | 检查面 |
|------|------|--------|
| 方案 C1（不受 LINGSHU_BUILD_UI 管辖） | `lingshu_tui.*`、`lingshu_tui_pages.*` 与 `role_tui.*` 无条件进 `ling_shu` 源列表，不被该宏包裹，不新增 TUI 专属 CMake 选项；无参启动器 `run_launcher` 与其 `ui_placeholder` 占位逻辑保持现状 | grep 两组源文件无 `#ifdef LINGSHU_BUILD_UI`；默认 OFF 构建可跑 `--TUI` |
| 方案 C7（include 面） | TUI 源只 include `UI/Terminal/**` 与本例自有头（`ui/lingshu_tui.h`、`ui/lingshu_tui_pages.h` 等），不引窗口 / 声明式 / sidebar / dock / toolbar 构型 | grep TUI 源 `#include` 行 |
| 方案 C10（无 GUI 依赖） | 只用控制台 VT 输出与原始输入（`terminal_ui_manager` / `canvas`），无显示服务器依赖 | grep 源无 Window / declarative 路径 include |
| 约束 C2（退出路径） | 角色与 TUI 的退出提示只用 std::cout/std::cerr，不经 MES；顶层异常仍由 `main.cpp` 兜底退 3 | 代码审查 |
| 方案 C2（拉起失败退 3） | 探活不健康 → 拉起 `--server` → 就绪超时：打印人读原因退 3；后端已运行直接进入 | 进程级人工验证（见 §9） |

## 2 API 参考

### 2.1 T3 入口与上下文（lingshu_tui.h）

| API | 签名 | 说明 |
|-----|------|------|
| `TuiContext` | `struct TuiContext { std::string exe_dir_; std::uint16_t port_; }` | 运行上下文：exe 目录（UTF-8）与已就绪的后端端口，供页面读配置/访问后端 |
| `TuiPageDraw` | `std::function<void(canvas&, const TuiContext&, int width, int height)>` | 整帧覆盖回调类型（T3 兼容逃生舱） |
| `tui_set_page_draw` | `void tui_set_page_draw(TuiPageDraw draw)` | 注册整帧覆盖器；注册后接管全部画面与键位（回到 T3 行为），传空函数恢复五页框架 |
| `lingshu_tui_run` | `int lingshu_tui_run(const std::string& exe_dir, std::uint16_t port)` | 主循环入口：初始化 → 复位五页外壳 → 循环画帧/轮询/路由 → 退出恢复终端；返回 0 |

### 2.2 五页框架（lingshu_tui_pages.h）

| 类别 | API | 说明 |
|------|-----|------|
| 页枚举 | `enum class TuiPageId { chat, model_server, library, model_search, settings }` | 顺序即导航顺序与数字键 1-5 的切页顺序 |
| 常量 | `kTuiPageCount = 5`、`kTuiNavRatioDefault = 0.11f`、`kTuiNavRatioMin/Max = 0.1f/0.9f`、`kTuiMinFrameWidth/Height = 24/8`、`kTuiProbeEntryOk` | k + 大驼峰；比例口径与 split_panel 手册一致 |
| 焦点 | `enum class TuiFocusArea { nav, page }` | 左导航栏 / 右页内容区 |
| 键位结果 | `enum class TuiKeyResult { ignored, consumed, quit }` | `tui_handle_key` 返回口径 |
| 路由 | `enum class TuiRouteAction { none, quit, focus_page, focus_nav, switch_page, nav_input }`、`struct TuiRouteDecision { action_; value_; }` | `tui_route_key` 的决策输出 |
| 路由纯函数 | `TuiRouteDecision tui_route_key(int key, TuiFocusArea focus, bool page_consumed, bool page_focusable, int page_count)` | 键位分发表（判定顺序见 §3.3），无副作用，直接单测 |
| 映射纯函数 | `TuiPageId tui_page_from_nav_index(int)`、`int tui_nav_index_from_page(TuiPageId)` | 导航下标 ↔ 页枚举，越界钳到首末页 |
| 比例纯函数 | `float tui_clamp_nav_ratio(float)` | 钳到手册口径 [0.1, 0.9] |
| 分栏纯函数 | `struct TuiSplitBounds { rect nav_; rect content_; }`、`tui_split_bounds(const rect& main, float ratio)` | nav_ + 1 列分隔条 + content_ 铺满主区；宽度 < 3 给零宽退化结果 |
| 状态条纯函数 | `std::string tui_build_status_text(const TuiContext&, TuiPageId, TuiFocusArea, std::string_view probe_state)` | 当前页 / 焦点 / 后端地址与探活状态 / 键位提示 |
| 页接缝 | `using TuiPageKey = std::function<bool(int key, const TuiContext&, const rect& bounds, bool focused)>` | 焦点在页时逐键调用；true = 页内消费（页只改状态，画面下帧统一重画） |
| 页接缝 | `using TuiPageDrawFn = std::function<void(canvas&, const TuiContext&, const rect& bounds, bool focused)>` | 每帧调用，bounds 为页内容区内区（已扣边框） |
| 页定义 | `struct TuiPageDef { id_; title_; draw_; on_key_; focusable_; }` | draw_/on_key_ 可空；focusable_ 决定 Tab 能否进页区 |
| 注册表 | `TuiPageDef tui_default_page_def(TuiPageId)`、`void tui_register_page(const TuiPageDef&)`、`const TuiPageDef* tui_get_page(TuiPageId)` | 同 id 覆盖；注册须在 `lingshu_tui_run` 之前 |
| 框架入口 | `void tui_setup_pages()`、`void tui_draw_frame(canvas&, const TuiContext&, int, int)`、`TuiKeyResult tui_handle_key(int)` | 主循环调用的三个入口（setup 只在进循环前一次） |
| 状态查询 | `tui_current_page()`、`tui_focus_area()`、`tui_nav_highlight()`、`void tui_shell_reset()` | 测试与展示用；reset 保留注册表 |

## 3 页面框架与接缝

### 3.1 五页枚举与注册表

| 项 | 口径 |
|----|------|
| 页集合 | 五页定长注册表（`std::array<TuiPageDef, kTuiPageCount>`，函数内静态惰性装入占位定义），下标即 `static_cast<int>(TuiPageId)` |
| 占位定义 | `tui_default_page_def`：标题表（对话 / 模型服务 / 模型库 / 模型搜索 / 设置）+ 空回调 + `focusable_ = false` |
| 覆盖 | `tui_register_page` 同 id 整体覆盖；T5-T7 的真实页面即替换占位的 `draw_` / `on_key_` / `focusable_` |
| 初始化 | `tui_setup_pages`（主循环前一次）：触达注册表 → 按注册表重建导航项（文本 = 数字键提示 + 页标题）→ `tui_shell_reset` 复位外壳 |

### 3.2 外壳状态与焦点模型

| 状态 | 字段含义 | 复位值（tui_shell_reset） |
|------|----------|---------------------------|
| 当前页 | `page_`（TuiPageId） | chat |
| 焦点区间 | `focus_`（nav / page） | nav |
| 导航列表 | `nav_`（list_view，5 项，item_height = 1） | 高亮 0、清选中 |
| 布局缓存 | `nav_bounds_` / `content_bounds_` / `ctx_`（上一帧） | 清零 |

焦点规则：

| 规则 | 行为 |
|------|------|
| Tab 进页区 | 仅当当前页 `focusable_ = true`；空骨架页 Tab 停在导航（无变化） |
| Tab 回导航 | 焦点在页时恒成立 |
| 空页焦点归导航 | 切到 `focusable_ = false` 的页时强制 `focus = nav`（含数字键 / Ctrl 键切页） |
| 页内键 | 焦点在页时先给 `on_key_`；消费则结束，未消费走 §6 全局兜底 |
| 导航键 | 焦点在导航时方向 / 翻页 / 首末键交 `list_view::handle_key`（高亮移动），当前页即时跟随高亮 |
| 高亮可见 | 导航焦点：高亮反色（bg=accent）；失焦：高亮降级（bg=dim）。内容区边框标题：焦点 accent、失焦 title |

### 3.3 键位路由（冒泡约定）

每帧按键的判定顺序（`tui_route_key` 纯函数 + `tui_handle_key` 状态更新）：

| 序 | 条件 | 动作 |
|----|------|------|
| 1 | Ctrl+C（3 或 `ctrl_key('C')`） | 恒 quit（安全键不被页消费） |
| 2 | 页 `on_key_` 已消费 | 结束（返回 consumed，不走兜底） |
| 3 | Esc | 焦点在页 → focus_nav；焦点在导航 → quit |
| 4 | Tab | 焦点在页 → focus_nav；焦点在导航且页可聚焦 → focus_page；否则无变化 |
| 5 | 数字键 1-5（`page_count` 内） | switch_page（同步导航高亮，空页归导航） |
| 6 | Ctrl+T / Ctrl+B / Ctrl+L / Ctrl+G / Ctrl+O | switch_page 到 0/1/2/3/4 |
| 7 | 焦点在导航且方向 / 翻页 / 首末键 | nav_input（交 list_view，当前页跟随） |
| 8 | 其余 | none（ignored）；焦点在页的方向键不兜底，留给页内控件 |

## 4 主循环与画面

主循环每帧的固定顺序（帧间隔 33ms，约 30fps；进循环前先 `tui_setup_pages`）：

| 步 | 动作 |
|----|------|
| 1 | `check_terminal_resize()`：尺寸变化则重建画布并清屏，避免残影（分栏按新尺寸在下一次绘制时重算） |
| 2 | 有整帧覆盖器 → 调 `TuiPageDraw`；否则 → `tui_draw_frame`（五页整屏） |
| 3 | `canvas::render()` 双缓冲差异渲染（无变化零 I/O） |
| 4 | `poll_event_nowait()` 统一轮询：覆盖器模式按 T3 判退出键；否则 `tui_handle_key`，返回 quit 才退出 |
| 5 | sleep 33ms |

整屏布局（画布坐标，OpenCode 配色；`width < 24` 或 `height < 8` 时只画「终端过小」提示等 resize）：

| 行 / 区域 | 内容 | 绘制 API |
|-----------|------|----------|
| 第 0 行标题栏 | 居中「灵枢 TUI · 当前页名」 | `utils::draw_title(cvs, 0, width, …)` |
| 第 1..height-2 行主区 | `tui_split_bounds` 按当帧尺寸分三块：导航 / 1 列分隔条 / 内容 | `tui_split_bounds` + 逐行画竖线字符 |
| 左导航 | 边框标题「导航」（焦点 accent）+ `list_view` 五项（`item_height = 1`，文本 = `1 对话` … `5 设置`，高亮前缀由控件绘制） | `primitives::draw_titled_border` + `list_view::render` |
| 右内容 | 边框标题 = 页名（焦点 accent）+ 页 `draw_` 回调；未注册则空骨架（居中占位说明 + 底部页内状态行） | `primitives::draw_titled_border` + 页回调 |
| 最后一行状态条 | `<当前页>  焦点:<导航/页内容>  后端 127.0.0.1:<port>  探活:<入口就绪>  键位提示` | `utils::draw_status_bar` |

探活状态口径：`role_tui` 就绪链进入 TUI 前已完成探活，状态条显示入口探活结果（`kTuiProbeEntryOk`）；T5+ 可改为周期刷新后把实测文案传给 `tui_build_status_text` 的 `probe_state` 参数。

## 5 整屏布局与选型理由

### 5.1 分栏计算

- `tui_split_bounds(main, ratio)`：先 `tui_clamp_nav_ratio` 钳到 [0.1, 0.9]，再取 `split = (int)(main.width * ratio)` 并钳到 [1, width-2]，产出 `nav_`、`content_` 两矩形，中间留 1 列分隔条（`content_.x = nav_.x + nav_.width + 1`）。
- 宽度 < 3 列时两侧给零宽矩形（调用方判空跳过）；整屏另有 24x8 下限守卫。
- 每帧按当帧 `main.width` 重算，resize 后自动生效，无需事件通知。

### 5.2 候选选型表

| 候选 | 采纳 | 理由（手册依据） |
|------|------|------------------|
| `terminal_split_panel`（split_panel.md） | 否 | ① 只接受 `terminal_widget*` 子面板，而导航用的 `list_view` 是独立类、不进控件树（list_view.md §1），塞不进去；② 渲染时把分区矩形写进子 bounds 且不恢复（split_panel.md §5），页内容区每帧还要再算一次内区，等于双份状态源；③ 自带鼠标拖拽改比例（`handle_mouse`），C10 键盘驱动场景无输入源；④ 其方向枚举是分割条形状（`vertical` = 左右栏），语义可用但收益只剩一条分割条字符 |
| `terminal_panel` + 手工 bounds | 是 | 每帧用 `tui_split_bounds` 纯函数重算 nav_ / 分隔条 / content_ 三块绝对坐标：`list_view` 与页回调直接收 `rect`，无控件树、无 bounds 覆盖不恢复问题；比例经 `tui_clamp_nav_ratio` 钳到手册口径 [0.1, 0.9]，resize 自然生效；整条链路是纯函数，可直接单测（test_lingshu_tui_pages）。代价是放弃 split_panel 的拖拽改比例——本框架无鼠标输入，不需要 |
| `container`（container.md） | 否 | 为控件树设计（有裁剪、临时改写子 bounds），本框架不建控件树，引入只为一次分区属于反向依赖 |

补充规避：控件手册已知「panel 子件不裁剪、控件渲染普遍按绝对坐标不裁剪」——本框架所有绘制都先算好 bounds 再画、页回调约定只写内区，不依赖控件裁剪。

## 6 键位表

判定顺序见 §3.3；键码口径见 [terminal_ui.md](../../ui/Terminal/terminal_ui.md) §3.4.1。绑定面**不包含** Ctrl+H / Ctrl+I / Ctrl+J / Ctrl+M（POSIX 下 8/9/10/13 保留原语义，跨平台不可区分），也不含 Ctrl+V（kPasteKey 归文本输入框）；`Ctrl+数字` 不产出键码，故切页用无修饰数字键 1-5 与 Ctrl 语义键。

| 键 | 生效条件 | 行为 |
|----|----------|------|
| Ctrl+C | 任意焦点、任意页（不被页消费） | 退出主循环，返回 0 |
| Esc | 焦点在导航（初始状态） | 退出主循环，返回 0 |
| Esc | 焦点在页内容区 | 清焦点，回到导航（再按一次才退出） |
| Tab | 焦点在页内容区 | 焦点回导航 |
| Tab | 焦点在导航且当前页可聚焦 | 焦点进页内容区 |
| Tab | 焦点在导航且当前页为空骨架 | 无变化（焦点留导航） |
| 1 / 2 / 3 / 4 / 5 | 页未消费该键 | 切到 对话 / 模型服务 / 模型库 / 模型搜索 / 设置（同步导航高亮；新页不可聚焦则焦点归导航） |
| Ctrl+T | 同上 | 切到 对话（T = Talk） |
| Ctrl+B | 同上 | 切到 模型服务（B = Backend） |
| Ctrl+L | 同上 | 切到 模型库（L = Library） |
| Ctrl+G | 同上 | 切到 模型搜索（G = Go find） |
| Ctrl+O | 同上 | 切到 设置（O = Options） |
| ↑ ↓ PageUp PageDown Home End | 焦点在导航 | 导航高亮移动，当前页即时跟随高亮 |
| 方向 / 翻页 / 首末键 | 焦点在页 | 先交页 `on_key_`；未消费则不兜底（留给页内控件） |
| ← → | 焦点在导航 | 不路由（焦点区切换用 Tab） |
| 其余键 | — | 忽略（ignored），不改任何状态 |

## 7 构建与链接

| 项 | 口径 |
|----|------|
| 源列表 | `examples/灵枢/CMakeLists.txt` 的 `LINGSHU_SOURCES` 无条件收录 `src/ui/lingshu_tui.h/.cpp`、`src/ui/lingshu_tui_pages.h/.cpp` 与 `src/roles/role_tui.h/.cpp`（不进 `if(LINGSHU_BUILD_UI)` 块） |
| 链接 | `mylib_UI`（INTERFACE，传递 `mylib_message`/`mylib_config`/`mylib_rhi`）+ `mylib_ui_terminal`（STATIC：`console_writer.cpp`/`ansi_optimizer.cpp`）；`mylib_rhi` 等传递依赖随链接自动补齐 |
| 不受影响 | `LINGSHU_BUILD_UI` 语义与 `ui_placeholder` 占位 TU 保持现状（ON 才收录该 TU 并加编译定义） |

## 8 T5-T7 扩展指南（最小开始）

新页面 = 新增一个实现文件（自注册）+ 源列表加一行；不改主循环、不改 `tui_set_page_draw`、不改路由分发表。

最小开始（以对话页为例，`examples/灵枢/src/ui/tui_page_chat.cpp`）：

```cpp
#include "ui/lingshu_tui_pages.h"

namespace lingshu {
namespace {

void draw_chat_page(ui::terminal::canvas& cvs, const TuiContext& ctx,
                    const ui::terminal::rect& bounds, bool focused) {
    // 画真实内容：只写 bounds 内的绝对坐标；焦点高亮自行绘制
}

bool chat_page_key(int key, const TuiContext& ctx,
                   const ui::terminal::rect& bounds, bool focused) {
    return false;  // true = 本页消费该键，不再走全局兜底
}

struct ChatPageRegistrar {
    ChatPageRegistrar() {
        TuiPageDef def = tui_default_page_def(TuiPageId::chat);
        def.title_ = "对话";
        def.draw_ = draw_chat_page;
        def.on_key_ = chat_page_key;
        def.focusable_ = true;   // 页内有可聚焦控件后置 true（Tab 才会进页区）
        tui_register_page(def);
    }
} g_chat_page_registrar;  // 静态自注册：main 之前完成，主循环零改动

} // namespace
} // namespace lingshu
```

接入步骤：

| 步 | 动作 |
|----|------|
| 1 | 按上例新增 `src/ui/tui_page_<页名>.cpp`（也可在任意运行前位置显式调用 `tui_register_page`，效果相同） |
| 2 | `examples/灵枢/CMakeLists.txt` 的 `LINGSHU_SOURCES` 追加该文件一行 |
| 3 | 运行期接入自动完成：`lingshu_tui_run` 里的 `tui_setup_pages` 会在静态注册之后重建导航项与外壳状态 |
| 4 | 页内控件焦点自持：`focusable_ = true` + `on_key_` 消费方向键 / Tab（页内 Tab 语义由页面自己解释）；未消费键自动走 §6 全局兜底 |

易错点：注册必须发生在 `lingshu_tui_run` 之前（静态初始化期或显式前置调用）；运行中途再 `tui_register_page` 只更新注册表，导航项文本要等下一次 `tui_setup_pages` 才刷新。

## 9 测试、人工验收与易错点

### 9.1 自动化测试

| CTest | 文件 | 覆盖 |
|-------|------|------|
| `test_lingshu_tui_pages`（T4 新增） | `tests/ling_shu/test_lingshu_tui_pages.cpp` | 路由分发表（Ctrl+C 恒退出 / Esc 焦点语义 / Tab 单向 / 数字键 / Ctrl 语义键 / 导航键作用域 / 页消费不兜底 / 绑定面无 Ctrl+H/I/J/M）、导航与页枚举映射（含钳制）、比例钳制 [0.1, 0.9]、`tui_split_bounds`（含退化宽度）、状态条文本、注册表占位与覆盖还原、页面切换状态机（切页同步高亮 / 空页焦点归导航 / 焦点区往返 / Esc 两段语义）、整屏绘制烟雾（内存画布，不接真实终端） |
| `test_lingshu_tui`（T3 回归） | `tests/ling_shu/test_lingshu_tui.cpp` | 两别名解析 / 互斥退 2 / 帮助文本 / 端口口径 |

两者均并入聚合目标 `test_ling_shu`（STANDARDS 4.6 追加依赖）。

### 9.2 人工验收清单（真实控制台，归用户跑）

| 项 | 操作 | 预期 |
|----|------|------|
| 五页切换视觉 | 依次按 1-5、Ctrl+T/B/L/G/O、导航 ↑↓ | 标题栏页名、导航高亮、内容区边框标题、状态条当前页同步切换；空骨架页显示占位说明与页内状态行 |
| 焦点高亮 | Tab 在导航与页区间往返；空页按 Tab | 导航获得焦点时高亮反色、内容区边框标题变 accent；空页 Tab 焦点留导航 |
| resize | 拖动控制台窗口改变尺寸 | 分栏比例按新尺寸重算（导航占比钳在 [0.1, 0.9]），无残影；过小窗口显示「终端过小」提示 |
| Esc 两段语义 | 焦点在页时按 Esc，再按 Esc | 第一次回导航，第二次退出 |
| Ctrl+C 与终端恢复 | 任意状态按 Ctrl+C / Esc 退出 | 退 0、回显恢复、颜色与光标正常（`TuiSessionGuard` RAII） |
| 后端地址与探活 | 看状态条 | 显示 `后端 127.0.0.1:<port>` 与探活状态 |

### 9.3 易错点

- 非交互式 stdin（管道 / 重定向）下 TUI 打印提示退 0 属预期（不是失败）；进程级就绪链回归仍看 `test_lingshu_tui` 与 T3 检查点。
- `--TUI` 大小写敏感（`--Tui` 未知退 2）；`--TUI --port` 是参数矛盾退 2，TUI 端口一律走 config 三档。
- `list_view` 空列表 `render` 不擦背景、渲染宽度需 > 2——本框架恒 5 项且导航内区宽度由 24 列下限保证，新增页面若自绘列表须同样保证。
- `split_panel` 方向枚举指分割条形状（`vertical` = 左右栏），本框架未使用它；若后续改用，注意其覆盖子 bounds 不恢复（见 §5.2）。
- 键位绑定新增 Ctrl 键时必须避开 H/I/J/M 与 V，理由见 §6 与 terminal_ui.md §3.4.1。
