# My_lib 项目上下文

C++ 工具库，含 AI 网络、RHI 渲染、Audio 音频、CV 视觉、兼容层、UI 六大模块。

## 当前状态

| 维度 | 状态 |
|------|------|
| 最新版本 | 1.14.34 (2026-09-22) |
| 活跃开发 | **灵枢 · AI 桌面助手示例（1.14.33）**：`examples/灵枢` 已从 UI 骨架升级为可运行的 AI 聊天客户端。接入 `AI::llm` 多后端框架（OpenAI/Anthropic/MiMo/LMStudio），`llm_chat_service` 实现 `chat_service` 接口替换 stub；模型选择器（向上弹出滚动列表 + "连接新 API" 配置弹窗）；对话持久化（`chat_history.json` + `res/message/chat/` 文件）；API 配置持久化（`api.config`）；中文输入（IME）+ Ctrl+V 粘贴；气泡动画。**库级修复**：`llm_http_client` 新增 `set_default_header()`（修复所有后端缺失 Authorization 头）、`sdl2_event_converter` 补 `convert_sdl_modifiers()`（修复修饰键丢失）、`text_input` 新增 Ctrl+V 粘贴。**后续修复（2026-09-18）**：① 配置/持久化路径（api.config / chat_history.json / 对话记录文件）改以 `file::get_executable_path().parent_path()`（`include/file/path.hpp`）定位 exe 所在目录（原 `current_path()` 在非工作目录启动时定位错误）；② **LLM 后端惰性构建（架构决策）**——`init()` 不再创建 client，新增 `ensure_client()`：动态切换模型/API 配置**不立即重建**，仅当 `send_message` / `list_models` 触发且（client 未构建 或 当前模型与上次构建模型不一致）时才重建（`built_model_` 记录构建时模型，`reconfigure` 仅更新配置并置空 `built_model_`）；app.cpp 移除初始化失败回退 stub，对话服务始终使用真实 `llm_chat_service`；③ 模型下拉修复：列表项按钮注册进 scene（原裸 `new control::model` 未注册，不渲染不响应），展开时实时 `list_models()` 拉取模型列表。**流式输出（2026-09-18）**：`chat_service` 新增 `send_message_stream` 虚函数（默认 nullopt）+ `stream_callbacks`（on_reasoning/on_content 增量回调）；`llm_chat_service` 经 AI 库 `chat_stream`（SSE）实现，`reasoning_budget>0` 开启思考链（OpenAI→`reasoning_effort` 等），按 `delta.reasoning_content/delta.content` 区分思考过程与真实回复、仅回复落盘；对话视图新增「思考」切换按钮（任务/Claw 不显示）+ 流式气泡机制（思考行灰色小字/正文正常样式）+ 约 10fps 限频回投。**消息区滚动 + 思考折叠（2026-09-18）**：UI 库新增 `control::model` 可选裁剪矩形（`set_clip_rect`/`clear_clip_rect`，渲染压入/弹出 scissor）与 `scene` 公共滚轮兜底 `on_wheel`（控件未消费滚轮时调用，返回 true 即消费）；`window_manager::create_window` 创建窗口前 `SDL_SetHint(SDL_HINT_IME_SHOW_UI, "1")`（修 Windows 下 SDL2 候选窗不显示）。灵枢对应接入：气泡布局 `msg_scroll_` 偏移滚动 + 气泡经裁剪矩形限制在消息区内（修气泡覆盖输入框）+ `app.cpp` 注册 `on_wheel` 路由当前视图 `chat_area`（对话/任务/Claw）+ 新消息/流式更新自动钉底；流式气泡思考区折叠头按钮（折叠态跟随上一气泡，折叠仅显示最后 4 行、流式期间动态摘取最新 4 条）。**里程碑（规划）**：完善 declarative 层（ui_node 仅 5 种节点且未经验证）、技能/知识库数据接入 |
| 搁置示例 | `my-cloud`（功能未完善，待底层稳定后恢复） |
| 已知问题 | **GPU 多图大 batch 收敛差距待最终验证（1.14.15）**：梯度断链已修复，但多图大 batch 下 loss 仍有明显震荡，与 CPU 的绝对收敛差距需用全量 237 图验证（4 图样本方差大，任何方案都会震荡）；`conv2d_forward_dx.h:124/238` 与 `gl.h:248`（时点 `86655b41` 实测三处均仍成立）遗留 3 处 "ReLU6" 过时注释（代码已是普通 ReLU）；**DX12 批处理链路两处可考量（1.14.20 未改动，候选后续项）**：① `ensure_descriptor_set()` 位于 `dispatch()` 的 `try` 之外，任何构造期异常都会中断整个前向而非降级为 `result.error_message`；② 神经网络分支 DX12 全程未使用 `dx12_buffer_pool`（日志无 `<DX12_Buffer_Pool>`），与 GL 侧"池化 + 延迟退役"模型不对称——这是本次悬垂问题得以出现的结构性背景，缓冲生命周期目前依赖批 lambda 的 `shared_ptr` 快照保活，经 `unique_ptr` 绑定者仍须调用方自保。**1.14.24 新增两条既有缺陷（详见「待完成/已知问题」）**：① `Optimizer::add_parameters` 每次 `params_.clear()/state_.clear()` 而 `DAGTrainer` 按算子循环调用 ⇒ 只有拓扑序末位算子的参数被更新（训练本身是坏的）—— ✅ **已修（1.14.26，实现提交 `3d451ede`）**：改累加注册语义（删 `clear()` 两行）后，副作用三件套（`max_grad_norm` 改由**全网**范数计算裁剪比例、`weight_decay` 覆盖面、Adam/AdamW 的 `st.t`/`m`/`v`）作用域由「末位算子」扩到**全部参数**（其中「此前几乎不触发」为**未验证推断**），基线随之移动（`test_gpu_training_e2e` `0.00450787 → 0.00451149`；三后端 benchmark 末轮 CPU `14.4215` / GL `13.8194` / DX12 `15.1286`，原为三后端同值 `14.2169`）；原验收判据 `test_gpu_training_e2e` **零区分力**，已换两条判据（算子级两次 `add_parameters` 断言 + 无参末端图）；② `Concat` 全 GPU 输入时前向静默错值（`concat_shader.h:74/:156`，实测 `max_diff=105`）—— ✅ **已修（1.14.27**，实现 `382782b9` + 修复轮 `fb58228f`/`71ad9837`，见「待完成/已知问题」与 CHANGELOG `[1.14.27]`**）**；**并更正 SPPF 记录**：1.14.17「SPPF 整链 GPU 驻留前向」在 1.14.24 实测为**实践上的死代码**（内部 MaxPool 按 `(k,1,k/2)` 构造，而当时的 `MaxPoolOperator::gpu_kernel_supported()` 仅认 `(2,2,0)` ⇒ 生产链恒静默回退 CPU；行号与时点见「待完成/已知问题」）—— ⚠️ **该定性已于 P4（`d33fa98b`，2026-09-18）被推翻**（门禁放宽为恒真 + 非 2x2 走通用核 ⇒ 该链**转活**；源自该提交信息自述，本轮未复跑）⇒ 就本项定性而言，现存限制改由「SPPF 无 `backward_gpu_tensor` ⇒ 反向仍回退 CPU」承担（DX12 侧另有 D5）。其余为既有问题：`test_theme_animation` 窗口动画 crash（未改动）、DX12 GLSL→HLSL 翻译器不完善（X3000，DX12 一律直接写 HLSL）、batch=8/16 显存容量超 8GB、缓冲池存储替换残留 ~40MB/轮、test_gpu_data_flow/test_yolov8 退出期 teardown 栈溢出为既有问题。**1.14.34 池化反向全链路（实现 `29b00426` + 修复轮 `6510b342`）**：P3 本体修掉「GLSL 反向核裸 `atomicAdd(float)` 编译失败」+「GPU 前向不写输出几何 ⇒ 反向 dispatch 0 组返回 success 的全零梯度 / AvgPool 整数除零」+「GPU 前向后沿用陈旧 CPU 反向缓存」+ 两个算子新增 `backward_gpu_tensor`（`test_gpu_pooling_backward` 3P/6F/1C → **15/15**）。修复轮再补四项：① **B（guard-only）MaxPool 反向「驻留输出缓存同源」守卫**（`gpu_operator.h:78/:81/:85` 的「先写输入缓存、输出缓存只在成功分支写」单向失效 ⇒ 陈旧 y 定位 argmax ⇒ success + 全零 dX；**可达性为未复现推断**；AvgPool 反向核不绑 y ⇒ 守卫只适用 MaxPool）；② **D 通用前向核零有效元素与 CPU 对齐**（Avg 由 `0/0=NaN`、Max 由 `-FLT_MAX` 改为 `0.0f`；Max 分支不可达 ⇒ 对称修正、零覆盖）；③ **C 顺手修 D4：HLSL 池化反向 CAS 三参 → 四参**（真机 DX12 不再报 `X3013`，编译阻塞解除）；④ A 诚实性修正（「两侧语义现已同构」假命题、台账口径、空断言、GL 探针前置校验）。**新登记 D5 → ✅ 已修（2026-09-22 gather 化 + 门禁开闸，见「D5 已修」里程碑）**：曾记 DX12 池化反向**编译已通但数值仍错**（真机 `max_diff` 0.993/0.110778）⇒ **P4（SPPF GPU 化）的 DX12 前置仍未成立**。**根因未定（2026-09-18 P3 勘误轮更正）**：已**排除/削弱** ① 值路径损坏（同一 UAV 视图下 `Load/Store` 往返正确）、② 重复派发/线程体重复执行（每线程恰一次 `InterlockedAdd` 得 `asfloat(1)`）；**未判别** CAS intrinsic 在本仓 UAV 描述符下的行为 ⇒ **不得**再写「raw/字节地址视图 × `dx12_descriptor_set.h:379-381` 的结构化 UAV（`StructureByteStride = sizeof(float)`）不匹配**就是**根因」（该组合仍是候选之一；把 `StructureByteStride` 改成 0 的隔离实验改的是**全局**描述符创建、全线红 ⇒ 无法干净归因），缺陷只可表述为「**定位于 CAS 原子路径**」，**不得**写成「专属 `InterlockedCompareExchange` 用法」（源码 CAS 循环逐行复核为教科书式正确）；**`unverifiable` 附注**：「恰好 2×」可能是「**一次 spurious 重试后才收敛**」的固定点 —— 已有可判别假设但**未做**（回读 CAS 的 `out original` 序列或给重试循环加迭代计数）；且探针 B 对「raw 视图是否生效」**零判别力**（字节地址 `idx×4` 与元素下标/4 在数学上给出同一个 `81`）。另：「**修复方向在 RHI 侧、不在 shader 文本内**」**已被证伪** —— 取证轮做了 shader-only 变更（CAS 循环 → 普通 `Load/Store` 读改写，**RHI 未动**），同一几何下 DX12 两条用例 `max_diff = 0 / 7.45e-09`、`20 tests ran / 20 PASSED`；但该证据取自**零写竞争**几何（`36×1=36`、`36×9=324`，每个输入仅一个写者）⇒ 不能推广；RHI 侧 raw 描述符是**充分但非必要条件**，一般重叠窗口下是否存在**正确且原子**的 shader 写法**尚未验证**。载重证据改用 `gpu_maxabs` **恰为 2 倍**（`1.986 = 2 × 0.993`、`0.221556 = 2 × 0.110778`）+ AvgPool `324/324` 全非零且 `first_mismatch = 0`（**不得**用「`n_gpu == 2 × n_cpu` 占满 `144/144`」这类带 epsilon 的非互斥分类桶计数）。五个目标全绿、**既有基线未移动**（`test_gpu_c2f` loss `max_diff` 逐位 `1.49012e-08`） |

