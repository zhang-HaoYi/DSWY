# My_lib 项目上下文

C++ 工具库，含 AI 网络、RHI 渲染、Audio 音频、CV 视觉、兼容层、UI 六大模块。

## 当前状态

| 维度 | 状态 |
|------|------|
| 最新版本 | 1.14.20 (2026-09-12) |
| 活跃开发 | **Window UI：内置 canvas 控件 + sw_framebuffer 公共工具（1.14.20）**：新增 `control/canvas.h`（`control_type::canvas` 位于 custom 前，scene 自动注册工厂；`custom` 标记为「实验槽位」，新代码改用 canvas）——纯回调无虚基类，两模式同实例互斥（software 优先 `_war` 告警）：模式 A `set_paint(ui_renderer*, rect, float)` 直通零开销，模式 B `enable_software_buffer()` + `set_software_paint(sw_framebuffer&, rect, float)` canvas 托管纹理生命周期（仅尺寸变化重建+脏标记上传）；钩子 set_on_event/set_on_attach（首帧 render 一次）/set_on_resize，set_device 缺省从 font_manager 取；语义约定：rect 均为逻辑像素、framebuffer=content 1:1、上屏标准 alpha 混合、建议显式 size 或 stretch（shrink-to-fit 塌缩为 0）、回调悬垂由调用者负责；新增 `control/sw_framebuffer.h`（纯 CPU RGBA + 绘图原语，提炼自大庚剑阵）；大庚剑阵重构：删文件私有 sw_framebuffer 与 custom 工厂注册，sword_canvas 改普通类 sword_painter，改挂两个内置 canvas（动画层模式 B + HUD 文字层模式 A，后挂在上层），主循环 wm.update 后调 painter.update；SDL2 与 GL（--gl）冒烟通过 |
| 搁置示例 | `my-cloud`（功能未完善，待底层稳定后恢复） |
| 已知问题 | **GPU 多图大 batch 收敛差距待最终验证（1.14.15）**：梯度断链已修复，但多图大 batch 下 loss 仍有明显震荡，与 CPU 的绝对收敛差距需用全量 237 图验证（4 图样本方差大，任何方案都会震荡）；`conv2d_forward_dx.h:124/238` 与 `gl.h:248` 遗留 3 处 "ReLU6" 过时注释（代码已是普通 ReLU）。其余为既有问题：`test_theme_animation` 窗口动画 crash（未改动）、DX12 GLSL→HLSL 翻译器不完善（X3000，DX12 一律直接写 HLSL）、batch=8/16 显存容量超 8GB、缓冲池存储替换残留 ~40MB/轮、test_gpu_data_flow/test_yolov8 退出期 teardown 栈溢出为既有问题 |

## 当前里程碑

