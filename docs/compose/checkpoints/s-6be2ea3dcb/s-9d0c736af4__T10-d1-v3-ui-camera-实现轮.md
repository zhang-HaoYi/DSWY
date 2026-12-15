# T10-d1-v3-ui-camera-实现轮

生成时间：2026-11-21T02:34:50.952Z
> 会话：s-9d0c736af4

## 本轮目标
D1-v3：把 demo 的 V3 从「测试形态」整改成真 demo——V3 走进真实相机 + 实时显示、3 帧在途、显示不阻塞；V3 零新增配置项（入口自动判定、后处理形态由 plan 推导、编译预算固定 4、无落盘）；原来塞在 demo 里的测试职能整体迁到 tests 下的无人值守验收目标 test_v3_acceptance

## 变更文件
- examples/yolov8_demo/run_yolov8.cpp — 配置菜单删回 9 项（原 10–15 V3 专属项 + 分支 + RunAppConfig 6 字段 + 死代码 v3_default_model_for/demo_ask_int/demo_parse_int_strict/demo_trim_copy/demo_is_valid_utf8/demo_menu_text_utf8/V3DemoAssets/v3_resolve_demo_assets/v3_path_readable/v3_demo_asset_problem 全删）；模型改取「3. 模型选择」的 model_name（空⇒缺省 yolov8n-office + 日志说明）
- examples/yolov8_demo/run_yolov8.cpp — V3 入口自动判定（模型目录内 <名>_config.json ⇒ json 旧版兼容，否则 onnx 主路径，日志打印依据）
- examples/yolov8_demo/run_yolov8.cpp — 后处理形态推导 v3_derive_post_shape（IR tasks kpt / plan kpt 分支节点 / 图输出≥2 ⇒ 多任务七步；否则 det-only；日志打印依据与结论）
- examples/yolov8_demo/run_yolov8.cpp — 编译预算固定常量 kDemoV3ThreadBudget=4（进 bitmap/plan_hash；日志写明与 runtime 池 32 主+64 副不是同一参数），运行期 3 帧在途常量 kDemoV3Inflight=3
- examples/yolov8_demo/run_yolov8.cpp — CPU 臂 3 帧在途：run::Session{max_inflight=3, policy=latest}，submit 逐帧 + try_take 非阻塞取最新完成帧；V3R1008 背压计 submit_rejected 继续显示
- examples/yolov8_demo/run_yolov8.cpp — GPU 臂 3 帧在途（流水线级）：新增 V3GpuPipe（队列深度 3、队满丢最旧、工作线程串行 GpuExecSession::run_frame、执行 inflight=1），compare_per_node=false
- examples/yolov8_demo/run_yolov8.cpp — 真实相机 + imshow 实时显示（复用 RgbCamera/StereoCamera/win_title_to_ansi/letterbox_bgr_to_nchw/v3_draw_overlay），ESC 退出；相机不可用⇒告警 + 回退合成输入跑 3 帧（写明「本次无相机」）
- examples/yolov8_demo/run_yolov8.cpp — 删除 v3_write_text/v3_print_det_only_candidates 落盘、v3_print_temporal_stats、v3_make_multitask_ir/v3_multitask_task_json/v3_fill_synthetic_weights/v3_run_multitask_postprocess（整体迁 tests）；demo 无任何结构化落盘
- examples/yolov8_demo/run_yolov8.cpp — 在途/显示统计行 v3_print_pipeline_stats（在途/submitted/completed/delivered/dropped/submit_rejected/显示循环/p50/p95）+ latest 丢帧说明行 + 帧校验和 vs 台账基线比对行
- examples/yolov8_demo/run_yolov8.cpp — CLI 收窄：保留 --v3/--engine/--model/--image/--frames(缺省3)/--conf/--help；删除 --entry/--threads/--out/--multitask（给了明确报错并指向 tests 目标）；v3_print_usage 重写；main_menu 状态行与引擎菜单文案同步
- tests/ai/neural_network/v3/test_v3_acceptance.cpp — 新建（约 1400 行）：--entry onnx|json|multitask/--model/--image/--frames/--threads/--conf/--out/--device cpu|dx12/--fp16；[ACCEPT] 断言 plan_hash=041c8bda42cf7007（ONNX office + threads 4）、帧校验和=9427604722699381522（十进制；日志 0x 前缀为历史写法）、dx12 设备自证+后端计划+逐节点 CPU 参考对拍+回退原因、JSON 入口 plan_hash 实测登记；迁入 make_multitask_ir/multitask_task_json/fill_synthetic_weights/merge_det_kpt/decode_det_only/run_multitask_postprocess/print_temporal_stats/bundle_from_dag
- tests/ai/neural_network/CMakeLists.txt — 末尾纯追加 test_v3_acceptance 目标（EXCLUDE_FROM_ALL、无 add_test、照 t10_3_gpu_exec 链接配方 + SOURCE_DIR + /bigobj），0 行删除
- docs/开发手册/ai/neural_network/v3/demo.md — 重写 §1/§3/§3.1/§4/§5/§6/§7/§8/§9/§10/§11/§12，新增 §13（test_v3_acceptance 用途/开关/断言/实测表）
- docs/开发手册/ai/neural_network/v3/postprocess.md — 修 2 条 run_yolov8 位移锚点（v3_print_det_only_candidates:2143→v3_decode_det_only:2240、run_v3_demo:2443→:2666）+ 时序计数落点改 tests（v3_print_temporal_stats:1862→test_v3_acceptance.cpp:824）
- docs/compose/plans/2026-11-18-t10-dx12-gpu-execplan.md — §1 G7 补 D1-v3 口径（预算固定常量 4，台账不变；运行期池并行度不是同一参数）；§6 新增 D1-v3 节（6 条整改 + 3 条追加 + 质量门）；§9.4 复现命令②改 demo 无 --entry/--threads + 新增 test_v3_acceptance 命令；§10 新增开放项 7（GPU 臂每帧 GPU 槽/实例克隆）与 8（测试职能迁移登记）
- docs/开发手册/ai/neural_network/v3/acceptance.md — 2 条 run_yolov8 锚点随之更新（v3_print_session_stats:1828→:1896；时序计数改 tests 落点）
- docs/开发手册/ai/neural_network/inference/async_parallel_engine.md — 1 条 run_yolov8 锚点随位移修正（pcfg.input_h 行：run_yolov8.cpp:213-214→examples/yolov8_demo/run_yolov8.cpp:290）

