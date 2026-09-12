# My_lib 变更日志

本文档记录 My_lib 项目的重要变更和里程碑。

**最新版本**: 1.14.20
**更新日期**: 2026-09-12

---

## [1.14.20] - 2026-09-12

### 🎨 Window UI：内置 canvas 控件 + sw_framebuffer 公共工具

- **新增内置 `canvas` 控件**（`include/UI/Window/control/canvas.h`）：调用者自行绘制的空白画布，纯回调设计（无虚基类）；`control_type` 枚举新增 `canvas`（位于 `custom` 前），`scene` 的 `ensure_builtin_controls` 自动注册工厂；`control_type::custom` 标记为「实验槽位」（单槽位谁注册谁独占，新代码改用 canvas）
- **两种绘制模式（同实例互斥，software 优先并 `_war` 告警）**：
  - 模式 A：`set_paint(fn(ui_renderer*, rect, float))` renderer 直通零开销
  - 模式 B：`enable_software_buffer()` + `set_software_paint(fn(sw_framebuffer&, rect, float))`，canvas 托管纹理生命周期（仅尺寸变化重建 + 脏标记上传）
- **钩子**：`set_on_event` / `set_on_attach`（首帧 render 触发一次）/ `set_on_resize`（content 变化，软模式已自动重建缓冲）；`set_device` 缺省从 `font_manager` 取
- **新增公共工具 `ui::sw_framebuffer`**（`include/UI/Window/control/sw_framebuffer.h`）：纯 CPU RGBA 帧缓冲 + 基础绘图原语（clear/blend/add/line/disc/ring），提炼自 examples/大庚剑阵
- **语义约定**：rect 均为逻辑像素（与 ui_renderer 同坐标系）；framebuffer 尺寸=content 尺寸 1:1；上屏走标准 alpha 混合；布局建议显式 size 或 stretch（无 size 且父容器 shrink-to-fit 会塌缩为 0）；canvas 不持有回调捕获对象所有权（悬垂由调用者负责）
- **examples/大庚剑阵重构**：删除文件私有 sw_framebuffer 与 custom 工厂注册；`sword_canvas` 控件类改为普通逻辑类 `sword_painter`（update/render 保留）；改挂两个内置 canvas——动画层模式 B、HUD 文字层模式 A（文字无法进 framebuffer 且两模式互斥，分设两 canvas，后挂在上层）；主循环 `wm.update(dt)` 后调 `painter.update(dt)`
- ✅ **验证**：SDL2 与 GL（`--gl`）两模式均冒烟通过；手册新增 canvas 章节（`docs/开发手册/ui/window_ui/05_api_builtin_controls.md`）

---

## [1.14.19] - 2026-09-12

### 🎨 Window UI：render_backend 分发 + 平台适配器工厂钩子

- **`render_backend` 字段**：`ui_config`（`include/UI/Window/core/ui_types.h`）与 `frameless_spec`（`include/UI/declarative/frameless_window.h`）新增 `render_backend`（`ui_backend_type`，缺省 `sdl2` 保持历史行为），`make_ui_config` 直映
- **平台适配器工厂钩子**（`window_manager`）：新增 `set_platform_adapter_factory()/has_platform_adapter_factory()`——`create_window` 按 `render_backend` 分发；SDL2 为内置缺省路径，opengl/directx12 等由后端模块注册工厂后启用，**未注册时告警回退 SDL2**（解耦 ui_core 与 GLEW/HLSL 实现；`platform_window` 为 `sdl2::window*`，所有权随 owns_window 转移）
- **ui_rhi 静态注册器**（`src/ui_rhi/rhi_backend_register.cpp`）：静态注册 opengl 适配器工厂（`create_opengl_adapter`）；`opengl_window_adapter::shutdown` 补齐 `owns_window=true` 时销毁原生窗口的所有权语义（对齐 `sdl2_window_adapter`）
- **examples/大庚剑阵**：命令行 `--gl`/`--opengl` 切换 GL 后端（标题栏加 `[OpenGL]` 后缀），CMakeLists 追加 WHOLE_ARCHIVE 链接 `mylib_ui_rhi`；画布渲染走 `ui_device/ui_texture/ui_renderer` 抽象本就后端无关，无需改动
- ✅ **验证**：SDL2 与 GL 两种模式均正常运行，GL 模式 OpenGL 上下文初始化成功

---

## [1.14.18] - 2026-09-12

### 🐛 Window UI：GL/RHI 窗口缩放响应 + 文本基线修复

