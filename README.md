# MyLib

一个综合性的 C++ 实用工具库，提供丰富的跨平台功能模块。

**版本**: 1.14.34
**更新日期**: 2026-09-26
**C++ 标准**: C++20
**构建系统**: CMake 3.20+

## 最新更新

最新变更请查看 [CHANGELOG.md](CHANGELOG.md)（当前版本 1.14.34）。

### TAA 还原 + CQGLW_TAA 两阶段分配器（新默认，2026-09-26）

- **R1 TAA 还原**：`task_aligned_assigner` 删「预测框中心∈GT」硬门控、`min_iou`、`center_weight` 三键 → 纯官方 TAA（anchor 中心∈GT ∧ IoU>0 → align 选择 → soft 归一化）；`yolov8_loss` 删 top_boost 状态机与 `num_pos==0` 贪心兜底，但**保留通用 w 消费钩子**（`t=soft×w`、box/DFL×w、分母 `num_pos→Σw`；task_aligned 恒不填 weights ⇒ w≡1 逐位官方）；质量门修复：best_align/best_iou 仅 in_gt 候选统计
- **R2 CQGLW_TAA 新默认分配器**（`cqglw_taa_assigner.{h,cpp}`，注册于 builtin_registry）：两阶段状态机——阶段A 按 GT 类置信度选 Top-K（废框进得来）+ CIoU 中心距几何门控 `w_geo=clamp(1−ρ²/gt_diag²,0,1)`（分母 = GT 自身对角线；stop-gradient；ρ 走 `core::ciou_center_dist2`（`include/AI/neural_network/core/ciou_geometry.h`）与 ciou_forward/ciou_grad 单一事实源）；negMax EMA（一步滞后、初值 1.0 = 门关）< 0.5 后进阶段B：按 `align=score^α·IoU^β` 选样 + 对齐度损失加权 + per-anchor **q_ema 持续质量记忆**顶升 `soft_B=min(1,q_ema/gtmin)`（先算 soft 后更新记忆、非正样本 β 衰减——防顶废框/顶框飘逸）；阶段B 选样键为 align 的 EMA 滑窗（`align_ema`，λ=0.9），w/soft 仍用本轮 align 不变；`num_pos==0` 贪心兜底 soft=w=1；诊断插桩（首次切换/顶升/阶段A 废框普查整百心跳/阶段B 心跳，全 `_log` 落盘）
- **配置驱动穿透**：`assigner_type` 与白名单键跨 setup **累积**（缺键保留旧值）；`TrainConfig` 四字段 optional（assigner/top_boost_negmax/ema/gtmin）+ 后加 boost_ema/soft_gamma + 再加 soft_floor/align_ema/falloff_boost——**空 = 不注入**；优先级 `cfg.assigner_params` > TrainConfig 显式 > 网络 JSON `loss.params` > 模块内建默认；白名单 **13 键**：`topk, alpha, beta, eps, top_boost_negmax, top_boost_ema, top_boost_gtmin, greedy_fallback, boost_ema, soft_gamma, soft_floor, align_ema, falloff_boost`；死字段 `bool top_boost` 已删；默认分配器三处切 `cqglw_taa`
- **R3 拆泵**：阶段A soft 曾用 `score/best`（置信度泵，实测正样本均 t=0.879、negMax 300+ 轮才 <0.5）→ 改 `soft=iou` 拆泵；阶段B 顶升改 q_ema 记忆；观测落盘
- **R4 质量分层 + 日志死锁修复**：阶段A soft 再改 `soft=pow(iou/iou_best, soft_gamma)×iou_best`（`soft_gamma` 默认 6.0，正样本均 t 降到 0.328，塌陷提速、EMA 门历史首次打开 ema=0.4885）；`print.cpp` 日志 size 分割死锁修复（原持 `file_mutex_` 重入归档 49 次全失败从不分段；修为检查不持写锁、先 flush 后分割、写失败不丢条；小阈值实测 3000/3000 行不丢）
- **R4 训练验收发现的新问题（R5 方案甲已实施，2026-09-28）**：分层把「conf 最佳锚」（val 可见框来源，iou 低于 per-GT best）的 t 压到 `(0.8/0.95)^6×0.95×0.9≈0.304`（实测 90 轮 conf=0.31 逐位吻合）→ 100 轮跌破检测线 0.25 好框消失、坏框上位。R5 方案甲：`soft=max(幂律项, soft_floor×iou)`，新键 `soft_floor` 默认 0.5——可见锚 t 下限 0.5×iou×w 不破线，废锚仍被幂律压住（2026-09-28 验收：280 轮废框全灭、好框 0.91 稳）
- **测试基线**：`test_assigner` **37**、`test_yolov8_loss` **27**、`test_dag_trainer` **8**；task_aligned hex 基线 `total=0x41B8CA1C box=0x3F551B71 dfl=0x41300FC2`；已知遗留：`test_yolov8_config`/`test_yolov8_batch_train` GLEW 缺链（HEAD 既有）、`test_dataset` 16/17（c490a21d 断言滞后）、`test_message_comprehensive` phase1 格式验证既有错配 + phase2 本机会挂死、dag_trainer 每 100 epoch 的 `_log` 副本两轮运行均缺失（根因未定，R5 附带查）

### YOLOv8 TAA 中心距离权重（可选，默认关闭，2026-09-24）（已由上方 CQGLW_TAA 取代，功能已移除）

- **语义**：对 TAA topk 正样本按距 GT 中心远近制衡，`w = clamp(exp(-d²/2σ²), w_min, 1)`；**分配结果不变，权重只调制损失**（box/DFL 损失与梯度 ×w、正类 soft 标签 `t=soft×w`、box/DFL 分母 `num_pos→Σw`）
- **配置**：`center_weight`（默认 false）/`center_sigma`（0.5）/`center_weight_min`（0.5）；关闭时行为逐位不变（回归测试保证）
- **支撑**：`exp_neg_clamp` 向量化内核（AVX-512F/AVX2/标量）+ `center_weight_shader.h`（GLSL+HLSL，尚无调度方，待 GPU 常驻分配路径接入）；`test_yolov8_loss` 20/20
- **top_boost 最佳锚点开顶（默认开启，同日修复式增强）**：修「负样本废框全抑制后（negMax≈0）完美预测框置信度仍降」——soft×w 天花板使最佳正样本 target<1、`÷na` BCE 成唯一剩余梯度。negMax 的 EMA（α=0.9）低于 0.5 时，每 GT 对齐度最高的正样本正类 target 提为 1.0（其余 soft×w 衰减曲线不变；EMA 门控防多图反弹振荡/诈0误开门）；TrainConfig 三字段 `top_boost`（true）/`top_boost_negmax`（0.5）/`top_boost_ema`（0.9）；`test_yolov8_loss` 20/20 → **22/22**

### R1–R6 空闲机墙钟验收（2026-09-22）

- **硬件**：CPU R9 9955HX / GL Radeon 610M / DX12 RTX 5090
- **结果**：DX12 bs=1 **3.1→0.5s**（目标 ≤1.5 ✅）、bs=16 **5.1→3.8s**（目标 ≤4.5 ✅）；GL bs=1 **0.7s** 持平、bs=16 **9.3→10s**（+0.7s，接近噪声待复测）
- **合入**：R1 transfer_fence（`257fb47a`）→ R2/R3/R5/R8（`d0a78277`）→ R4/R6（`e5f0c258`）；R7 未做
- **观测**：批内 IO 全 0、`multi_dl=0`、fence 分项 `sum≡总`、`desc_cache keep≥1`

### R1 · DX12 传输同步：三段 CPU wait → 队列侧 fence（2026-09-22）

- **问题**：`upload`/`download`/`flush_pending_uploads` 每段一次 CPU `wait_for_queue`（DIRECT→COPY→DIRECT），训练 `fence_wait≈3092`
- **修法**：专用 `transfer_fence` + `submit_transfer_three_phase`——阶段间 GPU `queue->Wait` 衔接，CPU 仅终点阻塞一次；四传输入口统一接入；开关 `k_use_transfer_queue_wait` 可回退
- **观测**：`fence_wait` **3092→1276**（↓58.7%）；反例开关 false 回升 3092；`flush/dl/wu/up/term_mid=0`、`multi_dl=0`
- **回归**：两 benchmark、`test_gpu_c2f` 22/22（`max_diff=1.49012e-08`）、`test_all_gpu --dx12` 16/16、`test_command_queue_triple` 3/3 等全绿

