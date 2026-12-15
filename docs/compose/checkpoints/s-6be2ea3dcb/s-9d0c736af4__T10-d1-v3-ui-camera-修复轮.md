# T10-d1-v3-ui-camera-修复轮

生成时间：2026-11-21T02:54:43.848Z
> 会话：s-9d0c736af4
> 说明：本文件为**覆盖写后的终版**（此前一版写入后，lead 追加要求补 demo.md:166 同源遗漏，故整体覆盖，避免旧结论残留）。

## 本轮目标
修复质量轮点名的 A–F 六项（delivered/dropped 定值、参数被拒仍 EXIT=0、线程池注释 32 副陈旧、菜单返回项编号说明、V3GpuPipe::stop() 退出取舍注释、真实图片示例路径）+ lead 追加的 A 同源遗漏（demo.md:166 菜单 d 臂定值），并复跑退出码/台账/锚点取证

## 变更文件
- examples/yolov8_demo/run_yolov8.cpp:1774 — C：注释「32 主 + 32 副线程」改「32 主 + 64 副线程，thread::get_pool().init() 缺省 core=32、max=core×2」，只改注释、行数不变
- examples/yolov8_demo/run_yolov8.cpp:2604-2605 — E：V3GpuPipe::stop() 上方加 1 行取舍注释（先停投递→把 q_ 内已入队帧串行执行完再 join；ESC 最多多等 ≤depth-1 帧，本机 GPU ~0.42 s/帧、<1 s；只加注释不改行为）
- examples/yolov8_demo/run_yolov8.cpp:3337-3340 — B：新增 enum class V3ArgParse { ok, help, usage_error }，parse_v3_args 由 bool 改三态（need_value 缺值/--engine 非法/--model 传路径/已删开关/未知参数 ⇒ usage_error；--help ⇒ help；其余 ⇒ ok）
- examples/yolov8_demo/run_yolov8.cpp:3407-3412、3427-3433 — B：未知参数由 LOG_WARN 忽略改为 LOG_ERROR + usage_error；main 用 switch 分发 help⇒return 0、usage_error⇒return 2、ok⇒继续（正常 0 / 真失败 1 不变）
- docs/开发手册/ai/neural_network/v3/demo.md:167 — A：CLI 断言改为 submitted=3 completed=3 + delivered/dropped 由 latest 与完成序决定（实测 delivered=2..3 / dropped=0..1）、不以计数为门、验收以「已交付帧校验和==台账基线」为准
- docs/开发手册/ai/neural_network/v3/demo.md:166 — A 同源补漏（lead 追加要求）：菜单 d 臂（双目无相机回退 3 帧）同一条 latest 流水线，原 `submitted=3 completed=3 delivered=3 dropped=0` 定值改为 `submitted=3 completed=3`；`delivered/dropped` 由 latest 语义与完成序决定（实测 `delivered=2..3 / dropped=0..1`），不以计数为门，验收以「已交付帧校验和 == 台账基线」为准（三帧校验和均 0x9427604722699381522）、plan_hash=041c8bda42cf7007
- docs/开发手册/ai/neural_network/v3/demo.md:80、91 — B 文档：删除开关段改「以退出码 2 拒绝」，新增「退出码」句（被删开关/非法参数⇒2；--help⇒0；正常 0、真失败 1 不变）
- docs/开发手册/ai/neural_network/v3/demo.md:111 — D：§3.1 菜单表下补「『[返回主菜单]』按显示位置编号（本菜单显示 10.），不是配置项；配置项恒为 1–9」
- docs/开发手册/ai/neural_network/v3/demo.md:226 — F：真实图片示例改为 examples/ai_cli/tools/res/datasets/4/images/img (121).jpg（person 0.755/vase 0.306/vase 0.278 实测），注明 datasets/123/images/img (57).jpg 实测候选为 0 不要用
- docs/开发手册/ai/neural_network/v3/demo.md — 行位移锚点同步：2666→2667、3273→3274、3260→3261、3313→3314、3336→3340、3410→3415
- docs/compose/plans/2026-11-18-t10-dx12-gpu-execplan.md:258 — A：§6 D1-v3 质量门断言改为非定值口径（latest 语义与完成序决定 delivered=2..3/dropped=0..1、不以计数为门、以校验和==台账为门；latest 策略不改，用户裁定）
- docs/开发手册/ai/neural_network/v3/postprocess.md:496 — 锚点 2666→2667（run_yolov8 位移，仅此 1 行，未新增第 9 条 MISMATCH）

## 关键决策
- latest 丢帧策略保持不动（用户裁定），只把文档断言从定值改为区间+校验和门
- parse_v3_args 的未知参数从 LOG_WARN 忽略改为 usage_error(2)：质量轮事实段把未知参数与已删开关同列为「落到同一 return 0」，且 demo.md 文档口径为「非法参数 ⇒ 2」
- 为压小锚点位移，E 用 1 行注释（而非多行），B 的枚举紧贴 parse_v3_args 之上
- 追加轮（lead 要求）：demo.md:166 菜单 d 臂按 A 项同一口径改写；全文扫描 dropped=0 / delivered=3 后确认其余命中不属同类——executor.md:191 是 tests 的 latest_i2/i3「偶发」描述、executor.md:193 是 ordered 策略的确定性用例、demo.md:165 是实时相机臂单次日志原文（非定值门）、demo.md:167 的「2 次 delivered=3 dropped=0」是区间内的实测实例，均按「只改这一类」不动

