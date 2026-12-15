# T10-d1-v3-ui-camera-修复审查轮

生成时间：2026-11-21T03:01:51.593Z
> 会话：s-9d0c736af4

## 本轮目标
只读复核修复轮 A–F 六项 + lead 追加的 demo.md:166 是否真正闭环：定值门是否清干净、parse_v3_args 三态退出码实测、线程池注释、菜单编号说明、V3GpuPipe::stop() 只增注释、真实图片示例、锚点四份、回归台账、改动范围与语义抽查

## 变更文件
- （无）本轮严格只读：未改任何源码/文档/CMake；git status 计数前后均为 109 条，工作区未新增文件；仅产生本检查点

## 关键决策
- 判定闭环：10 项全部 PASS，无 FAIL
- E 项取证方式改口径：V3GpuPipe 相对 HEAD 为整类新增，git diff 无法隔离「只增注释」，改用 loop() 行为 + 修复前质量轮观察 + 锚点行号算术三重印证
- postprocess.md 的 8 条确认为并行会话行位移（HEAD 上成立），非修复轮引入

## 验证方式与结果
结论=闭环（10 项全 PASS），全部实测取证。A：grep docs/**/*.md 的 dropped=/delivered= 全量 66 行逐条核，定值门已消——demo.md:166「submitted=3 completed=3 + delivered=2..3/dropped=0..1 + 不以计数为门 + 已交付帧校验和==台账基线」、:167 同口径（含「2 次 3/0、1 次 2/1」）；方案 :258 同口径；余下命中 execumtor.md:191（latest_i2/i3「偶发」+TOTAL 不是门）/193（ordered 确定性用例）/demo.md:165（单次实时日志原文）三类均非 demo 计数门，扫描后无第二处。B：run_yolov8.cpp:3338/3340 三态 enum+parse，main:3428-3432 switch 分发 help⇒0/usage_error⇒2/ok⇒继续；实测 --entry onnx=2、--threads 4=2、--out x=2、--multitask=2、--model a/b.onnx=2、--bogus=2、--help=0、--v3 --frames 1=0；--engine v1=0 且 0 条 [V3]、正常打印主菜单（未被误判 usage_error）。C：:1774「32 主 + 64 副」，docs 全文无「32 副」；plan G7:41/demo.md:117/日志同口径；default_core_threads()=logical_thread_count()（本机 32）⇒ 注释准确。D：demo.md:111 有编号说明，实跑菜单打印 1..9 + 「10. [返回主菜单]」逐字吻合。E：:2604 取舍注释 + loop():2621-2622 仅在 q_ 空时退出 ⇒ 注释属实；行为与质量轮（修复前）观察「不丢队列、最多多等 2 帧」一致；该类相对 HEAD 为新增（HEAD 无 V3GpuPipe），故无法用 diff 隔离，改用行为+行号算术（2416 与 2667 之间各锚点恰 +1，即只多出 :2604 一行）佐证。F：示例路径存在（409846 B），实跑候选数=3 且 person 0.755358 / vase 0.306301 / vase 0.277852 与文档 0.755/0.306/0.278 完全一致；对照 img (57).jpg 实跑候选数=0（文档已注明不要用）。锚点：demo.md SCALE=53 OK=53 PASS、方案 280/280 PASS、acceptance.md 19/19 PASS、postprocess.md 172/164 MISMATCH=8 且恰为 registry.h×6（:204/208/210/200/205/203，md:90-95）+ src/AI/neural_network/CMakeLists.txt×2（:235，md:5/md:439），与质量轮归属逐条相同，无第 9 条；用 HEAD 复算：registry.h +9 插入@+100、src CMakeLists +4 插入@+211，HEAD:204=`std::string key;`、HEAD:235=`NAME ai_neural_network_v3_processors` ⇒ 两者均为并行会话行位移。回归：--v3 --frames 3 三次 EXIT=0、plan_hash=041c8bda42cf7007、三帧均 0x9427604722699381522、一致=是 ×3、在途=3（三次 delivered 均 3/0）；--frames 1 同校验和 submitted=1 completed=1；json 入口=json + plan_hash=041c8bda42cf7007 + 0x9584091927318484525；--engine v1 0 条 [V3]；跑前跑后 %TEMP%/工作区无新 JSON（build 内两份 candidates JSON mtime 为 11-17 与 10:17，非本轮产生），startup_count.txt/log_manager.txt 为 gitignore 的既有引擎副作用且未被我这几轮改写（仍 425/10:52:19）。范围：修复窗口 10:48-10:54 内 mtime 变化仅 run_yolov8.cpp(10:50:33)/postprocess.md(10:51:04)/方案(10:51:04)/demo.md(10:54:26)；postprocess diff 两 hunk 中仅第 2 个为修复轮的 1 行锚点 2666→2667（第 1 个为实现轮的 T11/T12 段）；registry.h/src CMakeLists/examples CMakeLists/顶层 CMake/infer_rev.h/thread_pool.hpp/v3 executor/rhi 的 mtime 全为 11-02..11-20 旧值，未被本轮触碰；--frames/--conf 语义与 HEAD 逐字相同（tmp=std::max(1,atoi)/atof）。语义抽查 11 处（demo.md:80/91/111/166/167/226、cpp:1774/2604/3337/3407/3427）全部与实现/实测对上。

