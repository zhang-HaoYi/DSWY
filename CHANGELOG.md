# My_lib 变更日志

本文档记录 My_lib 项目的重要变更和里程碑。

**最新版本**: 1.14.28
**更新日期**: 2026-09-17

---

## [1.14.28] - 2026-09-17

### ✨ 新增 examples/灵枢 · AI 桌面助手示例 + 修复 scene 焦点释放缺失

- **灵枢示例**（`examples/灵枢`）：WindowUI 控件层复刻 `code.html` 设计稿（软件名纠正为「灵枢」，设计稿 MiMo Studio 为误写）。五视图（对话/任务/Claw/技能/知识库）+ 顶部导航 + 自绘标题栏；自定义「灵枢 Light」米色主题注册为全局主题；数据全部经 `ling_shu::api.h` 五个服务接口（stub 占位），【AI 接入点】标注推理接入位置；CMake 输出 `build/bin/<配置>/灵枢/` 并复制示例 res 与 MSVC 运行时
- **库修复**（`include/UI/Window/scene.h`）：`handle_event` 在 `mouse_button_down` 时对未命中的聚焦控件调用 `set_focused(false)` —— 此前仅 TAB 导航会失焦，导致 text_input 点击其它控件后焦点高亮永不退出
- **踩坑记录**：① `scene::on_enter()` 忘记调用 → 场景 inactive → 窗口空白（window_ui 手册已有记载，本次实战再次验证）；② `color::transparent()` 作按钮 normal_bg 会被回退为主题强调色，表现为控件空闲"黄色高亮"，应使用具体颜色
- **补充修复**：① 窗口 resize 重排改用 `scene::add_declarative_relayout`（同 大庚剑阵；ui_context 的 window_resize 事件监听不保证携带窗口尺寸数据，实测不触发重排）；② 任务工作区"已加载/已引用"标签纳入 relayout 定位（此前 bounds 保持默认值，显示在左上角与标题栏重叠）；③ 新增 `tools/click_shot.ps1` 点击+截屏诊断脚本

---

## [1.14.27] - 2026-09-16

### 🐛 修复 Concat 全 GPU 输入时前向静默算错值（两处根因）+ 宿主 silent-drop 收敛到单一回退出口