## 关键决策
（无）

## 验证方式与结果
构建（定向 target，均无 error C/LNK）：cmake --build build --config Release --target run_yolov8；--target test_v3_acceptance。实测：①demo CPU `--v3 --model yolov8n-office --frames 3` ⇒ plan_hash=041c8bda42cf7007、`[V3 stats] CPU 在途=3 submitted=3 completed=3 delivered=2 dropped=1`、帧校验和 0x9427604722699381522 且「vs 台账基线 …一致=是」；`--frames 1` ⇒ submitted=1 completed=1 delivered=1 seq=1 校验和 0x9427604722699381522。②demo 真实相机（菜单 2→9→3→0→1）⇒ `<RgbCamera> 初始化成功: 后端 DSHOW 实测 fps 27.7`、`输入源: 真实相机`、`[V3 stats] CPU 实时 在途=3 submitted=12 completed=9 delivered=9 显示循环=540 帧耗时 p50=5801.53ms`（显示循环 ≫ completed ⇒ 显示不阻塞），候选 person 0.91 正常解出。③相机不可用回退（菜单相机类型改双目）⇒ `**本次无相机**…回退确定性合成输入…共 3 帧`、submitted=3 completed=3 delivered=3、三帧校验和同基线、正常退出 EXIT=0。④JSON 入口 demo `--v3 --model yolov8n-office-old` ⇒ `入口自动判定: json`、operators=37/operator_fusion=false、plan_hash=041c8bda42cf7007、帧校验和 0x9584091927318484525。⑤--image 中文绝对路径 ⇒ `真实图片 E:\文档\…\img (57).jpg (1024x1024) letterbox 到 640x640`。⑥V1 不退化：`--engine v1` 输出 [V3] 行数 = 0。⑦test_v3_acceptance 五臂全 EXIT=0 / ALL PASSED：--entry onnx --threads 4（plan_hash=041c8bda42cf7007、frame=0 校验和=9427604722699381522 期望=9427604722699381522）、--entry json（json_plan_hash_recorded=041c8bda42cf7007）、--multitask --frames 3（2 输出、n_records=154、temporal frames_advanced=3 tracks_created=131）、--device dx12（adapter="NVIDIA GeForce RTX 5060 Laptop GPU" feature_level=12_2 fp16_native=1 compute_queue=1、gpu_nodes=37 cpu_nodes=0 multi_nodes=5、max_abs=4.959e-05 ≤1e-4、良态 ULP 2848 只诊断、回退=0）、--device dx12 --fp16（fp16_nodes=37 fp16_native=7、#36 detect_head 回退并给原因、fp16 链级 max_abs=3.708e-01 只诊断不设门）。⑧--out 落盘 frame_0_det_only_candidates.json（345 B，det_only=true/not_applicable_steps）。⑨锚点 check_anchors.ps1：demo.md SCALE=53 OK=53 MISMATCH=0 PASS；方案 SCALE=280 OK=280 PASS；acceptance.md SCALE=19 OK=19 PASS；postprocess.md SCALE=172 OK=164 MISMATCH=8（2 条 run_yolov8 位移锚点已修；余 8 条 = registry.h 6 条 + src/AI/neural_network/CMakeLists.txt 2 条，均为并行会话未提交改动所致：已用 git show HEAD 复算证明 HEAD 版本上这些锚点成立，按指令如实列出不动）；async_parallel_engine.md 余 16 条 NOTFOUND 为既有路径形态缺陷（裸 async_parallel_engine.cpp:NNN 缺目录前缀），非本轮引入。⑩语义抽查（人读被引行）：run_yolov8.cpp:2666=run_v3_demo 定义、:2538=class V3GpuPipe、:2240=v3_decode_det_only、:2298=v3_derive_post_shape、:2326=v3_run_multitask_derived、:1775=kDemoV3ThreadBudget；test_v3_acceptance.cpp:824=print_temporal_stats、:634=decode_det_only、:1106=run_dx12、:1299=main；CMakeLists.txt:2854=NAME test_v3_acceptance。⑪git status 收尾：本轮改动文件 = examples/yolov8_demo/run_yolov8.cpp(M)、tests/ai/neural_network/CMakeLists.txt(M，纯追加 0 删除)、tests/ai/neural_network/v3/test_v3_acceptance.cpp(新)、v3/demo.md(M)、v3/postprocess.md(M)、v3/acceptance.md(M)、inference/async_parallel_engine.md(M，1 行锚点)、docs/compose/plans/2026-11-18-t10-dx12-gpu-execplan.md(未跟踪)；未触碰 rhi/runtime/v3 库头/v3 processors 生产代码