## 当前里程碑

| 阶段 | 状态 | 要点 |
|------|------|------|
| **D5 已修：池化反向 gather 化 + DX12 门禁开闸（1.14.34 续，2026-09-22）** | ✅ | `pooling_shader.h` 四个反向着色器改 **gather 式（每输入一线程、无原子）**：MaxPool 覆盖窗口重扫 first-max（与 CPU `val > max_val` 逐位一致，含 ties）后累加 dy；AvgPool 累加 dy/count；累加顺序=(oh,ow) 字典序与 CPU backward 一致。D5 根因（CAS 重试环 `out original` 误判 ⇒ 精确 2×）随原子路径移除；已排除项（double-dispatch/raw 视图/零初始化）存史 shader 头。宿主：`dispatch` 改 `bc*in_h*in_w`、`dx` 改结构化视图（非 raw）、门禁 `pooling_gpu_backward_trusted_on_active_backend()` 改**恒真**。测试：`refused` 用例改写为 `numeric_match`。实测 DX12 Max(5,1,2) **max_diff=0**、Avg(3,3,0) 5.96e-08。回归：pooling_backward **24/24**、pooling_general **20/20**、backward_tensor **18/18**、sppf **4/4**、c2f **22/22**、benchmark_dx12 **2/2**（无「拒绝走 GPU」，dispatch 21810）。**前一轮（存史）**：SPPF 链序/设备下发/TEMP-PROBE/D5 隔离——见下一行。 |
| **SPPF GPU 反向链序 + 设备下发 + DX12 TEMP-PROBE 清理 + D5 隔离（1.14.34 续，2026-09-22）** | ✅ | ① **SPPF `backward_gpu_tensor` 子链顺序**：`cv1/cv2_chain` 写 `{silu,bn,conv}` 却 `k=2..0` 倒走 ⇒ 实际 conv→bn→silu，BN 收 `4*oc` 梯度报「形状不匹配」+ 级联 `run_gpu_backward`「路径不可用」；改正序 `for (auto& sub : chain)` 与 CPU/C2f 一致。② **设备一致性 + 最小传输**：`forward_device` 补 `push_device(slice_op_/add_op_)`（两原语不在 `subs_`，漏下发则反向累加静默走 CPU 返回 CPU 结果）；约束——算子假设前后与自身设备一致（GPU 的 CPU 回退认为自己是 CPU）、仅缺默认数据时自行上下传。③ **DX12 TEMP-PROBE 清理**：删 `dx12_descriptor_set` InfoQueue 全量 `|ERR|` 转储、「Ignoring InitialState」误报源、无条件调试层（恢复仅 `_DEBUG`）、buffer `InitialState`→`COMMON`。④ **D5 隔离 → ✅ 已修（同日后续）**：非重叠 Avg DX12 三态——CAS 重试环精确 2×（162/162）、单次 CAS 正确、Load/Store 正确 ⇒ `InterlockedCompareExchange` `out original` 误判多重试；**不是** double-dispatch / raw 视图 / 零初始化。**修法已落地为方向 A（gather 去原子）**，门禁改恒真，见上方「D5 已修」里程碑。**回归 22 项 GPU 测试全绿**（sppf 4、c2f 22、pooling_backward 24、backward_tensor 18 等） |
| **YOLOv8 单图 TAA 中心门控 + min_iou + 高置信负样本诊断（1.14.34 续，2026-09-22）** | ✅ | `task_aligned_assigner` / `yolov8_loss`：① **预测框中心 ∈ GT** 才可当正样本（`948a3e7d`；曾并发展开插 15 份重复，已清成 1 份）；② 可选 **`min_iou`**（默认 0 关，`c9ac8072`），`assigner_params` 透传；③ **`format_loss` 只读诊断** `pos`/`negHi`/`negMax`（`48c9fddc`）。**排查**：640 方图 train/infer decode 等价（坐标候选 B 排除）；中心已在 GT 外时 `min_iou` 无效；87% 废框 = **`negMax≈0.87` 高置信负样本**（曾正样本、中心漂出后 soft 分残留），**非 TAA 正样本**。**长跑**：500 epoch、**ep300 `negHi=0` `negMax=0.255637`** ⇒ 不改 `÷na`/`cls_loss_on_negatives`/soft 即可压掉。**冻结**：cls `÷tss`、关负样本 BCE、box/DFL×soft、去 DFL 线性旁路。回归 `test_assigner` 10/10、`test_yolov8_loss` 16/16 |
| **RHI GL 绑定镜像隐性绑定路径脱节修复（P5，未发布）** | ✅ | `include/rhi/opengl/`（实现 `c2fc3ec2` + 规格门纯注释轮 `248d5875` + 质量门纯注释/测试自描述轮 `1a69b126`；台账 `f10ad3e8`/`3838dd99`/`5159b80d`）：① **问题**——`gl_bind_state.h` 自述的不变式「所有经由本后端发出的绑定都登记到镜像」被**两条不经 `gl_bind_cached` 的隐式绑定路径**（`gl_texture` 构造函数、`gl_texture::upload_data`：在**当前活跃纹理单元**上裸绑 + 裸解绑为 0）违反 ⇒ 镜像停在旧句柄 ⇒ 后继 `gl_bind_cached` **误判命中而跳过 `glBindTexture`** ⇒ 绑定点实为空且全程报 success（静默错值）。② **修法**——`gl_bind_state.h` 新增 `gl_bind_key`（拼键唯一入口，`gl_bind_cached` 一并改用）/`gl_bind_state_set`/`gl_bind_state_erase_key`/`gl_current_texture_unit`（读 `GL_ACTIVE_TEXTURE`）；`gl_resources.h` 在**「绑」端** `erase_key`（擦除 = 状态未知 ⇒ 后继必然未命中，且不把上下文本地 GLuint 发布进共享 key 空间）、**「解绑」端** `set(…, 0)`（**两端都做**：两端之间有 `to_gl_internal_format`/`to_gl_format`/`to_gl_type` 抛异常点）；只修正 `(texture, target, 当前单元)` **单条目**而**非** `reset_gl_bind_state()`（避免 UI 建纹理/上传贴图热路径上 T15 镜像全量失效）；另 `gl_texture::unbind`/`gl_sampler::unbind` 登记 handle 0（**全仓零生产调用者 ⇒ 预防性**，不得据此宣称曾发生错值）。③ **范围口径**——登记时点（`f69eb13b`）所记「**8 处**绕过路径」经重测实为「**1 处活跃**（`gl_texture` 构造函数；`upload_data` 为同类活路径）+ **零生产调用者**（`readback_pixels`/`generate_mipmaps`/`gl_command.h::copy_buffer_to_texture`/`gl_multi_gpu.h` 两方法，均未动）+ **结构安全**（4 个 `bind`/`unbind` 活调用点实测都在 `gl_bind_cached` **之后** ⇒ `bind()` 未改）」，且 `gl_resources.h` 里 `gl_buffer` 的 **7 组 `glBindBuffer`** 经 Khronos refpage 核实属**非索引**绑定点（「do not directly affect」其 state）⇒ **与镜像无关，未动** ⇒ **不得**写成「修了 8 处」。④ **验收**——新增探针 `tests/rhi/test_gl_bind_state.cpp`（真实 GL 上下文 + 真实 `gl_device`；4 条用例，真值一律取 `glGetIntegerv`；目标 `test_gl_bind_state`，须自行定义 `USE_GLFW` 否则恒真空跑 PASS），三态：未修 `PASSED 0 / FAILED 4` → 修后 **4/4** → 反例（`#if 0` 停用两个写入助手）**恰好 4 条探针红**；回归（**编排者实测**，真机 AMD Radeon 610M / GL 4.6）：`test_gl_bind_state` 4/4、`test_all_gpu --opengl` 16/16、`test_gpu_c2f` 22/22 且 `loss 轨迹 max_diff = 1.49012e-08` **逐位未移动**、`test_gpu_pooling_backward` 24/24、`test_gpu_backward_tensor` 18/18、`test_gpu_pooling` 4/4。⑤ **残留（未修）**——`gl_texture::bind(unit)` 自身仍不登记镜像（依赖两个调用点「先 `gl_bind_cached` 后 `bind`」的顺序，新增调用点必须复用）、镜像仍**无 context epoch**（进程级单例，多上下文并发互相污染）、「登记而未曾绑」的反向缺口（`gl_descriptor_set.h`）、3 处 GL 上下文创建点补 `reset_gl_bind_state()` 待另裁。**口径强制**：本轮只证明机制**可达**（探针为构造场景），**未**找到生产链上实际错过值的证据 ⇒ 一律写「**潜伏**」，**不得**声称「定位到真实生产事故」。**版本号待用户发布时定** |
| **YOLOv8 负样本分类损失 + 梯度归一化（1.14.34 续，2026-09-22）** | ✅ | `yolov8_loss.{h,cpp}`：① **撤销 plan1 P1**——`cls_loss_on_negatives_` 默认恢复 `true`（官方 `v8DetectionLoss` 全量 anchor 算 BCE、负样本 target=0；错误关闭后冗余 anchor 分永不被压低 → 「雷霆大框」、真框消失）；参与时分母维持 `na`；② **`num_pos` 循环前预统计**（修解析梯度用流式计数导致靠前正样本梯度被放大）。探针：单图 123.ndjson CPU 200 epoch，`default` GT 四边 R=114/114/113/113 全红（与 neg_on 一致）、`explicit_off` 对照以绿为主。回归 `test_yolov8_loss` 16/16、`test_dag_trainer` 6/6、`test_gpu_c2f` 22/22（`max_diff=1.49012e-08` 未移动）。plan1 P2（bias_init=-4.595）保留，P1 已在计划文档标记撤销 |
| **YOLOv8 负样本分类损失 + 梯度归一化（1.14.34 续，2026-09-22）** | ✅ | `yolov8_loss.{h,cpp}`：① **撤销 plan1 P1**——`cls_loss_on_negatives_` 默认恢复 `true`（官方 `v8DetectionLoss` 全量 anchor 算 BCE、负样本 target=0；错误关闭后冗余 anchor 分永不被压低 → 「雷霆大框」、真框消失）；参与时分母维持 `na`；② **`num_pos` 循环前预统计**（修解析梯度用流式计数导致靠前正样本梯度被放大）。探针：单图 123.ndjson CPU 200 epoch，`default` GT 四边 R=114/114/113/113 全红（与 neg_on 一致）、`explicit_off` 对照以绿为主。回归 `test_yolov8_loss` 16/16、`test_dag_trainer` 6/6、`test_gpu_c2f` 22/22（`max_diff=1.49012e-08` 未移动）。plan1 P2（bias_init=-4.595）保留，P1 已在计划文档标记撤销 |
| **池化反向全链路修复 + P3 修复轮（1.14.34）** | ✅ | `AI/neural_network` 池化（MaxPool/AvgPool）：**本体（`29b00426`）**——① GLSL 反向核由裸 `atomicAdd(float)`（本机三浮点原子扩展皆无 ⇒ 编译失败）改核心 `atomicCompSwap` CAS 循环；② `forward_device` 在 `run_gpu_forward` **之前**用新助手 `derive_out_hw()` 补齐 `out_h_/out_w_`（此前只在 CPU 前向写 ⇒ GPU 链反向 dispatch 0 组、返回 success 的全零梯度；AvgPool 整数除零），同时让非 2x2 的 AvgPool 通用前向核从「恒静默回退 CPU 的死码」变活码；③ GPU 前向成功分支失效 CPU 反向缓存（MaxPool 另清 argmax 索引）并把 `backward()` 门禁收紧 ⇒「GPU 前向 → 取回缓存 → CPU 反向」对 MaxPool **响亮失败**、对 AvgPool **可用且正确**（语义不对称已核实）；④ 两个算子新增 `backward_gpu_tensor`（dX 不出 GPU）。**修复轮（`6510b342`）**——① B：`MaxPoolOperator::backward_gpu_tensor` 补「`gpu_output_cache_` 元素数 ≠ `bc*oh*ow`」守卫（guard-only，防「陈旧 y 定位 argmax ⇒ success + 全零 dX」；AvgPool 反向核不绑 y ⇒ 只适用 MaxPool）；② D：GLSL/HLSL 通用前向核零有效元素窗口与 CPU 对齐（Avg `0/0=NaN` → `0.0f`、Max `-FLT_MAX` → `0.0f`；Max 分支不可达 ⇒ 对称修正、零覆盖）；③ C：HLSL 池化反向 CAS 改四参 `(dest, compare, value, out original)`（D4 编译阻塞解除，真机 DX12 不再报 X3013）；④ A：更正「两侧语义现已同构」假命题 + 台账口径（D3→「D2 放置点 + 语义不对称」）+ 删恒真空断言 + GL 探针加 `is_initialized()` 前置。验证：`test_gpu_pooling_backward` **15/15**、`test_gpu_pooling` **4/4**、`test_gpu_backward_tensor` **18/18**、`test_gpu_c2f` **22/22**（loss `max_diff` 逐位 `1.49012e-08`）、`test_gpu_concat_layout` **16/16**；三轮反例实验恰好 1/2/2 红且逐字节还原。残留：~~**D5**~~（✅ **已修 2026-09-22**：gather 核 + 门禁开闸，见「D5 已修」里程碑）、`gl_shader.h:369`/`dx12_shader.h:651` 抛异常、`gpu_operator.h` 缓存失效单向等（详见计划台账「P3 修复轮实况」⑦） |
| **大庚剑阵挂载手势识别（1.14.29）** | ✅ | `examples/大庚剑阵`：①「摄像机」按钮右侧新增**「挂载手势识别」按钮**（挂载复用单实例相机逻辑——已打开直接挂载、否则取扫描缓存第一个设备；卸载后相机保留不影响预览；相机打开逻辑提炼为 `open_camera` lambda 供设备按钮与手势挂载共用）；② 新增**手势规则检索引擎**（`gesture_rule`/`gesture_result`/`gesture_rule_engine`，sword_formation.cpp 匿名命名空间）：ORB 关键点分布 → 手势模糊匹配——响应值中位数过滤背景噪声 → 粗网格密度聚类圈手部 → 指簇数/横向散布/紧凑度三特征 → 规则表模糊打分（指簇 50% + 散布 25% + 紧凑度 25%，阈值 0.55）→ 连续 5 帧一致才提交、丢失 20 帧内保持上次结果（滞回防抖）；手势表：握拳→SHIELD 剑盾护体、摇滚→DAGENG 大庚剑阵、枪指/剑指→DRAGON 游龙随行、张掌→LOTUS 莲花现世；③ `sword_painter` 新增 `set_gesture_active`/`set_gesture_mode`/`on_gesture_target`，手势激活时优先于鼠标控制剑阵模式与目标（手部质心 → 窗口坐标映射）；④ 主循环重构：帧获取与 ORB 检测只做一次（预览显示与手势引擎共用，手势引擎在 ORB 之后运行），预览窗口可见才上屏 RGB，相机停止时立即交还鼠标控制权。验证：编译通过。示例文档 [examples/大庚剑阵/README.md](examples/大庚剑阵/README.md) |
| **AI Tool 模块（1.14.35）** | ✅ | `AI/tool/`：外部 Python 工具发现/环境准备/执行框架。工具扫描 `res/tools/` → 执行 `--requirements`/`--help` 获取元信息 → 自动创建 venv + 安装依赖 → `ToolExecutor::execute()` 在对应 venv 中执行脚本返回 JSON。**库级配套**：① `python/venv.hpp` 新增无状态多环境 API（`venv_env`/`venv_check`/`venv_create`/`venv_install_deps`/`venv_run`），旧全局单例 API 保留；② `comm::shell_w` 宽字符执行（`_wpopen` + `cmd.exe`），解决 PowerShell 引号嵌套 + 中文路径编码问题；③ `python::uv()` 自动发现（`Get-Command uv`）。内联测试工具 `test_tool`（零依赖 Python 脚本），`test_ai_tool_init` 3/3 + `test_ai_tool` 6/6 全通过 |
| **灵枢 · AI 桌面助手示例（1.14.33）** | ✅ | AI 后端服务接入（OpenAI/Anthropic/MiMo/LMStudio）+ 模型选择器 + 对话持久化 + API 配置持久化 + 中文输入 + Ctrl+V + 气泡动画；**后续修复（2026-09-18）**：配置/持久化路径改定位 exe 所在目录（`file::get_executable_path`）+ LLM 后端惰性构建（切换模型不立即重建，仅发送且模型变化时重建）+ 模型下拉列表项注册进 scene 并展开时实时拉取；**第三轮修复（2026-09-18）**：① 发送异步化——`send_message` 经 `declarative::async::post` 提交后台线程池、`post_to_ui` 回投 UI 线程更新气泡（修同步 HTTP 阻塞主循环卡死）；② `send_message`/`list_models` 捕获网络异常转错误回复 + `send_mutex_` 串行化并发发送（修异常穿透 UI 回调闪退）；③ 下拉列表改用 UI 库 `scroll_list`（滚轮 + 滚动条 + 裁剪超长模型名），"连接新 API" 按钮固定面板底部；**流式输出（2026-09-18）**：「思考」切换按钮（对话视图工具栏，高亮 = 启用；任务/Claw 不显示）+ `send_message_stream`（`stream_callbacks` on_reasoning/on_content，SSE `chat_stream`，`reasoning_budget>0` 开思考链）+ 流式气泡机制（begin/update/end/cancel，思考行灰字/正文正常，约 10fps 限频回投），仅真实回复落盘；**消息区滚动/思考折叠（2026-09-18）**：气泡布局 `msg_scroll_` 滚动 + 气泡经 `control::model` 裁剪矩形限界（修气泡覆盖输入框）+ `scene.on_wheel` 兜底路由 `chat_area` + 新消息/流式自动钉底；思考折叠头按钮（折叠态跟随上一气泡、折叠仅显示最后 4 行/流式动态摘最新 4 条）；库级配套：`model` 裁剪 API（`set_clip_rect`/`clear_clip_rect`）+ `scene.on_wheel` + `SDL_HINT_IME_SHOW_UI`（修 Windows 候选窗不显示）；示例文档 [examples/灵枢/README.md](examples/灵枢/README.md) |
| **C2f GPU 前向+反向 + DAGTrainer 反向设备感知路径 + 静默回退可见化（1.14.24）** | ✅ | ① **新增两个配置驱动内部原语**：`_channel_slice`（通道区间拷贝，`set_slice(src_off, dst_off, count)` 唯一配置入口 + `copy_into_gpu` 部分写路径供逐段填充 cat 缓冲）与 `_elementwise_add`（`out = a + b` 且非有限值置 0，恰好 2 输入的多输入契约，静态助手 `add_gpu` 供反向做 GPU 梯度累加），两者不入 `subs_`（避免污染 `parameters()`/`init_params`/`sync` 遍历）；② **`GpuOperator::backward_gpu_tensor`**（GPU 张量进出、梯度不出 GPU；参数梯度仍核内下载并累积到 `Parameter`）→ `conv2d`/`batch_norm`/`silu` 实现；**`C2fOperator` 改 `CompositeOperator + gpu::GpuOperator` 多继承，实现 GPU 驻留前向 + 反向（全链子算子委托）**；③ **`DAGTrainer::backward_once` 新增 GPU 常驻反向路径**（设备一致性契约：GPU 侧优先复用零传输、缺失则本层自上传一次、两侧皆无则落既有 CPU 路径）+ **`TensorRouter` 单一权威**（新增 `erase_cpu`，`store_compute` 必须配 `erase_cpu`，否则 CPU 残留旧值被 `get_as_cpu` 优先命中 ⇒ 静默丢梯度；收成单出口 `store_gpu_authoritative`）；`use_gpu == false` 时该块整段不执行 ⇒ 纯 CPU 训练逐位不变；④ **静默回退可见化**（`include/AI/neural_network/compute/gpu_path_telemetry.h` + 同名 `.cpp`）：按 **(算子, 类别)** 去重、首次 `_war` 打印 + 其后仅在 2 的幂（2/4/8…）提示；埋点 5 类（conv2d/batch_norm/silu 的 `forward_device` 回退、`C2fOperator` 内部的 `if (!want_gpu)` 回退、框架层 `dag_trainer.cpp` 四处 + `inference_engine.cpp` 两处）；计数可被测试断言；⑤ **验收口径修订（spec S11）**：原记「1.14.20 训练 CPU/DX12 loss 均 22.8506→14.2169」曾被当作 GPU 链路通过的依据，**两端 4 位小数完全相同恰是 GPU 未有效参与的旁证**，不得再作为「GPU 链路正确」的证据；本轮起改用「GPU 利用率 / dispatch 计数上升 + 端到端优于 CPU + loss 稳定下降」口径。**验证**：`test_gpu_c2f` **22/22 PASSED（含 DX12/HLSL 夹具，0 跳过）**、`test_dag_trainer` 5/5、`test_yolov8_loss` 15/15、`test_gpu_training_e2e` `0.247555 → 0.00450787`（与基线逐位相同）；GL benchmark A/B：**GPU 真实 dispatch `11190 → 20910`（+87%）**（「新路径确实被走到」用**计数**而非计时证明），同一测量 **CPU 30 轮 loss `22.8506 → 14.2169` 与改动前逐位相同**（CPU 路径零回归）；**端到端性能本轮不下结论**（计时受本机并发负载污染，需空闲机复测） |
| **CV ORB 封装优化重构（1.14.23）** | ✅ | `OrbDetector` 复用实例类（cv::ORB + `gray_buf_` 灰度缓冲复用，逐帧零重建）；OrbConfig 穿透与低纹理调优（fast_threshold 20→10、score_type、uniform_grid 网格分桶均匀筛选替代全局 NMS）；可选 CLAHE（clahe_clip>0）与 LSD 线特征（enable_lsd，`OrbResult.line_segments`，默认关闭零开销）；detect/detect_and_compute 新增 mask；`orb_match_flann`（FLANN+LSH，KNN+Lowe ratio）；日志去重；自由函数原签名转发保持向后兼容。`test_cv_orb` 扩充：合成低纹理基准（检出数/耗时/4x4 网格均匀性）、CLAHE+LSD 配置验证、BF/good/FLANN 一致性、复用实例 10 次稳定性。验证：MSVC Release 编译通过、test_cv_orb 运行通过（BF=good=16、FLANN=15）、examples/大庚剑阵 编译通过无改动 |
| **WindowUI 原生控件扩充 + 事件链路修复（1.14.21）** | ✅ | ① 新增 `color_picker`（HSV 色相环+SV，`on_change` 实时回调，`hsv_to_rgb` 静态工具）与 `image_popup`（弹出图片窗口，标题栏+关闭按钮，fit 等比缩放，`set_image_rgb/rgba` 尺寸变化才重建纹理否则整块上传，`on_close` 仅隐藏可复用），均注册进 `control_type` 枚举 + scene 工厂；② **修复标题栏无条件吞左键 `mouse_button_up`**（内容区按钮 `on_click` 失效根因），仅拖拽/自身按钮按下时消费；③ label 默认背景改透明（`a==0` 哨兵不被回填为不透明底）；canvas 默认不消费鼠标事件（`set_on_event` 仍可自行消费）；标题栏 —/□/× 符号线宽 2→3（GL 下 1~2px 图元半像素丢失，反模式 23 记录）；④ 大庚剑阵 HUD 全部原生控件化（动画保留 canvas 模式 B），新增摄像机扫描+`CV::RGB_Camera` 实时预览链路（CMake 加链 `mylib_CV_frame`）；扫描已异步化：线程池后台探测、主循环轮询驱动「扫描中...」动画、设备号缓存 +「刷新」按钮重扫。验证：编译通过、运行无崩溃、交互真机验证；文档：05 手册新增 §27/§28、08 反模式新增 §22/§23 |
| **神经网络 DX12 批处理悬垂缓冲崩溃修复（1.14.20）** | ✅ | ① **根因**：批处理录制模式下 `record_batch_dispatch()` 把 `bound_storage_buffers_`（裸 `buffer*`）快照进延迟执行的 lambda，而神经网络分支 GPU 缓冲经 `compute_context::create_gpu_buffer` → `dx12_device::create_staging_buffer` **直接创建、不经任何缓冲池**，由算子局部 `GpuTensor` 的 `shared_ptr` 独占；算子返回后缓冲对象被 `delete`，批尾（`end_batch_submit()`/批内 `flush_batch_if_active()`）执行 lambda 时 `dx12_command_buffer::uav_barrier(buffer&)` 的 `dynamic_cast<dx12_buffer*>` 打到悬垂内存 → MSVC 抛 `std::__non_rtti_object`（消息即 "Access violation - no RTTI data!"），并因 `ensure_descriptor_set()` 位于 `dispatch()` 的 `try` 之外而逃逸整个前向。**定位证据**：临时打开 `_log` 级日志 + 析构插桩，单次运行内 `uav_barrier enter buf=…` 紧随崩溃，而该地址更早已出现 `DX12_Staging_Buffer DESTROY this=…`。② **修复**（`include/rhi/compute_shader.h`，+15/-1）：新增 `bound_storage_buffer_owners_`（`std::vector<std::shared_ptr<buffer>>`），`bind_buffer()` 的 shared_ptr 重载登记强引用，`record_batch_dispatch()` 快照并捕获进批 lambda，使被引用 storage buffer 存活至本批执行结束（同时保证描述符堆引用的 GPU 资源有效）。③ **验证**：test_gpu_cpu_benchmark_dx12 2/2 PASSED（exit 0，训练 CPU/DX12 loss 均 22.8506→14.2169，推理融合开/关 max_diff=0.000000，DX12 真实 dispatch 2250/3450/4650 全成功）；test_gpu_cpu_benchmark 2/2 PASSED（GL 侧，覆盖共用 `compute_shader.h` 批处理路径）；`examples/yolov8_demo` 编译链接通过 |
| **神经网络显存监控 + GL 错误捕获链路（1.14.19）** | ✅ | ① compute_context 新增 `query_vram(vram_info&)` 显存监控，实现位于 GPU 专属编译单元 `compute_context_vram.cpp`（仅该 TU 引入重量级 GL 头）：GL 后端经 `gl_vram_monitor` 查询（`GL_NVX_gpu_memory_info` 扩展→DXGI 回退→不可用返回 false），DX12 真实查询挂起返回不可用，`shutdown()` 转发 `release_vram_monitor()`；② 大缓冲可观测：`create_gpu_buffer` ≥64MB 分配以 _log 写盘记录大小+显存水位，分配失败以 _war 输出请求大小+水位；③ RHI GL 错误捕获链路：`gl_command` dispatch 前后错误转译（错误路径附带各维工作组上限诊断）、`gl_descriptor_set` 绑定前置校验，经 `take_last_error()` 传播至 dispatcher 的 `result.error_message`；④ 回归测试 `yolo_first_layer_batch16_tile`（B=16 640×640 S=2 conv GEMM）：核显 GPU 前向成功 + CPU 抽样对拍一致，确认 batch=16 大图崩溃已由切分保护修复（col 单块约 64MB，修复前全量约 1.7GB） |
| **神经网络 GPU 大图切分保护（1.14.18）** | ✅ | 设备限制感知三件套：① RHI `device_info` 新增 `max_compute_work_group_count[3]`/`max_storage_buffer_size`，GL 后端真实查询（`GL_MAX_COMPUTE_WORK_GROUP_COUNT`/`GL_MAX_SHADER_STORAGE_BLOCK_SIZE`），DX12 填保守默认（真实查询挂起）；② `compute_context` 缓存设备限制，新增 `device_limits()`/`max_tile_elements()`（SSBO 上限换算，16M 兜底）；③ conv2d GEMM 路径 col 缓冲从全量 `R*S_total` 改为单 tile 复用分配、切分预算按设备限制推导、dispatch 组数夹紧；im2col/GEMM shader col 索引改块内局部 stride，`CompositeOperator::subs_` 放宽为 protected。目标：修复 YOLOv8 batch=16 大图 GL 0x1281 嫌疑 |
| **训练集 Batch 预览优化（1.14.16）** | ✅ | 新增 `core::image_save_router::draw_batch_preview()`：动态网格布局 `ceil(sqrt(N))×ceil(sqrt(N))`，将当前 batch 所有图片紧凑排列到 640×640 窗口；预览位置从训练前一次性执行转移至每个 batch 加载后刷新；旧 4 图横向拼接预览已移除 |
| **神经网络 GPU 权重驻留缓存 + BN 零下载（1.14.17）** | ✅ | DAG 路径传输优化四件套：① `Parameter` 版本号（`version()`/`touch()`，`dec_inplace` 置脏）+ conv2d（direct+GEMM）/dense `ensure_params_on_gpu()` 权重驻留，版本未变零重传，含 `invalidate_gpu_param_cache()` 置脏入口；② BN 训练态 GPU 前向零下载（mean/var/x̂ 驻留成员缓冲，GPU backward 绑定复用零重传，CPU 缓存惰性取回 `ensure_cpu_backward_cache_from_gpu_stats()`。⚠️ **2026-09-17/P2 更正：该「惰性取回一次」在 1.14.17 ~ 1.14.30 之间实为「一次性闩锁」** —— 训练态 GPU 前向当时既**不写**自身 CPU 反向缓存、该缓存又**只增不失效** ⇒ 第 2 个 batch 起沿用上一 batch **输入**的 x̂/统计量对本轮 dy 求导（静默陈旧梯度）；**✅ 已修（1.14.31，实现提交 `64e79ad0`）**：训练态 `forward_gpu_impl` 两次 dispatch 都成功后**显式清空**四个 CPU 反向缓存（`gpu_*` 驻留缓冲不动）⇒ 现行契约为「**每轮前向失效 + 回退时惰性取回一次**」，详见 CHANGELOG `[1.14.31]` 与计划文件「P2 实施实况」），消除批量录制批内强制同步；③ 修复 Dense GPU backward 既有缺陷（from_gpu 链路 `cached_input_` 空导致必败回退 CPU 读空缓存）：backward 复用 GPU 输入缓存 + `sync_cpu_backward_cache_from_gpu()` 重建；④ SPPF 整链 GPU 驻留前向（`forward_device` 子链委托 + 分支 x0..x3 驻留零传输 + sync 遍历子算子惰性重建，消除 SPPF 节点断流。⚠️ **2026-09-15 更正：该「SPPF 整链 GPU 驻留前向」在实践中是死代码** —— 其内部 MaxPool 按 `(kernel_size, 1, kernel_size/2)` 构造（`sppf_operator.cpp:156/160/164`），而 `MaxPoolOperator::gpu_kernel_supported()` 仅认 `(2,2,0)`（`pooling_operator.cpp:540-542`，**时点 `4916ebd4`**）⇒ 当时生产链上 SPPF **恒静默回退 CPU 前向**；Task 7 的可见化日志已实测到每轮回落）。⚠️ **该定性已于 P4（`d33fa98b`，2026-09-18）被推翻**：A1 形状供源 + A2 非 2x2 改走通用核 + A3 门禁放宽为恒真 + A4 SPPF 入口失效/argmax 重放 ⇒ 该链**转活**（该提交信息自述 `test_gpu_sppf` 4/4、`test_gpu_pooling_general` 20/20；本轮未复跑）。详见「待完成/已知问题」）。验证：test_gpu_batch_norm 3/3、test_gpu_dense 2/2、test_gpu_training_e2e（0.2476→0.0045）、test_yolov8 5/5、test_gpu_data_flow 5/5、test_gpu_cpu_benchmark 对拍 max_diff=0 |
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
- **CV C++20 Concepts API**：ReadableImage/ContiguousImage concept、GpuImage 容器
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
- **混合架构完善（P1）**：补齐 Transformer 标准组件（LayerNorm / FFN / PE / Dropout），实现 Attention GPU 路径，提供混合管线配置示例与测试。详见「神经网络分支架构审查」