### GPU 常驻训练性能优化 P0–N3（2026-09-22）

- **约束**：C1 设备一致性 + C2 最小上下载；批录制 Compute 段禁止 PCIe IO（观测 `flush/dl/wu/up/term_mid` 全 0）
- **落地**：三段式训练步、参数梯度批尾读回、DX12 批量上传窗口、upsample/Detect 半 GPU、关批 drain + Epilogue multi 下载、UAV barrier 缩窄
- **墙钟**（用户空闲机）：DX12 bs=1 3.1→**2.1s**、bs=16 6.6→**5.1s**（目标 1.5/4.5 未达）；GL 已与 CPU 持平
- **方案**：[2026-09-22-gpu-resident-training-perf-optimization.md](docs/compose/plans/2026-09-22-gpu-resident-training-perf-optimization.md)；回归 `test_gpu_upsample` 14/14、`test_gpu_detect_head` 10/10、两 benchmark 全绿

### D5 已修：DX12 池化反向 gather 化 + 门禁开闸（2026-09-22）

- **修法**：`pooling_shader.h` 四个反向着色器改 **gather 式（每输入一线程、无原子）**，first-max 与 CPU 逐位一致；`dispatch` 改 `bc*in_h*in_w`、`dx` 改结构化视图
- **门禁**：`pooling_gpu_backward_trusted_on_active_backend()` 改**恒真**（函数保留，便于日后若再关只改一处）
- **验收**：`test_gpu_pooling_backward` 24/24（DX12 重叠 MaxPool max_diff=0）、`pooling_general` 20/20、`backward_tensor` 18/18、`sppf` 4/4、`c2f` 22/22、`benchmark_dx12` 2/2（**无**「拒绝走 GPU」回退）

### YOLOv8 单图 87% 废框：中心门控 + min_iou + 长跑压负（2026-09-22）（已由上方 CQGLW_TAA 取代，功能已移除）

- **TAA 中心门控**：预测框中心也必须落在 GT 内才可当正样本（`948a3e7d`）；可选 `min_iou`（默认 0 关闭，`c9ac8072`）
- **诊断**：`format_loss` 增加 `pos` / `negHi` / `negMax`（只读）；87% 框实为 **高置信负样本**（`negMax≈0.87`），非 TAA 正样本
- **长跑**：500 epoch 计划、**epoch 300 → `negHi=0`、`negMax=0.256`** —— 不改 `÷na` / 负样本 BCE / soft 公式也能压掉
- **冻结**：cls `÷tss`、关负样本 BCE、box/DFL×soft、去 DFL 线性旁路（均曾导致零框或真框消失）

### YOLOv8 cls ÷tss 试改已回退（2026-09-22）

- 仅把 cls 分母改为 `max(Σsoft,1)` 后 **验证零框**（tss≈1 时 cls 梯度放大约 8400×）
- **回退到 ÷na**；box/DFL/TAA/旁路一直未动；`val_conf=0.25`

### YOLOv8 loss 官方对齐回退（2026-09-22）

- **现象**：对齐官方（soft-as-target、÷tss、box/DFL×soft、TAA 改写、去 DFL 线性旁路）后单图 loss 3→1，验证框从「有 100%」变为全无
- **处理**：`yolov8_loss` / `task_aligned_assigner` **回退到 `1fa16935` 基线**；保留 `val_conf` 默认 0.25
- 高危项：box/DFL×soft 弱化回归、去掉 DFL clamp 线性旁路、TAA/soft 与 cls 分母捆绑改

### YOLOv8 负样本分类损失 + 梯度归一化修复（2026-09-22）

- **撤销 plan1 P1**：`cls_loss_on_negatives_` 默认恢复 `true`（官方 v8DetectionLoss 在全量 anchor 上算 BCE，负样本 target=0）；关闭会导致「雷霆大框」、真框消失
- **预统计 `num_pos`**：解析梯度分母不再用循环内流式计数，避免靠前正样本梯度被放大
- **验收**：单图 200 epoch 探针 GT 四边全红（与 neg_on 一致）；`test_yolov8_loss` 16/16、`test_dag_trainer` 6/6、`test_gpu_c2f` 22/22
- plan1 P2（分类头 bias_init=-4.595）保留

### 灵枢 · AI 桌面助手示例（2026-09-18）

`examples/灵枢` 已从 UI 骨架升级为可运行的 AI 聊天客户端：

- **AI 后端服务**：接入 `AI::llm` 多后端框架，支持 OpenAI / Anthropic / MiMo / LMStudio
- **模型选择器**：输入框右侧模型按钮 → 向上弹出滚动列表 → "连接新 API" 配置弹窗
- **对话持久化**：`chat_history.json` 保存会话和消息历史，重启后恢复
- **对话文件保存**：消息追加写入 `res/message/chat/` 目录
- **中文输入**：IME 支持（SDL_StartTextInput + SDL_SetTextInputRect）
- **Ctrl+V 粘贴**：所有 text_input 支持剪贴板粘贴
- **气泡动画**：思考中指示器、消息气泡正确显示/隐藏
- **API 认证**：修复 `llm_http_client` 从未发送 Authorization 头的 bug
- **惰性构建后端**：`init()` 不再创建 client，首次发送消息/拉取模型列表时才按需构建；动态切换模型不立即重建，仅在发送消息且模型变化时重建；移除初始化失败回退 stub，对话服务始终使用真实服务
- **路径修复**：`api.config`、`chat_history.json`、对话记录文件改以 `file::get_executable_path()` 定位 exe 所在目录（原用工作目录，非工作目录启动时定位错误）
- **模型下拉修复**：列表项按钮注册进 scene（原裸 `new` 未注册，不渲染不响应事件）；展开下拉时实时调用 `list_models()` 拉取模型列表
- **思考开关 + 流式输出**：对话视图新增「思考」切换按钮（任务/Claw 不显示）；`send_message_stream`（`stream_callbacks` 增量回调，SSE 流式）按 `reasoning_budget>0` 开启思考链，区分思考过程与真实回复（思考行灰字 + 正文正常样式，约 10fps 限频刷新），仅真实回复落盘
- **思考折叠**：流式气泡思考区可点击折叠头按钮（折叠态跟随上一气泡），折叠时仅显示思考内容最后 4 行（流式期间动态摘取最新 4 条）
- **消息区滚动**：气泡布局偏移滚动 + 气泡经 UI 库 `control::model` 裁剪矩形限制在消息区内（不再覆盖输入框）；滚轮经 `scene.on_wheel` 兜底路由到当前视图；新消息/流式更新自动钉底
- **IME 修复**：`window_manager::create_window` 创建窗口前设置 `SDL_HINT_IME_SHOW_UI`，修复 Windows 下 SDL2 窗口输入法候选窗不显示

详见 [examples/灵枢/README.md](examples/灵枢/README.md)。

### AI Tool 模块（2026-09-19）

新增外部 Python 工具管理框架，为 LLM 提供工具调用能力：

- **工具发现**：扫描 `res/tools/` 下各工具目录，执行 `--requirements` / `--help` 自动获取元信息
- **环境就绪**：自动创建/复用 Python 虚拟环境，安装依赖，全程无需手动干预
- **工具执行**：`ToolExecutor::execute()` 解析 LLM JSON → 匹配工具 → 在对应 venv 中执行 → 返回 JSON 结果
- **uv 自动发现**：通过 `Get-Command` 查找系统 uv，无需手动配置路径
- **中文路径支持**：新增 `comm::shell_w` 宽字符执行，解决 PowerShell 引号嵌套 + 中文路径编码问题

工具编写规则见 [docs/开发手册/ai/tool/02_tool_writing_rules.md](docs/开发手册/ai/tool/02_tool_writing_rules.md)。

