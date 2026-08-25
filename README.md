# MyLib

一个综合性的 C++ 实用工具库，提供丰富的跨平台功能模块。

**版本**: 1.14.18
**更新日期**: 2026-08-25
**C++ 标准**: C++20
**构建系统**: CMake 3.20+

## 最新更新

### [2026-08-25] - 模型保存核心重构：ONNX 格式 + 头/源分离 + 核心抽取（1.14.18）
- 🔧 **移除自定义 PT 格式**：删除 `YOLOV8PT` 魔数自定义二进制格式（`save_pytorch` / `load_pytorch`），`.pt` 路由已移除
- 🚀 **新增 ONNX 导出**：`yolov8_network::export_onnx()` / `load_onnx()` 替代原 PT 格式，文件扩展名 `.onnx`；格式：`ONNX` 魔数(4B) + 版本(4B) + JSON 元数据 + float 权重
- 🔧 **修复参数遗漏**：`get_parameters()` / `set_parameters()` / `get_parameter_count()` 新增 DETECT case，收集 DETECT 头 cv2/cv3 权重（此前仅含 CONV/C2F/SPPF，DETECT 头参数丢失）
- 🔨 **detect_head.h 头/源分离**：2670 行拆分为 `detect_head.h`（669 行）+ `detect_head.cpp`（2035 行）；新增 `load_parameters()` 方法
- 🔨 **model_io.h 头/源分离**：`model_exporter` 大方法迁移至 `model_io.cpp`（129 行）
- 🔨 **YAML 加载逻辑抽取至核心层**：`load_config_from_yaml()` 从 `yolov8_network.h` 迁移至 `model_config_loader.h`，零调用方改动
- ✅ `test_model_save` 4/4 通过；`test_yolov8` Release 编译通过

### [2026-08-25] - YOLOv8 pt 模型外部验证（Python 工具链）（1.14.17）
- 🐍 **新增 Python 验证工具链**（`../../python/`，非 C++ 源码改动）：`dump_pt_meta.py` 解析 YOLOV8PT 自定义格式 pt 的魔数/元数据/参数量/文件大小；`verify_yolov8_pt.py` 按 C++ 自身结构重建参数流逐层切分验证自洽性 + 参数有效性统计 + 与 ultralytics 结构差异报告；`infer_yolov8n.py` 用官方 YOLOv8n(COCO) 权重对 4 张测试图推理并保存可视化
- 🐍 **Python 虚拟环境**：`../../python/.venv-12`（Python 3.12.7，uv 创建，阿里云镜像源安装 torch 2.12.0+cu132 + ultralytics 8.4.127）
- ✅ **验证**：`build/tests/Release/ai/res/models/yolov8_rhi-dx12/` 下 best/final 两文件魔数 YOLOV8PT、元数据一致（nc=1、d=0.33、w=0.25、640×640、23 层）、参数量 1835264、文件大小 7343259B；按 C++ 结构重建参数流完整消费无越界；无 NaN/Inf、非零率 99.98%；已知局限：pt 无 DETECT 头与 BN 参数无法端到端推理，C++ Bottleneck(1x1+3x3) 与 ultralytics 8.4.127 默认(3x3+3x3) 参数量差 419840 无法直接逐层对齐；官方 yolov8n 对 4 张测试图推理成功（检出 person），可视化输出至 `../../python/output/infer_yolov8n/run/`

### [2026-08-24] - DX12 计算 buffer 原生化 + 独立有界暂存池 + 生产反向 X3000 修复（1.14.11）
- 🚀 **计算 buffer 原生化**（dx12_staging_buffer.h）：新增 `staging_buffer_type::device`（仅 DEFAULT-heap 一份），`dx12_buffer_pool` 计算 buffer 不再内建 UPLOAD/READBACK——消除训练启动 READBACK E_OUTOFMEMORY（旧 bidirectional 每块白搭 2 倍系统内存）
- 🚀 **独立有界暂存池**（`dx12_transfer_staging_pool`）：UPLOAD/READBACK 单角色、常驻映射、按尺寸分桶复用、软上限 256MB 驱逐释放、互斥锁并发安全；`dx12_device` 上传/读回改走暂存池（保持三队列两段式）
- 🔧 **修复生产反向路径 X3000**：`gpu_backward_dispatcher` batched 反向 3 处 conv2d_backward getter 漏传 `backend_type_`（DX12 误拿 GLSL 进翻译器），补参改走 `*_dx.h`
- ✅ 验证：test_all_gpu --dx12 通过；test_yolov8（rhi-dx12）训练启动不再 OOM 且反向正常，真机（RTX 5060）验证通过

### [2026-08-24] - command_queue 抽象化 + DX12 三硬件队列（RHI v1.4.0, L2-A）
- 🚀 **`command_queue` 抽象接口化 + `submitter`**（command_queue.h）：从纯 CPU 优先级队列升级为「提交一批命令并交由后端执行」抽象接口，新增 `submitter` 提交通道并按 active backend 自动路由；纯 CPU 排队逻辑沉入 `gl_submitter` 软实现（就繁原则）
- 🚀 **`command_queue_type{graphics,compute,copy}`**（types.h）：GL 三枚举值多对一软映射到单一软队列；DX 端 DIRECT/COMPUTE/COPY 三硬件队列 + 各自独立 fence
- 🚀 **上传/读回走 COPY 队列**（dx12_device.h）：两段式传输（DIRECT 转状态 + COPY 仅 CopyBufferRegion），`dx12_submitter::submit_transfer_compute_readback` 跨队列 fence 衔接
- 🔧 **修复 COPY 列表内 TRANSITION 屏障非法致 DEVICE_REMOVED**（test_copy_isolate 隔离实验铁证）
- ✅ 验证：test_command_queue_triple 3/3、test_all_gpu --dx12/--opengl 双臂 16/16

### [2026-08-24] - YOLOv8 GPU 路由完善（1.14.10, L2-B）
- 🚀 **DETECT 头权重 GPU 常驻缓存**（detect_gpu_weights_，backward 随步清理）+ **DETECT 特征图惰性读回**（全 GPU 链不重复下载 CPU 副本）+ **CONCAT CPU 回退去重下载**（saved 有数据优先用）
- ✅ 验证：test_yolov8_variant 4/4、test_gpu_data_flow 5/5

### [2026-08-24] - DX12 基础组件补齐 + 异构交火（RHI v1.3.0）
- 🚀 **`dx12_shader_reflection.h`（新增）**：独立着色器反射，对齐 `gl_shader_reflector`，D3DReflect 反射 HLSL 字节码产出统一 `shader_reflection_data`；`dx12_shader` 接入 `get_reflection()`/`get_compute_reflection()`
- 🚀 **`dx12_vram_monitor.h`（新增）**：DXGI QueryVideoMemoryInfo 显存监视，对齐 `gl_vram_monitor`
- 🔄 **`dx12_command_pool` 多分配器改造**：allocator 池化复用、每 buffer 独占（消除并行录制 Reset 冲突），新增 `preallocate()`/`free_allocator_count()`
- 🔄 **DX12 异构交火增强**：`dx12_explicit_multi_gpu` 按厂商+设备ID分组、每设备 node mask/queue/共享 fence、跨设备共享资源与 fence、跨设备 wait/signal、按显存负载分配；GL 端维持单显卡占位
- ✅ **验证**：test_rhi_dx12 反射用例通过（4/6，另 2 例为既有 GLSL→HLSL 翻译器缺陷）；test_dx12_buffer_pool 4/4；test_rhi_opengl/test_rhi 编译通过

### [2026-08-23] - YOLOv8 yaml scales 变体加载与构建
- 🚀 **yaml 加载器支持 scales 变体**：`load_config_from_yaml(path, variant)` 解析 `scales:` 命名变体映射（`n/s/m/l/x: [depth,width,max]`）与独立单一缩放（`[d,w,m]`），默认选第一个变体（保序）
- 🚀 **构建传参支持变体选择**：`build_from_config`/`init_from_config` 新增 `variant_name` 参数，`build_backbone`/`build_head` 经 `scale_ch`/`scale_depth` 应用宽度/深度缩放（通道对齐 8 倍、上限 max_channels）
- 🔄 **config 结构扩展**：`model_config` 新增 `variant_scaling`/`scales`/`max_channels`/`variant_name`/`get_variant()`，JSON 序列化同步写入（自包含保存/加载保留变体）
- 🔧 **解决头文件命名冲突**：`load_config_from_yaml` 从 `yolov8.h` 移入 `yolov8_network.h`（与 `inference_result` 冲突解耦）
- ✅ **验证**：新增 `test_yolov8_variant` 4/4 通过（变体解析 + 各变体算子构建 + 独立缩放 + 变体 n 前向/反向冒烟 loss=0.0107）；test_model_save 4/4 回归通过
- 🛠️ **ai_cli tools**：`add_subdirectory(tools)` 随主工程编译，`train_models.exe` 编译并传参运行通过（MLP 变体配置暂未接入，YOLOv8 变体留待后续）

### [2026-08-22] - 模型保存逻辑重构（完善 pt/json + 黑盒训练器多格式 + AUTO 解析）
- 🚀 **`.pt` 自包含化**：元数据内嵌网络结构 config，空网络 load 直接就地重建（无需外部 YAML），`yolov8_network` 新增 `init_from_config()`
- 🚀 **`.json` 配套二进制权重**：`model_serializer` 新增 `save_weights_binary`/`load_weights_binary`（AI 模块原生二进制保留函数改造），json 主文件 + 伴生 `.weights.bin`，避免 4700 万参数内嵌 JSON 文本
- 🚀 **黑盒训练器真正使用保存配置**：`train_loop` 按 `cfg.model_format`/`cfg.save_formats` 多格式保存 `_best`/`_final`（此前硬编码 `.json` 且产物无权重）；AUTO 按网络类型解析（YOLOv8→`.pt`/其他→`.json`）
- 🐛 **修复**：`save_pytorch` 跨容器迭代器断言（`get_parameters()` 双调用）
- ✅ **验证**：test_model_save 4/4（含 4700 万参数权重一致回环）；test_yolov8/test_network_minimal 编译通过

### [2026-08-22] - 🏆 GL 训练端到端提速（test_yolov8 实测）
- 🏆 **单图**：GL **9.7s/轮**，逼近 CPU **7.2s/轮**
- 🚀 **4 batch**：GL **27s/轮**，**反超** CPU **40s/轮**（~32% 提速）
- 📊 批量（≥4）场景 GL 相对 CPU 加速比优势显现，配合 BN γ/β GPU 化 + forward 输入自获取优化，GPU 常驻链收敛了传输开销

