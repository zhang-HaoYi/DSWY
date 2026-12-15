# T10-plan-final-实现轮

生成时间：2026-11-20T11:52:27.867Z
> 会话：s-6be2ea3dcb

## 本轮目标
T10.1：依据 2026-11-20 T10.0 探针实测与用户裁定，把 T10 方案定稿（阈值/GL 取舍/fp16 门槛/回退语义/显存口径/家底数字全部改成可判定口径），并新建 v3/gpu_backend.md 手册骨架；不改源码、不构建。

## 变更文件
- docs/compose/plans/2026-11-18-t10-dx12-gpu-execplan.md — 全文改写定稿（276 行，原 189 行草案）：顶部状态改「定稿（2026-11-20）」并注明依据 T10.0 探针 + 用户 2026-11-20 裁定、行号核对基线 d9425474、保留「主方案 T0–T12 历史台账不变」关系说明。
- 同文件 §0 目标与范围 — 改为「DX12 单后端主路径 + 只做推理 + GL 不接 + VK 不选」，新增 5 行「边界（不得回退）」裁定表（训练/GL/VK/执行器入口按输入数分流/帧数据禁止读 gpu_output_cache_）。
- 同文件 §1 硬约束 G1–G9 — 逐条重写并保留「落地检查」列：G1 家底 31/26 个 test_gpu_*；G2 写入 fp32 max_abs≤1e-4 + 良态 max_ulp≤256（|ref|≥5e-2）+ 朴素 ULP 只打印、fp16 max_abs≤5e-3 + ULP 只打印、双参考（CPU fp32 判定 / GPU fp32 归因）；G3 现状 include 行号；G4 VK 9 处 not_implemented + C9；G5 GL 三条缺口 + T10.2 不扩 GL；G6 fp16 部分覆盖 + 双轨显式钉住；G7 台账更正（dc1972 = repro_synth 合成图，office 三值 041c…/bb00…/9e32…，thread_budget 参与 hash）+ 4/4 门；G8 改为「新增 API 而非暴露已有」；G9 定向构建 + 两干净窗。
- 同文件 §2 基线与目标 — 现状列全部换成 2026-11-20 实测/核对值（plan.memory 恒 0、VK 9 处占位、GL 缺 set_frame_count、rhi 反向依赖三处、AI 批处理全后端走 gl_submitter、31/26 家底、探针 73 行汇总），新增「探针」行。
- 同文件 §3 明确不做 — 补「不做 GL（T10.2 不扩 GL）」「T10 内不改队列层」「阈值不得在实现轮调整」。
- 同文件 §4 关键决策 — 新增/改写：帧数据承载禁读 gpu_output_cache_（含探针两帧 PASS 的适用边界）、执行器按输入数分流、GPU 异常一律回退 CPU + 计数绝不崩（含解释器不动的边界）、fp16 两轨钉法、显存三路并列 + 4× 预算与池驻留。
- 同文件 §5 风险 — 重排为 R1–R13，全部挂探针/审计实测证据（新增 R4 dense X3000 与 0xC0000409、R5 异常终止、R7 显存 4×、R8 轨道同值、R9 多输入漏键、R12 队列缺口归因、R13 台账误记）。
- 同文件 §6 任务分解 — T10.0 标「已完成」并勾选门；新增 T10.0b「dense 的 DX12 着色器缺口」含 5 条门与「补不上则回退 CPU + 计数」；T10.1 标已完成；T10.2 增 C9 用例 fallback_no_vk_throw 与「不扩 GL」门；T10.3 增按输入数分流断言、禁读缓存 grep、max_inflight=2 用例；T10.4 增 fp16 钉轨断言与显存三路；D1 标「已完成 2026-11-20」并勾选门。
- 同文件 §7 探针清单 — 由「待执行」清单改为「已完成 + 实测结论」表（6 项逐条写实测值：设备矩阵、73 行 13 键分布、inflight PASS、GL 审计、显存 before/after、CPU 重复位级）。
- 同文件 §8 性能验收协议 — 细化：静置 ≥60 s、[BENCH-ENV] 行锚点、设备自证作废窗、不重跑到过。
- 同文件 §9 证据摘要 — 按 2026-11-20 现状重排为 9.1 V3 侧 / 9.2 AI GPU 家底 / 9.3 rhi 后端 / 9.4 plan_hash 复现命令（4 条可执行命令 + 期望 hash），行号逐条核对（修正 warm_prologue_params :113→:119、interpreter 措辞、buffer_pool 措辞等）。
- 同文件 §10 开放项 — 删除已裁定项（阈值/GL/rhi 解耦范围/VK 标注/fp16 参考/D1 先后），只留 5 项真正未决：验收机型与驱动固定、无 DX12 机器 skip 还是硬失败、两干净窗如何取、T10.0b 补不上时 GPU 占比措辞、attention 同型缺口。
- docs/开发手册/ai/neural_network/v3/gpu_backend.md — 新建（225 行）v3 手册骨架：头部模块块（模块文件/职责/交叉链接/命名空间/构建目标/依据）+ 目录锚点 + 10 节：①定位与生效范围 ②设备能力查询 API（计划中，含现状「不是暴露已有」与 6 项能力表）③后端选择与回退语义（现状坑表 + T10 选路 + 回退链图）④容差门（度量定义表 + fp32/fp16 门表 + 为何 fp16 不设 ULP + 双参考 + 报告表列）⑤回退位级承诺（4 场景表 + 禁止事项）⑥fp16 覆盖矩阵（逐键表 + 两轨钉法 + 断言）⑦显存口径（plan 恒 0 + 三路并列表 + 实测 4×/46 MB 驻留）⑧已知缺口（dense 修复进展/GL 不接/VK 占位/AI 路径未整体接三队列）⑨运行与取证（探针/对拍/bench 命令 + skip 约定）⑩残余风险与待裁定。
- docs/开发手册/ai/neural_network/v3/parity.md — 最小追加 1 行：§1「非目标」行 GPU 通道后加交叉链接 [gpu_backend.md](./gpu_backend.md)，其余未动（git diff 仅 1 行）。