### 神经网络分支架构审查 + 下一步路线图（2026-09-15）

对 `AI/neural_network/` 分支完成架构审查，明确下一步发展方向：

- **当前状态**：单任务 CNN DAG 训练框架（YOLOv8），DAG 构建/算子注册/GPU 加速/训练流水线已完善
- **下一步目标**（优先级：混合 > 多任务 > MoE）：
  - **P1 混合架构**：补齐 Transformer 组件（LayerNorm/FFN/PE/Dropout），实现 CNN+Transformer 混合管线
  - **P2 多任务学习**：多 loss + 多 head + 辅助监督点
  - **P3 MoE**：Expert/Gating/TopK 路由 + 负载均衡

详见 [docs/ai_module_dev_log.md §18](docs/ai_module_dev_log.md) 和 [CONTEXT.md](CONTEXT.md)。

### CV ORB 封装优化重构（2026-09-15）

`CV::algo` ORB 封装重构为可复用检测器并全面增强，支持：

- **`OrbDetector` 类**：内部复用 `cv::ORB` 实例与灰度缓冲（`gray_buf_`），适合逐帧调用；构造时传入 `OrbConfig`
- **配置全面穿透**：`fast_threshold` 默认 20→10（低纹理调优）、新增 `score_type`（HARRIS/FAST）、`uniform_grid` 网格分桶均匀筛选（特征点不扎堆）
- **可选功能（配置驱动，默认零开销）**：`clahe_clip > 0` 启用 CLAHE 预处理；`enable_lsd` 启用 LSD 线特征（`OrbResult.line_segments`）
- **遮罩穿透**：`detect_and_compute` / `detect` 新增 `mask` 参数
- **`orb_match_flann`**：FLANN + LSH 近似最近邻匹配（KNN + Lowe ratio test），大规模特征时优于 BF
- **日志去重**：仅检出数量变化时打印，避免逐帧刷盘

详细文档见 [docs/开发手册/cv/README.md](docs/开发手册/cv/README.md)。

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
# 正确写法（必须带 -DCMAKE_TOOLCHAIN_FILE=，不能把路径当位置参数）：
# cmake -B build -S . -DCMAKE_TOOLCHAIN_FILE=E:/Environment/c++/vcpkg/scripts/buildsystems/vcpkg.cmake
# 或直接用 preset：cmake --preset x64-release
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
| `mylib_runtime` | 运行时基础设施（线程池 + 内存池 + 设备 + 注册表） | STATIC |
| `mylib_runtime_memory` | 内存池子模块 | STATIC |
| `mylib_runtime_device` | 设备能力检测子模块（CPU/GPU/性能监视） | STATIC |
| `mylib_runtime_registry` | 通用注册表子模块（键值 + 类型注册） | STATIC |
| `mylib_network` | 网络通信 | STATIC |
| `mylib_communication` | IPC/Python/aria2/FFmpeg/Whisper/Docker | STATIC |
| `mylib_adb` | ADB 设备管理 | STATIC |
| `mylib_ai_client` | LLM 客户端 | STATIC |
| `mylib_ai_neural_network` | 神经网络（布局抽象 + 配置驱动 + 注册根治） | STATIC |
| `mylib_ai_network` | 神经网络框架 | STATIC |
| `mylib_ai_network_gpu` | AI GPU 后端 | STATIC |
| `mylib_CV` | 计算机视觉 | STATIC |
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
| [parser](include/parser/README.md) | 文本解析统一模块：HTML 解析/DOM 树/序列化、JS 桥接（QuickJS 条件编译）、命令行参数、JSON、YAML（通用，自研）、标准 ONNX（protobuf）、通用文本流 | STATIC | [docs](docs/development/parser/) |
| [file](include/file/README.md) | 跨平台文件/路径操作，多编码读取（GBK/UTF-8/UTF-16）、目录遍历、文件搜索 | STATIC | — |
| [runtime](include/runtime/) | 运行时基础设施：线程池（动态扩展、任务令牌）+ 内存池（预算控制、BufferPool、Arena、TypedPool）+ **设备能力检测**（CPU 指令集/GPU 可插拔探测/性能监视）+ **通用注册表**（线程安全键值存储 + 类型/工厂注册） | STATIC | [docs](docs/开发手册/runtime/) |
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
| [AI/neural_network](include/AI/neural_network/README.md) | 神经网络框架（模块化，配置驱动）：**布局抽象**（`LayoutKind` image/sequence，注册时声明布局，DAG 构建时校验兼容性）；13 种注册算子（Conv2d/BN/Dense/ReLU/Sigmoid/SiLU/MaxPool/AvgPool/Upsample/Concat/C2f/SPPF/DetectHead）+ **融合算子 `conv_bn_silu`**（推理态 conv→bn→silu 单 pass 融合）；**DAG 自动推导**（`fuse_conv_bn_silu` pass 在 build() 把 conv2d→bn→silu 叶子链自动折叠为融合节点）；**路由一致性**（`DAGBuildResult.connections` 保存融合后生效连接，DAG 前向用 `dag->connections` 而非原始 `config.connections`，bf6459c）；**融合算子 GPU 化（964de7b）**（silu GPU 核 forward+backward + CBS 推理单一 shader（BN 权重预合成）+ 训练态子链 forward_device 委托 + dispatch 计数观测；**推理融合 CBS GPU 已生效**（dispatch 0→16 实证）；**训练端 GPU 全 DAG 已达成**（批处理已真正启用，is_batching=true，dispatch_count=2100）；**DX12(HLSL) 补齐 CBS/silu（2026-09-02）**：`cbs_shader.h` 新增 `k_conv_bn_silu_forward_hlsl`、`elementwise_shader.h` 新增 silu 前/反向 HLSL，按 `compute_context.backend()==directx12` 选 HLSL，双后端测试 `test_gpu_dx12_cbs_silu` 对拍 PASSED（max\_diff~1e-7）——silu/CBS 已领跑 DX12 原生，conv2d/bn/dense/pooling/activation 仍仅 GLSL、DX12 下回退 CPU；融合开关字段更名 `NetworkConfig::operator_fusion`（默认开，pass 辅助函数 `fuse_conv_bn_silu(config)` 不变）））；**注册根治**（`ensure_built_in_registered()` 幂等入口，ConfigParser 自动触发，消除 45+ 处 force_register 冗余）；**CMake 拆分**（`mylib_ai_neural_network` 独立目标）；YoloV8 联合损失（CIoU+BCE+DFL）、DAG 构建器（connections→拓扑序+张量路由）、DAGTrainer（按 connections 拓扑执行前向/反向，支持 skip connection，检测损失走 **整批 [B,C,H,W] 一次前向（标准 BN 语义）+ 逐样本损失/梯度切片 + 整批一次反向**，Phase4 批化；val/test 评估：按 `val_interval`/`test_on_finish` 在验证间隔/训练结束处做 **no_grad 纯推理**取 val_loss/test_loss，索引走 **Dataset 基类统一 `indices_by_split` 接口**（空则回退 train），彻底去特化，可视化保留在 image 数据集）、TaskAlignedAssigner 目标分配（`align=score^α×IoU^β`，topk=13，已接入损失令 CIoU/DFL 真值梯度在正样本生效）、Optimizer（SGD/Adam/AdamW）、LRScheduler、DataLoader + DetectDataset（COCO 多框 target，`indices_by_split` override）、InferenceEngine DAG 模式+DFL decode+NMS、CheckpointIO（JSON/YAML/ONNX）、YOLOv8n/s/m/l/x 预设配置、VersionRouter + V1/V2 Handler、**推理 DAG GPU 混合路径已接通**（`execute_dag_forward_` 设备一致性 + 最少传输：source/单输入 GPU 前向 `store_compute` 保留 GPU 数据、GPU→GPU 零传输、多输入后层自下载；`test_gpu_cpu_benchmark` 推理端放开 guard、30 轮 GPU 推理跑通不再崩溃、GPU/CPU 输出 max_diff=0 完全一致）；**GPU 权重驻留 + SPPF 整链 GPU 前向（1.14.17）**（Parameter 版本号 `version()/touch()` 置脏、conv2d/dense 权重 GPU 驻留零重传 `ensure_params_on_gpu()`、BN 训练态统计驻留 GPU 零下载、Dense GPU backward 修复、SPPF 整链 GPU 驻留前向 `forward_device` 子链委托，C2f 待 GPU 通道切分 shader）；**GPU 大图切分保护（1.14.18）**（RHI `device_info` 新增 `max_compute_work_group_count[3]`/`max_storage_buffer_size`（GL 真实查询、DX12 保守默认），`compute_context` 暴露 `device_limits()`/`max_tile_elements()`（16M 兜底）；conv2d GEMM 路径 col 缓冲改单 tile 复用分配、切分预算按设备限制推导、dispatch 组数夹紧，目标修复 YOLOv8 batch=16 大图 GL 0x1281 嫌疑）；**显存监控 + GL 错误链路（1.14.19）**（`compute_context` 接入 `query_vram()` 显存监控（GPU 专属 TU 实现；GL NVX 扩展→DXGI 回退，DX12 挂起返回不可用），≥64MB 大缓冲分配 `_log` 写盘、分配失败 `_war` 告警显存水位；RHI GL dispatch 错误转译经 `take_last_error()` 传播至 `result.error_message`；回归测试 `yolo_first_layer_batch16_tile` 确认 batch=16 大图崩溃已修复） | STATIC | [docs](docs/开发手册/ai/neural_network/) |
| [AI/tts](include/AI/tts/tts_interface.h) | 语音合成接口 | HEADER_ONLY | — |
| [audio](include/audio/README.md) | 工厂模式音频系统：SDL2 后端，多轨道混音，支持 OGG/MP3/FLAC | STATIC | — |

