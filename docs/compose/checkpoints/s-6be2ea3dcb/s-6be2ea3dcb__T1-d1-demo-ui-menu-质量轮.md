# T1-d1-demo-ui-menu-质量轮

生成时间：2026-11-20T10:43:47.699Z
> 会话：s-6be2ea3dcb

## 本轮目标
只读复核 D1「demo 终端 UI V3 入口」的 4 条质量门 + 代码质量 + 范围核对 + plan_hash 041c vs dc1972 归因；逐条实跑，不采信实现者自述。

## 变更文件
（无）

## 关键决策
- D1 质量轮判定：通过（4 条质量门全 PASS；代码质量/范围 PASS）。
- plan_hash 041c 与 dc1972 不是同一 IR：dc1972 的确切复现命令是 build\tests\Release\neural_network\test_plan_repro.exe（输出 [repro] plan_hash=dc1972e3b1876bbb，4/4 PASS，属 repro_synth 合成图、budget=4）；T10 方案 G7 的「office 未融合计划仍 dc1972」父注是台账笔误，office 未融合 hash 为 demo 注册表 041c / 纯 builtin+onnx 注册表 bb00 / 无融合注册表 9e32（同 IR 不同 rule_set_version）。thread_budget 确为 plan_hash 输入（2→14b7…，4→041c…），但 041c≠dc1972 的根因是不同 IR/注册表，非回归。

## 验证方式与结果
【只读，未改工作树；exe mtime 2026/11/20 18:33:06 > 源码 18:30:24，跑前已核】
1) 无参菜单进 V3（PASS）：cwd=build\bin\Release\yolov8_demo，输入 3,1,yolov8n-office,1,1,4,0.25,-,4。主菜单出现「3. V3 引擎 (V3 Engine)」；[V3 菜单] 本次配置 帧数=1 线程=4 conf=0.250000 输出=不落盘；[V3] 前端资产: 模型=yolov8n-office（res/models 解析）；plan_hash=041c8bda42cf7007 ir_hash=ae23ba85600eea4a rule_set_version=680b0be2f26cef6b bitmap_version=00d2fec441a14819 nodes=37；frame=0 校验和=0x9427604722699381522、候选数=0；「V3 运行成功，返回主菜单」；exit=0。
2) CLI 仍可用（PASS）：--v3 --entry onnx --model yolov8n-office --frames 1 --threads 4 --conf 0.25 与 --engine v3 --frames 1 --threads 4 --conf 0.25 均得同一 plan_hash=041c…、同一校验和 0x9427…、exit=0（三路径同装配）。
3) V1/V2 回退（PASS）：--engine v1 与 --engine v2 管道喂 "0" → 仅原菜单（1 开始推理/2 配置参数/+新 V3 项/退出），无任何 [V3] 输出，exit=0；"2","0","0" 能进「推理参数配置」10 项菜单并返回。diff 证明 run_inference/config_menu 零改动；菜单新增第 4 项是计划要求（fallback 下「退出」编号由 3 变 4，属预期）。
4) V3 菜单各选项（PASS）：JSON（3,2,yolov8n-office-old,…）→ operators=37 connections=42、plan_hash 041c、frame 校验和 0x9584091927318484525；多任务（3,1,yolov8n-office,2,2,…）→ 入口=multitask nodes=6 outputs=2 tasks=2、plan_hash=7b77ae38e701bcd3 bitmap=2eaaf6cb6437e5fe、n_records=154；非缺省 frames=3/threads=2/conf=0.05/输出=%TEMP%\d1qa-out → 配置行逐项生效、plan_hash=14b7eef57e92e6dd bitmap=1d023c569bc19417、执行 frame=0/1/2、落盘 3 个 frame_*_det_only_candidates.json；非法 abc/0/2.0 → 三条 [V3 菜单] 输入非法告警后回退缺省 1/4/0.25，继续运行 exit=0；显式目录（%TEMP% 拷贝资产，非 res/models 形态）→「菜单显式路径」+ 显式 dir/onnx、plan_hash/校验和同缺省、类别名 80；不存在显式目录 → 明确错误「菜单前端模型路径下没找到 ONNX 权重…」并回主菜单、exit=0；仓库中文路径输入 → 归一到 res/models 目录名、路径中文无损坏。
5) help/锚点（PASS）：--help 含新增两行（无参数启动/V3 项、逐项缺省）且 exit=0；pwsh docs/compose/tools/check_anchors.ps1 -Md "docs/开发手册/ai/neural_network/v3/demo.md" -Root … → SCALE=31 OK=31 MISMATCH=0 NOTFOUND=0 EMPTY=0 VERDICT=PASS。
6) plan_hash 归因（PASS，属口径差异非回归）：build\tests\Release\neural_network\test_plan_repro.exe 实跑 4/4 PASS，输出 [repro] plan_hash=dc1972e3b1876bbb cache_key=cccb11e5fc9bf0c9|536a6c13760b9735|7393acd6a1adf5ff，cross_process 用例 PASS → dc1972 是 test_plan_repro 合成图 repro_synth（conv→bn→silu→conv→silu，固定 thread_budget=4）的 hash，不是 office 计划（plan_hash 含 ir_hash，不同 IR 不可能同 hash）。plan_hash=fnv1a64(canonical_json)，输入项见 src/AI/neural_network/v3/compile/exec_plan.cpp:178-313：ir_hash/rule_set_version/bitmap_version/variant/节点/values/bridges/bitmap{thread_budget,entries}/schedule/memory/backward_order。thread_budget 实测参与：同一 office IR threads=2 → plan_hash=14b7eef57e92e6dd bitmap=1d023c569bc19417；threads=4 → 041c8bda42cf7007 bitmap=00d2fec441a14819。注册表也参与：test_frontend_onnx_parity.exe（11-18 21:14 旧二进制）→ [plan] json_hash=bb0067336ec62d80 onnx_hash=bb0067336ec62d80（builtin+onnx 规则）与 [fold] nofuse=9e329b572655bcbb（无融合规则）；demo 额外 ensure_builtin_processors → rule_set_version=680b0be2f26cef6b → 041c。D1 的 11 个 hunk 只改资产路径/日志/类别名/菜单，默认路径 asset_model==opt.model、仍走原 ModelManager，不触碰 IR/注册表/CompileOptions ⇒ 041c 非 D1 引入；菜单与 CLI 同 hash/同校验和已自证。
7) 代码质量（PASS）：正/负 diff 无 printf/TODO/FIXME/DISABLED/#if 0/注释掉分支；错误文案明确；编码只复用既有 v3_ansi_arg_to_utf8（v3_menu_text_utf8 仅在其上判断 valid-UTF8），v3_path_from_utf8/v3_path_to_utf8 均为 HEAD 既有（已核 git show HEAD）；run_v3_demo 只有一处定义、菜单末尾直接调用（非第二套装配）；main_menu 仅 2 处纯插入（item id=3 + case 3），config_menu/run_inference 零改动（逐 hunk 核）。
8) 范围：git status 现 77 行 = D1 目标 2 个（ M examples/yolov8_demo/run_yolov8.cpp、 M docs/…/v3/demo.md）+ 既有基线 73 项 + 并行 T10.0 探针 2 项（ M tests/ai/neural_network/CMakeLists.txt、?? tests/ai/neural_network/v3/probe/，mtime 18:40/18:42 晚于 D1 定稿 18:35，内容自证 T10.0 探针，非 D1）。核时若只看 D1 增量：仅 2 个目标文件。