| 阶段 | 状态 | 要点 |
|------|------|------|
| **Window UI：内置 canvas 控件 + sw_framebuffer 公共工具（1.14.20）** | ✅ | 新增 `include/UI/Window/control/canvas.h`（`control_type::canvas`，位于 `custom` 前；`scene::ensure_builtin_controls` 自动注册工厂；`control_type::custom` 标记为「实验槽位」——单槽位谁注册谁独占，新代码改用 canvas）：调用者自行绘制的空白画布，**纯回调设计无虚基类**；两模式同实例互斥（software 优先，冲突 `_war` 告警）——模式 A `set_paint(fn(ui_renderer*, rect, float))` renderer 直通零开销；模式 B `enable_software_buffer()` + `set_software_paint(fn(sw_framebuffer&, rect, float))`，canvas 托管纹理生命周期（仅尺寸变化重建 + 脏标记才 upload）。钩子：`set_on_event` / `set_on_attach`（首帧 render 触发一次）/ `set_on_resize`（content 变化，软模式已自动重建缓冲）；`set_device` 缺省从 `font_manager` 取。语义约定：rect 均为逻辑像素（与 ui_renderer 同坐标系）；framebuffer 尺寸=content 尺寸 1:1；上屏走标准 alpha 混合；布局建议显式 size 或 stretch（无 size 且父容器 shrink-to-fit 塌缩为 0）；canvas 不持有回调捕获对象所有权（悬垂由调用者负责）。新增 `control/sw_framebuffer.h`（`ui::sw_framebuffer`：纯 CPU RGBA 帧缓冲 + clear/blend/add/line/disc/ring 原语，提炼自大庚剑阵）。examples/大庚剑阵重构：删文件私有 sw_framebuffer 与 custom 工厂注册；`sword_canvas` 控件类改普通逻辑类 `sword_painter`（update/render 保留）；改挂两个内置 canvas——动画层模式 B、HUD 文字层模式 A（文字无法进 framebuffer 且两模式互斥，后挂在上层）；主循环 `wm.update(dt)` 后调 `painter.update(dt)`。验证：SDL2 与 GL（`--gl`）两模式冒烟通过；手册 `05_api_builtin_controls.md` 新增 canvas 章节 |
| **Window UI：render_backend 分发 + 平台适配器工厂钩子（1.14.19）** | ✅ | `ui_config`（`core/ui_types.h`）与 `frameless_spec`（`declarative/frameless_window.h`）新增 `render_backend` 字段（`ui_backend_type`，缺省 `sdl2` 保持历史行为），`make_ui_config` 直映；`window_manager` 新增平台适配器工厂钩子 `set_platform_adapter_factory()/has_platform_adapter_factory()`（工厂签名 `(void* platform_window, bool owns_window) → unique_ptr<ui_window_adapter>`）：`create_window` 按 `render_backend` 分发，SDL2 为内置缺省路径，opengl/directx12 等由后端模块注册工厂后启用，**未注册时告警回退 SDL2**（解耦 ui_core 与 GLEW/HLSL 实现）；`src/ui_rhi/rhi_backend_register.cpp` 静态注册 opengl 适配器工厂（`create_opengl_adapter`），`opengl_window_adapter::shutdown` 补齐 `owns_window=true` 销毁原生窗口所有权语义（对齐 sdl2_window_adapter）；examples/大庚剑阵 `--gl`/`--opengl` 切 GL 后端（标题栏 `[OpenGL]` 后缀）+ CMakeLists WHOLE_ARCHIVE 链接 `mylib_ui_rhi`，画布渲染走 ui_device/ui_texture/ui_renderer 抽象后端无关零改动。验证：SDL2 与 GL 两模式正常运行，GL 上下文初始化成功 |
| **Window UI：GL/RHI 窗口缩放响应 + 文本基线修复（1.14.18）** | ✅ | `rhi_ui_context::set_size` 由头文件内联改为 cpp 实现（`src/ui_rhi/rhi_ui_context.cpp`）：外部 SDL 窗口存在时同步调用 `SDL_SetWindowSize`，尺寸实际变化回投 `SDL_WINDOWEVENT_RESIZED` → window_manager 路由 → `window_context::on_resize` → 场景重排，与 SDL2 后端行为对齐（此前自绘标题栏边缘拖拽缩放只改投影、OS 窗口不动）；`rhi_ui_renderer::draw_text` 标准/SDF 两条路径统一 `y = p.y + font->get_ascent()`（p 为文本顶部，stbtt `glyph.y_offset` 为基线相对偏移、负值=基线上方），修复 GL 文本整体上飘约一个 ascent；新增根目录 `DX12_已知缺损问题.md`（SDF 退化几何三角化、scissor 未下发、图集 handle 悬空回退白纹理、resize 后交换链未重建及验收方式） |
| **Window UI：DX12 出图链路接通（里程碑A）+ demo 重构（1.14.17）** | ✅ | DX12 从 RHI-only 不出图到真正渲染 UI：**反射式图形根签名**（VS+PS 合并反射→根常量 b0 + SRV 表 t0 + 静态采样器 s0）；输入布局按 VS 反射语义（POSITION/TEXCOORD/COLOR）匹配；`dx12_texture` 懒建 SRV + 真实 `upload_data()`（256B 行对齐 CopyTextureRegion）；回缓冲 COMMON→PRESENT 状态机；`begin/end_ui_render_pass` 封装屏障+RTV+清色；`rhi_ui_renderer` 全面守卫裸 GL、DX 批次纹理去 GL 化、`flush_batch_rhi` 接通 DX 录制；字体图集纹理路径仅 DX12 启用（GL 行为不变）。demo 重构：命令行参数/非阻塞菜单选后端、删 SEH 兜底、交互主循环（ESC/关窗退出）。验证：demo+test_rhi_dx12 编译通过、非交互回归通过、GL 路径逐行等价。局限：SDF 矩形/文本降级几何三角化、scissor 未下发、每批次 submit_and_wait、图集增长旧句柄可能悬空（回退白纹理不崩溃） |
| **训练集 Batch 预览优化（1.14.16）** | ✅ | 新增 `core::image_save_router::draw_batch_preview()`：动态网格布局 `ceil(sqrt(N))×ceil(sqrt(N))`，将当前 batch 所有图片紧凑排列到 640×640 窗口；预览位置从训练前一次性执行转移至每个 batch 加载后刷新；旧 4 图横向拼接预览已移除 |
| **YOLOv8 GPU batch>1 训练诊断与修复（1.14.15）** | ✅ | **根因（双层）**：① Task 10 批量命令下 activation/bn 反向 shader 录制未同步执行→梯度断链；② DETECT head 前向输出"scale 外层"布局与 per_sample 连续均分"sample 外层"假设冲突→样本错位。**修复**：① ReLU 统一普通 ReLU；② 反向 dispatcher flush_batch_if_active()；③ conv2d backward batch>1 download+删/=batch；④ NaN 防御；⑤ 诊断插桩；⑥ lr 缩放改用户配置；⑦ DETECT 组装引入 per_sample_detect 按样本收集→sample 外层 gpu_output，跨样本块 MSE 对拍全部期望对齐。**验证**：batch=1 正常；batch=4 前后向等价；跨样本块对齐；固定 lr 4 图 30 轮 loss→19.6；局限：4 图震荡，待全量 237 图验证 |
| **DX12 计算 buffer 原生化 + 独立有界暂存池（1.14.11）** | ✅ | 新增 `staging_buffer_type::device`（计算 buffer 仅 DEFAULT-heap 一份）+ `dx12_transfer_staging_pool`（独立有界暂存池：UPLOAD/READBACK 单角色、常驻映射、512 对齐分桶复用、软上限 256MB 驱逐、互斥锁并发安全）；`dx12_device` 上传/读回改走暂存池（保持三队列两段式）。**修复生产反向路径 X3000**：batched 反向 3 处 conv2d_backward getter 漏传 `backend_type_` 补参。验证：编译通过、test_all_gpu --dx12 通过、test_yolov8（rhi-dx12）训练启动不再 E_OUTOFMEMORY 且反向正常，真机（RTX 5060）验证通过 |
| **RHI command_queue 抽象化 + DX12 三队列（RHI v1.4.0, L2-A）** | ✅ | `command_queue` 升级为抽象接口 + `submitter`（按 active backend 自动路由，纯 CPU 排队沉入 gl_submitter）；`command_queue_type{graphics,compute,copy}`（GL 三枚举值多对一软映射）；`dx12_context` 创建 DIRECT/COMPUTE/COPY 三硬件队列 + 独立 fence；`dx12_command_buffer/pool` 命令列表类型参数化；上传/读回走 COPY 队列（两段式：DIRECT 转状态 + COPY 仅 CopyBufferRegion）；`dx12_submitter::submit_transfer_compute_readback` fence 跨队列衔接；**修复 COPY 列表内 TRANSITION 屏障非法致 DEVICE_REMOVED**（test_copy_isolate 隔离实验铁证）。验证：test_command_queue_triple 3/3、test_all_gpu --dx12/--opengl 双臂 16/16 |
| **YOLOv8 GPU 路由完善（1.14.10, L2-B）** | ✅ | DETECT 头权重 GPU 常驻缓存（detect_gpu_weights_，backward 随步清理）+ DETECT 特征图惰性读回（全 GPU 链不重复下载 CPU 副本，backward 兜底重下）+ CONCAT CPU 回退去重下载（saved 有数据优先用）。验证：test_yolov8_variant 4/4、test_gpu_data_flow 5/5 |
| **终端 UI 主题 + 鼠标交互（1.14.9）** | ✅ | **主题向 OpenCode 官方靠拢**：`colors::opencode` 改为深黑背景 `#0a0a0a` + 暖橙主色 `#fab283` + 灰阶/边框/面板背景/次级蓝/紫，与 opencode TUI 视觉一致（color.h/theme.h）；**鼠标点击支持**（terminal_ui.h）：`terminal_mouse_event`/`input_event` 统一事件模型 + `poll_event_nowait()` 统一轮询（按键/鼠标）+ `read_mouse_nowait()`；`enable_raw_mode()` 启用 `ENABLE_MOUSE_INPUT` 并关闭 `QUICK_EDIT_MODE`（配合 `ENABLE_EXTENDED_FLAGS`），否则点击变文本选择工字形光标；修复 `read_key()` 句柄无效无限空转；**interactive_menu**（interactive_menu.h）：`handle_mouse()` 左键点击激活/右键取消/滚轮滚动/**悬停高亮**（MOUSE_MOVED→move 事件→`hover_select` 移动选中）；**text_input**（text_input.h）：左键点击定位光标；验证：test_terminal_ui 11/11 通过（新增鼠标事件/菜单鼠标/悬停/输入框鼠标用例）、ai_cli 编译链接通过 |
| **测试目录系统化重组 + 按模块构建配置** | ✅ | **按功能模块分目录**：117 个测试文件迁移至 `tests/ai`、`message`、`runtime`、`network`、`communication`、`parser`、`ui`、`rhi`、`cv`、`mycloud`、`core`、`misc`（仅变位置、命名不变）；**各模块独立 CMakeLists.txt**（顶层收敛共享函数 + `add_subdirectory` 挂载）；**`test_ai` 聚合目标**一键编译 AI 全部测试 + `--target <测试名>` 选择性编译；**输出统一至 `tests/release/<模块>/`**；相对 include 修正为 `../../include/`（11 文件）；补接线 test_dx12_buffer_pool/test_hlsl_compile/test_runtime_integration；验证：配置全通过、`test_ai` 26/40 编译成功（14 个失败为重组前已存在的过期测试——aligned_allocator API 漂移/`debug` 歧义/image_save_router.h 库头缺陷）、各模块代表目标构建成功、test_message 运行 PASS |
| **ai_cli 终端 UI 交互修复 + 训练参数持久化** | ✅ | **训练参数持久化**：配置保存至 `res/train_models.config`，启动时自动加载；**device 选择列表**：`cpu`/`rhi-gl`/`rhi-dx` 选项菜单替代手动输入；**长按崩溃修复**：移除 `ENABLE_VIRTUAL_TERMINAL_INPUT`（VT 序列与 `_getch()` 扫描码冲突）；**输入框不可见修复**：`text_input::run()` 改用非阻塞 `ReadConsoleInput`（`read_key_nowait()`），渲染循环持续刷新；**返回按钮**：训练参数配置菜单新增「← 返回主菜单」+ ESC 返回；禁用 `ENABLE_MOUSE_INPUT`/`ENABLE_WINDOW_INPUT` 防止非键盘事件干扰 |
| **DX12 缓冲池落地（RHI 铺路）** | ✅ | **`dx12_buffer_pool`**（dx12_staging_buffer.h）：精确尺寸分组（4 字节对齐）+ pending 延迟退役（提交序号门控，GPU 确认由调用方 dispatcher 联动保证）+ gpu_tensor 自定义删除器自动回池 + `stats_summary()`；**不照搬 GL 的分桶/LRU/溢出卸载/代次标记**（用户明确要求后端按自身语义实现统一接口）；gpu_backend directx12 分支创建池并 set_pool_linkage；test_dx12_buffer_pool 3/3 真实 GPU 通过；test_all_gpu --dx12 matmul/elementwise/conv2d 经池化路径 PASS；GL 侧零改动 |
| **UI 统一控件树 + 终端 HTML 解析** | ✅ | **`ui::widget` 控件文本模块**：后端无关控件树（widget_node/widget_tree）+ HTML parse/serialize + `ui_target` 目标路由（`<window>`→窗口、`<terminal>`→终端、target 属性/调用方覆盖）；**Window 接入**：`ui_html_loader/serializer` 重构经统一控件树工作，`ui_html_mapping` 新增 widget 提取重载；**终端丰富化**：theme（opencode/minimal/light/ocean/monokai）+ animation（easing+tween）+ `terminal_widget` 统一基类 + 控件集（label/button/checkbox/progress_bar/slider/dropdown/status_bar/text_input/list_view/tree_view/panel）+ 帧动画接入；**终端 HTML 解析**：`terminal_html.h` 将统一控件树翻译为终端控件树（渲染/焦点 Tab/按键/按名查找），支持 window 布局解析为终端；**可视化验证**：test_terminal_html_visual（文本快照断言）+ example_terminal_html_visual（真彩渲染+快照+主题）；测试 6+7+3+13 通过；示例 demo_terminal_html / visual_terminal_html |
| **ai-cli 模型训练落地** | ✅ | **开发重点**：暂时剥离网页HTML开发，专注核心功能完善与优化；**train_models 工具**：`examples/ai_cli/tools/train_models.cpp` + 独立 CMake（target 名 `tools_train_models`，`OUTPUT_NAME=train_models`），输出至主程序 `tools` 子目录；结构化训练日志 `[train][事件]{json}`；**服务端**：`file` 定位工具 + `ProcessPipe` IPC + 训练互斥（`TrainingState.running`）+ 日志解析（派生 `progress_percent`/`best_accuracy`）+ `POST /tools/train_models`、`GET /tools/train_models_log` 实时广播；**前端**：库内 Terminal UI 菜单重构，默认退出自动关后端 + `--persist` 常驻后端选项；GPU 符号经 `mylib_ai_network_gpu` + RHI opengl/dx12（WHOLE_ARCHIVE）解析 |
| **GL 加速链优化（11 任务计划）** | ✅ | **T13 真 GEMM**：im2col+tile shader（conv2d_gemm_tiled_gl.h）、小特征图/1x1 直卷特判、统一 16M 分块调度器（tiling_dispatcher.h，大图保护全覆盖）；**T14 Buffer 池**：buffer_pool.h + gl_buffer_pool.h（2 幂分桶 + 提交序号退役队列），gpu_tensor 分配走池；**T15 Descriptor 池**：GL 绑定状态镜像缓存 + descriptor_set 指纹复用 + DX12 视图脏检查；**T16 命令批处理**：compute 接入 command_queue，训练链 forward/backward/参数更新三分批、批尾统一同步；**P0 修复**（bb68a44）：批处理空批次 flush 丢 recorder 录制状态（SPPF 6 次 download 后 UPSAMPLE/CONCAT/head C2F dispatch 静默丢弃→head 全零→loss 恒定）+ descriptor_set 缓存随池退役失效；GL loss 22.30→7.30；新增 test_gl_command_batch 隔离测试 6/6 |
| **AI网络模块32字节内存对齐重构** | ✅ | **aligned_allocator**：32字节对齐分配器模板，MSVC/POSIX双平台，含rebind和类型别名；**全面aligned_vector替换**：conv2d/dense/batch_norm/optimizer/loss + YOLOv8兼容层（c2f/sppf/detect_head/concat/upsample/yolov8_network）所有计算向量改为aligned_vector；**GEMM/im2col对齐检测**：运行时检测数据对齐状态，对齐时用load_ps/store_ps，否则回退loadu_ps/storeu_ps；**GPU路径边界转换**：compatible_gpu_manager API保持std::vector，边界处临时复制 |
| **GL Forward GPU常驻路径** | 🟡 | **forward_gpu_sequential**：逐层串行，CONV走GPU GEMM+CPU BN/Activation（避免fused shader跳过bn->forward导致backward crash），非CONV层（C2F/SPPF/UPSAMPLE/CONCAT/DETECT）走GPU dispatch；**已修复6个crash根因**：off-by-one（resolve_from_index双重+1）、workspace未填充、output尺寸覆盖、C2F GPU常驻workspace状态丢失、BN backward normalized/std_dev为空、**batch>1时MaxPool/Concat/Upsample着色器缺少batch维度导致CV2输入大小不匹配**（着色器+Dispatcher添加batch参数，plane=b*IC+ic索引）；**C2F GPU常驻路径**：bottleneck_block和c2f_layer的forward_gpu_resident每个conv执行后保存full_input/full_output到成员变量；**性能问题**：CPU 20.7s vs GL 33.4s（C2F每个conv多一轮download+CPU BN+upload）；GL loss收敛差距<3%（22.5 vs 21.9） |
| **RHI-GL AI网络Backward GPU加速** | ✅ | **gpu_backward_dispatcher**：新建backward分块调度器，支持所有backward操作GPU加速；**TDR防护**：通用元素数阈值分块策略（16M元素/块）；**着色器文件夹重构**：`include/AI/network/gpu/shaders/`独立文件管理；**gpu_backend重命名**：`gpu_backend`→`gpu_device_manager`，保留deprecated别名；**RHI直连路径**：backward dispatcher直接使用RHI设备；**GL uniform命名约束修复**：所有着色器uniform改为`push_constant_1_N`格式（与DX12 push constants同类根因），shader_registry.h和06章文档记录约束 |
| **Runtime 模块：内存池 + 线程池统一架构** | ✅ | **三层内存分配器**：MemoryToken（预算控制）→ MemoryAllocator（全局池）→ BufferPool / Arena / TypedPool；**Runtime 统一入口**：协调线程池和内存池；**向后兼容**：thread::thread_pool 接口保持不变；20+ 测试用例；**MemoryToken 扩容+归还**：expand_budget() 级联扩容、子令牌析构强制释放+归还 budget_、live_allocs_ 跟踪、多级嵌套支持 |
| **YOLOv8 线程架构重构** | ✅ | **单调度器 + 算子内并行**：废除"一个样本一个线程"外层分发；新增 `forward_batch()` 单调度器入口；Batch 降维（N 个 [C,H,W] 拼接为 [N,C,H,W]）；Mini-batch SGD；算子内 fork-join 通道切片 GEMM；`predict_batch()` 一次处理整个 batch；接口签名完全不变；**backward_dag() 三阶段全 DAG 并行**（forward/backward/weight_update） |
| **Thread 线程池优化** | ✅ | **核心线程状态位图**（`core_thread_busy_` + `idle_core_count_`）；**智能临时线程调度**（仅核心线程满载时创建）；**内存安全修复**（析构顺序问题 + 线程退出同步）；AddressSanitizer验证通过 |
| **AI 模块关键Bug修复** | ✅ | **bias Broadcasting错误修复**（`matrix[i*ldc+j] += bias[i]`而非`bias[j]`）；col_buffer预分配防止GEMM访问错误；AddressSanitizer验证通过 |
| AI 模块 Im2Col + GEMM 优化 | ✅ | 核心组件gemm.h/im2col.h实现；conv_layer全连接层集成；1x1卷积特判优化；内存安全增强（5个致命坑排查）；防御性检查（边界断言、指针验证） |
| **Conv 通道级并行** | ✅ | **forward/backward GEMM 按输出通道切片并行**（线程池 `pool.submit()`）；**两级并行架构**（batch_size × conv_threads，自动适配硬件）；**并行权重更新**（23层并行）；**数据竞争修复**（Concat/Detect set_input_shapes + Detect forward_training 成员变量竞争）；**col_buffer 预分配复用**；全量 assert 防护 |
| **Backward-phase forward 通道级并行** | ✅ | **forward_features() 透传 conv_threads**：backward 阶段 forward 从全串行变为通道级并行；`forward_cpu` 通道级并行（im2col 串行预处理 + GEMM 按输出通道切片并行，`scheduler.submit_intra()`）；C2f/SPPF 子层全链路 num_threads 穿透；默认兼容旧调用 |
| **YOLOv8 Backward 数据流修复** | ✅ | **SPPF 3-pool 对齐**：forward_batch_slice 从2路pool改为3路pool与forward_cpu对齐；**C2F backward 数据流**：full_input/full_output 保存 + concat_out move 到 cv2_->full_input + 诊断打印；**conv backward**：改用 full_input 替代 input_ + max_bw_threads 限制 + lambda 捕获修复；**bottleneck 残差梯度丢失修复**（shortcut 在 cv1_->backward 前被清零覆盖）；**C2F merge 布局错误修复**（split_a/split_b 交错合并）；**route_gradient 梯度覆盖修复**（新增重载直接传 grad_input 路由，不写 grad_buffers_[li]）；**thread_pool submit_lightweight 并发竞争修复**（temp_workers_.push_back 在 mutex 保护下执行）；**C2F forward_batch_slice 冗余拷贝消除**（~1GB）；**SPPF/C2F backward printf→print** |
| **DAG workspace 重构 + backward 全链路修复** | ✅ | **prepare_fn 状态分离**：layer_workspace 结构，prepare_fn 只写 workspace + layer_outputs；**DETECT backward 修复**：调用 detect->backward() 计算 C2f 维度输入梯度 + 从 workspace 重建 feature maps；**workspace-aware backward**：conv/sppf 重载接受 forward_input/output；**workspace 生命周期**：saved_layer_outputs_ 保存 → backward_dag 重建 → 完成后清理；**MemoryToken 移动修复** + 编译错误修复 |
| NDJSON 训练集兼容 | ✅ | ndjson_converter 解析/转换/缓存；YOLO→COCO 坐标转换；dataset_paths 路径管理；图像下载 |
| Network SSL/TLS 支持 | ✅ | http_connection HTTPS 连接；ssl_context OpenSSL 集成；tcp_client DNS 解析；http_client download/upload/execute 全通道 SSL 感知；CMake 链接 OpenSSL |
| GPU 后端全量测试 | ✅ | test_all_gpu.cpp：16项测试全部通过（OpenGL+DX12双后端）；修复GLSL shader uniform命名/类型、OpenGL内存屏障、dispatch参数 |
| ai-cli 第 1 阶段 | ✅ | 单二进制前后端分离架构；状态监控/目标检测/LLM对话/语音合成/日志查询；零第三方依赖；Phase 1 模拟数据对齐真实 API 契约 |
| ai-cli Training API | ✅ | 训练 API 落地：`POST /tools/train_models`（互斥提交）+ `GET /tools/train_models_log`（实时广播）；结构化日志解析含字段依赖派生（progress_percent/best_accuracy）；配套 `tools/train_models` 命令行工具（MLP/XOR 合成数据训练） |
| YOLOv8 GPU 训练测试 | ✅ | test_yolov8.cpp 完成；50轮训练验证；CPU/OpenGL/DirectX12 三后端测试；损失曲线生成；标签检出显示 |
| YOLOv8 from 索引修复 | ✅ | forward_features DAG 数据流修复（off-by-one + 相对索引）；Concat 通道数传递；Detect 训练/推理模式分离；GPU 后端初始化链路修复 |
| Network 统一训练 API | ✅ | full_trainer 黑盒训练器；network::train_from_config()；full_training_config；自动验证/保存/可视化；test_yolov8 简化为三后端对比入口 |
| Docker IPC 子模块 | ✅ | 仿 aria2c 架构 Docker 进程间通信；Linux 完整实现、Windows 空桩；命令注入防护 + sudo 危险命令过滤；统一 `mylib::result<T, docker_error>` |
| JSON 本地化 + QuickJS-ng 引擎集成 | ✅ | parser::json 完整实现、QuickJS-ng[libc] 桥接、JS 动画桥接器、事件循环集成；71 项测试通过 |
| argparse 模块完整迁移 | ✅ | 完整命令行解析器；30 项测试通过；ai_cli 验证通过 |
| Window UI HTML 布局保存/加载器 | ✅ | HTML 文本化布局桥接层；panel/container 嵌套序列化；13/13 单元测试通过 |
| debug::test 单元测试框架 | ✅ | 自动注册、EXPECT_*/ASSERT_* 宏族、全局崩溃拦截；51 个测试程序迁移到 tests/ |
| DX12 Compute Shader 全零诊断 | 🟡 | 07-13 定位到命令执行层；07-15 提交根因修复（readback buffer、push constants）；**待全量回归验证** |

