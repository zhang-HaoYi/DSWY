# T7-pool-recipe-recheck-实现轮

生成时间：2026-12-13T08:57:24.251Z
> 会话：s-28bb49618d

## 本轮目标
T7 第二波：C1 落地后重新取证真网热点（新阶段表 + 节点前三 + 算子键占比），查清交付程序（examples/model）到底是哪套池/调度配方并做 C2 的 A/B 分离，再对残余候选 C3/C4/C5/C6 逐项给出修或不修的证据结论；全程不改读数协议、不动 runtime 池语义，保住 v3 loss 36.2248 与 ON/OFF 指纹。

## 变更文件
- tests/ai/neural_network/v3/bench_train_baseline.cpp:251-261 —— ensure_pool() 由 hw/2 测量配方（16/32）改为无参 pool.init()（生产配方 32/64，逐字照 examples/model/main.cpp:35-38），注释同步说明生产配方 vs 测量配方；旧 12 行 → 新 11 行
- tests/ai/neural_network/v3/test_v3_train_profile.cpp:379-387 —— 同一处 ensure_pool() 改为无参 pool.init()；旧 11 行 → 新 9 行
- src/AI/neural_network/v3/train/trainer.cpp —— 曾按 C2 在 Trainer::init 前置 CPUDispatch::instance().init()（+1 include，+13 行）；实测真网 train_loss 由 36.2248 变 36.747 后**整段撤回**，最终该文件与改前一致（净 0 行）
- docs/开发手册/ai/neural_network/v3/train.md —— 新增 §13.12「C1 后的重新取证与 C2 池/调度配方结论」（新热点表、生产配方取证、A/B 表、采用理由、C3-C6 逐项闭环、窗口污染登记）；915 → 992 行（+77）
- docs/开发手册/ai/neural_network/v3/executor.md —— §10.4 新增「执行面配方：生产口径 vs 测量口径」小节（池宽度/CPUDispatch/池实例三项对照 + 跨轮比较纪律）；+12 行
- build\t7_c2\（新证据目录，不覆盖 t7_bn / t7_diag）：agg_t7c2.py、run_arm.ps1、A/B/B2/v1 四组日志与 2 s 采样 CSV、两次真网 profile 产物（realnet 旧配方 / realnet_b2 采用配方）、两份聚合报告、ctest 日志、ON/OFF 指纹日志、SUMMARY.md