## 关键决策
- 旧口径「plan_hash=dc1972e3b1876bbb 是 office 未融合计划」被推翻：它是 test_plan_repro 的合成图 repro_synth（conv→bn→silu→conv→silu，budget=4）基线；office 未融合按注册表分三值（041c/bb00/9e32），且 thread_budget 参与 hash。依据：实读 test_plan_repro.cpp:58、exec_plan.cpp:167/183，并在 LastTest.log 与三份手册里交叉验证。
- 旧口径「VK 11 处占位、工厂抛 not_implemented」被推翻：工厂已返回真实 vk_context（vk_backend.h:114），实际 throw 只剩 9 处（vk_device.h:187-238，grep 的 11 命中含 2 条注释）。
- 旧口径「device_info 能查能力、只差回退语义」被推翻：device_info 只有 4 字段，adapter 名是占位串、feature level 查完即弃、无 fp16/compute queue 查询 ⇒ G8 改为「新增 API」（探针实测 max_storage_buffer_size=0、dedicated_video_memory=0）。
- 旧口径「执行器只有 forward(Tensor)」被推翻：多输入节点走 forward_multi（executor.cpp:972/1156），且 concat/detect_head 只有 forward_multi_device ⇒ GPU 入口必须按输入数分流，否则漏两键。
- 旧口径「GL 与 dx12 三队列的差距是 GL 独有」被推翻：所有后端 AI 批处理都走软 gl_submitter（compute_shader.h:1752 默认构造 → command_queue.h:609；dx12_submitter 只在 tests；directx12/README.md:345 明示）⇒ 改写成「AI 路径整体未接三队列」。
- 「GL 条件纳入」被裁定为「能力不足、暂不接」：缺 set_frame_count（基类 false，仅 DX12 override）、无三队列/跨队列衔接、多帧在途未验；T10.2 明确不扩 GL。
- 阈值从「候选」定死（用户 2026-11-20 裁定）：fp32 max_abs≤1e-4 + 良态(|ref|≥5e-2) max_ulp≤256（实测 66），朴素 max_ulp 只打印（实测 6,017,893 全来自近零）；fp16 max_abs≤5e-3（实测 2.36e-3），ULP 只打印（良态实测 1.8e4~2.4e4、max_rel 0.52）。
- fp16 参考口径裁定为「双参考都打印（CPU fp32 与 GPU fp32），判定以 CPU fp32 为准、GPU fp32 只作归因」，替代原开放项。
- 显存口径改为三路并列（query_vram 前后差 + buffer_pool stats_summary（bytes 不含活跃缓冲）+ 几何推算），并按实测 4× 放大预算、接受释放后池驻留 46 MB；plan.memory 因 office 无形状传播恒 0，不作口径。
- 帧数据承载明确规定：禁把 gpu_output_cache_ 当帧数据源（探针两帧 PASS 只覆盖顺序两帧+立刻下载），T10.3 用返回值/显式 GPU 槽。
- GPU 异常处理升级：现有 executor catch 语义是「帧失败 V3R1003」，T10.3 改为「回退 CPU 再试 → 计数」，解释器路径不动。
- 家底数字更正：着色器头 15 + fp16_select.h（共 16 个 .h）、test_gpu_*.cpp 31（tests/ai/neural_network 26），取代旧写的 16/20/29。