## 未完成项
- postprocess.md 余 8 条 MISMATCH 待并行会话提交后自愈（registry.h +9、src/AI/neural_network/CMakeLists.txt +4）
- async_parallel_engine.md 的 1 行锚点（:213-214→:290）是「实现轮」改并行会话文件的灰区，修复轮未再动，仍待该会话提交前复核
- test_v3_acceptance 五臂本轮未复跑（只审其落盘/锚点/文档口径）；方案 §6 记的 --entry json 帧校验和 0x850188d44681d62d 与 demo JSON 入口 0x9584091927318484525 不同值，未核实成因
- 真实相机 ESC 退出统计块、GPU 实时显示路径、无 DX12 机器 skip(77)、菜单 d 臂双目回退（需交互菜单驱动）本轮未实测

## 遗留风险
- delivered/dropped 区间下界 2 仅来自历史实测（今日 3 次全部 delivered=3/dropped=0）；门是校验和，不影响结论，但「2..3」不是理论证明
- --frames/--conf 非数值静默降级（1 / 0.0）可让错误命令行以 EXIT=0 跑出「成功」假象（--conf abc 实测候选数=8000）
- 未知参数改 EXIT=2 属行为收窄，外部脚本若曾依赖忽略未知参数会中断（仓库内无此依赖）

## 下一步建议
父会话可直接闭环 D1-v3：A–F（含 lead 追加的 :166）均已实测通过，10 项复核全 PASS。建议把两条非阻塞改进登记为后续项：①--frames/--conf 数值不做严格解析（abc⇒1、abc⇒0.0、EXIT=0），与 demo.md:91「非法参数⇒2」口径有缝隙，可加 strtol/strtod 全串校验后报 usage_error；②demo.md:165 实时相机臂的 delivered=9 dropped=0 逆可加「单次实况、非门」一句以防后人当门。postprocess 8 条维持「并行会话提交后自愈」结论。

---

# T10-d1-v3-ui-camera-修复审查轮

生成时间：2026-11-21T03:15:21.155Z
> 会话：s-9d0c736af4

## 本轮目标
第 2 次修复审查（收尾）：只读复核第 2 次修复轮 3 项——①parse_v3_args 的 --frames/--conf 严格数值解析（代码安全 + 逐条退出码 + 合法语义）②demo.md:165 补注「单次实况读数，非门」与 :166/:167 口径、全文定值门扫描 ③json 帧校验和两臂归属（独立验算 0x850188d44681d62d==9584091927318484525 并实跑两臂打印值）；另核回归、锚点、范围、语义抽查

## 变更文件
- （本轮严格只读）未修改任何源码/文档/CMake；仅用 build 定向 target run_yolov8 重建取证（build 产物 + POST_BUILD 把 examples/yolov8_demo/res/models 复制到 build/bin/Release/yolov8_demo/res，配置 JSON 被同字节覆盖，SHA256 89987E7040D42CE6 与源一致）；git status 仍 67 改 + 42 未跟踪 = 109，未新增/删除任何工作树文件；仅产生本检查点

## 关键决策
- 结论=闭环：7 项全 PASS，3 项修复均经实测成立
- 前导空白判定只拒绝 space/tab/CR/LF（0x20/0x09/0x0D/0x0A），VT(0x0B)/FF(0x0C) 会被 strtol 跳过而整串消费成功 ⇒ 属非阻塞灰区（值仍过区间校验，且 demo.md:91 只承诺「整串必须被消费」，未承诺拒绝全部空白），不据此判 FAIL，但代码注释 :3391「无前导空白」比实现强
- errno 未检查在 frames 上安全（LONG_MAX/LONG_MIN 均越界被拒）；strtod 上溢被 d<=1 拒，下溢 1e-400 静默成 0.0 被接受（非阻塞灰区）
- json 两臂归属成立：0x850188d44681d62d == 9584091927318484525（uint64），demo 打印 0x9584091927318484525（十进制数字串+历史 0x 前缀）、tests 打印 0x850188d44681d62d（printf %016llx），文档已按臂名分列并明说同一 uint64，非「不同臂不同值」

