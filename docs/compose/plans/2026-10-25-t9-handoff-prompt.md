# T9 接续提示词（DX12 深度 + PMX 贴图）

> 交出方：DSH 会话（2026-10-25 12:40）
> 计划文档：`docs/compose/plans/2026-10-24-t9-dx12-depth-pmx-texture.md`（含 D1–D23 决策与 §8 风险 12 条）
> 检查点：`{TEMP}/dsh-checkpoints/t9-dx12-depth-pmx-texture-r9.md`
> **接手前必读**：本文件 + 检查点 + 计划文档。**不要重新做方案探讨，直接实现。**

---

## 0. 一句话现状 + **未结的 bug（接手第一件事）**

T9 的**三项功能全部已实现且冒烟通过**（DX12 深度、PMX 贴图、鼠标/键盘操控、组平行排布）。

**唯一未结的问题**：
> **鼠标不动 ⇒ 不崩；鼠标事件一传入（哪怕是 motion）⇒ 立刻访问违例。GL 与 DX12 都有。**

已抓到的证据（VEH + `ep->ContextRecord` 精确栈，**注意早先的栈采集有 bug，已修正，见 §5.3**）：

```
#0-#5   GPP64.dll  (GamePP SDK 覆盖层)
#6-#13  ntdll.dll
#14     KERNELBASE.dll
#15     USER32.dll        ← 窗口消息
#16-#19 ntdll / win32u / USER32
```

- **栈上 0 帧属于本项目 exe**（实测 3320 帧中 0 帧）
- 指令地址 = `0x0` ⇒ 调用了空函数指针
- 同时进程 stderr 持续刷 `GAMEPP-IPC-OVERLAY` / `CreateSemaphore[5]` / `cc_acc acquire failed`
  ⇒ **GamePP 覆盖层确实仍注入本进程**

**⚠️ 但这不能直接结案**——因为「鼠标一动就崩」这个触发条件太干净了，
而 GPP64 是在 **USER32 窗口消息路径**上被 hook 的，鼠标移动正是走这条路。
两种解释都还成立，**必须由接手人做 §5.5 的判决实验**：
(a) 覆盖层自己 hook 崩了（与本项目无关）；
(b) 覆盖层回调进了本项目（`win::g_event_manager` / SDL 事件分发），而本项目某个状态有问题。
**§5.5 列了三个能一刀切开的实验**；§5.4 末尾列了最可疑的排查点（`win::g_event_manager`）。

另有一类**「进程退出期静态析构」崩溃**，按父会话口径属**历史良性 bug**，本轮不修。


---

## 1. 已裁决（父会话确认，**不得改判**）

| # | 裁决 |
|---|---|
| E1 | DX12 深度属 rhi 增强 → 深度资源归 `dx12_context` 持有（与 GL「默认帧缓冲自带深度」对称） |
| E2 | PMX 贴图 → 路径解析 + 图像解码归 engine 的 pmx 加载器；example 只负责上传/绑定/采样。**允许改 engine 模型层** |
| E3 | 贴图粒度 = 仅主贴图 `texture_index` + alpha cutoff。排除 sphere(sph/spa)、toon、mipmap、DX12 半透明 blend、glTF 贴图 |
| E4 | 允许冒烟测试：`模型预览.exe --list / --smoke <路径> <auto\|dx12\|gl>`；**禁止**跑 ctest 全量与其它 example |
| E5 | 不新建 `docs/开发手册/rhi/` |
| E6 | example 新增鼠标操控：左键拖动 = 偏航/俯仰旋转，滚轮 = 缩放。归 example 层，不改 rhi/engine |
| E7 | PMX 目录组的多个模型**横向一字排开**。归 example 层，`pmxGroupModel::members()` 已够用，engine 不改 |

---

## 2. 硬约束

- `include/rhi/resources.h`、`device.h`、`types.h` **零改动**
- `begin_ui_render_pass` 新形参**必须带默认值**；`src/engine/ui_canvas_bridge.cpp:433`、
  `src/ui_rhi/rhi_ui_renderer.cpp:1750` **零改动**