## 验证方式与结果
构建：build 定向 cmake --build build --config Release --target run_yolov8 ⇒ 0 error C/LNK（仅 onnx_proto.h/parser 既有 C4244 warning），产物 build/bin/Release/yolov8_demo/run_yolov8.exe。退出码实测（本轮）：--entry onnx / --threads 4 / --out x / --multitask / --model a/b.onnx / 未知参数 --bogus ⇒ 全部 EXIT=2 且 stderr 有 [V3] 报错；--help ⇒ EXIT=0 且打印用法；--v3 --model yolov8n-office --frames 1 ⇒ EXIT=0。台账：--v3 --model yolov8n-office --frames 3 复跑 4 次（其中 2 次全量捕获）⇒ plan_hash=041c8bda42cf7007、ir_hash=ae23ba85600eea4a、bitmap_version=00d2fec441a14819、budget=4；三帧校验和均 0x9427604722699381522、『帧校验和 vs 台账基线 一致=是』；[V3 stats] CPU 在途=3 submitted=3 completed=3 delivered=3 dropped=0 submit_rejected=0 显示循环=0 帧耗时 p50=3835~7075ms 样本=3；Session::stats plan_hash 同值。F 实测：--image "examples/ai_cli/tools/res/datasets/4/images/img (121).jpg" --frames 1 ⇒ 输入源 1320x1320 letterbox 640x640、候选数=3（person conf=0.755358 / vase 0.306301 / vase 0.277852）；--image "examples/ai_cli/tools/res/datasets/123/images/img (57).jpg" ⇒ 候选数=0。锚点：demo.md SCALE=53 OK=53 MISMATCH=0 VERDICT=PASS（追加修改后复跑仍 PASS，行数不变）；方案 SCALE=280 OK=280 MISMATCH=0 VERDICT=PASS；postprocess.md SCALE=172 MISMATCH=8（与基线逐条相同：registry.h×6 + src/AI/neural_network/CMakeLists.txt×2，属并行会话行位移，未新增第 9 条）。追加修改（demo.md:166）为纯文档、未重建。全文扫描（grep tool：docs/**/*.md 的 dropped=0 与 delivered=3）⇒ 仅剩 executor.md:191/193、demo.md:165/167 四处，均非本轮「delivered=3 dropped=0 定值」同类，未动。工作树：git status --porcelain 仍 67 改 + 42 未跟踪；git diff --stat 仅 run_yolov8.cpp / demo.md / postprocess.md（postprocess.md 仍 4 行）；方案文件为未跟踪新文件；未碰 rhi/runtime/thread_pool/v3 生产码/infer_rev.h/顶层 CMake/并行会话文件。

## 未完成项
- postprocess.md 余 8 条 MISMATCH 待并行会话提交后自愈（registry.h +9、src/AI/neural_network/CMakeLists.txt +4 行位移）
- 质量轮提到的 async_parallel_engine.md 1 行锚点灰区（并行会话文件）本轮未处理
- demo.md:165 实时相机臂的 delivered=9 dropped=0 为单次日志原文，按「只改这一类」保留；若后续要求该臂也给区间口径需另行裁定

## 遗留风险
- 未知参数改为 EXIT=2 属行为收窄：若外部脚本曾靠「未知参数被忽略」进入交互菜单，现会直接退 2（已确认仓库内文档/命令均只用受支持开关，故无已知影响）
- delivered/dropped 的 non-determinism 仍在（latest 语义本身），任何把该计数写成定值的文档都会间歇失真；本轮只改文档未改代码
- run_yolov8.cpp 行号整体 +4（2605 后 +1、3340 后 +3/+4、main +5），后续任务再按行号引用时需重新回核
- demo.md:165（实时相机臂）保留单次日志原文 delivered=9 dropped=0：属实况引用而非门断言，不属本轮「delivered=3 dropped=0 定值」同类

## 下一步建议
父会话可接受本轮 A–F 修复；质量轮复验重点：6 条退出码用例（2/2/2/2/2/0）、--v3 --frames 3 的 plan_hash=041c8bda42cf7007 与校验和 0x9427604722699381522、锚点三份结论（demo/方案 PASS，postprocess 仍 8 条）

---

# T10-d1-v3-ui-camera-修复轮

生成时间：2026-11-21T03:08:09.156Z
> 会话：s-9d0c736af4

## 本轮目标
第 2 次修复轮（收尾）：只修 3 项——①parse_v3_args 的 --frames/--conf 严格数值解析（整串消费 + 区间校验，非法 ⇒ EXIT=2）②demo.md:165 实时臂计数补「单次实况、非门」③方案 §6 / demo.md 的 json 帧校验和两臂实测归属取证并改写成明确标注臂名的两条；重跑锚点与 3 帧回归