### [2026-08-22] - GL 链三方向优化（2 落地 + 1 中止）
- 🚀 **① BN γ/β 梯度 GPU 化**：`dispatch_bn_backward_gpu` 新增可选 `out_grad_gamma/beta` 透传 `decomposed_conv_backward_gpu_result`，CONV/C2F 顶层/bottleneck 的 GPU 常驻反传就地累加 `conv->bn->dgamma/dbeta`——解除 GPU 纯反传链 BN 缩放/偏移冻结（此前 dgamma/dbeta 恒 0）
- 🔄 **② 统一 forward 输入自获取**：C2F/UPSAMPLE 在 GPU 输入缺失时复用前层 `fwd_output_gpu_cache_`（与 CONV/SPPF 一致），消除「前层 GPU 却回退 CPU 重上传」
- ⏸️ **③ 中止 SPPF backward 全 GPU 化**：新增 decomposed+split 全 GPU 反传与 CPU 参考对拍数值不匹配（max_diff≈26），已回退保留原下载式 `backward_gpu`，根因未明
- 🐛 **附带修复**：`shaders/pool_backward_gl.h` maxpool/avgpool 反传缺 same-padding 偏移（backward 窗口未减 `pad`，与 forward 不一致）
- ✅ **验证**：`test_gl_layer_consistency` 14/14 PASSED

### [2026-08-21] - DX12 显存缓冲池落地（RHI 基础设施铺路）
- 🚀 **DX12 `rhi::buffer_pool` 真实实现**：`dx12_buffer_pool`（dx12_staging_buffer.h）——精确尺寸分组（4 字节对齐）+ pending 延迟退役 + gpu_tensor 自定义删除器自动回池；用 **DX12 原生机制**（COM 生命周期、调用方驱动 GPU 完成确认）实现统一接口，**不照搬 GL 的分桶/LRU/溢出卸载**
- 🔄 **gpu_backend 接入**：directx12 分支创建池并 `set_pool_linkage`（与 GL 分支对称），AI 训练 DX12 路径分配走池化
- ✅ **验证**：test_dx12_buffer_pool 3/3 用例真实 RTX 5060 通过；test_all_gpu --dx12 matmul/elementwise/conv2d 经池化路径 PASS；GL 侧零改动
- ⚠️ **已知**：DX12 GLSL→HLSL 翻译器不完善（uniform/std430 行报 X3000）——DX12 计算着色器直接写 HLSL；test_rhi_dx12 两个既有失败源于此，与本次无关

### [2026-08-21] - UI 统一控件树（控件文本）模块 + 终端 UI 丰富化
- 🚀 **统一控件树（控件文本）模块** `ui::widget`（include/UI/Widget/）：后端无关控件树 + HTML 控件文本 parse/serialize + `ui_target` 目标路由；**同空间树 -> 两套 UI 构型**（一份文本可解析为窗口 UI 或终端 UI）
- 🔄 **Window UI 接入**：`ui_html_loader/serializer` 重构为经统一控件树工作，`ui_html_mapping` 新增 widget 提取重载（原 13 项回归测试全通过）
- 🚀 **终端 UI 丰富化**：theme 主题系统（opencode/minimal/light/ocean/monokai）+ animation 动画系统（easing+tween）+ 统一控件基类 `terminal_widget` 重构为 **Mixin 组合 + CRTP**（对齐 Window `control_base`，`control/mixin/` 六 Mixin 职责拆分，属性命名完全对齐）+ 控件集（label/button/checkbox/progress_bar/slider/dropdown/status_bar/text_input/list_view/tree_view/panel）+ 帧动画接入
- 🚀 **终端 UI HTML 解析**：`ui::terminal::html::load_terminal()` 将统一控件树翻译为终端控件树（渲染/焦点 Tab/按键/按名查找），支持把**编写为 window 的布局解析为终端 UI**
- 🎨 **可视化验证**：`test_terminal_html_visual`（3 项，渲染为文本快照输出并断言）+ `example_terminal_html_visual`（非交互，ANSI 真彩渲染 + 文本快照 + `--theme` 主题切换）
- ✅ **ai_cli 兼容确认**：ai_cli 终端 UI 基于独立控件 `interactive_menu`/`text_input`（未被重构波及），编译链接通过，行为经 `test_terminal_ui` 8/8 回归验证
- ✅ 测试：test_ui_widget_tree 6 项 + test_terminal_html 7 项 + test_terminal_html_visual 3 项 + test_ui_html_layout 回归 13 项全通过；示例 `demo_terminal_html` / `visual_terminal_html`

### [2026-08-21] - GL 加速链修复系列：loss 恒定/震荡根因 + 显存泄漏 + 反超 CPU
- 🐛 **GEMM_ONLY push constants 索引错位**（6011ad5）：训练 2-pass pass1 数组与 shader uniform 索引错位 → N/z_offset/z_count 恒 0 → GEMM 恒输出 0 → conv forward 退化为通道常数 → **GL loss 恒定 7.30 的真正根因**（P0 bb68a44 未覆盖）
- 🐛 **C2F GPU 权重缓存永不失效**（cdfbfbd）：forward/backward 恒用第一轮旧权重，与每轮更新的 CPU 权重错位 → **loss 震荡 22→44**；随步清除修复
- 🐛 **host_data 全 0 镜像随 batch 线性放大**（0336c3c）：batch=16 时 8-10GB CPU 堆 → `bad_alloc`；6 类保存点清空 + 判断迁移 `element_count`
- 🐛 **缓冲池 churn 泄漏**（6bab33a）：超限即 delete 导致每轮新建+销毁 654 个 GL buffer → 显存净增 40MB/轮；改 `release_storage` 保留对象复用，created 增量归零
- 🚀 **RHI 显存溢出机制**（6f07a7c）：`gl_vram_monitor` 真实 VRAM 查询（NVX→DXGI 回退，实测 8151MB）+ 缓冲池 85% 阈值溢出卸载 + `<rhi_buffer>` 告警
- 🚀 **缓冲池健康统计融合**（6bab33a）：每 batch 输出 `| pool[created=.. reused=.. free=.. vram=..%]`
- ⚡ **性能**：删除 10 处输出 buffer 全 0 预上传 + col_buf 尺寸键缓存复用 → **GL batch=4 反超 CPU（32s vs 40s+）**
- ⚠️ **已知**：batch=8/16 显存容量超 8GB（全尺度模型 ~49M 参数），由 RHI 溢出机制兜底，模型缩放为后续方向

### [2026-08-20] - GL 加速链优化收官：真 GEMM + RHI 资源池 + 命令批处理 + P0 修复
- 🚀 **T13 真 GEMM**（6c2a79d）：im2col + tile GEMM 两阶段 shader，小特征图/1x1 直卷特判，统一 16M 元素分块调度器（大图/TDR 保护全覆盖 forward/backward）
- 🚀 **T14 RHI Buffer 池**（02ce2eb）：2 幂分桶复用 + 提交序号退役队列 + 延迟释放，gpu_tensor 分配走池（GL 落地，DX12 接口对齐延后）
- 🚀 **T15 Descriptor 池 + 绑定缓存**（c678612）：GL 绑定状态镜像缓存（跨 dispatch 跳过重复 bind）、descriptor_set 按指纹复用、DX12 视图脏检查
- 🚀 **T16 命令批处理**（22888d1）：compute 路径接入 command_queue，训练链 forward/backward/参数更新三分批，批尾统一同步（glFinish 每算子→每批）
- 🐛 **P0 修复**（bb68a44）：GL 训练 loss 恒定（22.30）根因 = 命令批处理空批次 flush 丢失 recorder 录制状态（SPPF 多次 download 后 head 层 dispatch 静默丢弃）——修复后 **GL loss 7.30 收敛**（用户大学习率配置基线 7.22）
- ✅ 回归：test_gl_layer_consistency 12/12、test_all_gpu GL/DX12 16/16、test_gl_command_batch（新隔离测试）6/6、test_rhi_buffer_pool 3/3

### [2026-08-19] - bitmap_manager 滑动窗口平滑
- 🚀 **动态负载平滑**：`bitmap_manager::pending_intra_avg()` 5次采样环形缓冲，削减决策用均值（稳），恢复用瞬时值（快）
- 🐛 **切片数波动修复**：原方案负载稍变就触发减半/减25%，现需累积5次采样均值超阈值才削减，过滤毛刺
- 🔧 **dag_scheduler 同步**：`submit_node` 动态微调改用 `pending_intra_avg()` 做削减判断

### [2026-07-30] - 推理后处理配置化 + Loss 三分类拆分
- 🚀 **推理后处理参数可配置**：`full_training_config` 新增 `conf_threshold=0.25`、`iou_threshold=0.45`、`max_detections=300`；`detect_head` NMS 后自动 Top-K 截断
- 🚀 **训练 Loss 三分类拆分**：epoch/batch 日志打印 `Box / Cls / Dfl / Total`，CSV 表头新增 `box_loss,cls_loss,dfl_loss`

### [2026-07-30] - 梯度裁剪配置化 + DFL 诊断修复 + Warmup 余弦退火
- 🔧 **梯度裁剪统一配置**：`full_training_config` 新增 `grad_clip_norm = 100.0f`；`train_loop` 通过 `set_max_grad_norm()` 传递到 `yolov8_network`；两个 `train()` 函数统一使用 `max_grad_norm_`
- 🐛 **DFL 梯度诊断修复**：`[Grad Debug]` 中 `dfl_grad_sum`/`dfl_grad_max` 初始化后从未更新，导致 DFL 梯度永远显示 0。改为在 DFL CE 梯度写入前直接累积
- 🔧 **`get_current_lr` 余弦退火分母修复**：从硬编码 `100.0f` 改为 `total_epochs - warmup_epochs`
- 🔧 **训练参数对齐官方 YOLOv8**：`learning_rate=0.01`、`warmup_epochs=50`、`epochs=200`

### [2026-07-28] - DAG 动态切片优化 + 线程池初始化规范
- 🚀 **性能优化**：DAG 调度器动态切片（batch 感知 + 实时负载微调）
  - `bitmap_manager::decide_subtask_count` 新增 `batch_size` 和 `spatial_size` 参数
  - 静态约束：小批次/大批次尾部自动减少切片数，避免调度开销 > 计算收益
  - 动态微调：`dag_scheduler::submit_node` 中每 8 次提交检查一次 `pending_intra_tasks`
  - 去中心化：每个节点独立决策，`submit_count` + `effective_subtasks` 原子字段