### 计算机视觉模块

| 模块 | 说明 | 库类型 | 文档 |
|------|------|--------|------|
| [CV](include/CV/) | 计算机视觉模块：图像缩放（Lanczos/CAS锐化）、帧插值（光流法）、图像哈希（aHash/dHash/pHash/颜色直方图）、ORB 特征检测与匹配（OrbDetector 复用实例、均匀网格筛选、可选 CLAHE/LSD、BF/Good/FLANN 匹配）、Felzenszwalb 图像分割、stb_image IO、相机采集（RgbCamera）、屏幕捕获（DXGI Desktop Duplication）、GPU 加速后端（RHI OpenGL/DX12） | STATIC | [开发手册](docs/开发手册/cv/) |

### 图形渲染模块

| 模块 | 说明 | 库类型 | 文档 |
|------|------|--------|------|
| [rhi](include/rhi/README.md) | 渲染硬件接口抽象层：OpenGL 4.6 / DirectX 12、PBR 材质、场景图、后处理、WebUI（HTTP/WebSocket服务器、WebGL 2.0命令翻译、资源管理）、调试工具、资产加载、字形图集（glyph_atlas）、SDF 圆角矩形/文本渲染、字体 fallback 链 | STATIC | — |

### 用户界面模块

| 模块 | 说明 | 库类型 | 文档 |
|------|------|--------|------|
| [UI/Window](include/UI/Window/README.md) | 窗口 UI：23+ 控件、Fluent/Material 主题、SDL2/OpenGL/DX12 后端、多窗口系统、侧边栏、拉伸布局引擎、动画引擎（easing/tween/animation_manager）、console_output 控件（ANSI 色/环形缓冲）、TreeView
控件、Markdown 渲染器、Dock 停靠系统（旧坐标快照 HTML 已移除）、**声明式+无阻塞重构**：主题令牌（theme_tokens 解析 `${pal.xxx}` 与切换订阅，S0）＋
声明式地基（`ui_node` IR＋代码内联 DSL＋数据绑定骨架＋声明式编译器，S1）＋ 声明式布局引擎（约束＋两趟求解 box_solver，S2）＋
无阻塞异步（后台调度+回投+主循环去忙等，S3）＋ HTML 语义声明＋JS 声明式绑定（与 DSL 同 IR，S4）＋ 无边框外壳（frameless_window 声明式工厂，S4.5）＋ 验收修补 T1–T3：声明式 view 视图（`declarative/view`，挂载 scene + resize 重排 + 扣除自绘标题栏高抹除占画布 + `lifetime_token`）、sdl2 资源析构安全（`m_owns_renderer` 防二次释放 / device 悬垂消除）、`window_ui_demo` 交互式验收程序（`tests/ui/window_ui_demo.cpp`）｜ STATIC | [docs](docs/ui/window_ui/) |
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
| OpenCL | GPU 计算 | CV/gpu |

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
| OpenCV | 图像处理 | CV, adb |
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
│   ├── ai_cli/                     # AI 命令行示例
│   │   ├── src/                    # 前后端职责拆分模块
│   │   │   ├── common/             # 平台工具 + 线程安全日志环
│   │   │   ├── frontend/           # 前端客户端（只读 + 只发送）
│   │   │   └── server/             # 后端服务（路由/解析/IPC/性能采集）
│   │   ├── docs/
│   │   │   └── API.md              # 后端 API 文档
│   │   ├── tools/                  # train_models 训练工具
│   │   ├── CMakeLists.txt
│   │   ├── main.cpp                # 前后端分派入口（瘦身）
│   │   └── README.md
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
│   ├── 大庚剑阵/                   # WindowUI(SDL2) 飞剑粒子动画复刻
│   │   ├── index.html              # three.js 原型
│   │   ├── sword_formation.cpp     # C++ 复刻实现
│   │   └── CMakeLists.txt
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
│   │   ├── inference/              # AI 黑盒推理框架（AI::inference，from()链式API）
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
│   ├── CV/                         # 计算机视觉模块
│   │   ├── algo/                   # 算法（ORB 特征检测、Felzenszwalb 分割）
│   │   ├── capture/                # 屏幕捕获（DXGI）、窗口管理
│   │   ├── camera/                 # 相机采集（RgbCamera）
│   │   ├── concepts/               # 图像概念与适配器
│   │   ├── gpu/                    # GPU 后端（RHI OpenGL/DX12）
│   │   ├── hash/                   # 图像哈希（aHash/dHash/pHash/颜色直方图）
│   │   ├── interpolation/          # 帧插值（光流法）
│   │   ├── io/                     # stb_image load/save
│   │   └── scaling/                # 图像缩放（Lanczos/CAS锐化）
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
│   │   ├── json/                   # JSON 解析
│   │   ├── onnx/                   # 标准 ONNX protobuf 解析/序列化
│   │   └── yaml/                   # 通用 YAML 解析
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
│   ├── runtime/                    # 运行时基础设施（线程池 + 内存池 + 设备 + 注册表）
│   │   ├── device/                 # 设备能力检测子模块（CPU/GPU/性能监视）
│   │   │   ├── types.hpp           # cpu_arch / cpu_feature / gpu_kind / gpu_backend、cpu_info / gpu_info / device_info
│   │   │   ├── cpu_info.hpp        # CpuProbe：CPU 指令集特性的跨平台查询/检测
│   │   │   ├── gpu_info.hpp        # GpuProbe / GpuProbeService：可插拔 GPU 探测抽象
│   │   │   ├── performance_monitor.hpp # PerformanceMonitor：帧时间/帧率/均值最值
│   │   │   └── device.hpp          # query_device() / cached_device() 统一入口
│   │   ├── memory/                 # 内存池子模块
│   │   ├── registry/               # 通用注册表子模块（header-only + 占位 TU）
│   │   │   ├── registry.hpp        # RegistryValue / KeyValueRegistry / registry() / thread_registry()
│   │   │   └── type_registry.hpp   # TypeRegistry / register_type<T> / type_registry_index()
│   │   ├── thread_pool.hpp         # 线程池（新位置）
│   │   ├── task_token.hpp          # 任务令牌
│   │   ├── runtime.hpp             # 统一入口
│   │   └── runtime_config.hpp      # 配置结构
│   ├── UI/
│   │   ├── declarative/            # 声明式重构（S0–S4.5）：ui_node IR / DSL / 编译器 / 布局引擎 / 异步 / 语义HTML / JS 绑定 / 无边框外壳
│   │   ├── Terminal/               # 终端 UI
│   │   └── Window/                 # 窗口 UI
│   │       ├── adapter/            # 窗口适配器（SDL2/OpenGL/DX12/RHI）
│   │       ├── backend/            # 渲染后端（SDL2/RHI）
│   │       ├── control/            # 控件体系与 Mixin 组合
│   │       │   ├── mixin/          # 6 个职责 Mixin 模块
│   │       │   └── model/          # 内置控件实现
│   │       ├── core/               # 窗口核心抽象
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
│   ├── CV/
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