- **根因（旧 kernel 两处错，GLSL/HLSL 各一份）**：① **写侧枚举错** —— 旧实现把输出线性下标按「每个输入占一段连续 `gid`」枚举（`chunk = ds_i * suffix`、`local = gid - acc`），等价于输出布局 `[i][p][c_i][s]`（`i` 最外层）；而 CPU 参考（`concat_operator.cpp` 的 `forward`/`backward`）布局是 **`[p][c][s]`**（`p` 最外层、`c` 跨输入连续、`out_offset` 只体现在 `c` 上）⇒ `prefix > 1` 时后 `(1 - 1/prefix)` 段**从未被写入**（`prefix == 1` 时两种布局恰同形，故长期未暴露）；② **读侧索引错** —— `uint src = row * uint(prefix) + col;`（GLSL 原 `:74`、HLSL 原 `:156`）。⚠️ 历史上被记为「代理判定应为 `row * suffix + col`」的修法**只在 `prefix == 1`（`p == 0`）时成立**（此时它等价于 `local`），照该式改会**只修一半**。
- **修法（按 CPU `[p][c][s]` 语义重写两份 kernel）**：`p = gid / (total_dim * suffix)`、`c = (gid / suffix) % total_dim`、`s = gid % suffix`，再按累积和定位输入 `i`（`cum_i <= c < cum_i + ds_i`），最终 `src = (p * ds_i + (c - cum_i)) * suffix + s`；`num_inputs <= 0 || suffix <= 0 || total_dim <= 0` 提前 return。push constant 的 `push_constant_1_N` 命名与槽位数保持不变（**未**触碰 P7 的命名迁移）。
- **修复轮追加（质量门复审 I1–I3 / M1–M7 十条，`fb58228f` + `71ad9837`）**：① 宿主 `dim_sizes` 不自洽时收敛到**单一 CPU 回退出口**（`cpu_fallback` lambda）—— 旧式的 `all_gpu = false; break;` 是门禁判断**之后的死赋值**（此后无读取）⇒ 缺 shape/host 的输入会被**静默丢弃**（返回 success、输出仍在 GPU、只拼了前几个输入）；② push constant `[2]` 由**死槽位** `prefix` 改为宿主在**唯一打包点**算出的 `total_dim`，核内 `O(N)` 求和循环与 `dim_size_at()` 一并删除（8 路 `dim_sizes` 改数组字面量）；③ GL/HLSL 变体**拆名**为 `concat_forward_gl` / `concat_forward_hlsl`（`set_shader` 的缓存键只有 `name`，同名会在「不 shutdown 就地切后端」时静默复用另一后端的管线）；④ 3 个此前**空转**的既有用例补 `else` 分支（恒 `from_cpu` 输入 ⇒ 输出 `has_gpu() == false` ⇒ 原对拍整段从不执行）、6 处 `DEBUG_EXPECT_LT(max_diff, …)` 硬化（框架该宏先比字符串 ⇒ `"105" < "1e-05"` 字典序为真、属盲断言）。
- **可复现证据口径（重要）**：只用 **`first_mismatch`（A/B1/B2/B3 = 36/36/3/1）** 与 **`prefix == 1` 用例的 `max_diff = 105`**（`[36]` 期望 36 实得 1）。`prefix > 1` 用例的 `max_diff`（`1287`/`860`/`1005`）**不可复现、不得再引用**：旧式写入判据 `if (gid < acc + chunk)` 的窗口是**全局 `gid`** ⇒ 后段从不写入 ⇒ 读回的是**未初始化缓冲的残留**（随缓冲池/分配器状态变化）；`prefix == 1` 时窗口恰好覆盖全量，故只有 `105` 是确定值。
- **实测**：`test_gpu_concat_layout` **14/14 PASSED**（用例 11 → 14：新增 3 输入全 GPU 用例 = 生产同形 `[2,2,3,3]+[2,3,3,3]+[2,4,3,3]` dim=1，GL + DX12/HLSL 真跑非 SKIP；`took_shader` 断言保证不空转）、`test_gpu_c2f` **22/22**（`dag_fanout` 门禁 loss 轨迹 `max_diff = 1.49012e-08`，与改前逐位相同）、`test_gpu_cpu_benchmark` / `test_gpu_cpu_benchmark_dx12` 各 **2/2**、`test_gpu_training_e2e` **1/1**（`0.247555 → 0.00451149`）、`test_dag_trainer` **6/6**。反例实验：仅回退 GLSL 主体 ⇒ 恰 4 个新 GL 用例红；仅回退 HLSL 主体 ⇒ 恰 2 个 DX12 用例红（证明 HLSL 分支真被执行）。
- **基线移动（30 轮训练末轮 loss）**：CPU `14.4215`（**不变**，CPU 语义未动）/ GL `13.8194 → 14.7069` / DX12 `15.1286 → 15.2509`；首轮 `22.8506` 三后端仍一致；GPU 真实 dispatch `20910` 不变。⇒ **GL 改前「更低」不是更优，而是 concat 静默错值下的假象**（改后 GL 与 CPU 的差距反而缩小）。⚠️ **不得**把「DX12 与 CPU 的差距从 `0.707` 增到 `0.829`」写成「更正确」的证据 —— 差距变大只说明 DX12 侧数值被修正后与 CPU 分离，与「哪个更可信」无关；本轮**不下性能结论**（计时受并发负载污染，仅取数值）。
- **文档同步**：`CONTEXT.md` / `README.md` / `docs/ai_module_dev_log.md` / `docs/开发手册/ai/neural_network/README.md` 的 concat 缺陷状态由「未修」改为「已修 1.14.27」并同步引用数值；复审新发现（非拼接维度不校验、结构性恒等对拍、shader 缓存键只认 `name` 等 6 条）登记进 `docs/compose/plans/2026-09-13-c2f-gpu-forward-backward.md` 的「接续任务」队列。实施细节与完整证据见该计划文件的「P1 实施实况」/「P1 修复轮实况」。

---

## [1.14.26] - 2026-09-16

### 🐛 修复 `Optimizer::add_parameters` 清空语义（此前训练只有拓扑序末位算子在学）