- 🔧 **架构修复**：AI 模块不再自动初始化线程池
  - `ai_scheduler::init()` 和 `dag_scheduler::execute()` 改为检查线程池状态，未初始化时报错返回
  - 线程池由应用层统一管理，避免双重初始化问题
  - 更新所有测试夹具：先初始化线程池，再初始化 AI 调度器
- ✅ **测试**：新增 `test_dag_adaptive_slicing` 6 项测试（bitmap 约束、采样机制、动态微调）

### [2026-07-27] - YOLOv8 训练 Pipeline 修复与优化
- 🐛 **P0 修复**：route_gradient_to_prereqs 梯度覆盖
  - backward 函数先写 `grad_buffers_[li]=grad_input`，再调路由函数读取，此时 grad_buffers_[li] 已是 grad_input（in_channels 维度），与消费者梯度（out_channels 维度）size 不匹配，前一个消费者的梯度被覆盖丢失
  - 修复为新增 `route_gradient_to_prereqs(li, batch_size, grad)` 重载，CONV/C2F/SPPF/UPSAMPLE backward 直接传 grad_input 路由
- 🐛 **P0 修复**：thread_pool submit_lightweight 并发竞争
  - `temp_workers_.push_back()` 在 `lock.unlock()` 之后执行，多线程并发 push_back 破坏 vector 内部状态导致 use-after-free
  - 修复为将 `lock.unlock()` 移到 push_back 之后
- 🐛 **P0 修复**：Bottleneck 残差梯度丢失 + C2F backward merge 数据布局错误
- ⚡ **性能**：C2F forward_batch_slice 消除冗余拷贝（~1GB），bottleneck 循环改用引用
- 🔧 **改进**：SPPF/C2F backward 10 处 printf→print 统一日志接口

### [2026-07-26] - Runtime 模块：内存池 + 线程池统一架构
- 🚀 **架构升级**：将线程池与内存池合并为统一的 `runtime` 模块
  - **MemoryToken**：分层令牌，预算控制，uid::UID 唯一标识
  - **MemoryAllocator**：核心分配器，管理全局内存池
  - **BufferPool**：固定大小块池，适用于 AI 训练缓冲区
  - **Arena**：作用域分配器，批量分配-批量释放
  - **TypedPool<T>**：类型安全的固定大小对象池
  - **Runtime**：统一入口，协调线程池和内存池
- 🔄 **向后兼容**：`thread::thread_pool` 接口保持不变，通过转发头文件支持
- ✅ 16 项测试通过（ASAN 无内存错误）

### [2026-07-22] - YOLOv8 损失函数修复：DFL + TAA + 完整 CIoU 梯度
- 🎯 **P0 修复**：DFL 损失从硬编码 `0.1f` 占位改为实际分布训练，梯度非零
  - 新增 `compute_yolov8_loss_with_raw()` 统一 decode+loss 流程，消除两阶段数据割裂
  - DFL 分布训练（Softmax + Dirac Delta CE）对齐官方实现，reg_max=16 桶获得真实梯度信号
- 🎯 **P0 修复**：TaskAlignedAssigner 替代简单 IoU 阈值分配
  - 使用 `sqrt(IoU × cls_score)` 对齐度、Top-K=13、归一化权重
  - 修复多 GT 竞争同一预测框时的覆盖 Bug
- 🎯 **P1 修复**：验证 Loss 从均值 MSE 改为实际 YOLOv8 多任务损失，与训练 Loss 完全对齐
  - 验证阶段保持 `training_=true` 获取原始特征图，复用统一损失函数
- 🔧 **改进**：CIoU 梯度增加 αv 宽高比完整解析项（∂v/∂w + ∂v/∂h 链式求导）
- 🔧 **改进**：梯度归一化（box/DFL 除以 num_pos，cls 除以 total_anchors）
- 📐 设计文档：`docs/yolov8_loss_fix_plan.md`

### [2026-07-22] - AI调度器：Inter-op/Intra-op分离架构
- 🚀 **架构升级**：在AI网络模块中实现Inter-op/Intra-op分离调度器
  - **任务结构体 (ai_task)**：支持任务标签化和唯一ID生成
  - **Work-Stealing双端队列 (stealing_deque)**：无锁并发访问，支持动态扩展
  - **位图管理器 (bitmap_manager)**：事件驱动的线程角色动态调整
  - **AI调度器 (ai_scheduler)**：包装物理线程池，管理Inter-op/Intra-op任务分配
  - **避免嵌套死锁**：Inter-op线程绝不阻塞等待Intra-op子任务
- 🎯 **设计原则**：主体静态分配（80% Intra-op / 20% Inter-op）、事件驱动动态调整、Work-Stealing负载均衡
- ✅ 单元测试通过（stealing_deque、bitmap_manager、ai_scheduler）
- 📐 架构设计文档：`docs/compose/specs/2026-07-22-inter-intra-op-scheduler-design.md`

### [2026-07-21] - YOLOv8 线程架构重构：单调度器 + 算子内并行
- 🚀 **架构重构**：废除"一个样本一个线程"外层线程分发模式，建立"单调度器 + 算子内并行"架构
  - 新增 `forward_batch()` 单调度器入口：N 个 [C,H,W] 拼接为 [N,C,H,W] 连续内存
  - 主线程按拓扑序逐层调用算子 `forward(batch_input, batch_size, num_threads)`
  - 算子内部通过库内 `thread::thread_pool` 做通道级切片 GEMM（Intra-op 并行）
- 🎯 **设计原则**：接口不变（`network_base::train()`/`predict_batch()` 签名保持）、最小侵入（仅修改 `yolov8_network`）、库内 API 优先
- ✅ `test_yolov8.cpp` 编译通过；网络构建正常（23层/922万参数/Batch=16）；线程池初始化正常（32核心线程）
- 📐 架构设计文档：`docs/compose/plans/2026-07-21-thread-architecture-refactor.md`

### [2026-07-20] - 关键修复：AI模块bias Broadcasting错误
- 🐛 **严重Bug修复**：修复 `add_bias_to_matrix` 函数中的bias Broadcasting错误
  - 错误实现：`matrix[i*ldc+j] += bias[j]`（导致heap-buffer-overflow）
  - 正确实现：`matrix[i*ldc+j] += bias[i]`（正确的Broadcasting语义）
- ✅ 通过AddressSanitizer验证，解决程序崩溃问题
- 🔧 相关修复：col_buffer预分配、im2col索引统一、日志优化

详细变更见 [CHANGELOG.md](CHANGELOG.md)

## 快速开始

```bash
# 克隆仓库
git clone <repository-url>
cd My_lib

# 方式一：使用 CMake Preset（推荐）
cmake --preset x64-debug
cmake --build --preset x64-debug

# 方式二：手动配置（有vcpkg时自动使用vcpkg）
cmake -B build -S . -DCMAKE_TOOLCHAIN_FILE=<vcpkg_root>/scripts/buildsystems/vcpkg.cmake
#如cmake -B build -S . E:/Environment/c++/vcpkg/scripts/buildsystems/vcpkg.cmake
cmake --build build

# 方式三：无vcpkg，仅使用系统路径
cmake -B build -S .
cmake --build build
```

## 构建要求

- **编译器**: MSVC 14.44+ / GCC 11+ / Clang 14+
- **CMake**: 3.20 或更高版本
- **C++ 标准**: C++20
- **包管理器**: vcpkg（可选，不传入工具链文件则跳过vcpkg）
- **Python 虚拟环境（YOLOv8 pt 验证工具链）**: `../../python/.venv-12`（Python 3.12.7，uv 创建，阿里云镜像源安装 torch 2.12.0+cu132 + ultralytics 8.4.127），供 `../../python/` 下的 pt 解析/验证/推理工具使用

### Linux 系统依赖

在 Ubuntu/Debian 上构建前，需安装以下系统开发库：

```bash
# 基础构建工具
sudo apt-get install -y build-essential cmake pkg-config

# OpenGL / GLEW / GLFW 依赖
sudo apt-get install -y libgl-dev libglx-dev libegl-dev libgles-dev libglu1-mesa-dev

# X11 开发库（SDL2、GLFW、OpenCV GTK 后端需要）
sudo apt-get install -y libx11-dev libxext-dev libxrandr-dev libxcursor-dev \
    libxi-dev libxinerama-dev libxft-dev libxtst-dev

# Wayland 开发库（SDL2/GLFW Wayland 后端需要）
sudo apt-get install -y libwayland-dev libxkbcommon-dev

# GTK3 开发库（OpenCV highgui 后端需要）
sudo apt-get install -y libgtk-3-dev

# 构建工具（vcpkg 依赖的 autotools）
sudo apt-get install -y autoconf autoconf-archive automake libtool

# Python venv（vcpkg 构建 libsystemd 需要）
sudo apt-get install -y python3-venv python3-dev
```

或使用一键安装命令：

```bash
sudo apt-get install -y build-essential cmake pkg-config \
    libgl-dev libglx-dev libegl-dev libgles-dev libglu1-mesa-dev \
    libx11-dev libxext-dev libxrandr-dev libxcursor-dev \
    libxi-dev libxinerama-dev libxft-dev libxtst-dev \
    libwayland-dev libxkbcommon-dev \
    libgtk-3-dev \
    autoconf autoconf-archive automake libtool \
    python3-venv python3-dev
```

### Linux 构建命令

```bash
# 设置代理（如需要）
export HTTP_PROXY="http://127.0.0.1:26561"
export HTTPS_PROXY="http://127.0.0.1:26561"

# 配置（清单模式 + 测试 + 示例）
cmake -B build-linux -G "Unix Makefiles" \
    -DCMAKE_TOOLCHAIN_FILE=~/git/vcpkg/scripts/buildsystems/vcpkg.cmake \
    -DVCPKG_INSTALLED_DIR=/tmp/mylib-vcpkg-installed \
    -DMYLIB_VCPKG_MANIFEST_MODE=ON \
    -DMYLIB_BUILD_TESTS=ON \
    -DMYLIB_BUILD_EXAMPLES=ON \
    -DCMAKE_BUILD_TYPE=Debug

# 编译
cmake --build build-linux -j$(nproc)
```

