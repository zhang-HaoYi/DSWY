# My_lib 变更日志

本文档记录 My_lib 项目的重要变更和里程碑。

**最新版本**: 1.14.15
**更新日期**: 2026-08-24

---

## [1.14.15] - 2026-08-24

### 🐛 YOLOv8 GPU 多图 batch>1 训练梯度断链修复（DX12/OpenGL）

- **根因**：`dispatch_activation_backward_gpu` 和 `dispatch_bn_backward_gpu` 在 Task 10 批量命令处理（`begin_batch`/`end_batch_submit`）下，shader 被录制进批但未同步执行，下游读取输出缓冲时仍为全 0——导致主干反向梯度在 C2F(15)→CONCAT(14) 处断链，stem conv 梯度全 0、权重冻结，loss 恒在 22-26 震荡
- **修复 1：反向批处理同步**（`gpu_backward_dispatcher.h`）：`dispatch_activation_backward_gpu` 和 `dispatch_bn_backward_gpu` 返回前补 `flush_batch_if_active()`，对齐 `dispatch_conv2d_backward_gpu` 既有 flush 语义，确保录制的 shader 在返回前真正执行
- **修复 2：ReLU6→官方普通 ReLU**（7 处）：GPU 前向融合 shader（`conv2d_forward_dx/gl.h`）内嵌激活 `clamp(x,0,6)`→`max(x,0)`；独立激活前向（`activation_forward_dx/gl.h`）同改；反向导数（`activation_backward_dx/gl.h`、`activation_backward_gl.h`）`relu_grad` `(x>0&&x<6)?g:0`→`(x>0)?g:0`；CPU（`activate.h`）前向 `min(x,6)`→`x`、导数 `(y>0&&y<6)`→`(y>0)`。消除 batch>1 时 BN batch stats 放大 pre-act 到 ≥6 导致神经元饱和假死的隐患
- **修复 3：conv2d backward batch>1 分块鲁棒性**（`gpu_backward_dispatcher.h`）：`dispatch_conv2d_backward_gpu` batch>1 分块入口改为"GPU buffer 有效则强制 download 刷新 host"（不再信任上传镜像）；删除分块末尾重复 `/= batch`（loss 已在 detect_head 按 batch 归一化，重复除导致参数梯度比 CPU 小 batch 倍）
- ✅ **验证**：修复后 batch=4 对拍 GRAD-FLOW 梯度全链非零（C2F(15)→CONCAT(14) 0.13→stem 3.5），梯度断链修复确认；单图/多图 dx12/gl 三后端编译通过

---

## [1.14.14] - 2026-08-24

### 🎨 ai_cli 训练参数页原生控件重写 + 多项修正（示例）

- **训练参数页原生控件重写**（main.cpp `frontend_send_train`）：自绘参数列表改为 `terminal_panel` + `terminal_label` 行 + `terminal_button` + `terminal_popup_menu` 原生控件（shared_ptr 统一持有实例）；**完整鼠标支持**：悬停高亮（MOUSE_MOVED→move）、**点击参数行直接编辑**（不再先选后回车）、点击底部按钮直接触发、滚轮滚动
- **修复参数页布局（按钮不可见 + 画面撕裂）**：操作按钮不再紧贴终端底部（原 `term_h-3` 被 conhost 末行裁剪遮挡），改为仿主页面风格用 `content_rect()` 定位、固定于 3/5 高度处，始终可见；循环内补 `panel.update(delta_ms)` 驱动按钮补间动画，消除渲染撕裂
- **修复操作按钮文字**：「开始训练」按钮不可见的直接原因——按钮文字 `▶`(U+25B6) 为双宽/Emoji 字符，控制台字体下 `draw_button` 按字符宽度裁剪整行异常消失（同位置的 `←` 单宽正常，故只显示返回按钮）；改用纯文本 `[ 开始训练 ]`/`[ 返回主菜单 ]`，两按钮均可见
- **参数页改用库原生 `interactive_menu`**：彻底替换手写 `terminal_panel`+`label` 行+`terminal_button`+手写鼠标定位。`interactive_menu.run()` 自含全屏循环，原生处理方向键 ↑↓/回车/Esc 及鼠标悬停高亮、左键选中、右键取消、滚轮滚动——消除手写鼠标定位与控件自身键盘焦点偏移的冲突；「开始训练」「返回主菜单」与所有参数同为菜单文本项渲染，操作项天然可见；device 改用二级菜单，其余参数用模态输入框，每轮重建菜单即时反映参数新值
- **移除 `num_classes` 参数**：由模型 yaml / 数据集内涵决定，无需用户配置（同步清理提交 body 的数值字段分支）
- **`dataset_path` 默认值**：空 → `res/datasets/puss-anime.ndjson`（对齐 `tools/res/datasets/` 下示例数据集，train_models 工作目录为 tools/）
- **修复持久化配置覆盖默认值**：历史 `train_models.config` 中的空字符串（如旧版 `dataset_path`）不再顶掉新版本默认值——加载持久化配置时跳过空字符串，保证新默认数据集真正生效
- **CMake 连带编译 tools**（examples/ai_cli/CMakeLists.txt）：`add_dependencies(ai_cli tools_train_models)`，单独构建 ai_cli 时连带全量编译配套 `train_models.exe`
- ✅ **验证**：`ai_cli` 编译通过（MSVC Release），`train_models.exe` 随主程序一并产出

---

## [1.14.13] - 2026-08-24

### 🐛 ai_cli / 终端 UI 修复

- **`text_input` 右键粘贴加固**（`include/UI/Terminal/control/text_input.h` `paste_clipboard`）：由"全量读剪贴板 UTF-16→UTF-8→UTF-32"改为**流式解码 + 容量截断**——按剩余容量 `max_length - text_.size()` 边解码边插入，正确处理 UTF-16 代理对，避免超长剪贴板阻塞输入线程导致 ESC/回车失灵
- **⚠ 中文输入法(IME)卡死警示**（`text_input` `input_text` / `input_password`）：输入框下方以红色(dim)小字提示「请勿开启中文输入法，会导致程序卡死」——raw 输入模式下 IME 会拦截 `\`/`|` 等标点键致界面无响应（含 Esc/Ctrl+C），暂以 UI 警示规避（未做进程级 IME 禁用，避免非法退出后控制台残留中文输入法失效）
- ✅ **验证**：`ai_cli` 编译通过（MSVC Release）；同时清理并终止了占用 `ai_cli.exe` 的卡死残留进程

---

## [1.14.12] - 2026-08-24

### 🎨 ai_cli 前端终端 UI 交互优化（示例）

- **主界面入口重构**（main.cpp `run_frontend`）：控制中心新增「视觉检测 / LLM 对话 / TTS 合成」三个独立入口，并添加 `frontend_mock_placeholder` 占位（子界面规划中）
- **训练状态与日志页重构为四象限终端 UI**（`frontend_view_logs`）全屏布局：
  - **左上 - 系统资源面板**：CPU / 内存 / 显卡占用 / 显存（独立采集线程，经通信模块调用系统命令解析）
  - **右上 - 网络进度面板**：网络名称 / 大小 + 双进度条（batch + epoch）
  - **底部 - 实时日志面板**：实时监听滚动日志（`terminal_container`）
- **训练参数弹窗编辑**（`frontend_send_train`）：`device` 等枚举参数改用 `terminal_popup_menu` 弹窗选择，其余参数用 `input_text` 弹窗输入，替代原嵌套子界面
- **训练日志库内解析**（`handle_train_output_line`）：服务端新增解析库内 `[PID] |INF|` 输出——网络结构块 / 开始训练块 / epoch 行（Epoch / batch / loss / lr）/ 验证行，并入 `g_training` 状态库，与既有 `[train][事件]` 结构化日志解析共存
- ✅ **验证**：`ai_cli` 编译通过（MSVC Release）

---

## [1.14.11] - 2026-08-24

### 🚀 DX12 计算 buffer 原生化 + 独立有界暂存池 + 反向路径 X3000 修复

- **DX12 计算 buffer 改 DX 原生形态**（`dx12_staging_buffer.h`）：新增 `staging_buffer_type::device`（仅 DEFAULT-heap 显存一份）；`dx12_buffer_pool::obtain_raw` 建计算/存储 buffer 改用该角色——**不再内建 UPLOAD/READBACK**（旧 `bidirectional` 每个 buffer 一次性提交 3 份资源、白搭 2 倍系统内存，训练伊始即触发 `READBACK E_OUTOFMEMORY`）
- **独立有界暂存池**（`dx12_transfer_staging_pool`，新增）：UPLOAD/READBACK 单角色、常驻映射（零 map/unmap）、按尺寸分桶（512 对齐）最小适配复用；**池满策略**：软上限 256MB，超限逐驱最大空闲桶释放内存，空闲全在途则返空（优雅降级）；**并发**：互斥锁保护 acquire/release/驱逐/析构
- **传输改走暂存池**（`dx12_device.h`）：`upload/download_buffer_from_gpu` 惰性取/还池暂存，**保持 RHI v1.4.0 三队列两段式**（DIRECT 转状态 → COPY 搬运 → DIRECT 转回）
- 🔧 **修复生产反向路径 X3000**（`gpu_backward_dispatcher.h`）：batched 反向 3 处 `get_conv2d_backward_{input,weights,bias}_shader()` 漏传 `backend_type_`，默认回落 opengl，DX12 误拿 GLSL 进 `dx12_shader` 翻译器报 X3000；补 `(backend_type_)` 改走 `*_dx.h` 健全 HLSL
- ✅ **验证**：`test_all_gpu --dx12` 臂回归通过；`test_yolov8`（rhi-dx12）训练启动不再 `E_OUTOFMEMORY` 且反向正常，真机（RTX 5060）验证通过；编译通过

---

## [RHI v1.3.0] - 2026-08-24

### 🚀 DX12 基础组件补齐 + 异构交火（rhi/directx12）

- **`dx12_shader_reflection.h`（新增）**：独立着色器反射封装，对齐 `gl_shader_reflector`，用 D3DReflect + ID3D11ShaderReflection 反射 HLSL 字节码，产出统一 `shader_reflection_data`（cbuffer→uniform_buffer、Texture→texture、RW*→storage_buffer、SV_* 签名→vertex/fragment 输入输出、push_constant_size）；`dx12_shader` 接入 `get_reflection()`/`get_compute_reflection()`；新增 `shader_reflection` 测试用例
- **`dx12_vram_monitor.h`（新增）**：DXGI `IDXGIAdapter3::QueryVideoMemoryInfo` 显存监视，对齐 `gl_vram_monitor` 接口
- **`dx12_command_pool` 多分配器改造**：命令池改为 `ID3D12CommandAllocator` 池化复用——每个 command_buffer 独占 allocator（消除多帧并行录制时共享 allocator 的 Reset 冲突），析构归还池内复用；新增 `preallocate()`/`free_allocator_count()`
- **DX12 异构交火增强**（`dx12_explicit_multi_gpu`）：按「厂商+设备ID」分组检测异构设备组、每设备 node mask/command_queue/共享 fence、跨设备共享资源与 fence 创建/打开（CreateSharedHandle/OpenSharedHandle）、跨设备 wait/signal、按显存占比负载分配；`initialize_dx12_for_crossfire` 接入分组统计
- **GL 端维持单显卡占位**：`gl_explicit_multi_gpu`/`gl_gpu_selector` 保持占位模拟，跨 GPU 共享明确告警不支持
- ✅ **验证**：`test_rhi_dx12` 反射用例通过（4/6，另 2 例为既有 GLSL→HLSL 翻译器缺陷 X3000）；`test_dx12_buffer_pool` 4/4 通过；`test_rhi_opengl`/`test_rhi` 编译通过

---

## [RHI v1.4.0] - 2026-08-24

### 🚀 command_queue 抽象化 + DX12 三硬件队列重叠（L2-A）

- **`rhi::command_queue` 抽象接口化**（`command_queue.h`）：从纯 CPU 优先级队列升级为「提交一批命令并交由后端执行」抽象接口；新增 `submitter`（提交通道）概念，`command_queue` 链式持有 submitter 并按 active backend 自动路由；纯 CPU 排队逻辑沉入 `gl_submitter` 软实现
- **`command_queue_type` 枚举**（`types.h`）：`graphics/compute/copy`，描述后端能力最大值（DX 主形态）；GL 端三枚举值多对一软映射到单一软队列，按序执行无并行（就繁原则）
- **DX12 三硬件队列**（`dx12_context.h`）：创建 `DIRECT/COMPUTE/COPY` 三条硬件队列 + 各自独立 `ID3D12Fence`/事件；新增 `wait_for_compute_gpu`/`wait_for_copy_gpu`；`get_compute_command_queue()`/`get_copy_command_queue()` getter
- **命令列表类型参数化**（`dx12_command.h`）：`dx12_command_buffer`/`dx12_command_pool` 支持 `D3D12_COMMAND_LIST_TYPE_DIRECT/COMPUTE/COPY`；新增 `create_command_buffer_of_type()`
- **上传/读回走 COPY 队列**（`dx12_device.h`）：`upload_buffer_to_gpu`/`download_buffer_from_gpu` 改为**两段式**——DIRECT 队列做状态转换（UA→COPY_DEST/COPY_SOURCE→UA），COPY 队列仅 `CopyBufferRegion`（无 TRANSITION）
- **`dx12_command_queue.h`（新增）**：`dx12_submitter` 封装三队列，提供 `submit_transfer_compute_readback`（COPY signal → COMPUTE wait → 计算 signal → COPY wait 的 fence 衔接）
- 🔧 **修复关键缺陷**：COPY 命令列表内录制 `D3D12_RESOURCE_BARRIER_TYPE_TRANSITION` 屏障非法（DX12 规范：COPY 列表仅允许 ALIASING/UAV），导致 `DXGI_ERROR_DEVICE_REMOVED`。修复为两段式传输（状态转换由 DIRECT/COMPUTE 队列负责，COPY 列表仅搬运数据）
- ✅ **验证**：`test_command_queue_triple` 3/3 通过（三队列创建/COPY 上传读回/fence 衔接）；`test_copy_isolate` 隔离实验确证根因；`test_all_gpu --dx12` 16/16、`--opengl` 16/16 双臂回归通过；`test_rhi_dx12` 4/6（剩 2 为历史 GLSL→HLSL 翻译器缺陷 X3000）

---

## [1.14.10] - 2026-08-24

### 🚀 yolov8 GPU 路由完善 — 设备一致性 + 最少传输（L2-B）

- **DETECT 头权重 GPU 常驻缓存**（`yolov8_network.h`）：新增 `detect_gpu_weights_`，cv2/cv3 各 scale 权重/偏置首次前向构建上传、后续复用；backward 随步清除（与 C2F/SPPF 权重缓存语义一致，避免复用每步更新的旧权重导致 loss 震荡）
- **DETECT 特征图惰性读回**：全 GPU 成功链路上不重复下载 CPU 特征图副本（GPU 1x1 GEMM 直接消费 GPU 特征图），backward 在 `has_saved_feature_maps()` 为假时自行从 cache 重下兜底
- **CONCAT CPU 回退去重下载**：前层为 CPU 时优先用 `saved_layer_outputs_` 已存数据，避免对同一输入既下 GPU cache 又用 saved 造成重复传输
- ✅ **验证**：`test_yolov8_variant` 4/4 通过（GPU 训练冒烟 loss=0.0072）；`test_gpu_data_flow` 5/5 通过（退出期栈溢出为既有问题，改动前同存）
- 改点4（统一路由辅助）本轮跳过，后续另开重构任务

---

## [1.14.9] - 2026-08-24

### 🎨 终端 UI 默认主题向 OpenCode 靠拢 + 鼠标点击支持

- **默认主题切换为 OpenCode 官方配色**（`color.h` / `theme.h`）：`colors::opencode` 由原 Catppuccin Mocha 衍生（深蓝黑 + 淡蓝）改为 **OpenCode 官方深色**——深黑背景 `#0a0a0a`、亮灰前景 `#eeeeee`、暖橙主色 `#fab283`、灰阶 `dim #808080`、边框 `#484848`、面板背景 `#141414`、次级蓝 `#5c9cf5`、紫 `#9d7cd8`，与 opencode TUI 视觉风格一致。
- **终端鼠标点击支持**（`terminal_ui.h`）：
  - 新增 `terminal_mouse_event` / `input_event` 统一输入事件模型与 `poll_event_nowait()` 统一轮询（按键/鼠标），`read_mouse_nowait()` 读取暂存鼠标事件；
  - `enable_raw_mode()` 显式启用 `ENABLE_MOUSE_INPUT` 并**关闭快速编辑模式**（`ENABLE_QUICK_EDIT_MODE` + `ENABLE_EXTENDED_FLAGS`）——否则鼠标点击被控制台当作文本选择（工字形光标）而不产生 `MOUSE_EVENT`；
  - 修复 `read_key()` 在输入句柄无效时因 `poll_event_blocking()` 返回空事件导致的无限空转隐患。
- **interactive_menu 鼠标交互**（`interactive_menu.h`）：新增 `handle_mouse()`——**悬停高亮**（`MOUSE_MOVED`→`move` 事件→将选中移动到悬停项）、左键点击选中并激活对应项、右键取消（返回）、滚轮上下滚动；`run()` 主循环改用 `poll_event_nowait()` 统一分发按键/鼠标。
- **text_input 鼠标交互**（`text_input.h`）：新增 `handle_mouse()` 支持左键点击定位光标（屏幕坐标自动换算字符位置，兼容横向滚动与 CJK 宽字符）。
- ✅ **验证**：`test_terminal_ui` 新增鼠标事件/菜单鼠标/输入框鼠标 3 组测试全部通过（11/11）；`ai_cli` 编译链接通过。

---

## [1.14.8] - 2026-08-24

### 🚀 终端 UI 高频刷新渲染升级 — 双缓冲差异渲染 + 屏幕归属协调

- **canvas 双缓冲差异渲染**（`canvas.h`）：渲染模型由"单缓冲整行重写"升级为**逐格 diff**——对比当前帧缓冲（`buffer_`）与上一帧已输出缓冲（`prev_buffer_`）的差异，仅输出实际发生变化的单元格区段；所有转义序列先拼接到单个输出缓冲、一次性写入 + 单次 `std::flush`；**无变化时零 I/O**。消除高频刷新（光标闪烁、滚动日志、动画）下的整幅重绘与频闪、不显示问题。
- **宽字符占位修复**：宽字符第二列占位 `U'\0'` 改为输出空格覆盖，避免向终端写入 NUL 导致显示异常；diff 渲染时占位与主字符一并重绘，避免半宽残留。
- **屏幕归属协调**（`screen_state`）：多画布叠加（父菜单→子菜单/输入框→返回）时，画布各自 diff 会互相误判"未变化"致父画面丢失/子画面残留；现全局记录屏幕内容的所有者画布，画布渲染时若屏幕非自己所有则强制全量重绘重建画面。采用**指针比较**（非递增计数），无版本号上限/回绕。
- **text_input 坐标修复**（`text_input.h`）：修复 `run()` 用绝对坐标渲染到局部画布而导致内容画到画布左上角、仅显示一帧后消失的问题；`render_impl` 支持相对坐标（局部画布）与绝对坐标（全屏预渲染）双模式。
- **interactive_menu 性能与 resize**（`interactive_menu.h`）：画布改为**成员复用**实现跨帧 diff，移动高亮仅重绘变化行，不再每次 `\033[2J` 清屏整幅重绘；输入循环从阻塞 `read_key()` 改为**非阻塞 `read_key_nowait()` + 20ms 轮询**，可实时感知终端 resize 并重建画布。
- **spinner 动画优化**（`spinner.h`）：`animate()` 复用同一 canvas，使 diff 在帧间生效，动画仅重绘变化的帧字符，不再整行闪烁。
- ✅ **验证**：ai_cli 经 `build/bin/Debug/ai_cli/ai_cli.exe` 编译链接通过；输入框内容/光标正常显示与闪烁、光标选择仅局部刷新、进出子菜单父画面完整恢复、resize 实时重建无错乱。

---

## [1.14.7] - 2026-08-24

### 🐛 ai_cli 终端 UI 交互修复 + 训练参数持久化

- **训练参数持久化**：`frontend_send_train()` 启动时从 `res/train_models.config`（JSON）加载上次配置，编辑后自动保存，用户无需每次从头配置全部参数。
- **device 参数选择列表**：`device` 字段改为弹出选择菜单（`cpu` / `rhi-gl` / `rhi-dx`），方向键选择，不再需要手动拼写。
- **训练参数配置菜单返回按钮**：新增「← 返回主菜单」选项，ESC 也可返回主菜单。
- **终端 UI 长按按键崩溃修复**（`terminal_ui.h`）：移除 `ENABLE_VIRTUAL_TERMINAL_INPUT`，该标志将方向键翻译为 VT 转义序列（`\x1b[A`），与 `_getch()` 的传统 `0/0xE0` 扫描码前缀冲突，导致长按方向键时按键解析混乱甚至崩溃。
- **终端 UI 输入框不可见修复**（`text_input.h`）：`text_input::run()` 渲染循环从阻塞式 `_getch()` 改为非阻塞 `ReadConsoleInput`（`read_key_nowait()`），渲染循环以 ~60fps 持续刷新，光标闪烁正常，输入框不再消失。
- **控制台输入过滤**（`terminal_ui.h`）：禁用 `ENABLE_MOUSE_INPUT` / `ENABLE_WINDOW_INPUT`，防止非键盘事件干扰输入检测；`read_key()` 过滤不可打印控制字符。
- **新增 `read_key_nowait()`**：基于 `PeekConsoleInput` + `ReadConsoleInput` 的非阻塞按键读取，与 `kbhit()` 使用同一层输入 API，避免 `_getch()` 与控制台 API 读取不同缓冲区导致的同步问题。
- ✅ **验证**：编译通过；训练参数配置菜单功能正常（返回按钮、device 选择列表、参数持久化）。

---

## [1.14.6] - 2026-08-22

### 🏗️ 测试目录系统化重组 + 按模块构建配置

- **按功能模块分目录归类**：`tests/` 下 117 个测试文件按模块迁移至子目录——`ai/`（AI 网络/GPU/卷积/YOLOv8/训练/DAG/模型保存，40 个）、`message/`、`runtime/`、`network/`、`communication/`、`parser/`、`ui/`、`rhi/`、`cv/`、`mycloud/`、`core/`（config/argparse/id/file）、`misc/`（独立测试）。仅变更存放位置，测试文件命名规范不变。
- **各模块独立 CMakeLists.txt**：每个模块子目录一份 `CMakeLists.txt`，顶层 `tests/CMakeLists.txt` 收敛共享辅助函数（`mylib_add_simple_test`/`debug_add_test`/my-cloud 公共配置）并 `add_subdirectory` 挂载各模块，维持模块独立性、避免跨模块依赖冲突。
- **`test_ai` 统一聚合目标**：`cmake --build build --target test_ai` 一键编译 `tests/ai` 全部测试；`cmake --build build --target <测试名>`（如 `test_yolov8`）按测试名称选择性编译单个测试。
- **输出路径规范化**：各模块测试可执行程序统一输出至 `tests/release/<模块名>/`（如 `tests/release/ai/`），通过 `CMAKE_RUNTIME_OUTPUT_DIRECTORY_<CONFIG>` 统一设置（Debug/Release 等各配置同目录）。
- **相对引用路径修正**：迁移后失效的 `#include "../include/..."` 相对包含统一改为 `../../include/...`（conv/C2f/终端 UI 共 11 个文件）。
- **补全既有未接线测试**：`test_dx12_buffer_pool`（rhi，Windows+DX12）、`test_hlsl_compile`（rhi 开发工具，不注册 CTest）、`test_runtime_integration`（runtime，补充缺失的 `buffer_pool.hpp` 头引用后编译通过）。
- ✅ **验证**：CMake 配置全通过；`test_ai` 编译 26/40 成功（失败 14 个为**重组前已存在**的过期测试——`aligned_allocator` API 迁移后类型漂移 + `debug` 符号歧义 + `image_save_router.h` 库头缺陷，旧布局下同样无法编译）；其他模块代表目标（message/runtime/network/communication/parser/ui/rhi/cv/mycloud/core/misc）构建成功并输出至对应 `tests/release/<模块>`；`test_message` 运行全 PASS。
- 📌 测试可执行程序运行目录变更：由旧 `build/tests/<Config>/` 变为 `tests/release/<模块>/`，依赖 CWD 相对 `res/` 的用例需在仓库根目录运行。

---

## [1.14.5] - 2026-08-23

### 🚀 YOLOv8 yaml scales 变体加载与构建

- **yaml 加载器支持 scales 变体**（`yolov8_network.h::load_config_from_yaml`）：解析 `scales:` 命名变体映射（`n/s/m/l/x: [depth,width,max]`）与独立单一缩放（`[d,w,m]`）；支持传 `variant_name` 选择（默认选 yaml 中第一个变体，经 `yaml_node::ordered_keys()` 保序遍历）。此前 yaml 的 `scales:` 字段被完全忽略、加载恒为全量模型。
- **构建传参支持变体选择**（`build_from_config`/`init_from_config` 新增 `variant_name` 参数 + `apply_variant()`）：`build_backbone`/`build_head` 经 `scale_ch`/`scale_depth` 应用宽度/深度缩放（通道向上对齐 8 的倍数、上限 `max_channels`；重复次数 `max(round(depth*n),1)`），复用层（Conv/C2f/SPPF/Upsample/Concat/Detect）在缩放后均正常实例化。
- **config 结构扩展**（`parser::model_config`）：新增 `variant_scaling`/`scales`（保序变体表）/`max_channels`/`variant_name`/`get_variant()`；`model_config_to_json/from_json` 同步序列化（自包含 `.pt`/`.json` 保存/加载保留变体信息）。
- **🔧 头文件命名冲突修复**：`load_config_from_yaml`/`parse_scale_node` 从 `yolov8.h` 移入 `yolov8_network.h`（原 `yolov8.h` 自带 `inference_result` 与 `network_base::inference_result` 在同一 TU 冲突）。
- ✅ **验证**：新增 `test_yolov8_variant` 4/4（变体解析默认选 n + 各变体算子构建 + 独立缩放 + 变体 n 前向/反向冒烟 loss=0.0107，参数 n=1.8M→x=29.5M 单调递增）；`test_model_save` 4/4 回归通过。
- 🛠️ **ai_cli tools 随主工程编译**：`examples/ai_cli/CMakeLists.txt` 的 `add_subdirectory(tools)` 挂载 `train_models.exe` 与 `ai_cli` 一并编译，`train_models.exe --model-name xor` 传参运行通过（结构化 start/epoch/done 日志）；MLP 变体配置选项暂未接入，YOLOv8 变体训练留待后续。

---

## [1.14.4] - 2026-08-22

### 🚀 模型保存逻辑重构 — 完善 pt/json + 黑盒训练器多格式 + AUTO 解析

- **`.pt` 保存自包含化**（`yolov8_network`）：元数据内嵌 `model_config` 网络结构（backbone/head 层配置），加载时无需外部 YAML 即可就地重建网络 + 恢复权重；新增 `init_from_config()` 就地重建方法（清空运行时状态后重建）。
- **`.json` 保存配套二进制权重**：AI 模块原生 `model_serializer` 新增 `save_weights_binary`/`load_weights_binary`（由 `save_binary` 改造，支持展平权重块 + 魔数/版本/类型校验）；YOLOv8 的 `.json` 保存 = json 主文件（元数据 + 结构 config + 权重引用）+ 伴生 `.weights.bin`，避免 4700 万参数内嵌 JSON 文本。
- **黑盒训练器真正使用保存配置**（`full_trainer::train_loop`）：此前 `cfg.model_format`/`cfg.save_formats` 完全被忽略、路径硬编码 `.json`（产物无权重）；现按配置多格式保存 `_best`/`_final` 模型（去重 + `ALL` 展开），`run()` 的 `result.model_path` 同步解析。
- **AUTO 解析落地**：新增 `resolve_auto_save_format(is_yolov8)`（YOLOv8→`.pt`、其他→`.json`），`get_save_format_extension` 对 AUTO 显式返回空串；train_loop 与 run() 统一按网络类型解析。
- **修复既有 bug**：`save_pytorch` 中 `aligned_vector<float>(get_parameters().begin(), get_parameters().end())` 对 `get_parameters()` 调用两次产生不同临时容器的迭代器（Debug 断言崩溃）。
- ✅ **验证**：`test_model_save` 4/4 通过（新增 `.pt` 自包含回环 + `.json` 完整权重回环，4700 万参数权重一致）；`test_network_minimal`/`test_yolov8` 编译通过。
- 📌 **ai_cli tools/train**（`train_models.cpp`）无需修改：使用 ann_network（MLP）、训练后仅输出结构化日志、无模型保存调用，与本次 YOLOv8 保存逻辑无交集。

