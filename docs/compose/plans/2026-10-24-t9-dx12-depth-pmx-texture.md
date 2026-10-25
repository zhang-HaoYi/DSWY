# T9：DX12 深度设置（归 rhi）+ PMX 贴图补全（归 engine 加载器）设计计划

> **For agentic workers:** 本计划是 T9 的实现定稿依据（2026-10-24 用户画像确认 + 只读调研后落盘）。
> 事实来源优先级：**代码亲读 >** **`docs/开发手册/engine/**`（必读，权威口径）>** **`docs/开发手册/examples/云杼/模型预览.md`**；
> `examples/云杼/` 下四份初稿（开发方向/实施计划/引擎架构设计/云杼引擎开发文档）**无参考价值，不作依据**；
> `docs/开发手册/rhi/` **不存在**（已核实），rhi 无手册，只能读 `include/rhi/**` 源码。
> 实现用 checkbox（`- [ ]`）跟踪；发现与用户画像冲突时停下询问，不得擅自改判。

**Goal:** 四件事——① DX12 直绘获得真深度遮挡，且深度资源**归 rhi 的 DX12 上下文/交换链持有**（与 GL「帧缓冲自带深度」对称）；② PMX 主贴图真正上屏，**路径解析与图像解码归 engine 的 pmx 加载器**，example 只负责上传、绑定与采样；③ **example 新增鼠标 ：鼠标左键拖动改变模型朝向（模型绕坐标轴轴旋转）滚轮缩放**；④ **PMX 目录组的多个模型平行排布**（横向一字排开），不再全部堆在原点互相穿插。