### 中优先
- **多任务学习（P2）**：扩展 `NetworkConfig` 支持多 loss + 多 head + 任务权重，`DAGTrainer` 支持多梯度回传 + 辅助监督点。依赖 P1
- **MoE 架构（P3）**：实现 Expert / Gating / Top-K 选择 / Load Balancing Loss。依赖 P2
- 剩余 GLSL 着色器 uniform 命名迁移（concat/dfl_decode/sort/batchnorm/layernorm forward shaders）（注意：`concat` 的 GPU 前向另有**独立**缺陷——全 GPU 输入时静默错值，✅ 已修（1.14.27，`382782b9`），**本行指的是 uniform 命名迁移**，勿与已修的缺陷混为一谈）
- **建议补充 docs/灵枢-流式对话开发手册**（2026-09-18）：灵枢示例现有「思考」开关 + 流式输出（`send_message_stream`/`stream_callbacks`/SSE `chat_stream`/流式气泡）仅记录于 `examples/灵枢/README.md` 与 CHANGELOG，`docs/开发手册/` 下暂无灵枢专属开发手册（现有 `ai/client/` 系库级手册）

### 已知问题
- **DX12 compute shader 输出全零（待 07-15 修复验证）**：CHANGELOG 2026-07-15 记录已修复 `download_buffer_from_gpu` 错误读取 upload buffer 及 push constants 对齐问题，代码层面 `include/rhi/directx12/dx12_device.h:466` 已改用 `readback_data()`。但 CONTEXT 原诊断记录（07-13）仍描述「即使 shader 直接写常量 42.0f，输出仍然全零」。当前 README/CONTEXT/CHANGELOG 对该问题的状态描述存在冲突，需通过 `tests/rhi/test_rhi_dx12.cpp` 与 `tests/ai/test_gpu_backward.cpp` 在 DX12 后端下完成全量回归验证后统一口径。
- **quickjs-ng 静态库链接**：vcpkg 安装的 quickjs-ng 包名是 `qjs`（非 `quickjs-ng`），Debug 库路径为 `debug/lib/qjs.lib`。CMake 需显式 `target_link_libraries` + `target_link_directories`，且必须用 PUBLIC 链接以传递给所有 parser 消费者。`JS_NewClassID` 参数顺序为 `(JSRuntime*, JSClassID*)`。`JS_NewCFunction` 回调中 `this_val` 是全局对象，需用 `JSClassDef.call` handler 实现回调绑定。
- **JS 动画桥接待完善**：on_click 绑定未生效（bridge 能通过 find_control 找到子控件，但点击回调未触发）；QuickJS-ng 无内置 setTimeout/setInterval；container 坐标转换导致子控件 hit_test 偏移（偏下一个控件高度）；set_style 动画效果未完全验证。
- **docker-helper 侧边栏导航无响应**：`docker-web.html` 重构后，`querySelectorAll('.nav-item')` 能选中 8 个导航项，事件监听器正常注册，但点击后页面切换失效。改用 `style.display` 直接操作仍无效。待排查方向：CSS 层叠上下文 / flex 布局对 `display` 切换的干扰，或 HTML 某处未闭合标签导致 DOM 树异常。不影响后端 API 功能（14 个 API 端点均通过测试）。
- **YOLOv8 batch=16 训练 GL error 0x1281（GL_INVALID_VALUE）**：batch=1 正常，疑似大图/buffer 尺寸相关，排查打印点 `include/rhi/opengl/gl_command.h` 的 `dispatch()`
- ✅ **`Optimizer::add_parameters` 每次都清空参数表 ⇒ 只有拓扑序末位算子的参数被更新（1.14.24 发现；1.14.26 已修，实现提交 `3d451ede`，详见 CHANGELOG `[1.14.26]`）**：`optimizer.cpp:20-22` 每次调用都 `params_.clear(); state_.clear();`，而 `DAGTrainer` 在算子上**循环调用**它（`dag_trainer.cpp:301-302`）⇒ 循环结束后 `params_` 只剩**末位算子**的参数（YOLOv8 里即几乎只有 DETECT 头在学）⇒ **训练本身是坏的**。**修法**：改为**累加注册**语义（删 `clear()` 两行，并在 `optimizer.h` 把「可多次调用、既有登记不清空」写进契约），两个调用点（`dag_trainer.cpp` / `trainer.cpp`）**零改动**即一并修好；**未**加 `reset_parameters()`（`grep -rn "add_parameters" src include tests` 复核无调用方依赖清空语义 ⇒ YAGNI）。**验收（原判据已证伪，已换两条）**：原判据「`test_gpu_training_e2e` 的 dense→relu 链 50 轮 loss **逐位不变**」**不成立** —— 该图链实为 `dense1→relu1→dense2`（拓扑末位是**带参**的 `dense2`）⇒ 修复前后 loss 本来就在动，**零区分力**；「逐位不变」的真实出处是**末端为无参算子**的 fan-out 变体（`test_gpu_c2f` 标定）。改用：① **算子级直接断言**（`test_optimizer` 新增用例：同一 `Optimizer` 两次 `add_parameters` ⇒ **两个**参数都更新）；② **无参末端图的端到端旁证**（`test_dag_trainer` 新增用例：纯 CPU `dense1→relu1`，修复前 loss 与权重**双逐位不变**）。实测 `test_optimizer` **9/9**、`test_dag_trainer` **6/6**、`test_gpu_c2f` **22/22**（loss 轨迹 `max_diff = 1.49012e-08`）。**副作用三件套（作用域由「末位算子」扩到「全部参数」）**：`max_grad_norm` 现由**全网**梯度范数参与计算裁剪比例、`weight_decay` 覆盖面、Adam/AdamW 的 `st.t`/`m`/`v`；⚠️「`max_grad_norm` 此前几乎不触发」属**未验证推断**（未测旧口径下末位算子自身的梯度范数）⇒ **不得**写成已证事实。**基线移动**：`test_gpu_training_e2e` `0.00450787 → 0.00451149`；三后端 benchmark 末轮 CPU `14.4215` / GL `13.8194` / DX12 `15.1286`（改前 4 位小数三后端同为 `14.2169`）⇒ 旧数值与「三后端同值」旁证一并失效。**关联提示**：「GPU 多图大 batch 收敛震荡」仍挂账 —— 梯度裁剪 / 权重衰减的作用域恰在同一窗口改变，勿把该窗口前后的数值差异全部归因于 GPU 链路。
- ✅ **Concat 的 GPU 前向在「全部输入都在 GPU」时曾静默算错值（1.14.24 发现；1.14.27 已修，实现提交 `382782b9` + 修复轮 `fb58228f`/`71ad9837`，详见 CHANGELOG `[1.14.27]`）**：旧 kernel（`concat_shader.h:74`（GLSL）与 `:156`（HLSL））有**两处**错 —— ① **写侧枚举错**（把输出线性下标按「每个输入占一段连续 `gid`」枚举 ⇒ 等价布局 `[i][p][c_i][s]`，而 CPU 参考是 `[p][c][s]` ⇒ `prefix > 1` 时后 `(1-1/prefix)` 段**从未被写入**）；② **读侧** `row * prefix + col`（⚠️ 当时记的「按元素数推导应为 `row * suffix + col`」**仅 `prefix == 1` 时成立；`prefix > 1` 时写侧枚举也错**，照该式改只会修一半）。**修法** = 按 CPU 语义重写两份 kernel（`src = (p*ds_i + (c-cum_i))*suffix + s`）+ **修复轮追加**：宿主 `dim_sizes` 不自洽收敛到**单一 CPU 回退出口**（旧 `all_gpu = false; break;` 是门禁后的**死赋值** ⇒ 缺 shape/host 的输入会被**静默丢弃**）、push constant `[2]` 由死槽位 `prefix` 改放宿主打包的 `total_dim`、GL/HLSL 变体拆名。**当时影响面**：任何全 GPU 输入链的 concat（含 SPPF 内部 concat）数值都不可信（既有 `test_gpu_concat_layout` 因输入恒用 `from_cpu` ⇒ 从未覆盖该分支）。**验收**：`test_gpu_concat_layout` **14/14**（用例 11 → 14，含 3 输入全 GPU = 生产同形 + DX12/HLSL 真跑非 SKIP）、`test_gpu_c2f` **22/22**、两 benchmark 各 2/2、`test_gpu_training_e2e` 1/1（`0.00451149`）、`test_dag_trainer` 6/6。**基线移动**：GL `13.8194 → 14.7069`、DX12 `15.1286 → 15.2509`（CPU `14.4215` **不变**）⇒ GL 改前的「更低」是静默错值下的假象，不是更优。**可复现证据只用** `first_mismatch`（36/36/3/1）与 `prefix == 1` 的 `max_diff = 105`（`prefix > 1` 的 `max_diff` 读回的是未初始化缓冲残留、**不可复现**）。
- **SPPF 的 GPU 覆盖口径（1.14.17 记录 → 1.14.24 更正 → P4 再更正）**：1.14.17「SPPF 整链 GPU 驻留前向」在 **1.14.24 实测为实践上的死代码** —— `sppf_operator.cpp:156/160/164`（时点 `4916ebd4` 与 `86655b41` 实测同值）按 `(kernel_size, 1, kernel_size/2)` 构造内部 MaxPool，而当时的 `MaxPoolOperator::gpu_kernel_supported()` 仅认 `(2,2,0)`（`pooling_operator.cpp:540-542`，**时点 `4916ebd4`**；已在 P4 放宽为恒真）⇒ 委托链必失败（且冷实例 MaxPool 也拿不到 `from_gpu` 输入的 H/W，其 CPU 回退又要求 `in.has_cpu()`）；可见化日志实测每轮回落，题因为「算子无 GPU 张量反向实现」+「GPU backward 路径不可用」（样例见 `docs/开发手册/ai/neural_network/06_operators.md` 的「静默回退可见化」）。⇒ **不得**以 1.14.17 该条作为 GPU 覆盖依据。**✅ 恢复前提已满足（P4）**：`d33fa98b`（2026-09-18）做了 A1 形状供源 + A2 非 2x2 走通用核（即原「需先补的池化 GPU 段（任意 kernel/stride/padding）」）+ A3 门禁放宽为恒真 + A4 `SPPFOperator::forward_device` 入口失效与 argmax 重放 ⇒ 该链**转活**（该提交信息自述 `test_gpu_sppf` 4/4；本轮未复跑）。**~~仍未变~~ → ✅ 已变（2026-09-22 D5 已修）**：池化反向改 gather 核、门禁恒真 ⇒ SPPF GPU 反向在 DX12 **不再**被门禁拒绝（benchmark 实测无「拒绝走 GPU」）。**2026-09-22 更正**：`backward_gpu_tensor` **已有实现**（`sppf_operator.cpp:473`）；曾因 cv1/cv2 子链倒走在 BN 形状关失败，**已改正序**；`push_device(slice_op_/add_op_)` 已补。
- ✅ **BatchNorm 训练态 GPU 前向不清自身 CPU 反向缓存 ⇒ 第 2 个 batch 起静默陈旧梯度（1.14.24 期间 Task 4 发现并登记于计划台账代号 P2；1.14.31 已修，实现提交 `64e79ad0`，详见 CHANGELOG `[1.14.31]`）**：训练态 BN 的 GPU 前向是**唯一**「不写自身 CPU 反向缓存」的前向形态（有意避免批量录制批内强制 GPU→CPU 同步），而 `sync_cpu_backward_cache_from_gpu()` 的快速路径与 `backward()` 的惰性取回入口**都以「`cached_xhat_` 非空」早退** ⇒ 退化为**一次性闩锁** ⇒ 第 2 个 batch 沿用第 1 个 batch **输入**的 x̂/inv_std/统计量对本轮 dy 求导（正向输出仍对，缺陷只在「GPU 前向 → 回退 CPU 反向」链上）。**修法**：训练态 `forward_gpu_impl` 在**两次 dispatch 都成功后**清空 `cached_xhat_`/`cached_inv_std_`/`cached_batch_mean_`/`cached_batch_var_`（失败路径不清）；**只失效 CPU 缓存、不动 `gpu_*` 驻留缓冲**（`resident_ok` 判定不读 CPU 缓存）⇒ GPU 反向零传输复用不受影响。**验收**：新增 GL/DX12「同一实例两轮**不同输入**」用例 + `test_gpu_c2f` 两轮用例第 2 轮换 seed（修复前红 `0.799752` / `0.787148`，阈值 `1e-3f`；反例实验恰好 3 条红、其余 24 条绿）；`test_gpu_batch_norm` **5/5**、`test_gpu_c2f` 22/22、`test_dag_trainer` 6/6、`test_optimizer` 9/9、`test_gpu_training_e2e` 1/1。**未移动任何数值基线**（逐位相同）。
  - **残留（未修，已登记）**：① **I-2【Important】`gpu_bwd_buffers_valid_` 只置真、从无复位**（唯一赋值点 `batch_norm_operator.cpp:471`）= P2 的**镜像**（CPU 前向不失效 GPU 驻留缓冲）；其可达性为「**有限核实、未做运行时复现**」的**推断**（触发前提 = 上一 batch GPU 前向成功 + 本 batch GPU 前向失败），**不得**写成已证事实；② **M-4** 无 DX12 设备时新用例（及同文件 GL 用例）是「恒真空跑 PASS」而非 SKIP（`debug::test` 无 SKIP 状态）⇒ 无 DX12 机器上的 5/5 会高估覆盖；③ **M-5** 窄场景（两条取回路径都失败）语义由「旧实现拿到非空**陈旧**缓存 ⇒ 形状匹配 ⇒ success（**错值**）」变为「`cached_xhat_` 空 ⇒ `backward()` 形状校验失败」，下游 `dag_trainer.cpp:712-719` 为 `_war` + `continue`（**静默丢弃该算子整个反向**）——**方向正确但属行为迁移**，日志判读须区分「静默丢梯度」与「静默错值」；④ 质量门复审 4 条可选 Minor（仅登记，见计划文件「P2 质量门修复轮实况」§7）。
