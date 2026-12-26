# examples / 灵枢 · tui —— 终端 TUI 分册

> **定位**：`--TUI`/`--tui` 的全屏终端界面（T3 骨架 + T4 五页框架）。T3 交付最小可运行骨架（初始化终端、全屏画布、统一事件轮询、RAII 恢复退出）；T4 在其上扩展为「当前页 + 页面切换」结构：五页枚举与注册表、整屏布局（标题栏 + 左导航右内容分栏 + 状态条）、焦点管理与可单测的键位路由。页面真实内容留给 T5-T7 经注册点填充。
> 模块文件：`examples/灵枢/src/ui/lingshu_tui.h`、`lingshu_tui.cpp`（主循环）、`lingshu_tui_pages.h`、`lingshu_tui_pages.cpp`（五页框架）；角色接缝 `examples/灵枢/src/roles/role_tui.h/.cpp`（就绪链见 [roles.md](./roles.md) §6）
> 职责：TUI 上下文承载、页面注册表与键位路由、整屏绘制、主循环与终端恢复；不含后端探活/拉起（归角色层）、不含业务页面（归 T5-T7）。
> 交叉：解析与互斥 [cli.md](./cli.md)、角色接缝 [roles.md](./roles.md)、总览 [README.md](./README.md)；库侧 [Terminal 手册](../../ui/Terminal/README.md)（键码 [terminal_ui.md](../../ui/Terminal/terminal_ui.md) §3.4.1、鼠标码页与 VT 跟踪同页 §3.4.2 / §4.6、分栏反哺件 [layout.md](../../ui/Terminal/layout.md)、列表 [list_view.md](../../ui/Terminal/control/list_view.md)、分割面板 [split_panel.md](../../ui/Terminal/control/split_panel.md)）。

## 目录