- **根因**：`src/AI/neural_network/training/optimizer.cpp` 的 `add_parameters` 首行即 `params_.clear(); state_.clear();`，而 `DAGTrainer`（`dag_trainer.cpp:301-302`）与旧 `Trainer`（`trainer.cpp:169-175`）都在算子上**循环调用**它 ⇒ 每次调用都把上一次的登记清掉 ⇒ 循环结束后 `params_` 只剩**拓扑序末位算子**的参数（YOLOv8 上即 backbone/neck 全不学习、几乎只有 DETECT 头在拟合）
- **修法**：改为**累加注册**语义（删除 `clear()` 两行、保留逐项 null 检查与 `push_back`），并同步 `optimizer.h` 的**使用约定 + 接口注释**，把「可多次调用、既有登记不清空」写进契约；两个调用点（`dag_trainer.cpp` / `trainer.cpp`）**零改动**即被一并修好；**未**新增 `reset_parameters()` —— 开工前 `grep -rn "add_parameters" src include tests` 复核，无任何调用方依赖「清空」语义（YAGNI）
- **验收（原判据已证伪，改用两条）**：原判据「`test_gpu_training_e2e` 的 loss 必须随轮次变化」**零区分力** —— 该图链实为 `dense1→relu1→dense2`，拓扑末位是**带参**的 `dense2` ⇒ 修复前后 loss 本来就在动（`0.247555 → 0.00450787`）。改用：① **算子级直接断言**（`test_optimizer` 新增用例：同一 `Optimizer` 连续两次 `add_parameters` ⇒ 两个参数都更新）；② **无参末端图的端到端旁证**（`test_dag_trainer` 新增用例：纯 CPU 的 `dense1→relu1`，拓扑末位 `relu` 语义无参 ⇒ 修复前 loss 与权重**双逐位不变**）。两条判据均满足「修复前红 / 修复后绿 / 反例实验红」三态闭环
- **实测**：`test_optimizer` **9/9**、`test_dag_trainer` **6/6**、`test_gpu_c2f` **22/22**（loss 轨迹 `max_diff = 1.49012e-08`，即 1.14.24 记录的 `2.98e-08` 在「全部参数参与更新」后的重测值）、`test_gpu_cpu_benchmark` / `test_gpu_cpu_benchmark_dx12` 各 **2/2**
- **基线移动（重要）**：`test_gpu_training_e2e` 由 `0.247555 → 0.00450787` 变为 `0.247555 → 0.00451149`；三后端 benchmark 末轮 loss 由「三后端 4 位小数同为 `14.2169`」变为 **CPU `14.4215` / GL `13.8194` / DX12 `15.1286`** ⇒ 旧基线数值与「三后端同值」旁证一并失效
- **副作用三件套（作用域由「末位算子」扩到「全部参数」）**：① `max_grad_norm` 现由**全网**梯度范数参与计算裁剪比例（`Optimizer` 本就声明为全局裁剪，此前因注册表只剩末位算子而被架空）；② `weight_decay` 的覆盖面扩大到全部参数；③ Adam/AdamW 的 `st.t` / `m` / `v`（时间步与矩估计）同样作用于全部参数。⚠️ 其中「`max_grad_norm` 此前几乎不触发」属**未验证推断**（旧口径是否触发取决于末位算子自身的梯度范数，未实测）⇒ **不得**当作已证事实引用
- **对下一位排查者的提示**：本项目仍挂着未结的「GPU 多图大 batch 收敛震荡」（见 `CONTEXT.md`「已知问题」）—— 梯度裁剪与权重衰减的**作用域**恰在同一窗口发生变化，勿把该窗口前后的数值/收敛差异全部归因于 GPU 链路
- **文档同步**：`CONTEXT.md` / `README.md` / `docs/ai_module_dev_log.md` 的缺陷状态与引用数值同步为本节口径；实施细节与完整证据（含反例实验）见 `docs/compose/plans/2026-09-13-c2f-gpu-forward-backward.md` 的「P0 实施实况」

---

## [1.14.25] - 2026-09-15

### 📋 神经网络分支架构审查 + 下一步路线图

- **架构审查**（仅 `AI/neural_network/` 分支，旧 `AI/network/` 已停止维护）：
  - 当前定位：**单任务 CNN DAG 训练框架**，YOLOv8 目标检测
  - 已完善：DAG 构建 + 算子注册表 + CompositeOperator + GPU/CPU 混合数据流 + GPU 常驻前向/反向 + 训练流水线 + 静默回退可见化
  - MoE（Mixture of Experts）：**0%**，无 Expert/Gating/Router/LoadBalancingLoss
  - 多任务学习：**0%**，`NetworkConfig` 只支持单 loss，无多梯度回传
  - 混合架构（CNN+Transformer）：**~25%**，布局抽象 + 适配器骨架已就位，但缺 LayerNorm/FFN/PE/Dropout/Residual 等 Transformer 标准组件，且 Attention 无 GPU 实现
- **下一步路线图**（优先级：混合 > 多任务 > MoE）：
  - **P1 混合架构完善**：补齐 Transformer 组件（LayerNorm/FFN/PE/Dropout/Residual）→ TransformerBlock 复合算子 → Attention GPU 加速 → 混合管线配置示例与测试
  - **P2 多任务学习**：扩展 `NetworkConfig` 支持多 loss + 多 head + 任务权重 → `DAGTrainer` 多梯度回传 + 辅助监督点
  - **P3 MoE 架构**：Expert/Gating/TopK Router 算子 → MoELayer 复合算子 → Load Balancing Loss
- **文档更新**：`docs/ai_module_dev_log.md` §18、`CONTEXT.md` 新增架构审查节 + 待完成路线图

---

## [1.14.24] - 2026-09-15

### 🚀 C2f 复合算子 GPU 前向+反向 + DAGTrainer 反向设备感知路径 + 静默回退可见化

