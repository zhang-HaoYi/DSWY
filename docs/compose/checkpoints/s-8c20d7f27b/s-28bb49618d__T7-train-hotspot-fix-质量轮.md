# T7-train-hotspot-fix-质量轮

生成时间：2026-12-13T09:25:26.088Z
> 会话：s-28bb49618d

## 本轮目标
只读独立验收 T7（C1 BN 反向单趟重写 + C2 池测量口径修正 + 残余候选闭环 + 文档/回归/禁区），所有读数自跑自算；结论只有通过/不通过 + 阻塞项。本轮未改任何源码/测试/CMake/手册，未派子代理，未 commit/add/checkout。

## 变更文件
- 未改仓库源码/测试/CMake/手册；仅在 build\t7_qa_evidence\ 新建取证目录：run_arm.ps1（自写 2 s 采样跑臂脚本）、agg_qa.py（自写 profile 聚合，不复用实现轮脚本代码）、exe_before.txt / exe_after.txt（重建前后 16 个 exe 的 mtime/size）、ctest_anchor.log、ctest_v1_regression.log、profile_on_noarg.log / profile_off_noarg.log、v3cpu_3runs.log/.samples.csv、v1cpu_1run.log/.samples.csv、realnet.log/.samples.csv/realnet\（profile 产物）、agg_qa.txt、test_plan_repro.log、test_bn_op_bnhash.log