> **注意**：项目路径包含中文字符时，需设置 `-DVCPKG_INSTALLED_DIR` 指向纯 ASCII 路径，避免 meson (Python) 编码错误。

## CMake 构建配置

### vcpkg 集成

项目支持 vcpkg 包管理器的**全局模式**和**清单模式**自动回退：

| 模式 | 触发条件 | 行为 |
|------|----------|------|
| 全局模式 | 默认 | 在 vcpkg `installed/` 中查找已安装的包 |
| 清单模式 | 全局模式找不到依赖时自动触发 | 从 `vcpkg.json` 自动安装缺失包 |
| 无 vcpkg | 未传入 `CMAKE_TOOLCHAIN_FILE` 或 `MYLIB_VCPKG_ROOT` | 直接使用系统路径查找 |

### 依赖查找优先级

```
1. vcpkg 全局安装包 → 2. vcpkg 清单模式 → 3. 系统路径 → 4. 用户自定义变量
```

无 vcpkg 时跳过 1-2，直接使用 3-4。

### CMake Presets

```bash
# 标准构建（自动回退）
cmake --preset x64-debug

# 强制清单模式
cmake --preset x64-debug-manifest
```

| Preset | 说明 |
|--------|------|
| `x64-debug` | x64 Debug，vcpkg 自动回退 |
| `x64-release` | x64 Release，vcpkg 自动回退 |
| `x64-debug-manifest` | x64 Debug，强制 vcpkg 清单模式 |
| `x64-release-manifest` | x64 Release，强制 vcpkg 清单模式 |

### 关键 CMake 变量

| 变量 | 默认值 | 说明 |
|------|--------|------|
| `CMAKE_TOOLCHAIN_FILE` | （空） | vcpkg 工具链文件路径，未设置则跳过 vcpkg |
| `MYLIB_VCPKG_ROOT` | （空） | vcpkg 根目录，自动构建工具链路径 |
| `MYLIB_VCPKG_MANIFEST_MODE` | `AUTO` | vcpkg 清单模式：`AUTO`/`ON`/`OFF` |
| `MYLIB_BUILD_EXAMPLES` | `ON` | 是否构建示例程序 |
| `MYLIB_BUILD_TESTS` | `OFF` | 是否构建测试 |
| `MYLIB_ENABLE_ASAN` | `OFF` | Debug 模式下启用 AddressSanitizer（内存越界检测） |

### 构建目标

通过 umbrella target `mylib` 可一次性构建所有模块：

| 目标 | 说明 | 库类型 |
|------|------|--------|
| `mylib` | 总入口，链接所有子模块 | INTERFACE |
| `mylib_debug` | 调试工具集 | STATIC |
| `mylib_message` | 日志系统 | STATIC |
| `mylib_id` | UID 生成 | HEADER_ONLY |
| `mylib_config` | 配置管理 | STATIC |
| `mylib_file` | 文件操作 | STATIC |
| `mylib_argparse` | 命令行解析 | HEADER_ONLY |
| `mylib_parser` | 文本解析统一模块 | STATIC |
| `mylib_runtime` | 运行时基础设施（线程池 + 内存池） | STATIC |
| `mylib_runtime_memory` | 内存池子模块 | STATIC |
| `mylib_network` | 网络通信 | STATIC |
| `mylib_communication` | IPC/Python/aria2/FFmpeg/Whisper/Docker | STATIC |
| `mylib_adb` | ADB 设备管理 | STATIC |
| `mylib_AI` | LLM 客户端 | STATIC |
| `mylib_ai_network` | 神经网络框架 | STATIC |
| `mylib_ai_network_gpu` | AI GPU 后端 | STATIC |
| `mylib_CV_frame` | 计算机视觉 | STATIC |
| `mylib_cv_frame_gpu` | CV GPU 加速 | STATIC |
| `mylib_rhi` | 渲染硬件接口 | STATIC |
| `mylib_rhi_dx12` | DX12 后端 | STATIC |
| `mylib_rhi_opengl` | OpenGL 后端 | STATIC |
| `mylib_UI` | 窗口 UI 核心 | STATIC |
| `mylib_ui_sdl2` | SDL2 UI 适配 | STATIC |
| `mylib_ui_rhi` | RHI UI 适配 | STATIC |
| `mylib_ui_core` | UI 控件体系 | STATIC |
| `mylib_module_loader` | 动态模块加载 | STATIC |
| `mylib_python` | Python 集成 | STATIC |
| `mylib_aria2` | aria2 下载 | STATIC |
| `mylib_ffmpeg` | FFmpeg 处理 | STATIC |
| `mylib_whisper` | Whisper 语音识别 | STATIC |
| `mylib_docker` | Docker IPC：命令透传与容器/镜像/网络封装 | STATIC |

## 示例程序

利用本库核心功能完成一个完整且独立的工具应用，用于全面验证并直观展示库的各项功能特性、使用方法及性能表现。

| 示例 | 说明 | 路径 |
|------|------|------|
| [docker-helper](examples/docker-helper/README.md) | Docker 容器管理平台：前后端分离架构，HTTP 服务托管 Web 管理界面。Docker IPC 方向——为所有需维护 Docker 环境的开发者提供开箱即用的容器管理方案 | `examples/docker-helper/` |
| [ai_cli](examples/ai_cli/README.md) | **重新开题** — AI 统一命令行工具（准备重启） | `examples/ai_cli/` |
| [my-cloud](examples/my-cloud/README.md) | **已搁置** — 私有云系统客户端/服务器示例 | `examples/my-cloud/` |

## 模块列表

### 基础模块

| 模块 | 说明 | 库类型 | 文档 |
|------|------|--------|------|
| [message](include/message/README.md) | 日志系统：异步归档、控制台操作、ANSI 颜色、进度条、桌面通知、TensorBoard Logger、{} 格式化输入、scanf 风格类型限定输入、Node 子系统（发布/订阅、RPC 服务、组播发现，自实现网络库替代 httplib） | STATIC | [docs](docs/message/) |
| [id](include/id/README.md) | 唯一标识符（UID）生成与管理，线程安全 | HEADER_ONLY | — |

### 核心模块

| 模块 | 说明 | 库类型 | 文档 |
|------|------|--------|------|
| [config](include/config/README.md) | JSON 配置管理：单例模式、嵌套键查询、线程安全读写锁 | STATIC | — |
| [parser](include/parser/README.md) | 文本解析统一模块：HTML 解析/DOM 树/序列化、JS 桥接（QuickJS 条件编译）、命令行参数、JSON（预留）、通用文本流 | STATIC | [docs](docs/development/parser/) |
| [file](include/file/README.md) | 跨平台文件/路径操作，多编码读取（GBK/UTF-8/UTF-16）、目录遍历、文件搜索 | STATIC | — |
| [runtime](include/runtime/) | 运行时基础设施：线程池（动态扩展、任务令牌）+ 内存池（预算控制、BufferPool、Arena、TypedPool） | STATIC | [docs](docs/开发手册/runtime/) |
| [module_loader](include/module_loader/README.md) | 动态模块加载、依赖拓扑排序、循环检测、生命周期管理 | STATIC | — |
| [version](include/version.hpp) | 版本号定义 | HEADER_ONLY | — |
| [mylib_modules](include/mylib_modules.h) | 模块列表枚举 | HEADER_ONLY | — |

> **注意**：`thread` 模块已迁移到 `runtime` 模块。原 `#include "thread/pool.hpp"` 通过转发头文件保持向后兼容。

### 通信模块

| 模块 | 说明 | 库类型 | 文档 |
|------|------|--------|------|
| [network](include/network/README.md) | 跨平台 TCP/UDP/HTTP 网络通信，RAII、异步回调、路由匹配、组播发现、HTTP API（客户端/服务器/解析器） | STATIC | [docs](docs/开发手册/network/) |
| [communication](include/communication/README.md) | 进程间通信（IPC）：Python 集成（venv/uv）、aria2 下载（RPC）、FFmpeg 视频音频处理、Whisper 语音识别 | STATIC | — |

### 工具模块

| 模块 | 说明 | 库类型 | 文档 |
|------|------|--------|------|
| [argparse](include/argparse/README.md) | 轻量级命令行参数解析器，类 Python argparse API | HEADER_ONLY | — |
| [adb](include/adb/README.md) | ADB Android 设备管理与屏幕截图（依赖 OpenCV） | STATIC | — |

### AI 模块

| 模块 | 说明 | 库类型 | 文档 |
|------|------|--------|------|
| [AI/client](include/AI/client/README.md) | 统一 LLM 客户端：OpenAI / Anthropic / Ollama / MiMo / LM Studio，流式输出、工具调用、深度思考、SSE 解析器（4 格式自动识别）、LRU+TTL+磁盘持久化缓存、多后端并发池 | STATIC | [docs](docs/ai/client/) |
| [AI/network](include/AI/network/README.md) | 神经网络框架：训练/推理、GPU 加速（7 种 backward 着色器）、YOLOv8 兼容层、GGUF 解析、强化学习 | STATIC | [docs](docs/ai/network/) |
| [AI/tts](include/AI/tts/tts_interface.h) | 语音合成接口 | HEADER_ONLY | — |
| [audio](include/audio/README.md) | 工厂模式音频系统：SDL2 后端，多轨道混音，支持 OGG/MP3/FLAC | STATIC | — |

### 计算机视觉模块

| 模块 | 说明 | 库类型 | 文档 |
|------|------|--------|------|
| [CV_frame](include/CV_frame/README.md) | 计算机视觉框架：相机采集、YOLO 检测、GPU 加速、图像哈希（aHash/dHash/pHash/颜色直方图）、屏幕截图、帧插值、图像缩放 | STATIC | — |

### 图形渲染模块

| 模块 | 说明 | 库类型 | 文档 |
|------|------|--------|------|
| [rhi](include/rhi/README.md) | 渲染硬件接口抽象层：OpenGL 4.6 / DirectX 12、PBR 材质、场景图、后处理、WebUI（HTTP/WebSocket服务器、WebGL 2.0命令翻译、资源管理）、调试工具、资产加载、字形图集（glyph_atlas）、SDF 圆角矩形/文本渲染、字体 fallback 链 | STATIC | — |

### 用户界面模块

