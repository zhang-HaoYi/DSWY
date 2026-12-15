# t12-real-e2e-profile

> 状态：已定稿，待实施（每任务 = 一子代理 + 质量门）
> 定稿时间：2026-12-05T06:29:12.938Z
> 会话：s-5740950a46（session-08634043-5c63-4bc3-8816-643d633b68a3）
> 路线裁定：T12-A 必须先跑完（B 依赖其计时点），T12-B 产出数据后 T12-C 收口；三任务共用同一套文件与最终质量轮，按路线 1 串行。

---

## 0. 目标与范围

在真实 yolov8n-pose / yolov8n-office ONNX + 真实图片输入下，把 CPU 端到端从 letterbox 预处理到 pose 四步裁剪链的分段耗时量清楚，为后续提速决定投哪个内核。本轮只补计时与画像，不做任何提速，不改计算路径，位级门（pose fnv 两值 / office 5 值台账 / frame_checksum / t9_v1_v2 memcmp）全程保持不变。调研已确认 T10/T11 的 fixture 用的就是真实 pose ONNX，差的是输入来源与 letterbox/后处理段，故本轮增量就在这三处计时缺口。交付物：新增可编译期关闭的计时插桩、build/t14_pose_evidence/t12/ 证据包、REPORT_T12 分段占比报告、手册同步。

## 1. 硬约束（全程遵守）

| 约束 | 含义 | 落地检查 |
|------|------|----------|
| **C1 行为位级不变：只允许加计时点，禁止改动算子计算路径、计算顺序、缓冲复用与并行决策** |  | 同 exe 重跑四门逐字通过：t10_pose_prof 的 pose fnv #0=ae21d4cf168e96a1 / #1=fc9c06627d04c0bb；test_pose_e2e 的 5 值台账（dc1972e3b1876bbb/3438dcde6ccf0240/041c8bda42cf7007/bb0067336ec62d80/9e329b572655bcbb）；test_v3_acceptance 的 frame_checksum=15335827622202720576；t9_v1_v2 memcmp_fail=0 |
| **C2 计时开关默认关闭且零成本：新增插桩必须由编译期宏隔离（对齐 MYLIB_V3_PROFILE 风格），关闭态空展开、零符号零字符串，且只用 C stdio 不得用 iostream** |  | 关闭态构建产物检索宏名与插桩字符串 0 命中；开关默认值取 0；profile 层禁用 iostream 的教训（src/AI/neural_network/v3/run/profile_layer.cpp:7-9）已遵守 |
| **C3 范围：src/AI/neural_network/data/letterbox.cpp、src/AI/neural_network/v3/run/processors/（decode.cpp、builtin_processors.cpp）、examples/yolov8_demo/run_yolov8.cpp（仅计时与输出）、必要的新计时头、tests 探针与证据、docs/开发手册对应页；禁改 runtime/、thread_pool.*、include/rhi、src/rhi、v1/v2 引擎、顶层 CMakeLists/cmake、算子计算实现（conv2d/c2f/detect_head/silu/bn）** |  | git status 审查逐个改动文件；越界即回退并向用户报告 |
| **C4 pose 读数有效性：必须验证 build/t14_pose_evidence/t6_pose_task.json 的 branch_node n36/n37 是否匹配当前 IR canonical 节点名，attach 失败时如实报 FAIL，禁止用 det-only 读数冒充 pose** |  | 报告中给出 attach 验证证据（节点名匹配日志/侧写）；det-only 与 pose 两组读数分开标注；失败写进未完成项 |
| **C5 采样纪律：多窗口重复，报中位值与窗口离散度，明确标注机器负载；禁止跨窗口直接比较单值** |  | 证据包含每窗口 p50/p90 原始值与负载注记；汇总表用中位值；反向/离群窗口不隐去 |
| **C6 构建纪律：定向 target、Release、--parallel 1、先查无 msbuild/cl/link、不带 --clean-first、审批已关不传 sandbox_permissions；Copy-Item 还原源码必须 touch 重编** |  | 日志含构建命令与进程检查记录；重编后 exe mtime 晚于源码 |
| **C7 与并行会话共存：不回滚、不暂存、不清理工作区既有改动；raw_merge.h 两处反引号与 lower.cpp:275-293 shape_fn latent 继续挂账不修** |  | 开工前后 git status 行数与路径集合对比；仅本次涉及路径出现在 diff 中 |
| **C8 流程：每轮 longrun checkpoint（task=T12，name=t12-e2e-prof），父会话连续第 3 次写前先 longrun note** |  | 每轮检查点文件存在；父写超过 2 次时有 note 记录 |