## 关键决策
- A 代码正确性：通过。改后 backward（batch_norm_operator.cpp:351-405）与改前（git HEAD + build\t7_bn\backward_before.txt）逐元素算式相同：dbeta=Σg、dgamma=Σg·x̂、dx=gc*inv_std*(g-sum_g-x̂*sum_gx)；对固定通道 c，改前 idx 升序与改后 n 外层/c 次层/s 内层到达的 idx 序列完全一致（idx=(n*C+c)*spatial+s），累加顺序逐通道不变，dbeta/dgamma 位级不变；dx 每下标只写一次、无归约。边界：2D spatial=1、3D 已 unsqueeze、4D N>1、连续布局下 N*C*spatial==size 均成立（Tensor::dim 越界返回 0 由 spatial 分支防护）。只改循环结构：mean/var 来源、inv_per_chan、cached_xhat_/cached_inv_std_、gamma/beta add_grad_inplace、GPU 回退 ensure/sync 路径均未动（sync 末尾 O(C·E) 仍留 T8）。
- A 位级证据：结论成立（推导级，非严格字节级）。真网 profile train_loss=36.2248（本轮 179.422 s）、v1 loss=36.0795、v3 三次 loss 恒 36.2248、ON/OFF 指纹 13099571715898345582（train_loss=23.6758、rows 60/60）。MYLIB_BN_HASH=1 下 test_bn_op 打出 [bn-hash] 行（前向探针可用，仅覆盖前向；2D 输入打印为 [2,3,0,0] 属显示口径）。保留：loss 默认 6 位有效数字、指纹网不含 BN，故『逐位相同』的措辞强于所引证据。
- B 读数独立复核：v3 180.158/193.427/196.836 s，中位 193.427、极差 16.679 s（8.62%），ms/图中位 1511.15，loss 三次 36.2248；v1 96.2913 s/752.276 ms/图/loss 36.0795；真网 profile epoch 179.422 s、1401.74 ms/图、train_loss 36.2248、node_rows 9472。窗口：v3 跑时背景 other 均 1.77 核（峰 4.73），但三次运行 180→193→197 s 与背景三段 2.18→1.83→1.31 反相关 ⇒ 窗口内漂移不可归因到背景（疑热/频），绝对秒数跨窗口不可比；v1 窗口 other 均 0.14 核，更快（96.29 vs 实现轮 105.015），进一步证明两臂不同窗、且 v3（6.35 核）比 v1（1.46 核）对背景更敏感。v3 中位 1.24× 于 §13.11 干净 152.411 s、1.27× 于 155.834 s，量级与实现轮自登记的 1.23× 相符，但不得相减当收益。
- B 真网热点：阶段 data 808.378(0.45%)/forward 63186.056(35.25%)/loss 1442.761(0.80%)/backward 113638.665(63.39%)/step 184.944(0.10%)；算子键 c2f 50.11%、detect_head 30.43%、conv2d 12.52%、batch_norm 2.91%（反向 1366.208 ms）、sppf 1.74%、silu 1.49%；节点前三 n36 detect_head 30.43%、n06 c2f 10.21%、n10 c2f 9.68%；反向 c2f 48.22%/detect_head 34.14%/conv2d 13.63%/BN 1.24%。与实现轮第二波（c2f 47.74/det 33.02/conv 12.03/BN 2.96）比：c2f +2.37pp、det −2.59pp（>2pp，需指出）；排序与 80.5% 合计不变；det 反向绝对 37.502 s 与本轮/§13.11 干净窗 37.004 s 吻合，说明第二波 44.751 s 是被窗口抬高的那一侧。
- C 生产配方：成立。examples/model/main.cpp:35-38 无参 pool.init() ⇒ 核心=logical_thread_count（本机 32）、最大=2×=64、亲和性默认开（thread_pool.cpp:630-634、thread_pool.hpp:104-110）；池单例只 init 一次（thread_pool.cpp:600-603）；v1 DagBuilder→RuntimeScheduler::init（dag_builder.cpp:651→runtime_scheduler.cpp:61-74）在池已初始化时只复用、不改宽，并调 CPUDispatch::init()（:77）。bench/profile 现均改无参 init，实测日志 32/64 ⇒ 『原 16/32 是测量假象、真实收益 0』成立；−6.8% 的幅度本轮窗口无法独立复现（A 194.83 与 B2 181.51 皆实现轮同窗单次）。
- C CPUDispatch：生产代码唯一 init 调用点 runtime_scheduler.cpp:77（测试另有 test_gemm.cpp:31 / test_gemm_mt.cpp:110 / test_gemm_f16.cpp:120 / test_conv2d_half_cache.cpp:63，故 §13.12.2『全仓唯一调用点』措辞不准）；v3 训练（trainer.cpp/train_session.cpp 全文 0 命中、examples/model/train/train_v3.cpp 直调 Trainer::create）确实没有。B 臂 loss 36.747 vs 36.2248 是真实数值差而非噪声：v3 loss 在本轮 3 次+profile+历史多窗恒为 36.2248（6 位内确定），B 日志只多 CPUDispatch 段，AUTO→AVX-512 选路改了 gemm 求和顺序。撤回属实：trainer.cpp 现无 CPUDispatch、mtime 16:39:55；『净 0 行』因文件 untracked 无基线无法独立复算，只证无残留。
- C 待裁定项独立意见：本轮不采纳（维持撤回）。理由：①收益约 10%（181.51→163.32，且 B 窗背景更重，真实份额可能更大）但代价是全部 v3 loss 基线（36.2248→36.747）、三次 bench/profile 读数、ON/OFF 指纹（若 init 进 Trainer 则 13099571715898345582 必变）与 §13.11/§13.12/executor§10.4/batch_norm§5.8 的位级表述整体重登记；②当前绝对主体是 c2f+detect_head 80.5%，10% 不是决定性；③它与用户『训练效果对齐即可』不冲突，但违反 T7 质量门『loss 序列在登记容差内一致（理想位级）』，须改为登记容差并给 ≥3 epoch 曲线。干净 A/B 建议：两臂=池 32/64 下『无 init』vs『+CPUDispatch::init』，其余（seed/数据/batch/代码）全同；同窗交替 A,B,A,B,A,B 各 3 次（抵消漂移），背景 other<0.5 核、2 s 采样留档，记录 epoch_s/ms 图/loss（打印更多位）、[t4-attr] 与 profile 阶段/算子表；另跑 ≥3 epoch 看 loss 曲线是否仍正常下降。若采纳，init 放置点须 bench/profile/model 共用一处，避免测量与生产再次分叉。
- D 回归：10 锚定 ctest 10/10 Passed（2.78 s），16 个 exe 本轮 17:01:59-17:08:02 重建（size/mtime 见 exe_after.txt），test_v3_train_profile 与 _off 指纹均 13099571715898345582。v1：test_checkpoint/test_yolov8_e2e/test_model_manager 全绿；test_dag_trainer 11 例 10 过 1 红（仅 run_injects_assigner_only_when_explicit @:806，X=26.0384/Z=26.7288/Y=25.986）。另 2 例红转绿归因：T2 质量轮存档证明它们失败在 :621/:907 的 scoped_temp_dir.ok()==false（临时目录创建失败，环境性；当时把 TMP/TEMP 指到 build\tmp_probe 即 10/1），本轮 %TEMP% 可写（日志打印 mylib_test_dag_trainer_ckpt_3056_...）故通过；C1 只改 BN 反向、这两例用 dense/relu+CheckpointIO，结构上无关 ⇒ 非 C1 引入；亦非『他人脏项修掉』，是会话/临时目录环境差异。结论：C1 没有引入新红。
- D 禁区/台账：src/runtime 本轮零改动（窗口后无文件更新，现存脏项 mtime 12/06-12/10 属他人）；顶层 CMakeLists.txt mtime 11/28、cmake/ 早于本轮 ⇒ 本轮零改动；v1 冻结 numstat 精确为 dag_trainer.h 7/1、dag_trainer.cpp 29/22、loss/versioning/data 0；infer 台账 test_plan_repro 4/4、plan_hash=dc1972e3b1876bbb（与 acceptance.md §10 台账同值）；operators 目录 T7 窗内仅 batch_norm_operator.cpp 改动（15:50:12），detect_head/X6 未被顺手改。
- D 文档：train.md §13.11/§13.12 的新表与我的实测在排序、量级、BN 反向 1.37 s 上一致（跨窗口差异已在上文标注）；batch_norm_operator.md §4.3/§5.8 的位级说明与代码相符，但『病根两段都是 C×E 过滤』与代码不符（改前统计段本就是单趟 O(E)）；executor.md §10.4 生产/测量配方写清；三处注释修复（train_session.h:6-9、train_session.cpp:3-5、train_profile.h:19→executor.md §10.4）均已在位、无旧措辞残留。
- D 热点闭环：C1 有前后数字（BN 反向 49980→1366 ms；v1 49965→1320 ms），证据成立；C2 为测量修正、生产真实收益 0（源码级成立）；C3 移出（依据实测 conv 反向 15.4 s 上限，但 ≤2% 是折算估计）；C4 不动（1-1.5% 是估计，未标待验）；C5 判死（体积实测、时间依赖假设带宽，且手册 6 GB/10 GB/s ⇒ 0.6-0.75 s 而非所写 ≤0.1 s，算术错 6-7.5×，结论仍 <0.5%）；C6 留 T8（代码级理由充分）；X6 仍判死、未被改。