采用**前后端职责划分 + 模块化拆分**架构：`main.cpp` 仅保留前后端区分（`main` / `run_server` / `run_frontend` 分派 + 信号 + 初始化），其余职责拆分为 `src/` 模块文件归档。

**职责划分原则**：前端只负责「读取并向后端发送信息」（提交训练配置、轮询取回展示），前端进程不再自执行系统命令；性能监控从前端进程迁移至服务端。

**模块结构**（`examples/ai_cli/src/`）：
- `src/common/`：平台工具（`common.h/cpp`，`get_exe_dir`/`get_resource_path`/PID/时间格式化）+ 线程安全日志环（`log_ring.h/cpp`，全局 `g_log_ring`）
- `src/server/`：`training_parser`（表驱动解析 map「每个 tool 一张正文特征→事件令牌表」+ `TrainingState` 状态库）、`training_ipc`（ProcessPipe 拉起 `tools/train_models`、任务生命周期）、`vision_ipc`（ProcessPipe 常驻管理 `tools/vision`，`submit_vision_detect` 提交帧检测）、`sysinfo`（系统性能采集 + 服务端定时缓存）、`server_http`（HTTP 路由 / vision 真实推理 IPC / 模拟 AI（chat/tts）/ `run_server`）
- `src/frontend/`：前端客户端（只读 + 只发送、`run_frontend`，含 `run_vision_page` 视觉检测子界面）

**后端 API**：`GET /api/sysinfo` 返回服务端每约 1 秒定时缓存的 CPU/内存/GPU/显存，前端轮询取回；各 API 职责与期望输入/输出结构见 [API 文档](examples/ai_cli/docs/API.md)。

**详细文档：** [ai-cli 示例程序文档](examples/ai_cli/README.md)

### 大庚剑阵 — WindowUI(SDL2) 粒子动画复刻

`examples/大庚剑阵/sword_formation.cpp`：用本库的 WindowUI + SDL2 复刻原 three.js 原型（`index.html`）的「青竹蜂云剑」飞剑粒子群动画，500 把剑、四种阵型（莲花 / 护盾 / 游龙 / 大庚）与全部物理参数一一对齐。

- **交互替换**：MediaPipe 手势识别 → 鼠标跟随（鼠标位置 unproject 到 z=0 平面作为剑阵中心）+ 按住键切阵型（左键护盾 / 右键大庚 / 中键游龙 / 松开莲花），滚轮缩放阵型（跨阵型保持、不被相机推拉抵消），右下角滑块实时增减剑数（50~1200），ESC 退出。
- **挂载手势识别（1.14.29）**：「摄像机」按钮右侧「挂载手势识别」按钮挂载/卸载 ORB 关键点分布规则检索引擎——握拳→剑盾护体、摇滚→大庚剑阵、枪指/剑指→游龙随行、张掌→莲花现世；手势激活时优先于鼠标控制阵型与目标（手部质心 → 窗口坐标映射），相机与预览共用（帧获取与 ORB 只做一次）。详见 [示例 README](examples/大庚剑阵/README.md)。
- **炫彩剑阵**：左下角「炫彩剑阵」按钮切换 RGB 灯效模式——每把剑按黄金角分址 + 时间旋转，形成流动彩虹；关闭后恢复自定义颜色。
- **调色盘**：左下角「调色盘」按钮展开 HSV 色盘面板（圆形色相环 + 正方形饱和度/明度方块），用户可自定义剑阵颜色；炫彩模式与自定义颜色互不干扰。
- **性能架构**：SoA 连续存储 + 无状态 system 管线（formation/steering/projection）+ 软件 framebuffer（CPU 写 RGBA，每帧仅一次纹理上传 + 一次 blit），避免逐件即时绘制的掉帧。
- **鱼群分离**：均匀空间哈希网格做 O(n) 多邻居分离（替代原型「只比较前一柄剑」），剑群移动时保持体积、不坍缩成一条线。
- **窗口**：走库的高级封装 `declarative::create_frameless_window`（无边框 + 自绘标题栏，标题栏随窗口 resize 正确更新）。
- **构建/运行**：`cmake --build build --config Release --target example_dageng_sword_formation`，产物在 `build/bin/Release/大庚剑阵/`；构建后自动复制 MSVC 运行时 DLL（vcruntime140.dll 等）到输出目录。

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
| `tests/ai/test_inference_framework.cpp` | AI 黑盒推理框架测试（debug::test，结果类型/设备/注册表/can_load/YOLOv8 端到端，6 项） |
| `tests/ai/test_ai_network.cpp` | AI 网络兼容层测试 |
| `tests/ai/test_gpu_backward.cpp` | GPU 反向传播正确性测试 |
| `tests/ai/test_gl_layer_consistency.cpp` | GL vs CPU 逐层一致性对拍 |
| `tests/cv/test_cv_scaling.cpp` | CV 图像缩放测试（5 组） |
| `tests/cv/test_cv_hash.cpp` | CV 图像哈希测试（4 组） |
| `tests/cv/test_cv_interpolation.cpp` | CV 帧插值测试（3 组） |
| `tests/cv/test_cv_algo.cpp` | CV 算法测试（2 组） |
| `tests/cv/test_cv_orb.cpp` | CV ORB 特征检测测试与实时演示（合成低纹理基准/网格均匀性/三种匹配/复用实例稳定性） |
| `tests/cv/test_cv_io.cpp` | CV IO 测试（1 组） |
| `tests/rhi/test_rhi.cpp` | RHI 核心测试 |
| `tests/rhi/test_rhi_opengl.cpp` | OpenGL 后端测试 |
| `tests/rhi/test_rhi_dx12.cpp` | DX12 后端测试 |
| `tests/ui/test_terminal_ui.cpp` | 终端 UI 单元测试（40 项） |
| `tests/ui/test_window_ui.cpp` | 窗口 UI 单元测试（91 项） |
| `tests/runtime/test_thread.cpp` | 线程池测试 |
| `tests/runtime/test_device.cpp` | 设备能力检测测试（CPU 指令集/GPU 服务/性能监视，6 项） |
| `tests/runtime/test_registry.cpp` | 通用注册表测试（键值/类型注册，12 项） |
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
| `tests/ai/neural_network/test_yolov8_batch_train.cpp` | YOLOv8 整批 [B,C,H,W] 训练路径测试（Phase4，B>1 标准 BN 语义，验证有限无 NaN） |
| `examples/demo_terminal_ui.cpp` | 终端 UI 可视化演示（示例程序） |

## 最近更新

**最新版本**: 1.14.34 (2026-09-22)

**2026-09-22（neural_network 修复 SPPF GPU 反向链序 + 设备下发 + DX12 TEMP-PROBE 清理）**：① **SPPF `backward_gpu_tensor` 子链顺序写反**——`cv1_chain`/`cv2_chain` 数组 `{silu,bn,conv}` 却 `k=2..0` 倒走 ⇒ 实际 conv→bn→silu，BN 收到 `4*oc` 通道梯度报「形状不匹配」，再级联 `run_gpu_backward`「GPU backward 路径不可用」；改为正序遍历与 CPU/C2f 一致。② **`forward_device` 漏 `push_device(slice_op_/add_op_)`**——两编排原语不在 `subs_`，设备未下发则反向累加 `forward_multi_device` 静默走 CPU（「梯度累加返回 CPU 结果」）；与 C2f 同款补齐。约束对齐：设备一致性（算子假设前后与自身设备一致）+ 最小上下载（仅缺默认数据时自传）。③ **DX12 TEMP-PROBE 清理**——删 InfoQueue 全量 `|ERR|` 转储（「Ignoring InitialState」误报源）、恢复调试层仅 `_DEBUG`、buffer `InitialState` 改 `COMMON`。④ ~~**D5 隔离收窄（未修）**~~ → **同日已修（gather 化 + 门禁开闸）**，见本页「D5 已修」节。GPU 相关 **22 项测试全绿**；D5 修复后六项验收再全绿。详见 CHANGELOG `[Unreleased]`。

