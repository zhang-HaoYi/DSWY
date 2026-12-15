# T6-bn-loop-fix-质量轮

生成时间：2026-11-22T08:10:30.497Z
> 会话：s-988d25d5b8

## 本轮目标
只读独立验收 T6 BN 归一化循环重写：逐行算术等价、FMA 作用域、位级证据强度、性能/回归复算、改动面与残留风险。

## 变更文件
- （无文件改动，只读复核）src/AI/neural_network/operators/batch_norm_operator.cpp 全文+diff：归一化算式仍为 xh=(x-mc)*inv_std; xhat=xh; y=gc*xh+bc，无 scale/shift 预计算；cached_inv_std_[c] 逐通道写；training_ 两趟均值/方差归约与 running EMA 逐字未动；was_3d/2D spatial/per_chan 语义未变；每下标恰写一次。
- FMA 作用域：#pragma float_control(push)(precise,on) 在文件作用域、只包住文件级 static bn_normalize_affine_loop 定义，pop 在 namespace 之前；MS 文档确认 VS2022+ precise,on 关闭收缩且 push/pop 含收缩状态，14.51 工具链有效；函数内/命名空间内才报 C4177。
- 位级：重新解析归档 hash_before/hash_after（脚本化对比，未改日志），并现场用当前 exe 重跑 160 hash 档。
- old/t6_bn_logs 与 old/t6_c2f_logs 只读；未构建。

## 关键决策
- 判定 PASS（代码无必修项）：算术等价、FMA 作用域、位级（逐行相等强于多重集）、性能、回归、plan_hash 均成立。
- 报告/检查点必须更正证据叙述：删除或改写“307/2115 行序不确定”与“同一改后二进制连跑两次”，改用“640/160 各 2115 行逐行 0 差异（含现场重跑）”；并注明 160_det 是中间态构建。
- 旧性能绝对值（2499.887 含探针；T5 2257.860/2309.5）标注跨窗比较，主打 ~9× 比值与同窗 c2f 构成。

## 验证方式与结果
位级：640/160 各 2115 条 [bn-hash]，改前/改后排序多重集 0 差异；进一步复算为逐行 0 差异（含 in=[N,C,H,W]），360 个不同哈希/2115 行；现场重跑当前 exe（160，MYLIB_BN_HASH=1）得 2115 行、与归档 hash_after/160 逐行 0 差异；未设 env 现场重跑 0 行（静态 false，不遍历）。注意：归档 160_det 与 160 亦逐行 0 差异，报告“连跑两次差 307/2115 行”在归档中不可复现，且 160_det 时间戳 15:48 早于源码定稿 15:51:46（中间态构建）⇒ 排序多重集论证被更强证据取代，而非证据变弱。探针只哈希 y，未哈希 cached_xhat_，无下游/最终输出哈希。性能：perf/run1、run2 stdout 0 条 [bn-hash]、stderr 0 字节（无探针污染）；复算 p50 V3-manual 276.224/274.262、V3-ONNX 288.696/285.413、V1 298.589/293.306 ms；旧 2499.887/2471.082/2388.543（含 c2f 探针）与干净参考 2257.860/2183.320/2444.295（t5_stats_logs/r2；T5 四跑均值 2309.5，跨窗）一致；typeperf 60 样 run1 0.23/5.92/29.76%、run2 0.48/5.67/25.43%。c2f：1930.621→136.368 ms，BN 1771.729→17.746（91.77%→13.01%，单次 49.215→0.493 ms，0.054→2.5966 GB/s），conv 5.96%→56.96%，与 re-parse 一致。回归：现场重跑 5 target 全 exit 0（rows=14/cases=87、rows=9/cases=15、executor 1/1、intra 5/5、plan_repro 4/4；plan_hash=dc1972e3b1876bbb、[budget] b3=29c779969ff5ae16 b7=7d67000794d12a52）；plan_hash 缺省 5952f002b21f1ab6+1d023c569bc19417、budget4 bb0067336ec62d80+00d2fec441a14819 与改前日志逐字同。改动面：git status 122 行=开工 120+1M+1??；15:40 后仅 batch_norm_operator.cpp 被改（SHA256 DEC1BE18…D81D2BF0 与报告一致；HEAD 为 AA2CFC3A…B490F1，报告“开工 35C9B509”实为加探针后的基线）；c2f_operator.cpp 15:23 未动；但 analyze_bn.py import 在 old/t6_c2f_logs 生成 __pycache__（15:59，原日志未改）。

## 未完成项
- REPORT.md §1 与检查点“关键决策”按上文更正；补记 160_det 为中间态构建。
- 归档“改前源码”（HEAD+探针）或补丁与构建日志（C4177 为 0）；否则改前 hash 基线只能靠哈希值追溯。
- hash 探针清理计划：T6 收口后删除，或退到编译期诊断宏；至少登记 TODO/责任项。
- 下游/最终输出数据哈希（或哈希 xhat）以闭环“BN 输出同⇒下游同”，当前仅有推理链论证。
- 开发手册 operators/batch_norm_operator.md 待同步（实现轮已登记）；删除 old/t6_c2f_logs/__pycache__。

## 遗留风险
- FMA 防护依赖 MSVC VS2022+（旧版 float_control 不影响收缩）；当前 /fp:precise 默认已 fp_contract(off)，防护属冗余保险，且仅 _MSC_VER 分支（GCC/Clang 无）。
- 位级证据只哈希 y；xhat（反向缓存）与最终输出未直接哈希；360 个不同值/2115 行存在重复，逐行相等已基本消除掩盖风险但仍非形式闭环。
- 训练态归一化/归约未做位级基线（范围外，已如实登记）。
- 旧性能绝对值跨窗/带探针，不可作为受控 A/B；只能引用比值与同窗 c2f 构成。
- /GL 使 obj 为 IL，无法反汇编自证 FMA 关闭；无构建日志归档，C4177=0 仅口头声明（文件作用域写法本身合规）。
- 探针留在生产算子：env 门控零开销已验证，但长期保留需清理计划。

## 下一步建议
父会话按上述 4 条文档/证据项修正后可收口 T6；如需加固，在 push/pop 内补 #pragma fp_contract(off) 并在注释注明“VS2022+ 才关闭收缩”。