## 验证方式与结果
"构建前/每次跑前 Get-Process msbuild,cl,link,cmake 均 0（v3 窗口内另见 DeepSeek Harness 等 ~1.5 核背景，已登记）。重建：删除 16 个目标 exe 后 cmake --build build --config Release --target test_v3_trainer test_train_loss_bridge test_train_session test_train_plan test_onnx_roundtrip test_onnx_export_multitask test_op_parity_fusion test_trainer_onnx_export test_v3_train_profile test_v3_train_profile_off bench_train_baseline test_dag_trainer test_yolov8_e2e test_checkpoint test_model_manager test_bn_op ⇒ 全链接成功（库未重编，纯 relink）；exe 新 mtime 17:01:59-17:08:02。锚定：ctest --test-dir build -C Release -R \"^(test_v3_trainer|test_train_loss_bridge|test_train_session|test_train_plan|test_onnx_roundtrip|test_onnx_export_multitask|test_op_parity_fusion|test_trainer_onnx_export|test_v3_train_profile|test_v3_train_profile_off)$\" --output-on-failure ⇒ 10/10 Passed 2.78 s。指纹：两 profile exe 直跑 ⇒ outputs fnv1a64=13099571715898345582。v1：ctest -R ^(test_dag_trainer|test_yolov8_e2e|test_checkpoint|test_model_manager)$ ⇒ 3/4 Passed；dag 11 tests ran / 10 passed / 1 failed（run_injects...）。bench：自写 run_arm.ps1 起进程并 2 s 采样 ⇒ v3cpu 3（32/64 池日志）180.158/193.427/196.836 s、loss 36.2248×3；v1cpu 1 ⇒ 96.2913 s、loss 36.0795、[t4-attr] batch_norm=1320 ms/conv2d=8923。profile：test_v3_train_profile --real-dataset build\\t7_qa_evidence\\realnet ⇒ epoch 179.422 s、train_loss 36.2248、9472 行；自写 agg_qa.py 聚合出上表。其余：test_plan_repro 4/4（dc1972e3b1876bbb）；test_bn_op 6/6（MYLIB_BN_HASH=1 打出 [bn-hash]）。"