## 关键决策
- ①新热点排序（C1 后，生产池口径 32/64、epoch 187.808 s、loss 36.2248）：阶段 backward 64.74% / forward 33.57% / loss 0.95% / data 0.63% / step 0.11%；算子键 c2f 47.74%（85.042 s）、detect_head 33.02%（58.819 s）、conv2d 12.03%、batch_norm 2.96%（反向只剩 1.4998 s）、sppf 1.68%、silu 1.68%；节点前三 n36 detect_head 33.02%、n06 c2f 9.96%、n10 c2f 9.15%；c2f+detect_head = 80.76% ≥ 50% ⇒ 必须判 C5/C6。
- 生产配方结论：池 = examples/model/main.cpp:35-38 无参 pool.init() ⇒ 核心 = runtime::device::logical_thread_count()（thread_pool.hpp:29-40、107-110；本机 32）、最大 = 2×核心 = 64（thread_pool.cpp:630-634）、亲和性默认开；进程内只有一个池且只 init 一次（thread_pool.cpp:600-603），v1 的 dag_builder.cpp:651 → runtime_scheduler.cpp:61-74 只复用不改宽度 ⇒ **bench 的 v3 16/32 是测量假象**。CPUDispatch::init 全仓唯一调用点 runtime_scheduler.cpp:77 ⇒ v1 有、**生产 v3 没有**（v3 训练不经 RuntimeScheduler）——这是唯一真实的生产配方差异。
- C2 收益与是否采用：A 现状 16/32 无 dispatch = 194.83 s / 1522.11 ms 图 / loss 36.2248；B2 只对齐池 32/64 = 181.51 s / 1418.02 / 36.2248；B 池+dispatch = 163.32 s / 1275.96 / **36.747**；v1 同窗口 126.50 s / 988.32 / 36.0795。⇒ 采用 B2（池 32/64、不初始化 CPUDispatch）：位数不变、与生产池口径一致；B2 的 −6.8% 只是把测量口径改对（生产本来就是 32/64），**C2 对生产速度的真实收益为 0**；B 的 −10% 与 loss 改变捆绑（同池下唯一差异就是 CPUDispatch ⇒ AVX-512 实现选路改了数值路径），作待裁定项登记，不采纳。
- ③ 逐项：C5（c2f 反向深拷贝链 + sanitize）不修——c2f 反向 grad_bytes 1.966 GB/128 图（15.4 MB/图），深拷贝最多 2-3 倍 ⇒ ≤6 GB/epoch ⇒ ≤0.1 s（<0.1%）；C6（detect_head 反向并行粒度）不修、留 T8——6 链池并行已是反向唯一并行入口，链内 intraop 撞 gemm.cpp:308-316 防过载/死锁设计，且 reg 末层 M=64、cls 末层 M=2、中间 16-64 让 gemm_mt 宽度只有十几路，与现有 6 路同量级，改动还会同时改掉 v1 唯一的反向并行来源；C3（conv 反向四趟）移出 T7——实测独立 conv2d 反向 15.408 s（膨胀窗口，折算 ≈12.5 s），第一波模型 62-104 s 高估 3-8 倍 ⇒ 上限 ≤2%，另更正「conv2d 1.566 s」是 C1 的下滑量而非剩余成本；C4（v3 会话层拷贝）不动（1-1.5%），与 T8 GPU 边界搬运一并评估。

## 验证方式与结果
构建：构建前 build procs = 0；全程用 build 工具带 --config Release，分 7 次提交（15 目标）——期间 4 次被**另一会话在同一 build 目录的并发构建**打断（LNK1104 无法打开 mylib_network.lib / mylib_rhi_dx12|opengl|vulkan.lib / mylib_id.lib，以及 link.exe -1），逐目标重试后全部成功；test_yolov8_e2e.exe 曾因并发构建失败被删除，已重建（16:56:05）。撤回 CPUDispatch 后重建 9 个锚定目标（16:50:43-16:54:20），bench_train_baseline 16:40:48、test_v3_train_profile 16:41:20。位级门：test_v3_train_profile.exe 与 _off.exe 均打印 outputs fnv1a64=13099571715898345582（= 基线，train_loss=23.6758，forward_rows=60/backward_rows=60），build\t7_c2\profile_on_noarg.log / profile_off_noarg.log。锚定回归：ctest -R 上述 10 目标 ⇒ 10/10 Passed（build\t7_c2\ctest_anchor.log）。v1 功能回归：test_checkpoint / test_yolov8_e2e / test_model_manager 全 Passed；test_dag_trainer 11 例 10 过 1 红，红例仅 run_injects_assigner_only_when_explicit（既有红，未修），无新增红（build\t7_c2\ctest_v1_regression.log，75% = 既有基线）。读数（真网协议未改；每臂 1 次，均带 2 s 采样）：A 194.83 s/1522.11/loss 36.2248（其他进程 3.64 核）、B2 181.51 s/1418.02/36.2248（2.81 核）、B 163.32 s/1275.96/36.747（4.01 核）、v1cpu 126.50 s/988.32/36.0795（3.54 核）。两次真网 profile：旧配方 257.159 s（epoch）与生产池口径 187.808 s，两次占比构成一致（c2f 46.54/47.74%、detect_head 34.39/33.02%），且都与 §13.11 干净窗口的 46.66/34.17% 吻合 ⇒ 排序稳定；绝对值因窗口背景负载（其他会话构建+测试，2.8-4.0 核）比干净基线 152.411 s 膨胀约 1.23 倍，已在手册登记。新阶段表与算子键表见 build\t7_c2\realnet_b2_aggregate.txt 与 SUMMARY.md，脚本 agg_t7c2.py 为自写（node-map 取自 run.log 的 [realnet][node-map] 行）。