| 模块 | 说明 | 库类型 | 文档 |
|------|------|--------|------|
| [UI/Window](include/UI/Window/README.md) | 窗口 UI：23+ 控件、Fluent/Material 主题、SDL2/OpenGL/DX12 后端、多窗口系统、侧边栏、拉伸布局引擎、动画引擎（easing/tween/animation_manager）、console_output 控件（ANSI 色/环形缓冲）、TreeView 控件、Markdown 渲染器、Dock 停靠系统、HTML 文本化布局保存/加载器 | STATIC | [docs](docs/ui/window_ui/) |
| [UI/Terminal](include/UI/Terminal/README.md) | 终端 UI：Canvas 双缓冲差异渲染（逐格 diff + 单次写入 + 无变化零 I/O）+ 屏幕归属协调（多画布叠加处理）、UTF-8/CJK 支持、交互控件（TextInput/Spinner/ListView/TreeView/InteractiveMenu）、OpenCode 主题 | HEADER_ONLY | — |

## 统一错误处理

项目使用 `mylib::result<T, E>` 作为统一错误处理类型，逐步替换 `bool` 返回、异常抛出与自定义 result 结构。

### 已迁移模块

| 模块 | 领域错误类型 | 模块级 result 别名 |
|------|--------------|-------------------|
| [config](include/config/config_error.hpp) | `config::error` | `config_result<T>` |
| [network/platform](include/network/platform_error.hpp) | `network::platform_error` | `platform_result<T>` |
| [AI/network](include/AI/network/core/error.h) | `AI::network::network_error` | `AI::network::result<T>` |
| [AI/client](include/AI/client/client_error.h) | `AI::llm::client_error` | `client_result<T>` |
| [communication](include/communication/communication_error.hpp) | `comm::communication_error` | `comm_result<T>` |

### 使用约定

- 模块在自己的命名空间内定义错误枚举 `E`
- 在同命名空间内重载 `std::string error_message(E)`，供 ADL 自动解析
- 提供 `to_mylib_error(E)` 映射到项目级 `mylib::error_code`
- 状态查询、缓存命中等语义合理的场景保留 `bool` 返回，保持向后兼容

### 示例

```cpp
#include "config/config_error.hpp"
#include "config/config.hpp"

auto result = config::ConfigManager::get_instance().load("res/config.json");
if (result.ok()) {
    // 成功
} else {
    // result.error_string() 通过 ADL 返回中文错误描述
    std::cerr << result.error_string() << "\n";
}
```

## 外部依赖

### 核心依赖

| 依赖 | 用途 | 版本要求 |
|------|------|----------|
| fmt | 格式化输出 | 10.0+ |
| nlohmann-json | JSON 解析 | 3.11+ |
| cpp-httplib | HTTP 客户端/服务器 | 0.14+ |
| OpenSSL | HTTPS 支持 | 3.0+ |

### 图形与渲染依赖

| 依赖 | 用途 | 模块 |
|------|------|------|
| OpenGL | 图形渲染后端 | rhi/opengl |
| GLEW | OpenGL 扩展加载 | rhi/opengl |
| GLFW | 窗口管理（GLFW 后端） | rhi/glfw |
| GLM | 数学库 | rhi, UI |
| DirectX Headers | DX12 渲染后端 | rhi/directx12 (Windows) |
| OpenCL | GPU 计算 | CV_frame/gpu |

### UI 与媒体依赖

| 依赖 | 用途 | 模块 |
|------|------|------|
| SDL2 | 窗口管理、渲染 | UI/Window, rhi/sdl2 |
| SDL2_image | 图像加载 | UI/Window |
| SDL2_ttf | 字体渲染 | UI/Window |
| SDL2_mixer | 音频播放（OGG/MP3/FLAC） | audio |

### AI 与视觉依赖

| 依赖 | 用途 | 模块 |
|------|------|------|
| OpenCV | 图像处理 | CV_frame, adb |
| whisper.cpp | 语音识别 | communication/whisper |

## 项目结构

> 以下目录树基于当前仓库实际结构生成，已排除隐藏文件、只读文件及构建输出目录（`build/`、`build-linux/`）。第三方运行时与资源目录仅展示顶层，具体内容见源码。

```
My_lib/
├── cmake/                          # CMake 模块与构建工具函数
│   ├── DependencyManager.cmake
│   ├── InstallRules.cmake
│   ├── Logging.cmake
│   ├── ModuleHelpers.cmake
│   ├── MylibUtils.cmake
│   ├── Platform.cmake
│   ├── Variables.cmake
│   └── mylib-config.cmake.in
├── docs/                           # 项目文档与开发手册
│   ├── 开发手册/
│   │   ├── ai/                     # AI 模块手册（client / network）
│   │   ├── debug/
│   │   ├── message/
│   │   ├── network/
│   │   ├── parser/
│   │   ├── thread/
│   │   └── ui/                     # Window UI 开发手册
│   ├── ai_module_dev_log.md
│   ├── communication_whisper_design.md
│   ├── debug_dev_log.md
│   ├── docker_ipc_design.md
│   ├── message_node_design.md
│   ├── network_module_dev_log.md
│   ├── rhi_dev_log.md
│   ├── vcpkg-linux-setup.md
│   ├── window_ui_dev_log.md
│   └── 项目开发统合文档.md
├── examples/                       # 示例程序
│   ├── ai_cli/                     # AI 命令行示例（重新开题）
│   │   ├── commands/
│   │   ├── bench_mode.h
│   │   ├── chat_mode.h
│   │   ├── gpu_mode.h
│   │   ├── main.cpp
│   │   ├── README.md
│   │   ├── train_mode.h
│   │   ├── ui_mode.h
│   │   └── yolov8_mode.h
│   ├── docker-helper/              # Docker 容器管理平台示例
│   │   ├── core/
│   │   ├── res/
│   │   ├── web/
│   │   ├── CMakeLists.txt
│   │   ├── main.cpp
│   │   └── README.md
│   ├── my-cloud/                   # 私有云系统示例（已搁置）
│   │   ├── include/
│   │   ├── src/
│   │   ├── CMakeLists.txt
│   │   └── README.md
│   ├── CMakeLists.txt
│   └── demo_terminal_ui.cpp
├── include/                        # 头文件（混合库：header-only + 编译单元声明）
│   ├── adb/                        # ADB 设备管理
│   ├── AI/
│   │   ├── client/                 # LLM 统一客户端
│   │   ├── network/                # 神经网络框架
│   │   │   ├── api/                # 训练/推理/数据加载 API
│   │   │   ├── Compatible/         # YOLOv8 / GGUF / GPU 兼容层
│   │   │   ├── core/               # 张量、激活、损失、优化器
│   │   │   ├── gpu/                # 计算着色器
│   │   │   ├── layers/             # 网络层实现
│   │   │   ├── models/             # 网络模型
│   │   │   └── rl/                 # 强化学习
│   │   ├── tts/                    # 语音合成接口
│   │   └── README.md
│   ├── audio/                      # 音频系统（SDL2 后端、多轨道混音）
│   ├── communication/              # 进程间通信与外部工具集成
│   │   ├── aria2/                  # aria2 下载 RPC
│   │   ├── docker/                 # Docker IPC
│   │   ├── ffmpeg/                 # FFmpeg 音视频处理
│   │   ├── python/                 # Python 集成（venv/uv）
│   │   ├── whisper/                # Whisper 语音识别
│   │   └── README.md
│   ├── config/                     # JSON 配置管理
│   ├── CV_frame/                   # 计算机视觉框架
│   │   ├── camera/                 # 相机采集
│   │   ├── concepts/               # 图像概念与适配器
│   │   ├── gpu/                    # GPU 后端
│   │   ├── image_hash/             # 图像哈希库
│   │   ├── interpolation/          # 帧插值
│   │   ├── stb_image_frame/        # 图像加载
│   │   └── yolo/                   # YOLO 检测
│   ├── debug/                      # 调试工具集与测试框架
│   │   └── test/                   # debug::test 单元测试框架
│   ├── file/                       # 跨平台文件/路径操作
│   ├── id/                         # 唯一标识符生成
│   ├── message/                    # 日志/通知/进度条/Node 子系统
│   │   ├── api/
│   │   ├── core/
│   │   ├── fmt/
│   │   └── node/
│   ├── module_loader/              # 动态模块加载
│   ├── mylib/                      # 项目级公共类型
│   │   └── result.hpp              # 统一错误处理 result<T, E>
│   ├── network/                    # TCP/UDP/HTTP 网络通信
│   │   ├── api/                    # HTTP 客户端/服务器高层 API
│   │   └── core/                   # 协议解析、连接、组播发现
│   ├── parser/                     # 文本解析统一模块
│   │   ├── argparse/               # 命令行参数解析
│   │   ├── core/                   # 通用文本流
│   │   ├── html/                   # HTML 解析/DOM/序列化/JS 桥接
│   │   └── json/                   # JSON 解析
│   ├── rhi/                        # 渲染硬件接口
│   │   ├── asset/                  # 资产加载
│   │   ├── debug/                  # 调试与性能分析
│   │   ├── directx12/              # DX12 后端
│   │   ├── glfw/                   # GLFW 窗口后端
│   │   ├── material/               # 材质系统
│   │   ├── opengl/                 # OpenGL 后端
│   │   ├── postprocess/            # 后处理特效
│   │   ├── scene/                  # 场景图
│   │   ├── sdl2/                   # SDL2 窗口后端
│   │   ├── utils/
│   │   ├── webui/                  # WebUI 后端（HTTP/WebSocket/WebGL）
│   │   └── window/                 # 窗口抽象
│   ├── thread/                     # 高性能线程池（已迁移到 runtime，转发头文件）
│   ├── runtime/                    # 运行时基础设施（线程池 + 内存池）
│   │   ├── memory/                 # 内存池子模块
│   │   ├── thread_pool.hpp         # 线程池（新位置）
│   │   ├── task_token.hpp          # 任务令牌
│   │   ├── runtime.hpp             # 统一入口
│   │   └── runtime_config.hpp      # 配置结构
│   ├── UI/
│   │   ├── Terminal/               # 终端 UI
│   │   └── Window/                 # 窗口 UI
│   │       ├── adapter/            # 窗口适配器（SDL2/OpenGL/DX12/RHI）
│   │       ├── backend/            # 渲染后端（SDL2/RHI）
│   │       ├── control/            # 控件体系与 Mixin 组合
│   │       │   ├── mixin/          # 6 个职责 Mixin 模块
│   │       │   └── model/          # 内置控件实现
│   │       ├── core/               # 窗口核心抽象
│   │       ├── html/               # HTML 文本化布局保存/加载
│   │       └── utils/
│   ├── config.hpp
│   ├── mylib_modules.h
│   ├── stb_image.h
│   ├── stb_truetype.h
│   └── version.hpp
├── res/                            # 资源文件与第三方二进制
│   ├── bin/
│   │   ├── ADB/                    # ADB 工具链（内容省略）
│   │   ├── Ariac/                  # aria2c 可执行文件（内容省略）
│   │   ├── FFMPEG/                 # FFmpeg 可执行文件（内容省略）
│   │   └── whisper-runtime/        # Whisper Python 运行时（内容省略）
│   ├── dataset/                    # 数据集
│   ├── models/                     # 模型文件
│   ├── apple_1.jpg
│   ├── config.json
│   ├── llm_config.json
│   ├── output.jpg
│   └── README.txt
├── src/                            # 源文件实现
│   ├── adb/
│   ├── AI/
│   ├── ai_network/
│   ├── ai_network_gpu/
│   ├── argparse/
│   ├── communication/
│   ├── config/
│   ├── CV_frame/
│   ├── cv_frame_gpu/
│   ├── debug/
│   ├── file/
│   ├── id/
│   ├── message/
│   ├── module_loader/
│   ├── network/
│   ├── parser/
│   ├── rhi/
│   ├── rhi_dx12/
│   ├── rhi_opengl/
│   ├── thread/
│   ├── UI/
│   ├── ui_core/
│   ├── ui_rhi/
│   ├── ui_sdl2/
│   └── CMakeLists.txt
├── tests/                          # 单元/集成测试（debug::test 框架，按模块分目录）
│   ├── ai/                         # AI 网络/GPU/卷积/YOLOv8/训练/DAG 测试
│   ├── message/                    # 消息系统测试
│   ├── runtime/                    # 运行时/线程池/内存池测试
│   ├── network/                    # 网络库测试
│   ├── communication/              # 通信模块测试
│   ├── parser/                     # 解析器测试
│   ├── ui/                         # UI 模块测试
│   ├── rhi/                        # RHI 渲染后端/WebUI 测试
│   ├── cv/                         # 计算机视觉测试
│   ├── mycloud/                    # my-cloud 私有云系统测试
│   ├── core/                       # 基础模块测试（config/argparse/id/file）
│   ├── misc/                       # 独立测试
│   ├── release/                    # 可执行程序输出目录（按模块分子目录）
│   └── CMakeLists.txt
├── .gitignore
├── CHANGELOG.md
├── CMakeLists.txt
├── CMakePresets.json
├── CONTEXT.md
├── README.md
├── publish.bat
├── vcpkg-configuration.json
├── vcpkg-proxy-env.bat
├── vcpkg-proxy-env.sh
└── vcpkg.json
```