## 2. 目标与验收基线

| 指标 | 现状 | 目标 |
|------|------|------|
| letterbox 预处理耗时占比 | 零计时点（src/AI/neural_network/data/letterbox.cpp:15/35，demo 侧 run_yolov8.cpp:3296/3484/3561 直接调用） | 有 p50/p90 与占端到端百分比，三窗口 |
| decode/NMS 与 pose 四步裁剪链耗时占比 | 零计时点（decode.cpp:250/354、builtin_processors.cpp:45、run_yolov8.cpp:2334/2372/2232） | 有 p50/p90 与占比，det/pose 两组分开 |
| demo 帧级 frame_ms 口径 | 不含 letterbox 与后处理（v3_print_pipeline_stats run_yolov8.cpp:2527-2534；来源 executor.cpp:739 的 t_done-t_submit） | 报告中明确标注口径差异，并给出补齐后的端到端总帧时长 |
| 位级门 | pose fnv #0=ae21d4cf168e96a1/#1=fc9c06627d04c0bb；frame_checksum=15335827622202720576；5 值台账与 t9_v1_v2 memcmp=0 | 全程逐字节不变 |
| 证据与手册 | build/t14_pose_evidence/t12/ 不存在；手册未描述 letterbox/后处理计时现状 | 证据包含 3 窗口原始 CSV + 汇总表 + 负载注记；REPORT_T12 可独立阅读；相关手册页同步 |

## 3. 明确不做

- 不做任何提速（winograd/blocking/更宽 SIMD/detect_head 卷积块/c2f 单 pass 融合均不在本轮）
- 不改 GPU 路径、训练路径、v1/v2 引擎
- 不改 decode/NMS 算法、阈值或输出语义
- 不把 pose task JSON 入库（本轮只验证其有效性，不补齐资产）
- 不修 raw_merge.h 两处反引号与 lower.cpp:275-293 shape_fn latent
- 不清理或回滚并行会话改动，不 git add/commit 本轮以外路径
- 不跑全量 ctest 或 ^test_gpu_ 36 条（本轮无 GPU 改动）
- 不提交 git（收尾需用户另行授权）

## 4. 关键决策

- 用户 2026-12-05 14:2x 选定方向「真实模型端到端」+ 位级策略「严守位级门，只做保序改动」，据此本轮范围为只补计时与画像
- 调研纠正前提：T10/T11 的 pose fixture 加载的就是真实 yolov8n-pose ONNX，固定的是输入张量；故端到端增量在 letterbox、后处理与 CLI 路径，不在换模型
- 计时边界取 letterbox → 逐节点 → decode/NMS → pose 裁剪，排除 overlay 绘制与窗口提交（属 demo 开销，不是库提速对象）
- pose 关键点 CLI 需 --task JSON 而仓库内无该资产，本轮只验证 gitignored 的 t6_pose_task.json 是否匹配，不新增资产
- T11 已收口（PASS），本轮为新目标另立方案，不修改 T11 方案文件

## 5. 风险