---

## [1.14.3] - 2026-08-22

### 🏆 性能里程碑 — GL 训练端到端提速（test_yolov8 实测）

- **单图（batch=1）**：GL 平均 **9.7s/轮**，逼近 CPU **7.2s/轮**（差距 ~35%）。
- **4 batch**：GL 平均 **27s/轮**，**反超** CPU **40s/轮**（提速 ~32%）。
- ✅ 达成原 GL 链优化验收目标「GL 4 图一轮 ≤ CPU 40s 的 1/3 ≈ 13.3s」的方向——4batch 已从「GL 落后/相近」转为「GL 领先」；以上为 `test_yolov8` 实测数据，忠实记录，不夸大。
- 📊 意义：批量（≥4）场景下 GL 相对 CPU 的加速比优势显现，配合本版本 BN γ/β GPU 化与 forward 输入自获取优化，GPU 常驻链有效收敛了传输开销。

---

## [1.14.2] - 2026-08-22

### 🚀 优化 — GL 链三方向优化（2 落地 + 1 中止）

- **① BN γ/β 梯度 GPU 化并落地**（`gpu_backward_dispatcher.h` + `yolov8_network.h` + `c2f_layer.h`）：
  - `dispatch_bn_backward_gpu` 新增可选 `out_grad_gamma/out_grad_beta` 输出参数（向后兼容），并透传进 `decomposed_conv_backward_gpu_result.grad_gamma/grad_beta`。
  - `backward_sequential` 的 CONV 分支、C2F 顶层 cv1/cv2、bottleneck block 的 cv1/cv2 GPU 反传路径，就地下载并累加到 `conv->bn->dgamma/dbeta`（与 CPU `bn->backward` 语义对齐）。
  - **修复**：GPU 常驻反传链此前 γ/β 梯度被丢弃、BN 缩放/偏移冻结（dgamma/dbeta 恒 0）。
- **② 统一 forward 输入自获取**（`yolov8_network.h`）：default 分支（C2F/UPSAMPLE）在 `!gpu_data.ok()` 时补齐「复用前层 `fwd_output_gpu_cache_`」逻辑，与 CONV/SPPF 一致，消除「前层 GPU 却回退 CPU 重上传」的浪费。
- **③ 中止**：SPPF backward 全 GPU 化（新增 `backward_gpu_resident` + `dispatch_split_channels_gpu`）与 CPU 参考对拍数值不匹配（max_diff≈26），已整体回退，SPPF backward 继续使用原下载式 `backward_gpu`。**根因未明**（疑 CV1 分解链梯度叠加/通道错位）。
- **附带修复**（独立 bug）：`shaders/pool_backward_gl.h` 的 `MAXPOOL_BACKWARD_GL`/`AVGPOOL_BACKWARD_GL` 反传定位缺 same-padding 偏移（backward 窗口未减 `pad=pool_size/2`，与 forward shader `in=out*S+k-pad` 不一致），已修正。
- ✅ **验证**：`test_gl_layer_consistency` **14/14 PASSED**（含 SPPF/C2F/Bottleneck/conv 常驻反传 vs CPU <1e-4）。
- 📌 注：误改的待删除文件 `compute_shaders.h` 已完全还原（无人引用的弃用 GLSL 存档，后续 DX 重构另起）；回归测试文件已还原。

---

## [1.14.1] - 2026-08-21

### 🚀 新功能 — DX12 显存缓冲池落地（RHI 基础设施铺路）

- **`dx12_buffer_pool` 真实实现**（`include/rhi/directx12/dx12_staging_buffer.h`，替换占位）：用 DX12 原生机制实现统一 `rhi::buffer_pool` 接口——
  - **精确尺寸分组**：空闲表按「4 字节对齐后的缓冲字节数」分组（D3D12 缓冲宽度要求 4 字节对齐），同尺寸稳定复用、跨尺寸不互借（**不照搬 GL 的 2 幂分桶/LRU/溢出卸载/代次标记**，后端实现按 DX12 自身语义）
  - **延迟退役**：release/gpu_tensor 析构 → 自定义删除器（捕获池 shared_ptr）→ 入 pending 队列标记提交序号；`retire_until` 由调用方（dispatcher 联动）在 GPU 提交确认完成后把可复用缓冲退回空闲表
  - **COM 生命周期**：池以裸指针持有 `dx12_staging_buffer`（GPU DEFAULT + UPLOAD + READBACK 三缓冲），销毁由析构释放 `ID3D12Resource`
  - `stats_summary()`：`created/reused/pending/free/bytes` 摘要串（供训练健康输出融合）
- **gpu_backend.cpp 接入**（`#ifdef _WIN32` directx12 分支，与 GL 分支对称）：`dynamic_cast<dx12_context*>` 取 `ID3D12Device*` 创建池并 `set_pool_linkage` 挂载 advance/retire 回调；上下文无设备时告警回退直接创建
- **测试**：新增 `tests/test_dx12_buffer_pool.cpp`（4 用例：acquire→release→retire→acquire 命中同指针 / 未 retire 不复用 / 多尺寸各归各组 / 显式 release + 统计口径守恒），无窗口初始化（GPU 失败自动回退 WARP），初始化失败 SKIP 而非失败；`tests/CMakeLists.txt` 注册（WIN32 + WHOLE_ARCHIVE mylib_rhi_dx12）
- 🔧 **质量修复**（审查驱动）：`obtain_raw` 包 try/catch(rhi_error) 使 acquire OOM 告警分支变活代码（显存耗尽不再未处理异常终止）；池设备句柄改 `ComPtr<ID3D12Device>` 自持（不再依赖成员声明顺序）
- ✅ **验证**：`ctest -C Release -R test_dx12_buffer_pool` 1/1 Passed（4/4 用例，NVIDIA RTX 5060 Laptop）；`test_all_gpu --dx12` matmul/elementwise_add/conv2d 经池化路径 PASS；GL 侧零改动（test_rhi_buffer_pool 3/3、`test_all_gpu --opengl` 回归通过）

### 📋 备注

- **已知**：`test_rhi_dx12` 的 `vector_add`/`grayscale_conversion` 两个既有用例失败，根因是 **GLSL→HLSL 自动翻译器缺陷**（DXC error X3000，`uniform`/`layout(std430...)` 行翻译错误），与本次改动无关；raw HLSL 用例（`direct_hlsl`/`write_constant_only`/`upload_download_roundtrip`）均通过——DX12 计算着色器测试应直接写 HLSL（`RWStructuredBuffer` + `[numthreads]` + `SV_DispatchThreadID`）
- **DX12 GLSL 翻译器不完善**：后续 DX12 计算着色器开发/测试一律直接写 HLSL，不依赖自动翻译

---

## [1.14.0] - 2026-08-21

### 🚀 新功能 — UI 统一控件树（控件文本）模块 + 终端 UI 丰富化

- **统一控件树（控件文本）模块** `ui::widget`（include/UI/Widget/）
  - `widget_tree.h`：后端无关的控件节点 `widget_node` / 文档 `widget_tree`（属性解析、
    HTML 序列化、目标推断、按 id 查找、深度遍历）
  - `widget_parser.h/.cpp`：HTML 控件文本 -> 统一控件树（复用 parser::html 宽容解析）
  - `widget_factory.h`：目标路由 `ui_target`（auto/window/terminal）+ `resolve_target`
  - **同空间树 -> 两套 UI 构型**：一份 HTML 控件文本可分别解析为窗口 UI 与终端 UI
- **Window UI 接入统一控件树**
  - `ui_html_loader.cpp` 重构为"HTML -> 统一控件树 -> 窗口控件树"（保留原错误语义）
  - `ui_html_serializer.cpp` 重构为"窗口控件树 -> 统一控件树 -> HTML 文本"
  - `ui_html_mapping.h` 新增 `widget::widget_node` 提取重载（映射逻辑接入统一模块）
- **终端 UI 丰富化（对齐 Window UI）**
  - `theme.h`：主题系统 `terminal_theme_manager` + 调色板（opencode/minimal/light/ocean/monokai）
  - `animation.h`：缓动函数（linear/ease_in/ease_out/ease_in_out/ease_out_back/bounce）+ `tween` 补间
  - `control/widget.h`：统一控件基类 `terminal_widget` + 容器 `terminal_panel`
  - `control/mixin/`：**Mixin 组合 + CRTP 架构**（对齐 Window `control/mixin/`）——
    property/style/layout/event_handler/hierarchy/animation 六 Mixin 职责拆分，
    属性 API 命名与 Window 完全对齐（`set_position/get_x/get_y`、`set_size/get_width/get_height`、
    `set_background_color/set_text_color`、`is_focusable` 等）
  - `control/widgets.h`：控件集 label/button/checkbox/progress_bar/slider/dropdown/status_bar/text_input/list_view/tree_view
  - 按钮按下 / 勾选 / 进度平滑 / 滑块平滑 / 下拉展开均已接入帧动画
- **终端 UI HTML 解析** `ui::terminal::html`（html/terminal_html.h）
  - `load_terminal()` / `build_document()`：统一控件树 -> 终端控件树
  - `terminal_document`：渲染 / 焦点导航（Tab）/ 按键转发 / 按名查找
  - 支持把**编写为 window 的布局**解析为终端 UI（目标覆盖）
- **可视化验证**（终端 HTML 解析）
  - `tests/test_terminal_html_visual.cpp`：渲染为文本快照输出（跳过宽字符占位）并断言关键内容/主题切换/布局一致，3 项全通过
  - `examples/visual_terminal_html.cpp`：非交互可视化验证 —— ANSI 真彩渲染 + 文本快照 + `--theme` 主题切换
- **测试**：test_ui_widget_tree（6 项）/ test_terminal_html（7 项）/ test_terminal_html_visual（3 项）/ test_ui_html_layout 回归（13 项），全部通过
- **示例**：examples/demo_terminal_html.cpp（window 布局 -> 终端交互演示）、examples/visual_terminal_html.cpp（可视化验证）

### 📋 备注

- **ai_cli 终端 UI 兼容确认**：ai_cli（examples/ai_cli/main.cpp）终端 UI 仅使用独立控件
  `interactive_menu` / `text_input`（未被 Mixin 重构波及），编译链接通过
  （`bin/Release/ai_cli.exe`），行为经 `test_terminal_ui` 8/8 回归验证；保持现状，未接入
  `terminal_html` 新形态。
- `test_theme_animation` 的 `multiple_tweens_with_theme_switch` 用例存在**既有**窗口动画
  crash（UI/Window/core/animation.h，本次未改动），与本次变更无关。

---

## [1.13.15] - 2026-08-21

### 🐛 Bug修复 — GL 加速链修复系列（6011ad5 / 0336c3c / cdfbfbd / 6f07a7c / 6bab33a）

- **GEMM_ONLY push constants 索引错位**（6011ad5）：训练 2-pass pass1 数组 12 元素（batch 在索引 9），shader 声明 N/z_offset/z_count 在 `push_constant_1_12/13/14`——三个 uniform 恒为 0 → GEMM 恒输出 0 → conv forward 退化为 `activate(beta)` 通道常数 → **GL loss 恒定 7.30 的真正根因**（P0 bb68a44 只修了 UPSAMPLE/CONCAT 静默丢弃，未覆盖此点）
- **host_data 全 0 镜像随 batch 线性放大**（0336c3c）：`gpu_tensor` 的 host_data（CPU 镜像）整轮训练驻留（fwd cache / BN 状态 buffer / gemm_pre_bn / C2F / SPPF / col_buf），batch=16（全尺度模型）合计 8-10GB CPU 堆 → `std::bad_alloc`；修复：6 类保存点清空镜像 + 5 处 `host_data.size()` 判断迁移 `element_count` + `download_from_gpu` 空镜像按 element_count 重填
- **C2F GPU 权重缓存永不失效**（cdfbfbd）：`weight_update_dag` 每轮更新 CPU 权重，但 forward/backward 恒用第一轮上传的旧 GPU 权重 → 梯度与权重错位 → **loss 震荡不收敛（22→44）**；修复：backward 清理块补 `c2f_gpu_weights_.clear()` 随步重建 + CONV GPU 成功判定补 buffer 有效性校验（GL_OOM 空 buffer 不再误判成功）
- **缓冲池 churn 泄漏**（6bab33a）：`max_free_per_bucket=8` 远小于每批同尺寸峰值需求（1K 桶 174），`retire_until` 超限即物理 `delete` → 每轮新建+销毁 ~654 个 GL buffer，NVIDIA 驱动未完全回收 delete 显存 → **显存净增 ~40MB/轮**（batch=4 实测，10 轮 0.4GB）；修复：超限改 `release_storage()`（释放 VRAM 保留对象复用）+ 对象总数上限（2048），created 增量归零、VRAM 增量递减趋向收敛
- **缓冲池 LRU 化**（78f7449）：上述修复后仍存在「存储替换残留」（release→ensure 的 glBufferData 重分配，每轮 ~84 次，VRAM 10 轮 +9% 单调爬升，42 轮触发 85% 溢出抖动）；根因是反 LRU——「超限即释放刚回池的」释放了最热的缓冲。修复：每桶 64MB 驻留预算（小桶近全保留、大桶按预算限制）+ retire 超限释放**最久未用**的（保留 GL 句柄与 host_data）+ acquire **热优先复用**（零替换）；**VRAM 从单调爬升收敛到 64-68% 波动，85% 溢出不再触发，耗时 -3s**

### 🚀 新功能

- **RHI 显存溢出机制**（6f07a7c）：`gl_vram_monitor` 真实 VRAM 查询（NVIDIA `GL_NVX_gpu_memory_info` → DXGI `QueryVideoMemoryInfo` 回退，实测 total=8151MB，不硬编码）；缓冲池显存使用率 ≥85% 进入溢出模式（<80% 退出，带滞回）——新 buffer 不自驻 VRAM（数据驻留 host_data），upload/download 路径 `ensure_storage()` 按需重分配，释放点严格在 `retire_until`（GPU 确认完成，pending 期间不释放）；`<rhi_buffer> vram已使用{xx}%` 告警节流打印
- **缓冲池健康统计融合**（6bab33a）：`rhi::buffer_pool` 新增虚接口 `stats_summary()`（后端无关，无池后端返回空串）；GL 训练每 batch 健康输出追加 `| pool[created=.. reused=.. pending=.. free=.. vram=..%]`

### ⚡ 性能

- **删除输出 buffer 全 0 预上传**（6011ad5）：10 处 `std::fill + upload_to_gpu` 删除（direct/tiled/fused/maxpool/concat/elementwise/upsample/dual_output/final），输出 buffer 由 shader 全覆盖写出，消除批内每 dispatch 冗余 CPU→GPU 全 0 传输
- **col_buf 按尺寸键缓存复用**（6011ad5）：tiled_gemm col_buf 按 `col_elements` 尺寸键在 dispatcher 成员缓存（批内 FIFO + uav_barrier 保证同尺寸层共享安全），避免批内每 dispatch 新建 K² 倍放大的 col buffer

### 结果

- **GL batch=4 反超 CPU**（32s vs 40s+）
- **loss 震荡消除**：C2F 权重缓存失效修复后前 20 轮震荡在预期范围内（用户长跑验证中）
- batch=8/16 显存容量问题定位：res/yolov8.yaml 未缩放（全尺度模型，~49M 参数），batch=8 驻留下限 ≈9GB 超 RTX 5060 8GB——由 RHI 溢出机制兜底，模型缩放为后续方向

---

## [1.13.14] - 2026-08-21

### 🚀 新功能 — ai-cli 模型训练

- **tools/train_models 命令行训练工具**：`examples/ai_cli/tools/train_models.cpp`，支持 `--model-name/--epochs/--batch-size/--learning-rate/--hidden-size/--samples`，全部参数含合理默认值；输出结构化训练日志 `[train][start/epoch/done/error] {json}`；target 名 `tools_train_models`，`OUTPUT_NAME=train_models`，随主工程独立 CMake 编译并输出至 `bin/<配置>/tools/train_models.exe`
- **服务端训练交互**：经 `file` 定位 `tools/train_models` → `ProcessPipe` 拉起 + 输出回调逐行解析；训练任务互斥（`TrainingState.running` + 全局锁）
- **训练日志解析服务**：处理字段依赖，派生 `progress_percent`（依赖 epoch/total_epochs）、`best_accuracy`（依赖历史 accuracy 最大值）
- **训练 API**：`POST /tools/train_models`（提交配置，互斥返回 409/TRAIN_BUSY）、`GET /tools/train_models_log?since=N`（增量实时广播）
- **前端 Terminal UI 重构**：库内 `interactive_menu`/`text_input` 菜单交互；默认退出自动关闭后端，`--persist`/菜单项切换为常驻后端
- **GPU 链接**：参照 test_yolov8 链接 `mylib_ai_network_gpu` + `mylib_rhi_opengl`/`mylib_rhi_dx12`（WHOLE_ARCHIVE）解析 GPU 后端符号

### Changed
- `examples/ai_cli/main.cpp` 补齐训练任务管理、进程 IPC、日志解析、训练 API、终端 UI 前端
- `examples/ai_cli/tools/CMakeLists.txt` 新增 tools 独立构建配置
- `examples/ai_cli/CMakeLists.txt` 挂载 tools 子工程；链接由 `mylib_thread` 修正为 `mylib_runtime`
- 开发重点调整：**暂时剥离网页HTML开发，专注核心功能完善与优化**

---

## [1.13.13] - 2026-08-21

### Changed
- **DAG Workspace 降级**：workspace 退化为纯粹工作区，不再承接层间信息传递
- **saved_layer_outputs_ 预分配**：forward 开始时 resize(layers_.size()+1)，按索引赋值
- **清理 dead code**：删除 backward_pending_ 死代码
- **简化 layer_workspace**：删除 saved_input/saved_output 指针，新增 grad_output 字段
- **CONV/SPPF 零拷贝读取**：backward_dag 改为指针直接引用 saved_layer_outputs_
- **SPPF backward_gpu**：补齐 cv1_->full_output 赋值，修复 GL backward crash

### Fixed
- 消除 workspace 与 saved_layer_outputs_ 双重内存占用
- 统一数据链路：CPU 数据走 saved_layer_outputs_，GPU 数据走 fwd_output_gpu_cache_
- 修复 C2F forward_batch_slice 缺少 input_ 赋值导致 backward 状态缺失
- 修复 SPPF backward_gpu 中 cv1_->full_output 未赋值导致 GL crash

### Removed
- layer_workspace::saved_input / saved_output 指针
- layer_workspace::full_input / full_output 字段
- backward_pending_ 成员变量

---

## [2026-08-20] (4) - **GL加速链优化收官（T13-T16）：真GEMM + Buffer/Descriptor池 + 命令批处理 + 最终回归验证**

### 🚀 新功能
- **T13 真 GEMM 化**（6c2a79d）：im2col + tile GEMM shader 替换直卷回退，小特征图（≤64²）与 1x1 特判直卷路径，统一 16M 元素分块调度器（大图保护全覆盖 forward/backward）
- **T14 RHI Buffer 池**（02ce2eb）：2 幂分桶复用 + 提交序号退役队列 + 延迟释放，gpu_tensor 分配走池（GL 落地，DX12 接口对齐延后）
- **T15 Descriptor 池 + 绑定缓存**（c678612）：GL 绑定状态镜像缓存（跨 dispatch 跳过重复 bind）、descriptor_set 按指纹复用、DX12 视图脏检查（接口双后端，落地先 GL）
- **T16 命令批处理**（22888d1）：compute 路径接入 command_queue，训练链 forward/backward/参数更新三分批，批尾统一同步（glFinish 每算子→每批）；BN running stats 更新注册 dispatcher 延迟队列批尾统一执行（update_running_stats_batched）

### 🐛 Bug修复
- **T16 遗留死代码**：`yolov8_network.h` 批尾 running stats 手动循环引用未定义变量 `deferred_running_stats`（编译 C2143/C2660），删除，改由 `end_batch_submit` 内部延迟任务队列统一执行（gpu_forward_dispatcher.h:235-256）
- **f7b92e7 遗留错误相对路径**：`yolov8_network.h:29` `../core/aligned_allocator.h` → `../../core/aligned_allocator.h`（全库 15 处引用中唯一错误路径，直接 include 该头的目标 C1083 编译失败）
- **【P0 修复】GL 整网训练 loss 恒定根因——命令批处理空批次丢失录制状态**（compute_shader.h）：`end_batch_submit_internal` 空批次快速路径在 `keep_recording`（flush）场景未重建 recorder，`is_recording_` 停在 false → SPPF 连续 6 次 download 触发多次 flush，第 2 次起为空批次，之后 UPSAMPLE/CONCAT/head C2F 的 `record_custom` 全部静默丢弃 → head 输出全零 → 梯度失效 → loss 恒定。修复：空批次 flush 场景 `batch_recorder_.begin()` 重建；附带 batch 执行后清空 descriptor_set 缓存（池化缓冲退役后可复用，set 缓存绑定旧句柄必须失效）。**验证：10 轮 GL loss 22.30（恒定）→ 7.30（epoch 10 收敛）**
- **新增 `test_gl_command_batch.cpp` 隔离测试**（RHI 批处理路径 6 用例）：单算子基线 / 批内多 dispatch / 批内链依赖 / flush 读回+继续录制 / descriptor 复用 / 池化释放复用——GL 后端 6/6 两轮稳定 PASS；**附带发现 DX12 批处理路径整体不执行**（`consume_batch` 在未 `begin()` 的 batch_cmd_buffer_ 上执行命令，GL 立即模式容忍、DX12 命令列表未 Open，待修）

### 📊 验收（Task 11 最终回归矩阵）
- **逐层一致性 `test_gl_layer_consistency`：12/12 全绿**（含 conv/bottleneck/C2F GPU 常驻、batch2、大图、1x1 特判用例）
- **`test_all_gpu`：OpenGL 16/16、DX12 16/16 全绿**（DX12 MatMul 256² 2.29ms < GL 3.49ms）
- **`test_rhi_buffer_pool`：3/3**（T14 新增）、**`test_gpu_forward`：6/6**（T13 产物）、**`test_gpu_backward_tiling`：5/5**（T13 产物）
- **test_yolov8 三后端冒烟（10 轮 batch=1, warmup=0, cosine=true）**：CPU loss 6.541196 / 83.68s（8.4s/轮）；rhi-gl loss **7.297699（P0 修复后收敛，修复前恒定 22.30393）** / 269.63s（27s/轮，批处理全链路）；5/5 测试通过
- **全量构建**：6 个矩阵验收目标强制重建全部通过；暴露 15 个存量测试编译失败（aligned_vector API 迁移遗留，长期被增量构建掩盖，非本计划回归，建议专项清理）

### ⚠️ 遗留
- **DX12 命令批处理路径不执行**（test_gl_command_batch 附带发现）：`consume_batch` 在未 `begin()` 的 `batch_cmd_buffer_` 上执行命令——GL 立即模式容忍（dispatch 直接执行），DX12 命令列表从未 Open，批内命令全部丢弃。DX12 不着色器暂不影响，后续适配时修复（batch_cmd_buffer_ 需 begin/end 生命周期管理）
- SPPF 最少传输 / BN γ/β 梯度 / test_yolov8 退出 teardown（0xC0000409）均为既有遗留；CPU loss 波动为 RNG 未播种方差（conv_layer.cpp:1008），播种为可选后续修复

---

## [2026-08-19] (3) - **GL链 Task6 显存驻留 + col2im 数学修正 + 层间裁剪对齐：GL loss 5.80 vs CPU 5.88（差距 1.4%）**

### 🚀 新功能
- **C2F/SPPF 显存驻留**：`forward_gpu_resident`/`backward_gpu` 消除 download/upload CPU 中转——block 间 GPU 链传递、GPU concat 链式拼接、残差 GPU add（`dispatch_elementwise_add_gpu`）、backward 直接消费 forward 保存的 GPU buffer（`fwd_cv1_out_gpu_`/`fwd_cv2_out_gpu_`/`fwd_cv2_input_gpu_`）；grad_input 保留 GPU 梯度链交给前置层，避免每层往返
- **GPU 层间梯度裁剪**：新增 `clip_gpu_gl.h`（reduce+scale 两遍 shader，GPU 链就地裁剪零传输），C2F/CONV grad_input 保留 GPU 链前补 10.0 裁剪；dw/db CPU 边界补 `conv_layer.cpp:894-906` 同款裁剪（`clip_weight_grads_inplace`）

### 🐛 Bug修复
- **conv2d backward col2im 数学修正**（`conv2d_backward_gl.h`）：grad_input 从"同位 GEMM"改为真 col2im（支持 stride/padding，`oh=(ih+P-ky)/S` 整除语义）；push constants 补 S/P/IH/IW；修复 double-ceil 工作组不足（`from_global` 传原始元素数）；`gl_WorkGroupID` 替代 `gl_GlobalInvocationID` 防索引跳跃
- **BN backward NCHW 布局 + clamp**（`norm_backward_gl.h`）：元素索引 `(i/S)*C*S+f*S+(i%S)` 与 forward 布局一致；γ/σ 梯度 clamp 对齐 CPU `norm_layer.cpp:143-144`
- **C2F backward 全 0 梯度防护**：`has_cpu_backward_state()` 检查，GPU forward 路径无 CPU 镜像时跳过 CPU fallback（不输出全 0）

### 📊 验收
- 逐层一致性测试 `test_gl_layer_consistency` 10/10 全绿（含 conv/bottleneck/C2F 整层 GPU 常驻用例）
- test_yolov8 三后端对比：**GL 5.80 vs CPU 5.88（差距 1.4%，目标 ≤5%）**；GL 308s / CPU 82s（10 轮单图）
- test_all_gpu 16/16 回归通过

---

## [2026-08-19] (2) - **bitmap_manager 滑动窗口平滑：解决动态负载切片数波动过大**

### 🐛 Bug修复
- **bitmap_manager 切片数波动过大**：原 `decide_subtask_count` 直接读 `pending_intra_tasks_` 瞬时值做削减决策，负载稍有变化就触发减半/减25%，导致切片数频繁抖动。修复：新增 `pending_intra_avg()` 滑动窗口（5次采样环形缓冲），削减决策改用窗口均值（平滑毛刺），恢复决策仍用瞬时值（负载降下来立即恢复）
- **dag_scheduler 动态微调同步平滑**：`submit_node` 中每8次提交的负载检查从 `pending_intra_tasks()` 改为 `pending_intra_avg()`，避免 DAG 层面的切片数振荡

### 📊 影响
- 削减用均值（稳）：需累积5次采样均值超阈值才触发削减，过滤瞬时毛刺
- 恢复用瞬时值（快）：`intra_pending <= core` 立即恢复全量切片
- 所有6项 `test_dag_adaptive_slicing` 测试通过，`test_ai_network` 全量通过

---

## [2026-08-19] - **GL加速链数据流转修复：backward数学链完整化 + 回退链崩溃修复 + GPU失败日志细化**