> 各模块的详细文件列表与 API 说明见对应模块目录下的 `README.md`。

## 示例程序

### ai-cli — AI 统一命令行工具

> **状态：重新开题**
>
> 因外部开发交付压力，内部工具 docker-helper 开发进程延期，ai-cli 项目重新启动。
> 现有代码已清空，保留目录结构，待新设计明确后重新实现。

### my-cloud — 私有云存储系统

> **状态：已搁置**
> 搁置原因：对应功能（私有云存储客户端/服务器、REST API、WebUI 文件管理）尚未完善，Window UI 与 RHI WebUI 后端仍在演进，示例难以保证稳定运行。
> 重新评估条件：待 RHI WebUI 协议层与 Window UI 控件体系稳定、端到端文件上传/下载/预览流程验证通过后再行恢复。

**my-cloud** 是私有云存储示例程序，提供文件管理、共享和预览功能。采用分离架构，包含桌面客户端（Window UI）和服务器（WebUI + REST API）。

**功能：**
- 文件上传、下载、删除、移动
- 文件夹创建和导航
- 仿百度网盘 Web 界面
- 自定义 JSON 持久化数据库
- 文件类型筛选

**快速开始：**
```bash
# 构建
cmake --build --preset x64-debug --target my-cloud my-cloud-server

# 启动服务器
./build/examples/my-cloud/Debug/my-cloud-server.exe --port 8080

# 浏览器访问 WebUI
# http://localhost:8080
```

**详细文档：** [my-cloud 示例程序文档](examples/my-cloud/README.md)

### docker-helper — Docker 容器管理平台

> **定位：** Docker IPC 方向的主力验证示例
>
> **背景：** 项目中所有参与开发的开发者都需要维护 Docker 环境，现有 Docker 管理程序因网络问题难以部署。因此使用本库编译示例程序，提供开箱即用的容器管理方案。

**当前阶段：** 因外部开发交付压力，开发进程延期。已完成后端 API（14 个端点）与 Web 管理界面的基础架构，侧边栏导航等前端交互问题有待后续排查修复。

**未来规划：** 守护进程继续使用 Web 界面，供内网不同计算机远程访问；前端的桌面端考虑引入当前主线之一的 Window UI 框架做验证与示例，提供本地原生操作体验。Web 与 Window UI 互补共存。

**核心功能：**
- 前后端分离架构（server / frontend 双模式）
- HTTP 服务托管 Web 管理界面
- RESTful API 驱动（14 个 API 端点）
- Docker IPC 客户端封装（`docker_ipc::docker_client`）
- 线程安全的内存日志环（1000 条上限）
- 跨平台：Linux 完整实现，Windows 空 API 桩

**快速开始：**
```bash
# 构建
cmake --build build --target docker-helper

# 启动后端守护进程
./build/examples/docker-helper.exe server --port 8080

# 浏览器访问
# http://127.0.0.1:8080/docker-web

# 前端模式（自动拉起后端）
./build/examples/docker-helper.exe
```

**详细文档：** [docker-helper 示例程序文档](examples/docker-helper/README.md)

### 测试程序（按模块分目录组织在 `tests/` 下）

原 `examples/` 中的 51 个测试程序已统一迁移到 `tests/` 目录，并按功能模块分子目录存放（`tests/ai`、`tests/message`、`tests/runtime`、`tests/ui`、`tests/rhi` 等），`examples/` 仅保留真正的示例程序。每个模块子目录均有独立 `CMakeLists.txt`，顶层 `tests/CMakeLists.txt` 统一挂载并注册到 CTest。

启用测试构建：

```bash
# 配置并启用测试
cmake -B build -S . -DMYLIB_BUILD_TESTS=ON

# 一键编译 AI 模块全部测试（test_ai 聚合目标）
cmake --build build --config Debug --target test_ai

# 按测试名称选择性编译单个测试
cmake --build build --config Debug --target test_yolov8

# 运行全部测试
ctest -C Debug --test-dir build --output-on-failure
```

测试可执行程序统一输出至 `tests/release/<模块名>/`（如 `tests/release/ai/test_yolov8.exe`）。

主要测试程序：

| 文件 | 用途 |
|------|------|
| `tests/ai/test_yolov8.cpp` | YOLOv8 GPU 训练完整测试 |
| `tests/ai/test_yolov8_variant.cpp` | YOLOv8 yaml scales 变体加载与构建 |
| `tests/ai/test_model_save.cpp` | 模型保存格式（.pt/.json）测试 |
| `tests/ai/test_ai_network.cpp` | AI 网络兼容层测试 |
| `tests/ai/test_gpu_backward.cpp` | GPU 反向传播正确性测试 |
| `tests/ai/test_gl_layer_consistency.cpp` | GL vs CPU 逐层一致性对拍 |
| `tests/cv/test_CV_frame.cpp` | CV 主模块测试 |
| `tests/cv/test_cv_frame_gpu.cpp` | CV GPU 后端测试 |
| `tests/cv/test_image_hash.cpp` | 图像哈希算法测试（8 组） |
| `tests/rhi/test_rhi.cpp` | RHI 核心测试 |
| `tests/rhi/test_rhi_opengl.cpp` | OpenGL 后端测试 |
| `tests/rhi/test_rhi_dx12.cpp` | DX12 后端测试 |
| `tests/ui/test_terminal_ui.cpp` | 终端 UI 单元测试（40 项） |
| `tests/ui/test_window_ui.cpp` | 窗口 UI 单元测试（91 项） |
| `tests/runtime/test_thread.cpp` | 线程池测试 |
| `tests/core/test_config.cpp` | 配置管理测试 |
| `tests/core/test_file.cpp` | 文件操作测试 |
| `tests/core/test_id.cpp` | UID 测试 |
| `tests/message/test_message.cpp` | 消息系统测试 |
| `tests/message/test_message_comprehensive.cpp` | 消息系统综合测试 |
| `tests/message/test_message_fmt.cpp` | 消息格式化测试 |
| `tests/message/test_message_node.cpp` | 消息节点测试（14 项） |
| `tests/network/test_network.cpp` | 网络通信测试 |
| `tests/network/test_network_api.cpp` | 网络 HTTP API 测试 |
| `tests/ai/test_network_minimal.cpp` | 网络最小化测试 |
| `tests/network/test_httplib_direct.cpp` | HTTP 客户端直连测试 |
| `tests/communication/test_communication.cpp` | IPC 通信测试 |
| `tests/communication/test_python.cpp` | Python 集成测试 |
| `tests/communication/test_aria2.cpp` | aria2 下载测试 |
| `tests/communication/test_ffmpeg.cpp` | FFmpeg 处理测试 |
| `tests/communication/test_ffmpeg_error.cpp` | FFmpeg 错误处理测试 |
| `tests/communication/test_adb.cpp` | ADB 设备测试 |
| `tests/communication/test_whisper.cpp` | Whisper 语音识别测试 |
| `tests/misc/test_simple.cpp` | 简单功能测试 |
| `tests/ai/test_train_debug.cpp` | 训练调试测试 |
| `examples/demo_terminal_ui.cpp` | 终端 UI 可视化演示（示例程序） |

## 最近更新

**最新版本**: 1.13.12 (2026-08-20)