**2026-09-17（neural_network 关闭 Concat GPU 前向的两扇「一致性」门）**：`ConcatOperator::forward_multi_device` 的宿主侧只按各输入 `shape[dim_]` 收集 `dim_sizes`，而 GPU 核定位源元素用的 `prefix`/`suffix`/输出尺寸**一律取自 `inputs[0]`** ⇒ ① **非拼接维度不一致**（in0 `[1,4,6,6]`（`suffix=36`）+ in1 `[1,4,5,5]`（100 元素，下标 `0..99`）⇒ 核内对 in1 取到 `src` 最大 `(0*4+3)*36+35 = 143` ⇒ **越界读 44 个 float**）；② **形状×元素数不一致**（in1 声明 `[1,4,6,6]`（`prod=144`）而缓冲只有 100 元素 ⇒ 同形越界，且因 `has_shape()` 的形状分支 `continue` 而**绕过**唯一能发现 `total % (prefix*suffix) != 0` 的元素数反推分支）。两者都**返回 success、输出仍在 GPU**，而 CPU 前向在同形下会以「输入形状在非拼接维度上不一致」响亮拒绝。修法：在 `dim_sizes` 收集循环内补守卫（形状来源统一为 `gpu.shape()` → 否则 `cpu.shape()`；rank / 非拼接维 / `prod != element_count()` 一律 `return cpu_fallback()`，与「非全 GPU」共用**唯一**出口，`cpu_fallback`/shader/push constant 一行未改）。实测 `test_gpu_concat_layout` **16/16**（14 → 15 → 16；修复前红 `ok=1 took_shader=1`、修复后绿 `ok=0 took_shader=0`，两次独立反例实验各**恰好 1 条红** + 逐字节还原）、`test_gpu_c2f` **22/22**（`dag_fanout` `1.49012e-08`）、两 benchmark 各 2/2；**未移动任何数值基线**（首轮 `22.8506`；末轮 CPU `14.4215` / GL `14.7069` / DX12 `15.2509`；dispatch `20910`）。⚠️ 本项属 **guard-only（防护性）**：**未找到** shape↔count 不一致的生产者（`set_shape()` 35 处调用点逻辑自洽），**不得**写成已证缺陷；`prod == 0` 的安全性依据是**读界论证**（核内可读下标上界恒为 `prod(shp)-1`）。残留：`cpu_fallback` 本体对 shape↔count 不一致**是盲的**（无 cpu 镜像时补 0 ⇒ 返回「形状自洽的零填充 success」）等，详见 CHANGELOG `[1.14.32]`。

**2026-09-17（neural_network 修复 BatchNorm 训练态 GPU 前向不清自身 CPU 反向缓存）**：`BatchNormOperator` 训练态 GPU 前向是唯一「不写自身 CPU 反向缓存」的前向形态（避免批量录制批内强制 GPU→CPU 同步），而 `sync_cpu_backward_cache_from_gpu()` 的快速路径与 `backward()` 的惰性取回入口都以「`cached_xhat_` 非空」早退 ⇒ 该判据退化为**一次性闩锁** ⇒ **第 2 个 batch 起沿用第 1 个 batch 输入算出的 x̂/inv_std/统计量、却对本轮 dy 求导**（**静默陈旧梯度**；正向输出仍正确，缺陷只在「GPU 前向 → 回退 CPU 反向」链上）。修法：训练态 `forward_gpu_impl` 在**两次 dispatch 都成功后**清空 `cached_xhat_`/`cached_inv_std_`/`cached_batch_mean_`/`cached_batch_var_`（失败路径不清——失败会回退 CPU 前向，保留上一轮缓存才可用；**只失效 CPU 缓存、不动 `gpu_*` 驻留缓冲** ⇒ GPU 反向零传输复用不受影响）。测试：新增 GL/DX12「同一实例两轮**不同输入**」用例 + `test_gpu_c2f` 两轮用例第 2 轮换 seed（修复前红 `0.799752` / `0.787148`，阈值 `1e-3f`；反例实验恰好 3 条红、其余 24 条绿）。实测 `test_gpu_batch_norm` **5/5**、`test_gpu_c2f` **22/22**、`test_dag_trainer` 6/6、`test_optimizer` 9/9、`test_gpu_training_e2e` 1/1；**未移动任何数值基线**（`0.247555 → 0.00451149`、末轮 CPU `14.4215` / GL `14.7069` / DX12 `15.2509`、dispatch `20910`）。残留（未修，已登记）：`gpu_bwd_buffers_valid_` 只置真从无复位（P2 的镜像；**可达性为未做运行时复现的推断**）、无 DX12 设备时新用例为真空跑 PASS 而非 SKIP、窄场景由「陈旧缓存形状匹配 ⇒ success（错值）」变为「`cached_xhat_` 空 ⇒ `backward()` 形状校验失败」（下游 `_war` + `continue` 静默丢弃该算子反向，方向正确但属行为迁移）。

**2026-09-17（大庚剑阵 挂载手势识别）**：示例新增「手势规则检索引擎」（`gesture_rule`/`gesture_result`/`gesture_rule_engine`，位于 `sword_formation.cpp` 匿名命名空间）——基于 ORB 关键点分布做手势模糊匹配：响应值中位数过滤背景噪声 → 粗网格密度聚类圈出手部 → 指簇数/横向散布/紧凑度三特征 → 规则表模糊打分（指簇 50% + 散布 25% + 紧凑度 25%，阈值 0.55）→ 连续 5 帧一致才提交、丢失 20 帧内保持上次结果（滞回防抖）。手势表：握拳→SHIELD 剑盾护体、摇滚→DAGENG 大庚剑阵、枪指/剑指→DRAGON 游龙随行、张掌→LOTUS 莲花现世。「摄像机」按钮右侧新增「挂载手势识别」按钮，挂载复用单实例相机逻辑（相机打开逻辑提炼为 `open_camera` lambda 供设备按钮与手势挂载共用），卸载后相机保留；`sword_painter` 新增 `set_gesture_active`/`set_gesture_mode`/`on_gesture_target`，手势激活时优先于鼠标控制剑阵模式与目标（手部质心 → 窗口坐标映射）；主循环重构：帧获取与 ORB 检测只做一次（预览显示与手势引擎共用），相机停止时立即交还鼠标控制权。示例文档：[examples/大庚剑阵/README.md](examples/大庚剑阵/README.md)。

**2026-09-16（neural_network 修复 Concat 全 GPU 输入前向静默错值）**：`include/AI/neural_network/gpu/shaders/concat_shader.h` 的 concat 前向 kernel（GLSL/HLSL 各一份）有**两处**错：① 写侧按「每个输入占一段连续 `gid`」枚举输出（等价布局 `[i][p][c_i][s]`），而 CPU 参考是 `[p][c][s]` ⇒ `prefix > 1` 时后段**从未被写入**；② 读侧 `row * prefix + col`。按 CPU 语义重写为 `src = (p*ds_i + (c-cum_i))*suffix + s`。修复轮追加：宿主 `dim_sizes` 不自洽收敛到**单一 CPU 回退出口**（旧 `all_gpu = false; break;` 是门禁后的死赋值 ⇒ 缺 shape/host 的输入被**静默丢弃**）、push constant `[2]` 由死槽位 `prefix` 改放 `total_dim`、GL/HLSL 变体拆名（缓存键只认 `name`）。实测 `test_gpu_concat_layout` **14/14**（11 → 14，含 3 输入全 GPU + DX12/HLSL 真跑）、`test_gpu_c2f` 22/22、两 benchmark 各 2/2、`test_gpu_training_e2e` 1/1（`0.00451149`）、`test_dag_trainer` 6/6；**基线移动**：CPU `14.4215`（不变）/ GL `13.8194 → 14.7069` / DX12 `15.1286 → 15.2509` —— **GL 改前的「更低」是静默错值下的假象，不是更优**。可复现证据只用 `first_mismatch`（36/36/3/1）与 `prefix == 1` 的 `max_diff = 105`。