## 未完成项
- GPU 臂执行级 3 帧在途未做（T10.3 只交付单帧 GPU 执行器；每帧 GPU 槽/算子实例克隆超出 T10 范围）——已登记方案 §10-7
- demo 的「推导出多任务」分支（v3_run_multitask_derived）无真实多任务资产可实测，仅编译+代码审查；真实导出件（[1,K,3,anchors] 布局）未接
- postprocess.md 余 8 条锚点 MISMATCH（registry.h 6 + src/AI/neural_network/CMakeLists.txt 2）属并行会话未提交改动，按指令未修；async_parallel_engine.md 余 16 条 NOTFOUND（裸文件名路径形态）为既有缺陷，未修
- demo 实时模式的 ESC 退出路径的退出统计块未在相机实时运行中实测（进程需人工 ESC）；同一代码块的固定帧数路径已实测
- 无 DX12 机器上的 skip(77) 分支未在真机验证（本机为 DX12 真机）

## 遗留风险
- 相机实时模式单帧 CPU 推理 ~5.8s（3 帧在途并发争用后 p50 5.7-6.5s）导致绝大多数采集帧被 submit 拒绝（submit_rejected 单调增），这是「显示不阻塞」的代价；若后续要提升实际吞吐需 GPU 臂或降低输入分辨率
- V3R1008 背压日志只打前 3 次；实时模式 submit_rejected 计数增长很快，统计行数值量级大但语义正确
- latest 策略在固定帧数模式下可能丢弃先完成帧（实测 dropped=1/3），故 demo 打印了「交付帧校验和即帧 0 基线」说明行；质量轮若要求逐帧 seq 全覆盖需改用 ordered 策略（会与用户裁定的 latest 冲突）
- fp16 档 detect_head 回退给出链级 max_abs 0.37：按方案 §1 G2 只诊断不设门，但若下游误把该值当精度结论会误解（文档已写明）
- docs 的 demo.md/acceptance.md 由 write/edit 改为 LF 行尾（仓库其余为 CRLF，git autocrlf 会归一化）；仅工作区显示差异
- 测试目标 test_v3_acceptance 不进 ctest（与探针同口径），质量轮需手工跑；未纳入 CI

## 下一步建议
质量轮建议：①实测复核 demo 相机实时路径（显示循环 vs completed）与相机失败回退；②复核 test_v3_acceptance 五臂断言与 exit code；③锚点复跑三份主文档（demo.md/方案/postprocess.md）并确认 8 条并行会话锚点状态；④人读抽查 demo.md §3.1 与 §13 语义；⑤裁定 GPU 臂执行级 3 帧在途是否单开后续项（方案 §10-7）