| 日期 | 更新内容 |
|------|----------|
| 2026-08-20 | **GL 加速链优化收官（T13-T16 + P0 修复）** — 真 GEMM（im2col+tile shader + 16M 统一分块）、RHI Buffer 池 + Descriptor 池 + 绑定缓存、命令批处理（glFinish 每算子→每批）；修复批处理空批次丢失 recorder 录制状态导致的 GL 训练 loss 恒定（22.30→7.30 收敛）；新增 test_gl_command_batch 隔离测试 |
| 2026-08-19 | **bitmap_manager 滑动窗口平滑 v1.17.0** — pending_intra_avg() 5 次采样均值削减/瞬时恢复，dag_scheduler 同步平滑 |
| 2026-07-18 | **Docker IPC 设计与实现** — 新增 `mylib_docker` 库，实现 Docker 命令构建、传输与执行，Linux 完整实现，Windows 空 API 桩，统一接口；新增命令注入防护与 sudo 危险命令过滤 |
| 2026-07-15 | **DX12 Compute Shader 全零输出根因修复** — `download_buffer_from_gpu` 改从 readback buffer 读取，`set_push_constants` 补齐 4 个值，无 cbuffer 时不传根常量；新增 `test_rhi_dx12.cpp` 集成测试 |
| 2026-07-13 | **DX12 Compute Shader 全零问题诊断** — fence 同步竞争修复、shader 边界保护、GPU 诊断日志系统；问题缩小到命令列表提交/GPU fence 同步执行层 |
| 2026-07-13 | **Window UI HTML 文本化布局保存/加载器** — 新增 `ui::html` 桥接层，panel/container 子控件正确嵌套序列化；修复 `panel` 错误强转 `container*` 导致的加载崩溃 |
| 2026-07-07 | **debug::test 单元测试框架** — 自动注册、断言失败附带调用栈、全局崩溃拦截；51 个测试程序从 `examples/` 迁移到 `tests/` |
| 2026-07-02 | **技术债务清理 v1.6.1** — 统一 `mylib::result<T, E>` 错误处理，解除头文件循环依赖，RHI `shader_loader` Pimpl 化，CMake 变量 `MYLIB_*` 统一 |

更多历史更新见 [CHANGELOG.md](./CHANGELOG.md)。

## 已知冲突与状态待核实项

### DX12 GPU backward 全量回归验证冲突

**冲突表现**：
- 变更记录 [CHANGELOG.md](./CHANGELOG.md) 2026-07-15 条目声称已完成 **DX12 Compute Shader 全零输出根因修复**，修复点包括 `download_buffer_from_gpu` 改从 readback buffer 读取、`set_push_constants` 补齐 4 个值、无 cbuffer 时不传根常量。
- 然而 [CONTEXT.md](./CONTEXT.md)「已知问题」中仍记录 **DX12 compute shader 输出全零**，描述与 07-13 诊断结论一致：即使 shader 直接写常量 `42.0f`，输出仍为 0，问题缩小到命令列表提交/GPU fence 同步执行层。
- 里程碑表将「DX12 Compute Shader 全零诊断」标记为 ✅ 完成，但上下文文档中同一问题仍以「已知问题」形式存在。

**可能原因**：
1. **文档更新滞后**：07-15 修复已合入代码（`include/rhi/directx12/dx12_device.h:466` 已改用 `readback_data()`），但 CONTEXT.md 的「已知问题」未同步移除或标注为「待回归验证」。
2. **修复未覆盖完整路径**：RHI 底层 readback 已修复，但 `compatible_gpu_manager` → `gpu_dispatch_helper` → DX12 调度路径中，仍可能存在描述符绑定顺序、`max_pool2d_same` UAV 数量不匹配、push constants 对齐等残留问题，导致 GPU backward 全量回归未通过。
3. **状态定义不一致**：里程碑表中的「✅ 完成」仅表示「诊断完成/代码修复提交」，不等同于「全量回归验证通过」，造成任务记录与问题清单的语义冲突。

**初步分析结果**：
- 代码层面：`dx12_device::download_buffer_from_gpu` 已按 07-15 记录改用 `readback_data()`，readback 路径本身与 07-13 之前的错误实现不同。
- 测试层面：`tests/rhi/test_rhi_dx12.cpp` 包含 vector_add、grayscale、direct_hlsl、write_constant_only、upload_download_roundtrip 等用例，可直接验证修复是否生效；`tests/ai/test_gpu_backward.cpp` 通过 `compatible_gpu_manager` 运行 DX12 backward 正确性对比，是「全量回归验证」的关键依据。
- 文档层面：README/CONTEXT/CHANGELOG 三者对 DX12 compute shader 状态的描述存在矛盾，需统一口径。当前建议将里程碑状态从「✅ 完成」调整为「🟡 已修复/待全量回归验证」，并在 CONTEXT.md 已知问题中明确标注「待 07-15 修复验证」。

## 技术债务与工程规范

本项目持续进行技术债务清理，保持代码健康和构建效率。

### 统一错误处理

- 统一类型：`mylib::result<T, E>`（定义于 [`include/mylib/result.hpp`](include/mylib/result.hpp)）
- 默认错误码：`mylib::error_code`
- 模块可保留领域错误枚举（如 `AI::network::network_error`、`file::mkdir_error`），通过 `mylib::result<T, 模块错误枚举>` 返回
- 已完成迁移：`file/path.hpp` 的 `mkdir` / `where`
- 待迁移模块：`network/platform`、`config`、`ai_network`、`AI/client`、`communication` 子模块等（详见 [CHANGELOG.md](./CHANGELOG.md)）

### 头文件依赖规范

- 优先使用前置声明替代 `#include`
- 大型类/管理器使用 Pimpl 模式隔离实现细节
- 禁止头文件循环依赖
- 已完成：AI/network `network.h` ↔ `api/api.h`、UI/Window `control.h` ↔ `control/model.h`、RHI `shader_loader` Pimpl 化

### CMake 变量命名

- 统一使用 `MYLIB_*` 前缀
- 当前主构建已无 `MY_*` 混用

### 旧代码归档

- 废弃代码通过 Git tag 归档，不再保留于主分支工作树
- 归档标签：`archive/old-backups-2026-07-02`

## 开发文档

### 项目管理

| 文档 | 说明 |
|------|------|
| [项目上下文](./CONTEXT.md) | 项目状态、开发上下文、当前进度 |
| [变更日志](./CHANGELOG.md) | 详细变更记录（按日期倒序） |
| [项目开发统合文档](./docs/项目开发统合文档.md) | 全局开发规划与技术决策 |
| [AI 模块开发记录](./docs/ai_module_dev_log.md) | AI模块开发进度、阻断性问题、重构计划（整合10个离散文件） |

**YOLOv8 pt 外部验证工具**（位于 `../../python/`，非本仓库源码，依赖 `../../python/.venv-12`）：

| 工具 | 说明 |
|------|------|
| [dump_pt_meta.py](../../python/dump_pt_meta.py) | 解析 YOLOV8PT 自定义格式 pt 文件的魔数/元数据/参数数量/文件大小 |
| [verify_yolov8_pt.py](../../python/verify_yolov8_pt.py) | 按 C++ 自身结构重建参数流，逐层切分验证自洽性 + 参数有效性统计 + 与 ultralytics 结构差异报告 |
| [infer_yolov8n.py](../../python/infer_yolov8n.py) | 用官方 YOLOv8n(COCO) 权重对测试图推理并保存可视化 |

### AI — Client 模块 (`docs/ai/client/`)

LLM 客户端框架（OpenAI / Anthropic / Ollama / MiMo / LM Studio）开发者手册。

| 文档 | 内容概要 |
|------|----------|
| [README](docs/ai/client/README.md) | 文档索引、Quick Start、目录结构、构建配置 |
| [01 — 架构与设计](docs/ai/client/01_architecture_and_design.md) | 四层架构、设计模式、SSE 解析器、依赖图 |
| [02 — 生命周期与状态](docs/ai/client/02_lifecycle_and_state.md) | 客户端创建、连接管理、重连策略 |
| [03 — 核心类型](docs/ai/client/03_api_core_types.md) | `llm_config`、`llm_response`、`llm_error`、`capabilities` |
| [04 — Client 与 Factory](docs/ai/client/04_api_client_factory.md) | 注册式工厂、后端创建、池化 |
| [05 — 后端实现](docs/ai/client/05_api_backends.md) | OpenAI / Anthropic / Ollama / MiMo / LM Studio |
| [06 — 基础设施](docs/ai/client/06_api_infrastructure.md) | `llm_http_client`、`llm_sse_parser`、`llm_cache`、`client_pool` |
| [07 — 高级指南](docs/ai/client/07_advanced_guides.md) | 扩展新后端、缓存策略、多后端并发 |
| [08 — 反模式](docs/ai/client/08_anti_patterns.md) | 常见错误用法与最佳实践 |

### AI — Network 模块 (`docs/ai/network/`)

神经网络计算模块（训练、推理、GPU 加速、兼容层、强化学习）开发者手册。

| 文档 | 内容概要 |
|------|----------|
| [README](docs/ai/network/README.md) | 文档索引、Quick Start、目录结构、构建配置 |
| [01 — 架构与设计](docs/ai/network/01_architecture_and_design.md) | 五层架构、CPU/GPU 双后端、`result<T>`、数据流向 |
| [02 — 核心类型](docs/ai/network/02_core_types.md) | `tensor_data`、`result<T>`、量化类型、二进制解析器 |
| [03 — 激活与损失](docs/ai/network/03_activate_and_loss.md) | 激活函数、MSE / CrossEntropy / MAE / Huber |
| [04 — 优化器与调度](docs/ai/network/04_optimizer_and_scheduler.md) | SGD / Adam / AdamW、LR Scheduler、梯度裁剪 |
| [05 — 网络层](docs/ai/network/05_layers.md) | 全连接、卷积、池化、批归一化、Dropout |
| [06 — GPU 加速](docs/ai/network/06_gpu_acceleration.md) | GPU 后端、缓冲区、计算着色器、着色器缓存 |
| [07 — 统一 API](docs/ai/network/07_api_layer.md) | `network` / `trainer` / `inference` / `data_loader` / `metrics` |
| [08 — 兼容层](docs/ai/network/08_compatible_layer.md) | `compatible_base`、YOLOv8 / GGUF、GPU dispatch |
| [09 — 强化学习](docs/ai/network/09_reinforcement_learning.md) | `q_learning_agent` 模块类、Q 表、JSON 持久化 |

### Message 模块 (`docs/message/`)

消息系统（日志、通知、进度条、TensorBoard）开发者手册。