- engine 模型层**零 rhi 依赖**；`pmx_texture.cpp` 只 include file / stb / STL
- 禁止新增 mylib_CV 依赖；stb 必须 `STB_IMAGE_STATIC` 隔离
- 深度资源只由 `dx12_context` 持有，example **不 new/delete 任何 ID3D12Resource**
- fixture 只读；`tests/**` 零改动；`examples/云杼/` 下四份初稿零改动
- **串行构建**（MSVC 并行易爆内存）；**git 零写操作**（提交归收尾批次）
- 只允许运行 `模型预览.exe` 的 `--list` / `--smoke`；禁止 ctest 全量、禁止其它 example、禁止长时交互 UI
- 操控归 example：不改 `rhi/window/event.h`、`sdl2/event.h`
- 不引入 MVP uniform（走 CPU 侧重算）
- 组排布归 example：不改 `engine/asset/model/**` 组语义

---

## 3. 已完成的代码改动（8 改 1 新）

### 3.1 rhi 深度（`include/rhi/directx12/`）

**`dx12_context.h`**
- 新增成员：`m_depth_stencil` / `m_depth_state` / `m_depth_width` / `m_depth_height` / `m_depth_descriptor_size`
- `create_backbuffer_depth(UINT w, UINT h)`（私有）：`DXGI_FORMAT_D32_FLOAT` +
  `D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL`，初态 `COMMON`，DSV 写入 **`m_dsv_heap` 的唯一槽位**
  （`m_dsv_heap` 是既有堆，`NumDescriptors = 1`；**未新建堆**）
- `ensure_backbuffer_depth()`（幂等；尺寸变化时重建）、`get_backbuffer_depth()` /
  `get_backbuffer_depth_dsv()` / `get_backbuffer_depth_state()` / `set_backbuffer_depth_state()` /
  `has_backbuffer_depth()`
- `create_render_targets()` 末尾调 `ensure_backbuffer_depth()`（⇒ resize 自动跟随尺寸）
- `shutdown()` 内 `m_depth_stencil.Reset()` + 状态/尺寸复位

**`dx12_command.h`**
- `begin_ui_render_pass(backbuffer, rtv, clear_color[4], bool use_depth = false)` —— **新形参带默认值**
- `use_depth` 分支：ensure → 按跟踪状态做**一次** COMMON→DEPTH_WRITE 转换 → `ClearDepthStencilView(1.0f, 0)` →
  `set_render_targets(1, &rtv, FALSE, &dsv)`
- `end_ui_render_pass`：额外加了解绑 DSV 的逻辑（**此改动尚未验证是否必要，见 §5 待办**）
- `present()`（在 `dx12_context.h`）：加注释说明深度跨帧保持 DEPTH_WRITE、**不重置深度状态**

**`dx12_device.h`**：透传 `enable_backbuffer_depth()` / `get_back_buffer_dsv()` / `has_back_buffer_depth()`

### 3.2 engine 贴图

**`include/engine/asset/model/pmx_model.h`**
- 新增 `struct pmxImage { uint32_t width, height; std::vector<uint8_t> rgba8; }`（**top-first，不翻转**）
- `mylib::result<std::string> resolve_pmx_texture_path(const pmxDocument&, const std::string& model_path, int32_t index)`
- `mylib::result<pmxImage> load_pmx_texture(const pmxDocument&, const std::string& model_path, int32_t index)`
- `pmxModel::texture_base_dir()` 声明（纯路径运算，无 IO）