## 变更文件
- examples/yolov8_demo/run_yolov8.cpp:3338-3411 --frames/--conf 合并为严格解析分支：拒绝前导空白/尾随垃圾/空串，strtol/strtod 全串消费；frames 1..1000000、conf 0..1；非法打印约定 LOG_ERROR 并返回 usage_error（EXIT=2）；合法路径数值含义不变（frames 直接取整数值，旧 max(1,atoi) 在 1..1000000 内等价）
- docs/开发手册/ai/neural_network/v3/demo.md:91 退出码口径补「数值非法（如 --frames abc、--conf 2；整串必须被消费、尾随垃圾/空串同样拒绝）」⇒ 2
- docs/开发手册/ai/neural_network/v3/demo.md:165 实时相机臂 [V3 stats] 原文后补「（单次实况读数，非门；门见下）」，数值未改
- docs/开发手册/ai/neural_network/v3/demo.md:89 main 锚点 3415→3431（严格解析新增 16 行导致位移）
- docs/开发手册/ai/neural_network/v3/demo.md:167 与 :376 写入 json 帧校验和两臂实测归属：demo 真权重入口 0x9584091927318484525（十进制写法）、tests 入口 0x850188d44681d62d（printf 十六进制）= 同一 uint64 9584091927318484525；两臂 plan_hash 均 041c8bda42cf7007
- docs/compose/plans/2026-11-18-t10-dx12-gpu-execplan.md:263-264 §6 测试目标 --entry json 标注 tests 入口 + 十六进制/十进制双写法，并新增「JSON 帧校验和两臂归属」条目（含两条取样命令与两臂 plan_hash）

## 关键决策
- --frames/--conf 采用「前导空白也拒绝」的严格口径，与「无前导/尾随垃圾」要求一致；--conf 接受 [0,1] 闭区间、--frames 接受 [1,1000000]
- tests 的 --entry json 臂实测装载 yolov8n-office-old 真实旧 JSON 权重（CheckpointIO 载旧 ONNX），不是合成权重 ⇒ 文档标签写「tests 入口」而非「合成权重入口」，并如实说明与 demo 臂同权重同输入
- json 两个校验和不是不同臂的不同值：0x9584091927318484525 是 demo 的 {:016x} 十进制输出、0x850188d44681d62d 是 tests printf %016llx 十六进制输出，同一 uint64；旧记值均未被实测推翻

## 验证方式与结果
构建：cmake --build build --config Release --target run_yolov8 成功，仅 onnx_proto.h 既有 C4244 警告，无 error C/error LNK，产物 11:04 重链接。退出码实测（run_yolov8.exe，逐条）：--frames abc=2（日志「取值非法: "abc"」）、--frames 0=2、--frames 3=0、--conf abc=2、--conf 1.5=2、--conf 0.25=0；附加严格性：--frames 3x=2、--frames " 3"=2、--frames ""=2、--conf 0.25x=2、--conf nan=2。回归（新二进制）：--v3 --model yolov8n-office --frames 3 ⇒ EXIT=0、plan_hash=041c8bda42cf7007、三帧校验和均 0x9427604722699381522、[V3 stats] CPU 在途=3 submitted=3 completed=3 delivered=3 dropped=0。json 两臂取证（新二进制/既有 tests exe）：demo `--v3 --model yolov8n-office-old --frames 1` ⇒ EXIT=0、plan_hash=041c8bda42cf7007、校验和=0x9584091927318484525；tests `test_v3_acceptance.exe --entry json` ⇒ EXIT=0、json_plan_hash_recorded plan_hash=041c8bda42cf7007、frame=0/1/2 校验和=0x850188d44681d62d；BigInteger 换算 0x850188d44681d62d = 9584091927318484525 ⇒ 两值为同一 uint64 的进制写法差异（tests 源码 :905-950 显示 json 臂装载真实旧 JSON/ONNX 权重，非合成权重）。锚点：check_anchors.ps1 demo.md SCALE=53 OK=53 MISMATCH=0 NOTFOUND=0 VERDICT=PASS（exit 0）；方案 SCALE=280 OK=280 MISMATCH=0 VERDICT=PASS（exit 0）。范围：窗口内（>=11:02）mtime 变化仅 run_yolov8.cpp / demo.md / 方案文件三处；git status 计数 109 前后不变（未新增文件），未产生候选 JSON 落盘。

## 未完成项
- 无（3 项均完成）；真实相机 ESC 统计块、DX12 实时路径、菜单 d 臂双目回退仍属上轮未实测项，本轮范围未涉及

## 遗留风险
- 行为收窄：--frames 0 旧语义 max(1,0)=1 现改为 EXIT=2；--conf 越界/非数值不再静默降级（仓库内无依赖，但与旧行为不同）
- demo 日志 `0x` 前缀 + 十进制输出的历史格式易被误读为十六进制，已在 demo.md:167/:376 与方案 §6 显式注明；未改日志格式本身（超出本轮范围）

## 下一步建议
父会话复核本检查点与三处文件 diff 后可提交；postprocess.md 余 8 条锚点仍待并行会话提交后自愈。