| 文档 | 内容概要 |
|------|----------|
| [README](docs/message/README.md) | 文档索引、Quick Start、目录结构 |
| [01 — 架构与设计](docs/message/01_architecture_and_design.md) | 消息系统架构设计 |
| [02 — 生命周期与状态](docs/message/02_lifecycle_and_state.md) | 生命周期管理 |
| [03 — 核心抽象](docs/message/03_api_core_abstractions.md) | 核心 API 抽象 |
| [04 — 进度条与 TensorBoard](docs/message/04_api_progress_and_tensorboard.md) | 进度条与 TensorBoard Logger |
| [05 — 节点子系统](docs/message/05_api_node_subsystem.md) | 节点子系统 |
| [06 — 集成与最佳实践](docs/message/06_integration_and_best_practices.md) | 集成指南与最佳实践 |

### Runtime 模块 (`docs/开发手册/runtime/`)

运行时基础设施（线程池 + 内存池）开发者手册。

| 文档 | 内容概要 |
|------|----------|
| [README](docs/开发手册/runtime/README.md) | 文档索引、Quick Start、目录结构 |
| [01 — 架构与设计](docs/开发手册/runtime/01_architecture_and_design.md) | 三层架构、模块划分、数据流向 |
| [02 — 内存池 API](docs/开发手册/runtime/02_api_memory.md) | MemoryToken / MemoryAllocator / BufferPool / Arena / TypedPool |
| [03 — 线程池 API](docs/开发手册/runtime/03_api_thread_pool.md) | thread_pool 单例完整接口 |
| [04 — 集成指南](docs/开发手册/runtime/04_integration_guide.md) | 模块依赖、CMake 配置、向后兼容 |

> **注意**：原 `docs/thread/` 文档仍可参考，但推荐使用 `docs/开发手册/runtime/`。

### Debug 模块 (`docs/debug/`)

调试工具集（断言、栈回溯、崩溃安全）开发者手册。

| 文档 | 内容概要 |
|------|----------|
| [README](docs/debug/README.md) | 文档索引、Quick Start、目录结构 |
| [01 — 架构与设计](docs/debug/01_architecture_and_design.md) | 调试工具架构 |
| [02 — API 参考](docs/debug/02_api_reference.md) | 完整 API 参考 |
| [03 — 崩溃安全与 NDEBUG](docs/debug/03_crash_safety_and_ndebug.md) | 崩溃安全机制与 Release 行为 |

### UI — Window 模块 (`docs/ui/window_ui/`)

窗口 UI 框架（SDL2 / RHI 后端、控件体系、主题系统）开发者手册。

| 文档 | 内容概要 |
|------|----------|
| [README](docs/ui/window_ui/README.md) | 文档索引、Quick Start、目录结构、构建配置 |
| [01 — 架构与设计](docs/ui/window_ui/01_architecture_and_design.md) | 窗口适配器架构、核心抽象层、数据流向 |
| [02 — 生命周期与状态](docs/ui/window_ui/02_lifecycle_and_state.md) | 窗口创建、事件循环、资源管理 |
| [03 — 核心抽象](docs/ui/window_ui/03_api_core_abstractions.md) | `ui_renderer`、`ui_context`、`ui_event`、`text_metrics`、`mock_renderer` |
| [04 — 多窗口与控件](docs/ui/window_ui/04_api_multi_window_scene_controls.md) | `window_manager`、`scene`、`control_base`（焦点/遍历）、`control::model` |
| [05 — 内置控件](docs/ui/window_ui/05_api_builtin_controls.md) | 23+ 控件：button、label、text_editor、dropdown、checkbox、sidebar、panel 等 |
| [06 — 主题与后端](docs/ui/window_ui/06_api_theme_adapter_backend.md) | `theme_manager`、`theme_palette`、渲染后端适配 |
| [07 — 高级指南](docs/ui/window_ui/07_advanced_guides.md) | 自定义控件、Mock 渲染器测试、性能优化、i18n |
| [08 — 反模式](docs/ui/window_ui/08_anti_patterns.md) | 常见错误用法与最佳实践 |

### 专题报告与设计文档

| 文档 | 说明 |
|------|------|
| [Window UI 审查报告](docs/window_ui_code_review_2026-06-16.md) | Window UI 代码审查：P0-P3 共 20+ 项问题及修复方案 |
| [Window UI 开发记录](docs/window_ui_dev_log.md) | 整合7个离散文件：审查报告、Phase B崩溃分析、多窗口设计、标题栏依赖、Sidebar/Dock设计、布局引擎、HTML UI Loader |
| [RHI 开发记录](docs/rhi_dev_log.md) | 整合4个离散文件：架构优化（6阶段完成）、渲染层审查、后端整合方案、抽象去后端词汇（9-Step完成） |
| [AI 模块开发记录](docs/ai_module_dev_log.md) | 整合10个离散文件：CLI阻断问题、CLI重构、客户端重构v2、网络重构、API简化、GGUF集成、训练优化、收敛修复 |
| [消息节点设计](docs/message_node_design.md) | 消息节点子系统设计 |

## 开发规范

### 代码规范
- 全中文注释和命名
- 关键逻辑必须添加注释
- 遵循项目现有代码风格

### 文档规范
- 任务完成后立即更新 README
- 记录上下文变更
- 维护 CHANGELOG

### Git 规范
- 任务完成且无错误后自动提交
- 提交信息清晰描述变更

## 项目里程碑

| 阶段 | 状态 | 说明 |
|------|------|------|
| GL 加速链优化（11 任务计划） | ✅ 完成 | T1-T11 全落地：逐层一致性测试基建、BN batch stats、激活导数对齐、SPPF/DETECT 数据流、开销清扫、C2F/SPPF 显存驻留（GL loss 5.80 vs CPU 5.88 1.4%）、真 GEMM+大图保护、Buffer/Descriptor 池、命令批处理；**P0 修复**（批处理空批次丢 recorder，GL loss 22.30→7.30）；回归 43+6 用例全绿 |
| AI 客户端框架 v2 | ✅ 完成 | 5 后端统一 HTTPS、SSE 解析器、LRU 缓存、并发池、注册式工厂 |
| RHI 抽象去后端词汇 | ✅ 完成 | Step 9-10：GPU 后端隔离、字形图集、公有头 GL 泄漏修复 |
| Window UI 审查修复 | ✅ 完成 | P0-P3 共 20+ 项：布局引擎、Sidebar、控件 API 重构、Mock 渲染器 |
| Window UI 动画引擎 | ✅ 完成 | 阶段 C：easing 函数、tween 补间、animation_manager，6 项引导式测试 |
| Window UI 控制台输出 | ✅ 完成 | 阶段 D：console_output 控件、环形缓冲、ANSI 色、精确搜索高亮 |
| Window UI Markdown 优化 | ✅ 完成 | 阶段 E：代码块渲染优化、块展开动画、标题装饰线/阴影/引用块 |
| Window UI 控件动画增强 | ✅ 完成 | 阶段 F：button/checkbox/slider/progress_bar/popup/text_editor 动画 |
| Window UI TreeView 控件 | ✅ 完成 | Sidebar 阶段 3：tree_view 控件、多级节点、键盘导航、搜索过滤 |
| Window UI 测试优化 | ✅ 完成 | 30 项验收测试、导航跳转界面、Sidebar/TreeView 测试 |
| 终端 UI 重构 | ✅ 完成 | 代码量 -53%，Canvas 差异渲染，8 组单元测试 |
| CV 图像哈希子模块 | ✅ 完成 | 4 种哈希算法、二进制持久化、并行搜索、素材库管理 |
| AI CLI 终端 UI 模式 | ✅ 完成 | 交互式主菜单 + 参数表单，方向键导航 |
| YOLOv8 功能完善 | ✅ 完成 | 真实数据集训练、推理接口、GPU 后端 |
| RHI 文本渲染增强 | ✅ 完成 | text_metrics wrap_text/align_x、字体 fallback 链、SDF 圆角矩形 + 文本渲染 |
| GPU 反向传播完整实现 | ✅ 完成 | 7 种 backward 着色器、dispatch 调用、CPU/GPU 基准测试、编译修复 |
| GPU 后端链接修复 | ✅ 完成 | AI_GPU_ENABLED 宏、RHI OpenGL 链接、BOM 修复 |
| RHI 描述符集修复 | ✅ 完成 | gpu_dispatch.h create_and_bind_descriptor_set，GPU dispatch 不再回退 CPU |
| RHI WebUI 后端重写 | ✅ 完成 | 分层架构(core/protocol/bridge/resources)、网络模块集成、WebGL 2.0命令翻译、可视化测试 |
| Message Node 第三方库剥离 | ✅ 完成 | httplib 替换为自实现网络库、组播发现、跨进程通信、14 项测试通过 |
| my-cloud 私有云系统 | ✅ 完成 | 分离架构(客户端+服务器)、自定义轻量级数据库、文件系统存储、仿百度网盘UI |
| debug::test 单元测试框架 | ✅ 完成 | 自动注册、EXPECT_*/ASSERT_* 宏族、断言失败附带调用栈、全局崩溃拦截、死亡测试；51 个测试程序迁移到 tests/ |
| Windows 编译修复 | ✅ 完成 | platform.hpp 添加 Windows socklen_t typedef，result.hpp/parser_error.hpp 添加 MSVC 警告抑制；docker-helper Windows 构建零 error 零 warning |

## 已知限制与未来扩展

> **Network 统一训练 API 当前限制与规划**

| 维度 | 当前状态 | 未来扩展方向 |
|------|----------|-------------|
| **模型支持** | 仅支持 MLP（ann_network），从 YAML 加载配置参数 | 支持 CNN、Transformer 等更多模型种类；支持自定义网络结构注册 |
| **数据集格式** | 仅支持 NDJSON（自动转换为 COCO） | 支持 COCO、VOC、YOLO 等更多数据集格式直接加载 |
| **验证策略** | 无测试集时自动随机抽取训练图片绘制检测框 | 支持自定义验证策略、mAP 计算、混淆矩阵等评估指标 |
| **模型输出** | 仅输出 MLP 模型 | 输出 AI 网络模组支持的所有种类模型（CNN、RNN 等） |
| **GPU 训练** | 设备字符串指定，CPU/DX12/GL 三后端 | 混合精度训练、多 GPU 数据并行、分布式训练 |
| **可视化** | BMP 损失曲线 + 标定图 | 支持 PNG（需 OpenCV）、TensorBoard 日志、交互式可视化 |
| **模型格式** | JSON 序列化（ann_network 原生格式） | ONNX 导出、PyTorch 权重转换、TensorRT 加速 |

## 许可证

本项目采用 MIT 许可证，详见 [LICENSE](LICENSE) 文件。