- ✅ **Concat GPU 前向还有两扇「一致性」门未关：非拼接维度不一致 / 形状×元素数不一致（第一扇 = 1.14.24 期间 P1 复审发现；第二扇 = P2b 质量门复审发现；1.14.32 已修，实现提交 `4e4d0edd` + 质量门修复轮 `d2353506`，详见 CHANGELOG `[1.14.32]`）**：`ConcatOperator::forward_multi_device` 的宿主侧只按各输入 `shape[dim_]` 收集 `dim_sizes`，而 GPU 核定位源元素用的 `prefix`/`suffix`/输出尺寸**一律取自 `inputs[0]`** ⇒ ① in0 `[1,4,6,6]`（`suffix=36`）+ in1 `[1,4,5,5]`（仅 100 元素，下标 `0..99`）⇒ 核内对 in1 取到 `src` 最大 `(0*4+3)*36+35 = 143` ⇒ **越界读 44 个 float**；② in1 声明形状 `[1,4,6,6]`（`prod = 144`）而缓冲元素数只有 100 ⇒ **同形越界**（形状自洽的输入在 `has_shape()` 分支直接 `continue`，绕过唯一能发现 `total % (prefix*suffix) != 0` 的反推分支）。两者都**返回 success、输出仍在 GPU**，而 CPU 前向在同形下会以「输入形状在非拼接维度上不一致」响亮拒绝 ⇒ GPU 比 CPU 更宽松。**修法**：`dim_sizes` 收集循环内补守卫 —— 形状来源统一为 `gpu.shape()` → 否则 `cpu.shape()`；rank 不等 / 任一非拼接维不等 / `prod(有效形状) != element_count()` 一律 `return cpu_fallback()`（与「非全 GPU」「`dim_sizes` 不自洽」共用**唯一**出口；`cpu_fallback` lambda、shader、push constant 打包**一行未改**）。**验收**：`test_gpu_concat_layout` **16/16**（14 → 15 → 16，新增 2 条 GL 用例：修复前红 `ok=1 took_shader=1`、修复后绿 `ok=0 took_shader=0`；两次独立反例实验各**恰好 1 条红** + `edit` 逐字节还原 + SHA256 相等）、`test_gpu_c2f` **22/22**（`dag_fanout` `1.49012e-08`）、两 benchmark 各 2/2。**基线移动：未移动**（首轮 `22.8506`；末轮 CPU `14.4215` / GL `14.7069` / DX12 `15.2509`；dispatch `20910`；推理对拍 `0.000000`）。⚠️ **口径强制**：本项属 **guard-only（防护性）**，全库 `set_shape()` 35 处调用点逻辑自洽、**未找到** shape↔count 不一致的生产者 ⇒ **不得**写成已证缺陷；`prod == 0` 的安全性依据是**读界论证**（非拼接维已逐维相等 ⇒ 核内可读下标上界恒为 `prod(shp)-1` ⇒ `prod == 0` 时上界 `-1` ⇒ 该输入零次读）⇒ **不得**再用「0 维 ⇒ `total_elems == 0` ⇒ `allocate_gpu_tensor(0)` 失败」那套（**已证伪**：`prefix * suffix` 是除 `dim_` 外各维之积，反例 `shp = {1,4,0,6}`、`dim_ = 2`）。本项与 1.14.27 那颗（写侧枚举/读侧索引，`concat_shader.h:74`/`:156`）同属「越界读 + 返回 success」伤害类，是**另外两扇门**，1.14.27 的结论不受影响。
  - **残留（未修，已登记）**：① **R-1【Important】`cpu_fallback` 本体对 shape↔count 不一致是盲的**（无 cpu 镜像时把缺的元素**补 0** ⇒ 返回「形状自洽的零填充 success」）—— 建议下载分支重建 `Tensor(shape)` 前校验 `host_data().size() == prod(shape)`，或按 `min(element_count*4, buffer->get_size())` 夹紧（与 P1-R 第 4/6 条**同源，宜合并评估**）；② **M-2…M-8**（`:382` 死条件冗余保留作防御 / 用例 DRY / 无 GL 机器真空跑 PASS 高估覆盖 / 未加 DX12 版用例 / 计划节标题自指已补字面 SHA / 用例未锁死 `has_shape()` 前提 / 守卫触发无 telemetry 记录但不构成静默路径）；③ **Minor-3/4**（`prod != element_count` 用 `!=` 比必要式 `> count` **更严** ⇒ 将来若某处把 `element_count` 填成容量会**静默多走一次 CPU 回退**：性能退化、非错值，当前全仓 `set_buffer(` 仅 3 个调用点 ⇒ 无生产者；新用例的消息子串断言耦合「必须有 cpu 镜像」这一人为条件，**载重断言是 `!took_shader`**）。