## 历史里程碑

### 工程基础
- **GPU 后端 OpenGL 修复**：download_buffer_from_gpu 内存屏障、uav_barrier 实现、GLSL shader uniform 命名/类型修复
- **GPU 后端测试框架**：test_all_gpu.cpp 使用 debug::test 框架，支持 --opengl/--dx12 命令行选择
- **统一错误处理**：config / network/platform / ai_network / AI/client / communication 接入 `mylib::result<T, E>`，ADL 中文错误描述
- **头文件循环依赖清理**：AI/network、UI/Window control 双向循环解除；RHI shader_loader Pimpl 化
- **CMake 构建优化**：默认 MSVC /MP 多线程编译；`MYLIB_*` 变量统一；vcpkg 全局/清单模式自动回退
- **MSVC /W3 零警告**：全项目 Rebuild 无 warning C / error C
- **日志归档逻辑修复**：严格匹配归档文件名，排除 `log_manager.txt` 误归档
- **Windows 编译修复**：`socklen_t` typedef、MSVC 警告抑制；docker-helper Windows 构建零 error 零 warning

### UI 模块
- **Window UI 审查修复**：P0-P3 共 20+ 项（布局引擎、Sidebar、控件 API 重构、Mock 渲染器）
- **Window UI 动画引擎**：easing 函数、tween 补间、animation_manager，6 项引导式测试
- **Window UI 控制台输出**：console_output 控件、环形缓冲、ANSI 色、精确搜索高亮
- **Window UI Markdown 优化**：代码块渲染、块展开动画、标题装饰线/阴影/引用块
- **Window UI 控件动画增强**：button/checkbox/slider/progress_bar/popup/text_editor 动画
- **Window UI TreeView 控件**：多级节点、键盘导航、搜索过滤
- **Dock 停靠系统**：可拖拽停靠面板、dock_layout JSON 布局持久化；17/17 测试通过
- **终端 UI 重构 + 控件扩展**：代码量 -53%，Canvas 差异渲染；新增 Spinner/ListView/TreeView
- **主题动画恢复与兼容验证**：8/8 主题动画测试通过