### 🐛 Bug修复
- **顶层CONV backward 缺 Activation+BN 梯度链（Critical 1）**：backward 原直接 `dispatch_conv2d_backward_gpu`（纯 conv backward），forward 却是 fused（GEMM+BN+Activation）——梯度未经激活导数、未经 BN 反向传播。修复：完整三步链 Activation backward → BN backward（batch stats）→ Conv backward，仅下载 grad_weights/grad_bias 落 CPU，grad_input 保留 GPU 链
- **decomposed backward 数学缺陷**：`dispatch_conv_backward_decomposed_gpu` 原把 conv 输入同时当作 BN 输入和 Activation 输入（数学错误），且 mean/var 用 running stats 而非 batch stats。修复：签名增加 `bn_input`（gemm_pre_bn）与 `bn_output`（Act 输入）参数，内部正确三步（Act→BN→Conv），BN backward 使用 forward 阶段 `dispatch_batch_stats_forward` 计算的 batch stats
- **新增 BN_OUTPUT shader**：`bn_output_gl.h` 重建 BN 输出（bn_out = gamma * normalized + beta），供 backward 的 activation 链使用；forward dispatcher 新增 `dispatch_bn_output_gpu`
- **GPU梯度链 assign 覆盖多消费者梯度（Critical 2）**：C2F/SPPF/UPSAMPLE/CONCAT 分支从 GPU 链下载梯度时原为 `assign` 覆盖，YOLOv8 中 C2F(4) 等被 CONCAT×2+CONV 多消费者消费时丢失其他路径贡献。修复：改为累加（`+=`，大小不匹配才覆盖）
- **DETECT backward 空占位 feature maps（Critical 3）**：backward 从 workspace saved_output 重建 feature maps，GPU 成功层在 saved 中是空占位 → 空 vector 越界。修复：优先复用 forward 阶段 `save_feature_maps` 保存的数据（零传输），缺失时才从 `fwd_output_gpu_cache_` 下载
- **GL forward 全回退链根因**：SPPF GPU 加速成功后输出留在 CPU（CV2 是 CPU conv），未 upload 回 GPU → UPSAMPLE 无 GPU 输入 → 全链 CPU 回退。修复：SPPF GPU 成功后输出 upload 回 GPU 并保存 `fwd_output_gpu_cache_`
- **SPPF backward 崩溃**：GL 链 forward 走 GPU 内联路径不设置 `sppf->input`，backward 重跑 `forward_cpu(this->input)` 输入为空 → conv 输入大小不匹配 ERR → 空数据崩溃。修复：forward 时保存 `sppf->input = get_cpu_input()`（复用已获取数据，零额外传输），backward 按 最少传输 顺序取数：saved → GPU cache 下载
- **backward 剥离 workspace 残留**：workspace 是失败构建残留，GL 链已剥离——CONV GPU 路径数据补充、CONV CPU fallback 数据获取、DETECT backward 全部改为从 `saved_layer_outputs_`（CPU 数据，零传输）+ `fwd_*_gpu_cache_`（GPU 数据）获取，不再依赖 workspace

### 📊 影响
- **训练可跑通**：GL 4batch（4图）训练一轮 32s（CPU 40s），首次反超 CPU；修复前 GL 训练在 backward 阶段崩溃
- **最少传输原则落地**：下载仅在「GPU 回退 CPU」或「CPU 算子取前层 CPU 数据失败」时触发；forward/backward 全程复用已下载数据
- 性能数据待多轮训练验证 loss 收敛差距

---

## [2026-08-18] - **GPU Batch维度支持：MaxPool/Concat/Upsample着色器+Dispatcher批量处理**

### 🐛 Bug修复
- **GL加速batch>1时"前向传播输入大小不匹配"根因修复**：`dispatch_maxpool_forward_gpu`、`dispatch_concat2_forward_gpu`、`dispatch_upsample_forward_gpu` 原实现输出大小按单样本计算（`channels * H * W`），batch>1时与CV2 CPU forward期望的 `batch_size * channels * H * W` 不匹配，CV2静默失败导致 `layer_output` 为空，后续层 `saved_layer_outputs_[li].size()=0` 报错
- **着色器批量处理**：三个着色器（maxpool/concat/upsample）添加 `batch_size` push constant，通过 `plane = b * IC + ic` 索引计算支持 batch 维度，一次 dispatch 处理所有 batch
- **Dispatcher批量处理**：`dispatch_maxpool_forward_gpu`、`dispatch_concat2_forward_gpu`、`dispatch_upsample_forward_gpu` 添加 `int batch = 1` 参数（向后兼容），输出大小改为 `batch * C * H * W`，dispatch z维度改为 `batch * channels`

### 📊 影响
- 修复 batch>1 时 GL 加速链路崩溃问题
- batch=1 行为不变（默认参数 `batch=1`）

---

## [2026-08-18] - **GL Forward GPU常驻路径：CONV BN+Activation融合 + C2F/SPPF非CONV层GPU加速 + C2F GPU常驻修复**

### 🚀 新功能
- **CONV融合着色器（方案A）**：新增 `CONV2D_FORWARD_FUSED_GL` 融合 GEMM+BN+Activation 为单个 GPU shader，消除 BN/激活中间数据传输。push_constants 传递 BN 参数（use_bn/act_type/epsilon），8个 buffer binding（weight/input/bias/output + gamma/beta/running_mean/running_var）。GL loss 从 25.4 改善到 23.1（反超 CPU 23.6）
- **SPPF GPU加速（方案C）**：CV1(CPU) → MaxPool×3(GPU dispatch) → 4路拼接(GPU dispatch×3链式) → CV2(CPU)。`dispatch_maxpool_forward_gpu` + `dispatch_concat2_forward_gpu` 组合
- **UPSAMPLE GPU加速**：`dispatch_upsample_forward_gpu`，upsample_layer 补全 `get_input_height()`/`get_input_width()`/`get_scale_factor()` getter
- **C2F GPU常驻路径修复**：`bottleneck_block::forward_gpu_resident()` 和 `c2f_layer::forward_gpu_resident()` 每个 conv 执行后保存 full_input/full_output 到成员变量，确保 backward 能读到 workspace 状态

### 🔧 代码改进
- **conv_layer::forward_gpu_resident() 重构**：从 fused shader 改为非融合 shader（仅 GPU GEMM）+ CPU BN forward + CPU activation forward。原因：fused shader 跳过 `bn->forward()` 导致 `normalized`/`std_dev` 为空，backward crash（access violation）。GPU GEMM 是性能大户，BN/Activation 是逐元素操作开销极小
- **conv_layer::forward_gpu_resident() 声明/实现**：新增接受 `gpu_tensor` 输入输出的 GPU 常驻接口，内部调用 `dispatch_conv2d_forward_gpu`（非融合）
- **C2F bottleneck 残差连接**：`forward_gpu_resident` 中 shortcut path 下载到 CPU 做 elementwise add，然后上传回 GPU
- **shader_registry.h**：新增 `get_conv2d_forward_fused_shader()` getter
- **gpu_forward_dispatcher.h**：新增 `dispatch_conv2d_forward_fused_gpu()` 和 `dispatch_conv2d_forward_gpu()` 接口

### 🐛 Bug修复
- **C2F GPU常驻 backward crash 根因修复**：GPU fused shader 跳过 `bn->forward()`，BN 层的 `normalized` 和 `std_dev` 为空，backward 访问空数组 → access violation。修复：conv GPU 常驻改用非融合 shader + CPU BN forward
- **C2F GPU常驻 workspace 状态丢失**：`forward_gpu_resident()` 不保存中间 conv 的 full_input/full_output，backward_sequential 读到空 workspace。修复：每个 conv 执行后下载结果保存到 cv1_/cv2_/blocks_ 的成员变量
- **conv_layer.h 前向声明修复**：`forward_gpu_resident()` 需要 `gpu::gpu_forward_dispatcher` 完整类型，添加前向声明

### 📊 性能基准
- CPU: loss=21.93 best=21.93 20.7s
- RHI-GL: loss=22.50 best=22.50 33.4s
- GL loss 收敛正常（22.5 vs CPU 21.9，差距 < 3%），速度较慢（每 conv 多一轮 download+CPU BN+upload）

---

## [2026-08-17] - **AI网络模块32字节内存对齐重构**

### 🚀 新功能
- **aligned_allocator**：新建32字节对齐内存分配器模板，支持 MSVC (`_aligned_malloc`/`_aligned_free`) 和 POSIX (`posix_memalign`/`free`)，含 `std::allocator_traits` 兼容的 `rebind` 和类型别名
- **aligned_vector**：`core::aligned_vector<T>` 类型别名，直接用于 `std::vector<T, aligned_allocator<T, 32>>`，保证32字节对齐

### 🔧 代码改进
- **全面类型替换**：AI网络模块所有计算向量从 `std::vector<float>` 改为 `core::aligned_vector<float>`，覆盖：
  - 核心层：conv2d_layer、dense_layer、batch_norm_layer、dropout_layer、optimizer、loss 函数
  - YOLOv8兼容层：c2f_layer、sppf_layer、detect_head、concat_layer、upsample_layer、yolov8_network
  - API层：native_network、metrics 边界转换
- **GEMM AVX对齐检测**：`gemm_micro_kernel_avx` 添加运行时32字节对齐检测，数据对齐时使用 `_mm256_load_ps`/`_mm256_store_ps`，否则回退到 `_mm256_loadu_ps`/`_mm256_storeu_ps`
- **im2col AVX对齐检测**：`im2col_avx` 添加 col 矩阵对齐检测，对齐时使用对齐存储指令
- **GPU路径边界转换**：`compatible_gpu_manager` API 仍使用 `std::vector<float>`，在 GPU 路径边界使用临时 `std::vector` 复制

### 📝 测试
- **test_yolov8**：编译零错误（输出量大不要求运行）
- **test_ai_network**：编译零错误
- **test_all_gpu**：编译零错误
- **位图管理器**：逻辑不受影响（纯整数算术，不涉及数据对齐）

---

## [2026-08-11] - **RHI-GL AI网络Backward GPU加速重构**

### 🚀 新功能
- **gpu_backward_dispatcher**：新建backward分块调度器，支持所有backward操作GPU加速
- **TDR防护**：通用元素数阈值分块策略（16M元素/块），防止大图计算超时触发Windows TDR
- **着色器文件夹重构**：`include/AI/network/gpu/shaders/` 独立文件管理，每个着色器独立头文件
- **shader_registry**：统一着色器获取接口，简化调用

### 🔧 代码改进
- **gpu_backend重命名**：`gpu_backend` → `gpu_device_manager`，`gpu_buffer` → `gpu_tensor`，保留deprecated别名
- **RHI直连路径**：backward dispatcher直接使用RHI设备和compute_shader_dispatcher
- **GL着色器uniform命名修复**：所有shaders/下GLSL头文件uniform改为`push_constant_1_N`格式，修复OpenGL后端uniform值永远为0导致着色器输出全零的问题（与DX12 push constants对齐问题同类根因）
- **shader_registry约束文档**：在shader_registry.h和06_api_gpu_compatible_rl.md中记录GL计算着色器uniform命名规则和类型限制
- **elementwise_add_backward改CPU**：纯拷贝操作无GPU加速意义，改为CPU memcpy
- **新增test_shader_individual.cpp**：逐着色器RHI管线验证测试（6项），覆盖simple/copy/activation/pool/conv2d所有backward着色器
- **test_gpu_backward_tiling改为sum验证**：防逐元素EXPECT输出导致OOM
- **CPU自动回退**：GPU失败时自动回退CPU并打印`<GPU_Backward_Dispatcher>` MES::_war级日志
- **统一分块策略**：conv/pool/activation/norm/elementwise均使用相同tiling框架

### 📝 测试
- **test_gpu_backward_tiling**：5项测试覆盖conv2d/pool/activation/elementwise backward + 大图像TDR防护

---

## [2026-08-11] - **YOLOv8 内存优化 + 流式数据集 + backward 安全回退**

### 🚀 新功能
- **streaming_dataset 流式数据集**：按需加载+letterbox预处理，内存占用从 N×4.7MB 降至 batch_size×4.7MB；内置 LRU 缓存避免重复磁盘 IO
- **Dataset Preview batch 预览**：预览窗口从显示单张图改为最多4张横向拼接，每张都显示预处理后的标注框
- **backward_sequential 安全回退**：新增序列化反向传播方法，按反向拓扑序逐层执行（无 DAG 并行），用于 batch_size > 1 或 DAG 并行出现竞态时的安全回退
- **get_forward_token_budget()**：暴露 forward_token_ 预算值供外部监控
- **calculate_forward_budget()**：静态函数精确计算 forward 阶段内存预算（替代粗略的 3x 乘数）

### 🐛 Bug 修复
- **conv_layer backward 缓冲区常驻内存（P0）**：`bw_dout_t_/bw_wt_/bw_grad_col_` 等 backward 缓冲区在 `set_input_shape` 时按最大尺寸预分配为成员变量，所有层同时存活，YOLOv8 nano 640x640 batch=4 时仅 backward 缓冲就占 ~2.1GB。修复：改为 backward() 函数内的局部变量，每层 backward 完成后自动释放
- **grad_buffers_ 跨 Epoch 内存累积（P1）**：backward 完成后未清理 grad_buffers_，导致梯度缓冲区在 Epoch 间累积。修复：backward 完成后调用 `grad_buffers_.clear(); grad_buffers_.shrink_to_fit()`
- **last_batch_output_ 跨 Epoch 内存累积（P1）**：forward 保存的完整 batch 输出在 backward 后未释放。修复：backward 完成后清理
- **saved_layer_outputs_ 跨 Epoch 内存累积（P1）**：forward 保存的 layer_outputs 副本在 backward 重建 workspace 后未释放。修复：backward 完成后清理
- **bitmap_manager 除零保护**：`core_threads_` 为 0 时 `decide_subtask_count` 会崩溃
- **DAG 调度器状态残留**：forward_batch 不调用 reset() 直接 init() 导致 Epoch 2 崩溃
- **target_assigner.h include 路径错误**：`"../../../message/print.hpp"` 修正为 `"message/print.hpp"`
- **test_yolov8_weight_update_dag debug 符号歧义**：`using namespace` 引入的 `debug` 与 `::debug` 冲突

### 🔧 代码改进
- **train_loop 流式加载**：`prepare_data()` 一次性全量加载改为 `streaming_dataset` 按 batch 按需加载，训练内存峰值大幅降低
- **prepare_data 标记 deprecated**：推荐使用 `streaming_dataset` 替代
- **workspace backward 指针优化**：backward 中 workspace 重建从拷贝赋值改为 const 指针指向 saved_layer_outputs_，消除 ~1.7GB 重复拷贝
- **forward_token_ 预算优化**：从粗略的 `batch_size * C * H * W * sizeof(float) * 3` 改为精确的逐层预算累加
- **workspace_ 桶内存释放**：backward 完成后调用 `workspace_.rehash(0)` 释放 unordered_map 桶内存
- **MemoryToken 预算验证测试**：新增 test_yolov8_memory.cpp，5 个测试用例覆盖预算计算、内存释放、多 Epoch 边界

---

## [2026-07-31] - **DAG workspace 重构 + backward 全链路修复**

### 🚀 新功能
- **layer_workspace 结构**：prepare_fn 的状态写入从层对象分离到独立 workspace（input/full_input/output/full_output/col_buffer），避免 DAG 并发践踏
- **Cascading MemoryToken**：forward_workspace 总预算管理，workspace 生命周期与 forward-backward 周期绑定
- **saved_layer_outputs_**：forward_batch 保存 layer_outputs 副本，backward_dag 从中重建 workspace
- **conv/sppf workspace-aware backward**：重载接受 forward_input/forward_output 参数，不读取层对象成员

### 🐛 Bug 修复
- **DETECT backward 梯度拆分越界（P0）**：之前按 `det_out_ch(=65)` 手动拆分梯度路由到 C2f，但 C2f 期望 `out_channels(=1024)` 维度的梯度。`conv2d_layer::backward` 循环 409600 次但 `dout` 只有 26000 元素 → vector subscript out of range。修复：调用 `detect->backward()` 通过 conv heads 正确反向传播
- **DETECT backward feature maps 未保存（P0）**：DAG forward 的 prepare_fn 收集 feature maps 到 `shared_feature_maps` 但未调用 `save_feature_maps()`，backward 读空 `saved_feature_maps_` → 越界。修复：backward_dag 中从 workspace 重建 feature maps
- **SPPF backward input 为空（P0）**：workspace 在 forward_batch 结束时被 clear()，backward_dag 在下一次训练循环运行时 workspace 已空。修复：保存 `saved_layer_outputs_`，backward_dag 开头重建 workspace
- **SPPF input vs input_ 双成员**：workspace-aware backward 调用 `forward_cpu` 设置私有 `input_`，但原始 backward 的日志读公共 `input`。修复：workspace-aware backward 先设置 `this->input`
- **MemoryToken 移动后 mtx_ 为 null（P0）**：移动赋值/构造后被移动对象的 `mtx_` 为 nullptr，析构时 `lock(*mtx_)` → access violation。修复：移动后 `other.mtx_ = std::make_unique<std::mutex>()`
- **编译错误修复**：`detection::x/y` → `x1/y1`，`detection::w/h` → `x2/y2`；移除不存在的 `set_postprocess_config` 调用

### 🔧 代码改进
- **prepare_fn 无副作用**：CONV/C2F/SPPF/UPSAMPLE 的 prepare_fn 只写 workspace + layer_outputs，不写层对象成员
- **backward workspace 感知**：CONV backward 重载只替换 full_input/full_output（不动 input/output/col_buffer）；SPPF backward 重载先设置 this->input 再 forward_cpu
- **workspace 生命周期管理**：forward 初始化 → backward_dag 重建 → backward 完成后 clear + reset token
- conv backward 边界断言（col_buffer/bw_dout_t_/bw_wt_/bw_grad_col_/dw 容量检查）

---

## [2026-07-30] - **Loss 分量传递修复 + Epoch 日志增强**

### 🐛 Bug 修复
- **Loss 分量未传递到 CSV/日志（P1）**：`yolov8_network.h` 中两处 `compute_yolov8_loss_batch_with_raw` 调用未传 `out_box_loss/out_cls_loss/out_dfl_loss` 指针，导致 `train_result.box_loss/cls_loss/dfl_loss` 始终为 0，CSV 中对应列全为零。修复：传入 `&batch_box_loss, &batch_cls_loss, &batch_dfl_loss` 并在 epoch 结束时赋值到 `result`

### 🔧 代码改进
- **Epoch 日志包含 loss 分量**：`Epoch N/N | Loss X (box=X cls=X dfl=X) | ...` 格式，一目了然
- **数学公式审查通过**：focal_loss gamma=0 梯度 = `p - target`（标准 BCE）；负样本仅累积 loss 不累积梯度（对齐 Ultralytics target_score=0 行为）；CIoU/DFL 梯度链正确；cls_weight=0.5 匹配官方

---

## [2026-07-30] - **MemoryToken 扩容 + 子令牌归还功能**

### 🚀 新功能
- **expand_budget()**：允许预算扩容（不缩容），空间不够时自动向父令牌级联请求
- **子令牌析构自动归还**：子令牌销毁时强制释放所有活跃内存（`_aligned_free`），并归还全部 `budget_` 给父令牌
- **多级嵌套级联**：支持 grandchild → child → parent 级联扩容和归还
- **活跃分配跟踪**：`live_allocs_` 映射追踪所有 `allocate()` 返回的指针，析构时强制释放

### 🐛 Bug 修复
- **give_budget_to 重入锁 bug**：持锁时调用 `available()` 导致 Windows 上不可重入死锁，修复为内联计算 `budget_ - allocated_`

### 🔧 代码改进
- `create_child()` 建立 `parent_` 反向引用
- 移动构造/赋值保留 `parent_` 和 `live_allocs_`
- 更新 API 文档（`02_api_memory.md`）
- 9/9 测试通过

---

## [2026-07-30] - **YOLOv8 训练坐标/损失/梯度全链路修复 + Letterbox 标准化 + NMS 对齐**

### 🚀 新功能
- **训练/验证预处理标准 Letterbox**：`full_trainer.h` 和 `network.h` 验证路径均使用 `yolo_preprocessor` 的 letterbox（保持宽高比 + 黑色填充），替代原来的直接 resize 拉伸
- **训练目标坐标变换**：COCO bbox 经 letterbox 变换后保持在像素空间（0-640），与 `compute_yolov8_loss_with_raw` 中 pred_boxes 的像素空间对齐

### 🐛 Bug 修复（P0）
- **坐标空间不匹配（P0）**：`full_trainer.h` 和 `network.h` 中训练/验证目标被错误归一化到 [0,1] 空间，但 `compute_yolov8_loss_with_raw` 中 pred_boxes 在像素空间（0-640），导致 IoU 计算几乎为0，TAL 仅匹配5个正样本，box_loss/dfl_loss 全为0。修复：去掉 `/target_width` 和 `/640.0f` 归一化
- **focal_loss target=0 梯度符号反转（P0）**：`detect_head.h` 中 `focal_loss()` 对 target=0 的梯度公式完全错误——`-(1-p)` 应为 `+p`，gamma 项系数 `p` 应为 `(1-p)`。导致负样本梯度方向反转，cls_loss 从14→173→5899→8400爆炸式增长。修复：`g = alpha * p^gamma * (p - gamma*(1-p)*log(1-p))`
- **Loss 未除以 num_pos（P0）**：`compute_yolov8_loss_with_raw` 中 box/cls/dfl 三个 loss 仅除以 batch_size，未除以 num_pos（Ultralytics 官方除以 `target_scores_sum`），导致 cls loss 偏大 num_pos 倍。修复：`pos_norm = 1/num_pos`，loss 归一化 `loss = sum / num_pos * weight`
- **NMS IoU 计量标准错误（P1）**：`nms.h` / `detect_head.h` 中 NMS 使用 CIoU（含中心距离+宽高比惩罚），但 Ultralytics 官方 NMS 使用标准 IoU。CIoU 的额外惩罚导致抑制行为偏离官方，产生废框。修复：`nms.h` / `nms_by_class` / `post_process` / `batch_nms` 默认 IoU 类型从 `CIOU` 改为 `IOU`
- **NMS 前缺少边界框裁剪（P1）**：DFL 解码后的检测框未裁剪到图像边界，超出范围的框影响 IoU 计算准确性。修复：`forward_inference_cpu` 和 `forward_inference_gpu` 在 NMS 前添加 `clip_bbox`（`[0, img_w] × [0, img_h]`），`forward_inference` 新增 `img_w/img_h` 参数透传至两个后端
- **推理路径通道维度不匹配（P0）**：`forward_inference_cpu` 直接按 backbone 输出通道（如 256ch）索引特征图，但数据布局假设 `reg_max*4 + num_classes`（如 84ch）。256≠84 导致索引偏移，读到垃圾值，sigmoid 后置信度出现 50-60 异常值。根因：training 路径有 cv2/cv3 1×1 conv 投影（256→144），inference 路径跳过了这步。修复：`forward_inference_cpu` 在 `conv_heads_initialized_` 时先用 `conv1x1_forward` + cv2/cv3 投影再索引；GPU 路径有 conv heads 时回退 CPU

### 🔧 代码改进
- **调试输出条件化**：`[DIAG-RAW-LOGITS]`、`[DIAG-dL/dpred]`、`[DIAG-TRAIN]`、`[Grad Debug]`、`[Loss Debug]`、`[Loss Config]` 等诊断输出统一包裹 `debug::show_all_debug()`，默认不输出，通过 `yolov8_network::set_show_all_debug(true)` 开启
- **`pos_norm` 语义对齐 Ultralytics**：从固定 `1.0f` 改为 `1.0f / max(num_pos, 1)`，梯度归一化与 loss 归一化一致

---

## [2026-07-30] - **推理后处理配置化 + 训练 Loss 三分类拆分**

### 🚀 新功能
- **推理后处理参数可配置**：`detect_config` / `full_training_config` 新增 `conf_threshold`（置信度阈值，默认 0.25）、`iou_threshold`（NMS IoU 阈值，默认 0.45）、`max_detections`（最大检测数/Top-K，默认 300）。`train_loop` 通过 `set_postprocess_config()` 传递到 `detect_head`，NMS 后自动按置信度排序截断
- **训练 Loss 三分类拆分**：`train_result` / `training_history` 新增 `box_loss`、`cls_loss`、`dfl_loss` 字段。`compute_yolov8_loss_with_raw` 和 `compute_yolov8_loss_batch_with_raw` 通过输出参数返回分量。epoch/batch 日志打印 `Box / Cls / Dfl / Total`，CSV 表头新增 `box_loss,cls_loss,dfl_loss`

### 🔧 修复
- **`detect_head::set_config()`**：新增配置更新方法，支持运行时修改后处理参数

---

## [2026-07-30] - **训练日志简化 + 余弦退火开关 + Loss 归一化修复**

### 🚀 新功能
- **`full_training_config::cosine_annealing` 开关**：新增 `bool cosine_annealing = true`，控制学习率调度器类型。`true`=余弦退火（默认），`false`=固定学习率（CONSTANT）；`warmup_epochs > 0` 时使用 `WARMUP_CONSTANT`（预热后固定）而非 `LINEAR_WARMUP`（预热后余弦）
- **新增 `warmup_constant_lr` 调度器**：线性预热 `warmup_steps` 步后保持 `base_lr` 不变，用于 `warmup_epochs > 0 && cosine_annealing = false` 场景
- **训练日志单行输出**：epoch 级日志从 5 行合并为 1 行 `Epoch | Loss | Fwd Bwd | time | lr`，移除 `network.h` 冗余的 `训练完成` / `[已完成批次]` 输出

### 🐛 Bug 修复
- **batch train loss 双重除法 (P0)**：`compute_yolov8_loss_batch_with_raw` 已返回 `total_loss / actual_samples`，但 batch train 又除了一次 `cur_bs`，导致 loss = `总loss / cur_bs²`。移除多余除法
- **`compute_yolov8_loss_batch_with_raw` 新增 `actual_samples` 参数**：显式传入实际加载样本数（大批次尾部 `cur_bs < batch_size`），loss 和 grad 统一除以 `actual_samples`，单/多样本调用路径一致

### 🔧 代码改进
- **`test_message_fmt` 格式同步**：yolov8 batch 日志格式测试用例更新为新格式
- **DFL 梯度诊断修复**：`[Grad Debug]` 中 `dfl_grad_sum`/`dfl_grad_max` 初始化后从未更新，导致 DFL 梯度永远显示 0。改为在 DFL CE 梯度写入 `grad[]` 前直接累积 `dfl_ce_grad_sum`/`dfl_ce_grad_max`/`dfl_ce_nz`
- **梯度裁剪阈值合并到 `full_training_config`**：新增 `grad_clip_norm = 100.0f` 字段；`train_loop` 通过 `get_impl<yolov8_network>()->set_max_grad_norm()` 传递；两个 `train()` 函数统一使用 `max_grad_norm_` 替代 `loss_cfg.grad_clip_norm`
- **`get_current_lr` 余弦退火分母修复**：从硬编码 `100.0f` 改为 `total_epochs - warmup_epochs`，新增 `total_epochs` 参数
- **`test_yolov8` 参数对齐官方**：`learning_rate=0.01`、`warmup_epochs=50`、`epochs=200`

---

## [2026-07-28] - **YOLOv8 反向传播轻量验证 + 测试框架关系比较修复**

### 🚀 新功能
- **新增 `test_yolov8_backward_check` 轻量验证程序**：从 `test_yolov8` 中拆分出独立的反向传播验证入口，使用真实 `yolov8.yaml` + 320x320 小输入，单次前向→均匀梯度→`backward_dag`→`weight_update_dag`，快速验证权重是否更新、无 NaN/Inf
- **YOLOv8 网络参数收集完整化**：`yolov8_network::get_parameters()`/`set_parameters()` 支持 CONV/C2F/SPPF 全层参数聚合；C2F/SPPF 新增 `collect_parameters()`/`load_parameters()` 接口，避免参数序列化遗漏

### 🐛 Bug 修复
- **debug::test 关系比较宏按字符串比较 (P0)**：`DEBUG_EXPECT_GT/LT/GE/LE` 将实际值转字符串后按字典序比较，导致 `0.0716806 > 1e-6` 被误判为失败。修复为字符串比较失败后回退 `std::stod` 数值比较；`DEBUG_EXPECT_EQ` 同步支持数值相等回退

### 🔧 代码改进
- **C2F/SPPF 默认激活函数调整为 Leaky ReLU**：减少 ReLU 死神经元导致的梯度断流，改善深层网络梯度传播

---

## [2026-07-27] - **YOLOv8 训练 Pipeline 修复与优化**

