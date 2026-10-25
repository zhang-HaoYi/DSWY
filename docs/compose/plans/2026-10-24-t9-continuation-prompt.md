# T9 接续提示词（父会话身份，2026-10-24 交付）

> 用法：把本文件 §「接续提示词」整段（从 `---` 起）作为新会话的首条消息发出。
> 本文件为临时交付物，T9 收尾时与计划文件一同清理。

---

## 接续提示词

工作空间：
- `E:\文档\work_space\C++\My_lib\include\engine`
- `E:\文档\work_space\C++\My_lib\src\engine`
- `E:\文档\work_space\C++\My_lib\docs\开发手册\engine` （必读，权威口径）

目标：执行 T9 —— DX12 深度设置（归 rhi）+ PMX 贴图补全（归 engine 加载器）。
当前阶段：实现（方案已定稿，直接开工，不要再做方案探讨）。

### 一、事实来源口径（不可违反）
1. `docs/开发手册/engine/**` **必读且权威**。
2. `docs/开发手册/rhi/` **不存在**（已核实），rhi 无手册，只读 `include/rhi/**` 源码。
3. `examples/云杼/` 下四份初稿（开发方向.md / 实施计划.md / 引擎架构设计.md / 云杼引擎开发文档.md）**无参考价值，不作依据**。
4. `docs/开发手册/examples/云杼/模型预览.md` 可参考（T8 实际实现后写的）。
5. 计划文件：`docs/compose/plans/2026-10-24-t9-dx12-depth-pmx-texture.md`（完整设计，含全部 file:line 证据与决策编号 D1–D17，**实现前必读**）。

### 二、已裁决（用户确认，不得改判）
- **E1** DX12 深度属于 rhi 增强 → 深度资源**归 `dx12_context` 持有**（与 GL「默认帧缓冲自带深度」对称）。
- **E2** PMX 贴图 → **路径解析 + 图像解码归 engine 的 pmx 加载器**；example 只负责上传/绑定/采样。允许改 engine 模型层（已授权突破 T8「模型层零改动」）。
- **E3** 贴图粒度 = **仅主贴图 `texture_index` + alpha cutoff**。排除 sphere(sph/spa)、toon、mipmap、DX12 半透明 blend、glTF 贴图。
- **E4** **允许冒烟测试**（用户 2026-10-24 更正：模型预览**支持**命令行启动，先前「不支持命令行直接启动」的说法作废）。可运行 `模型预览.exe --list` / `--smoke <路径> <auto|dx12|gl>`；**仍禁止**跑 ctest 全量与其它 example。观感类判断（贴图好不好看）仍需用户复核。
- **E5** 不新建 `docs/开发手册/rhi/`。
- **E6** **example 新增鼠标操控**（用户 2026-10-24 追加）：左键拖动 = 偏航/俯仰旋转，滚轮 = 缩放。归 example 层，不改 rhi/engine。
- **E7** **PMX 目录组的多个模型平行排布**（用户 2026-10-24 追加）：横向一字排开，不再全部堆在原点互相穿插。归 example 层，`pmxGroupModel::members()` 已够用，engine 不改。

### 三、实现范围（精确到文件）
**t1 · rhi 深度**
- `include/rhi/directx12/dx12_context.h`：+`m_depth_stencil` / `m_depth_state` / `m_depth_descriptor_size`；`create_render_targets()` 内建同尺寸 D32_FLOAT depth + DSV（**复用现有死分配的 `m_dsv_heap`**，`dx12_context.h:973-981`，1 descriptor，全仓无消费方）；`resize()` 经 `create_render_targets()` 自动重建；`shutdown()` Reset。新增 `ensure_backbuffer_depth()` / `get_backbuffer_depth()` / `get_backbuffer_depth_dsv()` / `get_backbuffer_depth_state()` / `set_backbuffer_depth_state()` / `has_backbuffer_depth()`。
- `include/rhi/directx12/dx12_command.h`：`begin_ui_render_pass(backbuffer, rtv, clear_color, bool use_depth = false)` —— ensure → 按跟踪状态 COMMON→DEPTH_WRITE **一次** → `ClearDepthStencilView(1.0f, 0)` → `set_render_targets(1,&rtv,FALSE,&dsv)`。`end_ui_render_pass` 不动深度状态。
- `include/rhi/directx12/dx12_device.h`：透传便捷入口 `enable_backbuffer_depth()` / `get_back_buffer_dsv()` / `has_back_buffer_depth()`。
- `include/rhi/directx12/README.md` + `docs/rhi_dev_log.md`：补深度小节。