## 未完成项
- CPUDispatch 补进 v3 生产路径这件事尚未定论：实测它把 v3 真网 train_loss 从 36.2248 改成 36.747（同池 32/64 下唯一差异），因此不是位级等价改动。要不要采纳、采纳后 v3 的 loss 基线/质量门怎么重登记，需要 lead 裁定（本轮按纪律撤回）。
- A/B 每个臂只有 1 次读数（题述允许），且窗口被其他会话占用（其他进程 2.8-4.0 核），没有极差/中位数；三组分离（仅池宽 / 仅 CPUDispatch / 两者）里「仅 CPUDispatch」没有单独成臂——B 臂是「池+dispatch」的合体，dispatch 单独份额是按 B2→B 的相邻窗口差分推的。
- 环境受限项：未能运行 examples/model 交付程序本身来直接打印生产池日志行（该目标当前未构建在 build/ 里，且构建期与另一会话争用严重）；生产配方结论是源码取证（main.cpp:35-38 + thread_pool.cpp + thread_pool.hpp）而非运行时打印，CPUDispatch 缺失同样是源码取证（唯一 init 调用点 + v3 路径无 RuntimeScheduler）。
- test_dag_trainer 的 run_injects_assigner_only_when_explicit 仍为红（既有基线，本轮不得修）；未追查其是否与工作树他人脏项相关。

## 遗留风险
- 同机其他 DSH 会话正在同一 build/ 目录并发构建与跑测试：本轮 4 次 build 因文件锁失败（LNK1104 / link -1），其中一次删掉了 test_yolov8_e2e.exe；这既污染读数（背景 2.8-4.0 核、墙钟膨胀约 1.23 倍），也有把别人目标改坏的风险。后续轮次建议先确认没有并发构建再开跑，或由 lead 串行化。
- 本轮的绝对秒数（194.83/181.51/163.32/126.50/187.808）都来自污染窗口，只能做窗口内成对比较；任何跨轮数字（例如与 §13.11 的 155.834 s 干净中位比）都不可直接相减。
- 若将来有人采纳 CPUDispatch，v3 的 train_loss 基线（36.2248）、三次 bench 读数、以及手册里所有以 36.2248 为位级证据的表述都要整体重跑/重登记，否则位级门会自相矛盾。
- 本轮只改了 bench/profile 的测量口径，生产代码零改动 ⇒ 不会带来生产速度收益；若有人把本轮当"性能优化"引用，属误读（C2 的真实内容是测量假象的纠正 + 一条尚未裁定的生产配方差异）。
- c2f/detect_head 仍占 80.76%，其内部成本（卷积 gemm、BN 前向、silu）在 v3 执行体里仍无探针，后续任何针对它们的改动都还缺内部拆分证据。

## 下一步建议
T8 该带走的东西：(1) CPUDispatch 待裁定项——把 v1 有/v3 无这条执行面配方差异当成正式决策点（要么采纳并整体重跑 v3 loss 基线到 36.747 路径，要么长期登记为设计差异），它同时会影响 GPU 一期的 gemm 内核选路；(2) C6（detect_head 反向并行粒度，det 反向 44.75 s = backward 38.18%）与 C5（c2f 深拷贝，上限 <0.1%）均已判死/挂账，理由见 train.md §13.12.5，若 T8 做 GPU 反向边界搬运需重新评估「主线程串行 vs 池链并行」的取舍；(3) 反向剩余的绝对主体是 c2f 44.49% + detect_head 38.18%，要再往下走必须先给复合算子内部（conv gemm / BN 前向 / silu / 拆分拷贝）加探针，否则只能靠外推；(4) 读数纪律：任何新读数都必须标注池宽度与 CPUDispatch 状态，且必须在无并发构建/测试的窗口中成对取得（本轮已用 run_arm.ps1 + 2 s 采样证明窗口污染可达 1.23 倍）。