**范围:** `include/rhi/directx12/**`（深度）、`include/engine/asset/model/**` + `src/engine/asset/model/**` + `src/engine/CMakeLists.txt`（贴图）、`examples/云杼/模型预览/**`（消费 + ③④ 操控与组排布）、两份手册（engine pmx\_model + examples 模型预览）、rhi 侧 README/dev\_log。**不触碰**：`include/rhi/resources.h` 抽象面、`include/rhi/device.h`、`include/rhi/types.h`、`engine/core/**`、`engine/ecs/**`、AI/**、file/**、tests/\*\*（fixture 只读）、`examples/云杼/` 下四份初稿。

**Tech Stack:** C++20、`include/rhi/directx12`（DX12 concrete 路径）、`engine::asset`（PMX 解析 + 新增解码 TU）、stb\_image（`STB_IMAGE_STATIC` 隔离）、SDL2 窗口栈、CMake 串行构建。

***

## 1. 已裁决的画像分叉（2026-10-24 用户确认，不得改判）

| #  | 分叉                     | 裁决                                                                                                                                   |
| -- | ---------------------- | ------------------------------------------------------------------------------------------------------------------------------------ |
| E1 | DX12 深度的归属             | **属于 rhi 增强，归进 rhi**；形态 = **深度资源归 DX12 上下文/交换链持有**（与 GL 对称：GL 的深度由默认帧缓冲隐式持有，调用方从不管资源）                                                |
| E2 | PMX 贴图的分层              | **放 engine 的 pmx 加载器**：路径解析 + 图像解码 + 材质→纹理映射归 engine；example 只消费（上传/绑定/采样）。**允许改 engine 模型层**（突破 T8「模型层零改动」约束，用户已授权）                 |
| E3 | 贴图粒度                   | **仅主贴图（`texture_index`）+ alpha cutoff**。**排除** sphere（sph/spa）、toon、mipmap、DX12 半透明 blend、glTF 贴图                                    |
| E4 | 验证口径                   | **允许冒烟测试**（用户 2026-10-24 更正：模型预览**支持**命令行 `--list` / `--smoke`；先前「不支持命令行直接启动」作废）。**仍禁止**跑 ctest 全量与其它 example。观感类判断（贴图/遮挡好不好看）仍需用户复核 |
| E5 | 手册口径                   | `docs/开发手册/engine/**` **必读且权威**；`docs/开发手册/examples/云杼/模型预览.md` 可参考；`examples/云杼/` 四份初稿无参考价值；**不新建** **`docs/开发手册/rhi/`**            |
| E6 | 交互操控（2026-10-24 追加）    | **example 新增鼠标操作：鼠标左键拖动改变模型朝向（模型绕坐标轴轴旋转）滚轮缩放**。**归 example 层**，不改 rhi/engine                                                         |
| E7 | PMX 组排布（2026-10-24 追加） | **PMX 目录组的多个模型平行排布**（横向一字排开，间距 = 各自包围盒宽度的间隙），**不再全部堆在原点互相穿插**。归 example 层（组信息已在 `pmxGroupModel`），不改 engine                           |

## 2. 概念模型

```text
【A. DX12 深度（rhi）】GL 的对称物
  GL  ：SDL_GL_DEPTH_SIZE=24 → 默认帧缓冲自带 depth → glEnable(GL_DEPTH_TEST) + glClear(GL_DEPTH_BUFFER_BIT)
  DX12：交换链不自带 depth ⇒ 由 dx12_context 建一张 D32_FLOAT depth + DSV（复用死掉的 m_dsv_heap）
        begin_ui_render_pass(..., use_depth=true) 内部：COMMON→DEPTH_WRITE 屏障 + ClearDepthStencilView + 绑 DSV
        调用方（preview_app）零资源管理，只传一个 bool

【B. PMX 贴图（engine → example）】
  engine：resolve_pmx_texture_path(doc, model_path, texture_index) → result<u8 path>
          load_pmx_texture(doc, model_path, texture_index)      → result<pmxImage{RGBA8, top-first}>
            └ 内部：file::read_bytes 宽路径读字节（中文/日文/反斜杠安全）→ stbi_load_from_memory（不碰 fopen）
  example：create_texture + upload_data + (DX12 一次性 COMMON→SHADER_RESOURCE)
           逐 draw 前 bind_graphics_texture(0, tex)；着色器 sampler × diffuse + alpha cutoff

【C. 操控（example）】同一套角度状态，鼠标与键盘都改它
  cam_state{ yaw, pitch, zoom }（初值 = 现 fit_to_view 的 -24°/36°/1.0）
  鼠标：左键按下 → 拖动 (rel_x, rel_y) → yaw += dx*k / pitch += dy*k（pitch 钳 [-85°,85°]）
        滚轮 wheel_y → zoom *= pow(0.9, wheel_y)，钳 [0.25, 4.0]
  每帧重算：world → 居中 → 旋转(rot_y·rot_x) → 缩放(zoom) → NDC（CPU 侧重建顶点缓冲）
            ⇒ 现有「CPU 侧 fit_to_view + 无 MVP uniform」架构不变，无需引入矩阵 uniform

【D. PMX 组平行排布（example）】
  组内各成员先各自居中 + 归一尺度，再按「横向一字排开」分配 X 偏移：
    total_w = Σ(member_i 归一后宽度) + gap*(n-1)
    member_i 的 X 偏移 = 累加左边界 + 自身半宽 - total_w/2
  纵向/深度全部对齐到 0 ⇒ 一排平行摆放，不再堆在原点
```

**分工边界：**

1. 深度**资源生命周期**归 `dx12_context`（创建/resize/shutdown 全在上下文内），命令侧只做「转换 + 清 + 绑」。调用方不 new 不 delete。
2. 深度**默认关闭**：`begin_ui_render_pass` 新增形参默认 `false` ⇒ 现有三个调用方（`ui_canvas_bridge.cpp:433`、`rhi_ui_renderer.cpp:1750`、`preview_app.cpp:610`）**零改动、行为逐位不变**。
3. 贴图的**路径解析与解码**归 engine（纯 CPU，零 rhi）——不破「模型层零 rhi 依赖」；**上传/绑定/采样**归 example。
4. 不改 `resources.h` 抽象面（不加 `begin_render_pass` 的深度语义）：GL 侧根本没有「可编程深度附件对象」，抽象出来会空转；DX12 concrete 路径是本轮唯一落点。
5. 操控与组排布**全在 example 层**：不改 rhi（事件系统 `rhi/window/event.h` 已完备）、不改 engine（组信息 `pmxGroupModel::members()` 已够用）。操控走 **CPU 侧重算顶点**，不引入 MVP uniform——保持现有「无 uniform、规避 DX12 根常量复杂度」的架构，DX12 的 `set_graphics_uniform_int` 是空操作（`dx12_command.h:741-748`）这一坑也一并绕开。

## 3. 文件清单与改动面

```text
【rhi · DX12 深度】
include/rhi/directx12/dx12_context.h        — +m_depth_stencil/m_depth_state/m_depth_descriptor_size；
                                              create_render_targets() 内建同尺寸 D32_FLOAT depth + DSV（复用 m_dsv_heap）；
                                              resize() 重建（Reset 后由 create_render_targets 重造）；shutdown() Reset；
                                              +ensure_backbuffer_depth() / get_backbuffer_depth() /
                                               get_backbuffer_depth_dsv() / get_backbuffer_depth_state() /
                                               set_backbuffer_depth_state() / has_backbuffer_depth()
include/rhi/directx12/dx12_command.h        — begin_ui_render_pass 追加第 4 形参 bool use_depth = false：
                                              ensure → 状态跟踪转换 COMMON→DEPTH_WRITE → ClearDepthStencilView(1.0f,0)
                                              → set_render_targets(1,&rtv,FALSE,&dsv)；end_ui_render_pass 不动深度状态
include/rhi/directx12/dx12_device.h         — 透传便捷入口（可选，供 example 少写 dynamic_cast）：
                                              enable_backbuffer_depth() / get_back_buffer_dsv() / has_back_buffer_depth()
include/rhi/directx12/README.md             — 深度小节（资源归属/默认关/状态纪律/格式一致性）
docs/rhi_dev_log.md                         — 追加 T9 记录段

【engine · PMX 贴图】
include/engine/asset/model/pmx_model.h      — +pmxImage 结构；+resolve_pmx_texture_path / load_pmx_texture 声明；
                                              +pmxModel::texture_base_dir()（= path 父目录）
src/engine/asset/model/pmx_texture.cpp      — 【新文件】STB_IMAGE_STATIC + STB_IMAGE_IMPLEMENTATION 隔离 TU；
                                              read_bytes → stbi_load_from_memory → 强制 4 通道 RGBA8；
                                              \→/ 归一 + 基目录拼接 + UTF-8 校验；错误映射到 mylib::result
src/engine/asset/model/pmx_model.cpp        — 补 pmxModel::texture_base_dir 实现（纯路径运算，无 IO）
src/engine/CMakeLists.txt                   — 源列表 +asset/model/pmx_texture.cpp（DEPENDS 不变：stb 是头文件库）
docs/开发手册/engine/asset/model/pmx_model.md — +贴图加载章节；**改写既有 §7 契约**
                                              （原「消费方自行解析路径」→「engine 提供解析/解码入口，消费方只上传」）

【example · 消费】
examples/云杼/模型预览/mesh_converter.h/.cpp — +pmx_material_binding 结构 + build_pmx_material_bindings(pmxDocument, model_path)
                                              （material_index / diffuse / flags / 已解析贴图路径），不改既有四入口签名
examples/云杼/模型预览/preview_app.cpp      — ① HLSL VS z 重映射（z*0.5+0.5，修现存裁剪 bug）；
                                              ② DX12 开深度（depth_test/write=true + depth_attachment_format=d32_float
                                                 + begin_ui_render_pass(...,true)）；
                                              ③ 材质绑定表 → 纹理数组（engine 解码 + create_texture/upload_data
                                                 + DX12 一次性 COMMON→SHADER_RESOURCE）；draw_range 带纹理槽；
                                              ④ GLSL/HLSL 加 UV 传递 + 采样 + diffuse 乘算 + alpha cutoff discard；
                                              ⑤ 逆序释放纹理；
                                              ⑥ 操控：on_mouse_button_down/up + on_mouse_motion（左键拖动旋转）
                                                 + on_mouse_wheel（缩放）+ on_key_down/up（←→↑↓）；
                                                 cam_state{yaw,pitch,zoom} 每帧驱动 fit_to_view 重算；
                                                 顶点缓冲改 host_visible 可重写（每帧 map→memcpy→unmap，仅角度变化时）；
                                              ⑦ 组平行排布：build_merged 前对组内各成员做「居中+归一+X 偏移」
docs/开发手册/examples/云杼/模型预览.md     — 改写 §6 已知边界 1（DX12 深度已补）与 4（材质/纹理已上）；
                                              +贴图链路与「GL/DX12 UV 同向」口径说明；
                                              +§ 操控说明（鼠标、角度钳位、缩放范围）；
                                              +§ 组平行排布规则（间距、对齐、总宽计算）

【计划本身】
docs/compose/plans/2026-10-24-t9-dx12-depth-pmx-texture.md — 本文件（不入提交，同 T8 先例）
```

## 4. 关键设计决策（调研落点，实现不得偏离）

### 4.1 深度（rhi）

- **D1 资源归上下文，不归调用方。** `dx12_context` 新增 `ComPtr<ID3D12Resource> m_depth_stencil` + `D3D12_RESOURCE_STATES m_depth_state`。创建时机 = `create_render_targets()`（首建与 resize 共用同一条路径，天然跟随尺寸）；`shutdown()` 内 Reset。**复用现有** **`m_dsv_heap`**（`dx12_context.h:973-981`，1 descriptor，当前是死分配，无消费方）——不新建堆。
- **D2 格式 D32\_FLOAT。** 纯深度无模板，`DXGI_FORMAT_D32_FLOAT` ↔ `texture_format::d32_float`（`dx12_utils.h:38` 已映射）。**PSO 的** **`rendering.depth_attachment_format`** **必须与此严格一致**（`dx12_pipeline.h:334-338` 用它填 `DSVFormat`，不一致会被校验层报错）。GL 侧 24 位深度与 32 位浮点的视觉差异可忽略，手册如实标注。
- **D3 默认关闭，显式开启。** `begin_ui_render_pass(backbuffer, rtv, clear_color, bool use_depth = false)`。默认值保证现有三个调用方**零改动**；只有 `preview_app.cpp` 传 `true`。这是回归安全的第一道闸。
- **D4 状态纪律（最易踩）。** 深度资源初态 `COMMON`；开深度时 **COMMON→DEPTH\_WRITE 一次**，之后**跨帧保持 DEPTH\_WRITE**，不转回 COMMON/PRESENT（每帧只清不重建）。resize 后资源重建 ⇒ 状态复位 `COMMON`。**禁止每帧重复转换**（重复转换 = 非法屏障，debug layer 报错甚至设备移除）。状态由 `m_depth_state` 跟踪，`begin_ui_render_pass` 按跟踪值发起。
- **D5 清除跟主渲染通道同门控。** `clear_color != nullptr` 才清色；深度清除跟 `use_depth` 走，避免「传 nullptr 色但清了深度」的不一致。
- **D6 只做 concrete，不动抽象面。** `resources.h::begin_render_pass(render_pass, framebuffer)` 的深度语义**不实现**（`dx12_device.h:113-131` 的 framebuffer 是空壳、`dx12_pipeline.h:239` 已把 render\_pass 标 `[[maybe_unused]]`）。理由：GL 侧没有对应的可编程对象，抽象出来只会让四个后端各写一个空实现。

### 4.2 贴图（engine）

- **D7 解码不走** **`stbi_load(filename)`。** `stbi_load` 内部 `fopen`，MSVC 下 UTF-8 窄串对中文/日文路径**必然失败**（fixture 全是 `茜特拉莉_夏日/tex/颜.png` 这类）。必须：`file::read_bytes`（宽路径，与 `pmx_model.cpp:903-913` 同款）→ `stbi_load_from_memory`。这是本设计最关键的一条。
- **D8 符号隔离用** **`STB_IMAGE_STATIC`。** `include/stb_image.h:394-398` 支持把 `STBIDEF` 退化为 `static`。新 TU 定义 `STB_IMAGE_STATIC` + `STB_IMAGE_IMPLEMENTATION` ⇒ 符号全部 TU 内私有，与 `src/ui_rhi/stb_impl.cpp:4`、`src/CV/io/stb_image.cpp:5` 的既有实现**互不冲突**，规避手册记录的 `LNK2005`（`docs/开发手册/cv/io/stb_image.md:218`）。**不新增对** **`mylib_CV`** **的依赖**。
- **D9 不驻留、按需加载。** 不进 `pmxDocument`：fixture 单张 `体.png` 2.8MB、`髮.png` 1.7MB，11 张全解 RGBA8 是几十 MB，会让 `byte_size()` 预算（当前主模型 2946163 字节）彻底失真。接口为**纯函数** `load_pmx_texture(doc, model_path, index) → result<pmxImage>`，缓存责任在调用方（example 本轮只做「每材质一次、渲染期复用」）。
- **D10 强制 4 通道 RGBA8、不翻转。** `stbi_load_from_memory(..., 4)` 恒定 4 通道，`rhi::texture` 的 `upload_data` 只吃紧密打包 RGBA8。**不调** **`stbi_set_flip_vertically_on_load`**：DX12 `Texture2D(0,0)` 与 GL `glTexImage2D` 首个 texel 都对应**图像左上**，而 PMX 的 v 向下（v=0 = 图像顶）⇒ 两后端上传 top-first 即**天然同向，零翻转**。此口径写入 `pmxImage` 头注与手册（并与 `rhi_ui_texture_impl.cpp:163` 的 `flip=false` 一致）。
- **D11 路径解析归 engine。** `resolve_pmx_texture_path`：`\`→`/` 归一 → 拼 `model_path` 父目录 → UTF-8 合法性校验。**改写既有契约**：`pmx_model.md §7` 现在写「本层不拼接不校验，消费方自行解析」，本轮改为「engine 提供解析入口，消费方只上传」——契约变更必须在手册里显式说明，不能只改代码。
- **D12 越界与缺失如实失败。** `texture_index < 0` 或 `>= doc.textures.size()` → `invalid_argument`；文件不存在/读取失败 → `io_error`；解码失败 → `parse_error`。**不抛异常**，与 pmx 解析同口径。

### 4.3 example 消费

- **D13 先修 z 口径，再开深度（顺序不可颠倒）。** `preview_app.cpp:118` HLSL 现为 `float4(input.pos, 1.0)`，而 `fit_to_view`（`:173-198`）产出 NDC 坐标 z≈±0.82 ⇒ **DX12 裁剪空间 z∈\[0,w]，z<0 的那一半几何现在就被裁掉**（GL 的 \[-1,1] 正常）。修法：HLSL VS 输出 `float4(input.pos.xy, input.pos.z * 0.5 + 0.5, 1.0)`。**只改 HLSL**，GLSL 保持原样（两后端各自正确）。若不先修，开深度后「模型少一半」会被误判成深度 bug。
- **D14 纹理槽单一。** 所有材质共用 slot 0，逐 draw 前 `bind_graphics_texture(0, tex)`。DX12 侧 `bind_graphics_texture`（`dx12_command.h:750-764`）已走「纹理自带 1 槽 SRV 堆 + `m_srv_table_root_index`」，逐 draw 换纹理天然可行；GL 侧有绑定镜像缓存（`gl_command.h:511-515`），重复绑同纹理被吸收。
- **D15 无贴图材质的回退。** `texture_index == -1` 或加载失败 → 该 draw\_range 用**纯 diffuse 色**（着色器分支或 1×1 白纹理二选一；**选 1×1 白纹理**，着色器单一路径、无分支，DX12 少一个 PSO 变体）。
- **D16 alpha cutoff。** 两后端统一 `if (albedo.a < 0.5) discard;`。DX12 不做 blend（`set_blend_state` 在 DX12 是空记录，`dx12_command.h:805-818`；混合只能进 PSO），GL 也不开 blend——**两后端行为一致**。
- **D17 半透明/双面边界如实标注。** 双面：example 已 `cull_mode::none`（`:496`），PMX flags bit0 实际被「恒双面」覆盖，本轮不解析 bit0。半透明：cutoff 之外的真 alpha 混合**不做**，手册标注。

### 4.4 操控与组排布（example）

- **D18 操控走 CPU 侧重算，不引入 MVP uniform。** 现有架构是「`fit_to_view` 在 CPU 把顶点变换到 NDC + 着色器无 uniform」（`preview_app.cpp:171-198`），这是为规避 DX12 根常量复杂度而定的（DX12 的 `set_graphics_uniform_int` 是空操作 `dx12_command.h:741-748`，矩阵走根常量 `:733-739` 且与 UI 根签名强耦合）。**保持该架构**：`cam_state{yaw,pitch,zoom}` 变化时重算全部顶点并重写顶点缓冲。代价 = 每帧一次 CPU 变换（58927 顶点规模可接受），收益 = 零 uniform、零根签名风险、两后端完全同构。
- **D19 鼠标状态。** 单一 `cam_state` 是唯一真源：鼠标拖动改 `yaw/pitch`，滚轮改 `zoom`。
- **D20 角度与缩放钳位。** `pitch ∈ [-85°, +85°]`（防万向锁/翻转）、`zoom ∈ [0.25, 4.0]`。`yaw` 不钳（可无限转，按 2π 归一防浮点漂移）。
- **D21 顶点缓冲改可重写。** 现有 `vbuf/ibuf` 是 `host_visible` 一次上传（`preview_app.cpp:520-537`）。操控要求每帧（仅状态变化时）重写顶点：`map → memcpy → unmap` 即可，**缓冲大小不变**（顶点数恒定）⇒ 无需重建资源。DX12 的 `dx12_buffer::map/unmap`（`dx12_resources.h:71-97`）与 GL 的（`gl_resources.h:62/99`）都支持重复 map。**仅在** **`cam_state`** **变化时重算**，静止帧零开销。
- **D22 组平行排布在 example 层做。** `pmxGroupModel::members()`（`pmx_model.h:173`）已提供成员表，**engine 零改动**。规则：各成员先**独立居中 + 独立归一尺度**（保持各自完整可见），再按「横向一字排开」算 X 偏移：
  `total_w = Σ(w_i) + gap*(n-1)`，`x_i = (Σ_{j<i} w_j + gap*i) + w_i/2 - total_w/2`，`gap = 0.08`（NDC 单位）。
  纵向（Y）与深度（Z）全部对齐 0 ⇒ 一排平行摆放。**注意**：这与「先合并再统一 fit\_to\_view」冲突——现有 `build_merged` 是「全部合并 → 统一居中归一」，组场景会把 5 个模型叠在一起。改为「**逐成员先归一 → 加 X 偏移 → 再合并**」。单模型/多 primitive 路径不变（仍走统一 fit）。
- **D23 单模型与组走不同排布分支。** `format=pmx` 且是 `pmxGroupModel` → 走 D22 平行排布；其余（obj/gltf/pmx 单文件/gltf 多 primitive）→ 保持现有「合并后统一 fit」。分支判据在 `preview_app.cpp` 已有 `dynamic_cast<pmxGroupModel*>` 处（`:324`），在那里打标记即可。

## 5. 硬约束（实现时不可违反）

1. `include/rhi/resources.h`、`include/rhi/device.h`、`include/rhi/types.h` **零改动**（不动抽象面）。
2. `begin_ui_render_pass` 新增形参**必须带默认值**，`ui_canvas_bridge.cpp:433` 与 `rhi_ui_renderer.cpp:1750` **零改动**（行为逐位不变是回归判据）。
3. engine 模型层**零 rhi 依赖**口径不破：`pmx_texture.cpp` 只 include `file` / `message` / stb / STL，**不 include 任何 rhi 头**。
4. **不新增** **`mylib_CV`** **依赖**；stb 符号必须 `STB_IMAGE_STATIC` 隔离。
5. 深度资源**只由** **`dx12_context`** **持有**；example 不 new/delete 任何 `ID3D12Resource` 深度对象。
6. 贴图解码**禁止用** **`stbi_load(filename)`**（中文路径必挂）；必须 `read_bytes` + `from_memory`。
7. fixture 只读；`tests/**` 零改动；`examples/云杼/` 四份初稿零改动。
8. 串行构建（MSVC 并行构建易爆内存）；git 零写操作（提交统一归收尾批次）。
9. **只允许运行** **`模型预览.exe`** **的** **`--list`** **/** **`--smoke`**（冒烟授权）；禁止跑 ctest 全量、禁止运行其它 example、禁止跑长时交互 UI。
10. **操控归 example**：不改 `rhi/window/event.h`、不改 `sdl2/event.h`（事件系统已完备：`on_mouse_button_down/up`、`on_mouse_motion`、`on_mouse_wheel`、`on_key_down/up` 全在，见 `include/rhi/sdl2/event.h:113-130`）。
11. **不引入 MVP uniform**：操控走 CPU 侧重算顶点（D18），不得为此改着色器 uniform 约定或动 DX12 根签名。
12. **组排布归 example**：不改 `engine/asset/model/**` 的组语义（`pmxGroupModel` 只提供成员表，排布是显示层决策）。