**`src/engine/asset/model/pmx_texture.cpp`（新文件）**
- `#define STB_IMAGE_STATIC` + `#define STB_IMAGE_IMPLEMENTATION` + `#include "stb_image.h"`
- 只 include `engine/asset/model/pmx_model.h` + `file/file.hpp` + STL（**零 rhi、零 message**）
- `to_fs_path` / `is_valid_utf8` / `normalize_separators`（`\`→`/`）/ `parent_dir_of` / `join_base`（绝对路径原样返回）
- **禁 `stbi_load(filename)`**（内部 fopen，中文路径必挂）⇒ 必须 `file::read_bytes` + `stbi_load_from_memory`
- 错误映射：越界/空路径/非 UTF-8 = `invalid_argument`；读取失败 = `io_error`；解码失败/空文件 = `parse_error`；**不抛异常**

**`src/engine/asset/model/pmx_model.cpp`**：`texture_base_dir()` 实现（找最后一个 `/` 或 `\`）
**`src/engine/CMakeLists.txt`**：源列表 +`asset/model/pmx_texture.cpp`（DEPENDS 不变）

### 3.3 example 消费（`examples/云杼/模型预览/`）

**`preview_app.cpp`**
1. **z 口径修复**（D13）：HLSL VS 输出 `float4(pos.xy, pos.z*0.5+0.5, 1.0)`；**GLSL 不动**
   （D3D12 裁剪空间 z∈[0,w]，NDC z∈[-1,1] ⇒ 须 z*0.5+0.5）
2. **DX12 开深度**：`depth_test/write = true`（两后端对称）、`depth_attachment_format = d32_float`、
   `begin_ui_render_pass(..., true)`
3. **贴图**：engine 解码 → `create_texture` + `upload_data` → 逐 draw `bind_graphics_texture(0, tex)`；
   槽 0 = 1×1 白纹理（无贴图材质回退，D15）；DX12 一次性 COMMON→SHADER_RESOURCE；
   着色器传 UV + 采样 + `diffuse` 乘算 + `if (albedo.a < 0.5) discard;`（D16）
4. **操控**（E6/D18）：`cam_state{yaw,pitch,zoom}`（初值 yaw=36°、pitch=-24°、zoom=1.0）；
   左键拖动旋转、滚轮缩放（`zoom *= pow(0.9, wheel_y)`）、←→↑↓ 每帧固定步长；
   pitch 钳 [-85°,85°]、zoom 钳 [0.25,4.0]、yaw 按 2π 归一；**CPU 侧重算顶点**（不引入 MVP uniform）
5. **组平行排布**（E7/D22）：组内各成员独立居中 + 独立归一 + X 偏移；
   `total_w = Σw_i + gap*(n-1)`，`gap = 0.08`；Y/Z 对齐 0；组缩放 `g = 0.82/(total_w/2)`
   （折进布局而非塞进 zoom，避免受 zoom 下限钳位）

**`mesh_converter.h/.cpp`**
- 新增 `struct pmx_material_binding { int32_t material_index; int32_t texture_index; std::string texture_path; std::array<float,4> diffuse; }`
- 新增 `std::vector<pmx_material_binding> build_pmx_material_bindings(const pmxDocument&, const std::string& model_path)`
- **既有四入口签名未动**

---

## 4. 已修的两个真 bug（**不要回退**）

### B1（已修）GL 上下文时序 ⇒ 拖动后崩溃
`vbuf->map()`（内部 `glMapBuffer`）原先在 `adapter->begin_frame()` **之前**；
但 `begin_frame` 才 `make_current()`，且 `render_ui()` 末尾 `done_current()` ⇒ 帧间上下文非当前。
**修法**：把顶点重写移到 `begin_frame()` **之后**。**用户已确认「鼠标移动没问题了」。**

### B2（已修）`rc != 0` 时帧循环仍执行
着色器/管线/贴图创建失败时 `rc = 6`，帧循环仍进 `cmd->begin()`（`cmd` 为 nullptr）⇒ 空指针。
**修法**：帧循环条件改为 `while (!quit && rc == 0)`。

---

## 5. ⬅ 未解决的核心问题：间歇性 0xC0000005

### 5.1 现象（用户第一手观察，最权威）

> **鼠标不动 ⇒ 程序不崩；鼠标事件一旦传入 ⇒ 立刻访问违例。GL 与 DX12 都有。**
> 滚轮、拖动窗口时 stderr 刷 `GAMEPP-IPC-OVERLAY` 一堆错误。

### 5.2 量化观测
- `--list`（**不建窗口**）15/15 干净 ⇒ 只在**建窗口**的路径出现
- 未改动的 `灵枢\ling_shu.exe`（10/22 旧构建）8/8 稳定
- GL 约 2/12、DX12 约 7–12/20；**用 `T9_NO_DEPTH=1` 关掉深度后反而 7/10 更差** ⇒ **与深度链路无关**
- 注入合成鼠标事件（`T9_SIMULATE_INPUT=1`）能脚本化复现 ⇒ 可自动化定位

### 5.3 已抓到的证据（**注意：早先的栈采集有 bug，已修正**）

> ⚠️ **重要更正**：早先抓到的「`模型预览.exe +0xaf88d`」是**假象**——
> VEH 里用了 `RtlCaptureContext()`（抓的是 VEH 自己的上下文，不是异常点上下文）⇒ 栈完全失真。
> **必须用 `ep->ContextRecord`**。修正后重抓，结论反转。

修正后的实际栈（`T9_DIAG=1` + `T9_SIMULATE_INPUT=1`，DX12，第 4 次运行复现）：

```
[T9_VEH] 访问违例: 故障地址=0000000000000000 指令地址=0000000000000000 读=1 写=0
[T9_STACK] #0 00007FFDB4E5E956 [GPP64.dll +0x9e956]
[T9_STACK] #1 00007FFDB4DC5EBF [GPP64.dll +0x5ebf]
[T9_STACK] #2 00007FFDB4E30CFA [GPP64.dll +0x70cfa]
[T9_STACK] #3 00007FFDB4E2B8E4 [GPP64.dll +0x6b8e4]
[T9_STACK] #4 00007FFDB4E2BBCB [GPP64.dll +0x6bbcb]
[T9_STACK] #5 00007FFDB4E750BB [GPP64.dll +0xb50bb]
[T9_STACK] #6 00007FFE42AFEADA [ntdll.dll +0x11eada]
...
[T9_STACK] #14 00007FFE4005124F [KERNELBASE.dll +0x2124f]
[T9_STACK] #15 00007FFE409A7FAD [USER32.dll +0x27fad]
[T9_STACK] #16-#19 [ntdll / win32u / USER32]   ← 窗口消息分发
```

### 5.4 **已证明** vs **未证明**（接手人请特别注意这条分界）

| | 内容 |
|---|---|
| ✅ **已证明** | ① 故障指令地址 = `0x0`（调用了空函数指针）；② **栈上 0 帧属于本项目 exe**（实测 3320 帧里 0 帧）；③ 崩溃点在 **USER32 窗口消息路径**上（`#14–#19`）；④ 崩溃**由鼠标事件触发**（与 §5.1 一致）；⑤ `GPP64.dll` 仍被注入且持续报错；⑥ 与深度链路无关（关深度更糟）；⑦ 崩溃**在 `run()` 内部**（`T9_STAGE` 未打印 `after release(model)`）。 |
| ❌ **未证明** | **「GPP64.dll 是唯一责任方」这个结论并不成立**。GPP64 是在 USER32 消息路径上被 hook 的覆盖层，鼠标移动正好走这条路。栈上无本项目帧**只说明本项目代码不在崩溃当刻的调用链上**，不能排除「覆盖层回调进了本项目的代码路径 / 本项目状态被覆盖层搞坏」。**两种解释都还成立，必须做 §5.5 的判决实验。** |