- **GL/RHI 后端响应窗口缩放修复**（`rhi_ui_context::set_size`）：由头文件内联改为 cpp 实现（`src/ui_rhi/rhi_ui_context.cpp`），存在外部 SDL 窗口时同步调用 `SDL_SetWindowSize` 同步 OS 窗口尺寸；尺寸实际变化时回投 `SDL_WINDOWEVENT_RESIZED` → window_manager 路由 → `window_context::on_resize` → 场景重排，与 SDL2 后端行为对齐（此前自绘标题栏边缘拖拽缩放只改投影矩阵、OS 窗口不动）
- **GL 文本上飘修复**（`rhi_ui_renderer::draw_text`）：标准/SDF 两条路径统一改为 `y = p.y + font->get_ascent()`（参数 p 为文本**顶部**坐标；stbtt 的 `glyph.y_offset` 为基线相对偏移、负值=基线上方），消除此前整体上飘约一个 ascent 的偏差
- **新增 `DX12_已知缺损问题.md`**（项目根目录）：记录 DX12 后端缺口及验收方式——SDF 圆角/文本退化为几何三角化、scissor 仅维护栈未下发、图集 handle 悬空静默回退白纹理、resize 后交换链未重建潜在问题

---

## [1.14.17] - 2026-09-11

### 🎨 Window UI：DX12 出图链路接通（里程碑A）+ demo 重构

- **DX12 UI 出图链路接通（里程碑A）**：此前 DX12 适配器走 RHI-only 模式但**不出图**（`rhi_output_ready()` 对 DX 返回 false，flush 丢弃顶点；根签名硬编码空而 HLSL VS 引用 `b0` → 管线创建 E_INVALIDARG）。本次打通：
  - **反射式图形根签名**（`dx12_pipeline_layout::create_root_signature()`）：接收 VS+PS 合并反射数据，生成「根常量(b0 投影矩阵 16×32bit) + SRV 描述符表(t0) + 静态采样器(s0)」；无反射数据时保持旧空根签名（兼容其他调用方）
  - **输入布局语义匹配**（`dx12_graphics_pipeline`）：顶点 SemanticName 由硬编码 `"ATTRIBUTE"` 改为按 VS 反射语义（POSITION/TEXCOORD/COLOR）顺序匹配
  - **纹理 SRV + 上传**（`dx12_texture`）：懒建 SRV（shader-visible CBV_SRV_UAV 堆）+ `get_srv_gpu_handle()` + 资源状态跟踪；`upload_data()` 从空操作改真实实现（UPLOAD 堆线性 buffer、256B 行对齐、CopyTextureRegion + 屏障 + 同步）；构造函数增 `dx12_context*` 取命令队列
  - **回缓冲状态机**（`dx12_context::create_render_targets()`）：建 RTV 后一次性 COMMON→PRESENT，与 Present 循环一致
  - **命令缓冲**：`bind_graphics_texture` 由存根改描述符表绑定；`set_graphics_uniform_int` 改空操作（避免覆写投影根常量）；新增 `begin_ui_render_pass`/`end_ui_render_pass`（封装回缓冲 PRESENT↔RENDER_TARGET 屏障 + RTV 绑定 + 清色）
  - **渲染器**（`rhi_ui_renderer`）：RHI-only 模式下全面守卫裸 GL 调用（clear/blend/scissor/SDF 文本分支/shutdown 的 glDeleteProgram 等）；DX 批次纹理跟踪去 GL 化（ID3D12Resource* 句柄 + 注册表）；创建 1x1 白纹理；`flush_batch_rhi` 接通 DX 录制（上传→begin→pipeline→根常量→RTV→SRV barrier→绑定→draw→end→submit）；顶点色格式新增 `rhi::vertex_format::unorm8x4`（R8G8B8A8_UNORM）
  - **字体图集**：图集纹理路径仅在 DX12 启用（GL 保持既有 legacy per-glyph 纹理路径，行为不变）
- **demo 重构**（`tests/ui/window_ui_demo.cpp`）：后端选择从 std::cin 阻塞输入改为**命令行参数优先**（`window_ui_demo 1|2|3`、`--backend=N`、`--sdl2/--gl/--dx12`），无参数时弹**非阻塞菜单**（Windows `_kbhit`/`_getch` 轮询，5 秒超时默认 SDL2，ESC 取消）；**删除 SEH 兜底**（`__try/__except`、rhi_initialize_guard、excpt.h——DX12 已走 RHI-only 原生 HLSL，初始化失败由适配器干净回退）；RHI 主循环从有限 180 帧自动退出改为**交互循环 + ESC/关闭窗口退出**（事件经 window_manager 统一 SDL 路由）
- ✅ **验证**：window_ui_demo 与 test_rhi_dx12 编译通过；声明式/主题/无边框/dock 等非交互回归通过；GL 路径行为逐行等价（仅加守卫分支）
- ⚠️ **已知局限**：DX12 下 SDF 圆角矩形/SDF 文本未实现，降级为几何三角化；DX 裁剪（push_scissor）仅维护栈未下发生效；每批次一次 submit_and_wait（正确性优先，非性能最优）；图集增长后注册表旧句柄可能悬空（命中失败回退白纹理不崩溃）；test_rhi_dx12 的 2 个 dx12_compute_fixture 失败为既有 GLSL→HLSL 翻译器问题（X3000，已挂起），与本次无关