## 未完成项
- 真实 TTY 手测（方向键/回车/ESC/鼠标）未做，仅管道 fallback。
- T10 方案 G7 笔误未改（非 D1 范围，需 T10 会话修正）。
- 本轮未再构建（只读轮；构建通道对子会话不可用），编译正确性以既有产物 mtime 与实跑为准。

## 遗留风险
- T10 方案 §1 G7 引用的基线 dc1972e3b1876bbb 实为 test_plan_repro 合成图 hash，非 office 计划；建议 T10 会话在实施前修正该父注，否则 T10.3 门「plan_hash=dc1972 不变」无法按字面判定。
- 工作树在复核期间被并行 T10.0 探针改动（2 项新增），结论基于 D1 两个目标文件自身的 diff；合并前需重核 git status 归属。
- 本次只跑管道 fallback（enable_raw_mode 失败路径）；真实 TTY 下方向键/鼠标/全屏渲染与「回车即用缺省」未人工点测；菜单文本编码仅覆盖 UTF-8 管道输入（中文路径归一实测 OK）。
- 显式路径分支在问完帧数/线程/conf/输出后才校验目录，坏路径要多走几步才报错（不崩溃、文案清楚）。
- demo.md §3.1 缺省表未写明：第二次进入向导时以「上次配置」为缺省（g_v3_menu_opt 持久化）。

## 下一步建议
建议父会话：D1 标完成/合并；同时把 T10 方案 G7 的 dc1972 父注改为「test_plan_repro 合成图基线」，office 未融合 hash 按注册表口径记录（demo=041c，parity 注册表=bb00），并知会并行 T10.0 会话其 probe 改动已在工作树。