- **新增两个配置驱动 GPU 原语**：`_channel_slice`（通道区间拷贝，区间外置零）与 `_elementwise_add`（`out = a + b`，非有限值置 0 —— GPU 加法 shader 自带 `isnan/isinf → 0`），经 registry 注册、`create_sub` 构造，**不加入 `subs_`**（避免污染 `parameters()`/`init_params`/`sync` 的遍历语义）
- **`GpuOperator` 新增 `backward_gpu_tensor`**（GPU 张量进出，梯度不出 GPU）：conv2d / batch_norm / silu 已实现；`C2fOperator` 改为 `CompositeOperator + gpu::GpuOperator` 多继承并实现 **GPU 驻留前向与反向**（cv1 → chunk → bottleneck → cat → cv2 全链子算子委托，唯一 CPU 边界是参数梯度）
- **`DAGTrainer::backward_once` 新增「GPU 常驻反向路径」**（设备一致性契约）：GPU 算子读上游梯度优先取 GPU 数据（零传输）→ 缺失则自行从 CPU 侧上传一次 → 两侧皆无则落到既有 CPU 路径（不静默 continue、不报错）；CPU 侧取值改 `get_as_cpu`（CPU 优先、缺失从 GPU 取回）；新增「权威标记」与 `TensorRouter::erase_cpu`（**单一权威**：GPU 权威写回必须让 CPU 侧失效 —— 否则 `get_as_cpu` 优先命中残留旧值 ⇒ 静默少累加/丢梯度）
- **静默回退可见化（S7）**：新增 `include/AI/neural_network/compute/gpu_path_telemetry.h` + 同名 `.cpp`，按 **(算子, 类别)** 去重、**首次 `_war` 打印 + 其后仅在 2 的幂次提示**（对数级日志）；埋点 5 类：conv2d / batch_norm / silu 的 `forward_device` 失败回落、**`C2fOperator` 内部的 `if (!want_gpu)` 回退**（DAG 层观察不到的盲区）、框架层（`dag_trainer.cpp` 4 处 + `inference_engine.cpp` 2 处）。控制流零改动，且计数可被测试断言
- **验证**：`test_gpu_c2f` 由 12 → **22 个用例**（含 fan-out DAG 的 CPU vs RHI 运行时门禁：计数门 `gpu_resident_backward_attempts("conv2d") == 64` + loss 轨迹 `max_diff < 1e-4`，并已用两次反例实验证明其区分力）；GL benchmark `GPU 真实 dispatch 次数` **11190 → 20910（+87%）**，同一次测量中 CPU 30 轮 loss `22.8506 → 14.2169` 与改动前逐位相同（CPU 路径零回归）；回归 `test_dag_trainer` 5/5、`test_yolov8_loss` 15/15、`test_gpu_training_e2e` 通过
- **口径修订**：原记录「1.14.20 训练 CPU/DX12 loss 均 22.8506→14.2169」曾被当作 GPU 链路通过的依据 —— **两端 4 位小数完全相同恰是 GPU 未有效参与的旁证**，不再作为证据；改用「dispatch 计数 / GPU 利用率上升 + 端到端优于 CPU + loss 稳定下降」口径。端到端性能复测由使用者空闲时执行
- **本轮实测发现的两个既有缺陷（① 1.14.26 已修、② 1.14.27 已修；已登记 CONTEXT「已知问题」与计划台账）**：① `Optimizer::add_parameters`（`optimizer.cpp:20-22`）每次调用都 `params_.clear()`，而 `DAGTrainer` 在算子上**循环调用**它（`dag_trainer.cpp:301-302`）⇒ **只有拓扑序末位算子的参数被更新**，且任何 loss 轨迹门禁都无法观测上游参数梯度错误 —— ✅ **已修（1.14.26，实现提交 `3d451ede`，见上方 [1.14.26] 节）**；② Concat 的 GPU 前向（**全部输入在 GPU** 时走 shader）静默算错值（`gpu/shaders/concat_shader.h:74` 的 `row * prefix + col`，实测 `max_diff=105`；⚠️ 当时记的「正确式应为 `row * suffix + col`」只在 `prefix == 1` 时成立）—— ✅ **已修（1.14.27**，实现 `382782b9` + 修复轮 `fb58228f`/`71ad9837`，见上方 [1.14.27] 节**）**

---

## [1.14.23] - 2026-09-15

### ⚡ CV ORB 封装优化重构（OrbDetector 复用实例 + 均匀网格 + CLAHE/LSD + FLANN 匹配）