### AI / RHI 模块
- **AI 客户端框架 v2**：5 后端统一 HTTPS、SSE 解析器、LRU 缓存、并发池、注册式工厂
- **RHI 抽象去后端词汇**：Step 9-10，GPU 后端隔离、字形图集、公有头 GL 泄漏修复
- **RHI 文本渲染增强**：text_metrics wrap_text/align_x、字体 fallback 链、SDF 圆角矩形 + 文本渲染
- **RHI 描述符集修复**：gpu_dispatch.h 补齐 `create_and_bind_descriptor_set`，GPU dispatch 不再回退 CPU
- **GPU 反向传播完整实现**：7 种 backward 着色器、dispatch 调用、CPU/GPU 基准测试
- **YOLOv8 功能完善**：真实数据集训练、推理接口、GPU 后端
- **CV_frame C++20 Concepts API**：ReadableImage/ContiguousImage concept、GpuImage 容器
- **CV 图像哈希子模块**：4 种哈希算法、二进制持久化、并行搜索

### 通信 / 工具模块
- **Message Node 第三方库剥离**：httplib 替换为自实现网络库、组播发现、跨进程通信；14 项测试通过
- **RHI WebUI 后端重写**：分层架构、网络模块集成、WebGL 2.0 命令翻译
- **parser 文本解析模块**：HTML 宽容解析/DOM 树/序列化、JS 桥接、通用文本流；31 项测试通过
- **my-cloud 私有云系统**：分离架构、自定义轻量级数据库、仿百度网盘 UI（**当前已搁置**）
- **AI CLI 终端 UI 模式**：交互式主菜单 + 参数表单（**已归档，待重新开题**）

