# rhi_ui_renderer 模块手册

> 模块文件：include/UI/Window/backend/rhi/rhi_ui_renderer.h
> 实现文件：src/ui_rhi/rhi_ui_renderer.cpp
> 职责：RHI 后端的 ui_renderer 实现，图元批渲染（直接 GL 路径与 RHI-only 路径双模式）
> 交叉链接：[../../core/ui_renderer.md §4](../../core/ui_renderer.md)、[shaders/ui_main_shader.md §5](shaders/ui_main_shader.md)、[rhi_ui_context.md §5](rhi_ui_context.md)

rhi_ui_renderer 是 UI 渲染的执行体。默认走直接 GL 调用（PIMPL 隐藏 GL 类型），注入 rhi::device 后切换到 RHI-only 模式，为 DX12 出图（里程碑 A 已接通 RTV、barrier、SRV 根参数）。批处理、裁剪栈、SDF 着色器都在这里落地。

> ⚠️ 使用前须知：RHI-only 模式下不得触碰裸 GL（DX 窗口无 GL 上下文，触碰即访问违例）；draw_circle 的 border 参数在头文件签名里被注释为未使用；DX 纹理注册表只增不减，destroy_texture 仅尽力反注册，查不到句柄时回退白纹理。

## 目录

- [1 模块定位](#1-模块定位)
- [2 引入方式与依赖](#2-引入方式与依赖)
- [3 类型定义](#3-类型定义)
- [4 API 参考](#4-api-参考)
- [5 行为详解](#5-行为详解)
  - [5.1 裁剪生效时机与批处理的交互约束](#51-裁剪生效时机与批处理的交互约束本轮根因修复)
  - [5.2 圆角矩形填充几何](#52-圆角矩形填充几何)
  - [5.3 阴影只画在实体外侧](#53-阴影只画在实体外侧)
- [6 实测证据（本轮根因修复）](#6-实测证据本轮根因修复)
- [6.1 旧版兼容接口](#61-旧版兼容接口)
- [7 完整示例](#7-完整示例)
- [8 常见问题](#8-常见问题)

## 1 模块定位

控件的每个绘制调用在这里变成顶点与索引，按批次刷给 GPU。两条路径共享同一套命令接口：直接 GL（OpenGL 窗口）与 RHI-only（DX12 等无 GL 上下文的窗口）。SDF 圆角矩形与 SDF 文本用专用着色器，其余走主批着色器。

## 2 引入方式与依赖

```cpp
#include "UI/Window/backend/rhi/rhi_ui_renderer.h"
```

依赖 ../../core/ui_renderer.h、ui_types.h、rhi_ui_texture_impl.h、rhi/utils/utf8.h、rhi/device.h、rhi/resources.h 与 memory、vector、stack、string、unordered_map、cstdio。GL 状态 PIMPL（ui_renderer_opengl_state）在 .cpp 定义。

## 3 类型定义

| 类型 | 说明 |
|------|------|
| `rhi_ui_vertex` | x、y、u、v（float）加 rgba（uint8_t）。 |
| `rhi_rendering_resources` | RHI 资源集合：vertex/fragment shader、pipeline、pipeline_layout、render_pass、vertex/index buffer、command_pool/buffer，valid 标志。 |
| `rhi_ui_renderer` | ui_renderer 实现。 |

## 4 API 参考

### 4.1 生命周期与帧

| 函数 | 说明 |
|------|------|
| `bool initialize(int w, int h)` | 直接 GL 路径初始化。 |
| `bool initialize(int w, int h, rhi::device*)` | RHI-only 模式（device 非空时置 m_rhi_only_mode）。 |
| `void shutdown()` / `resize(w, h)` | 关闭与尺寸变更。 |
| `begin_frame()` / `end_frame()` / `clear(const color&)` | 帧起止与清屏。 |
| `void set_clear_color(const color&)` | DX12 RHI-only 清屏色（GL 忽略）。 |
| `bool rhi_output_ready() const` | RHI-only 出图链路是否接通（里程碑 A 已通）。 |

### 4.2 绘制命令

实现 [../../core/ui_renderer.md §4](../../core/ui_renderer.md) 的全部命令：set_blend_mode、draw_rect、draw_text、draw_texture、draw_image、draw_line、draw_circle、draw_rounded_rect、draw_shadow、draw_gradient_rect、draw_path、draw_icon（基类默认空实现未覆盖）、begin_batch、end_batch、flush。

| 函数 | 说明 |
|------|------|
| `get_draw_call_count()/get_vertex_count()/reset_stats()` | 统计。 |
| `push_scissor(rect)/pop_scissor()/get_current_scissor()` | 裁剪栈，空栈返回视口矩形。 |
| `create_texture(w, h, data = nullptr)` | 返回 unique_ptr<ui_texture>，调用方持有。 |
| `destroy_texture(ui_texture*)` | 销毁并尽力反注册 DX 纹理句柄。 |

## 5 行为详解

初始化分叉：无 device 走直接 GL（create_shader_program、create_buffers 建 GL 资源）；有 device 走 initialize_rhi_resources 建 RHI 管线（按设备后端选 GLSL 或 HLSL 源码），此后禁止裸 GL 调用。两种模式共用 m_vertices、m_indices 与 flush_batch/flush_batch_rhi 的分发。

批处理：begin_batch 置 m_in_batch，绘制命令写进顶点/索引缓冲，end_batch 或 flush 触发提交。DX12 路径是全帧一个命令列表、末尾统一提交（m_dx_cmd_recording），且每帧首批才 clear（m_dx_frame_cleared），避免多批次互相抹除。

DX12 纹理跟踪：m_dx_tex_registry 把原生句柄（ID3D12Resource*）映射到 rhi::texture*，注释明确"只增不减；destroy_texture 尽力反注册。查不到 ⇒ 回退白纹理，不崩溃"。m_dx_white_tex 是 1x1 白纹理，供无纹理的矩形、渐变、圆角采样。

SDF 路径：draw_sdf_rounded_rect 在着色器可用时单 drawcall 绘制（m_sdf_shader_valid），不可用时回退 add_rounded_rect_vertices 三角化。文本 SDF 走 m_sdf_text_shader（m_sdf_text_shader_valid）。着色器初始化失败不影响主批。

裁剪栈用 std::stack<rect>，但**裁剪是记录期状态，不是提交期状态**（本轮根因修复，见 §5.1）。get_current_scissor 空栈返回 {0, 0, m_current_width, m_current_height}（视口），与 [mock_renderer.md §5](../../core/mock_renderer.md) 恒返回零矩形的行为不同。

统计口径：draw_rect、纹理、文本各计 1 次 draw call 与 4 顶点；draw_shadow 按 elevation 计数；draw_gradient_rect 计 width*height 顶点。reset_stats 只清两个计数。

### 5.1 裁剪生效时机与批处理的交互约束（本轮根因修复）

**缺陷形态（历史）**：绘制指令先攒进 `m_vertices` / `m_indices`，`flush_batch()` 时才真正提交，
而提交时套用的是**那一刻**的 scissor。于是：

- 在 `push_scissor` **之前**记录、本应画到更大区域的内容（典型：面板背景 quad、网格底色），
  若因后续纹理切换 / 批量阈值 / `end_frame` 才被冲刷，就会连带套上后压入的小裁剪区 →
  **被误裁**；
- 实测表现为属性树底部工具栏条（位于 content 裁剪区之外）落在未绘制的清屏色上，出现**深色带**；
  几何本身自洽（grid bounds 底=770、content 底=736、toolbar 740..766），不是布局问题。

**修复后的契约**（`src/ui_rhi/rhi_ui_renderer.cpp` 的 `push_scissor` / `pop_scissor`）：

1. 裁剪在**记录期**绑定。`push_scissor` 在改变栈之前，若在途顶点非空且新旧裁剪不同，
   先 `flush_batch()` 把在途顶点按**旧裁剪**提交；此后记录的顶点才归属新裁剪。
2. `pop_scissor` 同理：先冲刷本层顶点，再弹出并恢复上层裁剪。否则本层该被裁掉的内容
   会漏出到父级区域。
3. 嵌套 `push` 与父级**求交**（`rhi_detail::nested_scissor`），子裁剪只能更小。
   旧实现直接覆盖，子控件 push 一个更大的矩形会把裁剪区放大、越界内容漏出。
4. DX12 每次 `flush_batch_rhi` 用 `get_current_scissor()` 设置 scissor，而不是无条件铺满视口
   —— 旧代码写死 `set_scissor(0,0,w,h)`，等于把控件请求的裁剪全部撤销
   （与 GL 路径同源的另一半：GL「裁多了」、DX「完全不裁」）。

**对控件作者的含义**：不需要再为渲染器的批处理时机做任何规避。此前 `property_grid::render`
开头有一句 `r->flush()` 补丁、工具栏按钮、dropdown 行与 dropdown 弹层各有一处 `draw_rect`
底衬（共 4 处绕过），均已在根因修复后移除（行底衬于 2026-11-29 修复轮移除，
A/B 取证见 §6 ④）。

判定这些条件的纯函数抽在 `src/ui_rhi/ui_rhi_draw_state.h`（`nested_scissor` /
`effective_scissor` / `needs_flush_before_scissor_switch`），生产路径与
`tests/rhi/test_ui_rhi_batch.cpp` 共用同一份实现，避免测试另写一套逻辑导致假绿。

### 5.2 圆角矩形填充几何

`draw_rounded_rect` 的两条路径共用同一套几何契约：

- **SDF 路径**（GL 且 `m_sdf_shader_valid`）：单 drawcall，覆盖率见
  [shaders/ui_sdf_shader.md §5.1](shaders/ui_sdf_shader.md)。
- **几何路径**（RHI-only / SDF 不可用，`add_rounded_rect_vertices`）：把圆角矩形分解为
  **5 块两两不相交的矩形瓦片 + 4 个 1/4 圆盘**：

```
┌───┬───────┬───┐
│ ╭─┤  top  ├─╮ │   center = (x+r, y+r, w-2r, h-2r)
├───┼───────┼───┤   top    = (x+r, y,       w-2r, r)
│ ╰─┤bottom ├─╯ │   bottom = (x+r, y+h-r,   w-2r, r)
└───┴───────┴───┘   left   = (x,   y+r,     r,    h-2r)
                    right  = (x+w-r, y+r,   r,    h-2r)
```

五块并集与四个 1/4 圆盘的并集**恰好**等于圆角矩形：不漏、不重。旧实现是「中央竖条 +
顶部/底部横条 + 4 个角弧」，其中中央竖条已覆盖整高、与上下横条**完全重叠**
（半透明填充被叠画两遍 ⇒ 亮度抬高一倍）——这是旧几何唯一被证实的缺陷。

> **2026-11-29 更正（质量轮 Python 忠实复刻证伪，P3-g）**：旧实现「角扇与矩形之间
> 留缝 ⇒ 角部与边中部缺墨」的说法不成立——复刻旧几何的栅格覆盖率为 **99.95%**
> （≈ 解析面积、与新实现同值），角部/边中缺墨的真因是 **SDF 片元覆盖率方向写反**
> （见 [shaders/ui_sdf_shader.md §5.1](shaders/ui_sdf_shader.md)），不是几何缝隙。

面积恒等式 `w*h - (4-π)r²` 与瓦片面积和 `w*h - 4r²` 作为几何不变量由单测钉死。

角弧分段数由 `rhi_detail::corner_segment_count` 按**弦高误差 0.25px** 自适应，
取值区间 `[8, 24]`；下限 8 = 修复前的固定值，保证观感不回退。

边框：先用边框色铺满整个圆角矩形，再用填充色铺**内缩一圈**（半径同步内缩 border_width）
的圆角矩形。内缩块严格落在外轮廓内部，不存在旧实现「边框环与填充块互相覆盖、
半透明时颜色被叠脏」的问题。

### 5.3 阴影只画在实体外侧

`draw_shadow` 旧实现把每一层都画成与目标同尺寸（仅整体偏移）的圆角矩形，三层阴影
**整块盖在实体内部** ⇒ 填色被糊成偏暗的异色，调用方只好再补一次 `draw_rect` 盖回来
（dropdown 弹层底衬即此）。现改为 `draw_shadow_ring`：每层画成「外扩 rect 减去内缩 rect」
的一圈边带，只落在实体之外。

## 6 实测证据（本轮根因修复）

**证据耐久路径（2026-11-29 修复轮 P2-b）**：`examples/Robot Control/logs/uirhi/`
（白名单内；`--shot` 仍先写 %TEMP% ASCII 中转再移入，避开中文路径下 `stbi_write_png`
的限制）。每文件的 SHA256 与生成命令见该目录 `README.md` 与 T-P0-rhi-batch-修复轮检查点。
原取证目录 `%TEMP%\uirhi_batch\` 已于 2026-11-29 09:46 被临时目录清理清空——凡原图
专属的精确值按 **§6.0 标注** 读取，**不得当原值引用**。

截图由 `rocore.exe --smoke --mock --shot <ASCII.png> --shot-frame 390` 生成，
像素定量用 Pillow，**不用目视**。

### 6.0 证据丢失标注（2026-11-29 修复轮，原值不可复算）

原 BEFORE 截图与统计脚本存于 `%TEMP%\uirhi_batch\`，随 09:46 临时目录清理丢失。
因此 ① 表中 **「逐像素：清屏色 → 面板色 134638 px」与「其它色 → 清屏色 48 px」的精确值**、
以及本节②与 [shaders/ui_sdf_shader.md §5.3](shaders/ui_sdf_shader.md) 所述修复前
**「约 4.4:1」**，均**无法用原图复算**（仅存于方案台账 2026-11-28T08:26③ 与实现轮自述），
**不得再作为实测值引用**。仍可得的代理证据与替代定量（Pillow 复算，口径同本节）：

| 替代证据 | 替代定量 |
|---|---|
| 代理 BEFORE = T4 绕过态 `before_proxy_t4fix2_view.png`（SHA256 `2A1DABF0…BE75`）↔ 质量轮重出的 AFTER `after_view.png`（36.33%） | 清屏占比 54.46% vs 36.33% ⇒ **两图清屏差 18.13 pp**（与原自报差 53.48−35.35 = 18.13 pp 一致） |
| 同一对图的面板色占比 | 1.95% → 15.32% ⇒ **面板增量 ≈ +136.9k px**（≈ 原自报 134638 px，**非原值**） |
| 代理 BEFORE 三按钮对比度 | 实测 10.83:1（带底衬态；原「修复前约 4.4:1」出自台账，原图已失不可复算） |
| T4 修复前 `before_t4_pre_fix_view.png`（SHA256 `451BA0BF…C4B`） | 工具栏条清屏 6700 px、按钮填充 12 px —— SDF 缺墨形态实证 |

原值精确复算的唯一途径是找回 `%TEMP%\uirhi_batch` 原图（已不可得）；后续轮次的
像素证据一律落 `examples/Robot Control/logs/uirhi/`（耐久路径）。

**① 工具栏深色带消失 / 面板背景恢复（缺陷 A）**

对比同一构建口径下的 BEFORE（保留 T4 绕过的旧二进制）与 AFTER（根因修复后）：

| 指标 | BEFORE | AFTER |
|---|---|---|
| 清屏色 `#0E141A` 占比 | 53.48% | **35.35%** |
| 面板底色 `#161E26` 占比 | 1.95% | **15.32%** |
| 逐像素：清屏色 → 面板色 | — | **134638 px** |
| 逐像素：其它色 → 清屏色 | — | 48 px |

即 13.5 万像素从「未绘制的清屏色」变为面板底色，反向仅 48 px。左区 `x=2..227`
的面板色行覆盖从零散的 `(107..112)、(125..128)…` 10 段碎条变为 `(100..113)、(123..145)…
(243..771)` 的连续覆盖，清屏色整行从 11 段降到 2 段（`(44,45)`、`(70,71)`，均为分隔线）。

工具栏条内部（`x=966..1274, y=740..766`）在 BEFORE/AFTER 都是面板/按钮色，
**清屏色 0 px** —— 说明移除 T4 绕过（`flush()` 补丁 + 当时的两处 `draw_rect` 底衬；
第三处 dropdown 行底衬于 2026-11-29 修复轮移除，取证见 ④）后
界面观感不回退：底色覆盖率 BEFORE 4.87% → AFTER 5.02%（+0.15 pp）。

**② 按钮文字对比度（缺陷 B）**

| 按钮 | 实测底色 | 实测字色 | 对比度 |
|---|---|---|---|
| Add | `(43,53,64)` = `#2B3540`，占 94.2% | `(233,240,246)` = `#E9F0F6` | **10.83 : 1** |
| Remove | 同上，占 90.0% | `(232,239,245)` | **10.73 : 1** |
| Rename | 同上，占 89.5% | `(232,239,245)` | **10.73 : 1** |

修复前同一口径实测约 4.4 : 1（填充缺墨使底色被未绘制的暗色冲淡）。现全部 ≥ 10.7 : 1，
远超 WCAG AA 正文门槛 4.5 : 1。按钮之间的空隙（`x=1065..1072`、`1166..1173` 等）
在 BEFORE/AFTER 都是网格表面白 `(255,255,255)`，无深色带。

**③ 离屏像素回归（不依赖桌面合成）**

`tests/rhi/test_ui_rhi_batch_gl.cpp` 用 GLFW 隐藏窗口 + FBO 读回做定量断言：
跨 scissor 边界的背景点 `(30,30)` = `(0,255,0)`、背景下缘 `(30,175)` = `(0,255,0)`
（旧实现此处为未绘制的 `(255,0,255)`，9 条断言失败）；圆角按钮区域已上墨
**2386/2418 = 98.68%**，中心与四边内侧均为 `(43,53,64)`，四个外角保持底色
（圆角确实被切掉）。`tests/rhi/test_ui_rhi_batch.cpp` 纯几何用例：
栅格覆盖率 / 解析面积 = **0.99954**（2386 / 2387.1）。

> 确定性口径：同一二进制连跑两次，逐像素相同率 100.00%（仅 39 px 时间戳文字不同），
> 因此上述 BEFORE/AFTER 差异归因于代码改动而非运行噪声。

**④ dropdown 行底衬移除 A/B（2026-11-29 修复轮 P2-a）**

`property_grid_render.cpp` 删除 dropdown 行 `draw_rect` 暗底底衬前后，同口径
`rocore.exe --smoke --mock --shot <ASCII.png> --shot-frame 390` 各出一图
（证据耐久路径 `examples/Robot Control/logs/uirhi/`：`after_view.png` ↔
`after_fix_view.png`，统计 `fix_p2a_ab_stats.txt` / `fix_p2a_analyze_stats.txt`）：

| 指标 | 底衬在 | 底衬移除后 |
|---|---|---|
| 清屏 / 面板 / 网格白占比 | 36.33% / 15.32% / 15.12% | 36.33% / 15.32% / 15.12%（白 +28 px） |
| 工具栏条清屏 / 三按钮底色占比 | 0；94.3 / 90.1 / 89.6% | 完全相同 |
| 三按钮对比度 | 10.83 / 10.73 / 10.73 : 1 | 完全相同 |
| dropdown 行 7 单元（x1110..1261）填充 `#25313D` / 中心 / 文字对比度 | 中心 `#25313D`；11.62 : 1 | 逐单元完全相同 |
| 逐像素差异 | — | **4760 px（0.4648%）= 恰好 7 个连通分量 = 7 个 dropdown 单元的最外两圈**：`#4A5763` 实线描边 → SDF 1px 抗锯齿描边（与按钮/弹层同一渲染机制） |

即填充与文字**零回退**，唯一变化是描边由底衬垫出的实线变为 SDF 抗锯齿描边——
渲染器修复后底衬确为冗余绘制，故删除（选择依据见 T-P0-rhi-batch-修复轮检查点）。

## 6.1 旧版兼容接口

无。

## 7 完整示例

以下示例在 RHI-only 模式下画一个圆角矩形。示例未编译运行。

```cpp
#include "UI/Window/backend/rhi/rhi_ui_renderer.h"

void draw(ui::rhi_ui_renderer& r, ui::rhi::device* dev) {
    r.initialize(1280, 720, dev);      // RHI-only
    r.begin_frame();
    r.set_clear_color(ui::color(30, 30, 30, 255));

    r.begin_batch();
    r.draw_rounded_rect(ui::rect(40, 40, 200, 120), 8,
                        ui::color::from_hex(0x223344));
    r.end_batch();

    r.end_frame();
    (void)r.rhi_output_ready();
}
```

## 8 常见问题

**DX12 窗口上一画就崩？** RHI-only 模式里出现了裸 GL 调用。检查是否误走了 initialize(w, h) 无设备版本，或自定义绘制绕过本类直接调 GL。

**纹理画成纯白？** DX 句柄没注册进 m_dx_tex_registry（destroy 后残留句柄或外部纹理未注册），回退了白纹理。用 create_texture 或 register_dx_texture 登记。

**统计顶点数怎么算的？** 每命令按固定口径累加（矩形 4、渐变 width*height），不是 GPU 真实顶点数。

**某个控件 push 了裁剪，但裁剪区外的东西变成了清屏色 / 深色带？** 说明绘制在记录期没有绑定到正确的裁剪，而是等 flush 时才套用「当前」scissor。检查三件事：①该绘制是否在 `push_scissor` **之前**记录却因后续纹理切换 / `end_frame` 才冲刷；②`pop_scissor` 前是否漏了冲刷；③若在跑 DX12，`flush_batch_rhi` 是否仍写死 `set_scissor(0,0,w,h)`。契约见 §5.1。**不要再在控件里补 `flush()`** —— 那是绕过，根因已在渲染器侧修掉。

**圆角矩形只有一圈轮廓、内部透明？** SDF 片元覆盖率方向写反，见 [shaders/ui_sdf_shader.md §5.1](shaders/ui_sdf_shader.md)。若走的是几何路径，则检查瓦片是否互相重叠、面积是否满足 §5.2 的恒等式。

**按钮文字在暗底上看不清？** 先量对比度：底色取按钮矩形内出现次数最多的颜色，字色取亮度最高的文字像素，按 WCAG 算 `(L_light+0.05)/(L_dark+0.05)`。`#2B3540` + `#E9F0F6` 应为 **10.83 : 1**（见 [shaders/ui_sdf_shader.md §5.3](shaders/ui_sdf_shader.md)）。若实测明显偏低，多半是按钮底色根本没上屏（填充缺墨），而不是配色选错。

**弹层 / 面板内部被压暗成异色？** 三层阴影整块盖在实体内部是旧 `draw_shadow` 的行为，现已改为只画外侧环带（§5.3）。若某个后端仍复现，不要用 `draw_rect` 底衬遮盖 —— 修阴影本身。