- **新增 `OrbDetector` 类**（`include/CV/algo/orb.h` / `src/CV/algo/orb.cpp`）：内部复用 `cv::ORB` 实例与灰度 Mat 缓冲（`gray_buf_`），适合逐帧调用（避免每帧重建检测器）；构造函数接收 `OrbConfig`；类名驼峰、函数/变量蛇形
- **`OrbConfig` 参数最大化穿透并面向低纹理 + 均匀遍布调优**：`fast_threshold` 默认 20→10；新增 `score_type`（`cv::ORB::ScoreType`，默认 HARRIS）；新增 `uniform_grid=true` / `uniform_grid_cell=32` 网格分桶均匀筛选（桶内 response 降序 + 贪心 NMS，替代原 O(K·M) 全局 NMS，特征点不扎堆）
- **配置驱动可选功能（默认关闭零开销）**：`clahe_clip > 0` 启用 CLAHE 预处理（低纹理检出增益，`clahe_tile` 默认 8）；`enable_lsd=true` 启用 LSD 线特征检测（OpenCV 4.5.4+ 主库，仅输出线段不含描述子，`OrbResult` 新增 `line_segments` 字段 `std::vector<cv::Vec4f>`）
- **遮罩穿透**：`detect_and_compute` / `detect` 新增 `mask` 参数（默认空 = `noArray`）
- **新增 `orb_match_flann(desc1, desc2, ratio_thresh=0.75f)`**：FLANN + LSH 索引近似最近邻匹配（LshIndexParams 12/20/1，要求 CV_8U 描述子，KNN k=2 + Lowe ratio test），大规模特征时优于 BFMatcher
- **日志去重**：`OrbDetector` 记录 `last_logged_count_`，仅检出数量变化时打印 `MES::_log`，避免逐帧刷盘
- **向后兼容**：便捷自由函数（`orb_detect_and_compute` / `orb_detect` / `orb_match` / `orb_match_good`）保留原签名（cfg/mask 带默认值），内部转发 `OrbDetector`；`examples/大庚剑阵` 单参调用无需改动
- **测试扩充**（`tests/cv/test_cv_orb.cpp`）：新增合成低纹理图基准（检出数、耗时、4x4 网格覆盖均匀性统计）、CLAHE+LSD 配置验证、三种匹配（BF/good/FLANN）一致性验证、复用实例 10 次调用稳定性验证；摄像头演示改用 `OrbDetector` 复用实例
- ✅ **验证**：MSVC Release 编译通过；`test_cv_orb` 运行通过（默认配置稳定检出、BF=good=16、FLANN=15、复用实例 10 次结果稳定）；`examples/大庚剑阵` 编译通过无改动

---

## [1.14.22] - 2026-09-13

### ✨ CV 模块全量重构（CV_frame → CV）

**重构目标**：将 `CV_frame` 模块从 header-only + 命名混乱 + 裸指针状态重构为统一命名规范、头源分离、`result<T,E>` 错误处理、RAII 内存安全的规范化子库。

#### 模块结构（13 个 Task）

| 子模块 | 目录 | 说明 |
|--------|------|------|
| 入口 | `CV/cv.h` | 聚合所有子模块公共头文件 |
| 错误码 | `CV/error.h` | `cv_error` 枚举（success=0 起始） |
| Concepts | `CV/concepts/` | ReadableImage/ContiguousImage/GpuImage/CvMatAdapter |
| Scaling | `CV/scaling/` | Lanczos 插值 + CAS 锐化 + 图像缩放（Mat 层 + Concept 泛型层） |
| Interpolation | `CV/interpolation/` | 光流法帧插值 + 场景切换检测 |
| Hash | `CV/hash/` | aHash/dHash/pHash/颜色直方图 + 数据库 CRUD + 素材库 |
| GPU | `CV/gpu/` | RHI OpenGL/DX12 compute shader 后端 |
| Camera | `CV/camera/` | CameraBase + RgbCamera（OpenCV VideoCapture） |
| Capture | `CV/capture/` | ScreenCapture（DXGI Desktop Duplication）+ ComPtr RAII |
| Algo | `CV/algo/` | Felzenszwalb 图像分割 + ORB 特征检测 |
| IO | `CV/io/` | stb_image load/save |

#### 关键变更

- **命名规范**：类名 CamelCase（`GpuBackend`/`RgbCamera`/`ScreenCapture`）、函数 snake_case、成员 `m_` 前缀、命名空间 `CV::子模块`
- **错误处理**：所有公共 API 返回 `mylib::result<T, cv_error>`，不抛异常
- **双层 API**：Mat 层（.h 声明 + .cpp 实现）+ Concept 泛型层（template inline）
- **头源分离**：所有非 trivial 函数从 header-only 拆为 .h + .cpp（含 659 行 screen_capture）
- **内存安全**：裸 `new/delete` → `unique_ptr`（RgbCamera）；D3D11/COM 裸指针 → `ComPtr<T>` RAII（ScreenCapture）
- **删除**：`include/CV_frame/` 整目录、`src/CV_frame/`、`src/cv_frame_gpu/`、`yolo/`、`stb_image_frame/`
- **ORB 新增**：`CV::algo::orb_detect_and_compute`（含 NMS 后处理）、`orb_match`、`orb_match_good`（Lowe ratio test）
- **大庚剑阵集成**：摄像头预览插入 ORB 特征检测标注（`drawKeypoints` 绿色关键点）