## 进行中

- **bitmap_manager 负载感知全线接入**：已完成，dag_scheduler 集成 bitmap、decide_subtask_count 全线启用（forward/backward/权重更新）
  - 解决了 dag_scheduler 跳过 ai_scheduler 导致 bitmap 无感知的问题
  - 从"死代码"变为核心切片决策函数，根据 pending_intra 堆积自动削减切片数
  - **滑动窗口平滑**（v1.17.0）：`pending_intra_avg()` 5次采样均值平滑削减决策，恢复仍用瞬时值；dag_scheduler 同步改用窗口均值
  - 所有 7 项测试通过，test_yolov8 编译零错误

- **DAG workspace 重构 + backward 全链路修复**：已完成
  - prepare_fn 状态从层对象分离到 workspace，避免 DAG 并发践踏
  - DETECT backward 调用 detect->backward() 计算 C2f 维度输入梯度
  - feature maps 从 workspace 重建（DAG forward 不调用 save_feature_maps）
  - workspace 生命周期：saved_layer_outputs_ → backward_dag 重建 → 完成后清理
  - MemoryToken 移动语义修复 + 编译错误修复

## 待完成

### 高优先
- 无

### 中优先
- 剩余 GLSL 着色器 uniform 命名迁移（concat/dfl_decode/sort/batchnorm/layernorm forward shaders）