## 6. 验收标准

| #  | 验收项             | 判据                                                                                                     | 本轮可判                               |
| -- | --------------- | ------------------------------------------------------------------------------------------------------ | ---------------------------------- |
| 1  | 串行构建通过          | `cmake --build build --target mylib_engine model_preview`（及其依赖）exit 0，零新警告                             | ✅ 可判                               |
| 2  | rhi 抽象面零改动      | `git diff` 中 `resources.h`/`device.h`/`types.h` 无 hunk                                                 | ✅ 可判                               |
| 3  | 现有 DX12 调用方零改动  | `ui_canvas_bridge.cpp`、`rhi_ui_renderer.cpp` 无 hunk；默认形参使行为不变                                          | ✅ 可判                               |
| 4  | engine 零 rhi 依赖 | `grep -r "rhi/" src/engine/asset/model/` 无匹配                                                           | ✅ 可判                               |
| 5  | stb 符号隔离        | `pmx_texture.cpp` 首两行宏在位；全仓 `STB_IMAGE_IMPLEMENTATION` 展开点仍为 2 处（CV、ui\_rhi），未变 3 处                    | ✅ 可判                               |
| 6  | 路径解析正确          | 对 fixture 全量 pmx 的每条 `textures[i]` 调 `resolve_pmx_texture_path`，输出路径**逐条命中真实文件**（纯 CPU 可判定，可写成一次性离线核对） | ✅ 可判（需一次运行核对，**违反 E4 ⇒ 改为静态表格核对**） |
| 7  | 材质→纹理映射表        | 主模型 24 材质 / 11 纹理的 `material_index → texture_index → 路径` 映射表落手册，人工核对                                   | ✅ 可判                               |
| 8  | DX12 深度真遮挡      | debug layer **零 ERROR** + `--smoke ... dx12` exit 0 + 几何不被裁剪（z 修复后）                                    | ✅ 部分可判（日志/退出码）；遮挡观感仍需人工            |
| 9  | 贴图上屏            | `--smoke ... gl` exit 0 + GL 末帧 BMP 可读出贴图色彩 + DX12 exit 0 且日志无纹理上传错误                                   | ✅ 部分可判（GL 有 BMP 证据）；DX12 观感需人工     |
| 10 | 两后端观感一致         | DX12 与 GL 的遮挡与贴图朝向一致                                                                                   | ❌ 需人工复核                            |
| 11 | 操控可用            | 左键拖动旋转、滚轮缩放、←→↑↓ 旋转；`--smoke` 无法测交互（需人工点）                                                              | ❌ 需人工                              |
| 12 | 组平行排布           | `--smoke ... 茜特拉莉_夏日（目录组）gl` exit 0 + GL 末帧 BMP 可见**多模型横向排开而非叠在一起**                                    | ✅ 部分可判（GL BMP 可读出排布）               |