#### 测试

| 测试 | 用例数 | 结果 |
|------|--------|------|
| test_cv_scaling | 5 | ✅ PASSED |
| test_cv_hash | 4 | ✅ PASSED |
| test_cv_interpolation | 3 | ✅ PASSED |
| test_cv_algo | 2 | ✅ PASSED |
| test_cv_orb | 1（交互演示） | ✅ PASSED |
| test_cv_io | 1 | ✅ PASSED |
| **合计** | **16** | **100% PASS** |

#### 文件变更统计

- 新建：28 个文件（19 头文件 + 9 源文件 + 6 测试）
- 删除：52 个文件（旧 CV_frame 整目录 + yolo + stb_image_frame + 旧测试）
- 净减少：~7000 行（删除冗余 header-only + yolo 冗余代码）

---

## [1.14.21] - 2026-09-13

### ✨ WindowUI 原生控件扩充（color_picker / image_popup）+ 事件链路修复 + 大庚剑阵原生 UI 重做

- **新增 `control::color_picker`**（`include/UI/Window/control/model/color_picker.h`）：HSV 选色控件（色相环 + SV 方块 + 预览条），纯图元绘制后端无关；`on_change(h,s,v)` 实时回调，`hsv_to_rgb` 公开静态工具；源自大庚剑阵手绘调色盘下沉
- **新增 `control::image_popup`**（`include/UI/Window/control/model/image_popup.h`）：弹出式图片窗口（标题栏 + 关闭按钮，图片等比缩放 fit 居中）；`set_image_rgb/rgba` 喂图，内部 rgba8 纹理尺寸变化才重建、否则整块 `update_data`（相机实时帧每帧一次上传）；`on_close` 回调，仅隐藏可复用；两者均已注册进 `scene.h` 工厂与 `control_type` 枚举
- **修复 标题栏吞左键抬起事件**（`src/ui_core/window_titlebar.cpp`）：原实现对全窗口 `mouse_button_up` 无条件返回 true，导致内容区所有按钮 `on_click` 永远无法触发（滑块等 down/move 驱动控件不受影响）；现仅在标题栏实际参与交互（拖拽/自身按钮按下）时消费
- **修复 label 默认不透明背景**（`include/UI/Window/control/model/label.h`）：`apply_theme_defaults` 把 `a==0` 透明哨兵回填为不透明主题背景色；现渲染前判定是否显式设置过背景，默认完全透明（`bg_color` 半透明文本 alpha 混合本就支持）
- **canvas 默认不消费鼠标事件**（`include/UI/Window/control/canvas.h`）：canvas 是被动绘制面，避免整块画布吞掉点击遮挡同 scene 其他控件；交互需求仍走 `set_on_event` 自行消费
- **标题栏按钮符号加宽**（—/□/× 线宽 2→3、尺寸加大）：GL 后端下 1~2px 图元因半像素对齐丢失（见反模式 23）
- **examples/大庚剑阵 原生控件重做**：HUD 全部改用原生 label/button/slider/color_picker（手绘 overlay 层删除）；动画本体保留 canvas 模式 B（`sw_framebuffer`）；新增「摄像机」按钮——扫描设备（VideoCapture 0~5 探测）→ 设备列表 → `CV::RGB_Camera` 采集（线程池驱动）→ `image_popup` 实时预览（BGR→RGB）；CMake 新增 `mylib_CV` 依赖
- **examples/大庚剑阵 摄像机扫描异步化**：设备扫描投递线程池后台执行，点击「摄像机」立即展开列表区域不阻塞 UI，主循环轮询完成标志并驱动「扫描中...」转圈动画；扫描结果缓存（`cam_devices` + 互斥保护），设备列表新增「刷新」按钮触发重新扫描
- ✅ **验证**：示例编译通过、运行 5 秒无崩溃；控件点击/拖动/悬浮链路经合成事件诊断程序与真机验证

---

## [1.14.20] - 2026-09-13

### 🐛 神经网络 DX12 批处理悬垂缓冲崩溃修复（Access violation - no RTTI data!）