### 已知问题
- **DX12 compute shader 输出全零（待 07-15 修复验证）**：CHANGELOG 2026-07-15 记录已修复 `download_buffer_from_gpu` 错误读取 upload buffer 及 push constants 对齐问题，代码层面 `include/rhi/directx12/dx12_device.h:466` 已改用 `readback_data()`。但 CONTEXT 原诊断记录（07-13）仍描述「即使 shader 直接写常量 42.0f，输出仍然全零」。当前 README/CONTEXT/CHANGELOG 对该问题的状态描述存在冲突，需通过 `tests/rhi/test_rhi_dx12.cpp` 与 `tests/ai/test_gpu_backward.cpp` 在 DX12 后端下完成全量回归验证后统一口径。
- **quickjs-ng 静态库链接**：vcpkg 安装的 quickjs-ng 包名是 `qjs`（非 `quickjs-ng`），Debug 库路径为 `debug/lib/qjs.lib`。CMake 需显式 `target_link_libraries` + `target_link_directories`，且必须用 PUBLIC 链接以传递给所有 parser 消费者。`JS_NewClassID` 参数顺序为 `(JSRuntime*, JSClassID*)`。`JS_NewCFunction` 回调中 `this_val` 是全局对象，需用 `JSClassDef.call` handler 实现回调绑定。
- **JS 动画桥接待完善**：on_click 绑定未生效（bridge 能通过 find_control 找到子控件，但点击回调未触发）；QuickJS-ng 无内置 setTimeout/setInterval；container 坐标转换导致子控件 hit_test 偏移（偏下一个控件高度）；set_style 动画效果未完全验证。
- **docker-helper 侧边栏导航无响应**：`docker-web.html` 重构后，`querySelectorAll('.nav-item')` 能选中 8 个导航项，事件监听器正常注册，但点击后页面切换失效。改用 `style.display` 直接操作仍无效。待排查方向：CSS 层叠上下文 / flex 布局对 `display` 切换的干扰，或 HTML 某处未闭合标签导致 DOM 树异常。不影响后端 API 功能（14 个 API 端点均通过测试）。