**2026-09-16（neural_network 修复 `Optimizer::add_parameters` 清空语义）**：`src/AI/neural_network/training/optimizer.cpp` 的 `add_parameters` 首行即 `params_.clear(); state_.clear();`，与「`DAGTrainer` / `Trainer` 在算子上循环调用」的形态冲突 ⇒ 此前只有**拓扑序末位算子**的参数被优化器更新（YOLOv8 上即几乎只有 DETECT 头在学）。改为**累加注册**语义（删 2 行 `clear()`，并把契约写进 `optimizer.h`）后，两个调用点零改动即被一并修好；`max_grad_norm`（改由**全网**梯度范数计算裁剪比例）、`weight_decay`、Adam 的 `st.t` / `m` / `v` 的作用域随之从「末位算子」扩到**全部参数**。实测 `test_optimizer` 9/9、`test_dag_trainer` 6/6、`test_gpu_c2f` 22/22；**基线移动**：`test_gpu_training_e2e` `0.00450787 → 0.00451149`，三后端 benchmark 末轮 CPU `14.4215` / GL `13.8194` / DX12 `15.1286`（改前 4 位小数三后端同为 `14.2169`）。⚠️ 三后端末值为 **1.14.26 时点**：其中 GL/DX12 已由 1.14.27 的 concat 修复移动（见上行）。

**2026-09-15（neural_network C2f GPU 前向+反向 + 反向设备感知路径）**：C2f 复合算子整链 GPU 化——新增 `_channel_slice`（通道区间拷贝）与 `_elementwise_add`（逐元素加）两个配置驱动内部 GPU 原语；`C2fOperator` 改为 `CompositeOperator + gpu::GpuOperator` 多继承，实现 GPU 驻留前向与反向（全链子算子委托，梯度不出 GPU）；`DAGTrainer::backward_once` 新增 GPU 常驻反向路径（上游梯度优先复用 GPU 零传输 + `TensorRouter` 单一权威机制防静默丢梯度）；新增 `gpu_path_telemetry` 静默回退可见化（对数级日志 + 测试断言）。GL benchmark GPU 真实 dispatch 11190→20910（+87%），test_gpu_c2f 扩充至 22 用例全绿。同时修复 DX12 批处理悬垂缓冲崩溃（shared_ptr 保活 storage buffer）。

**2026-09-15（CV ORB 封装优化重构）**：`include/CV/algo/orb.h` / `src/CV/algo/orb.cpp` 重构——新增 `OrbDetector` 复用实例类（内部复用 cv::ORB 与灰度缓冲，逐帧零重复构建）；`OrbConfig` 参数穿透与低纹理调优（fast_threshold 默认 10、score_type、uniform_grid 均匀网格筛选替代全局 NMS）；可选 CLAHE 预处理与 LSD 线特征（`OrbResult.line_segments`，默认关闭零开销）；detect/detect_and_compute 支持 mask；新增 `orb_match_flann`（FLANN+LSH 近似最近邻匹配）；日志去重避免逐帧刷盘；便捷自由函数保留原签名向后兼容。`tests/cv/test_cv_orb.cpp` 扩充合成低纹理基准、匹配一致性与复用实例稳定性验证；MSVC Release 编译通过、test_cv_orb 运行通过。

**2026-09-12（大庚剑阵新增功能 + WindowUI 修复）**：大庚剑阵示例新增**炫彩剑阵**（RGB 流动彩虹灯效，黄金角分址 + 时间旋转）、**HSV 调色盘**（圆形色相环 + 正方形饱和度/明度方块，用户自定义剑阵颜色）；CMakeLists 新增 MSVC 运行时 DLL 构建后自动复制（vcruntime140.dll 等）；WindowUI 修复自绘标题栏随窗口 resize 未同步的问题（`scene::on_resize` + `window_context::set_size` 均更新标题栏 bounds）。

**2026-09-04（neural_network 模型管理）**：新增 `ModelManager` header-only 类（`include/AI/neural_network/models/model_manager.h`），提供模型文件管理功能：保存/加载 ONNX 和 JSON+伴生.bin 格式、模型列表、删除、验证图片目录管理。默认路径为 `程序所在目录/res/models/模型名称/`。同时新增 `ModelJsonParser`（`include/parser/json/model_json_parser.h`）支持 JSON + 伴生 .bin 文件格式。验证图片保存位置已更新为模型目录下 `validation/epoch_X`。共新增 32 个单元测试（17 ModelManager + 15 集成测试）。

**2026-09-04（Linux include 路径适配）**：为 Linux（大小写敏感文件系统）修正 6 处头文件 `#include` 相对路径/扩展名错误（AI/network 的 gguf_gpu_backend.h、gguf_inference.h、gguf_quant.h，UI/Window/utils/event_converter.h，rhi/glfw/glfw_context_manager.h，mylib_modules.h），运行时/接口零改动，静态扫描可解析一致 3280→3287、库内 unresolved 归零。详见 CHANGELOG。

**2026-09-03（WindowUI 声明式 + 无阻塞重构 S0–S4.5 + 验收修补 T1–T3）**：声明式重构全流程交付（详见 [UI/Window 模块文档](include/UI/Window/README.md) 与 [CHANGELOG](CHANGELOG.md)）——S0 主题令牌（`theme_tokens` `${pal.xxx}` + 切换订阅）、S1 声明式地基（`ui_node` IR + 内联 DSL + `data_binding` + `compiler`）、S2 布局引擎（`box_solver` 两趟求解替代硬编码坐标）、S3 无阻塞异步（后台调度 + `post_to_ui` 回投 + 主循环去忙等）、S4 HTML 语义声明 + JS 声明式绑定（与 DSL 同 IR）、S4.5 无边框外壳（`frameless_window` 声明式工厂 + RHI 窗口属性补齐）；旧坐标快照 HTML 机制已移除；T1 声明式 view 视图（挂载 scene + resize 重排 + 标题栏抹除 + `lifetime_token`）、T2 sdl2 析构安全、T3 `window_ui_demo` 交互式验收程序（终端选 SDL2/OpenGL/DX12 后端）。

**2026-09-01（neural_network）**：融合算子 GPU 化（提交 964de7b）——silu GPU 核（forward+backward）+ CBS 推理单一 shader（BN 权重预合成）+ 训练态子链 forward_device 委托 + dispatch 计数观测（`rhi/compute_shader.h` `compute_shader_dispatcher::dispatch_count`）。**推理融合 CBS GPU 已生效**（dispatch 0→16 实证，GPU/CPU 输出一致）；**训练端 GPU 全 DAG 已达成**（批处理已真正启用，is_batching=true，dispatch_count=2100）。同时**纠正此前"训练端 GPU 全 DAG 验收达成"的误报**（当时融合算子纯 CPU 全走 CPU 回退，GPU dispatch 计数=0）。

详细变更记录见 [CHANGELOG.md](./CHANGELOG.md)。

## 技术债务与工程规范

本项目持续进行技术债务清理，保持代码健康和构建效率。

### 统一错误处理