- **现象**：`test_gpu_cpu_benchmark_dx12` 训练与推理两端均在首个 forward 的批尾提交处崩溃，测试框架捕获为 `Unexpected exception: Access violation - no RTTI data!`——实为 MSVC `std::__non_rtti_object`，由 `dynamic_cast` 作用在**已析构对象**上抛出，并非空指针解引用
- **根因（实证定位）**：批处理录制模式下 `compute_shader_dispatcher::record_batch_dispatch()` 把 `bound_storage_buffers_`（**裸 `buffer*`**）快照进**延迟执行**的 lambda；而神经网络分支的 GPU 缓冲经 `compute_context::create_gpu_buffer` → `dx12_device::create_staging_buffer` **直接创建、不经任何缓冲池**，由算子局部 `GpuTensor` 的 `shared_ptr` 独占。算子返回后缓冲对象即被 `delete`，批尾（`end_batch_submit()` 或批内 `flush_batch_if_active()`）执行 lambda 时 `dx12_command_buffer::uav_barrier(buffer&)` 内部的 `dynamic_cast<dx12_buffer*>` 打到悬垂内存 → 抛异常。异常随后逃逸整个前向（`ensure_descriptor_set()` 位于 `dispatch()` 的 `try` 块之外，见"可考量"①）
- **定位证据**（临时打开 `_log` 级日志 + 析构插桩，单次运行内地址对齐）：`uav_barrier enter buf=…E2A9550` 之后立即崩溃，而同一运行中更早已有 `DX12_Staging_Buffer DESTROY this=…E2A9550`——该对象在批尾执行前就已被销毁
- **修复**（`include/rhi/compute_shader.h`，+15/-1）：新增 `bound_storage_buffer_owners_`（`std::vector<std::shared_ptr<buffer>>`），`bind_buffer()` 的 `shared_ptr` 重载在登记屏障目标的同时登记强引用；`record_batch_dispatch()` 快照该强引用集合并捕获进批 lambda，使被引用的 storage buffer **存活至本批执行结束**（同时保证描述符堆中引用的 GPU 资源仍然有效）；`create_and_bind_descriptor_set()` 中随 `bound_storage_buffers_` 一并清空
- **约束**：仅 `shared_ptr` 绑定具备共享所有权可保活；经 `unique_ptr` 绑定者无共享所有权，其批内生命周期仍须调用方自行保证（当前 AI 各路径均走 `shared_ptr` 重载：`gpu_forward_dispatcher` / `gpu_backward_dispatcher` / `Compatible/gpu_dispatch`）
- ✅ **验证**：`test_gpu_cpu_benchmark_dx12` **2/2 PASSED**（修复前两端必崩，exit 0）——训练 CPU/DX12 loss 均 22.8506→14.2169（两后端末轮完全一致），推理融合开/关 GPU/CPU 输出 `max_diff=0.000000`，DX12 真实 dispatch 2250/3450/4650 全部成功；GL 侧回归 `test_gpu_cpu_benchmark` **2/2 PASSED**（`max_diff=0.000000`，覆盖共用的 `compute_shader.h` 批处理路径）；`examples/yolov8_demo` 编译链接通过
- **可考量（本次未改动）**：① `ensure_descriptor_set()` 位于 `dispatch()` 的 `try` 之外，任何构造期异常都会中断整个前向而非降级为 `result.error_message`；② 神经网络分支 DX12 全程未使用 `dx12_buffer_pool`（日志无 `<DX12_Buffer_Pool>`），与 GL 侧"池化 + 延迟退役"模型不对称——这是本次悬垂问题得以出现的结构性背景，也是后续对齐方向

---

## [1.14.19] - 2026-09-12

### 📊 神经网络显存监控 + RHI GL 错误捕获链路 + batch=16 大图回归

- **compute_context 接入显存监控**（实现位于 `compute/compute_context_vram.cpp`，GPU 专属编译单元——仅该 TU 引入重量级 GL 头，避免 CPU 侧包含者被拖入 GL 依赖）：新增 `query_vram(vram_info&)` 经 `gl_vram_monitor` 查询；GL 后端 `GL_NVX_gpu_memory_info` 扩展 → DXGI 回退 → 均不可用返回 false；DX12 真实查询挂起，当前返回不可用。`shutdown()` 转发 `release_vram_monitor()` 释放监控器
- **大缓冲分配可观测**：`create_gpu_buffer` 分配 ≥64MB 大缓冲时以 `_log` 级别写盘记录缓冲大小与当前显存水位（used/total MB）；分配失败（显存不足）时以 `_war` 级别输出请求大小 + 显存水位
- **RHI GL 错误捕获与传递链路**：`gl_command` dispatch 前后 `glGetError` 错误转译记录（仅错误路径附带查询各维 `GL_MAX_COMPUTE_WORK_GROUP_COUNT` 上限，辅助定位 0x0501 组数越界类错误）；`gl_descriptor_set` 绑定前置校验；错误文本写入线程局部状态，经 `take_last_error()` 传播至 `compute_shader_dispatcher` 的 `result.error_message`
- **新增回归测试 `yolo_first_layer_batch16_tile`**（`tests/ai/neural_network/test_gpu_conv2d_gemm.cpp`）：B=16、640×640、S=2 首层 conv GEMM（col 单块约 64MB，修复前全量分配约 1.7GB 必炸），核显上 GPU 前向成功、与 B=1 CPU 前向抽样对拍一致——确认 batch=16 大图崩溃已由 1.14.18 切分保护修复