**重点排查方向（覆盖层回调进本项目的路径）**：

1. **`win::g_event_manager`（进程级全局单例）—— 最可疑**
   - 定义：`src/rhi/event_manager.cpp:8`（`event_manager& g_event_manager = event_manager::get_instance();`）
   - 每次鼠标事件都会走 `include/rhi/window/event_manager.h:64` `dispatch_event`：
     遍历 `m_listeners`（按 event_type 索引）→ `listener.callback(event)`
     再遍历 `m_event_objects` → `obj->on_event(event)`
   - **它是全局的，生命周期覆盖整个进程**。若 UI 层注册了监听器/事件对象，
     而这些对象持有**已随 `adapter->shutdown()` 销毁的 RHI 资源**（device / texture / font），
     则**鼠标事件一到就踩空** ⇒ 症状正好是「鼠标一动就崩」。
   - 排查手法：在 `include/rhi/window/event_manager.h:64` `dispatch_event` 入口加一行
     打印 `m_listeners.size()` / `m_event_objects.size()`，看崩溃时是否非空；
     再逐个 disable 验证。
2. **SDL2 dispatcher 回调（本项目 example 侧注册）**
   - `include/rhi/sdl2/event.h:228`：`dispatch(mouse_motion_event)` 先走 dispatcher 回调，
     再 `g_event_manager.dispatch_event(...)`。
   - 本项目 example 在 `run()` 里注册了 `on_mouse_motion` / `on_mouse_wheel` /
     `on_mouse_button_down` / `on_mouse_button_up` / `on_key_down` / `on_key_up`，
     捕获了 `run()` 栈上的引用（`cam` / `dragging` / `cam_dirty` / `quit` / `key_*`）。
   - dispatcher 挂在 `platform`（SDL2 window）上，而 `platform.reset()` 在 `run()` **内部**，
     正常情况下先于回调失效 ⇒ 理论安全。**但若某条路径让 dispatcher 活过了 `run()`，
     这些引用即悬垂。**
   - 排查手法：临时**不注册** `on_mouse_motion` 等鼠标回调，看是否还崩 ⇒ 分离
     「dispatcher 回调」与「g_event_manager 监听器」两条路径。
