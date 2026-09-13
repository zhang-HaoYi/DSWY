# 11. 窗口 resize / 最大化 / DX12 空白问题 · 调研记录

> 阶段：调研（尚未实施修复）。记录 window ui 模块四类已观察到的问题及根因定位，
> 供后续方案设计与修复参考。日期：2026-09-13。

---

## 0. 前置：resize → 控件重排的唯一入口

窗口尺寸变化后控件重排**只有一条触发入口**：

- `scene::on_resize(w,h)` → `layout_all_controls()` + `dispatch_declarative_relayout()`（[scene.h](../scene.h)）
- 它仅由 `window_context::on_resize(w,h)` 调用（[window_context.cpp](../../../../src/ui_core/window_context.cpp)）
- `window_context::on_resize` 仅由 `drain_events()` 里 `ui_event_type::window_resize` 事件触发。

⚠️ 关键陷阱：
- `scene::set_size()` 只改尺寸、**不重排**。
- `window_context::set_size()` 只调 `scene::set_size()`，**也不重排**。

这解释了后续所有问题：任何「绕过 window_context / 不产生 window_resize 事件」的尺寸修改，
都不会触发内部控件重排。

---

## 1. 手动缩放未把尺寸变化转发给内部控件（已确认）

**现象**：无边框窗口边缘拖拽缩放时，窗口本身在变，内部控件未同步重排。

**根因**：缩放手动路径（`window_titlebar::handle_event` 的 `m_resizing` 分支）直接调用
`uictx->set_position(nx,ny)` + `uictx->set_size(nw,nh)`（[window_titlebar.cpp](../../../../src/ui_core/window_titlebar.cpp)），
绕过了 `window_context`。

- `rhi_ui_context::set_size()` 只做三件事：更新缓存、`SDL_SetWindowSize`（仅 SDL 语义）、
  `m_renderer->resize()`（[rhi_ui_context.cpp](../../../../src/ui_rhi/rhi_ui_context.cpp)）。
- **完全没有触碰 scene / 控件**。scene 重排只能依赖 `SDL_SetWindowSize` **异步回投**
  `SDL_WINDOWEVENT_RESIZED` → 下一帧 window_manager 泵 → `window_context::on_resize` → 重排。
- 这条间接异步跨帧链路在拖拽持续缩放期间不可靠；且同时 `set_position`+`set_size`，
  若回投事件丢失或只回投 `SIZE_CHANGED`，内部控件原地不动。

**正确对比**：用户用系统边框拖拽，SDL 发标准 resize 事件 → `drain_events→on_resize` 是同步链，能重排。

---

## 2. 最大化→还原后窗口未恢复原尺寸，但控件重排已触发（已确认）

**现象**：最大化后再点还原，窗口停在最大尺寸未变小；但控件重排发生了。

**根因**：`window_titlebar::on_maximize_toggle()` 只做
`m_maximized = !m_maximized` + `set_fullscreen(bool)`（[window_titlebar.cpp](../../../../src/ui_core/window_titlebar.cpp)），
**没有保存/恢复最大化前的窗口 rect（位置+尺寸）**，状态完全交给 SDL 的
`FULLSCREEN_DESKTOP` 内部行为。

- "控件重排触发" = 还原时 SDL 确实回投了 resize 事件 → `on_resize` → 重排，
  证明该事件链是通的（缩小了问题1 的排查范围）。
- "窗口没变小" = 代码从未显式保存/设置原 rect，依赖 SDL 内部记录，与"手动缩放"
  改过 size/position 后容易失配。

---

## 3. RHI(GL) 后端最大化未触发控件重排（已确认）

**现象**：rhi GL 后端窗口最大化成功，但控件不重排（对比 SDL2 后端最大化能重排）。

**根因**（与问题1 同源，是其在 rhi 端的放大）：

- **SDL2 后端**：`sdl2_window_adapter::setup_event_forwarding()` 注册了 `on_window_resize`，
  收到 resize **同步直接调 `on_resize()`** 重排（[sdl2_window_adapter.h](../../../../include/UI/Window/adapter/sdl2_window_adapter.h)）。
- **RHI 后端**：`opengl_window_adapter` 无 `setup_event_forwarding`，完全依赖 window_manager 全局泵；
  而 `sdl2_event_converter` **只认 `SDL_WINDOWEVENT_RESIZED`，不认 `SDL_WINDOWEVENT_SIZE_CHANGED`**
  （[sdl2_event_converter.h](../../../../include/UI/Window/backend/sdl2/sdl2_event_converter.h)）。
- 最大化（`SDL_SetWindowFullscreen`）在 Windows 上往往只回投 `SIZE_CHANGED` → 被丢弃 → 不重排。

---

## 4. DX12 后端空白窗口 / 无字体 / 部分功能缺失（排查中）

**现象**：DX12 后端窗口显示为空白、无任何字体；GL 后端有设备初始化信息（GL 版本/显卡）而 DX 未见。

**已排除 / 已确认的结构**：
- dx12 出图链路结构完整（RHI-only 模式，`flush_batch_rhi` 走 `begin_ui_render_pass →
  绑定 SRV 纹理 → 顶点/索引 → draw_indexed → end_ui_render_pass → submit_and_wait`）。
- 顶点 stride：`dx12_command_buffer::bind_vertex_buffer` override 使用传入 stride，**正确**；
  另一处 `bind_vertex_buffer(dx12_buffer*, offset)` 用 `get_size()/3` 是错误的，但未被 UI 路径调用。