## 验证方式与结果
【1 严格数值解析 PASS】代码审查 run_yolov8.cpp:3388-3411：先拒空串与 4 类前导空白，strtol/strtod 后以 end==v+strlen(v) 判整串消费，frames 再验 1..1000000、conf 再验 [0,1]；n 先范围校验后 static_cast<int>（无溢出 UB）；end 总被 set；need_value 的 ++i 与 args 只读 ⇒ 无悬垂；<cstdlib>/<cstring> 已包含。实测（新构建 exe，逐条 EXIT）：--frames abc=2、0=2、-1=2、3x=2、" 3"=2、99999999999999999999=2、1000001=2、3.5=2、"3 "=2、空串=2、1000000(--help 短路)=0；--conf abc=2、-0.1=2、1.5=2、nan=2、inf=2、0.25x=2、1.0001=2、1(--help)=0；每个非法用例均打印 [V3] --frames/--conf 取值非法。兼容实测：裸 --frames 3/+3、--conf 0.25/0/+0.25 均 EXIT=0（进菜单后 0 退出）；--v3 --frames 3 ⇒ 3 帧 submitted=3、--v3 --frames 1 ⇒ submitted=1、--v3 --conf 0.25 ⇒ 3 帧且 det-only 行打印 conf>0.25、台账一致=是；--engine v1 ⇒ EXIT=0 且 0 条 [V3]（未被误判 usage_error）；--help=0。附加灰区：--frames "\v3"/"\f3"=0（被接受，0x0B/0x0C）、--conf 1e-400=0（下溢成 0.0）、--conf 0x1p-1=0（=0.5）；全角空格/真 tab/真 CRLF/0x10/尾随 tab 均=2。
【2 demo.md:165 补注 PASS】:165 原文数值未改（submitted=12 completed=9 delivered=9 dropped=0 submit_rejected=528 显示循环=540 p50=5801.53ms），句末已加「（单次实况读数，非门；门见下）」；:166 与 :167 均写 submitted=3 completed=3 + delivered=2..3/dropped=0..1 + 不以计数为门 + 校验和==台账基线，口径一致。grep docs/**/*.md 的 delivered|dropped 共 66 行逐条核：仅 :165 为单次读数（已注非门）、:166/:167 为区间+校验和门，余为 executor.md:191/193、async_parallel_engine.md:353/459、postprocess/runtime 等非 demo 门，无「以计数为门」定值写法。
【3 json 校验和归属 PASS】独立验算：[uint64]::Parse('850188d44681d62d',HexNumber)=9584091927318484525，与十进制逐位相等，且 0x{0:x16} 回写 0x850188d44681d62d（手算高 32 位 2231470292×2^32 + 1182914093 = 9584091927318484525 亦一致）。实跑两条命令：demo `--v3 --model yolov8n-office-old --frames 1` ⇒ EXIT=0、入口=json（operators=37 connections=42 operator_fusion=false）、plan_hash=041c8bda42cf7007、日志「校验和=0x9584091927318484525」；tests `test_v3_acceptance.exe --entry json` ⇒ EXIT=0、plan_hash=041c8bda42cf7007、frame=0/1/2 校验和均=0x850188d44681d62d、ALL PASSED failures=0。demo.md:167/:376 与方案 :263-264 均按臂名分列并明说二者是同一 uint64 的十进制/十六进制两种写法（「不是不同臂的不同值」），非 FAIL 情形。
【4 回归 PASS】--v3 --model yolov8n-office --frames 3 共 4 次（含重建后 3 次）：EXIT=0、plan_hash=041c8bda42cf7007、ir_hash=ae23ba85600eea4a、bitmap_version=00d2fec441a14819、[V3 stats] CPU 在途=3 submitted=3 completed=3、已交付帧校验和均=0x9427604722699381522 且「一致=是」×全部；4 次 delivered=2 dropped=1（区间 2..3/0..1 内；仅交付帧打印校验和，故 2 行）。--v3 --model yolov8n-office-old --frames 1 ⇒ 入口 json + 校验和 0x9584091927318484525 + plan_hash 同值。落盘扫描：工作区近 45 分钟无新增 JSON（唯一 mtime 变化是 POST_BUILD 复制的 res/models/yolov8n-office-old_config.json，SHA 与源相同、非运行期落盘）；%TEMP% 无新 JSON（仅 10:52 的 EIDE 索引，早于本轮）；运行期只写 build/bin/.../log/*.log（既有日志行为）。
【5 锚点 PASS】check_anchors.ps1：demo.md SCALE=53 OK=53 MISMATCH=0 NOTFOUND=0 EMPTY=0 VERDICT=PASS（exit 0）；方案 SCALE=280 OK=280 MISMATCH=0 PASS（exit 0）；postprocess.md SCALE=172 OK=164 MISMATCH=8 VERDICT=FAIL，恰为既有 8 条（registry.h :204/:208/:210/:200/:205/:203 对应 md:90-95 共 6 条 + src/AI/neural_network/CMakeLists.txt:235 对应 md:5/md:439 共 2 条），无第 9 条。独立复核位移：当前 registry.h 200-210 与 HEAD 191-201 逐行同文（+9 纯插入），当前 src CMakeLists :235 对应 HEAD :231（+4 纯插入，HEAD:236=NAME ai_neural_network_v3_processors 在窗口内）；两文件 mtime 均 2026-11-20 21:47，早于本轮（11-21 11:02）⇒ 非本轮引入、非本轮可修。
【6 范围 PASS】git status --porcelain：67 改 + 42 未跟踪 = 109（与修复轮前后一致，无新增文件）；>11:02 的本轮 mtime 仅 3 个：examples/yolov8_demo/run_yolov8.cpp 11:02:58、docs/开发手册/.../demo.md 11:06:59、docs/compose/plans/2026-11-18-t10-dx12-gpu-execplan.md 11:07:04；rhi/runtime/thread_pool、v3 生产码（registry.h 等 11-20 21:47）、infer_rev.h（11-02 20:15，实际在 include/AI/neural_network/inference/）、顶层 CMakeLists.txt（11-15）均未动；解析代码无副作用（合法 --frames 仍进 3 帧在途流水线，submitted=3）。
【7 语义抽查 PASS】run_yolov8.cpp 3340 parse_v3_args / 3431 main / 3388-3411 数值块 与 demo.md:89（锚点 3340/3431）、:91（退出码 2 口径）、:165（补注）、:167（两臂归属）、:376（tests 十六进制+decimal 真值说明）、方案 §6 :263-264（tests 入口标注 + 两臂归属条目）逐句人读一致；:91 举例 `--conf 2` 与代码（>1 拒）一致。

## 未完成项
- postprocess.md 余 8 条 MISMATCH 待 registry.h(+9)/src/AI/neural_network/CMakeLists.txt(+4) 的改动提交后自愈（本轮不得触碰该两文件）
- 真实相机实时臂 b)（delivered=9 单次读数）与 GPU 实时/DX12 路径本轮未复跑（非 3 项范围；demo.md:165 为历史单次读数，已注非门）
- test_v3_acceptance 其余四臂（onnx/multitask/dx12/dx12 fp16）本轮只复跑 json 臂

## 遗留风险
- --frames 0 旧语义 max(1,0)=1 现改为 EXIT=2（行为收窄，检查点已登记；仓库内命令/文档无依赖）
- demo 日志仍用「0x + 十进制数字串」历史格式（0x9584091927318484525 不是合法 64 位十六进制字面量）；文档已注明，但直接读原始日志仍可能误读
- 严格解析存在非阻塞灰区：VT/FF 前导空白被接受；--conf 1e-400 静默成 0.0；--conf 0x1p-1 被接受为 0.5（均经区间校验，不产生未定义行为）
- delivered/dropped 仍非确定：本轮 3 次 --frames 3 全为 delivered=2/dropped=1；日志只在交付时打印校验和，文档「三帧校验和均/同基线」是合成输入逐帧相同的确定性推论，而非逐帧打印事实（门仍是「已交付帧校验和==台账基线」，仍成立）
- postprocess.md 8 条属 registry.h(+9)/src CMakeLists(+4) 行位移（mtime 早于本轮），在那些改动提交前无法收敛；本轮未新增 MISMATCH

## 下一步建议
父会话可据此闭环 D1-v3（7 项全 PASS，3 项修复实测成立）；建议把两条非阻塞改进登记后续项：①解析首字符判定可用 std::isspace(static_cast<unsigned char>(v[0])) 或收紧 :3391 注释，覆盖 VT/FF；②若要求「数值非法一律 2」，可对 strtod 下溢（ERANGE 且结果 0）与 0x 十六进制浮点做显式取舍。postprocess 8 条维持「目标文件提交后自愈」。