## 验证方式与结果
锚点（docs/compose/tools/check_anchors.ps1，Root=E:\文档\work_space\C++\My_lib）：方案 SCALE=108 OK=108 MISMATCH=0 NOTFOUND=0 EMPTY=0 VERDICT=PASS；gpu_backend.md SCALE=31 OK=31 MISMATCH=0 NOTFOUND=0 EMPTY=0 VERDICT=PASS；parity.md（被改 1 行后复跑）SCALE=46 OK=46 MISMATCH=0 NOTFOUND=0 EMPTY=0 VERDICT=PASS。改写前草案为 SCALE=19 OK=1 NOTFOUND=18（裸文件名全部无目录前缀），已全部改为仓库根相对全路径。逐条实读核对的行号：exec_plan.h:37/50/109/112/117（PlanNode/MemoryPlan/peak_bytes/ExecPlan）；lower.cpp:59,234（d.backends={"cpu"}）、:335/:354（value 无 shape）；executor.cpp:952/972/1145/1156（forward/forward_multi）与 :953/:973（catch）；interpreter.cpp:66；exec_plan.cpp:167/183（bitmap_version_of 含 budget、canonical_json 收 bitmap_version）；context.h:143（set_frame_count 基类 false）、:252（select_backend）、:299（auto 候选含 vulkan）、:313（preferred=directx12 候选 {dx12,opengl}）、:327（vk_no_fallback）；dx12_context.h:626（唯一 set_frame_count override）；device.h:29（device_info 仅 4 字段）；dx12_device.h:390（device_name 占位）/399（max_storage_buffer_size=0）；vk_device.h:187→238（9 处 not_implemented，grep 计数 11 含两条注释，实际 throw 9 条）；vk_backend.h:114（create_vk_context_instance）；buffer_pool.h:32/43/47（AI 依赖）/141（stats_summary）；compute_context.h:141（buffer_pool）/181（query_vram）；compute_shader.h:1752（frame_slot::queue）/245/297/316/332（begin_batch/end_batch_submit/deferred/wait_deferred）；command_queue.h:609（默认 gl_submitter）；directx12/README.md:345（生产批处理仍走 gl_submitter）；dense_operator.cpp:398/404（pick_shader dx12=false）；dense_shader.h:26 起（只有 GLSL，无任何 _hlsl 符号）；conv_bn_silu_operator.cpp:338（fp16 显式拒绝）；concat_operator.cpp:532 / detect_head_operator.cpp:1100（只有 forward_multi_device）；operator.h:87/105（GPU 入口缺省）；gpu_operator.h:63/119/226；registry.h:95（backends 字段）；test_plan_repro.cpp:44（kEmitBudget=4）/58（repro_synth）；test_op_parity_common.h:39（ulp_diff 单调映射）；bench_inference_v1v2.cpp:270（--device）/375（BENCH-ENV）；tests CMakeLists.txt:2293/2746/2834。家底数字复核：include/AI/neural_network/gpu/shaders 下 16 个 .h = 15 个着色器头 + fp16_select.h；test_gpu_*.cpp 共 31、tests/ai/neural_network 下 26；注册表 13 键（lower.cpp 12 个 make_desc + dfl_anchor）。hash 复核：dc1972e3b1876bbb（LastTest/acceptance）、041c8bda42cf7007（demo.md §3 实测）、bb0067336ec62d80（test_frontend_onnx_parity 日志）、9e329b572655bcbb（test_frontend_json 日志 [json] plan_hash(nofuse)）。exe 路径实存：build\tests\Release\neural_network\{test_plan_repro,test_frontend_onnx_parity,test_frontend_json,t10_gpu_probe}.exe、build\bin\Release\yolov8_demo\run_yolov8.exe。未构建、未改任何源码（git status 确认源码区零变更）。