- [1 模块定位与约束](#1-模块定位与约束)
- [2 API 参考](#2-api-参考)
- [3 页面框架与接缝](#3-页面框架与接缝)
- [4 主循环与画面](#4-主循环与画面)
- [5 整屏布局与选型理由](#5-整屏布局与选型理由)
- [6 键位与鼠标交互](#6-键位与鼠标交互)
- [7 构建与链接](#7-构建与链接)
- [8 T5-T7 扩展指南（最小开始）](#8-t5-t7-扩展指南最小开始)
- [9 测试、人工验收与易错点](#9-测试人工验收与易错点)
- [10 T6 页面：模型库与设置](#10-t6-页面模型库与设置)
- [11 T5 页面：模型搜索与下载覆盖层](#11-t5-页面模型搜索与下载覆盖层)
- [12 T7 页面：模型服务与对话](#12-t7-页面模型服务与对话)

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
| 常量 | `kTuiPageCount = 5`、`kTuiNavRatioDefault = 0.11f`、`kTuiNavRatioMin/Max = 0.1f/0.9f`、`kTuiMinFrameWidth/Height = 24/8`、`kTuiProbeEntryOk`、`kTuiDoubleClickMs = 400`、`kTuiDoubleClickSlop = 1` | k + 大驼峰；比例上下限 T9 起直接取库件 `kSplitRatioMin/Max`（同源单点），双击窗口与位置容差为鼠标判定口径 |
| 焦点 | `enum class TuiFocusArea { nav, page }` | 左导航栏 / 右页内容区 |
| 键位结果 | `enum class TuiKeyResult { ignored, consumed, quit }` | `tui_handle_key` 返回口径 |
| 路由 | `enum class TuiRouteAction { none, quit, focus_page, focus_nav, switch_page, nav_input }`、`struct TuiRouteDecision { action_; value_; }` | `tui_route_key` 的决策输出 |
| 路由纯函数 | `TuiRouteDecision tui_route_key(int key, TuiFocusArea focus, bool page_consumed, bool page_focusable, int page_count)` | 键位分发表（判定顺序见 §3.3），无副作用，直接单测 |
| 映射纯函数 | `TuiPageId tui_page_from_nav_index(int)`、`int tui_nav_index_from_page(TuiPageId)` | 导航下标 ↔ 页枚举，越界钳到首末页 |
| 比例纯函数 | `float tui_clamp_nav_ratio(float)` | 钳到手册口径 [0.1, 0.9]；T9 起是库件 `ui::terminal::clamp_split_ratio` 的薄包装 |
| 分栏纯函数 | `struct TuiSplitBounds { rect nav_; rect content_; }`、`tui_split_bounds(const rect& main, float ratio)` | nav_ + 1 列分隔条 + content_ 铺满主区；宽度 < 3 给零宽退化结果；T9 起是库件 `ui::terminal::split_bounds`（[layout.md](../../ui/Terminal/layout.md)）的薄包装 |
| 状态条纯函数 | `std::string tui_build_status_text(const TuiContext&, TuiPageId, TuiFocusArea, std::string_view probe_state)` | 当前页 / 焦点 / 后端地址与探活状态 / 键位提示 |
| 页接缝 | `using TuiPageKey = std::function<bool(int key, const TuiContext&, const rect& bounds, bool focused)>` | 焦点在页时逐键调用；true = 页内消费（页只改状态，画面下帧统一重画） |
| 页接缝 | `using TuiPageDrawFn = std::function<void(canvas&, const TuiContext&, const rect& bounds, bool focused)>` | 每帧调用，bounds 为页内容区内区（已扣边框） |
| 页鼠标接缝 | `using TuiPageMouse = std::function<bool(const terminal_mouse_event&, const TuiContext&, const rect& bounds, bool focused)>` | 内容区鼠标事件优先交给当前页；true = 页内消费，false = 交回外壳命中测试（T10A） |
| 页定义 | `struct TuiPageDef { id_; title_; draw_; on_key_; on_mouse_; focusable_; }` | draw_/on_key_/on_mouse_ 可空；focusable_ 决定 Tab 能否进页区；on_mouse_ 为内容区优先接缝（T10A） |
| 注册表 | `TuiPageDef tui_default_page_def(TuiPageId)`、`void tui_register_page(const TuiPageDef&)`、`const TuiPageDef* tui_get_page(TuiPageId)` | 同 id 覆盖；注册须在 `lingshu_tui_run` 之前 |
| 框架入口 | `void tui_setup_pages()`、`void tui_draw_frame(canvas&, const TuiContext&, int, int)`、`TuiKeyResult tui_handle_key(int)` | 主循环调用的三个入口（setup 只在进循环前一次） |
| 状态查询 | `tui_current_page()`、`tui_focus_area()`、`tui_nav_highlight()`、`void tui_shell_reset()` | 测试与展示用；reset 保留注册表（含双击守卫复位） |
| 鼠标动作 | `enum class TuiMouseAction { none, nav_select, nav_activate, nav_wheel, nav_hover, content_click, content_mouse }`、`struct TuiMouseHit { action_; value_; }` | `tui_hit_test` 的决策输出（T9，T10A 补 nav_hover / content_mouse） |
| 鼠标几何 | `struct TuiNavGeometry { rect list_bounds_; int scroll_offset_; int item_height_; int item_count_; }` | 导航列表内区 + 滚动状态，命中测试输入（T9） |
| 双击判定 | `class TuiDoubleClickGuard`（`bool observe(int x, int y, long long now_ms)`、`void reset()`） | 纯逻辑：时间戳注入，窗口 400ms、位置容差 1 格（T9） |
| 命中测试 | `TuiMouseHit tui_hit_test(const terminal_mouse_event&, const rect& nav_bounds, const TuiNavGeometry&, const rect& content_bounds, bool double_click)` | 纯函数，无副作用，直接单测（T9） |
| 鼠标入口 | `TuiKeyResult tui_handle_mouse(const terminal_mouse_event&)` | 内容区事件先交当前页 `TuiPageDef::on_mouse_`（按子矩形消费 move/hover、press/double_click、wheel），未消费再走 `tui_hit_test` 外壳语义；导航区与外壳直接走命中测试；只返回 consumed / ignored，鼠标不产生退出（T9，T10A 补内容区优先接缝） |
| 覆盖层常量 | `kTuiOverlayPollMs = 10000` | 下载覆盖层打开期间 GET /api/task 的 10s 节流口径（T5） |
| 覆盖层键位 | `enum class TuiOverlayAction { ignore, open, close, scroll_up, scroll_down, scroll_page_up, scroll_page_down, to_top, to_bottom, consume }`、`tui_overlay_route_key(int key, bool open)` | 纯函数：Ctrl+D 开合、Esc 关闭、方向/翻页/首末滚动、打开期间其余键 consume、Ctrl+C 恒 ignore（T5） |
| 覆盖层轮询 | `bool tui_overlay_should_poll(bool open, long long now_ms, long long last_poll_ms)` | 纯函数：仅打开且距上次轮询 ≥ 间隔才放行；关闭恒不轮（T5） |
| 覆盖层渲染 | `std::vector<std::string> tui_overlay_lines(const task_reply&, int width, const std::string& status)` | 纯函数：任务快照 → 展示行（每行按宽度 UTF-8 截断，含 running_models 与 state/download/build）（T5） |
| 覆盖层入口 | `TuiKeyResult tui_overlay_handle_key(int)`、`void tui_overlay_draw(canvas&, int, int)`、`TuiOverlayState& tui_overlay_state()` | 开合与滚动状态更新 / 居中面板叠画 / 状态单例（主循环写轮询结果，tui_shell_reset 复位）（T5） |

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
| Tab 回导航 | 焦点在页且页未消费 Tab 时（模型搜索页在页内循环子面板，见 §11） |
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
| 4 | Tab | 焦点在页且页未消费 → focus_nav（模型搜索页消费 Tab 循环子面板，见 §11）；焦点在导航且页可聚焦 → focus_page；否则无变化 |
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
| 4 | `poll_event_nowait()` 统一轮询，每帧最多消费 `kMaxEventsPerFrame = 32` 条（防鼠标移动积压）：按键走覆盖器 T3 判退出键或 `tui_handle_key`（返回 quit 才退出）；鼠标走 `tui_handle_mouse`（五页框架才接，覆盖器模式不接） |
| 5 | sleep 33ms |

T5 起五页模式每帧在 `tui_draw_frame` 之后追加两步：`poll_download_overlay`（仅覆盖层打开且到 10s 节流才发一次 GET /api/task，成败都先落时间戳）与 `tui_overlay_draw`（覆盖层打开时叠画居中面板）；按键侧先判 Ctrl+C 恒退出，再经 `tui_overlay_handle_key`（覆盖层打开期间独占按键，否则直接放行），未消费才进 `tui_handle_key`。整帧覆盖器（T3 逃生舱）模式不接覆盖层。

终端会话配对（`TuiSessionGuard`，T9 起含鼠标跟踪）：

| 时点 | 动作 |
|------|------|
| 构造 | `initialize({})` → `enable_raw_mode()` → 成功则 `enable_mouse_tracking()`（开 VT 鼠标跟踪序列） |
| 析构 | `clear_screen()` → `disable_mouse_tracking()`（恢复）→ `disable_raw_mode()` → `shutdown()` → `show_cursor()` |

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
- **T9 反哺**：「比例钳制 + 矩形二分」已按 STANDARDS 第 8 章泛化进库件 `include/UI/Terminal/layout.h`（`clamp_split_ratio` / `split_bounds` / `SplitBounds`，手册 [layout.md](../../ui/Terminal/layout.md)），项目侧 `tui_clamp_nav_ratio` 与 `tui_split_bounds` 保留为薄包装（比例常量也改为直接取 `kSplitRatioMin/Max`），以维持既有测试与本手册口径；行为与反哺前逐项一致，由测试 `split_bounds_delegates_to_library` 对多组比例与尺寸逐格比对钉住。

### 5.2 候选选型表

| 候选 | 采纳 | 理由（手册依据） |
|------|------|------------------|
| `terminal_split_panel`（split_panel.md） | 否 | ① 只接受 `terminal_widget*` 子面板，而导航用的 `list_view` 是独立类、不进控件树（list_view.md §1），塞不进去；② 渲染时把分区矩形写进子 bounds 且不恢复（split_panel.md §5），页内容区每帧还要再算一次内区，等于双份状态源；③ T10A 起 split_panel 已接入统一鼠标虚接口（分割条拖拽 + 子面板转发），但本框架固定 0.11 比例、不做分割条拖拽，仍无消费场景；④ 其方向枚举是分割条形状（`vertical` = 左右栏），语义可用但收益只剩一条分割条字符 |
| `terminal_panel` + 手工 bounds | 是 | 每帧用 `tui_split_bounds` 纯函数重算 nav_ / 分隔条 / content_ 三块绝对坐标：`list_view` 与页回调直接收 `rect`，无控件树、无 bounds 覆盖不恢复问题；比例经 `tui_clamp_nav_ratio` 钳到手册口径 [0.1, 0.9]，resize 自然生效；整条链路是纯函数，可直接单测（test_lingshu_tui_pages）。代价是放弃 split_panel 的拖拽改比例——本框架不改比例，不需要 |
| 分栏反哺（T9） | 是 | 上一行的「比例钳制 + 矩形二分」已泛化进库件 `include/UI/Terminal/layout.h`（手册 [layout.md](../../ui/Terminal/layout.md)），项目侧薄包装维持测试与手册口径；反哺动机是该逻辑具备通用性（任意矩形、任意轴向），用户 2026-12-22 裁定「如果分栏界面为项目自行编写，走反哺路径反哺进库」 |
| `container`（container.md） | 否 | 为控件树设计（有裁剪、临时改写子 bounds），本框架不建控件树，引入只为一次分区属于反向依赖 |

补充规避：控件手册已知「panel 子件不裁剪、控件渲染普遍按绝对坐标不裁剪」——本框架所有绘制都先算好 bounds 再画、页回调约定只写内区，不依赖控件裁剪。

## 6 键位与鼠标交互

判定顺序见 §3.3；键码口径见 [terminal_ui.md](../../ui/Terminal/terminal_ui.md) §3.4.1，鼠标码页与 VT 跟踪序列见同页 §3.4.2 与 §4.6。绑定面**不包含** Ctrl+H / Ctrl+I / Ctrl+J / Ctrl+M（POSIX 下 8/9/10/13 保留原语义，跨平台不可区分），也不含 Ctrl+V（kPasteKey 归文本输入框）；`Ctrl+数字` 不产出键码，故切页用无修饰数字键 1-5 与 Ctrl 语义键。

### 6.1 键位表

| 键 | 生效条件 | 行为 |
|----|----------|------|
| Ctrl+C | 任意焦点、任意页（不被页消费） | 退出主循环，返回 0 |
| Esc | 焦点在导航（初始状态） | 退出主循环，返回 0 |
| Esc | 焦点在页内容区 | 清焦点，回到导航（再按一次才退出） |
| Tab | 焦点在页内容区且页未消费该键（模型搜索页在页内循环子面板，见 §11.1 / §11.5） | 焦点回导航 |
| Tab | 焦点在导航且当前页可聚焦 | 焦点进页内容区 |
| Tab | 焦点在导航且当前页为空骨架 | 无变化（焦点留导航） |
| 1 / 2 / 3 / 4 / 5 | 页未消费该键 | 切到 对话 / 模型服务 / 模型库 / 模型搜索 / 设置（同步导航高亮；新页不可聚焦则焦点归导航） |
| Ctrl+T | 同上 | 切到 对话（T = Talk） |
| Ctrl+B | 同上 | 切到 模型服务（B = Backend） |
| Ctrl+L | 同上 | 切到 模型库（L = Library） |
| Ctrl+G | 同上 | 切到 模型搜索（G = Go find） |
| Ctrl+O | 同上 | 切到 设置（O = Options） |
| Ctrl+D | 五页框架（覆盖层未打开） | 打开下载信息覆盖层；打开期间按键被覆盖层独占，再按 Ctrl+D 或 Esc 关闭（T5） |
| Esc | 下载覆盖层打开 | 关闭覆盖层并停止 /api/task 轮询（不走焦点语义） |
| ↑ ↓ PageUp PageDown Home End | 下载覆盖层打开 | 覆盖层内容滚动（行 / 翻页 / 首末） |
| ↑ ↓ PageUp PageDown Home End | 焦点在导航 | 导航高亮移动，当前页即时跟随高亮 |
| 方向 / 翻页 / 首末键 | 焦点在页 | 先交页 `on_key_`；未消费则不兜底（留给页内控件） |
| ← → | 焦点在导航 | 不路由（焦点区切换用 Tab） |
| 其余键 | — | 忽略（ignored），不改任何状态 |

### 6.2 鼠标交互（T9 起，T10A 补全五页与悬浮态）

鼠标事件与按键同走 `poll_event_nowait()` 统一轮询，经 `tui_handle_mouse` 分派：内容区事件先交当前页 `TuiPageDef::on_mouse_`（带内容区 bounds 与 move/hover、press/double_click、wheel），页面未消费再走 `tui_hit_test` 外壳语义。T10A 已按 STANDARDS 第 8 章把统一鼠标虚接口、悬浮态与滚轮反哺进库（[widget.md](../../ui/Terminal/control/widget.md)、[list_view.md](../../ui/Terminal/control/list_view.md)、[event_handler.md](../../ui/Terminal/control/mixin/event_handler.md)），本框架与五页直接复用库件 `list_view::handle_mouse`、`text_input::handle_mouse`、`terminal_markdown_renderer::handle_mouse` 与各页几何纯函数。**鼠标不依赖键盘焦点区**：点到哪个子窗格就操作哪个子窗格并同步焦点态，无需先用 Tab / 方向键切换焦点。

**激活语义设计**：单击 = 选中（导航高亮 + 切页）；双击 = 激活（切页并把焦点送进页内容区，页不可聚焦时只切页）。双击由 `TuiDoubleClickGuard` 自行判定（同一格 400ms 内第二次按下，位置容差 1 格），平台直接给的 `double_click` 事件等价处理。

| 鼠标动作 | 生效条件 | 行为 |
|----------|----------|------|
| 单击导航项 | 左键（button = 1）落在导航面板内区的某一项上 | 该项高亮（选中）并切页，焦点落导航；与 ↑/↓ 的高亮移动 + 切页同语义 |
| 双击导航项 | 同一格 400ms 内第二次按下（容差 1 格），或平台 `double_click` 事件 | 切页并把焦点送进页内容区；页不可聚焦（空骨架）时焦点仍留导航 |
| 悬浮导航项 | move 落在导航列表内区 | 库件 `list_view` 悬浮高亮 + 导航标题 accent，返回 consumed，不切页不改焦点 |
| 单击页内容区 | 左键落在内容区矩形内 | 先交页 `on_mouse_`；页未消费时焦点进页内容区（空骨架忽略） |
| 滚轮在导航区 | 任意焦点状态 | 导航高亮上/下移动并同步切页（等价 ↑/↓，列表随高亮滚动），焦点落导航 |
| 滚轮在内容区 | 任意焦点状态 | 交页 `on_mouse_` 直接滚动对应子窗格（搜索详情 README / 结果列、对话消息流、服务日志、模型库列表、设置行块），无需先切焦点；页未消费则忽略 |
| 页内子窗格点击 | 左键 / 双击落在五页各自子矩形 | 搜索输入框定位光标、结果列选中/激活、设置模型行与分组标题折叠/参数列表/值行、服务启停按钮、模型库列表加载、对话输入定位；同时同步页内焦点态与外壳 `focus_ = page` |
| 页内悬浮 | move 落在五页各自子矩形 | 对应控件/列表/按钮悬浮高亮反馈 |
| 导航边框 / 分隔条 / 标题栏 / 状态条 / 列表项之外 | — | 不命中，不改状态 |
| 右键、中键 | — | 导航与页路由不参与（右键粘贴仍归 text_input 的既有语义） |

命中测试输入是上一帧 `tui_draw_frame` 写入的 `nav_bounds_` / `content_bounds_` 加 `TuiNavGeometry`（列表内区 + `scroll_offset_` + `item_height_` + 项数）；主循环每帧最多消费 `kMaxEventsPerFrame = 32` 条事件，避免鼠标移动积压把点击与按键拖到几帧之后。进入 TUI 时开 VT 鼠标跟踪、退出时恢复（§4 会话配对表）。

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
| `test_lingshu_tui_pages`（T4 新增，T9/T10A/T10B 扩充） | `tests/ling_shu/test_lingshu_tui_pages.cpp` | 路由分发表（Ctrl+C 恒退出 / Esc 焦点语义 / Tab 单向 / 数字键 / Ctrl 语义键 / 导航键作用域 / 页消费不兜底 / 绑定面无 Ctrl+H/I/J/M）、导航与页枚举映射（含钳制）、比例钳制 [0.1, 0.9]、`tui_split_bounds`（含退化宽度）、状态条文本、注册表占位与覆盖还原、页面切换状态机（切页同步高亮 / 空页焦点归导航 / 焦点区往返 / Esc 两段语义）、整屏绘制烟雾（内存画布，不接真实终端）、T9 鼠标（命中测试纯逻辑：导航项 / 边框 / 分隔条 / 内容区 / 滚轮方向 / 滚动偏移 / 行高 / 空列表；双击判定纯逻辑；`tui_handle_mouse` 状态更新：单击切页 / 双击激活 / 滚轮移高亮 / 空骨架页内容区忽略 / 可聚焦页进焦点；分栏薄包装与库件 `layout.h` 行为等价、T10A 导航 hover 与 `TuiPageDef::on_mouse_` 内容区接缝/焦点同步）、T10B 下载覆盖层面板背景填充（`overlay_draw_fills_panel_background`，逐格断言面板外压暗 `oc::bg` 与面板内含边框/空白行/短行右侧 `oc::input_bg`） |
| `test_lingshu_tui`（T3 回归） | `tests/ling_shu/test_lingshu_tui.cpp` | 两别名解析 / 互斥退 2 / 帮助文本 / 端口口径 |
| `test_lingshu_tui_settings`（T6 新增，T10B 扩充） | `tests/ling_shu/test_lingshu_tui_settings.cpp` | 11 键面顺序 / 取值口径（模型侧优先含 0、config.json 降级兜底、内置默认）/ 参数编辑校验复用路径（键面 + 形态 + gguf 固定内参越界，伪造最小 GGUF 走完整 apply 链）/ 编辑落盘与失败不落盘 / llama releases 解析 / 模型库两层扫描与 Model Information 详情键值 / 加载 SSE 错误判定与 running_models 状态查询 / 回读状态行拼装与详情回读失败可区分（`library_status_line` / `library_running_display`）/ 非参数分区滚动可视高（`settings_lines_visible_height`，bounds.height - 4）与 `settings_max_scroll` 不越界 / T10B 分组 11 键覆盖与中文标签、折叠与只读采样占位展示行、llama 与全局卡片、键鼠折展与空格开关及编辑校验（`lmstudio_param_groups_cover_eleven_keys`、`grouped_display_lines_fold_and_toggle`、`lmstudio_llama_and_global_cards`、`grouped_fold_key_mouse_and_edit`） |
| `test_lingshu_variants`（T10C 新增） | `tests/ling_shu/test_lingshu_variants.cpp` | 量化标签解析与展示（Q4_K_M / Q4 / Q8 / F16 / 全量、大小写、长标签优先）/ 文件清单到变体筛选（仅 .gguf、体积升序与未知排末尾、路径穿越跳过、空与损坏响应）/ variants data JSON 解析与变体人读大小格式化 / install 第二参数校验与下载集合收窄（根级元数据保留、非法与不存在变体拒绝）/ 前端变体键位（v、[、]、变体列导航、Tab 页内循环、Esc/Ctrl/数字交回外壳）/ 变体区几何与键鼠命中（点击/悬浮/滚轮与 README 滚轮隔离、T10A 无变体口径兼容、低高度 README 至少 3 行）/ 状态行优先级（变体清单失败原因可见）/ 安装清单校验与 resolve 进度上报顺序（不存在变体不写 progress）/ 下载命令载荷组装 |
| `test_lingshu_model_search`（T5 新增） | `tests/ling_shu/test_lingshu_model_search.cpp` | 搜索页版面切分（三区切分与过小退化）/ 双分支结果解析（魔搭 models[]、llama releases[]、损坏 JSON）/ 键位分发表（三面板 Enter 与导航键归属、Ctrl 码页与鼠标折键交回外壳、数字键输入框与全局切页口径、T10A 退格与 Delete 送输入框且排除可打印判定、UTF-8 中文查询删除）/ 搜索页三块子矩形 `search_page_hit_test` 鼠标命中 / README 双级缓存（持久 0 fetch、临时 0 fetch、网络回写两级、二次打开 0 fetch、llama 判否不调 fetcher）/ README 路径推导（临时键斜杠归一、持久两级与一级、畸形名空路径）/ 搜索缓存二次命中 0 网络 / 下载覆盖层开合键位与 10s 轮询节流（打开才轮、关闭即停）/ tasks+running_models 渲染行与宽度截断 / markdown_renderer 中文按码点绘制与 bounds 裁剪回归 |
| `test_lingshu_tui_server_chat`（T7 新增） | `tests/ling_shu/test_lingshu_tui_server_chat.cpp` | v1 请求体组装（model/messages/stream/max_tokens/chat_template_kwargs）/ SSE 载荷分类（choices 增量、JSON 字符串与 error 对象与裸文本报错、[DONE] 与无害对象忽略）/ 正文增量抽取（content、reasoning 折叠、finish_reason）/ 模型清单解析（缺键与类型不符回空）/ 历史裁剪（先轮数后字符预算）/ max_tokens 推导（context_length 钳制 [256, 1024]）/ 共用折行与滚动窗口（中英文宽度、显式换行、起点钳制）/ 两页布局分配（含退化高度与窄宽度）/ 键位分派（回车发送、编辑与翻页、Ctrl+P/N/R、全局键与 Ctrl+H/I/J/M 与鼠标折键一律不消费）/ 端点表数据与表格行数 / 探活标签与状态行文案 / 注册表与离线绘制按键烟雾（port = 0，零网络零线程） |

以上目标均并入聚合目标 `test_ling_shu`（STANDARDS 4.6 追加依赖）。

库侧同轮新增（Terminal 分支，注册在 `tests/ui/CMakeLists.txt`）：`test_terminal_mouse`（VT 跟踪模式开关与恢复、SGR 1006 与基础 1000/1002 报文解码、按键序列组装、鼠标码页与文本输入排除，见 [terminal_ui.md](../../ui/Terminal/terminal_ui.md) §3.4.2 / §4.6）、`test_terminal_layout`（分栏反哺件的比例钳制与矩形二分，见 [layout.md](../../ui/Terminal/layout.md)）、`test_terminal_control_mouse`（T10A 统一鼠标虚接口/hover/点击命中/滚轮滚动/旧签名兼容，见 [control/mixin/event_handler.md](../../ui/Terminal/control/mixin/event_handler.md)）。

### 9.2 人工验收清单（真实控制台，归用户跑）

| 项 | 操作 | 预期 |
|----|------|------|
| 五页切换视觉 | 依次按 1-5、Ctrl+T/B/L/G/O、导航 ↑↓ | 标题栏页名、导航高亮、内容区边框标题、状态条当前页同步切换；空骨架页显示占位说明与页内状态行 |
| 焦点高亮 | Tab 在导航与页区间往返；空页按 Tab | 导航获得焦点时高亮反色、内容区边框标题变 accent；空页 Tab 焦点留导航 |
| resize | 拖动控制台窗口改变尺寸 | 分栏比例按新尺寸重算（导航占比钳在 [0.1, 0.9]），无残影；过小窗口显示「终端过小」提示 |
| Esc 两段语义 | 焦点在页时按 Esc，再按 Esc | 第一次回导航，第二次退出 |
| Ctrl+C 与终端恢复 | 任意状态按 Ctrl+C / Esc 退出 | 退 0、回显恢复、颜色与光标正常（`TuiSessionGuard` RAII） |
| 后端地址与探活 | 看状态条 | 显示 `后端 127.0.0.1:<port>` 与探活状态 |
| 鼠标切页与选中 | 依次单击导航各项 | 当前页、导航高亮、标题栏页名、内容区边框标题、状态条同步切换；点在导航边框 / 分隔条 / 标题栏 / 状态条无反应 |
| 鼠标双击激活 | 在同一导航项上 400ms 内连点两下 | 切页并把焦点送进页内容区（五页均已注册且 focusable_ = true）；内容区边框标题随焦点变 accent |
| 滚轮滚动导航 | 光标停在导航区滚滚轮 | 导航高亮上下移动并同步切页，列表随高亮滚动；把窗口缩到 24x8 可见列表真正滚动 |
| 内容区点击与悬浮 | 单击或移动鼠标到右侧内容区 | 空骨架页无变化；T5-T7 页点击即命中对应子窗格并同步焦点态，移动点亮悬浮高亮 |
| 鼠标模式恢复 | 按 Ctrl+C / Esc 退出 TUI | 退出后鼠标跟踪已关闭、回显与颜色光标恢复，普通 shell 下鼠标不再被程序消费 |
| resize 后鼠标命中 | resize 控制台窗口改变尺寸后，再单击导航项与在导航区滚滚轮 | 点击与滚轮仍命中正确区域（分栏与列表几何按新尺寸重算，无错位） |

### 9.3 易错点

- 非交互式 stdin（管道 / 重定向）下 TUI 打印提示退 0 属预期（不是失败）；进程级就绪链回归仍看 `test_lingshu_tui` 与 T3 检查点。
- `--TUI` 大小写敏感（`--Tui` 未知退 2）；`--TUI --port` 是参数矛盾退 2，TUI 端口一律走 config 三档。
- `list_view` 空列表 `render` 不擦背景、渲染宽度需 > 2——本框架恒 5 项且导航内区宽度由 24 列下限保证，新增页面若自绘列表须同样保证。
- `split_panel` 方向枚举指分割条形状（`vertical` = 左右栏），本框架未使用它；若后续改用，注意其覆盖子 bounds 不恢复（见 §5.2）。
- 键位绑定新增 Ctrl 键时必须避开 H/I/J/M 与 V，理由见 §6 与 terminal_ui.md §3.4.1；鼠标折键固定在 0x0300-0x03FF，不与 Ctrl 码页（含 kPasteKey 0x0216）重叠。
- 鼠标命中用的是上一帧 `tui_draw_frame` 写入的 `nav_bounds_` / `content_bounds_`；只画了「终端过小」提示的帧不写这两块，此时点鼠标不命中（等 resize 恢复即可）。
- T10A 起 `TuiPageDef` 已预留 `on_mouse_` 接缝：五页各自按子矩形消费 move/press/double_click/wheel，未消费事件再回外壳；扩展新页时按 §8 注册 `on_mouse_` 并保持几何与绘制侧同源。

## 10 T6 页面：模型库与设置

> 页面文件：`examples/灵枢/src/ui/tui_page_library.h/.cpp`（模型库）、`tui_page_settings.h/.cpp`（设置）；均按 §8 静态自注册接入，`focusable_ = true`，并注册 `on_mouse_`（子矩形点击/双击/滚轮/悬浮直投，见 §6.2）。
> 测试：`tests/ling_shu/test_lingshu_tui_settings.cpp`（CTest `test_lingshu_tui_settings`，并入聚合目标 `test_ling_shu`）。

### 10.1 模型库页（Library）

| 项 | 口径 |
|----|------|
| 列表 | 首帧与 R 键经 `library_scan_rows`（即 `scan_installed_models` 既有链路，不新造扫描）扫 `config.json` 的 models_dir，两层口径（发布者/模型 复合名与单层目录名）；缺目录 = 空表不报错 |
| 详情 | 右栏 Model Information 对齐三张单模型设置图片（单模型设置-模型信息.png / 单独模型设置-llama超参.png / 单独模型设置-默认拉起超参.png）：头部模型名 + [Customized] + `[Use in New Chat] [<> Load Model]` 按钮行 + Info / Load / Inference 标签行。`library_detail_fields` 纯函数给 Info 页字段（Model / File / Format / Quantization / Arch / Capabilities / Domain / Size on disk，并保留灵枢原有 形态 / 目录 / 权重 gguf / ctx 训练上限 / 模型总层数 / 固定内参来源 / params.json / 运行状态）；`library_load_tab_fields` 给 Load 页（Context and Offload / Advanced，含 CPU 线程池大小、评估批处理大小、将 KV 缓存卸载到 GPU 内存、保持模型在内存中、RoPE 频率基/比例、种子等）；`library_inference_tab_fields` 给 Inference 页（系统提示 / Reasoning / 设置 / Reasoning Parsing / 采样：Top K 采样 40、重复惩罚 1.1、存在惩罚）。← / → 切标签，右栏滚轮滚动详情；gguf 元数据与 params.json 只在选中变化/切标签时读盘，不逐帧读 |
| 加载动作 | **双击模型不再直接加载**：双击（或 Enter / l / c）弹三选一操作窗（`tui_model_action_popup`，选项 1 加载 / 选项 2 应用于对话 / 选项 3 返回）。选项 1 与原有加载一致：后台线程走既有 run 协议 `POST /lingshu/v1/chat/completions`（max_tokens=1 最小请求）触发后端 `V1Runtime::ensure_model`，与 --run 完全同一链路（定位模型 -> 资源闸门 -> 拉起 llama-server），首个非错误 SSE 载荷即视为就绪；错误载荷经 `library_sse_error_text` 判定。选项 2 同链加载并 `tui_chat_select_model` + `tui_switch_page(TuiPageId::chat)` 跳转对话窗口；选项 3 关闭弹窗留模型库。状态行显示 加载中 / 已加载 / 加载失败，llama-server 首次启动可能需数十秒（后台线程执行，不阻塞画面） |
| 运行状态 | 首帧与 U 键经既有 forward 协议 `GET /api/task`（Bearer ctl 令牌，`forward_task`）回读 running_models（task 协议口径，后端现算不缓存），命中给 `running :<端口>`；快照版本变化自动失效详情缓存。回读状态接入状态行（`library_status_line` 拼装）：请求提示「已请求回读运行状态」后显示 回读中，完成时被结果覆盖为 回读成功: 运行中模型 N 个 或 回读失败: <error>；回读失败时详情栏运行状态由 `library_running_display` 给失败文本，不与真实「未加载」混淆 |
| 键位 | ↑↓ PageUp PageDown Home End 选择；Enter / l / c 弹模型操作窗；← / → 切详情标签 Info/Load/Inference；R 重扫；U 刷新运行状态；Esc、数字键 1-5 与 Ctrl 组合一律交全局（Ctrl+D 归下载覆盖层）。弹窗内 1/2/3 直接确认，↑↓ + Enter 选择，Esc 返回 |
| 鼠标（T10A） | 左栏 `tui_library_layout` 列表按行点击选中、`TuiDoubleClickGuard` 判定的双击弹模型操作窗、滚轮滚动与悬浮高亮；右栏点击标签行切 Info/Load/Inference、滚轮滚动详情、悬浮反馈 |
| 分栏 | 库件 `ui::terminal::split_bounds`（[layout.md](../../ui/Terminal/layout.md)）按 0.4 比例左右二分，中间 1 列分隔条，底部 1 行状态条 |

### 10.2 设置页（Settings）

按「设置界面ui构型.bmp」与「设置1-3.png」调整为三栏：外层导航栏 | 设置界面导航（`tui_settings_layout`，默认 0.24 比例二分）| 具体设置内容。设置界面导航 `settings_nav_items` 对齐设置1-3 侧栏：General / Appearance / Developer / Chat / Model Defaults / Integrations / LM Link + System 分组下 Runtime、Hardware；内容面板标题即选中项名（General / Runtime / Hardware / …）。General 对应 11 键参数编辑（对齐设置1 General 卡片），Runtime 对应 llama 版本信息（对齐设置3 Runtime Selections / Engines & Frameworks），Hardware 对应全局项只读（对齐设置2 CPU / Memory / GPUs / Resource Monitor / Guardrails），其余导航项给只读说明。默认焦点在设置界面导航，↑↓ 切导航项，Enter / Tab / → 进入具体内容，← / Esc 回导航或全局。

参数编辑分区（T10B 靠齐 LM Studio 分组格式，纯终端，不引入 Window UI 构型）：

| 项 | 口径 |
|----|------|
| 分组层级 | `settings_param_groups` 把 11 键分为三组：Context and Offload（context_length / gpu_layers / offload_kv_to_gpu / kv_cache_type）、Advanced（thread_count / n_batch / mlock / flash_attn / cil_max_history）、Guardrails / Resource Budget（kv_cache_budget_bytes / context_budget_tokens）；三组恰好覆盖 `settings_param_key_order` 全部 11 键，默认全展开。底部另有一行只读提示「采样（只读，未接入）」，不伪造可编辑参数 |
| 展示格式 | 分组标题带 ▾ / ▸ 折叠箭头与强调色；展开组左侧强调条；参数行左对齐中文标签（附键名）、右对齐数值；0/1 开关键（mlock / offload_kv_to_gpu / flash_attn）显示 ON / OFF 并配 `primitives::draw_checkbox`；模型名行在模型侧落盘后带 [Customized] 标记。中文标签表见 config.md 第 1 节 |
| 折叠与滚动 | Enter 或空格在分组标题上切换展开/折叠，在字段上 Enter 进入值编辑；`settings_display_lines` 纯函数按折叠态生成展示行（3 分组标题 + 展开字段 + 1 只读提示），列表可视高 `settings_param_visible_height` = inner 高 - 4，滚动上限与 `settings_max_scroll` 同口径，折叠后行数与滚动上限同步收紧 |
| 焦点分区 | 设置界面导航区与具体内容的模型名输入区 / 参数列表区三区；导航区 ↑↓ 切项、Enter/Tab/→ 进内容、←/Esc 交全局；内容内 Tab 在模型名与参数列表间互切（↑↓ 也可从模型行进列表）；Esc 交全局回导航；← 回设置界面导航；Enter 进入值编辑，编辑态 Enter 保存、Esc 取消、Tab 不切焦点（防丢输入） |
| 鼠标（T10A / T10B） | 点击模型行切模型区并定位光标、单击分组标题折叠/展开、点击参数行选中、双击参数行或点击值行进入编辑、滚轮滚动列表/行块、move 悬浮高亮；复用 `list_view::item_index_at/handle_mouse` 与 `list_view` 键盘滚动状态，不回退 T10A 鼠标行为 |
| 展示取值 | 模型侧 params.json 优先（0 也算有效值）；params.json 未落盘回退 config.json 历史值并带降级告警（列表项标 [config兜底]，值行重复告警文本）；再回退内置默认（标 [默认]）——`settings_resolve_param_value` 纯函数 |
| 11 键面 | 9 运行参数 + 2 资源预算键，顺序见 `settings_param_key_order`（与 `is_model_param_key` 键面一致，config.md 第 1 节归属表同源） |
| 写入口径 | `settings_apply_edit` 与 --set 模型侧分流逐段同源：缺模型名按 model= 口径拒绝 -> 键面判定 -> `validate_config_value` 形态校验 -> gguf 固定内参越界拦截（context_length 超训练上限 / gpu_layers 超总层数，缺 gguf 或缺上限键跳过）-> `write_model_params`（自动建目录 + 内置默认打底 + 原子写）；开关键 mlock / offload_kv_to_gpu / flash_attn 在列表上可空格一键切换；快捷键与 Ctrl+D 覆盖层分工不变 |
| 状态行 | 写入成功 / 失败原因（与 --set 同一 error 文案）、折叠/展开提示、读取告警与键位提示；写入失败留在编辑态可改后重试 |

llama 版本信息分区：

| 项 | 口径 |
|----|------|
| 数据源 | `--search llama`（经后端 `/api/command search`，后端 `search_cached` 命中缓存 0 网络）；首次进入该分区自动获取（后台线程不阻塞画面），V 强制刷新（绕过后端缓存，联网）。展示魔塔 README 与本区无关，本区只服务于 llama 版本信息 |
| 展示 | 靠齐 LM Studio Runtime / Engines & Frameworks 卡片：`settings_llama_card_lines` 纯函数输出 Runtime 说明（运行环境、更新渠道、扩展包开关、状态）+ Engines & Frameworks 下 releases 行（tag / 发布时间 / 预发布标记 / 附件数），`settings_parse_llama_releases` 解析，缺字段占位不抛；滚动仍按 `settings_lines_visible_height` / `settings_max_scroll` |
| 不在本页 | llama 编译与模型下载进度不归本页：统一由下载信息覆盖层展示（Ctrl+D 打开，打开期间 10s 轮询 GET /api/task 解析 state/download/build 与 running_models，见 §8 与 T5 章节） |

全局项只读分区：

| 项 | 口径 |
|----|------|
| 内容 | 靠齐 LM Studio General / Hardware / Guardrails 卡片分组，`settings_global_card_lines` 纯函数拼装 config.json 快照只读行：General（更新渠道、语言、port / models_dir / llama_backend / jit / model_ttl / cache_ttl / v1_auth / external_memory_control）、Hardware（GPU 卸载与 KV 缓存指向参数分区）、Guardrails（两预算键全局兜底值）+ 读取告警；R 重读 |
| 口径 | 只读不写：运行参数与预算键按模型写 params.json，全局键改动走 --set（config.md 第 1 节） |

### 10.3 T6 页面人工验收补充

| 项 | 操作 | 预期 |
|----|------|------|
| 设置页参数编辑 | 数字键 5 进设置页，Tab 到模型行输入模型名 Enter，列表选参数 Enter 改值 Enter | params.json 落盘且重读值已更新；越界值（超 gguf 训练上限）报 写入失败 且含 超过模型训练上限，失败不落盘 |
| 设置页三栏导航 | ↑↓ 切设置界面导航项，Enter 进内容，← 回设置导航 | General / Runtime / Hardware 等侧栏项与具体设置内容面板标题联动，Esc 回导航 |
| 设置页分组折叠与 ON/OFF | 数字键 5 进设置页，Tab 进列表，Home 到分组标题按 Enter 折叠/展开；点击分组标题亦可折展；空格切 mlock / offload_kv_to_gpu / flash_attn | 分组标题 ▾/▸ 切换、展开组左侧强调条、字段行随折叠隐藏且滚动上限同步收紧；开关键显示 ON/OFF 与复选框并写 params.json；采样只读提示不可编辑 |
| 设置页 Runtime / 全局卡片 | ← / → 切到 llama 与全局项区 | llama 区显示 Runtime 与 Engines & Frameworks 卡片（tag / 发布时间 / 预发布 / 附件数，V 强制刷新）；全局区显示 General / Hardware / Guardrails 卡片，全只读且 R 重读 |
| llama 版本信息 | 进入该分区（首次自动取）或按 V | 状态行由 取数中 变 已加载 N 条版本，下列 releases 行；编译/下载进度提示见 Ctrl+D 下载覆盖层 |
| 模型库扫描与详情 | 数字键 3 进模型库，↑↓ 选择 | 左栏列表与 models_dir 扫描一致；右栏 Model Information 随选中变化 |
| 模型库双击弹窗 | 选中模型双击（或 Enter / l / c） | 弹三选一窗口：1 加载 / 2 应用于对话（加载并跳转对话窗口）/ 3 返回（留模型库）；双击本身不再直接加载 |
| 模型库加载 | 选弹窗选项 1（或 2）确认，等状态行变化 | 状态行 加载中 -> 已加载（后端 ensure_model 链路拉起）；选项 2 同时切到对话页并选中该模型；按 U 回读后运行状态由 未加载 变 running :端口，状态行按 回读中 -> 回读成功 或 回读失败: <error> 变化（后端不可达 / 401 时详情栏显示回读失败而非 未加载）；无模型或加载中重复按给出明确提示 |

## 11 T5 页面：模型搜索与下载覆盖层

> 页面文件：`examples/灵枢/src/ui/tui_page_model_search.cpp`（按 §8 静态自注册，`focusable_ = true`）、纯逻辑头 `examples/灵枢/src/ui/search_page_logic.h`、量化变体纯逻辑头 `examples/灵枢/src/model_scope/model_variants.h`、README 双级缓存层 `examples/灵枢/src/commands/readme_cache.h/.cpp`；下载覆盖层落在骨架 `lingshu_tui_pages.h/.cpp`（状态、键位、渲染行纯逻辑）与 `lingshu_tui.cpp`（轮询 I/O 与叠画、按键/鼠标拦截）。
> 测试：`tests/ling_shu/test_lingshu_model_search.cpp`（CTest `test_lingshu_model_search`）与 T10C 新增 `tests/ling_shu/test_lingshu_variants.cpp`（CTest `test_lingshu_variants`），均并入聚合目标 `test_ling_shu`。
> 裁定依据：用户 2026-12-23「有一个专门的下载信息或者啥的界面，点开的时候，前端轮询task并解析渲染。搜索页下载只需要向后端发送下载指令，获取后端下载回应并显示下载已经开始即可」；readme 口径见方案 §4（「lmstudio的模型搜索指搜模型，我们的也是，--search llama这个服务于设置界面的llama版本信息，所以显示魔塔的readme即可」）。

### 11.1 版面、数据与键位

| 项 | 口径 |
|----|------|
| 版面 | `search_page_layout` 纯函数按页内容区内区三切：顶部搜索行（高 3，含边框 text_input，`show_border = false` 由页面画带标题边框）+ 左结果列（宽 = 内区 1/3，钳 [14, 宽-15]）+ 右详情列（与结果列隔 1 列分隔列）；内区宽 < 30 或高 < 8 只画「内容区过小」提示 |
| 搜索 | Enter 在输入框经 `POST /api/command search` 走后端 `search_cached`（命中 `%TEMP%/lingshu/search` 时 0 网络）；`parse_search_page_data` 解析 data JSON：魔搭分支 models[]（id/name/chinese_name/downloads/license/size），llama 分支 releases[]（tag_name/name/published_at，`is_llama = true`）；结果计数展示在结果列边框标题，成功自动加载首条详情 |
| 详情 | 信息行（魔搭 = id/中文名/大小 `search_human_size`/下载量/许可；llama = tag/名称/发布时间）→ 状态行（搜索与下载回显优先，否则变体清单获取失败原因，再否则 readme 层级提示，三者皆空给键位提示）→ Download Options 变体区（仅魔搭且有变体时，见 §11.5）→ README 渲染区（`terminal_markdown_renderer`，详情加载时 `set_markdown` 重解析，Enter 强制重载即使内容相同也重解析，滚动状态跨帧保留） |
| readme 取用 | 选中条目变化时自动加载：`readme_resolved`（fetcher 注入）按 §11.2 三级取用；llama 分支不取 readme，状态行显示「llama 分支不显示 readme（版本信息见设置页）」；失败显示「readme 不可用：<原因>」不崩页 |
| 下载 | Enter 或 i（有选中时）经 `POST /api/command install` 发指令：未选变体发 `{target}`，选定变体发 `{target, variant_path}`（T10C），按响应回显「下载已开始（<目标>，task <task_id>），Ctrl+D 查看进度」；响应无 task_id（旧同步后端）也回显下载已开始；本页全程无 /api/task 轮询 |
| 键位 | query 面板：可打印字符（含数字 1-5）与退格（8）/ Delete（0x0104）进输入框、Enter 搜索、上下与翻页键转去结果列、左右与 Home End 归输入框光标；results 面板：上下翻页首末键移高亮（高亮变化自动加载详情）、Enter 重载详情、左右切面板、有选中时 i 触发下载（install，与 detail 同）；variants 面板（T10C）：上下翻页首末键切换选中变体、Enter 或 i 按选中变体下载、左右切面板；detail 面板：导航键滚动 README、Enter 或 i 下载、左右切面板，有变体时 v 聚焦变体列、[ / ] 前后切换变体；Tab 在子窗格间循环（无变体时跳过 variants，不交回外壳），Esc / Ctrl 码页（0x0200-0x021F，含 Ctrl+D 与 Ctrl+H/I/J/M/V）/ 鼠标折键一律交回外壳；results 未选中时的 i 与其余面板其余可打印键（含数字 1-5）交回外壳（全局切页仍可用） |
| 鼠标（T10A / T10C） | `search_page_hit_test` 纯函数按三块子矩形命中：点击输入框定位光标、点击结果行选中并加载详情、双击结果行重载详情、滚轮在详情 README 或结果列直接滚动（无需先切焦点）、move 悬浮高亮；有变体时变体区支持点击选中、滚轮连续切换与悬浮高亮，详情列滚轮仍只命中 README 区（顶部信息行与变体标题行不滚动 README）；同步页内面板焦点态与外壳焦点 |
| 焦点色 | 活动面板边框标题 accent、其余 title、整页失焦 dim；结果列高亮行配色随面板焦点在 accent / dim 间切换；变体选中行标 `> ... [选中]`，变体列聚焦时选中行反色 |

### 11.2 README 双级缓存（方案 C6 防风控）

| 层 | 路径 / 入口 | 口径 |
|----|-------------|------|
| 1 持久 | `exe_dir/config/model/<owner>/<name>/README.md`（`model_readme_file`，裸名单级目录；畸形名给空路径并直接报错） | 命中 0 网络，直接渲染 |
| 2 临时 | `%TEMP%/lingshu/readme/<search_cache_key(模型名)>.md`（键规则复用 search_cache_key：斜杠与保留字符归一） | 命中 0 网络 |
| 3 网络 | 魔搭 `ModelScopeClient::download_file_url(repo_id, "README.md")` + `fetch_body`（GET，4MB 上限，应用侧跟随重定向） | 成功回写上两级（任一层写失败只记非致命 cache_error，不影响本次渲染） |
| 取用编排 | `readme_resolved`（readme_cache.h 模板，fetcher 注入，本层不碰网络） | 命中任一缓存层时 fetcher 调用 0 次（二次打开同一模型详情无网络请求） |
| 分支判定 | `readme_supported(model_name)`：字面量 llama 判否 | llama 分支详情无 readme 区，数据服务设置页版本信息 |

已知限制（记录）：readme 缓存无过期与失效入口，模型更新后需删除两级缓存文件再打开详情；空 README 文件按 miss 处理会重复抓取。

### 11.3 下载信息覆盖层（全局，T5）

| 项 | 口径 |
|----|------|
| 开合 | Ctrl+D 打开 / 关闭（`tui_overlay_route_key` 纯函数），Esc 关闭；打开期间除 Ctrl+C 外全部按键被覆盖层消费（切页、页键位、焦点语义均不透传），鼠标事件不透传；关闭后立即恢复五页框架键位 |
| 轮询 | 仅打开才轮：`tui_overlay_should_poll`（打开且距上次 ≥ `kTuiOverlayPollMs = 10000`；`last_poll_ms_ = -1` 视为从未轮询，打开时置为过期 → 下一帧立即轮一次）；关闭恒不轮。I/O 在主循环 `poll_download_overlay`：`ctl_usable` 取 exe 旁 lingshu.ctl 的 Bearer 令牌 → `forward_task` GET /api/task（读超时 5000ms）；成败都先落时间戳（失败不风暴），成功刷 `task_reply` 快照，失败只改状态行 |
| 渲染 | `tui_overlay_lines` 纯函数把快照变展示行：运行中模型（model/state/port/idle）→ 任务（state/kind/target + download 的 phase/percent/files/current_file + build 的 phase/percent/step）→ 失败任务的错误行 → 空占位 → 状态行；每行按面板宽度 UTF-8 截断。`tui_overlay_draw` 先以 `oc::bg` 压暗整屏，再以 `canvas::draw_rect(..., fill_mode::filled)` 把居中面板（含边框内整块）填为 `oc::input_bg`，随后画标题边框与文本行（同一面板背景色），使空白行与短行右侧完全遮挡底层五页画面；标题注明 Ctrl+D / Esc 关闭与 10s 轮询，并按可视行数钳滚动、刷新行数 |
| 搜索页分工 | 搜索页下载只发 install 指令并回显「下载已开始」，不轮询；llama 编译进度与模型下载进度统一在本覆盖层展示（task.md 第 5 / 6 章字段） |
| 状态与复位 | `TuiOverlayState`（open_ / scroll_ / line_count_ / last_poll_ms_ / reply_ / status_）为函数内静态单例；`tui_shell_reset` 一并复位（关闭即停轮询） |
| 逃生舱 | 整帧覆盖器（`tui_set_page_draw`）模式不接覆盖层（键位与画面回到 T3 口径） |

### 11.4 T5 人工验收补充

| 项 | 操作 | 预期 |
|----|------|------|
| 搜索与详情 | 数字键 4 进模型搜索，Tab 进页区，输入关键字 Enter | 结果列出条目；详情信息行与 README 随上下选中变化；中文 README（正文、代码块、标题）按码点显示不碎裂 |
| readme 双级缓存 | 断网后重搜同模型（搜索靠缓存）并选中同一详情 | 状态行显示 readme：持久缓存 或 临时缓存，仍能渲染，无网络请求 |
| llama 分支 | 搜索框输入 llama Enter | 结果为 releases 条目，详情状态行显示「llama 分支不显示 readme（版本信息见设置页）」，无 README 区 |
| 下载回显 | detail 面板按 Enter 或 i；results 面板有选中时按 i（无选中时 i 交回外壳，不触发下载） | 状态行显示「下载已开始（…，task task-…），Ctrl+D 查看进度」，页面不卡顿（不发 /api/task） |
| 覆盖层开与轮询 | 按 Ctrl+D | 居中面板出现并立即刷新一次任务快照，此后约 10s 刷新一次；面板整体有实色背景（空白行与短行右侧不透出底层五页画面），上下与翻页首末键滚动内容 |
| 覆盖层关 | 打开时按 Esc 或 Ctrl+D | 面板关闭、停止轮询；数字键 1-5 与 Ctrl+T/B/L/G/O 切页恢复 |
| 覆盖层下退出 | 打开时按 Ctrl+C | 退 0，终端与鼠标跟踪恢复 |
| 过小窗口 | 缩到 30 列以下 | 搜索页显示「内容区过小」提示，不崩溃；覆盖层在过小区间不叠画 |
| 量化变体展示 | 搜索魔搭模型（如 Qwen/Qwen2.5-0.5B-Instruct）并选中 | 详情列信息行与 README 之间出现 Download Options 列表，列出同一仓库的 Q4_K_M / Q8_0 / 全量 F16 等 .gguf 变体与人读大小，默认选中最小体积变体并标 `> ... [选中]`；README 与中文显示不受影响；搜索 llama 时不显示该区块 |
| 变体切换与载荷 | 在变体区 ↑↓/PageUp/PageDown 或按 v 聚焦、[ / ] 切换、点击某行或滚轮滚动变体区，随后按 Enter 或 i | 选中标记随操作移动；`POST /api/command install` 的 args 为 `[<repo_id>, <选中变体原始 path>]`，状态行回显「下载已开始（…，task …），Ctrl+D 查看进度」，Ctrl+D 覆盖层进度总量仅含该变体与根级元数据；数字键 1-5、Esc、Ctrl 码页仍归全局，Tab 在搜索页内循环子面板不回外壳 |
| 变体缓存防风控 | 同一模型重复选中或 Enter 重载详情，断网后再打开同一仓库 | 页面状态缓存与后端 `%TEMP%/lingshu/variants` 缓存命中，变体清单 0 网络请求，展示与首次一致 |

库侧同轮改动：`include/UI/Terminal/control/markdown_renderer.h` 修复中文按字节碎裂与段落越界（普通文本 / 代码块改 UTF-8 按码点绘制、段落按 bounds 上下界逐行裁剪），回归钉在 `test_lingshu_model_search` 的 markdown 两用例与既有 `test_terminal_new_controls` / `test_canvas_diff`，手册同步见 [markdown_renderer.md](../../ui/Terminal/control/markdown_renderer.md) §5.3。

### 11.5 量化变体与按变体下载（T10C 人工验收第 7 项）

> 用户原话：「模型下载处，应该提供一下 这个发布者发布的模型的其他量化变体，比如，一个仓库里含有q4，全量等」。

| 项 | 口径 |
|----|------|
| 取数 | 选中魔搭条目后，页面经 `POST /api/command variants` 发 `{repo_id}`；后端调用 `ModelScopeClient::list_repo_files` 筛出所有 `.gguf`（大小写不敏感），以 `{repo_id, variants:[{path, size, quant}]}` 返回；`path`/`size` 保持魔搭原值，`quant` 由 `quant_tag_from_path` 解析（Q4_K_M / Q4_0 / Q8_0 / F16 / 全量等，长标签优先），按体积升序排列，未知体积排末尾；无网络或解析失败返回明确 error 不崩页 |
| 缓存（C6） | 后端按 `%TEMP%/lingshu/variants/<search_cache_key(repo_id)>.json` 复用 `search_cache_read/write` 缓存，页面 `SearchPageState::variants_cache_` 按 repo_id 再缓存一层；重开同一仓库命中 0 网络，缓存损坏按 miss 重取 |
| 渲染 | `detail_variant_rows` / `detail_variants_rect` / `detail_readme_rect` 从 `detail_markdown_rect`（T10A 口径）顶部扣出最多 6 行（含标题行），至少给 README 留 3 行；标题行 `Download Options (N 个量化变体, v 切换)`，每行 `> <标签>  <人读大小>  [选中]`；`format_variant_line` 复用 `search_human_size`；llama 分支与非魔搭仓库无该区块 |
| 选中与键位 | 默认选首项（体积最小 / 常见 Q4）；`SearchPane::variants` 为第四面板，Tab 循环在无变体时跳过该面板；变体列 `search_page_route_key` 分发 ↑↓/PageUp/PageDown/Home/End 为 `move_variants`、Enter/i 为 `install`；detail 面板 `v` 聚焦变体列、`[ / ]` 前后切换；Esc / Ctrl 码页 / 鼠标折键 / 数字 1-5 恒交回外壳，Tab 在四子面板间循环（无变体时跳过 variants） |
| 鼠标 | `search_page_hit_test` 新增 `variant_rows` 与 `variant_scroll` 两个默认参数（默认 0 时与 T10A 三面板口径逐分支等价）：变体行点击选中 `click_variants`、悬浮高亮 `hover_variants`、滚轮 `wheel_variants`；详情列顶部信息行/状态行与变体标题行不消费 README 滚轮 |
| 下载载荷 | `install_command_args(target, selected_path)` 组装 `install` 的 args：未选变体 `{target}`（与既有完全一致），选定变体 `{target, variant_path}`；后端 `do_install` 在 `filter_install_files` 后调 `narrow_install_variant` 收窄到该 `.gguf` + 根级 1MB 内元数据小文件，非法或不存在变体明确报错且不进入下载/进度流程；结果 data 仅在带变体时追加 `variant` 字段；搜索页仍不轮询 `/api/task`，进度看 Ctrl+D 覆盖层 |
| 边界 | `.gguf` 仅按后缀判定，不解析 GGUF 内部量化元数据；同名仓库里无 `.gguf` 时 variants 返回业务失败，搜索页状态行展示「变体清单获取失败：<原因>」并继续展示 README；变体区可视行数受详情高度钳制，滚动偏移随选中项自动跟随 |

## 12 T7 页面：模型服务与对话

> 模块文件：`examples/灵枢/src/ui/tui_page_model_server.h/.cpp`（模型服务页）、`tui_page_chat.h/.cpp`（对话页）、`tui_page_common.h`（两页共用的折行、滚动窗口与模型清单解析纯函数）；两页均按 [第 8 章](#8-t5-t7-扩展指南最小开始) 静态自注册，主循环零改动。
> 交叉：转发 / 停机 / 探活接缝 [frontend.md](./frontend.md)、对话端点 [v1_api.md](./v1_api.md)、端点面 [server.md](./server.md)、任务快照与下载覆盖层边界 [task.md](./task.md)。

### 12.1 模型服务页（Server）

版面（`tui_server_layout` 纯函数，按内容区内区分三段，窄宽度与退化高度有测试钉住）：

| 段 | 高度 | 内容 |
|----|------|------|
| 状态块 | 恒 2 行 | 第 1 行 `tui_server_status_line`：后端地址 + 探活标签（健康 / 契约不符 / 不可达）与人读原因 + ctl 读取结果（pid/port 或不可用原因），按探活结论着色；第 2 行键位按钮「刷新 R」「启动 S」「停止 X」「命令 C」（`primitives::draw_button` 的 pressed 路径，无立体边、不越界写相邻行），后端在跑时「启动」置灰、未跑时「停止」置灰，右侧回显最近一次操作结果 |
| 端点表 | 最多 9 行，且至少给日志留 3 行；宽度小于 `kMinServerTableWidth`（25 列）不占位 | `primitives::draw_table` 画 server.md 第 1 章端点面的 6 行子集（`/health`、`/api/command`、`/api/task`、`/admin/shutdown`、`/lingshu/v1/models`、`/lingshu/v1/chat/completions`），数据行数 = 块高 - 3（`tui_server_table_rows`）；表头与数据行后画并按列宽补空格，盖住行分隔线、只留列交点字符（几何见 [primitives.md](../../ui/Terminal/primitives.md) 第 4.4 / 5.2 节） |
| Server Logs | 其余全部 | 只读操作记录（时间戳 + 动作结果），按宽度折行，PageUp / PageDown 与 ↑ / ↓ 翻页（`tui_page_window_start` 钳制），右侧滚动条 |

操作与接缝（动作一律在分离工作线程执行，画面每帧照常刷新；结果按时间戳写进本页日志）：

| 键 | 动作 | 接缝与口径 |
|----|------|-----------|
| R | 状态回读 | `ctl_usable`（exe 旁 lingshu.ctl，校验 PID 存活与端口匹配）+ `probe_health`；一次性回读，不轮询 |
| S | 启动后端 | `spawn_self_server`（重入自身 --server --port N）→ `wait_until_ready`（50×100ms，与 role_tui 同口径）→ 回读；探活已健康时只记日志不重复拉起 |
| X | 停止后端 | `request_shutdown`（POST /admin/shutdown，Bearer ctl 令牌）→ 等 500ms 收口 → 回读确认；ctl 不可用时不发请求并记原因 |
| C | 命令通道自检 | `forward_command` cmd=list：回显业务码与已安装模型条数（解析复用 `tui_page_parse_model_names`） |
| PageUp / PageDown / ↑ / ↓ | 日志翻页 | 页内滚动，越界钳回 |

### 12.2 对话页（Chat）

按「对话界面ui构型.bmp」调整为三栏（外层导航栏 | 模型导航栏 | 右区）：`tui_chat_layout` 纯函数按 0.22 比例把页内容区分为模型导航栏与右区，右区自上而下为「模型具体信息」（3 行含边框，1 行模型与状态）、「对话框」（消息流滚动区，带边框与标题）、「输入框」（text_input 自带边框与「输入框」标题）。模型导航栏列展示 `模型1 <模型名>` / `模型2 <模型名>` …，当前对话模型高亮；点击/双击/滚轮选中模型，Ctrl+P/N 仍可循环切换，Ctrl+R 刷新模型清单。模型库弹窗选「应用于对话」时经 `tui_chat_select_model` + `tui_switch_page(TuiPageId::chat)` 直达本页。

### 12.3 对话页人工验收补充

| 项 | 操作 | 预期 |
|----|------|------|
| 三栏构型 | 数字键 1 进对话页 | 左导航栏、模型导航栏（模型1/2/3…）、右区模型具体信息 / 对话框 / 输入框三块均可见，输入框可正常输入并 Enter 发送 |
| 模型导航栏交互 | 点击模型导航栏某行或滚轮 | 当前模型高亮随之切换，模型具体信息行同步显示新模型名 |

边界与降级：
