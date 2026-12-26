# ui_canvas_bridge 开发手册

> 模块文件：`include/engine/core/ui_canvas_bridge.h`（声明，PIMPL 轻头）+ `src/engine/ui_canvas_bridge.cpp`（实现，编入静态库 target `mylib_engine`；**SDL2 门禁条件编译**）
> 职责：ui 画布承接通路（游戏引擎基建 r3）——引擎绘制经 ui 库自绘画布（canvas 控件，模式 A `set_paint`）承接、由 ui 提交直出；验收交付物 = 一个不断变换颜色的渐变色三角形。
> 交叉链接：[../README.md](../README.md)（engine 分支总览）、承接对象 `include/UI/Window/control/canvas.h`、宿主衔接 `core/context_host.md`（r2）、验收测试 `tests/engine/test_ui_canvas_bridge.cpp`

目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [概念模型](#3-概念模型)
4. [API 参考](#4-api-参考)
5. [行为详解（GL 渲染链路与 VAO/VBO 教训）](#5-行为详解gl-渲染链路与-vaovbo-教训)
6. [DX12 口径与定性更正](#6-dx12-口径与定性更正)
7. [测试清单与截图产物](#7-测试清单与截图产物)
8. [常见问题](#8-常见问题)

## 1. 模块定位

| 相邻模块 | 分工 | 与本模块的关系 |
|---|---|---|
| `UI/Window/control/canvas.h` | ui 自绘画布控件 | 承接载体：本桥给 canvas 装**模式 A `set_paint` 回调**，回调内立即经 rhi 画图并提交——引擎绘制由此「寄宿」在 ui 窗口里 |
| `UI/Window/adapter/*_window_adapter` | 窗口适配器（GL / DX12） | 创建窗口上下文与清屏色（`clear_color=(16,16,16,255)`）；`owns_window=false`（原生窗口归本桥 RAII） |
| `UI/Window/window_manager.h` | 窗口注册与事件泵 | `register_window` 接管适配器所有权；帧循环经 `process_events` / `update` |
| `rhi/sdl2/window.h` | 原生平台窗口 | `sdl2::window` RAII 持 SDL 窗口（含 `SDL_MAIN_HANDLED` 口径） |
| `rhi`（device / shader / pipeline / buffer / command） | 渲染抽象 | 三角形的着色器、管线、顶点缓冲、录制与提交全部走 rhi **公开虚接口**（GL/DX12 共用）；仅 DX12 渲染通道开合经 concrete 类型（照 `rhi_ui_renderer` 同款写法，不改任何接口） |
| `engine/core/context_host.h`（r2 宿主） | 上下文物理共享 | 同进程共存关系，见 §3.3：本桥上下文**不入宿主物理池**（ui 适配器直造，不经 `context_factory` 钩子） |

设计要点：

1. **模式 A 承接**。canvas 控件的绘制回调分模式 A（立即绘制）与批式；本桥用模式 A——回调内 `draw_triangle()` 直接 `begin → bind → draw(3) → end → submit_and_wait`，不向 ui 批次塞任何顶点。
2. **承接成立的关键**：ui 批恒空 ⇒ `end_frame` 早退、不清屏、不覆盖引擎绘制。场景内除本 canvas 外无其它控件、模式 A 又不产生 ui 顶点，因此 ui 侧没有可画内容，引擎画的三角形原样呈现到 present。
3. **PIMPL 轻头**。对外头只有 `mylib::result` + 标准库 + `rhi::context` 前置声明；SDL/GL/UI 重头**仅实现 TU（.cpp）引入** ⇒ 测试 TU 不含任何 SDL/GL/UI 头、保持普通 `int main`（不链 `SDL2main` 入口替换）。
4. **验收内容固定**：一个渐变色三角形（三顶点色相各差 120°），色相每帧 +18° 逐帧变色；背景恒 `(16,16,16)`（适配器清屏色，像素断言基线）。
5. **观测面** `canvasBridgeStats`：只记事实（帧数/提交数/错误数），不做断言；断言在测试侧。

## 2. 引入方式与依赖

```cpp
#include <engine/core/ui_canvas_bridge.h>
```

头文件内部相对引入：

```text
ui_canvas_bridge.h
├── ../../mylib/result.hpp → mylib::result（create / run_frames 返回）
├── <cstdint> / <memory> / <string> / <vector> → 基础类型与 PIMPL
└── namespace rhi { class context; } → 仅前置声明（native_context 返回）
```

实现 TU（`src/engine/ui_canvas_bridge.cpp`）才引入的重头：`UI/Window/{window_manager,window_context,scene,control/canvas,adapter/*}`、`rhi/sdl2/window.h`、`rhi/{device,resources,active_device}.h`、`rhi/opengl/gl_{context,device,pipeline}.h`（GLEW 经 rhi/opengl 头引入）、`rhi/directx12/dx12_{device,command,resources}.h`、`message/print.hpp`。

| 依赖 | 来源 | 用途 |
|---|---|---|
| `mylib::result` | 仓内 `include/mylib/result.hpp` | 操作类接口统一返回 |
| **SDL2（编译期门禁）** | 三方，`find_package(SDL2 QUIET)` | 桥接层头依赖（原生窗口）；`SDL2::SDL2` 缺失时 `ui_canvas_bridge.cpp` **不编入** `mylib_engine`（告警降级，r2 目标不受影响） |
| `mylib_ui_core` / `mylib_ui_sdl2` / `mylib_ui_rhi` | 仓内 CMake target | canvas 控件、window_manager、窗口适配器与 ui 渲染器 |
| `mylib_rhi`（+ 已构建后端） | 仓内 CMake target | 三角形管线资源与提交 |
| `mylib_message` | 仓内 CMake target | `_inf`/`_err`/`_log` 日志 |
| OpenGL + GLEW / D3D12 | 系统/三方（经 rhi 后端） | `MYLIB_RHI_HAS_OPENGL` / `MYLIB_RHI_HAS_DX12` 条件分支 |

链接目标：本桥编入 **`mylib_engine`**（`src/engine/CMakeLists.txt`：`mylib_add_library(NAME engine SOURCES ... DEPENDS rhi message)`）。SDL2 只做 **PRIVATE 头路径注入、不进链接接口**——避免把 SDL 拖进 coordinate/spike/host 等其它 engine 消费者；链接面全部由测试/调用方目标携带。

测试目标（`tests/engine/CMakeLists.txt`，r3 新增）门禁与配方：

```cmake
# 门禁：SDL2 + 三个 ui 后端目标 + OpenGL/GLEW 齐备，缺一则告警跳过配置
mylib_add_executable(NAME test_ui_canvas_bridge SOURCES test_ui_canvas_bridge.cpp
                     DEPENDS engine rhi debug_test message ui_core [rhi_opengl] [rhi_dx12])
target_link_libraries(test_ui_canvas_bridge PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_ui_sdl2>   # 整库链接保静态注册器不被剥除
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_ui_rhi>
    SDL2::SDL2 OpenGL::GL GLEW::GLEW
    $<IF:$<TARGET_EXISTS:SDL2_image::SDL2_image>,...,SDL2_image::SDL2_image-static>  # image/ttf 兼容式回退，口径同 tests/ui
    d3d12 dxgi dxguid)                             # WIN32
```

- exe 统一输出 `build/tests/<配置>/engine/`（`CMAKE_RUNTIME_OUTPUT_DIRECTORY`），与 r1/r2 目标一致。
- 本测试 TU 不含 SDL/GL/UI 头 ⇒ 普通 `int main`、不链 `SDL2main`；也不定义 `USE_GLFW`（TU 不含 `gl_context.h`，无口径分裂面）。

编译标准 C++20（仓库 `MYLIB_CXX_STANDARD`）。

## 3. 概念模型

### 3.1 帧时序（等价 `window_context::render` 的拆分版，插入截屏窗口）

```text
run_frames 每帧：
  window_manager::process_events → update(1/60)
  adapter->begin_frame()          // GL：make_current + 清屏 (16,16,16)
  scene.render(renderer)
      └── canvas 模式 A 回调 set_paint：
            draw_triangle()        // 录制三角形 + submit_and_wait（draw_count++/error_count++）
            capture_backbuffer()   // 【GL】仅首/末帧且 capture_dir 非空时 glReadPixels
                                   //   （此刻上下文 current、GL_BACK 未换、三角形已提交）
  adapter->end_frame()            // ui 批恒空 → 早退，不清屏、不覆盖引擎绘制
  adapter->render_ui()            // present + swap + done_current
  frame_count++
  dwell_ms>0 ? sleep(dwell_ms)    // 呈现驻留，画面保持可见供肉眼观察
```

截屏物理上执行在模式 A 回调尾（`scene.render` 内、三角形刚 submit 完）：此刻上下文 current、`GL_BACK` 未换，且 `end_frame` 因 ui 批恒空早退不覆盖 ⇒ **与「`end_frame` 之后、present 之前」截屏等价**（源码头注即按后一写法描述截屏窗口），拿到的就是即将上屏的内容。

### 3.2 承接成立的关键：ui 批恒空

| 条件 | 后果 |
|---|---|
| 模式 A 回调不向 ui 批次塞顶点 | ui 批无引擎内容（引擎内容已自行 submit） |
| 场景内除本 canvas 外无其它控件 | ui 批无其它来源 |
| ui 批恒空 | `end_frame` 早退、不清屏 ⇒ 引擎画的三角形不被覆盖，原样 present |

> 反过来说：若往场景里再加会产顶点的控件（label/button 等），`end_frame` 将正常清屏并绘制 ui——引擎绘制会被覆盖。本模块的承接契约建立在「场景只有一个 canvas」上。

### 3.3 与 r2 宿主（context_host）的衔接【如实记录】

- ui 窗口适配器**内部直造 rhi 上下文，不经 `context_factory` 钩子** ⇒ `contextHost::is_hosted(bridge.native_context()) == false`，「注入同一物理 device」的宿主红利**不适用于** ui 窗口上下文。这是**事实断言，不是缺陷**（测试用例①显式断言 false）。
- 实际关系 = **同进程共存**：宿主激活期创建本桥窗口上下文，`coexist_warning_count` 与 `gl_thread_violation_count` 均应为 0（窗口附着上下文 `m_owns_window=false`，不受「无窗口旧路径析构 `glfwTerminate` 连坐」约束）。
- 关窗（`shutdown`）后本桥上下文**不入宿主物理池**，`physical_count()` / `logical_count()` 归零。

### 3.4 PIMPL 隔离

```cpp
class uiCanvasBridge {
    struct impl;                        // 窗口/适配器/rhi 资源/截屏全状态封闭在 .cpp
    std::unique_ptr<impl> m_impl;
};
```

头文件不含 SDL/GL/UI 任何类型 ⇒ 使用方（测试）编译面干净；`uiCanvasBridge` 非拷贝，析构即 `shutdown()`。

## 4. API 参考

### 4.1 canvasBridgeStats（观测面）

命名 camelCase，对齐 engine 既有类型口径（`contextHost` 类同为 camelCase）。

| 字段 | 类型 | 语义 |
|---|---|---|
| `created` | `bool` | 窗口/画布链路是否建立（`create` 成功置 true，`shutdown` 复位） |
| `is_gl` | `bool` | true = OpenGL 路径；false = DX12 路径 |
| `width` / `height` | `int` | 画布（窗口内容）像素尺寸 |
| `frame_count` | `uint32_t` | 已完成的完整帧数（含 ui present） |
| `draw_count` | `uint32_t` | 三角形成功提交次数（`submit_and_wait()` 成功） |
| `error_count` | `uint32_t` | 绘制链路错误累计（submit 失败 / 回调内异常被捕获） |

### 4.2 create

```cpp
mylib::result<void> create(uint32_t width, uint32_t height, const std::string& backend);
// backend ∈ { "opengl", "dx12" }
```

处理流程（八步，任一步失败即 `shutdown()` 清理不留残骸）：

1. 重复创建 / 零尺寸 / 未知 backend 拒绝（见 §5.5）；
2. `sdl2::window` 原生窗口（RAII，适配器一律 `owns_window=false`）；
3. `create_opengl_adapter` / `create_dx12_adapter` → `adapter->initialize(cfg)`（清屏色 `(16,16,16,255)`；GL：上下文 make current 并保持；DX12：注入 active device）；
4. `window_manager::register_window`（wm 接管适配器所有权）；
5. scene 补尺寸 + `on_enter`（register_window 不做这两步）；
6. 挂 `canvas` 控件（`set_bounds` = 整窗）；
7. 取 rhi device：GL = 适配器 `gl_context->get_device()`（桥自建轻量 device）；DX12 = `rhi::get_active_device()`；
8. `init_rhi_resources()`（着色器 / render pass / pipeline layout / 图形管线 / 顶点缓冲 / GL 手工 VAO 属性 / 命令池与命令缓冲，跨帧一次建好）→ `set_paint` 装模式 A 回调。

失败信息按 message 分两类（**测试侧据此分流，见 §7**）：

| 类别 | 典型 message | 判定 |
|---|---|---|
| 环境类 | `适配器初始化失败（GL ICD / GPU 环境不可用...）`、含 `GL ICD` / `无 GPU` / `Failed to create OpenGL context` / `Failed to create SDL2 window`（sdl2 窗口 GL 上下文创建异常在此收敛为失败 result，**绝不外抛**） | 调用方可转 vacuous / 跳过 |
| 代码类 | `rhi 资源创建失败（详见日志）`、`canvas 控件挂载失败`、`DX12 active device 未注入`、`window_manager 注册失败` 等 | **判 FAIL，不得跳过掩盖** |

### 4.3 run_frames

```cpp
mylib::result<void> run_frames(uint32_t frame_count,
                               const std::string& capture_dir = {},
                               uint32_t dwell_ms = 0);
```

| 参数 | 说明 |
|---|---|
| `frame_count` | 帧数，必须非零 |
| `capture_dir` | GL 路径非空时：首/末帧各写一张 BMP（自动建目录）；重入时清空上次截屏痕迹（防旧帧冒充本次证据） |
| `dwell_ms` | 每帧 present 后驻留毫秒数（0 = 不驻留）。**拉长画面在屏可见时长，渲染本身不加速/减速** |

返回：成功 = 全部帧完成；失败 = 未 create 先调用 / `frame_count==0` / 窗口在事件泵中被关闭 / ui renderer 不可用 / 帧循环异常。DX12 路径错误计入 `stats().error_count` 且**不中断帧循环**。

### 4.4 shutdown / is_created / stats

```cpp
void shutdown();                               // 主动清理（幂等；析构亦调用）
bool is_created() const;
const canvasBridgeStats& stats() const;
```

`shutdown` 顺序（依赖方向逆序）：① GL 路径先 `make_current()` → 释放 rhi 资源（DX12 device 归适配器，须先于关窗）→ `done_current()`；② 经 `window_manager::close_window` 摘除；③ 适配器/画布指针置空、平台窗口析构、stats 复位。

### 4.5 截图像素访问（GL）

```cpp
const std::vector<uint8_t>& first_capture() const;   // 首帧 RGBA8（无截屏时为空）
const std::vector<uint8_t>& last_capture()  const;   // 末帧
int capture_width() const;  int capture_height() const;
```

数据口径：RGBA8、`glReadPixels` 原始序（**y=0 为画面底行**，与 GL framebuffer / NDC y 直接对应）；BMP 直用该序（24bpp 自下而上存储 ⇒ 文件正立）。

### 4.6 native_context

```cpp
const rhi::context* native_context() const;
```

本桥窗口的 rhi 上下文指针（宿主衔接判定 `contextHost::is_hosted` 用）。GL = 适配器 `gl_context`；DX12 / 未创建 = `nullptr`（宿主判定面当前仅覆盖 GL 上下文）。

## 5. 行为详解（GL 渲染链路与 VAO/VBO 教训）

### 5.1 GL 渲染链路

1. **着色器**（内嵌字符串，无外部资源）：GL 组合源码 `"#vertex\n" + vs + "\n#fragment\n" + fs`（每段自带 `#version 460 core`，经 `gl_shader::parse_shader_code` 按标记切分，同 `ui_main_shader.h` 口径）——顶点直通 `gl_Position`，颜色 varying 传递；DX12 为 VS/PS 独立 HLSL、入口 `main`、语义 `POSITION0/COLOR0`（同 ui 口径）。
2. **管线**（母本 `src/UI/rhi/rhi_ui_renderer.cpp::initialize_rhi_resources`）：RGBA8 render pass（`color_load_op=load`——三角形前的清屏由适配器负责）、`triangle_list`、`cull_mode=none`、深度关、alpha 混合开、viewport = 画布全尺寸；资源 create 时一次建好、跨帧复用。
3. **顶点**：`bridge_vertex { float x,y; float r,g,b,a; }`（stride 24 字节），三角形 NDC 基形 A`(0,0.70)` / B`(-0.68,-0.55)` / C`(0.68,-0.55)`；每帧 `upload_triangle()` 用 `hsv_pure_rgb(hue + 120°·i)` 填三顶点色，`map` 重传后 `hue += 18°`。
4. **录制提交**：`begin → set_viewport → bind_pipeline → [DX12: begin_ui_render_pass 带 clear] → bind_vertex_buffer → draw(3) → [DX12: end_ui_render_pass → PRESENT] → end → submit_and_wait`；成功 `draw_count++`，失败 `error_count++` 打 `_err`。

### 5.2 【教训】VAO 属性配置必须在 VBO 绑定之后

r3 质量门两轮的根因级缺陷：

- **错误写法**：先 `create_internal_vao()` + `add_vertex_attribute(...)`，后绑定顶点缓冲。
- **机理**：`glVertexAttribPointer` 在**调用时刻**捕获当前 `GL_ARRAY_BUFFER` 绑定并**固化进 VAO**——先配置属性会捕获到他方缓冲（或 0）。
- **症状**：`glDrawArrays` 读到垃圾数据 ⇒ 三角形**静默不上屏**，**GL 不报任何错误**，截图全是背景色。
- **正确顺序**（源码注释已钉，`init_rhi_resources` 步骤 5→6）：

```text
① create_buffer 建 vbuf → ② glBindBuffer(GL_ARRAY_BUFFER, vbuf) →
③ create_internal_vao + add_vertex_attribute（×2）→ ④ glBindBuffer(GL_ARRAY_BUFFER, 0)
```

> 排查口径：凡是「GL 无错但画面空」，优先核对属性指针调用时刻的 `GL_ARRAY_BUFFER` 绑定归属——这类错误编译期与 `glGetError` 都不可见，只有像素读回（`glReadPixels` 断言）能暴露。

同批质量门修复（同类「不掩盖、不留隐患」口径）：

| 项 | 内容 |
|---|---|
| 失败分类 | `create` 失败按 message 分环境类（转 vacuous）/ 代码类（判 FAIL），防跳过绿掩盖（§4.2） |
| DX12 submit 全败 | `error_count>0 && draw_count==0` ⇒ 留痕跳过 draw 断言（不判红），其余保持链路断言 |
| shutdown 上下文 | 释放 GL 对象前 `make_current()`、释放后 `done_current()`（同 `opengl_window_adapter::render_ui` 口径），避免无 current 上下文删 GL 对象 |
| 截屏开销 | `glReadPixels` 由每帧（91 帧 × 1.2MB）降为**仅首末帧**（中间帧读了也不落盘、无消费方） |
| 链接口径 | SDL2_image / SDL2_ttf 目标名兼容式回退，逐字对齐 `tests/ui` |
| 命名 | 观测面结构命名 camelCase（`canvasBridgeStats`） |

### 5.3 呈现参数（91 帧 × 60ms）

| 参数 | 值 | 依据 |
|---|---|---|
| 帧数 `k_frames` | **91** | 首帧 0 号 + 末帧 90 号 |
| 驻留 `k_dwell_ms` | **60 ms/帧** | 每帧 present 后 sleep |
| 合计在屏时长 | **≈ 5.5 秒** | 用户要求「太短看不清」，由原 8 帧无驻留加长 |
| 色相步长 `k_hue_step_deg` | 18°/帧 | 首末帧差 90×18° = 1620° ≡ 180°（相位相反、色差最大化）⇒ 加长后「首末同点异色」断言仍必然通过 |
| 呈现时长对齐 | GL② 与 DX12③ 同为 91×60ms | 用户要求两路对齐 |

驻留只影响「画面在屏上保持多久」，不改变渲染速率与断言阈值；`dwell_ms=0`（链路用例①、无驻留场景）不减速。

### 5.4 边界行为

| 输入/状态 | 实际行为 |
|---|---|
| 重复 `create` | `failure(unavailable, "桥已创建，请先 shutdown()")` |
| `width==0 \|\| height==0` | `failure(unavailable, "width/height 必须非零")` |
| 未知 `backend` 字符串 | `failure(unavailable, "未知 backend: ...")` |
| 本构建未含所请求后端 | `failure(unsupported, "本构建未含 OpenGL 后端"/"本构建未含 DX12 后端")` |
| `sdl2::window` 构造抛异常（GL 上下文失败） | create 内 catch 收敛为失败 result，**绝不外抛**，且已 `shutdown()` 清理 |
| `run_frames` 未 `create` 先调用 | `failure(not_initialized, "未 create() 先调用 run_frames()")` |
| `frame_count==0` | `failure(unavailable, "frame_count 必须非零")` |
| 帧循环中窗口被关闭 | `failure(unavailable, "窗口在事件泵中被关闭")` |
| 回调内绘制异常 | 捕获 → `error_count++` 打 `_err`，**不中断帧循环** |
| 未 `capture_dir` 或非首末帧 | 不做 `glReadPixels`（零开销） |
| `capture_dir` 为空 | 不建目录、不写 BMP；`first/last_capture()` 为空 |
| 析构 | 自动 `shutdown()`（幂等） |

## 6. DX12 口径与定性更正

### 6.1 本桥 DX12 路径口径

- **链路级**：`create("dx12")` 能建窗、能建管线，`run_frames` 能跑完（`frame_count` 必达）；每帧经 `begin_ui_render_pass`（带 clear `(16,16,16)`——ui 批恒空无其它清屏方）→ `draw(3)` → `end_ui_render_pass`（RENDER_TARGET → PRESENT）提交。
- **不改 rhi**：DX12 分支只调用既有接口与 concrete 类型（照 `rhi_ui_renderer::flush_batch_rhi` 同款），不为本桥改动任何 rhi 代码。
- 测试用例③**只验链路不验像素**：`error_count>0 && draw_count==0`（submit 全败）⇒ 留痕跳过 draw 断言不判红；创建/帧循环失败按 vacuous 跳过口径。

### 6.2 【定性更正 · 用户复核裁定，文档以本节为准】

> **更正**：此前测试与文档把 DX12「渲染内容不可见」判为【预存失败 / 历史遗留】。**经用户复核确认：系早期测试写法有误，DX12 管线实际正常（目测管线正常）。**
>
> 按用户裁定：
> 1. **不改代码**——测试中预存失败的留痕逻辑（`dx12_link_smoke_prefailure_not_pixel_verified` 的 vacuous/留痕跳过分支）与桥接头/实现里的【预存失败】注释**保持现状不改**；
> 2. 文档中的相关定性一律按本节更正：**DX12 曾被误判为预存失败（渲染不可见），后经用户复核确认为早期测试问题，DX12 管线实际正常；测试代码保留留痕口径不改。**
>
> 因此：引用测试用例名 `dx12_..._prefailure_not_pixel_verified` 或源码注释里的「预存失败」字样时，须理解为**历史留痕**，不代表当前对 DX12 管线的判断。

## 7. 测试清单与截图产物

### 7.1 目标与用例

| 目标（`tests/engine/`） | 用例数 | 覆盖 |
|---|---|---|
| `test_ui_canvas_bridge` | 3 | 见下表（r3 新增；门禁与链接配方见 §2） |

| 用例 | 覆盖点 |
|---|---|
| `ui_canvas_bridge.link_establishes_and_host_coexists` | ① 链路建立（`is_created` / `is_gl` / 640×480）+ **r2 宿主衔接如实断言**：宿主激活期建桥 → `is_hosted(native_context)==false`（ui 适配器直造、不经 `context_factory` 钩子——事实断言非缺陷）+ `coexist_warning_count==0` + `gl_thread_violation_count==0` + 2 帧提交（`frame_count==2`、`draw_count≥2`、`error_count==0`）+ 关窗后 `physical_count()==0` / `logical_count()==0`、deactivate 后共存计数仍 0 |
| `ui_canvas_bridge.gl_frames_draw_gradient_triangle_and_change_color` | ② GL 真验证：91 帧 `frame_count==91`/`draw_count==91`/`error_count==0`；`glReadPixels` 像素四断言——A 角落即背景（`color_dist<12`，反证采样可信）、B 顶点+质心非背景（`>30`）、C 三顶点互相异色（`>30`，渐变存在）、D 首末帧同点异色（`>40`，逐帧变色）；首/末帧 BMP 存在性断言 |
| `ui_canvas_bridge.dx12_link_smoke_prefailure_not_pixel_verified` | ③ DX12 链路冒烟（呈现时长对齐 GL 91×60ms）：能创建（`is_gl==false`）、`frame_count==91`；submit 分流留痕（§6.1）。**注：用例名中的 `prefailure` 为历史留痕，定性以 §6.2 更正为准** |

### 7.2 GL 像素断言实测值（质量门复核锚）

| 采样点（NDC） | 首帧实测 RGB | 说明 |
|---|---|---|
| 角落 `(-0.95,-0.95)` | ≈`(16,16,16)` | 背景（清屏色） |
| 近顶 A' `(0,0.3667)` | `(187,33,34)` | 红 |
| 近顶 B' `(-0.408,-0.3833)` | `(34,187,34)` | 绿 |
| 近顶 C' `(0.408,-0.3833)` | `(34,33,187)` | 蓝 |
| 质心 `(0,-0.1333)` | 渐变混合区 | 非背景 |
| A' 首→末帧色差 | **290.6** | 远超阈值 40 ⇒ 逐帧变色成立 |

采样点取「质心 → 顶点 60% 处」，受单顶点色主导（与 `src/engine/ui_canvas_bridge.cpp` 的 `k_tri` 对齐）。

### 7.3 截图产物

| 项 | 值 |
|---|---|
| 落盘目录 | `build/tests/engine/ui_canvas_bridge_shots/`（相对路径 `tests/engine/ui_canvas_bridge_shots`，cwd = build，与 `add_test(WORKING_DIRECTORY ${CMAKE_BINARY_DIR})` 一致） |
| 文件 | `bridge_first.bmp`（首帧）/ `bridge_last.bmp`（末帧），24bpp，自下而上存储 ⇒ 文件正立 |
| 入库 | `.gitignore` 已加 `tests/**/ui_canvas_bridge_shots/`，截图产物**不入库** |

### 7.4 验收口径

- ctest `tests/engine` **4/4 全过**（r3 时点）：`test_coordinate` 12 + `test_context_spike` 5 + `test_context_host` 9 + `test_ui_canvas_bridge` 3。**r4 后（2026-10-20）扩为 5/5**：+ `test_engine_runtime` 9（见 [../README.md §9](../README.md)）。
- 真空跑口径（同 `test_context_spike.cpp`）：环境不可用（无 GL ICD / 无 GPU / 宿主被 `MYLIB_RHI_CONTEXT_HOST=0` 回滚 / 未构建对应后端）⇒ 提前返回记「真空跑」，`main` 末尾打印自描述汇总行 `真空跑 N/3`——**N>0 ⇒ 对应 PASSED 不计覆盖**。
- 用例①须在 `contextHost::activate()` 成功后运行（失败典型 = 环境变量回滚）。

## 8. 常见问题

**三角形不上屏但 `glGetError` 全 0？** 先查 §5.2 的 VAO/VBO 顺序——`glVertexAttribPointer` 把调用时刻的 `GL_ARRAY_BUFFER` 固化进 VAO，属性配置早于 vbuf 绑定即捕获他方缓冲（或 0），`glDrawArrays` 读垃圾、静默无三角形。用 `glReadPixels` 读角落与顶点像素判定，别信无错。

**为什么 `is_hosted()` 是 false，是不是宿主没生效？** 不是缺陷。ui 窗口适配器内部直造上下文、不经 `context_factory` 钩子（§3.3），「同一物理 device」红利不适用；宿主激活期与本桥**共存**且共存/线程违规计数为 0 才是本用例的断言目标。

**create 返回失败，是环境问题还是代码问题？** 按 §4.2 的 message 分类：含 `GL ICD`/`无 GPU`/`适配器初始化失败`/`Failed to create OpenGL context`/`Failed to create SDL2 window` = 环境类（可转 vacuous）；`rhi 资源创建失败`/`canvas 控件挂载失败`/`DX12 active device 未注入` 等 = 代码类，必须判 FAIL 排查，不得跳过。

**屏幕上的三角形一闪而过，怎么让它停留？** `run_frames(n, dir, dwell_ms)` 传 `dwell_ms>0`（验收用 91 帧 × 60ms ≈ 5.5s）。驻留只延长 present 后的可见时长，不改渲染速率与断言阈值；想恢复原速传 0。

**截图在哪？为什么只有两张？** `build/tests/engine/ui_canvas_bridge_shots/bridge_{first,last}.bmp`。只读首末帧是刻意的（每帧 `glReadPixels` 1.2MB 且中间帧无消费方）；`capture_dir` 为空则完全不截屏。像素序 y=0 是画面**底**行。

**SDL2 没找到会怎样？** `find_package(SDL2 QUIET)` 未命中 `SDL2::SDL2` ⇒ `ui_canvas_bridge.cpp` 不编入 `mylib_engine`（CMake WARNING 降级），r1/r2 目标与其它 engine 消费者不受影响；`test_ui_canvas_bridge` 目标同样跳过配置。测试/使用方需自带 SDL2 + ui 后端链接面（§2 配方）。

**DX12 用例为什么不验像素？** 用例③是链路级冒烟（能创建、能提交、帧循环跑完）。**定性更正见 §6.2**：早期把 DX12「渲染内容不可见」记为预存失败系测试写法有误，用户复核确认 DX12 管线实际正常；按裁定不改测试代码，留痕口径保留——因此该用例的 vacuous/留痕分支是**历史留痕**，不是对 DX12 管线的当前判断。

**为什么回调里还要截屏，放 `end_frame` 后不行吗？** 两者语义等价（§3.1）：截屏物理上放在模式 A 回调尾——三角形刚 submit 完、上下文 current、`GL_BACK` 未换，而 `end_frame` 因 ui 批恒空早退不覆盖，所以读到的内容与「`end_frame` 之后、present 之前」截屏一致。关键是**必须在 swap 之前**，否则读到的是上一帧。