**t2 · engine 贴图**
- `include/engine/asset/model/pmx_model.h`：+`pmxImage{width,height,rgba8}`（top-first，**不翻转**）；+`resolve_pmx_texture_path(doc, model_path, index)` / `load_pmx_texture(doc, model_path, index)` 声明；+`pmxModel::texture_base_dir()`。
- `src/engine/asset/model/pmx_texture.cpp`（**新文件**）：`#define STB_IMAGE_STATIC` + `#define STB_IMAGE_IMPLEMENTATION` 隔离 TU；`file::read_bytes`（宽路径）→ `stbi_load_from_memory(..., 4)`；`\`→`/` 归一 + 基目录拼接 + UTF-8 校验；错误映射 `invalid_argument`/`io_error`/`parse_error`，不抛异常。
- `src/engine/asset/model/pmx_model.cpp`：补 `texture_base_dir()` 实现（纯路径运算，无 IO）。
- `src/engine/CMakeLists.txt`：源列表 +`asset/model/pmx_texture.cpp`（DEPENDS 不变）。
- `docs/开发手册/engine/asset/model/pmx_model.md`：+贴图章节；**改写 §7 既有契约**（原「本层不拼接不校验，消费方自行解析」→「engine 提供解析/解码入口」）。

**t3 · example 消费**
- `examples/云杼/模型预览/mesh_converter.h/.cpp`：+`pmx_material_binding` 结构 + `build_pmx_material_bindings(doc, model_path)`；**不改既有四入口签名**。
- `examples/云杼/模型预览/preview_app.cpp`：
  ① **先修 z 口径**：HLSL VS 改 `float4(input.pos.xy, input.pos.z * 0.5 + 0.5, 1.0)`（**只改 HLSL，GLSL 不动**）——现 `:118` 传 `float4(pos,1.0)` 而 `fit_to_view` 产出 NDC z≈±0.82，DX12 裁剪空间 z∈[0,w] ⇒ z<0 那一半几何**现在就被裁掉**；
  ② DX12 开深度：`depth_test_enable/depth_write_enable = true`、`rendering.depth_attachment_format = d32_float`、`begin_ui_render_pass(..., true)`；
  ③ 材质绑定表 → 纹理数组（engine 解码 + `create_texture`/`upload_data` + DX12 **一次性** COMMON→SHADER_RESOURCE）；`draw_range` 带纹理槽；
  ④ GLSL/HLSL 加 UV 传递 + 采样 + diffuse 乘算 + `if (albedo.a < 0.5) discard;`；
  ⑤ 逆序释放纹理；
  ⑥ **操控（E6）**：`cam_state{yaw,pitch,zoom}`（初值 = 现 fit_to_view 的 -24°/36°/1.0）；`on_mouse_button_down/up` 置/清 `dragging`（左键才转，未按下时 motion 不响应）+ `on_mouse_motion` 用 `get_rel_x/get_rel_y` 改 yaw/pitch + `on_mouse_wheel` 用 `get_wheel_y()` 改 zoom（`zoom *= pow(0.9, wheel_y)`）+ `on_key_down/up` 置/清方向键标志、每帧固定步长改 yaw/pitch；`pitch` 钳 [-85°,85°]、`zoom` 钳 [0.25,4.0]、yaw 按 2π 归一；
     **走 CPU 侧重算顶点**（D18），不引入 MVP uniform——顶点缓冲改 `map→memcpy→unmap`（大小不变，仅状态变化时重算）；
  ⑦ **组平行排布（E7）**：`build_merged` 前对组内各成员做「独立居中 + 独立归一 + X 偏移」：
     `total_w = Σ(w_i) + 0.08*(n-1)`，`x_i = (Σ_{j<i} w_j + 0.08*i) + w_i/2 - total_w/2`，Y/Z 对齐 0；
     `zoom` 初值按 `0.82 / (total_w/2)` 自适应再钳位（否则 5 成员会被裁出画面）；
     **单模型 / gltf 多 primitive 路径不变**（仍走统一 fit），分支判据在 `:324` 的 `dynamic_cast<pmxGroupModel*>` 处。
- `docs/开发手册/examples/云杼/模型预览.md`：改写 §6 边界 1（DX12 深度已补）与 4（材质/纹理已上）；+贴图链路与「GL/DX12 UV 同向」口径；+操控章节（鼠标/键盘映射、钳位、CPU 重算的权衡）；+组平行排布章节（间距、对齐、总宽、zoom 自适应）。

**t4 · 收口**：材质/纹理映射表（24 材质 / 11 纹理）+ 贴图路径解析结果表 静态落盘核对。

### 四、硬约束
1. `include/rhi/resources.h`、`device.h`、`types.h` **零改动**（不动抽象面）。
2. `begin_ui_render_pass` 新形参**必须带默认值**；`src/engine/ui_canvas_bridge.cpp:433`、`src/ui_rhi/rhi_ui_renderer.cpp:1750` **零改动**。
3. engine 模型层**零 rhi 依赖**：`pmx_texture.cpp` 只 include `file`/`message`/stb/STL。
4. **禁止新增 `mylib_CV` 依赖**；stb 必须 `STB_IMAGE_STATIC` 隔离。
5. 深度资源**只由 `dx12_context` 持有**，example 不 new/delete 任何 `ID3D12Resource`。
6. **禁止 `stbi_load(filename)`**（内部 `fopen`，中文/日文路径必挂）——必须 `read_bytes` + `stbi_load_from_memory`。
7. fixture 只读；`tests/**` 零改动；四份初稿零改动。
8. 串行构建（MSVC 并行易爆内存）；git 零写操作（提交归收尾批次）。
9. **只允许运行 `模型预览.exe` 的 `--list` / `--smoke`**（冒烟授权）；**禁止**跑 ctest 全量、禁止运行其它 example、禁止跑长时交互 UI。
10. **操控归 example**：不改 `rhi/window/event.h`、不改 `sdl2/event.h`——事件系统已完备（`include/rhi/sdl2/event.h:113-130` 有 `on_mouse_motion`/`on_mouse_button_down/up`/`on_mouse_wheel`/`on_key_down/up`）。
11. **不引入 MVP uniform**：操控走 CPU 侧重算顶点；不得为此改着色器 uniform 约定或动 DX12 根签名（b0 根常量已被 UI 投影矩阵占用，`dx12_pipeline.h:70-73`）。
12. **组排布归 example**：不改 `engine/asset/model/**` 的组语义。

### 五、验收判据（静态 6 + 静态表 2 + 冒烟 8）

**静态可判**：① 串行构建 exit 0、零新警告；② `resources.h`/`device.h`/`types.h` 零 hunk；③ 两个既有 DX12 调用方零 hunk；④ `grep -r "rhi/" src/engine/asset/model/` 无匹配；⑤ `STB_IMAGE_IMPLEMENTATION` 展开点仍为 **2 处**（CV、ui_rhi），未变 3 处；⑥ `rhi/window/event.h`、`sdl2/event.h` 零 hunk（操控未改事件层）。
**静态表**：⑦ 材质→纹理→路径映射表；⑧ fixture 全量 `textures[i]` 路径解析结果表。

**冒烟（允许运行，退出码为准）**：

```powershell
$exe = "build/bin/Release/云杼/模型预览.exe"
& $exe --list                                                    # 期望 exit 0，列出 cube.obj/minimal.gltf/茜特拉莉_夏日(组)/芙宁娜(组)，中文不乱码
& $exe --smoke tests/engine/res/models/cube.obj            gl    # 期望 exit 0（无贴图路径回归）
& $exe --smoke tests/engine/res/models/cube.obj            dx12  # 期望 exit 0（深度 + z 修复后不裁半）
& $exe --smoke tests/engine/res/models/茜特拉莉_夏日/茜特拉莉_夏日.pmx gl    # 期望 exit 0，11 张主贴图全加载
& $exe --smoke tests/engine/res/models/茜特拉莉_夏日/茜特拉莉_夏日.pmx dx12  # 期望 exit 0，同上
& $exe --smoke tests/engine/res/models/芙宁娜/【芙宁娜】.pmx gl                # 期望 exit 0，10 张主贴图
& $exe --smoke tests/engine/res/models/芙宁娜/【芙宁娜】.pmx dx12              # 期望 exit 0
& $exe --smoke tests/engine/res/models/茜特拉莉_夏日 gl                          # 目录组：期望 exit 0，GL BMP 可见多模型横向排开
& $exe --smoke tests/engine/res/models/茜特拉莉_夏日 dx12                        # 同上，DX12
```

- **判据 = 退出码 0 + 日志无 `_err`**。`--smoke` 每轮渲染 30 帧后自行释放退出。
- GL 侧末帧自动落 `%TEMP%\model_preview_gl_last.bmp`（`preview_app.cpp:635-638`），**必须打开看图复核**：贴图是否上屏、是否上下颠倒、深度遮挡是否正确。DX12 无 swapchain 读回（`dx12_device.h:186`），只能靠日志 + 用户人工看窗。
- **DX12 深度必须看 debug layer 输出**：`dx12_context.h:64` 恒置 `m_enable_debug_layer = true`，若 DSVFormat 不匹配/屏障非法/尺寸不符，日志会出 D3D12 ERROR。**日志零 ERROR = 深度链路自洽的强证据**。
- 冒烟失败的分类：`exit 2`=后端映射错、`3`=后端不可用（环境）、`4`=acquire 失败、`5`=无网格、`6`=rhi 资源/管线失败、`7`=显示段异常。**先看退出码再改代码**。
- **仍需用户复核（不可自动化）**：贴图观感、遮挡观感、两后端观感是否一致、**鼠标/键盘操控是否顺手**。
- **组排布可用 GL BMP 复核**：`--smoke ... 茜特拉莉_夏日（目录组）gl` 后读 `%TEMP%\model_preview_gl_last.bmp`，应看到**多个模型横向排开**而非叠在中心——这是可自动化的排布证据。

### 五之二、操控自测（人工，`--smoke` 测不了交互）

`--smoke` 只渲染固定帧数后退出，**测不了鼠标/键盘**。操控需用户人工跑无参启动：

```powershell
& "build/bin/Release/云杼/模型预览.exe"     # 选模型 → 选后端 → 开窗
```

自测清单：左键按住拖动 → 模型跟手旋转；松开后鼠标移动 → **不应**旋转；滚轮上下 → 缩放（0.25~4.0 不越界）；←→ 左右转、↑↓ 上下转（按住连续转，不卡顿不跳格）；ESC/关窗 → 回菜单。

### 六、开工前须知
- 先读计划文件全文（含 **D1–D23** 与 §8 风险 12 条）。
- 基线快照：记录开工时 `git status`（当前 16 项在途改动：`docs/开发手册/cv/README.md` 已改、`h_list.txt` 已删、其余未跟踪）—— 这是区分本次变更与外部变更的唯一依据。
- 路线 1：t1/t2/t3 串行 → t4 收口 → 质量轮 q9（只读独立验收）。
- **t3 内部顺序不可乱**：z 修复 → 开深度 → 贴图 → 操控 → 组排布。z 修复必须在开深度**之前**（否则「模型少一半」会被误判成深度 bug）。
- 每轮写检查点：`{TEMP}/dsh-checkpoints/t9-dx12-depth-pmx-texture-<轮次>.md`。
- 一处待构建确认：`include/stb_image.h` 是否在 engine 目标 include 路径内；若不成立改相对路径 `#include "../../../stb_image.h"`（与 `pmx_model.h:76` 的 `../../../mylib/result.hpp` 同款先例）。
- **操控的两个易踩点**：① 未按住左键时 `mouse_motion` 不能旋转（需 `dragging` 标志）；② 方向键用「key_down 置位 / key_up 清位 + 每帧步长」，不能在回调里一次性加角度（那样按住不连续）。