3. **`mouse_button` 枚举**已核对无误（`include/rhi/window/event.h:65`：`left=1`，
   与 `SDL_BUTTON_LEFT=1` 一致），可排除。

### 5.5 判决实验（**按顺序做，第一个就能定性**）

1. **完全停用 GamePP**：`GamePP.exe`（PID 38084）仍在跑，`GPP64.dll`（SDK 1.2.1615.625）仍在磁盘。
   **完全退出该进程 / 卸载 SDK**（不是只关游戏内 hook）后，用 `T9_DIAG=1` 复测。
   - 崩 ⇒ **确认是覆盖层**，本项目不改代码，只需在验收报告里如实记录环境因素。
   - 不崩 ⇒ **是本项目的 bug**，继续第 2 步。
2. **关掉 `g_event_manager` 路径**：临时在 example 里注释掉 `include/rhi/sdl2/event.h:229` 那行
   `win::g_event_manager.dispatch_event(mouse_motion_event)`（**只改 example 侧不可行——
   它在 rhi 头文件里**；可改为在 `run()` 里**不注册** `on_mouse_motion` 等回调，
   看是否还崩 ⇒ 分离「dispatcher 回调」与「g_event_manager 监听器」两条路径）。
3. **用 T8 版二进制对照**：把 `HEAD:examples/云杼/模型预览/preview_app.cpp`（T8 版，
   **无 textures / 无深度 / 无操控**）单独编译成 exe，对比鼠标事件下的崩溃率。
   - T8 版也崩 ⇒ 既有缺陷（UI 核心层），不属 T9 范围。
   - T8 版不崩 ⇒ T9 引入，重点查 example 侧注册的回调捕获了哪些悬垂引用。

### 5.6 关于「退出期崩溃」的一手观测（**属历史良性 bug，不在本轮范围**）
用 `T9_STAGE` 标记确认过：有一类崩溃全部标记都打印完（`after release(model)` 出现）
⇒ **`run()` 正常返回，崩在进程退出期**。
嫌疑名单（UI 核心层的**函数内 static**，本轮**未改动**）：
`include/UI/Window/core/font_manager.h:17`（持有 `ui_font`，其 `device_` 指向已销毁的 device）、
`include/UI/Window/theme.h:273`、`src/ui_core/window_manager.cpp:25`、
`src/ui_core/declarative/theme_resolver.cpp:170`、`include/UI/Window/backend/backend_registry.h:21`、
`src/ui_rhi/rhi_backend_register.cpp:37`。


### 5.7 环境陷阱（会浪费很多时间，务必知道）
- 崩溃后残留的 `模型预览` 进程**杀不掉**（`拒绝访问`）⇒ 累积到 20+ 个，
  各自持有 SDL 窗口 / D3D 设备，**并锁住 `模型预览.exe`** ⇒ 下次链接报
  `LNK1104: 无法打开文件 ... 模型预览.exe`。
  - 规避：`[System.IO.File]::Move(exe, "oldN.exe")` 之后再 build（改名可以，删除不行）
  - 残留 exe 需**用户手动删**（或重启）
- `build/` 目录若缺 Low 完整性标签 ⇒ CMake configure 会失败
  （`icacls "build" /setintegritylevel "(OI)(CI)L" /T /C`）
- **不要短时间批量启动程序**（用户明确反馈过：会卡死、污染环境、干扰复现）
- 中文路径：所有路径参数要走 UTF-8 中转（`std::u8string`），不能用窄 `argv`

---

## 6. 验收判据

### 6.1 静态 6 项
1. `include/rhi/resources.h`、`device.h`、`types.h` **零 hunk**
2. `src/engine/ui_canvas_bridge.cpp:433`、`src/ui_rhi/rhi_ui_renderer.cpp:1750` **零 hunk**
3. `grep -r "rhi/" src/engine/asset/model/` **无匹配**
4. `STB_IMAGE_IMPLEMENTATION` 展开点**仍为 2 处**
   （既有 2 处：`src/CV/io/stb_image.cpp`、`src/ui_rhi/stb_impl.cpp`；本轮新增的 `pmx_texture.cpp`
   需在**统计口径上说明**——见 §7 待办）
5. `include/rhi/window/event.h`、`include/rhi/sdl2/event.h` **零 hunk**
6. `src/engine/CMakeLists.txt` 之外无 mylib_CV 依赖引入