## 未完成项
- v3 三次读数只覆盖本轮一个（受污染且内部漂移 8.6%）窗口；无法在不改测试源码的前提下复跑 A 臂（16/32）做同窗 A/B，故 C2 的 −6.8% 幅度未独立复现。
- CPUDispatch 单变量 A/B（无 init vs +init，各 3 次交替、干净窗、≥3 epoch 曲线）未做（需改代码，属下一轮/裁定后）。
- BN 反向的严格字节级证据仍缺：现有 loss 6 位打印与不含 BN 的指纹只能支撑『推导级+6 位内一致』；建议给 backward 加 env 门控哈希（dx/dgamma/dbeta）或独立对拍程序。
- GPU/DX12 本轮未做（按要求声明不测）。

## 遗留风险
- 窗口内 180→197 s 的漂移与背景负载反相关，疑热/频率；任何跨窗口绝对秒数比较（含 155.834/152.411/436.732）都不可相减，只能看算子级/同窗成对数字。
- C5 的 ≤0.1 s/epoch 是算错的（6 GB ÷ 8-10 GB/s = 0.6-0.75 s），虽不影响『不修』结论，但若被后续引用会低估该项；C3/C4 的收益量级也是外推，未标待验。
- 手册把 BN 反向『改前两段都是 C×E 过滤』写错（统计段改前已是单趟 O(E)），以及『CPUDispatch 全仓唯一调用点』忽略 4 个测试调用点；均为表述级错误，不影响结论。
- v1 回归字面『全绿』仍未达（run_injects 既有红，且 T2 质量轮已判基线既有、非本谱系）；若上级不豁免则该门需另开 v1 修复轮。
- 若将来采纳 CPUDispatch，v3 loss 基线/指纹/手册位级表述必须整体重登记，否则位级门自相矛盾。

## 下一步建议
"T7 可收口（通过，0 阻塞）。建议：(1) 修正 train.md §13.12.5 的 C5 算术（0.6-0.75 s，<0.5%）与 C3/C4/C5 的待验标签；(2) 修正 batch_norm_operator.md §4.3/§5.8、train.md §13.11 与代码注释里『改前两段都是 C×E』的表述（统计段改前为单趟 O(E)）；(3) 把 §13.12.2『全仓唯一调用点』改成『生产代码唯一』；(4) 把 §13.11/§13.12 的『loss 逐位相同』改成『6 位有效数字一致 + 求和序推导位级不变』，或补 BN 反向哈希探针。T8 带走：CPUDispatch 裁定（干净交替 A/B、3 次、≥3 epoch 曲线、决定 init 放置点与整体重登记范围）、GPU 回退路径 sync 重建 cached_xhat_ 的 O(C·E) 清理、c2f/detect_head 内部探针。"