- **测试退出阶段 0xC0000409**：线程池/日志析构顺序问题（既有），确认无害

### 长期
- popup 多实例支持 / split_panel 完善

## 神经网络分支架构审查（2026-09-15）

> **审查范围**：仅 `AI/neural_network/` 分支（旧 `AI/network/` 已停止维护）。
> **审查结论**：当前定位为**单任务 CNN DAG 训练框架**，MoE、多任务学习、完整混合架构均未开始建设。

### 当前架构状态

| 维度 | 完善度 | 说明 |
|------|--------|------|
| DAG 算子图构建 | 完善 | `DAGBuilder` + Kahn 拓扑排序 + 自动 `conv_bn_silu` 融合 pass |
| 算子注册表 + 工厂 | 完善 | 5 个注册表（Operator/Loss/Optimizer/Assigner/Dataset），插件化架构 |
| CompositeOperator 复合算子 | 完善 | 子链管理 + 递归参数收集，C2f/SPPF/ConvBnSiLU/DetectHead 均基于此 |
| GPU/CPU 混合数据流 | 完善 | `TensorRouter` 单一权威原则 + `ComputeOutput` 双通道 |
| GPU 常驻前向/反向 | 完善 | Conv2d/BN/SiLU/C2f/SPPF/Concat/ElementwiseAdd/ChannelSlice 均有 `backward_gpu_tensor`（SPPF 链序 2026-09-22 修为 silu→bn→conv）；**DX12 池化反向 D5 已修（gather 核 + 门禁恒真，2026-09-22）** ⇒ DX12 上 SPPF 反向可走 GPU |
| 训练流水线 | 完善 | `DAGTrainer` build→run→evaluate 全链路 |
| 静默回退可见化 | 完善 | `gpu_path_telemetry` 按 (算子, 类别) 去重、对数级日志 |
| 布局抽象 + 适配器 | 骨架就位 | `LayoutKind::image`/`sequence` + `LayoutAdaptorOperator`（含 GPU shader） |
| Attention 算子 | CPU only | `AttentionOperator` 多头自注意力，无 GPU 实现 |