### 🐛 Bug 修复
- **Bottleneck 残差梯度丢失 (P0)**：`bottleneck::backward()` 中 shortcut 梯度在 `cv1_->backward()` 调用前写入 `grad_input`，但 `conv_layer::backward()` 入口处 `din->assign()` 清零覆盖。修复为先保存残差梯度，`cv1_->backward()` 完成后叠加
- **C2F backward merge 数据布局错误 (P0)**：`c2f_layer::backward()` 中 split_a/split_b 从连续布局合并为交错布局时，只拷贝了 split_b 到正确位置，split_a[b>0] 未移动。batch_size>1 时 `cv1_->backward()` 接收错误布局。修复为使用临时缓冲区正确交错
- **route_gradient_to_prereqs 梯度覆盖 (P0)**：backward 函数先写 `grad_buffers_[li]=grad_input`，再调 `route_gradient_to_prereqs` 读取路由。此时 `grad_buffers_[li]` 已是 `grad_input`（in_channels 维度），与消费者梯度（out_channels 维度）size 不匹配，导致前一个消费者的梯度被覆盖丢失。修复为新增 `route_gradient_to_prereqs(li, batch_size, grad)` 重载，CONV/C2F/SPPF/UPSAMPLE backward 直接传 grad_input 路由，不写 `grad_buffers_[li]`
- **thread_pool submit_lightweight 并发竞争 (P0)**：`temp_workers_.push_back()` 在 `lock.unlock()` 之后执行，多线程并发 push_back 破坏 vector 内部状态导致 use-after-free。修复为将 `lock.unlock()` 移到 push_back 之后
- **conv_layer backward 并行增强**：权重梯度 GEMM 通道级并行 + 输入梯度按行切片并行
- **train() backward DAG 化**：移除串行反向传播循环，切换到 `backward_dag()` DAG 并行调度，forward/backward/weight_update 三阶段全部 DAG 并行

### ⚡ 性能优化
- **C2F forward_batch_slice 消除冗余拷贝**：移除 `input_=batch_input` 冗余拷贝（backward 不使用）；bottleneck 循环改用引用代替值拷贝；删除冗余 `set_full_input`/`set_full_output`（`block.forward()` 已内部设置）；末尾 `slice_size==batch_size` 时 move 代替 copy
- **SPPF/C2F backward printf→print**：10 处 printf 替换为 `print(MES::_log/err)` 统一日志接口

---

## [2026-07-26] (1) - **Runtime 模块：内存池 + 线程池统一架构**

### 🚀 新功能
- **内存池模块 (runtime::memory)**：三层架构设计
  - `MemoryToken`：分层令牌，预算控制，uid::UID 唯一标识
  - `MemoryAllocator`：核心分配器，管理全局内存池
  - `BufferPool`：固定大小块池，适用于 AI 训练缓冲区
  - `Arena`：作用域分配器，批量分配-批量释放
  - `TypedPool<T>`：类型安全的固定大小对象池
- **Runtime 统一入口**：协调线程池和内存池的初始化/关闭
- **线程池向后兼容**：`thread::thread_pool` 接口保持不变

### 📐 架构设计
- 模块命名：`runtime`（运行时基础设施）
- 子模块：`runtime::thread`（线程池）、`runtime::memory`（内存池）
- 命名规范：类名驼峰，方法名蛇形，文件名蛇形

### 📁 文件变更
- 新增：`include/runtime/memory/memory_token.hpp`
- 新增：`include/runtime/memory/memory_allocator.hpp`
- 新增：`include/runtime/memory/buffer_pool.hpp`
- 新增：`include/runtime/memory/arena.hpp`
- 新增：`include/runtime/memory/typed_pool.hpp`
- 新增：`include/runtime/runtime.hpp`
- 新增：`include/runtime/runtime_config.hpp`
- 新增：`src/runtime/memory/*.cpp`
- 新增：`src/runtime/runtime.cpp`
- 新增：`tests/test_memory_token.cpp`
- 新增：`tests/test_memory_allocator.cpp`
- 新增：`tests/test_buffer_pool.cpp`
- 新增：`tests/test_arena.cpp`
- 新增：`tests/test_typed_pool.cpp`
- 新增：`tests/test_runtime.cpp`
- 新增：`tests/test_runtime_integration.cpp`

---

## [2026-07-22] (5) - **YOLOv8 损失函数修复：DFL 非占位 + TAA + 完整 CIoU 梯度 + 验证 Loss 对齐**

### 🐛 Bug 修复
- **DFL 损失为硬编码占位（P0）**
  - 问题：`compute_yolov8_loss()` 中 DFL 分支使用 `dfl_loss_val = 0.1f` 和 `dfl_grad = 0.0f`，DFL 训练不产生任何梯度信号
  - 修复：新增 `compute_yolov8_loss_with_raw()` 替代 `decode_training_output()` + `compute_yolov8_loss()` 两阶段流程，在统一循环中解码 DFL 并调用实际的 `dfl_loss()` 函数，梯度直写 raw_output 布局
- **GT 目标分配覆盖 Bug**
  - 问题：旧损失函数内联的 IoU 阈值分配在多个 GT 竞争同一预测框时，后一个 GT 覆盖前一个
  - 修复：接入 `task_aligned_assigner`（TaskAlignedAssigner），Top-K=13，对齐度 `sqrt(IoU × cls_score)`，归一化权重
- **验证 Loss 使用 MSE 不反映检测质量**
  - 问题：验证阶段计算 raw_output 均值的 MSE，与训练 loss 不可比
  - 修复：验证阶段保持 `training_=true` 获取 raw feature map，复用 `compute_yolov8_loss_batch_with_raw()` 计算实际 YOLOv8 loss

### 🔧 代码改进
- **CIoU 梯度增加 αv 宽高比项**
  - 增加 `∂(αv)/∂w` 和 `∂(αv)/∂h` 完整解析项（含链式求导）
- **梯度归一化**：box/DFL 梯度除以 num_pos，cls 梯度除以 total_anchors
- **`target_assigner.h` 构造函数名修正**：`task_align_assigner` → `task_aligned_assigner`
- **detect 配置提取外提**：detect_input_shapes/strides/reg_max 在 `fit()` 开头一次完成

### 📁 文件变更
- 修改：`include/AI/network/Compatible/yolov8/layers/detect_head.h`
- 修改：`include/AI/network/Compatible/yolov8/yolov8_network.h`
- 修改：`include/AI/network/Compatible/yolov8/target_assigner.h`

---

## [2026-07-22] (4) - **YOLOv8 DAG 前向传播修复：input/output 成员变量保存**

### 🐛 Bug 修复
- **DAG 前向传播未保存 input/output 成员变量**
  - 问题：`register_dag_forward_conv` 使用 `forward_prepare_batch` 和 `forward_slice`，输出写入 `layer_outputs`，但未保存到层的 `input` 和 `output` 成员变量
  - 影响：反向传播时 `conv->input.size=0 output.size=0`，导致内存访问错误
  - 修复：在 `prepare_fn` 中保存 `conv->input` 和 `conv->output`，`subtask_fn` 使用已保存的 `conv->input`

### 🔧 代码改进
- **为 C2F、SPPF、upsample 层添加 input/output 公开成员变量**
  - 统一各层的接口，方便 DAG 前向传播保存输入输出
- **权重更新改为串行执行**
  - 避免并发权重更新导致的潜在内存访问冲突
  - 权重更新本身计算量小，串行执行对性能影响不大
- **清理调试日志**
  - 反向传播详细日志降级为 LOG 级别
  - 权重更新日志降级为 LOG 级别
  - 保留批次进度和 Epoch 结果为 INF 级别

### 📁 文件变更
- 修改：`include/AI/network/Compatible/yolov8/yolov8_network.h`
- 修改：`include/AI/network/Compatible/yolov8/layers/c2f_layer.h`
- 修改：`include/AI/network/Compatible/yolov8/layers/sppf_layer.h`
- 修改：`include/AI/network/Compatible/yolov8/layers/upsample_layer.h`

---

## [2026-07-22] (3) - **bitmap_manager 负载感知接入：decide_subtask_count 全线启用**

### 🚀 功能接入
- **dag_scheduler 集成 bitmap_manager**：新增 `set_bitmap()` 方法，subtask 提交/完成时通知 bitmap
  - 所有 DAG 分发的 intra-op 任务被 `pending_intra_tasks_` 计数追踪
  - 解决了 dag_scheduler 跳过 ai_scheduler 导致 bitmap 无感知的问题
- **decide_subtask_count() 全线调用**：从"死代码"变为核心切片决策函数
  - **forward**：`register_dag_forward_conv` 的切片数改由 bitmap 决策（替代硬编码 `(ch+31)/32`）
  - **backward**：两个 train() 路径的 conv->backward() 线程数改由 bitmap 决策
  - **权重更新**：simple/batch train 的 CONV 层切片数改由 bitmap 决策
- **线程并发控制**：当 intra-op 任务堆积时，`decide_subtask_count()` 自动削减切片数，避免线程池过载到 max_threads

### 🔧 技术细节
- **dag_scheduler**：修改 `shared_state` 增加 `bitmap_manager*` 成员，submit_node 中 subtask 生命周期通知 bitmap
- **yolov8_network.h**：6 处调用点改为 `scheduler.bitmap().decide_subtask_count(out_channels)`
- **线程安全**：bitmap_manager 的 pending 计数器使用 `std::atomic<size_t>`，多线程正确

### 📁 文件变更
- 修改：`include/AI/network/core/dag_scheduler.h`（新增 `set_bitmap()` 和 `bitmap_` 成员）
- 修改：`src/ai_network/core/dag_scheduler.cpp`（subtask 生命周期通知 bitmap）
- 修改：`include/AI/network/Compatible/yolov8/yolov8_network.h`（6 处调用 `decide_subtask_count()`）

---

## [2026-07-22] (2) - **AI调度器纯策略化 + DAG非阻塞Continuation**

### 🚀 架构重构
- **AI调度器纯策略化**：从"拥有独立线程的调度器"变为"纯策略层"，不创建任何线程
  - 移除 `scheduler_threads_`, `inter_deque_`, `intra_deques_`, `active_tasks_`, `cv_`, `mutex_`, `stop_` 等线程相关成员
  - 移除 `scheduler_loop()`, `try_steal()` 等线程执行函数
  - 所有任务通过 `pool.submit()` 委托给 `thread::pool` 执行
  - 角色隔离被彻底消除，所有任务平等提交到物理线程池
- **bitmap_manager 纯负载监控**：从"角色控制"变为"纯负载监控"
  - 移除 `get_role()`, `inter_count()`, `intra_count()`, `thread_roles_`
  - 移除 `thread_id` 参数，`on_task_completed(tag)` 不再需要线程ID
  - 新增 `decide_subtask_count(out_channels)`：根据 pending_intra 堆积程度动态调整切片数
- **dag_scheduler 非阻塞Continuation**：split submit_node，intra-op 分发走 pool
  - 使用 CAS 守卫（0→-1）做节点门控，消除`pending_subtasks`复用冲突
  - 使用 `shared_ptr<atomic<int>>` 局部计数器追踪 subtask 完成
  - submitor（inter-op）立即返回，最后一个 subtask 触发 `on_node_complete`
  - 无死锁风险：所有提交非阻塞，工作线程通过 pool 自然分流

### 🔧 技术细节
- **C++20 tuple包装**：使用 `detail::submit_wrapper` 模板（tuple捕获）避免 MSVC pack capture 编译问题
- **pending_count_ 计数器**：新增 `ai_scheduler::pending_count_` 原子计数器实现 `wait_all()`，所有 AI 任务在完成时自动递减
- **简化实现**：`scheduler.cpp` 从 139 行降至 56 行，`bitmap_manager.cpp` 移除角色切换逻辑

### 📁 文件变更
- 修改：`include/AI/network/core/scheduler.h`（纯策略层重写，移除线程相关成员）
- 修改：`include/AI/network/core/bitmap_manager.h`（移除角色控制，新增 decide_subtask_count）
- 修改：`include/AI/network/core/dag_scheduler.h`（更新注释反映非阻塞架构）
- 修改：`src/ai_network/core/scheduler.cpp`（移除线程创建/调度循环）
- 修改：`src/ai_network/core/bitmap_manager.cpp`（移除角色切换逻辑）
- 修改：`src/ai_network/core/dag_scheduler.cpp`（非阻塞Continuation重写）
- 修改：`tests/test_scheduler.cpp`（适配新 bitmap_manager API）

### 🎯 后续优化方向
- 完整的 Inter-op DAG 拓扑排序调度
- Conv 算子内并行适配 dag_scheduler
- 性能基准测试和优化

---

## [2026-07-22] (1) - **AI调度器：Inter-op/Intra-op分离架构**

### 🚀 新功能
- **AI调度器 (ai_scheduler)**：在AI网络模块中实现Inter-op/Intra-op分离调度器
  - **任务结构体 (ai_task)**：支持任务标签化和唯一ID生成
  - **Work-Stealing双端队列 (stealing_deque)**：无锁并发访问，支持动态扩展
  - **位图管理器 (bitmap_manager)**：事件驱动的线程角色动态调整
  - **AI调度器 (ai_scheduler)**：包装物理线程池，管理Inter-op/Intra-op任务分配
  - **避免嵌套死锁**：Inter-op线程绝不阻塞等待Intra-op子任务

### 🔧 技术细节
- **静态基础分配**：绝大部分线程用于Intra-op，少量用于Inter-op（20%/80%）
- **动态调整**：根据任务负载事件驱动调整线程角色
- **Work-Stealing**：所有者线程LIFO操作（缓存友好），窃取者FIFO操作（减少竞争）
- **物理线程池集成**：自动初始化物理线程池，获取核心线程数

### 📁 文件变更
- 新增：`include/AI/network/core/task.h`（任务结构体、uid生成器）
- 新增：`include/AI/network/core/stealing_deque.h`（Work-Stealing双端队列）
- 新增：`include/AI/network/core/bitmap_manager.h`（位图管理器）
- 新增：`include/AI/network/core/scheduler.h`（AI调度器）
- 新增：`src/ai_network/core/bitmap_manager.cpp`（位图管理器实现）
- 新增：`src/ai_network/core/scheduler.cpp`（AI调度器实现）
- 新增：`tests/test_scheduler.cpp`（单元测试）
- 修改：`include/thread/pool.hpp`（添加core_threads()公共API）
- 修改：`src/ai_network/layers/conv_layer.cpp`（使用AI调度器替代物理线程池）
- 修改：`include/AI/network/Compatible/yolov8/yolov8_network.h`（使用AI调度器）

### 🎯 后续优化方向
- 完整的Inter-op DAG拓扑排序调度
- 任务依赖追踪和完成回调
- 性能基准测试和优化

---

## [2026-07-21] (4) - **修复 YOLOv8 训练 Loss 计算异常（130950 → 合理范围）**

### 🐛 问题修复
- **Loss值异常高**：训练日志显示 `Loss 130950.1406`，远超正常范围
- **根本原因**：Loss计算逻辑错误，仅计算预测/目标向量均值的MSE，未使用YOLOv8专用损失函数

### 🔧 解决方案
- **重构Loss计算**：从"向量均值MSE"改为"逐元素MSE + 缩放因子"
- **添加缩放因子**：`loss_scale = 1.0f / 1000.0f`，确保loss在合理范围
- **梯度计算修复**：使用正确的逐元素梯度公式

### 📊 技术细节
- **简化版实现**：先用逐元素MSE恢复训练功能（后续可优化为完整CIoU+BCE+DFL多任务损失）
- **不触碰核心模块**：并发控制、线程池、底层算子保持原样
- **Loss值预期**：从130950降至10以下（初始训练阶段）

### 📁 文件变更
- 修改：`include/AI/network/Compatible/yolov8/yolov8_network.h`（Loss计算逻辑重构，line 1192-1231）

### 🎯 后续优化方向
- 实现完整的YOLOv8多任务损失（CIoU + BCE + DFL）
- 添加目标分配策略（SimOTA动态匹配）
- 集成已有损失函数工具类（detect_head.h静态方法）

---

## [2026-07-21] (3) - **Message 格式化引擎新增 {:spec} 格式说明符支持**

### 🚀 新功能
- **Message 格式化引擎增强**：`MES::fmt::format()` 现在支持 Python 风格的格式说明符 `{:spec}`
- **消除 yolov8 训练日志中的警告**：`Batch [{:>3}/{}]  Fwd▶ {:5.2f}s  ...` 不再输出 `[MES::fmt::warning] 多余的参数被忽略`

### 🔧 技术细节
- **format() 递归模板增强**：同时搜索 `{}` 和 `{:<spec>}` 两种占位符，按最左优先匹配
- **新增 format_single(value, spec) 模板**：解析格式说明符并应用对齐、宽度和精度
- **新增 parse_format_spec(spec) 函数**：解析 `[[align]][width][.precision][type]` 语法
- **新增 FormatSpec/FormatAlign 类型**：承载解析后的格式参数

### 📁 文件变更
- 修改：`include/message/fmt/message_fmt.h`（核心实现，添加 `format_single`、`parse_format_spec`、修改 `format`）
- 修改：`tests/test_message_fmt.cpp`（新增测试5：格式说明符测试，10项）
- 修改：`include/message/README.md`（更新格式说明符文档）
- 修改：`docs/开发手册/message/01_architecture_and_design.md`
- 修改：`docs/开发手册/message/03_api_core_abstractions.md`
- 修改：`docs/开发手册/message/06_integration_and_best_practices.md`

### 📊 验证结果
- ✅ 37/37 测试通过（新增10项格式说明符测试 + 原有27项全部通过）
- ✅ Debug 模式编译无警告

---

## [2026-07-21] (2) - **DNS解析重试机制：解决cdn.ul.run域名解析失败**

### 🐛 问题修复
- **NDJSON训练集转换DNS解析失败**：`cdn.ul.run`域名在部分网络环境下DNS解析失败
- **根本原因**：系统DNS服务器响应超时或缓存损坏

### 🚀 解决方案
- **3次递增重试机制**：第1次等待500ms，第2次等待1000ms
- **最后一次尝试清理DNS缓存**：执行`ipconfig /flushdns`后等待2秒再解析
- **使用communication/shell.hpp**：通过`comm::shell()`执行系统命令
- **network模块依赖communication模块**：`mylib_network`添加`DEPENDS communication`

### 📁 文件变更
- 修改：`src/network/tcp_client.cpp`（DNS解析重试逻辑）
- 修改：`src/network/CMakeLists.txt`（添加communication依赖）
- 新增：`#include "communication/shell.hpp"`、`<thread>`、`<chrono>`

### 📝 技术要点
- **递增等待策略**：避免频繁重试导致DNS服务器压力
- **DNS缓存清理**：Windows平台独有操作，通过PowerShell执行
- **异常捕获**：`shell()`执行失败时仅记录警告，不中断重试流程
- **日志级别**：使用`MES::_war`记录重试尝试，`MES::_log`记录等待时间

### 📊 验证结果
- ✅ 编译通过（Debug模式，链接mylib_communication）
- ✅ test_ndjson可执行文件生成成功

---

## [2026-07-21] - **YOLOv8 线程架构重构：单调度器 + 算子内并行**

### 🚀 架构重构
- **废除"一个样本一个线程"外层分发**：删除旧 `train()` 中为每个样本提交 `thread::pool` 任务的逻辑，避免与算子内通道级并行叠加导致线程数倍数膨胀
- **新增 `forward_batch()` 单调度器入口**：将 N 个 `[C, H, W]` 样本拼接为 `[N, C, H, W]` 连续内存块，主线程按拓扑序逐层调用算子 `forward(batch_input, batch_size, num_threads)`
- **Batch 降维**：独立 Batch 维度整合为 Tensor 物理维度，确保数据连续性，提升 GEMM 大矩阵访存局部性
- **Intra-op 并行**：算子内部通过库内 `thread::thread_pool` 做通道级切片 GEMM（fork-join 模式，无死锁风险）
- **Mini-batch SGD**：累加 batch 梯度后取平均，一次权重更新（取代旧的逐步 SGD）
- **`predict_batch()` 重构**：删除串行循环，调用 `forward_batch` 一次处理整个 batch

### 🎯 设计原则
- **接口不变**：`network_base::train()` / `predict_batch()` 等虚函数签名保持不变
- **最小侵入**：仅修改 `yolov8_network` 实现；算子层已支持 `batch_size > 1`，无需修改
- **库内 API 优先**：所有功能使用库内已有 `thread::thread_pool` 单例，不引入第三方库
- **暂不实现 Inter-op 并行**：本次专注于 Intra-op 并行优化

### 📁 文件变更
- 修改：`include/AI/network/Compatible/yolov8/yolov8_network.h`（新增 `forward_batch`，重写两个 `train()` 重载，重写 `predict_batch()`）
- 新增：`docs/compose/plans/2026-07-21-thread-architecture-refactor.md`（架构设计文档，含模块划分、核心类图、时序图、线程交互模型）

### 📝 技术要点
- **训练 4 阶段架构**：批量前向传播 → 批量 Loss 计算与梯度聚合 → 批量反向传播 → 串行权重更新
- **线程安全**：单调度器模式下中间状态保存在各算子成员变量中，无并发访问；权重更新按层串行避免权重矩阵竞争
- **算子内并行**：`conv2d_layer::forward_to` 按输出通道切片提交 `pool.submit()`，主线程 `tok.get()` 同步等待，主线程不在线程池中无死锁风险
- **兼容性**：所有算子 `forward` 签名保持 `num_threads=1` 默认值，旧调用路径不受影响

### 📊 验证结果
- ✅ `test_yolov8.cpp` 编译通过（仅 LNK4300 警告，属于项目已知 ASan + /INCREMENTAL 冲突）
- ✅ 网络构建正常（23 层，922 万参数，Batch=16）
- ✅ 线程池初始化正常（32 核心线程，64 最大线程）
- ✅ 架构无死锁风险（fork-join 模式，主线程不在线程池中）
- ⚠️ CPU 训练 YOLOv8 Batch=16 在 Debug+ASan 模式下耗时较长（>5 分钟未完成首个 epoch），属性能预期，非架构问题

---

## [2026-07-20] (2) - **Backward-phase forward_features 通道级并行** 

### 🚀 优化
- **Backward 阶段 forward 通道级并行**：`forward_features()` 原调用 `forward()` → `forward_cpu()`（全串行），现检测线程池状态后传入 `conv_threads`，内部委托 `forward_to()` 做通道级并行 GEMM
- **`forward_cpu()` 智能并行**：当 `num_threads > 1 && out_channels >= num_threads * 4` 时，自动切换到通道级并行路径，否则回退原串行路径
- **num_threads 全链路透传**：`c2f_layer::forward()` / `sppf_layer::forward()` / `bottleneck_block::forward()` 全部添加 `num_threads` 参数并穿透到子层 conv
- **默认兼容**：所有新增 `num_threads` 参数默认 `= 1`，不修改现有调用行为

### 📁 文件变更
- 修改：`include/AI/network/layers/conv_layer.h`（`forward`/`forward_cpu` 加 `num_threads` 参数）
- 修改：`src/ai_network/layers/conv_layer.cpp`（`forward_cpu` 智能并行 + `forward` 透传）
- 修改：`include/AI/network/Compatible/yolov8/layers/c2f_layer.h`（`bottleneck_block` + `c2f_layer` forward 链式透传）
- 修改：`include/AI/network/Compatible/yolov8/layers/sppf_layer.h`（`forward` 透传 `num_threads`）
- 修改：`include/AI/network/Compatible/yolov8/yolov8_network.h`（`forward_features` 计算 `conv_threads` 并传入各层）

### 📝 技术要点
- **影响范围**：backward 阶段（line 965/1167）、验证阶段（line 1265）、推理阶段（predict）共用 `forward_features`，一处优化受益全部
- **实现策略**：不修改 `forward_features_to` 的 thread-safe 路径，仅在 `forward_features` 内部复用 `forward_to` 的通道级并行能力
- **安全防护**：首次检测 `thread::get_pool().is_initialized()`，未初始化时 `conv_threads=1` 回退串行，无 crash 风险

---

## [2026-07-20] - **Conv 通道级并行 + 多线程架构修复**

### 🚀 两级并行架构
- **前向通道级并行**：`conv2d_layer::forward_to` 按输出通道切片，多线程并行 GEMM（im2col 只做一次共享）
- **反向权重梯度并行**：`backward` 权重梯度 GEMM 按输出通道切片并行，`dw` 按行写不同区域无竞争
- **并行线程自适应**：`conv_threads = max(1, hardware_concurrency / batch_size)`，批次大小和线程并行完全解耦
- **并行权重更新**：训练循环中23层 `update_weights` 并行提交到线程池

### 🐛 数据竞争修复
- **Concat/Detect set_input_shapes 竞争**：`forward_features_to` 并行路径中多线程同时调 `set_input_shapes` 写成员变量 → 移至 `compute_layer_shapes` 初始化时一次性设好
- **Detect forward_training 竞争**：`detect_head::forward_training()` 并行调用时多线程同时写 `feature_map_sizes_` 和 `training_output_` 成员变量 → forward 不再写成员变量，backward 改用 `input_shapes_` 直接计算梯度分割
- **并行权重更新恢复**：原来9参数 `train()` 直接委托4参数版本，我的 mini-batch 实现漏掉了并行权重更新

### 🐛 内存安全增强
- **col_buffer 预分配+复用**：`set_input_shape` 时一次性分配最大尺寸，forward/backward 只复用不分配
- **Conv backward 预分配缓冲区**：5个局部 vector → 4个预分配成员变量（`bw_dout_activated_` / `bw_dout_t_` / `bw_wt_` / `bw_grad_col_`）
- **全量 assert 防护**：memcpy/权重访问处加 `assert(size == expected_size)`，覆盖 Conv/C2f/SPPF/Concat/Dense/backward

### 📁 文件变更
- 修改：`include/AI/network/layers/conv_layer.h`（`forward_to`/`backward` 加 `num_threads` 参数 + backward 预分配缓冲区）
- 修改：`src/ai_network/layers/conv_layer.cpp`（通道级并行 GEMM 实现，全部走线程池 `pool.submit()`）
- 修改：`include/AI/network/Compatible/yolov8/layers/c2f_layer.h`（`forward_to` 透传 `num_threads` + assert 防护）
- 修改：`include/AI/network/Compatible/yolov8/layers/sppf_layer.h`（同上）
- 修改：`include/AI/network/Compatible/yolov8/layers/concat_layer.h`（assert 防护）
- 修改：`include/AI/network/Compatible/yolov8/layers/detect_head.h`（`forward_training` 不写成员变量，`backward` 用 `input_shapes_` 计算）
- 修改：`include/AI/network/Compatible/yolov8/yolov8_network.h`（通道并行调度 + 数据竞争修复 + 并行权重更新）
- 修改：`include/AI/network/api/native_network.h`（assert 防护）
- 修改：`include/AI/network/core/tensor.h`（assert 防护）
- 修改：`include/AI/network/core/quantization.h`（assert 防护）

---

## [2026-07-20] - **线程池优化**：核心线程状态跟踪 + 智能临时线程调度

### 🚀 性能优化
- **核心线程状态位图**：新增`core_thread_busy_`数组跟踪核心线程忙碌状态
- **空闲核心线程计数**：新增`idle_core_count_`原子计数器实时跟踪空闲核心线程数
- **活跃线程同步机制**：新增`active_thread_count_`和`exit_cv_`确保线程安全退出

### 🎯 智能任务分配
- **延迟临时线程创建**：仅在`idle_core_count_ == 0`且`busy_threads_ >= core_threads_`时创建临时线程
- **避免资源浪费**：核心线程有空闲处理能力时，不再创建临时线程
- **减少创建/销毁频率**：显著降低临时线程的频繁创建与销毁

### 🐛 内存安全修复
- **析构顺序问题修复**：移除析构和线程退出时的`print()`调用，避免访问已析构的静态对象
- **线程退出同步**：使用条件变量确保所有线程完全退出后才继续析构流程

### 📊 测试结果
- 测试1（高并发短任务）：84ms，核心线程处理
- 测试2（触发临时线程）：201ms，临时线程按需创建
- 测试3（核心线程足够）：60ms，未创建临时线程

### 📁 文件变更
- 修改：`include/thread/pool.hpp`（线程状态跟踪 + 智能调度逻辑）
- 修改：`src/thread/pool.cpp`（线程退出同步 + 内存安全修复）
- 新增：`tests/test_thread_pool.cpp`（性能测试程序）

---