### 6.2 静态表 2 项
7. 材质→纹理→路径映射表
8. fixture 全量 `textures[i]` 路径解析结果表

**已实测数据（可直接用）**：
- `茜特拉莉_夏日.pmx`：**材质 24 / 纹理表 11**，纹理表 = `tex\颜.png`, `skin.bmp`, `hair.bmp`,
  `tex\髮.png`, `tex\目1.png`, `tex\目2.png`, `toon_defo.bmp`, `tex\肌.png`, `tex\体.png`,
  `tex\sp.png`, `spa\hair_s.bmp`；全部解析到 `tests/engine/res/models/茜特拉莉_夏日/` 下
- `【芙宁娜】.pmx`：**材质 32 / 纹理表 10**
- **注意**：计划里预估的「24 材质 / 11 纹理」**只对上了纹理表数（11）**，
  材质数 24 是对的但**贴图张数 24 ≠ 纹理表 11** ⇒ 冒烟日志里的「贴图就绪 24 张」是
  **按材质槽展开的贴图数**（多个材质共用同一 texture_index ⇒ 重复上传），
  需在手册里写清这个口径（或者改成按 texture_index 去重）。

### 6.3 冒烟 8 条（**退出码 0 + 日志无 `_err`**）
```powershell
$exe = "build/bin/Release/云杼/模型预览.exe"
$res = "build/bin/Release/云杼/res/models"     # 或 tests/engine/res/models
& $exe --list
& $exe --smoke "$res/cube.obj" gl
& $exe --smoke "$res/cube.obj" dx12
& $exe --smoke "$res/茜特拉莉_夏日/茜特拉莉_夏日.pmx" gl
& $exe --smoke "$res/茜特拉莉_夏日/茜特拉莉_夏日.pmx" dx12
& $exe --smoke "$res/芙宁娜/【芙宁娜】.pmx" gl
& $exe --smoke "$res/芙宁娜/【芙宁娜】.pmx" dx12
& $exe --smoke "$res/茜特拉莉_夏日" gl        # 目录组
& $exe --smoke "$res/茜特拉莉_夏日" dx12
```
退出码语义：2=后端映射错、3=后端不可用、4=acquire 失败、5=无网格、6=rhi 资源/管线失败、7=显示段异常。

**已实测全部 exit 0**（含 24 / 32 / 31 张贴图加载、组排布 `total_w=6.473 gap=0.08 组缩放=0.253`）。
**GL 末帧 BMP 必须打开看图复核**：`%TEMP%\model_preview_gl_last.bmp`
（本轮已复核：贴图上屏、朝向正确、**未上下颠倒**；首版偏暗，基色已从 `0.55/0.72/0.95`
调为 `0.85/0.90/1.0`、shade 从 `[0.15,0.87]` 调为 `[0.30,1.00]`）。

---

## 7. 待办清单（按优先级）

| # | 事项 | 说明 |
|---|---|---|
| **1** | **定性与修掉「鼠标一动就崩」** | 走 §5.5 的三个判决实验（顺序执行）。这是**接手第一件事**。 |
| 2 | t4 收口表落盘 | 材质→纹理→路径映射表 + fixture 全量路径解析表（数据见 §6.2） |
| 3 | `docs/开发手册/engine/asset/model/pmx_model.md` | 加贴图章节；**改写 §7 既有契约**：原「本层不拼接不校验，消费方自行解析」→ 改为「engine 提供解析/解码入口，消费方只上传」 |
| 4 | `docs/开发手册/examples/云杼/模型预览.md` | 改写 §6 边界 1 与 4；加贴图链路（含「GL/DX12 UV 同向、零翻转」口径）、操控章节、组排布章节 |
| 5 | `include/rhi/directx12/README.md` + `docs/rhi_dev_log.md` | 加深度小节 + T9 记录段 |
| 6 | 质量轮 q9 | 只读独立验收子代理 |
| 7 | 清理 | `build\bin\Release\云杼\` 下的 `old1..old12.exe`、`stale_preview_old.exe`（被崩溃残留进程锁住，需用户手动删） |
| 8 | 收尾提交 | 当前 **git index 写入被拒**（`Unable to create '.git/index.lock': Permission denied`）⇒ 需用户处理权限后再提交 |

---

## 8. 诊断开关（已内建，默认全关）

| 环境变量 | 作用 |
|---|---|
| `T9_DIAG=1` | 装 VEH（打印故障地址/指令地址/**符号化栈**）+ 打印释放阶段标记 `[T9_STAGE]` |
| `T9_SIMULATE_INPUT=1` | 自动合成鼠标移动/左键拖动/滚轮事件（脚本化复现操控路径） |
| `T9_NO_DEPTH=1` | 关掉 DX12 深度（隔离深度链路是否为崩溃源） |

默认全关 ⇒ 正常出图**无任何额外输出**（已验证：`T9_lines=0`）。

> **VEH 实现注意**（别再踩坑）：栈回溯**必须用 `ep->ContextRecord`**（异常点上下文）。
> 用 `RtlCaptureContext()` 抓的是 VEH 自己的上下文 ⇒ 栈完全失真，会得出**相反**的结论。

---

## 8b. 交接时的代码状态（**接手前请确认**）

### 8b.1 已加入的**临时诊断代码**（在 `examples/云杼/模型预览/preview_app.cpp`）
- VEH 处理器 + `StackWalk64`/`SymFromAddr` 符号化（`#include <dbghelp.h>`）
- `[T9_STAGE]` 释放阶段标记（`reset cmd` / `reset textures` / `adapter->shutdown` / `run() done` /
  `after release(model)`）