- 统一类型：`mylib::result<T, E>`（定义于 [`include/mylib/result.hpp`](include/mylib/result.hpp)）
- 默认错误码：`mylib::error_code`
- 模块可保留领域错误枚举（如 `AI::network::network_error`、`file::mkdir_error`），通过 `mylib::result<T, 模块错误枚举>` 返回
- 已完成迁移：config、network/platform、AI/network、AI/client、communication（详见上方[已迁移模块表](#已迁移模块)）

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

运行时基础设施（线程池 + 内存池 + 设备能力检测 + 通用注册表）开发者手册。

| 文档 | 内容概要 |
|------|----------|
| [README](docs/开发手册/runtime/README.md) | 文档索引、Quick Start、目录结构 |
| [01 — 架构与设计](docs/开发手册/runtime/01_architecture_and_design.md) | 三层架构、模块划分、数据流向 |
| [02 — 内存池 API](docs/开发手册/runtime/02_api_memory.md) | MemoryToken / MemoryAllocator / BufferPool / Arena / TypedPool |
| [03 — 线程池 API](docs/开发手册/runtime/03_api_thread_pool.md) | thread_pool 单例完整接口 |
| [04 — 集成指南](docs/开发手册/runtime/04_integration_guide.md) | 模块依赖、CMake 配置、向后兼容 |
| [05 — 设备能力检测 API](docs/开发手册/runtime/05_api_device.md) | cpu_info / gpu_info / device_info / CpuProbe / GpuProbe / PerformanceMonitor |
| [06 — 通用注册表 API](docs/开发手册/runtime/06_api_registry.md) | RegistryValue / KeyValueRegistry / TypeRegistry / registry() / thread_registry() |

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

### 当前活跃方向

| 阶段 | 状态 | 说明 |
|------|------|------|
| full_trainer 头/源分离 + 训练 val/test 分流 | ✅ | network.h → full_trainer.cpp 迁移；streaming_dataset 头/源分离 + split 字段；NDJSON 自动 7/1/2 分流（seed42）；训练集仅用 train split（val/test 隔离）；val/test 分流评估；1.14.19 |
| YOLOv8 GPU batch>1 训练 | ✅ | DX12/OpenGL 双后端 batch=4 正常收敛，loss 从 22→19.6 趋势向下 |
| DX12 三硬件队列 + 暂存池 | ✅ | RHI v1.4.0：DIRECT/COMPUTE/COPY 队列 + 256MB 有界暂存池 |
| GL 加速链优化 | ✅ | 真 GEMM + Buffer/Descriptor 池 + 命令批处理；GL batch=4 反超 CPU |
| AI 模块 Phase 1 调研 + DX12 路径启用 | ✅ | DX12 批处理悬垂缓冲崩溃已根因修复（1.14.20），`test_gpu_cpu_benchmark_dx12` 2/2 PASSED；详见下方 |

### AI 模块 Phase 1 调研与 DX12 路径启用（2026-09-13）

**调研范围**：新神经网络分支内存泄漏排查 + 旧分支显存管理迁移评估 + DX12 路径启用差距分析。

**已完成修复**：
- **H1**: `compute_context` 析构函数释放 `vram_mon_` 裸指针泄漏
- **H3**: `TensorRouter::store_compute()` 移除双重 CPU 数据存储（内存减半）
- **H4**: Conv2d GPU backward 复用 forward 权重缓存（消除冗余上传）
- **H5**: Conv2d CPU backward 预分配临时缓冲（减少峰值内存）
- **T2-VRAM**: `compute_context_vram.cpp` 接入 DX12 VRAM 查询 + `vram_info.usage_pct`
- **HLSL cbuffer**: 22 个 HLSL shader 统一添加 `register(b0)` + 16 字节对齐填充
- **算子 DX12 分支**: 所有算子（activation/batch_norm/concat/conv2d/layout_adaptor/pooling/silu）添加 DX12 后端 shader 选择逻辑
- **DX12 benchmark**: 新建 `test_gpu_cpu_benchmark_dx12.cpp`（CPU vs DX12 训练+推理基准）

**阻塞问题已根因修复（1.14.20，2026-09-13）—— DX12 批处理悬垂缓冲崩溃**：

原现象为 `test_gpu_cpu_benchmark_dx12` 训练/推理两端必崩，测试框架捕获 `Unexpected exception: Access violation - no RTTI data!`。根因**不在**描述符集 `allocate`，而是：批处理录制模式把**裸 `buffer*`** 快照进延迟执行的 lambda，而神经网络分支的 GPU 缓冲经 `compute_context::create_gpu_buffer → dx12_device::create_staging_buffer` 直接创建（**不经任何缓冲池**）、由算子的局部 `GpuTensor` 独占；算子返回后缓冲对象即被销毁，批尾执行 lambda 时 `uav_barrier` 内部的 `dynamic_cast` 打到悬垂内存 → MSVC 抛 `std::__non_rtti_object`（该异常的消息即为 "Access violation - no RTTI data!"）。

修复：`include/rhi/compute_shader.h` 在批处理快照时以 `shared_ptr` 保活被引用的 storage buffer 至本批执行结束。验证：`test_gpu_cpu_benchmark_dx12` **2/2 PASSED**（训练 CPU/DX12 loss 均 22.8506→14.2169，推理 `max_diff=0.000000`）；GL 侧回归 `test_gpu_cpu_benchmark` **2/2 PASSED**。

**可考量（本次未改动，候选后续项）**：
- `ensure_descriptor_set()` 位于 `dispatch()` 的 `try` 之外，任何构造期异常都会中断整个前向而非降级为 `result.error_message`；
- 神经网络分支 DX12 全程未使用 `dx12_buffer_pool`（日志无 `<DX12_Buffer_Pool>`），与 GL 侧"池化 + 延迟退役"模型不对称——这是本次悬垂问题得以出现的结构性背景。

**yolov8_demo DX 分支校验**：`examples/yolov8_demo/train_yolov8.cpp` 的 DX12 分支（`GpuBackendType::DirectX12` + 设备菜单项 3 → `rhi::backend_type::directx12` + `compute_context::initialize(directx12)` + CMake `mylib_rhi_dx12` WHOLE_ARCHIVE 链接）已完整存在、无禁用/回退分支，编译链接通过；其训练链路与 `test_gpu_cpu_benchmark_dx12` 同源（DAGTrainer + `device=RHI` + `operator_fusion=false`），DX12 可用性由该测试通过背书。

**详细报告**: `docs/compose/reports/2025-07-13-ai-module-phase1-report.md`

### 已完成里程碑

| 阶段 | 说明 |
|------|------|
| GL 加速链 11 任务 | T1-T16 落地 + P0 修复（loss 22.30→7.30） |
| AI 客户端框架 v2 | 5 后端统一 HTTPS、SSE、LRU 缓存、并发池 |
| Window UI 审查修复 | P0-P3 共 20+ 项：布局引擎、Sidebar、控件重构 |
| 终端 UI 重构 | 代码量 -53%，Canvas 差异渲染 |
| debug::test 框架 | 自动注册、断言宏族、崩溃拦截；51 个测试迁移 |
| YOLOv8 功能完善 | 真实数据集训练、推理接口、GPU 后端 |
| GPU 反向传播 | 7 种 backward 着色器、dispatch 调用、CPU/GPU 基准测试 |
| 配置驱动数据加载 + 统一推理契约 | DatasetConfig 并入 NetworkConfig.dataset；数据集注册（[type]+fallback 回退）；统一 InferenceResult + 可插拔 PostProcessor 解码器 |

## 已知限制与未来扩展

> **Network 统一训练 API 当前限制与规划**

| 维度 | 当前状态 | 未来扩展方向 |
|------|----------|-------------|
| **模型支持** | MLP（ann_network）+ YOLOv8（CNN），从 YAML 加载配置 | Transformer 等更多模型；自定义网络结构注册 |
| **数据集格式** | NDJSON（自动转换为 COCO） | COCO、VOC、YOLO 等格式直接加载 |
| **验证策略** | val split 分流 + 随机抽全量 fallback | mAP 计算、混淆矩阵等评估指标 |
| **GPU 训练** | CPU/DX12/GL 三后端，batch>1 已验证 | 混合精度训练、多 GPU 数据并行、分布式训练 |
| **模型格式** | ONNX 导出（1.14.18）+ JSON 序列化 | PyTorch 权重转换、TensorRT 加速 |
| **可视化** | BMP 损失曲线 + 标定图 | PNG（OpenCV）、TensorBoard 日志、交互式可视化 |

## 许可证

本项目采用 MIT 许可证，详见 [LICENSE](LICENSE) 文件。