> **E4 说明**：允许冒烟。冒烟命令与判据见接续提示词 §五；**`exit 0`** **+ 日志零** **`_err`** **+ DX12 debug layer 零 ERROR** 是可自动化的部分，**观感正确性**（贴图是否颠倒、遮挡是否合理）仍需用户人工复核。

## 7. 任务拆解与路线

- **路线 1（模块内共享 + 单一最终质量轮）**：t1 与 t2 解耦但 t3 依赖二者，共用一个最终质量轮。
- **t1（rhi 深度）**：`dx12_context.h` 深度资源 + 状态跟踪 + resize/shutdown；`dx12_command.h` 形参化 + 转换/清/绑；`dx12_device.h` 透传入口；`README.md` + `rhi_dev_log.md`。
- **t2（engine 贴图）**：`pmx_model.h` 声明 + `pmx_texture.cpp` 新 TU + `pmxModel::texture_base_dir` + `src/engine/CMakeLists.txt` + `pmx_model.md` 手册（含契约改写）。
- **t3（example 消费）**：z 重映射 → 开深度 → 材质绑定表 → 纹理上传/转换 → 着色器采样 → 操控（鼠标/键盘）→ 组平行排布 → 释放；`模型预览.md` 边界改写 + 操控/排布章节。
- **t4（收口）**：静态核对表（材质/纹理映射、路径解析结果表）、构建验证、手册一致性复核。
- **质量轮 q9**：只读独立验收，逐条比对 §6 判据与代码，输出通过/未通过。
- 检查点：`{TEMP}/dsh-checkpoints/t9-dx12-depth-pmx-texture-r9.md`（实现轮）与 `-q9.md`（质量轮）。