### 长期
- popup 多实例支持 / split_panel 完善

## AI 模块算力优化路线图

| 阶段 | 目标 | 关键技术 | 依赖 | 状态 |
|------|------|----------|------|------|
| 1. Im2Col + GEMM | 实现并验证标准卷积计算流程 | im2col 矩阵展开 + 通用矩阵乘法 | 无 | ✅ |
| 2. Data Packing + 线程池 | 矩阵分块布局 + 多核并行调度 | packing 缓存友好布局 + 工作窃取线程池 | 阶段 1 | 待启动 |
| 3. AVX2 微内核 | x86 SIMD 加速 GEMM 核心 | AV2 向量指令 + 寄存器分块 | 阶段 2 | 待启动 |
| 4. 算子融合 + 内存池 | 减少 kernel launch 和内存分配开销 | Conv+BN+ReLU 螃合 + arena allocator | 阶段 3 | 待启动 |
| 5. GPU Shader 优化 | DX12/OpenGL 计算着色器加速 | Tile-Based 卷积 / Winograd 变换 / Texture 采样 | 阶段 4 | 待启动 |

## 技术架构

```
音频: audio_manager → audio_factory → audio_backend_registry → audio_system
GPU:  compatible_gpu_manager → gpu_dispatch_helper → compute_shader_dispatcher → GPU后端
RHI WebUI: webui_context → webui_device → command_bridge → network::tcp_server
Window UI: 窗口适配器 → 核心抽象 → 控件体系 → 主题系统 → 动画引擎
终端 UI: terminal_ui_manager → canvas → primitives → control
Parser: text_stream → html_parser → dom_node → serializer
Parser JS: js_bridge → quickjs_ng_context → js_animation_bridge → animation_manager
ai-cli Training: HTTP请求 → training_task_manager → unified_trainer → AI::network::trainer → 模型训练
```