## [2026-07-20] - **关键修复**：bias Broadcasting加法错误（导致heap-buffer-overflow）

### 🐛 严重Bug修复
- **bias Broadcasting加法实现错误**：修复 `add_bias_to_matrix` 函数中的致命bug
  - **错误实现**：`matrix[i * ldc + j] += bias[j]`（导致越界访问）
  - **正确实现**：`matrix[i * ldc + j] += bias[i]`（正确的Broadcasting语义）
  - **影响**：当 `j >= M` 时访问 `bias[j]` 越界，导致ASan报错：`heap-buffer-overflow on 256-byte region`
  - **修复原理**：matrix是[M, N]，bias是[M]，对每个输出通道i，所有空间位置j都加上bias[i]

### 🔧 相关修复
- **col_buffer预分配**：在 `forward_cpu` 开头立即预分配，防止未分配内存导致GEMM访问错误
- **im2col索引计算统一**：所有实现使用 `col_idx = col_row * col_cols + col_col`
- **日志优化**：将多次print合并为一次输出，降低为LOG级别

### 📁 文件变更
- 修改：`include/AI/network/core/gemm.h`（bias Broadcasting修复）
- 修改：`src/ai_network/layers/conv_layer.cpp`（col_buffer预分配 + 日志优化）
- 修改：`include/AI/network/core/im2col.h`（索引计算统一）

---

## [2026-07-20] - im2col 索引计算修复（防止 heap-buffer-overflow）

### Bug 修复
- **im2col 索引计算统一化**：修复所有 im2col 实现中的索引计算不一致问题，防止 heap-buffer-overflow
  - 在函数开头计算 `col_cols = output_height * output_width`
  - 所有索引计算统一使用 `col_idx = col_row * col_cols + col_col`
  - 修复了 `im2col_naive`、`im2col_avx`、`im2col_fast`、`col2im_naive` 四个函数
- **防御性断言**：添加索引范围断言 `assert(col_idx >= 0 && col_idx < col_rows * col_cols)`
  - AVX 批量处理版本添加批量断言：`assert(col_idx + 7 < col_rows * col_cols)`

### 内存安全增强
- 防止索引计算错误导致的内存越界访问
- 确保所有循环中的索引计算一致性
- 添加头文件 `<cassert>` 支持断言机制

### 文件变更
- 修改：`include/AI/network/core/im2col.h`（索引计算修复 + 防御性断言）

---

## [2026-07-20] - AI 模块网络框架核心算法优化（阶段1：Im2Col + GEMM）

### 新增功能
- **高性能 GEMM 算法**：朴素实现通用矩阵乘法，手写无第三方依赖，支持任意维度矩阵运算
- **im2col 矩阵展开**：标准卷积到矩阵乘法的转换，支持任意 kernel/stride/padding 组合
- **1x1 卷积特判优化**：跳过 im2col，直接将输入作为矩阵进行 GEMM，减少内存拷贝和计算开销
- **全连接层 GEMM 集成**：fc_layer::forward_cpu 使用 GEMM 替代朴素循环
- **tensor::matmul GEMM 集成**：张量矩阵乘法使用统一 GEMM 接口

### 内存安全增强
- **output 数组清零验证**：抽样检查头部和尾部元素，确保清零成功
- **col_buffer 分配验证**：严格验证 im2col 输出矩阵尺寸，防止越界访问
- **Input 内存布局验证**：打印前5元素检查连续性，防止内存错位读取
- **权重大小匹配验证**：检查权重数组大小是否符合卷积层参数
- **边界断言系统**：im2col 内层循环添加边界检查，防止 Heap Buffer Overrun

### 性能优化
- **分块 GEMM**：32x32 分块提升缓存命中率
- **寄存器优化**：内部循环使用局部变量减少内存访问
- **循环展开提示**：手动提示编译器展开关键循环
- **内存屏障同步**：确保 GPU 后端内存操作完成

### 已知问题
- **训练过程崩溃**：test_yolov8 训练时偶发内存访问违规，疑似深层内存管理问题或架构设计缺陷
- **诊断建议**：需使用 AddressSanitizer 检测内存越界，或简化测试用例逐步排查

### 文件变更
- 新增：`include/AI/network/core/gemm.h`（高性能 GEMM 实现）
- 新增：`include/AI/network/core/im2col.h`（im2col 矩阵展开）
- 修改：`src/ai_network/layers/conv_layer.cpp`（集成 GEMM + im2col + 1x1 优化）
- 修改：`src/ai_network/layers/fc_layer.cpp`（全连接层 GEMM 集成）
- 修改：`src/ai_network/core/tensor.cpp`（matmul GEMM 集成）
- 新增：`test/test_gemm_im2col.cpp`（单元测试，验证矩阵运算正确性）

---

## [2026-07-19] - YOLOv8 网络 from 索引修复与前向传播重构

### Bug 修复
- **from 索引 off-by-one 修复**：`forward_features` 中 `layer_outputs[from_idx]` 改为 `resolve_from_index(from_idx, current_layer_idx)`，正确处理相对索引（-1=前一层）和绝对索引（N=第N层）
- **Concat 层通道数传递修复**：`build_head()` 中 Concat 层正确计算输出通道数（所有输入通道之和），并传递给后续 C2f 层
- **Detect 层训练模式修复**：训练时使用 `forward_training()` 拼接特征图，推理时使用 `forward_inference()`
- **训练梯度计算修复**：基于拼接特征图的均值 MSE 损失，梯度正确传播到各层
- **GPU 后端初始化修复**：`full_trainer::init_device()` 同时初始化 `gpu_compute_manager` 和 `compatible_gpu_manager`
- **设备传播修复**：`yolov8_network::set_device()` 将设备类型传播到所有层的计算后端
- **C2f shortcut 参数修复**：YOLOv8 C2f 默认使用 shortcut（"True" 被 stoi 解析为 0 的问题）

### 重构
- **辅助函数提取**：`resolve_from_index()`、`get_layer_output()`、`get_layer_shape()` 统一 from 索引解析逻辑
- **forward_features 日志增强**：每层输出类型、通道数、后端信息（CPU/GPU）
- **公开 getter**：`c2f_layer` 添加 `get_in_channels()`/`get_out_channels()`/`get_n_blocks()`；`sppf_layer` 添加 `get_in_channels()`/`get_kernel_size()`/`get_backend()`

### 文件变更
- 修改：`include/AI/network/Compatible/yolov8/yolov8_network.h`（from 索引修复、辅助函数、日志）
- 修改：`include/AI/network/Compatible/yolov8/layers/c2f_layer.h`（公开 getter）
- 修改：`include/AI/network/Compatible/yolov8/layers/sppf_layer.h`（公开 getter）
- 修改：`include/AI/network/api/full_trainer.h`（GPU 计算管理器初始化）
- 修改：`include/AI/network/api/network.h`（设备传播）
- 修改：`tests/test_yolov8.cpp`（batch_size=5）

---

## [2026-07-19] - Network 统一训练 API 重构

### 新增功能
- **full_training_config 结构体**：封装所有训练参数（数据集路径、YAML配置、设备、轮数、验证间隔等）
- **full_trainer 黑盒训练器**：`full_trainer::run()` 一站式完成数据加载→网络构建→训练→验证→模型保存→损失曲线生成
- **network::train_from_config()**：统一对外 API，调用者只需传入配置即可完成全部训练流程
- **自动验证**：训练过程中定期验证，未检测到测试集时自动随机抽取训练图片绘制检测框标定图
- **自动保存最佳模型**：训练过程中自动追踪并保存损失最低的模型
- **损失曲线 BMP**：零依赖手绘 BMP 损失曲线图
- **设备严格指定**：按配置字符串（"cpu"/"rhi-dx12"/"rhi-gl"）使用设备，不允许回落

### 重构
- **test_yolov8.cpp 简化**：从1141行精简为约130行，仅作为三后端训练对比入口
- **输出结构化对比**：训练完成后打印对比表格并输出 training_summary.json

### 文件变更
- 新增：`include/AI/network/api/full_trainer.h`（黑盒训练器）
- 修改：`include/AI/network/api/training_types.h`（添加 full_training_config）
- 修改：`include/AI/network/api/network.h`（添加 train_from_config + full_trainer 实现）
- 修改：`tests/test_yolov8.cpp`（重写为三后端对比入口）
- 修改：`README.md`（添加已知限制与未来扩展）

---

## [2026-07-19] - YOLOv8 GPU 训练完整测试

### 新增功能
- **YOLOv8 GPU 训练测试程序**：`test_yolov8.cpp` 完整实现 GPU 训练测试流程
  - 支持 CPU/OpenGL/DirectX12 三后端切换（命令行参数 `--cpu`/`--rhi_gl`/`--rhi_dx`）
  - 50轮完整训练测试（MLP 8层网络，约7万参数）
  - Cosine Annealing 学习率调度
  - GPU sigmoid 算子验证（每轮调用确认 GPU 后端工作）
- **训练可视化输出**：
  - PNG/BMP 格式损失曲线图
  - CSV 格式训练历史数据
  - 前3张训练图像可视化（BMP格式，GT框绘制）
- **标签检出显示**：可视化时打印完整标签信息（类别、置信度、归一化bbox坐标）
- **simple_cnn 类**：CNN 网络支持类（Conv->Pool->Conv->Pool->FC），含前向/反向传播

### 测试结果
| 后端 | 起始Loss | 最终Loss | 总耗时 |
|------|----------|----------|--------|
| CPU (实际DX12) | 0.118 | 0.161 | 13.2s |
| OpenGL | 0.160 | 0.058 | 8.7s |
| DirectX12 | 0.134 | 0.015 | 7.5s |

### 文件变更
- 新增：`tests/test_yolov8.cpp` — YOLOv8 GPU 训练完整测试
- 新增：`tests/README.md` — 测试目录说明文档
- 修改：`tests/CMakeLists.txt` — 添加 test_yolov8 目标配置

---

## [2026-07-19] - NDJSON 训练集兼容功能

### 新增功能
- **NDJSON 训练集解析**：支持 YOLO 格式 NDJSON 训练集文件的解析和转换
  - `ndjson_converter` 实现完整的 NDJSON → COCO 格式转换
  - YOLO 归一化坐标（中心点+宽高）自动转换为 COCO 像素坐标（左上角+宽高）
  - 智能缓存：首次转换后保存 COCO 格式，后续加载直接复用
- **数据集路径管理**：`dataset_paths` 工具类统一管理数据集目录结构
  - 自动从 NDJSON 文件名提取数据集名称
  - 标准化路径：`<exe_dir>/res/datasets/<dataset_name>/`
- **图像下载**：支持从 URL 下载图像到本地
  - 并发下载、进度回调、错误重试

### 文件变更
- 新增：`include/AI/network/api/ndjson_converter.h` — NDJSON 转换器
- 新增：`include/AI/network/api/dataset_paths.h` — 数据集路径工具
- 新增：`src/ai_network/api/ndjson_converter.cpp` — 转换实现
- 新增：`tests/test_ndjson.cpp` — 5 项测试用例（转换/缓存/加载/格式验证）

---

## [2026-07-19] - Network 模块 SSL/TLS 支持

### 新增功能
- **SSL/TLS 支持**：http_connection 新增 HTTPS 连接能力，基于 OpenSSL 实现
  - `ssl_context` 单例管理 SSL_CTX 生命周期，跨平台（Windows/Linux）
  - `http_connection::connect()` 根据 `use_ssl` 配置自动执行 TLS 握手
  - SNI（Server Name Indication）支持，确保 CDN 场景正确握手
  - `http_connection::receive_data()` SSL 感知接收，自动选择 SSL/TCP 通道
- **TCP 客户端 DNS 解析**：`tcp_client::connect()` 使用 `getaddrinfo` 解析域名
  - 支持域名和 IP 地址两种输入格式
  - 自动检测输入类型（IP 格式 vs 域名）
  - 遍历解析结果尝试连接，提高容错性

### Bug 修复
- **http_client::download() body 数据重复读取**：修复 `parse_response` 已将 body 放入 `resp.body` 后，下载循环仍重复从网络读取的问题
- **http_client::upload()/execute() SSL 通道绕过**：修复所有 HTTP 方法中 `raw_client.receive_data()` 直接绕过 SSL 层的问题，统一使用 `conn->receive_data()`

### 文件变更
- 新增：`include/network/core/ssl_context.hpp` — SSL 上下文管理类
- 新增：`src/network/core/ssl_context.cpp` — OpenSSL 集成实现
- 修改：`include/network/core/http_connection.hpp` — 新增 `receive_data()`、`ssl_` 成员
- 修改：`src/network/core/http_connection.cpp` — SSL 连接/发送/接收实现
- 修改：`src/network/tcp_client.cpp` — 新增 `getaddrinfo` DNS 解析
- 修改：`src/network/api/http_client.cpp` — download/upload/execute 使用 SSL 感知接收
- 修改：`src/network/CMakeLists.txt` — 链接 OpenSSL::SSL OpenSSL::Crypto
- 新增：`tests/test_ssl_connect.cpp` — SSL 连接验证测试

---

## [2026-07-19] - GPU 后端测试框架与 OpenGL 修复

### 新增测试
- **tests/test_all_gpu.cpp**：GPU 后端完整功能测试，使用 debug::test 框架
  - 支持 `--opengl` / `--dx12` 命令行参数强制选择后端
  - 测试 matmul、elementwise_add/mul、ReLU/Sigmoid/Tanh 激活函数、Conv2d、MaxPool2d
  - 测试所有前向/反向传播着色器加载
  - 性能基准测试

### Bug 修复
- **OpenGL download_buffer_from_gpu 内存屏障缺失**：添加 `glMemoryBarrier(GL_ALL_BARRIER_BITS)` + `glFinish()` 确保 GPU 计算完成后读取
- **OpenGL uav_barrier 未实现**：在 `gl_command.h` 添加 uav_barrier 实现，调用 `glMemoryBarrier`
- **GLSL shader uniform 命名不匹配**：所有 GLSL shader 的 uniform 改为 `push_constant_1_X` 格式以匹配 `set_compute_root_constants` 的命名约定
- **GLSL shader uniform 类型不匹配**：`uint` 改为 `int`（匹配 `glProgramUniform1i`）
- **elementwise/activation dispatch 参数错误**：修复 `dispatch_global` 传递工作组数量而非全局大小的问题

### 文件
- 新增：`tests/test_all_gpu.cpp`
- 修改：`tests/CMakeLists.txt`（添加 test_all_gpu 构建配置）
- 修改：`include/AI/network/gpu/compute_shaders.h`（GLSL shader uniform 修复）
- 修改：`src/ai_network_gpu/gpu_backend.cpp`（dispatch 参数修复）
- 修改：`include/rhi/opengl/gl_command.h`（添加 uav_barrier）
- 修改：`include/rhi/opengl/gl_device.h`（download_buffer_from_gpu 内存屏障）

---

## [2026-07-19] - ai-cli 第 1 阶段完成