### 缺失项

| 架构类型 | 完善度 | 关键缺失 |
|----------|--------|----------|
| **MoE** | 0% | 无 Expert/Gating/Router/LoadBalancingLoss |
| **多任务学习** | 0% | `NetworkConfig` 只支持单 loss，无多梯度回传 |
| **混合架构（CNN+Transformer）** | ~25% | 缺 LayerNorm/FFN/PE/Dropout/Residual/TransformerBlock，Attention 无 GPU |

### 下一步路线图

```
优先级：混合架构(P1) > 多任务学习(P2) > MoE(P3)
```

| 阶段 | 目标 | 关键技术 | 依赖 |
|------|------|----------|------|
| P1. 混合架构完善 | 补齐 Transformer 组件 + Attention GPU | LayerNorm/FFN/PE/Dropout 算子 + TransformerBlock 复合算子 + Attention GPU shader | 无 |
| P2. 多任务学习 | 多 loss + 多 head + 辅助监督 | NetworkConfig 多 loss 列表 + DAGTrainer 多梯度回传 + MultiTaskHead | P1 |
| P3. MoE 架构 | 专家路由 + 稀疏激活 | Expert/Gating/TopK Router + Load Balancing Loss | P2 |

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
| CV 哈希 | `include/CV/hash/hash_types.h`, `hash_database.h` |
| CV ORB | `include/CV/algo/orb.h`, `src/CV/algo/orb.cpp` |
| CV Concepts | `include/CV/concepts/image_concepts.h`, `cv_mat_adapter.h`, `gpu_image.h` |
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