- `T9_SIMULATE_INPUT` 合成鼠标事件（`SDL_PushEvent`）
- `T9_NO_DEPTH` 开关

**处置建议**：这些都受 `T9_DIAG` / `T9_SIMULATE_INPUT` / `T9_NO_DEPTH` 三个环境变量门控，
默认不生效 ⇒ **可以保留**（对定位 §5 的 bug 有用），但**收尾提交前建议移除或加注释说明是临时件**。
（`dbghelp.h` 引入 + `SymInitialize` 有一定开销，只在 `T9_DIAG=1` 时才走。）

### 8b.2 **一处未验证的改动**（⚠️ 接手人请复核）
`include/rhi/directx12/dx12_command.h` 的 `end_ui_render_pass()` 里加了
「回缓冲转 PRESENT 前解绑 DSV」的逻辑：

```cpp
if (m_context && m_context->has_backbuffer_depth() &&
    m_context->get_backbuffer_depth_state() == D3D12_RESOURCE_STATE_DEPTH_WRITE) {
    D3D12_CPU_DESCRIPTOR_HANDLE rtv = m_context->get_current_rtv_handle();
    set_render_targets(1, &rtv, FALSE, nullptr);
}
```

**加它的理由**：D3D12 规定回缓冲转 PRESENT 时 OM 上不应仍绑着 DSV。
**但实测无深度时崩溃率反而更高（7/10 vs 2/10）** ⇒ 这段**既没被证实有用，也没被证实有害**。
接手人请**保留或回退均可，但需自己判断**（回退 = 删掉这段 if 即可）。

### 8b.3 其它已就位但未在手册中记录的细节
- `include/rhi/directx12/dx12_context.h` 的 `present()` 里加了注释，说明
  「深度跨帧保持 DEPTH_WRITE、每帧只清不重建、present 时不重置深度状态」
  （重置会导致下一帧重复发起 COMMON→DEPTH_WRITE 转换 = 非法屏障）。
- `examples/云杼/模型预览/preview_app.cpp` 的帧循环条件是 `while (!quit && rc == 0)`（B2 修复，**勿回退**）。
- 顶点重写必须在 `adapter->begin_frame()` **之后**（B1 修复，**勿回退**）。

---

## 9. 已知的「计划 vs 实际」偏差（写手册时要如实标注）

1. 计划 §八 风险 1 写「DX12 恒置 `m_enable_debug_layer = true`」⇒ **实际是 `#ifdef _DEBUG` 包裹**，
   Release 下不开 debug layer。
2. 计划预估「24 材质 / 11 纹理」⇒ 纹理表确为 11，但**贴图上传张数 24**（按材质槽展开、含重复）。
3. `enable_depth_test` 配置项在 **DX12 适配器是空转**（`dx12_window_adapter.h:40` 存了 `m_config` 后无引用）
   ⇒ 本轮不修适配器，example 直接走 rhi 命令侧；手册需如实标注该配置项对 DX12 无效。
4. 深度资源状态**跨帧保持 DEPTH_WRITE**（每帧只清不重建）⇒ 手工核对过 D3D12 允许，
   但 §5.6 第 1 步若发现栈在 `ClearDepthStencilView` 附近，需回看这里。