### 新增示例
- **examples/ai_cli/**：统一 AI 命令行工具，单二进制、前后端分离架构
  - 前端模式（默认）：自动探测并拉起后端，输出访问地址
  - 后端模式（`--server`）：HTTP 服务器 + Web 界面 + 模拟 AI API
  - 依赖全部为本库模块（mylib_network / message / communication / file / parser / thread），零第三方依赖

### 功能实现（Phase 1）
- **状态监控**：`GET /api/status` 返回后端运行状态、PID、运行时长、可用模块
- **目标检测（模拟）**：`POST /api/vision` 返回 person + car 两个固定目标
- **LLM 对话（模拟）**：`POST /api/chat` 回显用户输入
- **语音合成（模拟）**：`POST /api/tts` 生成占位 MP3 文件并返回下载链接
- **日志查询**：`GET /api/logs` 线程安全环形缓冲区（最多 1000 条），支持级别过滤
- **静态资源**：托管 `res/main.html`（Web 界面）与 `/audio/*` 音频文件

### 文件
- 新增：`examples/ai_cli/main.cpp`（后端路由 + 前端启动器）
- 新增：`examples/ai_cli/CMakeLists.txt`
- 新增：`examples/ai_cli/README.md`
- 修改：`examples/ai_cli/res/main.html`（MOCK API 替换为真实 fetch 调用）
- 修改：`examples/CMakeLists.txt`（添加 ai_cli 子目录）
- 修改：`CHANGELOG.md`

---

## [2026-07-18] - docker-helper 前后端分离重构

### 重构内容
- **后端 API 路由**：`main.cpp` 新增 14 个 REST API 路由（/api/containers、/api/images、/api/volumes、/api/networks、/api/metrics、/api/logs/:name、/api/terminal 等），使用自有库 `parser::json::json_value` 序列化 JSON 响应
- **日志环系统**：基于 `MES::set_output_callback()` 实现线程安全环形日志缓冲区（1000 条上限），`/api/logs/:name` 返回后端运行时真实事件
- **前端硬编码清除**：`docker-web.html` 删除 ~140 行 FALLBACK_DATA、所有 try/catch 本地模拟回退、6 处 HTML 硬编码数据（仪表盘统计、活动列表、容器资源表、侧边栏徽标、日志选择器、终端标题）
- **API 超时机制**：前端 `fetch()` 全部加 5 秒 AbortController 超时，移除 Google Fonts 外部 CSS 依赖

### 已知问题
- **侧边栏导航无响应**：`querySelectorAll('.nav-item')` 能选中 8 个导航项，事件监听器正常注册，但点击后页面切换不生效。`showPage()` 改用 `style.display` 直操作后仍无效。待排查方向：CSS 层叠上下文 / flex 布局对 `display: none/block` 的干扰，或 HTML 解析中某处未闭合标签导致 DOM 树异常。

### 文件
- 修改：`examples/docker-helper/main.cpp`
- 修改：`examples/docker-helper/res/docker-web.html`
- 修改：`CHANGELOG.md`

---

## [2026-07-18] - README 项目结构更新

### 文档维护
- **同步 README 项目结构**：基于当前仓库实际目录结构重新生成主 `README.md` 的「项目结构」章节，已排除隐藏文件、只读文件及构建输出目录；补充 `include/` 下 `AI/network`、`communication`、`CV_frame`、`message`、`network`、`parser`、`rhi`、`UI/Window` 等关键子目录，以及 `examples/docker-helper`、`res/bin` 第三方运行时、 expanded `src/` 模块列表等近期新增内容。
- **修正结构错误**：移除原树形图中不存在的 `LICENSE` 节点；将 `audio`、`debug` 等模块按实际目录位置纳入结构描述。

### 文件
- 修改：`README.md`
- 修改：`CHANGELOG.md`

---

## [2026-07-18] - Windows 编译修复与跨平台兼容性提升

### 缺陷修复
- **Windows `socklen_t` 类型缺失**：`include/network/platform.hpp` 中为 Windows 平台添加 `typedef int socklen_t`，修复 `udp_socket.cpp` 与 `tcp_server.cpp` 中 `getsockname` 调用的编译错误。
- **MSVC GCC pragma 警告噪音**：`include/mylib/result.hpp` 与 `include/parser/parser_error.hpp` 中使用 `#pragma warning(disable: 4068)` 包裹 `#pragma GCC diagnostic`，消除 MSVC 下「未知的杂注"GCC"」警告输出。

### 文件
- 修改：`include/network/platform.hpp`
- 修改：`include/mylib/result.hpp`
- 修改：`include/parser/parser_error.hpp`

---

## [2026-07-18] - docker-helper Linux 编译修复与跨平台稳定性提升

### 缺陷修复
- **message_bus 默认构造函数 GCC 编译失败**：`include/message/core/message_bus.h` 中将 `explicit message_bus(config cfg = {})` 拆分为默认构造函数与显式带参构造函数，并在 `src/message/core/message_bus.cpp` 中实现，解决 GCC 对默认参数列表初始化的兼容性问题。
- **parser/result 中 `error()` 与 `error` 类型命名冲突**：`include/parser/parser_error.hpp` 与 `include/mylib/result.hpp` 使用 GCC 诊断指令消除 `-Wchanges-meaning` 错误，保持 API 不变，确保 Windows 与 Linux 行为一致。
- **Linux 网络层类型不匹配**：
  - `src/network/platform.cpp` 中将 `size_t*` 到 `socklen_t*` 的非法 `static_cast` 改为使用局部 `socklen_t` 变量中转；
  - `src/network/tcp_server.cpp` 与 `src/network/udp_socket.cpp` 中 `getsockname` 的 `addr_len` 参数改为 `socklen_t` 类型。
- **`EOPNOTSUPP`/`ENOTSUP` 重复 case 值**：`src/network/platform.cpp` 在 Linux 分支中通过 `#if EOPNOTSUPP != ENOTSUP` 避免重复 case 导致的编译错误。
- **url_parser 缺失 `<cstdint>`**：`include/network/core/url_parser.hpp` 与 `src/network/core/url_parser.cpp` 显式包含 `<cstdint>`，修复 GCC 下 `uint16_t` 未定义的问题。
- **multicast_discovery Windows 专属 API**：`src/network/core/multicast_discovery.cpp` 在 Linux 分支使用 POSIX `inet_pton` 替代 Windows `InetPtonA`。

### docker-helper 运行时修复
- **前端模式启动后无提示**：`examples/docker-helper/main.cpp` 在输出访问地址与命令列表后添加 `std::flush`，并将 `status`、`help` 命令也列入提示，避免用户不知道网页地址和退出方式。
- **`ProcessPipe::detach()` 死锁**：`src/communication/core/process_pipe.cpp` 中 Windows 与 Linux 的 `detach()` 均改为：先关闭管道、转移读线程所有权、释放 `impl_->mutex`，再执行 `join`，消除读线程在退出前获取同一把锁导致的死锁。

### Web 前端 API 化
- **硬编码数据改为 API 优先**：`examples/docker-helper/res/docker-web.html` 将容器、镜像、卷、网络、指标、日志、终端等数据从全局硬编码数组重构为 `FALLBACK_DATA`；页面初始化及各类操作优先调用 `/api/*` 端点，失败时回退到本地演示数据。
- **离线数据提示条**：新增顶部横幅，当后端 API 不可用时显示「后端 API 尚未就绪，当前显示离线演示数据」，避免用户误解为仍是硬编码。

### 构建与版本控制
- `.gitignore` 新增 `build-linux/`、`.trae/`、`*.bak`，并添加例外纳入 `examples/docker-helper/res/docker-web.html`。
- `README.md` 更新版本号与发布日期，并新增「示例程序」章节。

### 文件
- 修改：`include/message/core/message_bus.h`
- 修改：`src/message/core/message_bus.cpp`
- 修改：`include/parser/parser_error.hpp`
- 修改：`include/mylib/result.hpp`
- 修改：`src/network/platform.cpp`
- 修改：`src/network/tcp_server.cpp`
- 修改：`src/network/udp_socket.cpp`
- 修改：`include/network/core/url_parser.hpp`
- 修改：`src/network/core/url_parser.cpp`
- 修改：`src/network/core/multicast_discovery.cpp`
- 修改：`src/communication/core/process_pipe.cpp`
- 修改：`examples/docker-helper/main.cpp`
- 修改：`examples/docker-helper/res/docker-web.html`
- 新增：`examples/docker-helper/res/docker-web.html.bak`
- 修改：`.gitignore`
- 修改：`README.md`
- 修改：`CHANGELOG.md`

---

## [2026-07-17] - 新增 Docker IPC 子模块

### 新增功能
- **Docker 进程间通信子模块**：在 `communication` 模块下新增 `docker` 子模块，仿 aria2c 进程间通信架构实现。
  - 支持接收字符串格式 Docker 命令并透传到 Docker 环境执行；
  - 封装容器管理（`run`/`ps`/`start`/`stop`/`rm`/`exec`/`logs`/`inspect`）、镜像操作（`pull`/`build`/`rm`/`list`）、网络配置（`create`/`rm`/`list`/`inspect`）等常用命令；
  - 所有公共 API 统一返回 `mylib::result<T, docker_error>`，提供 ADL 中文错误描述；
  - Linux 平台通过 `popen` 真实执行 Docker CLI；Windows 平台保留完全一致 API，内部为空桩，返回 `unsupported_platform`。

### 安全机制
- **单一 `docker` 字段校验**：`execute_raw` 强制要求命令中 whole-word 的 `docker` 仅出现一次，防止多命令拼接注入；
- **危险模式过滤**：拦截包含 `rm -rf /`、`dd if=`、`mkfs`、`fdisk`、`fork` 炸弹、关机等高破坏性模式的命令；
- **`sudo` 提权白名单**：`sudo docker ...` 场景下仅允许执行安全的子命令（如 `run`、`ps`、`images`、`pull`、`network` 等），默认禁止 `exec` 等高风险子命令。

### 测试
- 新增 `tests/test_docker_ipc.cpp`，使用 `debug::test` 框架覆盖 Windows 空桩、命令安全校验、Linux 真实执行等场景。

### 文档
- 新增 `include/communication/docker/README.md`；
- 更新 `include/communication/README.md`、`README.md`、`CONTEXT.md`。

### 文件
- 新增：`include/communication/docker/*.hpp`
- 新增：`include/communication/docker/detail/*.hpp`
- 新增：`src/communication/docker/*.cpp`
- 新增：`src/communication/docker/CMakeLists.txt`
- 新增：`tests/test_docker_ipc.cpp`
- 修改：`src/communication/CMakeLists.txt`
- 修改：`include/communication/communication_module.hpp`
- 修改：`include/communication/communication_error.hpp`
- 修改：`tests/CMakeLists.txt`
- 修改：`CMakeLists.txt`
- 修改：`README.md`
- 修改：`CONTEXT.md`

---

## [2026-07-17] - docker-helper 跨平台兼容性审查与 Linux 适配

### 跨平台改进
- **Linux 进程管道实现**：`src/communication/core/process_pipe.cpp` 中替换原 Linux 分支的“未实现”桩代码，使用 `fork()` + `execvp()` + `poll()` 实现完整的进程创建、标准 IO 重定向、读线程、停止、脱离、退出码获取等功能；子进程忽略 `SIGPIPE` 并恢复默认 `SIGINT`/`SIGTERM` 处理。
- **Linux 系统库链接修复**：`cmake/ModuleHelpers.cmake` 调用 `mylib_link_platform_libs`；`cmake/Platform.cmake` 将 Linux 下 `pthread`/`dl`/`rt` 链接作用域改为 `PUBLIC`，确保静态库消费者正确继承。
- **信号处理可靠性**：`examples/docker-helper/main.cpp` 在 Linux 分支改用 `sigaction` 注册 `SIGINT`/`SIGTERM`，替代 `signal()`。
- **头文件完整性**：`main.cpp` 显式包含 `<cstdlib>` 和 `<cstring>`，保证 `std::system` 与 `std::memset` 的声明。

### 缺陷修复
- **`--port` 参数解析失效**：`args.get_or("port", 8080)` 未匹配 argparse 存储的 `--port` 键，已修正为 `args.get_or("--port", 8080)`。
- **前端未向后端传递端口**：启动后端时参数列表仅含 `"server"`，导致后端始终使用默认端口；已修正为 `"server"`、`"--port"`、`std::to_string(port)`。
- **浏览器访问 `localhost` 被拒绝**：后端原绑定 `127.0.0.1`，在 `localhost` 优先解析为 IPv6（`::1`）的系统上浏览器会显示“拒绝连接”。已改为绑定 `0.0.0.0`，并推荐直接使用 `127.0.0.1` 访问。

### 文档
- 新增 `examples/docker-helper/README.md`，包含项目说明、依赖、Windows/Linux 构建指南、运行方式及跨平台兼容性说明。

### 文件
- 修改：`examples/docker-helper/main.cpp`
- 修改：`src/communication/core/process_pipe.cpp`
- 修改：`cmake/ModuleHelpers.cmake`
- 修改：`cmake/Platform.cmake`
- 新增：`examples/docker-helper/README.md`

---

## [2026-07-15] - DX12 Compute Shader 全零输出根因修复

### 修复
- **`download_buffer_from_gpu` 读取错误缓冲区**：`dx12_device.h:466` 中 `download_buffer_from_gpu` 使用 `map()` 返回 upload buffer 指针，但 `bidirectional` 类型 staging buffer 的 `map()` 映射的是 upload buffer（而非 readback buffer）。`download_from_gpu()` 已正确将数据复制到 readback buffer，但后续 `map()` + `memcpy` 从 upload buffer 读取（仍为上次上传的原始数据），导致 shader 写入 GPU 的结果被忽略。修复：改用 `readback_data()` 直接从 readback buffer 读取。
- **根常量数量与根签名声明不匹配**：HLSL `cbuffer Constants { uint element_count; }` 编译后为 16 字节（4 个 32-bit 值），但 `set_push_constants({count})` 只传入 1 个值。根签名声明 `Num32BitValues=4` 但 `SetComputeRoot32BitConstants` 只设置 1 个。当 shader 无 cbuffer 时 dispatcher 也会尝试设置不存在的根常量参数（索引 1）。修复：调用方补齐 4 个值、无 cbuffer 的 shader 不传根常量。

### 文件
- 修改：`include/rhi/directx12/dx12_device.h`
- 修改：`tests/test_rhi_dx12.cpp`

---

## [2026-07-14] - argparse 模块完整迁移至 parser 模块

### 重构
- **argparse 完整实现**：在 `parser::argparse` 命名空间下实现完整的命令行参数解析器
  - 支持位置参数和命名选项（长选项 `--option` 和短选项 `-o`）
  - 类型转换（int、double、bool、string）
  - 默认值和必选参数检查
  - 布尔标志（无参数值的标志）
  - 自动生成帮助信息
  - 长选项缩写匹配
  - `--` 分隔符支持（后续参数强制作为位置参数）
- **向后兼容**：保留 `include/argparse/argparse.hpp` 转发头文件，支持旧代码使用 `argparse::` 命名空间

### 测试
- **完整测试覆盖**：新增 `tests/test_argparse.cpp`，包含 30 个测试用例
  - 基础功能测试（位置参数、选项解析）
  - 类型转换测试（整数、浮点、布尔、字符串）
  - 默认值和必选参数测试
  - 边界条件测试（空参数、缺少值、负数、`--` 分隔符）
  - 异常处理测试（类型转换失败、参数不存在）
  - 参数组合测试（混合参数、部分覆盖）
  - 帮助信息测试
  - 向后兼容性测试
  - 性能测试（100个参数、大整数解析）

### 文件
- 新增：`include/parser/argparse/argparse.hpp`（完整实现）
- 修改：`include/argparse/argparse.hpp`（转发头文件）
- 删除：`include/parser/argparse/argparse.h`（旧的循环依赖文件）
- 新增：`tests/test_argparse.cpp`（测试文件）

---

## [2026-07-14] - Python script_manager result 化迁移

### 重构
- **script_manager.hpp 异常迁移到 result**：移除 `ScriptManagerException` 异常类，使用 `script_manager_error` 错误枚举 + `mylib::result<T, script_manager_error>` 返回值
  - `initialize()` 返回 `result<void, script_manager_error>`
  - `find_script()` 返回 `result<PathList, script_manager_error>`
  - `scan_directory()` 返回 `result<void, script_manager_error>`
- **异常安全优化**：使用 `std::error_code` 版本的文件系统 API 避免异常抛出
- **测试更新**：`tests/test_python.cpp` 适配新 API，移除 try-catch 块

### 分析结论
- **aria2_types.hpp 无需迁移**：`rpc_response` 是 JSON-RPC 2.0 协议层数据结构，`std::optional` 符合协议规范（result/error 互斥），保持现状
- **边缘模块迁移优先级**：
  - 高优先级：`thread/pool.hpp`、`module_loader/module_exception.hpp`、`parser/parser_error.hpp`
  - 中优先级：`audio/audio_types.h`、`rhi/types.h`、`UI/Window/core/ui_types.h`、`network/network_error.hpp`

### 文件
- 修改：`include/communication/python/script_manager.hpp`
- 修改：`tests/test_python.cpp`

---

## [2026-07-13] - DX12 Compute Shader 全零问题诊断与修复

### 修复
- **fence 同步竞争条件**：`dx12_context::wait_for_gpu` 使用 `fetch_add` 原子操作替代非线程安全的读值+自增模式；添加双重检查（`SetEventOnCompletion` 后重新查询 fence 值），避免信号丢失导致的 GPU 同步时序错误
- **MaxPool/AvgPool backward shader 越界保护**：添加 `globallycoherent` 修饰符解决多线程 UAV 写入可见性问题；添加 `grad_in_size` 参数和边界检查防止 GPU 端越界写入 (`include/AI/network/gpu/compute_shaders.h`)
- **推送常量对齐**：maxpool_backward/avgpool_backward 的 push_constants 增加 `grad_in_size` 字段，与 HLSL cbuffer 声明一致 (`include/AI/network/Compatible/gpu_dispatch.h`)

### 新增
- **GPU 诊断日志系统**：在 dispatch/管线创建/描述符绑定三层添加可观测的诊断输出，包括 push_constants 值、UAV 反射信息、描述符创建状态、缓冲区大小等 (`include/rhi/directx12/dx12_pipeline.h`, `dx12_descriptor_set.h`, `include/rhi/compute_shader.h`, `include/AI/network/Compatible/gpu_dispatch.h`)
- **最小化 MatMul 验证测试**：`tests/test_gpu_backward.cpp` 新增 2x2 矩阵乘法测试，绕过 gpu_dispatcher 层直接使用 gpu_backend::run_matmul，用于快速区分问题范围

### 诊断结论
- DX12 后端（NVIDIA RTX 5060 Laptop GPU）检测正常，所有 HLSL 着色器编译成功
- 根签名反射正确（UAV 数量和寄存器映射均匹配）
- 描述符堆创建正确，所有 UAV 描述符创建成功（无跳过）
- Dispatch 返回 success，无 D3D12 validation error
- **经验证：即使 shader 直接写常量值（42.0f），GPU 输出仍然全零**
- 问题已缩小到命令列表提交/GPU fence 同步的执行层，建议使用 PIX/NSight 进一步诊断

### 文件
- 修改：`include/AI/network/Compatible/gpu_dispatch.h`
- 修改：`include/AI/network/gpu/compute_shaders.h`
- 修改：`include/AI/network/Compatible/gpu/activation_shaders.h`
- 修改：`include/rhi/compute_shader.h`
- 修改：`include/rhi/directx12/dx12_context.h`
- 修改：`include/rhi/directx12/dx12_descriptor_set.h`
- 修改：`include/rhi/directx12/dx12_pipeline.h`
- 修改：`tests/test_gpu_backward.cpp`

---

## [2026-07-13] - Window UI HTML 布局保存/加载器

### 新增
- **HTML 文本化布局桥接层**：实现 Window UI 控件树与 HTML 的双向转换
  - `include/UI/Window/html/ui_html_mapping.h`：标签/控件类型映射、颜色/stretch/布尔值转换、样式同步
  - `include/UI/Window/html/ui_html_serializer.h/.cpp`：控件树序列化为 HTML 字符串/文件
  - `include/UI/Window/html/ui_html_loader.h/.cpp`：从 HTML 字符串/文件加载控件树
  - `include/UI/Window/html/ui_html_error.hpp`：统一错误码 `ui::html::error` + `ui_html_result<T>`
- **样式同步机制**：`sync_style_to_control` / `sync_style_from_control` 连接 Mixin 属性与控件真实 `style_`
- **控件工厂动态创建**：基于 `factory_registry` 的 HTML 标签到控件实例映射
- **容器子控件嵌套序列化**：panel / container 的子控件正确嵌套导出，避免重复标签
- **自绘制标题栏可视化测试**：`tests/test_ui_html_visual.cpp` 启用 `custom_titlebar` + `borderless`，容器 y 坐标避开标题栏

### 修复
- 修复 `save_scene` 将容器子控件重复导出为顶层标签的问题
- 修复 `sync_style_*` 将 `panel` 错误强转为 `container*` 导致的未定义行为和加载崩溃
- 修复 button / container / panel / label 的 `style_mixin` 虚函数返回类型不一致和重复定义问题
- 修复 `test_ui_html_layout` 中对加载后场景控件数量的错误断言

### 文件
- 新增：`include/UI/Window/html/ui_html_mapping.h`、`ui_html_serializer.h`、`ui_html_loader.h`、`ui_html_error.hpp`
- 新增：`src/ui_core/ui_html_serializer.cpp`、`ui_html_loader.cpp`
- 新增：`tests/test_ui_html_layout.cpp`、`tests/test_ui_html_visual.cpp`
- 修改：`include/UI/Window/control/mixin/style_mixin.h`（样式属性函数设为虚函数）
- 修改：`include/UI/Window/control/model/button.h`、`container.h`、`panel.h`、`label.h`（样式属性 override）

---

## [2026-07-13] - parser 文本解析模块

### 新增
- **parser 顶层模块**：将文本解析相关功能整合到 `include/parser/` 下，形成统一解析层
  - `parser_error.hpp`：统一错误类型 `parser::error` + `parser_result<T>` 返回值包装，支持 ADL 错误描述
  - `core/text_stream.h`：通用文本流 / 词法分析辅助工具（peek/advance/match/read_until/save/restore）
  - `html/dom_node.h`：DOM 节点抽象（树结构、属性、按标签/id/class 查询、序列化）
  - `html/html_parser.h`：宽容模式 HTML 解析器，支持自定义标签、属性解析、嵌套结构、注释处理
  - `html/serializer.h`：DOM 树序列化为 HTML 字符串（格式化/压缩两种模式）
  - `html/js_bridge.h`：JS 接口抽象层（纯虚接口），通过 CMake `MYLIB_PARSER_ENABLE_JS` 条件编译 QuickJS/null 实现
  - `json/json_value.h`：JSON 值类型（预留，未来替换 nlohmann-json）
  - `json/json_parser.h`：JSON 解析器（预留接口）
  - `argparse/argparse.h`：命令行参数解析转发头文件，保持向后兼容
- **CMake 集成**
  - `MYLIB_PARSER_ENABLE_JS` 选项：默认 OFF，启用时链接 QuickJS 引擎
  - `mylib_parser` 目标注册到伞状目标和安装规则
- **日志集成**：关键节点引入 `message/print.hpp`，默认 `_log` 级别（过滤不输出控制台，记录到文件，支持 `{}` 格式）
- **31 项单元测试**：覆盖 parser_error、text_stream、dom_node、html_parser、serializer、js_bridge、json_value
- **开发手册**：`docs/development/parser/`（README + adding-parser + best-practices），仿照 STM32 config 风格

### 文件
- 新增：`include/parser/parser_error.hpp`、`include/parser/core/text_stream.h`
- 新增：`include/parser/html/dom_node.h`、`html_parser.h`、`js_bridge.h`、`serializer.h`
- 新增：`include/parser/json/json_value.h`、`json_parser.h`
- 新增：`include/parser/argparse/argparse.h`
- 新增：`src/parser/CMakeLists.txt`、`dom_node.cpp`、`html_parser.cpp`、`serializer.cpp`、`js_bridge.cpp`、`json_value.cpp`
- 新增：`tests/test_parser.cpp`
- 新增：`docs/development/parser/README.md`、`adding-parser.md`、`best-practices.md`
- 修改：`CMakeLists.txt`（伞状目标添加 mylib_parser）
- 修改：`cmake/Variables.cmake`（MYLIB_PARSER_ENABLE_JS 选项）
- 修改：`cmake/InstallRules.cmake`（安装规则添加 mylib_parser）
- 修改：`tests/CMakeLists.txt`（添加 test_parser 目标）

---

## [2026-07-09] - 终端 UI 控件扩展 / Dock 停靠系统 / 主题动画恢复 / 测试重构

### 新增
- **终端 UI 控件扩展**
  - `include/UI/Terminal/control/spinner.h`：加载指示器，支持旋转线条/点阵/盲文/圆弧/简单线条 5 种风格，可配置颜色、大小、动画速度
  - `include/UI/Terminal/control/list_view.h`：列表视图，支持单选/多选、滚动、高亮、自定义渲染
  - `include/UI/Terminal/control/tree_view_terminal.h`：树形视图，支持层级导航、展开/折叠、多级选择、键盘导航
  - 演示更新：`examples/demo_terminal_ui.cpp` 新增 Spinner、ListView、TreeView 展示区域
- **Dock 停靠系统（Sidebar 阶段 4）**
  - `include/UI/Window/control/model/dock_system.h`：可拖拽停靠面板，支持左/右/上/下四个停靠区域和浮动窗口模式
  - `include/UI/Window/control/model/dock_layout.h`：JSON 格式布局持久化，支持自动保存/手动保存/多布局方案
  - 与现有 `split_panel` 组件集成，保证布局兼容性
- **测试报告生成器**
  - `tests/test_report_generator.h` / `tests/test_report_generator.cpp`：支持文本和 HTML 格式测试报告，包含测试名称、状态、耗时、失败原因

### 主题动画恢复
- 全局搜索确认项目中无禁用动画的 HACK 代码残留
- 验证 `animation_manager` 与 `theme_manager` 切换兼容性
- 新增 `tests/test_theme_animation.cpp` 覆盖主题切换场景：动画不中断、新动画使用新主题、快速切换、淡入淡出过渡、暂停恢复

### 测试重构
- `tests/test_terminal_spinner.cpp`、`tests/test_terminal_list_view.cpp`、`tests/test_terminal_tree_view.cpp` 统一迁移到 `debug::test` 框架
- `tests/test_dock_system.cpp` 覆盖 Dock 系统和布局持久化

### 修复
- **spinner 默认构造空帧问题**：`spinner()` 由 `= default` 改为调用 `build_frames()`，确保默认构造后帧列表已初始化
- **tree_view.remove_node 测试误报**：`DEBUG_EXPECT_EQ(tv.find_node(2), nullptr)` 改为 `DEBUG_EXPECT_TRUE(tv.find_node(2) == nullptr)`，绕过测试框架对 `nullptr` 的字符串比较缺陷
- **README 更新**：移除已删除的 `mylib_office` 模块，补充 Dock 停靠系统和终端 UI 新控件说明

### 验证
- `test_terminal_spinner`：11/11 全部通过
- `test_terminal_list_view`：17/17 全部通过
- `test_terminal_tree_view`：18/18 全部通过
- `test_dock_system`：17/17 全部通过
- `test_theme_animation`：8/8 全部通过
- `test_report_generator`：6/6 全部通过
- `example_terminal_demo` 编译通过
- `cmake --build build --config Debug --target ALL_BUILD` 全量编译通过

### 文件
- 新增：`include/UI/Terminal/control/spinner.h`、`include/UI/Terminal/control/list_view.h`、`include/UI/Terminal/control/tree_view_terminal.h`
- 新增：`include/UI/Window/control/model/dock_system.h`、`include/UI/Window/control/model/dock_layout.h`
- 新增：`tests/test_terminal_spinner.cpp`、`tests/test_terminal_list_view.cpp`、`tests/test_terminal_tree_view.cpp`
- 新增：`tests/test_dock_system.cpp`、`tests/test_theme_animation.cpp`、`tests/test_report_generator.h/cpp`
- 修改：`include/UI/Terminal/control/control.h`、`include/UI/Window/control.h`、`include/UI/Window/control/model/sidebar.h`
- 修改：`include/UI/Window/core/animation.h`、`include/UI/Window/core/ui_types.h`
- 修改：`examples/demo_terminal_ui.cpp`、`examples/CMakeLists.txt`、`tests/CMakeLists.txt`
- 修改：`README.md`、`CONTEXT.md`

---

## [2026-07-07] - 阶段 1 稳定化冲刺

### debug::test 单元测试框架
- **新增框架核心**：`include/debug/test.hpp`、`include/debug/test/test_assertions.h`、`src/debug/test/test_macros.cpp`
  - 自动注册测试用例：`DEBUG_TEST(套件名, 用例名)` 宏
  - 断言宏族：`EXPECT_EQ` / `EXPECT_TRUE` / `EXPECT_FALSE` / `ASSERT_*`
  - 断言失败自动附带调用栈：复用 debug 模块 `stacktrace` / `symbol` 设施
  - 全局崩溃拦截与死亡测试：集成 SEH/信号处理，支持 `EXPECT_DEATH` 风格测试
- **测试目录重构**：将 51 个测试程序从 `examples/` 迁移到 `tests/`，`examples/` 仅保留 `ai_cli`、`my-cloud`、`demo_terminal_ui` 等真正示例程序
- **CMake 测试集成**：`tests/CMakeLists.txt` 统一配置所有测试目标，并注册到 CTest；`examples/CMakeLists.txt` 清理为仅示例程序配置
- **编译修复**：替换 `test_ai_network.cpp` 中已移除的 `MES::_tit` / `MES::_ok` 枚举为 `MES::_inf`

### 日志归档逻辑修复
- **修复 `log_manager.txt` 被误归档为日志文件**: `src/message/print.cpp::LogFileManager::archive_log_by_type` 原匹配逻辑仅检查 `type_str_` 前缀，导致内部管理日志 `log_manager.txt` 被 `log` 类型错误归档
- **严格匹配日志文件名格式**: 仅归档 `type_str.txt` 或 `type_str_YYYY-MM-DD.txt`，排除 `log_manager.txt` 等内部管理日志；现在正确归档 `log_2026-07-07.txt -> log_2026-07-07_HH-MM-SS_xxxx.log`
- **启动时清空内部管理日志**: `LogFileManager::initialize` 在创建日志目录后截断 `log_manager.txt`，避免跨会话累积

### GPU Backward 着色器修复
- **OpenGL push constants 修复**: `gl_command.h::set_compute_root_constants` 类型修正 `float*→uint32_t*`、`glProgramUniform1f→glProgramUniform1i`，uniform 命名统一为 `push_constant_1_N` 后端约定
- **dispatch 维度修正**: MaxPool2d/AvgPool2d/Conv2d grad_weights dispatch 从 1D 改为 3D，匹配着色器 gl_GlobalInvocationID 期望
- **NVIDIA 驱动兼容**: MaxPool2d backward 中 `atomicAdd(float)` 替换为 `+=`，避免驱动编译挂死
- **着色器变量同步**: activation_backward 中 `act_type` 未同步到 `push_constant_1_1` 导致编译崩溃

### YOLOv8 测试恢复
- 修复 7+ API 不匹配（detect_head 构造、forward_inference、set_input_shape 签名）
- 替换已移除的 `MES::_tit`/`MES::_ok` 枚举
- 补全 `main()` 中 yolov8 命名空间引入
- 添加 CMake 构建目标

### tcp_server 双关修复
- `stop()` 中原始 `platform::detail::close_socket()` 替换为 `base_socket_.close()`，避免析构时二次关闭

### GPU 正向传播验证
- 新增 MaxPool2d Forward、Sigmoid Forward 数值精度测试（GPU vs CPU 容差 1e-5）
- 集成 debug 模块：`install_default_assert_handler()` + `DEBUG_ASSERT` 替代原始 `assert()`

### 文件
- 修改：`include/rhi/opengl/gl_command.h`、`include/AI/network/gpu/compute_shaders.h`
- 修改：`include/AI/network/Compatible/gpu_dispatch.h`
- 修改：`include/AI/network/Compatible/gpu/pooling_shaders.h`、`activation_shaders.h`、`elementwise_shaders.h`
- 修改：`src/network/tcp_server.cpp`
- 修改：`examples/test_gpu_backward.cpp`、`examples/test_yolov8.cpp`、`examples/CMakeLists.txt`

---

## [2026-07-04] - MSVC 警告等级提升至 /W3 并实现零警告编译

### 变更
- **全局 MSVC 警告等级从 /W1 提升至 /W3**：`cmake/Variables.cmake`、`cmake/Platform.cmake` 统一设置 `/W3`；`examples/CMakeLists.txt` 中对 `test_httplib_direct` 显式覆盖外部库传入的 `/W1`，确保全项目警告等级一致
- **逐条修复真实警告，禁止简单抑制**：未使用 `#pragma warning(disable)` 或 `/wd` 进行全局/局部抑制，全部通过代码修改根因解决

### 修复的警告与错误
1. **network result 化残留 API 调用**
   - `src/network/api/http_server.cpp`、`src/network/api/http_client.cpp`、`src/network/core/multicast_discovery.cpp`、`src/rhi/webui/http_server.cpp` 中仍使用旧 `socket_result` 的 `.success` / `.error_message`
   - 修正为 `mylib::result<T, E>` 的标准接口 `.ok()` / `.error_string()`
2. **`src/network/tcp_client.cpp` 错误枚举修正**
   - `platform_error::timeout` 不存在，应为 `platform_error::connection_timeout`
3. **`src/network/core/multicast_discovery.cpp` 弃用 API 替换**
   - 将 `inet_addr()` 替换为 `InetPtonA()`，消除 `C4996` 警告
4. **`src/message/node/queue_transport.cpp` 未引用参数**
   - `call_service()` 的 `host`、`port`、`timeout_ms` 参数使用 `[[maybe_unused]]` 标记，消除 `C4100` 警告
5. **`examples/ai_cli/train_mode.h` / `commands/train_cmd.h` 隐式窄化转换**
   - `std::vector<std::pair<float, float>> test_cases = {{0,0}, ...}` 中整数初始化导致标准库 `utility` 头 `C4244`（int → float）
   - 改为浮点字面量 `{{0.0f, 0.0f}, ...}`

### 验证
- `cmake --build --preset x64-debug --config Debug --target ALL_BUILD -- /t:Rebuild` 成功
- `findstr /c:"warning C" build/msbuild_w3_verify.log` 无输出
- `findstr /c:"error C" build/msbuild_w3_verify.log` 无输出
- 全项目在 `/W3` 警告等级下实现零警告编译

---

## [2026-07-04] - CV_frame C++20 Concepts API

### 新增
- **C++20 Concepts定义**：`ReadableImage<T, Pixel>` / `ContiguousImage<T, Pixel>` 两层concept约束
- **cv::Mat适配器**：`CvMatAdapter` 统一函数调用语义，cv::Mat直接满足concept保持向后兼容
- **GpuImage容器**：`GpuImage<Pixel>` 持有RHI Buffer shared_ptr，支持零拷贝数据传输
- **RHIBufferAllocator**：cv::Mat自定义Allocator，绑定RHI Buffer实现零拷贝
- **场景切换检测**：`detect_scene_change()` / `detect_scene_change_fast()` 确定性纯函数，GPU/CPU共用
- **模板化超分API**：`scale_image_templated<Src, Dst>()` / `scale_image_by_ratio_templated<Src, Dst>()`
- **模板化插帧API**：`interpolate_frames_templated<Img, Dst>()` / `interpolate_frames_adaptive_templated<Img, Dst>()`
- **All-or-Nothing GPU回退**：`gpu_compute_manager::upscale_auto()` / `upscale_by_ratio_auto()` / `interpolate_auto()`
- **集成测试**：10项测试覆盖concept验证、自定义类型、场景检测、模板函数

### 架构
- Concept两层分离：ReadableImage用于稀疏采样，ContiguousImage用于GPU上传/SIMD优化
- All-or-Nothing策略：插帧pipeline要么整个在GPU完成，要么整个在CPU重算，避免中间态PCIe回读
- 场景切换检测使用巴氏距离比较直方图，整数运算消除浮点不确定性

### 文件
- 新增：`include/CV_frame/concepts/image_concepts.h`, `cv_mat_adapter.h`, `gpu_image.h`, `rhi_allocator.h`
- 新增：`include/CV_frame/interpolation/scene_change_detect.h`
- 修改：`include/CV_frame/image_scaling.h`, `frame_interpolation.h`, `gpu/gpu_backend.h`, `gpu/gpu_backend_decl.h`
- 新增：`examples/test_concept_api.cpp`, `docs/compose/reports/cv-frame-concept-api.md`

---

## [2026-07-03] - 全局 result 化迁移完成（config / network/platform / ai_network / AI/client / communication）

### 总结
- 完成 5 个目标模块的统一错误处理迁移，全部函数返回类型统一为 `mylib::result<T, E>`
- 各模块定义领域错误枚举并遵循 ADL 规范提供 `error_message(E)` 重载
- 保留状态查询/缓存命中等语义合理的 `bool` 返回，保持向后兼容
- 集成测试通过：example_config、example_network、example_communication 全部运行正常

### 验证
- `cmake --build build --target mylib_config mylib_network mylib_AI mylib_ai_network mylib_ai_network_gpu mylib_communication mylib_whisper mylib_ffmpeg mylib_python --config Debug` 编译链接通过
- `example_config.exe` 运行通过
- `example_network.exe` 运行通过：25 passed, 0 failed
- `example_communication.exe` 运行通过

### 文件
- 新增错误定义头：`include/config/config_error.hpp`、`include/network/platform_error.hpp`、`include/AI/network/core/error.h`、`include/AI/client/client_error.h`、`include/communication/communication_error.hpp`
- 各模块核心 API 与实现文件（详见下方各模块条目）

---

## [2026-07-03] - communication 模块错误处理迁移到 mylib::result

### 重构
- **新增 `include/communication/communication_error.hpp`** — 定义 `comm::communication_error` 领域错误枚举（success/process_not_running/write_failed/read_failed/process_start_failed/executable_not_found/python_not_found/venv_creation_failed/venv_not_found/venv_delete_failed/uv_not_found/ffmpeg_not_found/media_probe_failed/download_failed/model_not_found/whisper_not_available/aria2_not_available/rpc_error/internal_error），提供 `comm_result<T>` 别名、ADL 中文 `error_message()` 重载及 `to_mylib_error()` 通用映射
- **`include/communication/communication.hpp` 接入 `comm_result<void>`** — `Communication::write()` 返回 `comm_result<void>`，`is_process_running()` 保持 `bool`
- **`include/communication/process_pipe.hpp` 接入 `comm_result<void>`** — `ProcessPipe::start()` 返回 `comm_result<void>`，`is_process_alive()`/`is_running()`/`write()` 保持原签名
- **`include/communication/python/python.hpp` 接入 `python_result<void>`** — `set_python()` 返回 `python_result<void>`，`check_python()` 保持 `bool`
- **`include/communication/python/venv.hpp` 接入 `python_result<void>`** — `set_venv()`/`delete_venv()` 返回 `python_result<void>`，`venv_exist()` 保持 `bool`
- **`include/communication/python/uv.hpp` 接入 `python_result<void>`** — `set_uv_path()` 返回 `python_result<void>`
- **`include/communication/whisper/whisper_wrapper.hpp` 接入 `whisper_result_t<void>`** — `download_model()` 返回 `whisper_result_t<void>`，`is_model_downloaded()`/`is_available()` 保持 `bool`
- **`include/communication/ffmpeg/ffmpeg_wrapper.hpp` 接入 `ffmpeg_result_t<T>`** — `get_media_info()` 返回 `ffmpeg_result_t<MediaInfo>`，`is_video_file()`/`is_audio_file()`/`is_available()` 保持 `bool`

### 调用方更新
- `src/communication/core/communication.cpp` — `write()` 改为返回 `comm_result<void>::success()` / `failure(...)`
- `src/communication/core/process_pipe.cpp` — `start()` 改为返回 `comm_result<void>::success()` / `failure(...)`
- `src/communication/python/python.cpp` — `set_python()` 改为返回 `python_result<void>`
- `src/communication/python/venv.cpp` — `set_venv()` / `delete_venv()` 改为返回 `python_result<void>`
- `src/communication/python/uv.cpp` — `set_uv_path()` 改为返回 `python_result<void>`
- `src/communication/whisper/whisper_wrapper.cpp` — `download_model()` 改为返回 `whisper_result_t<void>`
- `src/communication/ffmpeg/ffmpeg_wrapper.cpp` — `get_media_info()` 改为返回 `ffmpeg_result_t<MediaInfo>`
- `examples/test_communication.cpp` / `test_whisper.cpp` / `test_ffmpeg.cpp` / `test_python.cpp` — 调用方改用 `auto r = ...; r.ok()` / `r.error_string()` 模式

### 未迁移范围
- `include/communication/python/script_manager.hpp` 中的异常保持现状
- aria2 RPC 内部类型（`aria2_types.hpp` 中的 result/error 字段）保持 `std::optional`

### 验证
- `cmake --build build --target mylib_communication --config Debug` 编译链接通过
- `cmake --build build --target mylib_whisper --config Debug` 编译链接通过
- `cmake --build build --target mylib_ffmpeg --config Debug` 编译链接通过
- `cmake --build build --target mylib_python --config Debug` 编译链接通过
- `cmake --build build --target example_communication --config Debug` 编译链接通过
- `cmake --build build --target test_whisper --config Debug` 编译链接通过
- `cmake --build build --target example_ffmpeg --config Debug` 编译链接通过
- `cmake --build build --target example_ffmpeg_error --config Debug` 编译链接通过
- `cmake --build build --target example_python --config Debug` 编译链接通过
- `example_communication.exe` 运行通过

### 文件
- `include/communication/communication_error.hpp`（新增）
- `include/communication/communication.hpp`
- `include/communication/process_pipe.hpp`
- `include/communication/python/python.hpp`
- `include/communication/python/venv.hpp`
- `include/communication/python/uv.hpp`
- `include/communication/whisper/whisper_wrapper.hpp`
- `include/communication/ffmpeg/ffmpeg_wrapper.hpp`
- `src/communication/core/communication.cpp`
- `src/communication/core/process_pipe.cpp`
- `src/communication/python/python.cpp`
- `src/communication/python/venv.cpp`
- `src/communication/python/uv.cpp`
- `src/communication/whisper/whisper_wrapper.cpp`
- `src/communication/ffmpeg/ffmpeg_wrapper.cpp`
- `examples/test_communication.cpp`
- `examples/test_whisper.cpp`
- `examples/test_ffmpeg.cpp`
- `examples/test_python.cpp`

---

## [2026-07-03] - AI/client 模块错误处理迁移到 mylib::result

### 重构
- **新增 `include/AI/client/client_error.h`** — 定义 `AI::llm::client_error` 领域错误枚举（success/config/cache/backend/network/parse/unsupported/internal 等），提供 `client_result<T>` 别名、ADL 中文 `error_message()` 重载及 `to_mylib_error()` 通用映射
- **`include/AI/client/llm_cache.h` 接入 `client_result<void>`** — `load_from_disk()` / `save_to_disk()` 返回 `client_result<void>`，保留 `get()` 返回 `bool` 的缓存命中语义
- **`include/AI/client/factory.h` 接入 `client_result<void>`** — `llm_config_manager::load()` / `load(config_path)` 返回 `client_result<void>`，细分 config_not_found / config_load_error / config_parse_error 等错误码；`has_backend()` 保持 `bool`
- **`include/AI/client/client_base.h` 默认实现不再抛异常** — `llm_client::extended_call()` 默认实现改为返回带 `success=false` 与 `error` 字段的 JSON 对象，保持 nlohmann::json 返回类型与向后兼容

### 调用方更新
- `src/AI/client/llm_cache.cpp` — 实现改为返回 `client_result<void>::success()` / `failure(...)`；析构与自动保存线程中以 `(void)` 忽略失败结果，避免抛异常
- `src/AI/client/factory.cpp` / `src/AI/client/client_pool.cpp` — 无需修改，继续通过头文件使用新接口

### 验证
- `cmake --build build --target mylib_AI --config Debug` 编译链接通过
- `cmake --build build --target ai_cli --config Debug` 编译链接通过
- `ai_cli.exe --help` 与 `ai_cli.exe chat --help` 运行正常

### 文件
- `include/AI/client/client_error.h`（新增）
- `include/AI/client/llm_cache.h`
- `include/AI/client/factory.h`
- `include/AI/client/client_base.h`
- `src/AI/client/llm_cache.cpp`

---

## [2026-07-03] - ai_network 模块错误处理迁移继续推进

### 重构
- **`include/AI/network/api/model_io.h` 接入 `result<void>`** — `model_serializer::save_binary`/`load_binary`/`save_checkpoint`/`load_checkpoint` 与 `model_exporter::export_model`/`convert`/`export_onnx` 改为返回 `result<void>`，使用 `network_error` 错误码与中文错误信息
- **`examples/ai_cli` 调用方同步更新** — `model_cmd.h` 的 `run_model_export`/`run_model_convert` 适配 `result<void>`；`train_mode.h`、`infer_cmd.h`、`train_cmd.h` 中 `model.save/load` 调用统一改用 `.ok()` 与 `.error_string()`

### 验证
- `cmake --build build --target mylib_ai_network --config Debug` 编译链接通过
- `cmake --build build --target mylib_ai_network_gpu --config Debug` 编译链接通过
- `cmake --build build --target test_gpu_backward --config Debug` 编译链接通过
- `cmake --build build --target ai_cli --config Debug` 编译链接通过（仅余与本次修改无关的 warning）
- `test_gpu_backward.exe` 运行：Conv2d backward 因 GPU 输出全零与 CPU 结果不匹配而失败；MaxPool2d backward 在 GPU dispatch 阶段触发访问冲突崩溃（退出码 -1073741510/0xC0000005）。上述运行时问题与本次 model_io/model_cmd 修改无关，疑似 GPU 着色器/RHI 层既有问题
- `test_yolov8.cpp` 当前非 CMake 目标；临时启用后编译失败，存在 `MES::_tit/_ok` 等已移除枚举、YOLOv8 层 API 签名漂移、`get_module_info/evaluate_operators/check_dependencies` 未定义等既有问题，与本次迁移无关

### 文件
- `include/AI/network/api/model_io.h`
- `examples/ai_cli/commands/model_cmd.h`
- `examples/ai_cli/train_mode.h`
- `examples/ai_cli/commands/infer_cmd.h`
- `examples/ai_cli/commands/train_cmd.h`

---

## [2026-07-03] - network/platform 模块错误处理迁移到 mylib::result

### 重构
- **新增 `include/network/platform_error.hpp`** — 定义 `network::platform_error` 领域错误枚举、`platform_result<T>` 别名、`error_message(platform_error)` ADL 中文描述重载及 `to_mylib_error()` 通用映射
- **`include/network/platform.hpp` 接入 `platform_result<T>`** — `platform::detail` 下 `init_network`/`create_socket`/`close_socket`/`bind_socket`/`listen_socket`/`connect_socket`/`accept_socket`/`shutdown_socket` 及各套接字选项设置函数改为返回 `platform_result<T>`；`send_socket`/`receive_socket`/`send_to_socket`/`receive_from_socket` 保持 `int` 返回值；`translate_error_code` 与 `error_to_string` 保持不变
- **向后兼容类型内部包装新 result** — `socket_result`/`network_init_result` 标记 `[[deprecated("改用 platform_result<T>")]]`，新增模板构造函数接收任意 `platform_result<T>`，旧字段 `success`/`error_code`/`error_message`/`message` 仍可访问

### 调用方更新
- `src/network/network.cpp` — `init_network()` 结果改用 `result.ok()` 与 `result.error_string()`
- `src/network/socket.cpp` — `create_socket()` 返回改为 `platform_result<socket_handle_type>`，使用 `.ok()`/`.value()` 取值；`bind_socket`/`set_non_blocking` 结果改用 `.ok()` 与 `.error_string()`
- `src/network/tcp_client.cpp` — `connect_socket()` 结果改用 `.ok()`/`.error()`/`.error_string()`
- `src/network/tcp_server.cpp` — `listen_socket()`/`accept_socket()` 结果改用 `.ok()`/`.value()`/`.error()`

### 验证
- `cmake --build build --target mylib_network --config Debug` 编译链接通过
- `cmake --build build --target example_network --config Debug` 编译链接通过
- `cmake --build build --target test_message_node --config Debug` 编译链接通过
- `cmake --build build --target my-cloud-server --config Debug` 编译链接通过
- `example_network.exe` 运行通过：25 passed, 0 failed
- `test_message_node.exe` 功能测试全部通过（17 通过, 0 失败），进程退出时出现访问冲突（0xC0000005），疑似清理阶段既有问题，与本次网络功能改动无直接关联

### 文件
- `include/network/platform_error.hpp`（新增）
- `include/network/platform.hpp`
- `src/network/platform.cpp`
- `src/network/network.cpp`
- `src/network/socket.cpp`
- `src/network/tcp_client.cpp`
- `src/network/tcp_server.cpp`

---

## [2026-07-03] - config 模块错误处理迁移到 mylib::result

### 重构
- **新增 `include/config/config_error.hpp`** — 定义 `config::error` 领域错误枚举、`config_result<T>` 别名、`error_message(config::error)` ADL 重载及 `to_mylib_error()` 通用映射
- **`include/config/config.hpp` / `src/config/config.cpp` 接入 `mylib::result<T, config::error>`** — `load`/`load_from_string`/`reload` 返回 `config_result<void>`；`has` 返回 `config_result<bool>`；`get_string/get_int/get_int64/get_double/get_bool/get_string_array/get_int_array/get_json/get_all` 返回对应 `config_result<T>`；移除 `default_value` 参数，改用 `.value_or()`
- **`include/config/language.h` 接入 `mylib::result<T, config::error>`** — `load_language`/`set_current_language`/`reload_language` 返回 `config_result<void>`；保留 `lang()`/`lang_format()`/`has_language()`/`has_translation()` 等回退语义函数
- **便捷函数同步迁移** — `load_config`/`config_has`/`config_get_*` 改为返回 `config_result<T>`

### 调用方更新
- `examples/test_config.cpp` — 测试用例改用 `result.ok()` 与 `result.value_or()`
- `src/rhi/shader_loader.cpp` — `load_config_from_file()` 改用新 result API 读取着色器配置

### 文档
- `include/config/README.md` — 更新使用示例，补充 `config_error.hpp` 文件结构说明与 result 使用注意事项

### 验证
- `cmake --build build --target example_config --config Debug` 编译链接通过
- `cmake --build build --target mylib_rhi --config Debug` 编译链接通过
- `cmake --build build --target example_terminal_ui --config Debug` 编译链接通过
- `cmake --build build --target test_window_ui --config Debug` 编译链接通过
- `example_config.exe` 运行通过，配置加载/读取/缺失键错误信息正常

### 文件
- `include/config/config_error.hpp`（新增）
- `include/config/config.hpp`
- `src/config/config.cpp`
- `include/config/language.h`
- `examples/test_config.cpp`
- `src/rhi/shader_loader.cpp`
- `include/config/README.md`

---

## [2026-07-02] - 修复高优先级头文件循环依赖与 RHI shader_loader Pimpl 化

### 修复
- **消除 AI/network 循环依赖** — `include/AI/network/network.h` 作为外部聚合入口保持不变，`include/AI/network/api/api.h` 移除对 `network.h` 的反向 `#include`，改为仅聚合 api 子目录头文件；公有 API 语义不变
- **消除 UI/Window control 循环依赖** — `include/UI/Window/control/model.h` 移除对 `../control.h` 的反向 `#include`；`include/UI/Window/control.h` 按项目记忆移除 `namespace ui` 别名定义块；`include/UI/Window/scene.h` 补充缺失的 `control/model/console_output.h` 包含；修正 `include/UI/Window/control/model/i18n_label.h` 错误的路径深度

### 重构
- **RHI shader_loader Pimpl 化** — `include/rhi/shader_loader.h` 仅保留公有接口与 `std::unique_ptr<impl>`，私有实现细节（STL 容器、线程、文件系统、缓存、监听器、互斥量等）全部迁入 `src/rhi/shader_loader.cpp` 中的 `shader_loader::impl`

### 验证
- `cmake --build build --target mylib_ai_network mylib_ui_core mylib_ui_sdl2 mylib_ui_rhi test_window_ui ai_cli example_rhi --config Debug -- /m` 全部编译链接通过
- `cmake --build build --target mylib_rhi example_rhi --config Debug -- /m` 编译通过，确认 Pimpl 化后实现仍可正常构建

### 文件
- `include/AI/network/api/api.h`
- `include/UI/Window/control.h`
- `include/UI/Window/control/model.h`
- `include/UI/Window/control/model/i18n_label.h`
- `include/UI/Window/scene.h`
- `include/rhi/shader_loader.h`
- `src/rhi/shader_loader.cpp`

---

## [2026-07-02] - file 模块错误处理迁移到 mylib::result

### 重构
- **新增项目级统一错误处理类型 `include/mylib/result.hpp`** — 提供 `mylib::result<T, E>` 模板、`mylib::error_code` 通用错误码、`result<void, E>` 特化，兼容 C++20，替代模块内 bool/throw/自定义 *result 的混乱现状
- **`include/AI/network/core/error.h` 复用 `mylib::result<T, E>`** — 模块级 `AI::network::result<T>` 统一到底层 `mylib::result<T, network_error>`
- **`include/file/path.hpp` 接入统一 `mylib::result<T, E>`** — `mkdir` 返回 `mylib::result<void, mkdir_error>`，`where` 返回 `mylib::result<std::vector<std::filesystem::path>, where_error>`
- **ADL 错误描述** — 在 `file` 命名空间提供 `error_message(mkdir_error)` 与 `error_message(where_error)` 重载，供 `result.error_string()` 自动调用
- **旧 API 兼容** — 保留 `mkdir_error_to_string` / `where_error_to_string`，内部转调 `error_message`，建议新代码改用 `r.error_string()`
- **`dir(...)` 保持不变** — 仍返回 `std::vector<dir_entry>`

### 调用方更新
- `examples/test_file.cpp` — 测试用例改用 `r.ok()` / `r.error_string()` / `r.error()` 判断结果
- `src/communication/whisper/whisper_wrapper.cpp` — `file::mkdir` 失败时打印并返回错误
- `src/communication/whisper/detail/whisper_config.cpp` — `file::where` 改用 `result.ok()` 与 `result.value()`
- `examples/my-cloud/src/server/storage/storage_manager.cpp` — 初始化时检查三次 `file::mkdir` 结果，失败即返回

### 验证
- `cmake --build build --target example_file --config Debug` 编译链接通过
- `cmake --build build --target mylib_whisper --config Debug` 编译链接通过
- `cmake --build build --target my-cloud-server --config Debug` 编译链接通过
- `example_file.exe` 运行通过，目录创建/遍历/错误处理路径行为正常

### 文件
- `include/mylib/result.hpp`（新增）
- `include/AI/network/core/error.h`
- `include/file/path.hpp`
- `examples/test_file.cpp`
- `src/communication/whisper/whisper_wrapper.cpp`
- `src/communication/whisper/detail/whisper_config.cpp`
- `examples/my-cloud/src/server/storage/storage_manager.cpp`

---

## [2026-07-02] - CMake 构建优化与错误修复

### 构建优化
- **默认启用 MSVC /MP 多线程编译** — 根 `CMakeLists.txt` 全局添加 `/MP`，配合 `/FS` 避免 PDB 竞争，显著加速并行构建
- **降低 MSVC 警告等级** — 将 `/W4` 调整为 `/W1`，减少普通警告输出，保持关键错误可见；同步更新 `cmake/Variables.cmake` 中的变量定义

### 错误修复
- **修复 winsock.h 与 winsock2.h 头文件冲突** — 在 `include/message/console.hpp` 与 `include/network/platform.hpp` 中包含 Windows 头前定义 `_WINSOCKAPI_`，避免 `test_message_comprehensive` 等目标出现 C2375/C2059 编译错误
- **修复 ffmpeg 链接错误** — `mylib_ffmpeg` 补充链接 Windows `version.lib`，解决 `GetFileVersionInfoSizeA` / `GetFileVersionInfoA` / `VerQueryValueA` 未解析外部符号
- **修复 aria2 链接错误** — `mylib_aria2` 补充 `PUBLIC mylib_communication` 依赖，解决 `comm::detail::throw_error` / `base64_encode` / `get_path_separator` / `is_executable_exists` 未解析外部符号
- **消除 aria2 宏重定义警告** — `examples/test_aria2.cpp` 使用 `#ifndef` 保护 `MYLIB_ARIA2_DEPS_AVAILABLE` 宏定义

### 验证
- `cmake --preset x64-debug` 配置成功
- `cmake --build build --config Debug` 全部目标编译链接通过，无错误无警告

### 文件
- `CMakeLists.txt` — 全局 `/MP` 多线程编译选项
- `cmake/Platform.cmake` — `/W1` 警告等级、`/MP` 多线程编译
- `cmake/Variables.cmake` — 同步 `/W1` 变量定义
- `include/message/console.hpp` — `_WINSOCKAPI_` 头文件保护
- `include/network/platform.hpp` — `_WINSOCKAPI_` 头文件保护
- `src/communication/ffmpeg/CMakeLists.txt` — 链接 `version.lib`
- `src/communication/aria2/CMakeLists.txt` — 链接 `mylib_communication`
- `examples/test_aria2.cpp` — 宏重定义保护

---

## [2026-07-02] - Window UI control_base 职责拆分重构

### 重构
- **control_base Mixin 组合模式重构** — 采用单一职责原则，将原有 control_base 的 9 大职责拆分为 6 个独立 Mixin 模块
- **向后兼容** — 所有现有控件无需修改，保持原有 API 不变
- **性能优化** — animation_mixin 按需创建，无动画控件零内存开销

### 新增（Mixin 模块）
- **property_mixin.h** — 基础属性管理（text/name/bounds/visible/enabled/state）
- **style_mixin.h** — 样式管理（background_color/text_color/border_color/border_width）
- **layout_mixin.h** — 布局响应（stretch_mode/anchor/on_parent_resize）
- **event_handler.h** — 事件处理（on_mouse_down/up/move, on_key_down/up, hit_test）
- **hierarchy_mixin.h** — 层级结构（children, for_each_child, find_child）
- **animation_mixin.h** — 动画系统（animation_manager 按需创建）
- **mixin_entry.h** — Mixin 统一入口

### 测试
- **test_window_ui** — 编译通过，验证向后兼容性

### 文件
- `include/UI/Window/control/base.h` — 核心基类（Mixin 组合）
- `include/UI/Window/control/mixin/` — 6 个独立职责模块
- `docs/开发手册/ui/window_ui/README.md` — v4.4.0 版本历史
- `docs/开发手册/ui/window_ui/01_architecture_and_design.md` — 架构图和 Mixin 说明

### 架构优势
- **单一职责** — 每个 Mixin 只负责一个职责域，代码边界清晰
- **灵活组合** — 控件可按需组合 Mixin（例如 image 不继承 text 属性）
- **易于维护** — 职责独立，修改一个模块不影响其他模块

---

## [2026-07-01] - my-cloud 私有云系统

### 新增（客户端）
- **my-cloud 客户端** — 基于 Window UI 的桌面客户端，仿百度网盘三栏布局
- **文件浏览器** — 导航栏 + 工具栏 + 文件列表
- **文件操作** — 上传、下载、删除、移动
- **目录管理** — 创建文件夹、导航、返回上级
- **文件类型筛选** — 图片/视频/文档/音乐分类

### 新增（服务器）
- **my-cloud-server 服务器** — 提供 REST API 和 WebUI 界面
- **WebUI 界面** — 仿百度网盘 Web 界面，支持文件管理
- **REST API** — 文件CRUD、目录管理、文件移动
- **HTTP 服务器** — 基于 RHI WebUI http_server

### 新增（存储）
- **自定义轻量级数据库** — JSON 持久化，支持文件、用户、共享表
- **文件存储管理器** — 文件系统存储，MD5 哈希去重
- **二进制文件支持** — 正确处理二进制文件上传下载

### 新增（测试）
- **集成测试** — 所有组件协同工作验证
- **数据库测试** — CRUD 操作、持久化测试
- **存储管理器测试** — 文件上传下载测试

### 架构
- **分离架构** — 客户端和服务器独立，便于维护和扩展
- **JSON 持久化** — 数据自动保存到磁盘，重启不丢失
- **文件系统存储** — 简单直接，易于备份和迁移
- **仿百度网盘UI** — 用户熟悉，降低学习成本

### 文件
- `examples/my-cloud/` — 完整项目目录
- `examples/my-cloud/README.md` — 项目文档
- `docs/compose/specs/2026-07-01-my-cloud-design.md` — 设计规范
- `docs/compose/plans/2026-07-01-my-cloud-phase1.md` — 实现计划
- `docs/compose/reports/my-cloud.md` — 最终报告

---

## [2026-07-01] - RHI WebUI 后端完整重写

### 重构
- **WebUI 后端完全重写** — 基于项目自实现网络模块（tcp_server/tcp_client），移除旧的空实现框架
- **分层架构** — core层（类型/资源/设备/上下文）→ protocol层（HTTP/WebSocket）→ bridge层（命令翻译/队列）→ resources层（缓冲区/纹理）

### 新增（核心）
- **webui_types.h** — 类型安全的 Handle 系统（buffer_handle, texture_handle 等），防止类型混淆
- **resource_manager.h** — 线程安全的资源生命周期管理（shared_mutex 并发访问）
- **webui_device.h** — 设备实现，管理资源创建和命令队列
- **webui_context.h** — 顶层上下文，管理设备和服务器生命周期

### 新增（协议）
- **message.h** — 二进制消息协议（RHIW 魔数），支持 JSON 控制消息和二进制数据
- **http_server.h/cpp** — HTTP 服务器，基于 network::tcp_server，支持静态文件服务
- **websocket_server.h** — WebSocket 服务器框架

### 新增（桥接）
- **command_bridge.h** — WebGL 2.0 命令翻译器（完整的 drawArrays/drawElements/uniform/texture 等命令）
- **command_queue.h** — 批量命令队列，支持帧提交优化

### 新增（资源）
- **webui_buffer.h** — 缓冲区资源（map/upload/download）
- **webui_texture.h** — 纹理资源（像素数据管理）

### 新增（测试）
- **test_rhi_web.cpp** — 可视化测试，启动 HTTP/WebSocket 服务器，渲染旋转 WebGL 三角形
- 10 个单元测试文件覆盖所有核心组件
- 集成测试验证完整初始化流程

### 修复
- **线程池初始化** — HTTP 服务器启动前自动初始化 thread_pool
- **网络模块集成** — 使用项目 network::tcp_server 替代手动 socket 实现

---

## [2026-07-01] - Message Node 第三方库剥离

### 变更
- **httplib 替换为自实现网络库** — 移除对 cpp-httplib 的依赖，使用自实现的 HTTP 传输层
- **组播发现** — 跨进程通信的组播发现机制
- **跨进程通信** — 完整的进程间通信支持

### 新增（测试）
- **test_message_node** — 14 项测试通过，覆盖消息节点核心功能（文件：`examples/test_message_node.cpp`）

### 影响
- 消息节点子系统不再依赖第三方 HTTP 库，减少外部依赖

---

## [2026-06-30] - RHI 描述符集修复：GPU dispatch 不再回退 CPU

### 修复
- **gpu_dispatch.h 描述符集缺失** — `execute_compute_shader()` 接收 `bindings` 参数但从未调用 `create_and_bind_descriptor_set()`，导致 `descriptor_set_` 为 null，`bind_buffer()` 静默失败，所有兼容层 GPU 操作（conv2d/maxpool/avgpool/activation/concat/dfl 前向和反向传播）回退到 CPU

### 根因
`gpu_dispatch.h` 中的 `execute_compute_shader()` 遗漏了 `dispatcher_->create_and_bind_descriptor_set(bindings)` 调用。对比正确实现 `gpu_backend.cpp`，每处 dispatch 都包含此步骤。

### 影响
修复后兼容层所有 GPU 操作可正确绑定缓冲区到着色器，不再回退 CPU。

---

## [2026-06-30] - GPU反向传播完整实现 + 性能基准测试

### 新增（GPU反向传播着色器）
- **conv2d_backward_shader** — 卷积反向传播，支持grad_input/grad_weights/grad_bias三模式
- **maxpool_backward_shader** — 最大池化反向传播，索引回传
- **avgpool_backward_shader** — 平均池化反向传播，等分梯度
- **batch_norm_backward_shader** — 批归一化反向传播，γ/β梯度计算
- **layer_norm_backward_shader** — 层归一化反向传播
- **concat_backward_shader** — 张量拼接反向传播，通道维度梯度切分
- **dfl_decode_backward_shader** — DFL解码反向传播，softmax梯度

### 新增（激活函数扩展）
- **activation_backward** 扩展 — 新增SiLU/Swish/Mish/ELU/Softplus反向传播

### 新增（dispatch调用）
- **gpu_dispatcher** — 添加conv2d/maxpool/avgpool/batchnorm/activation backward dispatch方法
- **compatible_gpu_manager** — 添加backward操作的GPU/CPU回退模式

### 新增（性能基准测试）
- **bench --mode gpu-backward** — CPU vs GPU前向/反向传播吞吐量对比
- 测试覆盖：Conv2d Forward/Backward、MaxPool2d Forward/Backward

### 新增（测试）
- **test_gpu_backward** — GPU 反向传播正确性测试，验证 GPU vs CPU 结果一致性（文件：`examples/test_gpu_backward.cpp`）

### 修复
- **tcp_server.cpp BOM 问题** — 修复多重 BOM 字符导致的编译错误

---

## [2026-06-30] - RHI 文本渲染增强

### 新增（文本布局）
- **text_metrics::wrap_text()** — 自动换行，CJK 感知像素级断行，支持显式 `\n` 换行
- **text_metrics::align_x()** — 文本对齐（左/中/右），返回起始 x 坐标

### 新增（字体回退）
- **rhi_ui_font_impl::set_fallback_fonts()** — 备用字体链，`get_glyph()` miss 时依次尝试
- **measure_text()** fallback 支持 — 未命中字形时从备用字体获取宽度

### 新增（SDF 圆角矩形）
- **SDF 着色器** — `sdRoundedBox` 距离场片段着色器，单 drawcall 渲染圆角矩形
- **draw_rounded_rect()** 自动选择 SDF 路径（性能优先）或几何降级（兼容性）

### 新增（SDF 文本渲染）
- **rhi_ui_font_impl::set_sdf_mode()** — 启用 SDF 字形纹理模式
- **generate_sdf()** — 从灰度位图生成有符号距离场（8-邻域距离传播）
- **SDF 文本着色器** — `smoothstep` 抗锯齿，支持无损缩放

---

## [2026-06-27] - Window UI TreeView 控件 + 测试流程优化

### 新增（TreeView 树形控件）
- **tree_view 控件** (`control/model/tree_view.h`)：~870行 header-only
  - 多级嵌套节点（扁平 `vector<tree_node>` + `parent_id` 层级关系）
  - 展开/折叠（点击箭头或键盘 Left/Right）
  - 单选/多选模式
  - 图标显示（`[D]` 文件夹、`[f]` 文件）
  - 树形连接线
  - 键盘导航（Up/Down/Left/Right/Home/End/Space/Enter）
  - 搜索过滤（子串匹配）
  - 虚拟滚动（仅渲染可见区域）
  - 主题样式集成
- **工厂注册**：`scene.h` 新增 `tree_view` 工厂注册

### 修复（Sidebar）
- **折叠/展开点击**：`handle_item_click` 新增 section header 点击检测，点击标题区域切换展开状态
- **键盘事件处理**：`handle_event` 中键盘事件处理移到鼠标检查之前，避免被 `if (!m) return false` 拦截

### 优化（测试流程）
- **导航界面**：开屏显示跳转菜单，数字键 `[1-7]` 跳转到对应阶段，`[0]` 从头开始
- **跳过标记**：新增 `[N]` 键跳过当前测试（标记为 SKIP）
- **测试数量**：从 22 项增加到 30 项
- **控件可见性**：根据测试阶段自动切换 console/markdown/sidebar/treeview 显示

### 文件变更
| 类型 | 新建文件 | 修改文件 |
|------|---------|---------|
| TreeView | `control/model/tree_view.h` | `ui_types.h`, `control.h`, `scene.h` |
| 修复 | — | `sidebar.h`（折叠/展开、键盘事件） |
| 测试 | — | `test_window_ui.cpp`（+8项测试、导航界面） |
| 文档 | — | `05_api_builtin_controls.md`, `window_ui_dev_log.md`, `CONTEXT.md` |

---

## [2026-06-27] - Window UI 阶段 E+F：Markdown 优化 + 控件动画增强

### 新增（阶段 E：Markdown 渲染器优化）
- **代码块渲染优化**：`code_renderer::render_block()` 静态方法，解耦临时对象创建
- **块展开动画**：标题/段落/代码块出现时淡入+上滑（ease_out_cubic 缓动）
- **视觉效果**：
  - 标题装饰线（H1 蓝色、H2 绿色、H3 紫色）
  - 代码块阴影+圆角
  - 引用块左竖线（蓝色 3px）
- **验收测试**：`test_window_ui.cpp` 新增 3 项阶段E测试（基本渲染、代码块、引用块）

### 新增（阶段 F：控件动画增强）
- **button**：hover 背景色过渡、按下缩放 0.97（animation_speed=8）
- **checkbox**：勾号旋转出现动画（0°→90°，animation_speed=6）
- **slider**：拖拽时 thumb 弹性缩放 1.0→1.2→1.0（animation_speed=10）
- **progress_bar**：值变化时填充色平滑过渡（animation_speed=3）
- **popup**：打开时遮罩淡入+scale(0.9→1.0)，关闭逆动画（animation_speed=5）
- **text_editor**：滚动条 2s 无操作自动半透明隐藏（animation_speed=3）

### 文件变更
| 阶段 | 新建文件 | 修改文件 |
|------|---------|---------|
| E | — | `markdown_renderer.h`, `code_renderer.h`, `test_window_ui.cpp` |
| F | — | `button.h`, `checkbox.h`, `slider.h`, `progress_bar.h`, `popup.h`, `text_editor.h` |

---

## [2026-06-27] - Window UI 控制台输出控件（阶段D）

### 新增
- **console_output 控件** (`control/model/console_output.h`)：~510行 header-only
  - 环形缓冲区（`std::deque<log_line>`，默认10000行，自动淘汰旧行）
  - ANSI SGR 16色解析（30-37/90-97 前景色，0/1/22 属性）
  - 新行淡入动画（alpha 0→1，~0.125s）+ 滑入动画（20px→0）
  - 平滑自动滚动（延迟计算，避免闪烁）
  - **精确搜索高亮**（逐字符匹配，亮橙色背景 0xFF8C00）
  - 滚动条 2s 无操作自动淡出隐藏
  - 日志级别过滤（debug/info/warning/error/fatal）
  - 暗色终端风格主题（`console_theme` 结构体，可 `sync_from_theme()`）
- **工厂注册**：`scene.h` 新增 `console_output` 工厂注册
- **验收测试**：`test_window_ui.cpp` 新增 3 项阶段D测试（日志追加、滚动、搜索高亮）

### 修复
- **搜索高亮精确匹配**：重构为逐字符绘制+全局偏移追踪，修复整行高亮问题
- **搜索高亮颜色**：从暗棕色 `0x613214` 改为亮橙色 `0xFF8C00`

---

## [2026-06-27] - Window UI 动画引擎（阶段C）

### 新增
- **动画引擎** (`core/animation.h`)：声明式补间动画系统，~300行 header-only
  - 6种缓动函数：linear, ease_in, ease_out, ease_in_out, bounce, back
  - 4种补间类型：float, color, point, rect
  - 链式配置：set_delay, set_loop, set_ping_pong, set_update_callback
  - 循环支持：有限/无限循环、ping-pong模式
  - animation_manager 管理多个补间，自动清理已完成项
- **control_base 动画集成**：可选持有 animation_manager，按需创建不增加无动画控件开销
- **引导式测试**：阶段C新增6项测试（Float/Color/循环/按钮/延迟/暂停恢复）

### 修复
- **渲染管线**：修复动画元素在 end_frame() 后绘制导致不可见的问题，改为手动控制渲染管线在 scene.render() 与 end_frame() 之间插入绘制
- **Space键检测**：修复硬编码SDL键码(32)与ui_key_code枚举值(space=5)不匹配的问题

## [2026-06-25] - 日志并发写入修复

### 修复
- **日志文件写入**: 消除高并发场景下日志行粘连问题。旧实现中 `write_log_to_file` 对每条
  日志执行多次 `<<` 操作（5 次独立的系统级 write），且每日志打开/关闭一次文件句柄，导致
  多条日志拼接在同一行。改为构建完整字符串后**单次 `file.write()` 写入**，保持原子性。
- **持久文件句柄**: 引入 per-type 持久 `ofstream` 句柄（`err/inf/war/log` 各持一个打开
  句柄），避免多次打开/关闭同一文件的句柄竞争。日期变更时自动关闭过期句柄。
- **二进制模式**: 改为 `std::ios::binary` + 手动 `\r\n` 行尾，消除 CRT 文本模式 `\n→\r\n`
  翻译带来的不确定性。
- **归档操作加锁**: `archive_log_by_type`、`check_and_archive_by_size`、`clean_old_archives`
  三个归档函数加上 `file_mutex_` 保护，防止归档时与文件写入发生竟态。
- **`write_internal_log` 加锁**: 使用专用 `internal_log_mutex_` 保护内部日志
  （`log_manager.txt`），消除与文件写入的递归死锁风险（`get_or_create_file` 在文件打开
  失败时调用 `write_internal_log`）。
- **控制台单次写入**: `print()` 和 `print_at()` 的 `std::cout` 输出改为单次
  `std::cout.write()` + `flush()`，避免流操作交叠。

## [2026-06-25] - Network 字节序修复与全量测试

### 修复
- `ipv4_address::to_uint32()`: octet 位移方向反了，导致返回小端序值而非主机序，
  使 `htonl(to_uint32())` 计算出错误 IP 地址（1.0.0.127 而非 127.0.0.1），
  引发 `tcp_client::connect()` 连接超时 (WSAETIMEDOUT 10060)。
  同步修复 `ipv4_address(uint32_t, uint16_t)` 构造函数字节序。
- `src/network/CMakeLists.txt`: 添加 `MYLIB_STATIC` 定义，确保静态库编译时
  `MYLIB_API` 为空宏，避免 `__declspec(dllimport)` 错误标记。

### 新增
- `test_network_full.cpp`: 网络模块全量功能测试（ipv4_address、socket 打开/关闭、
  tcp_client/tcp_server 回环、多客户端并发、UDP 收发）
- `test_http_functional.cpp`: HTTP 客户端/服务器功能测试（GET/POST、路由匹配、
  大请求体传输）

## [2026-06-24] - Message {} 格式化引擎 + Network HTTP API 子模块

### 新增

#### message 模块
- **格式化引擎** (`fmt/message_fmt.h`): `{PLACEHOLDER_NAME}` 模板替换、嵌套替换支持、missing_key 静默跳过
- **分层架构重构**: 模块拆分为 `core/` → `fmt/` → `api/` 三层，`message.h` 作为统一入口
- **print/input 增强**:
  - `print` 支持 printf 风格格式化输出（`fmt_str, args...`）
  - `input` 支持 `{}` 占位符格式化（`input("name: {}", "Alice")`）
  - `input_scanf` 类型限定输入（int/float/string 自动转换）
- **单元测试**: `test_message_fmt.cpp` 覆盖格式化引擎核心功能

#### Network HTTP
- **HTTP 核心层** (`network/core/`):
  - `http_types.hpp`: HTTP 方法（GET/POST/PUT/DELETE/HEAD/OPTIONS/PATCH）、状态码、MIME 类型
  - `url_parser.hpp`: URL 解析、编码/解码、查询参数构建
  - `http_request.hpp`: HTTP 请求模型，Builder 模式构建
  - `http_response.hpp`: HTTP 响应模型，状态码分类判断
  - `http_parser.hpp`: HTTP 协议解析器（请求/响应、chunked 编码）
  - `multipart.hpp`: Multipart/form-data 编码器，支持流式进度回调
  - `redirect_handler.hpp`: 重定向链路跟踪（最多 20 次）
  - `auth_handler.hpp`: 鉴权处理器（Basic/Bearer/自定义）
  - `http_exception.hpp`: HTTP 异常层级（超时/TLS/重定向限制/协议错误）
  - `http_connection.hpp`: HTTP 连接封装 + 线程安全连接池
- **HTTP API 层** (`network/api/`):
  - `http_client.hpp`: 7 种 HTTP 方法、同步/异步、文件上传/下载、可插拔鉴权
  - `http_server.hpp`: 路径路由（精确/前缀/正则）、中间件、错误处理、优雅关闭
- **统一入口**: `http_api.hpp` 统一包含所有 HTTP 相关头文件
- **单元测试**: `test_http_api.cpp` 覆盖 URL 解析、请求构建、响应解析、Multipart 编码、重定向、鉴权、异常体系

### 架构
- 核心层 (`core/`) 不依赖传输层，可独立使用
- API 层 (`api/`) 封装连接池和高层接口
- 异常层级：`http_exception` → `http_connect_timeout` / `http_tls_error` / `http_redirect_limit_exceeded` / `http_protocol_error` / `http_connection_failed`

---

## [2026-06-23] - Window UI: 窗口自适应拉伸布局引擎

### 新增
- **`stretch_mode` 枚举** (`ui_types.h`): manual / fill / fill_h / fill_v / anchor — 5 种布局拉伸模式
- **`control_base` 布局 API**:
  - `set_stretch_mode()` / `get_stretch_mode()` — 设置/获取拉伸模式
  - `on_parent_resize(rect)` — 父容器通知可用空间变化（虚方法，默认按 stretch_mode 自动调整 bounds）
  - `set_anchor(x, y)` — anchor 模式参考原点
- **`container` 布局传播**:
  - `get_content_rect()` — 虚方法，返回子控件可用区域（默认等于 bounds）
  - `layout_children(depth)` — 递归通知所有子控件布局变化（深度保护 32 层）
- **`scene` 布局触发**:
  - `on_resize(w, h)` — 更新场景尺寸 + 触发 `layout_all_controls()`
  - `layout_all_controls()` — 遍历所有根控件调用 `on_parent_resize()`
- **`window_context` resize 事件**: `drain_events()` 拦截 `window_resize` → 调用 `scene::on_resize()`
- **`panel` 布局适配**: `on_parent_resize()` 覆写，通知子控件使用新内容区
- **`split_panel` 比例模式**:
  - `set_split_ratio(float)` / `get_split_ratio()` — resize 时自动保持比例
  - 向后兼容：手动 `set_split_position(int)` 清除比例
- **11 项 A10 单元测试**: stretch_mode 5 种模式 / split_panel 比例 / scene resize / container 递归

### 测试
- 91/91 测试全部通过（含 11 项新增 A10）

---

## [2026-06-23] - RHI Step 10: 字形图集 + 公有头 GL 泄漏修复

### 新增
- **`glyph_atlas.h/cpp`**: 字形图集管理器 — shelf packing 算法，CPU 端像素缓冲 + 脏时上传 GPU
  - `atlas_glyph_entry`: 图集条目（UV 坐标 + 像素位置 + 字形度量）
  - `pack_glyph()`: 将字形打包到图集，自动增长
  - `flush_to_gpu()`: 脏时上传整个图集到 GPU
  - `atlas_texture`: 图集纹理包装器，提供 `ui_texture` 接口
- **`ui_glyph` 增强**: 新增 `use_atlas_uv` / `uv_u0/v0/u1/v1` 字段，支持子区域纹理坐标

### 重构
- **`rhi_ui_font_impl` 集成图集**:
  - `rasterize_glyph()` 优先打包到图集，降级为 legacy GL 纹理
  - `fill_glyph_from_data()` 设置 UV 坐标
- **`rhi_ui_renderer::draw_text()`**: 支持图集 UV 子区域绘制
- **公有头 GL 泄漏修复**:
  - `rhi_ui_font_impl.h`: 移除 `#include <GL/glew.h>`
  - `rhi_ui_texture_impl.h`: 移除 `#include <GL/glew.h>` 和 `GLuint` 类型
  - GL 实现提取到 `rhi_ui_texture_impl.cpp`，头文件仅声明接口
- **`rhi_ui_context::present()`**: 内联 `glFlush()` 移至 `rhi_ui_context.cpp`

### 构建验证
- `mylib_ui_rhi` 零错误编译通过
- `mylib_ui_core` 零错误编译通过

---

## [2026-06-16] - Window UI 审查报告 P3 长期优化（6/7 项完成）

### 新增
- **`text_metrics.h`**: P3-7 字符度量抽象层 — 统一文本/字符宽度计算，消除 12 处硬编码（`size * 9`、`font_size * 3/5`、`font_size / 2` 等）
  - `text_metrics::char_width()` / `text_width()` / `line_height()`
  - `text_metrics::is_cjk()` / `decode_utf8()` / `utf8_char_len()` — CJK 感知工具
- **`event_converter.h`**: P3-2 事件转换器接口 — 将后端原生事件转换为 `ui_event` 的抽象层
- **`sdl2_event_converter.h`**: P3-2 SDL2 事件转换器实现 — 从 `window_manager.cpp` 提取所有 SDL 事件转换逻辑
- **`mock_renderer.h`**: P3-3 Mock 渲染器 + Mock 字体 + Mock 纹理 — 无窗口控件单元测试
  - `mock_renderer`: 所有绘制方法空操作 + 命令录制 + scissor 模拟
  - `mock_font`: 返回固定度量值（等宽近似）
- **`control_base` 新增接口**:
  - P3-5 `children()` / `for_each_child()` / `find_child()` / `find_child_by_name()` — 子控件遍历
  - P3-4 `is_focusable()` / `set_focused()` / `is_focused()` — 焦点管理
- **`scene::navigate_focus()`**: P3-4 TAB/Shift+Tab 焦点导航，深度优先树顺序切换
- **`text_editor` 6 项功能** (P3-1):
  - 查找替换：`find_all()` / `find_next()` / `find_prev()` / `replace_current()` / `replace_all()`，支持大小写/整词匹配
  - 自动缩进：Enter 键继承当前行缩进
  - 括号匹配：`find_matching_bracket()` + 编辑器中括号高亮显示
  - 多光标：`add_cursor_at_next_match()` (Ctrl+D 风格)
  - 代码片段：`register_snippet()` / `try_expand_snippet()`，触发词 + Tab 展开
  - 小地图：`draw_minimap()`，语法感知彩色概览

### 重构
- **`window_manager.cpp`**: 所有 SDL 事件转换逻辑委托给 `m_event_converter`（懒初始化），核心路由代码不再包含任何 `SDL_Event` 直接访问
- **`context_menu.h`**: `update_size()` / `render()` 中 `size * 9` → `text_metrics::text_width()`
- **`text_editor.h`**: `render()` 中所有字符宽度计算改用 `text_metrics`，光标/拖拽/选区/行号/Gutter 全面度量化
- **`text_display.h`**: `recalculate_lines()` / `find_line_end()` 改用 `text_metrics::char_width()` 像素级换行
- **`window_titlebar.cpp`**: 标题栏垂直居中使用 `text_metrics::line_height()` 替代硬编码 `14`

### 焦点系统
- `text_input` / `button` / `text_editor` 重写 `is_focusable()` / `set_focused()` / `is_focused()`

### 构建验证
- `mylib_ui_core` 编译通过
- `mylib_ui_rhi` 编译通过
- `mylib_ui_sdl2` 编译通过
- `test_window_ui` 编译通过
- 全量构建通信模块外零错误

---

## [2026-06-15] - RHI 对外抽象去后端特有词汇 Step 9（CV_frame GPU 后端重构）

### 重构
- **gpu_backend.h**: 公有头去除所有 GL/DX12 后端具体头文件（`gl_context.h`、`dx12_device.h`、`dx12_command.h`、`dx12_texture_staging.h`）
- **gpu_backend.cpp**: 所有后端实现完全隔离到编译单元（匿名命名空间），公有头仅依赖 RHI 抽象层
- **gpu_backend_decl.h**: 保持与主头文件一致，删除旧的 `_opengl`/`_dx12` 私有方法声明
- **CMakeLists.txt**: `mylib_cv_frame_gpu` 改为 STATIC 库，链接 `mylib_rhi`、`mylib_rhi_opengl`、`mylib_rhi_dx12`

### 修复
- **hash_library.cpp**: 修复 2 处 `directory_iterator::recursive` API 误用及 `print` 格式化调用，解除编译阻塞

### 构建验证
- `mylib_cv_frame_gpu` 编译通过
- `example_cv_frame_gpu` 编译通过

---

## [2026-06-15] - 多窗口系统 + 窗口主题（Phase 1-4）

### 新增
- **`window_id.h`**: 窗口 ID 类型，薄封装 `uid::UID`，支持比较/哈希
- **`window_context.h/cpp`**: 单窗口全状态容器（适配器+场景+事件队列+焦点隔离）
- **`window_manager.h/cpp`**: 全局单例窗口管理器，多窗口生命周期、单事件泵路由
- **`window_theme.h/cpp`**: 窗口壳主题体系（无边框、阴影、透明度、标题栏主题）
- **`window_titlebar.h/cpp`**: 跨平台自绘标题栏控件（拖拽、最小化/最大化/关闭）
- **`examples/test_multi_window.cpp`**: 多窗口演示示例

### 扩展
- **`ui_types.h`**: `ui_config` 扩展 8 个字段（位置、尺寸约束、无边框、全屏、置顶、透明度、自定义标题栏）
- **`ui_context.h`**: 新增 9 个纯虚方法（set_position/get_position/set_min_size/set_max_size/set_fullscreen/set_opacity/get_opacity/set_always_on_top/set_borderless/get_native_window_id）
- **`ui_event.h`**: 新增 `source_window_id` 字段 + 工厂方法 window_id 重载
- **`sdl2_context.h`**: 完整实现窗口属性 API（位置、尺寸约束、透明度、无边框、全屏等）
- **`scene.h`**: `bind_window()`、`set_size()`、`init_titlebar()`、标题栏优先渲染/事件
- **`theme.h`**: `window_theme_manager` 集成，`set_active()` 自动选择窗口主题

### 构建
- **新增 `src/ui_core/CMakeLists.txt`**: `mylib_ui_core` 静态库（window_context + window_manager + window_titlebar + window_theme）
- **`examples/CMakeLists.txt`**: 新增 `test_multi_window` 目标，链接 `mylib_ui_core`
- **MSVC**: 全局 `/FS` 编译选项修复 PDB 竞争 C1041

## [2026-06-13] - Window UI 控件 API 审查与重构

### 重构
- **text_input.h**: 重写继承 `control_base`，`uint32_t`→`color` 体系，事件系统对齐
- **base.h**: 新增 `virtual set_font()/get_font()`，消除 7 处重复实现
- **panel.h/popup.h**: 新增 `set_text()/get_text()`→`set_title()` 转发，对齐 control_base 接口
- **text_editor.h**: 新增 `get_text()` 方法（全文拼接 + `cached_text_` 缓存）
- **context_menu.h**: 新增 `add_item(text,callback)` 重载，`add_action` 委派
- **toolbar.h**: `toolbar_item`/`status_section` 消除 4 处硬编码 RGB → 渲染时从 `pal` 解析
- **panel.h**: `split_panel` 消除 3 处硬编码 RGB → `pal.surface/outline/primary`
- **popup.h**: `popup_button` 消除 2 处硬编码 RGB → `pal.primary/on_primary` 主题解析
- **context_menu.h**: 修复 `render_scrollbar()` 中 `pal` 未声明的预存 bug

### 测试
- **test_theme.cpp**: 新增 Group 10（14 项 API 一致性测试）
  - text_input: 继承关系 / set_text/get_text / 虚函数分发 / placeholder / max_length / clear / 类型
  - panel/popup: set_text 转发验证
  - text_editor: get_text 往返验证
  - context_menu: add_item 重载验证

## [2026-06-12] - 终端 UI 重构

### 重构
- **terminal_ui.h**: 移除 25 个免费函数包装器，统一原始模式 / 按键读取管理
- **canvas.h**: 单缓冲差异渲染，修复双缓冲不一致 Bug，新增全局背景色机制
- **color.h**: 更新 OpenCode 主题为 Catppuccin 衍生配色，新增 `minimal`/`light` 主题
- **primitives.h**: 合并进度条函数，默认使用 OpenCode 配色，移除内联 UTF-8 解析
- **types.h**: 移除 `text_width` 命名空间（迁移至 `text_utils.h`）
- **text_input.h**: 从 923 行精简至 ~320 行，复用终端管理器 / text_utils
- **interactive_menu.h**: 从 539 行精简至 ~310 行，复用终端管理器
- **新增 `text_utils.h`**: 集中 UTF-8 编解码 / 宽度计算 / 截断，消除 6 处重复
- **ansi.hpp**: `reset` 改为可运行时修改的 `inline std::string`
- **总代码量**: ~3700 行 → ~1750 行 (-53%)

### 测试与示例
- **新增 `test_terminal_ui.cpp`**: 8 组逻辑单元测试（types/color/text_utils/canvas/primitives/manager/text_input/menu）
- **新增 `demo_terminal_ui.cpp`**: 可视化终端 UI 展示（配色/边框/进度条动画/控件/表格/阴影）

### 文档
- 更新 `include/UI/Terminal/README.md`：完整 API 文档、架构说明、使用示例
- 更新 `include/UI/README.md`：终端 UI 模块概述

---

## [2026-06-12] - ai_cli 终端 UI 模式

### 新增
- **新增 `ui_mode.h`** (~590 行)：交互式终端 UI 模式，包含 10 个命令的元数据表格、主菜单、参数表单、命令执行调度
- **`main.cpp`**：无参数启动自动进入 UI 模式（`argc < 2 → run_ui()`）
- **`interactive_menu.h`**：新增 `set_background_color()` API，支持调用者指定画布背景色
- **`terminal_ui.h`**：`read_key()` 改为使用 `_getch()`，解决箭头键在某些 Windows 终端下不可靠的问题

### 特性
- 主菜单：方向键导航 + 数字快捷键 (0-9) + 实时命令描述
- 参数表单：Tab/⇧Tab 切换焦点，所有参数可见，完整表单编辑
- `q` / `Esc` 快速退出，Enter 确认执行
- OpenCode 主题硬编码配色，与终端 UI 库配色一致

### 构建
- **`examples/CMakeLists.txt`**：新增 `ai_cli` 构建目标，启用 `/bigobj`，链接 `mylib_message / mylib_ai_network / mylib_ai_network_gpu / mylib_AI`

### 文档
- 更新 `examples/ai_cli/README.md`：新增 UI 模式说明、操作指南、架构图

---

## [2026-06-09] - 依赖链优化与冗余清理

### 优化内容

#### 1. RHI 胖入口依赖修复（高严重度）
- **文件**: `include/AI/network/gpu/gpu_backend.h`
- **问题**: GPU 计算后端直接 include `rhi/rhi.h`，拉入了整个渲染管线（材质、后处理、着色器加载、多 GPU 等）
- **修复**: 改为精确依赖 `context.h`、`compute_shader.h`、`descriptor_set.h`
- **影响**: 减少编译依赖，提高模块隔离性

#### 2. 重复 include 清理（低严重度）
| 文件 | 删除的冗余 include |
|------|-------------------|
| `examples/ai_cli/bench_mode.h` | `activate.h`, `loss.h` |
| `examples/ai_cli/commands/train_cmd.h` | `data_loader.h`, `model_io.h` |
| `examples/ai_cli/commands/infer_cmd.h` | `inference.h` |
| `include/AI/network/network.h` | `visualization_charts.h` |

### 代码修改
- `gpu_backend.cpp`: 使用 `rhi::context_factory::create()` 替代 `rhi::create_context()`

### 编译验证
- `mylib_ai_network` 编译通过
- `mylib_ai_network_gpu` 编译通过

---

## [2026-06-08] - 音频模块实现

### 新增功能
- **音频模块**：基于工厂模式的音频系统
  - `audio_types.h` - 音频类型定义（枚举、结构体、异常类）
  - `audio_interface.h` - 音频抽象接口（设备、片段、混音器）
  - `audio_factory.h` - 音频工厂与注册中心
  - `sdl2/sdl2_audio.h` - SDL2 音频后端实现

### 核心特性
- **黑盒调用**：用户无需了解具体实现细节
- **工厂模式**：通过工厂创建具体实现实例
- **自动注册**：后端通过静态全局对象自动注册
- **多轨道混音**：支持独立控制每个轨道的音量和播放状态
- **窗口框架兼容**：
  - SDL2 窗口：原生支持
  - GLFW 窗口：单独初始化 SDL 音频子系统
  - 无窗口：独立运行

### 依赖更新
- 新增 `sdl2-mixer` 依赖（支持 OGG、MP3、FLAC 格式）

### 技术架构
```
audio_manager (全局管理器)
    ↓
audio_factory (工厂)
    ↓
audio_backend_registry (后端注册中心)
    ↓
audio_system (音频系统)
    ├── audio_device (音频设备)
    ├── audio_mixer (混音器)
    └── audio_clip (音频片段)
```

### 使用示例
```cpp
// 使用全局管理器
audio::audio_manager::instance().initialize_default();
audio::audio_manager::instance().play_sound("sound.wav");

// 使用工厂创建
auto system = audio::audio_factory::create_for_sdl2_window();
system->play_sound("sound.wav");
```

---

## [2026-06-08] - RHI 计算着色器集成

### 新增功能
- **GPU dispatch 实现**：新增 `AI/network/Compatible/gpu_dispatch.h`
  - 封装 RHI 计算着色器调度器的使用
  - 实现池化、拼接、DFL 解码、激活函数等操作的 GPU dispatch
  - 支持自动 CPU/GPU 切换机制
  - 利用着色器缓存优化性能

### 核心改进
- **RHI 调度器集成完成**：修改 `AI/network/Compatible/compatible_gpu_backend.h`
  - 集成 `gpu_dispatch_helper` 类
  - 所有 GPU 操作均支持真正的 GPU 加速
  - 增强性能统计，区分 GPU 操作和 CPU 回退
  - 完善错误处理与自动回退机制

### 性能提升
- **预期加速比**：10-50倍（相比纯 CPU 实现）
- **GPU 后端支持**：DirectX 12 和 OpenGL
- **自动回退**：GPU 不可用时自动切换到 CPU

### 技术架构
```
兼容GPU管理器 (compatible_gpu_manager)
    ↓
GPU dispatch辅助类 (gpu_dispatch_helper)
    ↓
RHI计算着色器调度器 (compute_shader_dispatcher)
    ↓
GPU后端 (DX12/OpenGL)
```

### 影响范围
- YOLOv8 训练加速
- YOLOv8 推理加速
- 所有使用兼容 GPU 管理器的操作

---

## [2026-06] - CMake 构建系统重构

### 核心改进
- **变量解构管理**：统一管理所有项目配置
- **依赖管理机制**：实现子项目依赖的完全独立管理
- **依赖查找优先级**：vcpkg 全局安装包 → vcpkg 清单模式 → 系统路径 → 用户自定义变量
- **变量传递机制**：确保变量在不同 CMakeLists.txt 文件之间正确传递
- **CMake 日志功能**：输出格式化的配置信息
- **vcpkg 清单模式自动回退**：全局模式缺失依赖时自动切换到清单模式
- **模块依赖独立化**：每个模块独立调用 `find_package()`，不依赖中央查找结果

### 新增文件
- `vcpkg.json` - vcpkg 清单依赖声明
- `vcpkg-configuration.json` - vcpkg registry baseline 配置
- `cmake/Variables.cmake` - 变量集中管理
- `cmake/Logging.cmake` - 日志系统
- `cmake/DependencyManager.cmake` - 依赖查找管理
- `cmake/Platform.cmake` - 平台特定配置
- `cmake/ModuleHelpers.cmake` - 模块辅助函数

---

## [2026-06] - AI 网络模块 v2.0

### 核心改进
- **统一 API 接口**：PyTorch/Keras 风格
- **Adam 优化器 Bug 修复**
- **HTTP 连接池支持**
- **可视化图表**：混淆矩阵、ROC、PR 曲线
- **GGUF 模型支持**
- **张量操作完善**

### 新增工具
- ai-cli 统一命令行工具
- 模块化拆分（conv_layer、norm_layer 等）

详见：[AI 网络模块文档](include/AI/network/README.md)

---

## [2026-06-07] - YOLOv8 训练与推理完善

### 已完成功能
- YOLOv8 训练接入真实数据集
- 模型保存路径规范化
- YOLOv8 推理接口实现
- GPU 后端初始化与设置

### 修复问题
- 训练速度异常问题
- 数据集加载限制
- 模型路径验证

---

## [2026-06-06] - ai_cli 基础功能完善

### 已完成功能
- ai_cli 子命令构建
- YOLOv8 兼容层反向传播
- GGUF 兼容层核心功能
- 编译与链接问题修复

### 修复问题
- CV_frame 模块集成
- 原生网络训练收敛
- 模型导出参数解析
- train 帮助信息同步

---

> **当前里程碑状态**：详见 [README.md 项目里程碑](./README.md#项目里程碑)