---

## [1.14.18] - 2026-09-12

### 🛡️ 神经网络 GPU 大图切分保护（设备限制感知）

- **RHI device_info 扩展**：新增 `max_compute_work_group_count[3]` 与 `max_storage_buffer_size` 字段；GL 后端真实查询（`GL_MAX_COMPUTE_WORK_GROUP_COUNT` / `GL_MAX_SHADER_STORAGE_BLOCK_SIZE`），DX12 暂填保守默认（真实查询挂起待办）
- **compute_context 设备限制缓存**：新增 `device_limits()` / `max_tile_elements()`（按 SSBO 上限换算单 tile 元素预算，查询失败时 16M 元素兜底），供调度层统一取用
- **conv2d GEMM 路径大图保护**（`src/AI/neural_network`）：col 缓冲从全量 `R * S_total` 一次性分配改为单 tile 复用分配；切分预算按设备限制推导（不再硬编码）；dispatch 组数按 `max_compute_work_group_count` 夹紧。目标：修复 YOLOv8 batch=16 大图 GL 下 `0x1281`（GL_INVALID_VALUE）嫌疑
- **im2col/GEMM shader 适配**：col 索引改为块内局部 stride（配合单 tile col 缓冲布局）；`CompositeOperator::subs_` 访问权限由 private 放宽为 protected（供复合算子子链 GPU 委托访问）

---

## [1.14.17] - 2026-09-12

### ⚡ 神经网络 GPU 权重驻留缓存（DAG 路径零重传）

- **Parameter 版本号**（`basic/parameter.h`）：新增 `version()` / `touch()`，优化器 `dec_inplace` 每次更新递增版本号，作为 GPU 权重缓存的置脏信号
- **Conv2d GPU 权重驻留**（`operators/conv2d_operator.cpp`）：新增 `ensure_params_on_gpu()`，权重/偏置常驻 GPU；版本号、尺寸、布局均未变时零重传，仅优化器更新后重传一次。direct 路径与 GEMM 路径均接入
- **Dense GPU 权重驻留**（`operators/dense_operator.cpp`）：同上，`forward_gpu_impl` 不再每次前向重新上传权重
- **对外接口**：两算子新增 `invalidate_gpu_param_cache()`，供绕过 `dec_inplace` 直接改写权重（如外部加载）的场景显式置脏
- **收益**：推理时每层卷积权重（MB 级）每帧重传 → 仅上传一次；训练时每个优化器步长重传一次（此前每样本每层均重传）
- **BatchNorm 训练态零下载**（`operators/batch_norm_operator.cpp`）：GPU 训练前向不再强制下载 mean/var/x̂（消除批量录制批内同步点）；统计驻留 GPU 成员缓冲，GPU backward 直接绑定复用（x̂/mean/var 零重传）；CPU 反向缓存改为回退 CPU backward 时惰性下载一次（`ensure_cpu_backward_cache_from_gpu_stats()`）
- **修复 Dense GPU backward 既有缺陷**（`operators/dense_operator.cpp`）：GPU 前向 from_gpu 链路未填充 `cached_input_` 导致 backward 必然失败回退 CPU 且读空缓存报"梯度形状不匹配"。修复：① backward 优先复用前向 GPU 输入缓存（零重传，batch 从驻留缓冲推算）；② 新增 `sync_cpu_backward_cache_from_gpu()` 惰性重建 CPU 缓存；③ 前向有 host 镜像时填充 `cached_input_`（与 conv2d 模式一致）
- **SPPF 整链 GPU 驻留前向**（`operators/sppf_operator.cpp`）：继承 `GpuOperator`，`forward_device` 逐子算子委托（conv/bn/silu/maxpool/concat 各自 GPU 核），分支驻留（x0 GPU 缓冲同供 mp1 与 concat，零传输），整链无 GPU→CPU 断流；`sync_cpu_backward_cache_from_gpu()` 下载 x0..x3 并遍历子算子重建 CPU 反向缓存（GPU backward 仍走 CPU 回退路径，行为不变）。C2f 待 GPU 通道切分 shader 后再做
- ✅ **验证**：编译通过；test_gpu_batch_norm 3/3、test_gpu_dense 2/2、test_gpu_training_e2e 通过（loss 0.2476→0.0045，450 dispatch）、test_yolov8 5/5（gl_train 含 SPPF GPU 链）、test_gpu_data_flow 5/5、test_yolov8_variant 4/4；test_gpu_cpu_benchmark 对拍验收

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