## 未完成项
- 方案 §10 的 5 项开放项待用户裁定（机型/驱动、无 DX12 行为、干净窗取法、dense 回退占比措辞、attention 缺口是否单列）
- gpu_backend.md §2/§3.2 留「计划中」占位，待 T10.2 完成后回填真实 API 名与行号
- v3 手册索引未加 gpu_backend.md 链接（不在本次可写范围）

## 遗留风险
- T10.0b 是否能在 T10.3 前补上 dense：探针实测 6 档全 GPU-FAIL（DXC X3000 (3,33)），且 dense_shader.h 完全没有 HLSL 源（只有 GLSL 定义）+ 四个 pick_shader 调用点传 dx12=false；若另一个子代理补不上，方案已写「显式回退 CPU + 计数」，但「GPU 全链跑通」的措辞需按开放项 4 裁定。
- 无 DX12 机器的行为未定（skip exit 77 vs 硬失败），且 77 分支从未在真机验证 —— T10.4 用例断言之前必须先裁定，否则 CI/他人机器上行为不可判定。
- 两干净窗的具体取法（时长/帧数/重复次数/进程黑名单）仍未定稿，§8 只钉了原则与必须记录项；T10.4 性能结论可能被判「数据仅相对」。
- T10.2 会改 include/rhi/context.h、device.h、directx12/dx12_device.h 与 buffer_pool.h，而并行 vk 会话正在写同一批 rhi 头（工作区 77 项未提交，含 rhi 头与 CMakeLists）—— 开工前必须重核 git status/HEAD，否则冲突。
- V3 手册索引未加 gpu_backend.md 链接：本次可写范围只允许方案/gpu_backend.md/parity.md，v3 目录索引（若存在）未改，建议 T10.2 回填时补一条索引。
- 本会话未构建、未运行任何用例：所有「已完成」标记来自 T10.0/D1 检查点与探针日志（build/t10_probe_logs/），本轮不产生新的运行时证据。
- attention 与 dense 同型（pick_shader 传 dx12=false），但 attention 不在 13 键内、未纳入 T10.0b，已在方案开放项 5 与手册 §8.1 登记为已知缺口。

## 下一步建议
T10.2 开工前待确认：①与并行 vk 会话核对工作区基线（git status/HEAD d9425474，rhi 头是否已被改）；②确认 T10.0b 是否已完成（dense 三轨 GPU-FAIL → OK），决定 T10.3 是否走「dense 显式回退」路径；③在 T10.2 前把「验收机型/驱动固定」「无 DX12 机器 skip 还是硬失败」两条开放项报给用户裁定；④T10.4 前定稿两干净窗取法（时长/次数/进程黑名单）；⑤T10.2 落地后回填 gpu_backend.md §2（真实 API 名与头文件行号）与 §3.2（C9 修法）。