- HLSL（cbuffer b0 投影 / t0 纹理 / s0 采样器）与调用侧（`SetGraphicsRoot32BitConstants(0)`
  / `SetGraphicsRootDescriptorTable(1)`）名义上对齐。

**已排除（静态代码层面确认链路完整）**：
- 顶点 stride：`dx12_command_buffer::bind_vertex_buffer(buffer&, offset, stride)` override 正确使用传入
  stride（= sizeof(rhi_ui_vertex)=20）；另一处 `bind_vertex_buffer(dx12_buffer*, offset)` 用
  `get_size()/3` 是错误的，但**未被 UI 路径调用**。
- HLSL 与 root signature：`dx12_pipeline_layout::create_root_signature` 反射式构建
  参数0=根常量(b0 投影) + 参数1=SRV 表(t0) + 静态采样器(s0)，与 HLSL 语义一致。
- 渲染路径：`flush_batch_rhi` 录制 `begin_ui_render_pass → 绑定SRV → 顶点/索引 → draw_indexed →
  end_ui_render_pass → submit_and_wait`，结构完整；`end_frame→flush_batch` 与 `present` 时序正确。
- 字体：`rhi_ui_font_impl` DX12 走图集路径（`pack_glyph` + `flush_to_gpu` → `get_active_device()`
  创建 dx12 纹理并 upload），链路存在。

**待验证嫌疑（按优先级，需图形会话 + 加日志/断点定位）**：
1. **back buffer 是否非空**：`flush_batch_rhi` 若 `get_back_buffer()` 为 null 则整批丢弃 → 全空白。
   验证：在 `flush_batch_rhi` DX 分支打印 `backbuffer != null` 与 `m_indices.size()`。
2. **`is_dx`/`dx_cmdbuf` 判定**：若 `dynamic_cast<dx12_command_buffer*>` 失败，落到 GL/RHI 分支
   （无 render pass）→ 画不到 back buffer。验证：打印 is_dx / dx_cmdbuf 非空。
3. **字体 atlas 上传**：若 `pack_glyph` 或 `flush_to_gpu` 失败，DX 下字形 texture 为空、渲染跳过
   → "无字体"。验证：打印 pack/flush 返回值、atlas 使用率、draw_text 实际绘制的字形数。
4. **clear color 覆盖**：首帧 clear 用 `m_dx_clear_color`，若后续批次未画上则纯背景色。
5. **dx12 适配器工厂未注册到 window_manager**（`rhi_backend_register.cpp` 只注册 opengl）：
   通过 `window_manager::create_window` / `declarative::create_frameless_window` 传 dx12 会回退 SDL2。

**建议验证手段**（一次性打日志定位）：在 `flush_batch_rhi`、`begin_ui_render_pass`、`glyph_atlas::flush_to_gpu`、
`rhi_ui_font_impl` 的 DX 分支加 `MES::_inf/_log` 打印关键量，运行 `window_ui_demo --dx12` 观察。

---

## 5. 修复实现（2026-09-13，问题1/2/3 已修复）

> 状态：问题1/2/3 已实施修复并通过 `cmake --build build --target window_ui_demo --config Release` 编译。
> DX12（问题4）仍在排查，未改动。

### 5.1 问题1 修复：手动缩放触发 scene 重排
`window_titlebar.cpp` 缩放（`m_resizing`）分支：`uictx->set_position/set_size` →
`m_window_context->set_position(...)` + `m_window_context->on_resize(nw, nh)`。
`window_context::on_resize` 会同步执行 adapter 尺寸更新（渲染器投影 + 真实窗口）+ `scene::on_resize`（重排）。

### 5.2 问题2 修复：最大化保存/恢复窗口 rect
- `window_titlebar.h` 新增成员 `m_restore_x/y/w/h`。
- `on_maximize_toggle()`：进入最大化前用 `uictx->get_position()/get_width()/get_height()`
  保存当前 rect；还原时 `set_fullscreen(false)` 后显式 `set_position()` + `on_resize(restore_w, restore_h)`
  恢复原窗口位置与尺寸并触发重排，不再依赖 SDL `FULLSCREEN_DESKTOP` 内部还原行为。

### 5.3 问题3 修复：事件转换器认 SIZE_CHANGED
`sdl2_event_converter.h::convert_window_event`：`SDL_WINDOWEVENT_RESIZED` 分支扩展为
同时接受 `SDL_WINDOWEVENT_SIZE_CHANGED`，均转换为 `window_resize` 事件触发 scene 重排
（解决 RHI 后端最大化在 Windows 上只回投 SIZE_CHANGED 导致的事件丢失；重复触发幂等无害）。

### 5.4 新增修复（2026-09-13）：GL 缩放/最大化内容缩小并偏移左下角
用户验证反馈：GL 缩放"窗口变大但内容缩小"；最大化"内容大小没变且转移到左下角"。

**根因**：`rhi_ui_renderer::resize()` 虽更新投影矩阵与 glViewport，但它在**非 GL 上下文当前**
时被调用（`on_resize → adapter->on_resize → set_size → renderer->resize`，而 `make_current` 只在
`opengl_window_adapter::begin_frame` 里发生），故 `glViewport` 无效 → 视口停留在旧尺寸。
投影 `2/nw` 已更新（内容随窗口相对缩小），视口未跟随（内容偏移）。缩放/最大化时表现即为
"窗口变大内容缩小"、"最大化内容不变且移到左下角"。

**修复**：`rhi_ui_renderer::begin_frame()` 的 GL 分支（非 RHI-only）在 GL 上下文已 make_current
后，用 `m_current_width/height` 显式 `glViewport(0,0,w,h)`，使视口每帧跟随窗口最新尺寸。

---