---

## [1.14.16] - 2026-08-25

### 🖼️ 训练集 Batch 预览优化（动态网格布局）

- **移除旧预览**：删除 `full_trainer::run()` 中训练前只执行一次的静态预览块（仅显示前 4 张横向拼接）
- **新增 `core::image_save_router::draw_batch_preview()`**：在 `core/image_save_router.h` 中新增静态方法，接收当前 batch 的图像和标注，动态计算 `ceil(sqrt(N)) × ceil(sqrt(N))` 网格，将所有图片紧凑排列到 640×640 窗口内
- **位置转移**：预览刷新从训练前一次性执行 → 每个 batch 数据加载后、训练前刷新，实现每轮 batch 都能实时看到当前加载的训练集内容
- **网格布局**：根据 batch 实际图片数量动态计算 rows×cols，每张图 CHW float → BGR uint8 后缩放到单元格大小，标注框跟随绘制，边界裁剪防溢出
- ✅ **验证**：编译通过；OpenCV 不可用时静默跳过

---

## [1.14.15] - 2026-08-24

### 🐛 YOLOv8 GPU 多图 batch>1 训练诊断与修复（DX12/OpenGL）

- **根因**：Task 10 批量命令处理下 activation/bn 反向 shader 录制未同步执行（梯度断链）；DETECT head 前向输出布局"scale 外层"与 per_sample 连续均分"sample 外层"假设冲突（样本错位）——两层 bug 叠加，batch>1 时 loss 恒挂 22-26 / dfl 爆高 50-66
- **修复 1：反向批处理同步**（`gpu_backward_dispatcher.h`）：`dispatch_activation_backward_gpu`（L1841）与 `dispatch_bn_backward_gpu`（L2000）返回前补 `flush_batch_if_active()`
- **修复 2：ReLU6→官方普通 ReLU**（全部 7 处，无 6 上界）：CPU `activate.h` + 全部 GPU shader（`activation_forward/backward_dx/gl.h`、`conv2d_forward_dx/gl.h`）统一 `max(x,0)` / `(x>0)?g:0`
- **修复 3：conv2d backward batch>1 分块鲁棒性**（`gpu_backward_dispatcher.h`）：buffer 有效则强制 `download_from_gpu` 刷新 host；删除重复 `/= batch`
- **修复 4：NaN 防御**（`yolov8_network.h`）：`sanitize_nan_inplace` + `clip_gradient_inplace` 先 sanitize 再裁剪 + 各 GPU 链路梯度下载后 clip
- **修复 5：诊断插桩**（`yolov8_network.h` `forward_gpu_sequential`）：DET-FWD/SPLIT-DIAG 打印（`is_gpu_cpu_debug_enabled` 下）
- **修复 6：学习率缩放修正**（`api/network.h` `train_loop`）：基准由硬编码 `BASE_LR=0.01` 改为用户配置 `cfg.learning_rate`
- **修复 7：DETECT head batch>1 前向输出布局冲突**（`yolov8_network.h`，约 L3323-3393）：组装循环"scale 外层"与 per_sample 连续均分"sample 外层"假设冲突，batch>1 时样本错位。修复：引入 `per_sample_detect(batch_size)` 容器按样本收集，si 结束后拼接为 sample 外层 gpu_output；DET-FWD 诊断移至拼接后。修复前 batch=4 样本 SWAP，修复后全部对齐（test_yolov8_batch_nan 跨样本块 MSE 对拍全部"期望对齐"）
- **新增测试** `test_yolov8_batch_nan`（跨样本块匹配检测，加入 CMake 目标与 `test_ai` 聚合）
- ✅ **验证**：batch=1 多后端正常；batch=4 dx12 单步前后向与 batch=1×4 等价；跨样本块对拍全部期望对齐；固定 lr 4 图 30 轮 loss 22-26→约 19.6 趋势向下
- ⚠️ **已知局限**：多图大 batch 仍震荡（4 图样本方差大）；与 CPU 收敛差距待全量验证；`conv2d_forward_dx.h:124/238` 与 `gl.h:248` 遗留 3 处过时 "ReLU6" 注释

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