## 关键文件

| 模块 | 文件 |
|------|------|
| AI 客户端 | `include/AI/client/client.h`, `include/AI/client/llm_http_client.h` |
| AI 调度器 | `include/AI/network/core/scheduler.h`, `include/AI/network/core/bitmap_manager.h`, `include/AI/network/core/dag_scheduler.h` |
| GPU 兼容层 | `include/AI/network/Compatible/gpu_dispatch.h`, `compatible_gpu_backend.h` |
| GPU backward | `include/AI/network/gpu/compute_shaders.h` |
| RHI | `include/rhi/compute_shader.h`, `include/UI/Window/backend/glyph_atlas.h`, `include/UI/Window/core/text_metrics.h` |
| RHI 缓冲池 | `include/rhi/buffer_pool.h`（接口）、`include/rhi/opengl/gl_buffer_pool.h`（GL）、`include/rhi/directx12/dx12_staging_buffer.h`（DX12 `dx12_buffer_pool`） |
| RHI WebUI | `include/rhi/webui/core/webui_context.h`, `webui_device.h`, `bridge/command_bridge.h`, `protocol/http_server.h` |
| 音频 | `include/audio/audio_factory.h`, `include/audio/sdl2/sdl2_audio.h` |
| Window UI | `include/UI/Window/core/animation.h`, `control/base.h`, `control/mixin/*.h`, `scene.h`, `control/model/console_output.h`, `control/model/tree_view.h` |
| 终端 UI | `include/UI/Terminal/terminal_ui.h`, `canvas.h`, `control/text_input.h` |
| CV 哈希 | `include/CV_frame/image_hash/image_hash.h`, `hash_database.h` |
| CV Concepts | `include/CV_frame/concepts/image_concepts.h`, `cv_mat_adapter.h`, `gpu_image.h` |
| Message Node | `include/message/node/http_transport.h`, `src/message/node/http_transport.cpp`, `include/network/core/multicast_discovery.hpp` |
| Parser | `include/parser/parser_error.hpp`, `include/parser/core/text_stream.h`, `include/parser/html/dom_node.h`, `html_parser.h`, `js_bridge.h`, `serializer.h` |
| Parser JS | `include/parser/html/js_bridge.h`, `include/parser/html/quickjs_ng_context.h`, `include/UI/Window/html/js_animation_bridge.h` |
| 测试 | `tests/`（按模块分目录：ai/message/runtime/network/communication/parser/ui/rhi/cv/mycloud/core/misc，117 个测试程序）、`include/debug/test.hpp`、`include/debug/test/test_assertions.h` |
| Docker IPC | `include/communication/docker/docker_ipc.hpp`, `docker_error.hpp`, `detail/docker_transport.hpp`, `src/communication/docker/docker_ipc.cpp` |

## 开发环境

- **编译器**: MSVC 14.44 / GCC (MinGW64)
- **包管理**: vcpkg (`E:\Environment\c++\vcpkg`)
- **构建**: CMake 3.20+, C++20
- **规范**: 全中文注释、任务完成即提交、README/CHANGELOG 同步更新

## 相关文档

- [CHANGELOG](./CHANGELOG.md)
- [Window UI 审查报告](./docs/window_ui_code_review_2026-06-16.md)
- [Window UI 开发日志](./docs/window_ui_dev_log.md)
- [Sidebar 设计文档](./docs/sidebar_dock_design.md)
- [AI network](./include/AI/network/README.md) | [RHI](./include/rhi/README.md) | [Audio](./include/audio/README.md) | [Window UI](./include/UI/Window/README.md) | [Terminal UI](./include/UI/Terminal/README.md) | [Debug 测试框架](./docs/debug_dev_log.md)