## 8. 已知风险（如实标注，不阻塞）

1. **DX12 深度 = 只能靠 GPU 才知道对不对。** debug layer 的 DSVFormat/尺寸不匹配、屏障顺序、跨帧状态，纯编译与静态审查**无法**证明。本轮交付必须明确告知用户「第 8/9/10 项未验」。2. **`m_dsv_heap`** **只有 1 个 descriptor。** 本轮单张 depth 够用；若后续要阴影图/多深度目标，需扩堆——手册标注。
2. **`m_frame_count = 2`** **但示例每帧** **`submit_and_wait`。** 单张 depth 安全；若将来改异步双帧，需每回缓冲一张 depth（本轮不做，手册标注）。
3. **ui overlay 一旦开始画东西**，`rhi_ui_renderer.cpp:1733-1751` 会重绑 RTV 并丢 DSV。当前示例 ui 批恒空（`rhi_ui_renderer.cpp:428-430` 提前返回），恰好不冲突；**该耦合是隐性前提**，必须写进手册。
4. **GL/DX12 UV 同向的口径是推理结论**（D10），未实机验证。若实测发现某一侧上下颠倒，修法为单侧着色器 `1.0 - v`（不改 CPU 数据、不改 engine 契约）。
5. **`include/stb_image.h`** **是否在 engine 目标的 include 路径内**需构建时确认（全局 `include/` 应在，但 engine 为静态库、`target_include_directories` 可能只 PUBLIC 自身）。若不成立，改为 `#include "../../../stb_image.h"` 相对路径（与 `pmx_model.h:76` 的 `../../../mylib/result.hpp` 同款先例）。
6. **材质数 vs 纹理数不对称**（24 vs 11）：多材质共享同一纹理，逐 draw 重复绑。GL 被绑定镜像吸收，DX12 会重复 `SetDescriptorHeaps`。正确性优先，性能优化（相邻同纹理合并 draw）列为后续。
7. **`enable_depth_test`** **在 DX12 适配器是空转**（`dx12_window_adapter.h:40` 存下 `m_config` 后再无引用）。本轮**不修**适配器（避免扩大改动面），example 直接走 rhi 命令侧；手册如实标注该配置项对 DX12 无效。
8. **操控的 CPU 侧每帧重算有成本**（D18）：58927 顶点 × 4 后端无关的 float3 变换，静止帧零开销、拖动帧每帧一次。若实测拖动卡顿，退路是「改为 MVP uniform」——但那会撞 DX12 根常量与 UI 根签名的耦合（`dx12_pipeline.h:70-73` 的 b0 根常量已被 UI 投影矩阵占用），**风险更大，不轻易改**。手册标注该权衡。
9. **组平行排布会改变观感**（D22）：从「叠在一起」变「一字排开」，组的整体宽度随成员数线性增长，成员多时会被压得很小。`zoom` 初值按组的总宽自适应（`zoom = 0.82 / (total_w/2)` 再钳 \[0.25,4.0]），否则 5 个成员会被裁出画面。**这是 D22 的必要配套，不能漏**。
10. **鼠标拖动需左键按下标志**：`mouse_button_down_event` 置 `dragging=true`、`up` 清位；未按下时 `mouse_motion` 不旋转（否则鼠标随便动就转）。`rhi/window/event.h:65-71` 的 `mouse_button` 枚举值与 SDL 一致（left=1），`sdl2/event.h:235` 直接 `static_cast` 无需转换。