- pose 关键点读数可能根本不可得：t6_pose_task.json 的 branch_node n36/n37 若与当前 IR canonical 名不匹配，attach 会静默回落 det-only，导致画像只有框没有关键点——须在 T12-A 先验证，失败如实报
- 真实模型资产只在盘（res/ 与 build/ 均 gitignored），换机或清 build 即不可复现；报告须记录绝对路径与 sha256
- 机器负载漂移极大（文档记录同一二进制 p50 在 565/850/908ms 间跳），三窗口仍可能不可比，须报离散度与负载
- 计时插桩本身有观察者效应（手册记录同构 OFF 自身散度 6.6%），小占比段（letterbox）可能落在噪声带内
- 构建产物陈旧：Copy-Item 还原会保留旧 mtime 导致 MSBuild 只重链不重编，曾跑出旧校验和

---

## 6. 分阶段任务（每任务 = 一子代理 + 质量门）

### T12-A · 计时插桩（letterbox / decode+NMS / pose 裁剪）

**路线：** 路线 1
**改动意图：** 在 letterbox 预处理外围、decode/NMS 调用链、pose 四步裁剪链与 det-only 解码加 steady_clock 计时，统一由一个 C stdio 输出器落 CSV；全部由新编译期宏隔离，默认关闭且关闭态空展开。同时验证 t6_pose_task.json 的 branch_node n36/n37 与当前 IR canonical 名是否匹配，attach 失败必须如实报 FAIL。
**涉及范围：** src/AI/neural_network/data/letterbox.cpp、src/AI/neural_network/v3/run/processors/decode.cpp、src/AI/neural_network/v3/run/processors/builtin_processors.cpp、examples/yolov8_demo/run_yolov8.cpp、新计时头、tests 探针

**质量门：**

- [ ] 宏关闭态：构建产物中该宏名与插桩字符串 0 命中，位级四门逐字通过
- [ ] 宏开启态：CSV 含 letterbox / decode_nms / pose_crop 三段耗时行，字段齐全
- [ ] attach 验证：给出 n36/n37 是否匹配的明确结论与证据
- [ ] 改动仅落在 C3 范围内，git status 逐文件核对

### T12-B · 端到端多窗口采样与证据包

**路线：** 路线 1
**改动意图：** 用 run_yolov8.exe --v3 跑真实 pose 与 office ONNX + 真实图片，N 帧、3 窗口，采集 letterbox / 逐节点 / decode+NMS / pose 裁剪四段 p50/p90 与占比，同时采样 CPU 负载；脚本与原始输出落 build/t14_pose_evidence/t12/。
**涉及范围：** build/t14_pose_evidence/t12/、采样脚本（ps1/py）、tests 探针参数

**质量门：**

- [ ] 每窗口原始 CSV 与日志齐全，含 CPU 负载注记
- [ ] 汇总表用三窗口中位值，pose 与 office 各一份，det-only 与 pose 分开标注
- [ ] 明确说明绘制/overlay 已排除在计时边界外

### T12-C · 位级复核与报告收口

**路线：** 路线 1
**改动意图：** 跑四门复核（pose fnv、test_pose_e2e 5 值台账、test_v3_acceptance frame_checksum、test_parallel_inference memcmp），写 REPORT_T12 分段占比报告，同步 docs/开发手册 v3/demo.md 与 operators 相关页的计时现状。
**涉及范围：** build/t14_pose_evidence/t12/REPORT_T12.txt、docs/开发手册/ai/neural_network/v3/demo.md、operators 相关页（如涉及）

**质量门：**

- [ ] 四门全绿且数值逐字记录在报告中
- [ ] 报告含分段占比表、p50 行号引用、口径差异说明、未完成项
- [ ] 手册同步且与实测一致

路线定义与串行规则见 `~/.dsh/skills/longtask-workflow/references/routes.md`。

---

## 7. 偏差台账

（父会话直接改、跳过派发或偏离 skill 的地方逐条记录：`longrun {action:"note"}` 追加到这里）

## 8. 检查点索引

（`longrun {action:"checkpoint"}` 追加：`<任务>-<轮次> → 路径`）
- [s-5740950a46] T12 质量轮结论：通过（3 个问题）
- [s-5740950a46] T12 质量轮结论：未通过（5 个问题）
