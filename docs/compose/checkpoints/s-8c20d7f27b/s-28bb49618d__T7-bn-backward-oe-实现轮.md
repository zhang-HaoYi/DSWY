# T7-bn-backward-oe-实现轮

生成时间：2026-12-13T08:12:09.359Z
> 会话：s-28bb49618d

## 本轮目标
按 T7 诊断的第一热点（C1）把 BatchNormOperator::backward 从「按通道逐个重扫整张量 + (idx/spatial)%C 过滤」的 O(C·E) 改成单趟 O(E)，要求数学与逐元素算式一字不改、dbeta/dgamma 累加顺序不变（位级不变），并给同协议前后实测读数；顺带修掉 T6 质量轮结转的 3 处死注释/悬空引用。其余候选（C2-C6）一律不动。

## 变更文件
- src/AI/neural_network/operators/batch_norm_operator.cpp：backward 段 +37 行（改前 18 行 :351-368 → 改后 55 行 :351-405）。统计段与逐元素段各改成「样本 → 通道 → 空间」连续走位（base = (n*C+c)*spatial），去掉每元素两次整数除余与过滤；元素算式 gc * inv_std * (gp[s] - sum_g - hp[s] * sum_gx) 与 dbeta/dgamma 的累加表达式逐字保留。全文件 git diff 139/25 是他人既有脏项（T6 的 BN 前向重写等），本轮的改动只有 backward 这一段，可用 build\t7_bn\backward_before.txt 对照。
- include/AI/neural_network/v3/run/train_session.h：:6-9 由「把前向驱动换成显式两层的执行形态」改成「前向驱动只保留单一 driver 形态（调用线程整节点顺序执行，见下节）」，+1 行（195→196）。
- src/AI/neural_network/v3/run/train_session.cpp：:3-5 由「逐条差异只在『前向由谁在哪个线程上驱动』」改成「逐条差异只剩梯度缓冲每步清零；前向驱动只有单一 driver 形态，不存在两种驱动形态的线程差异」，+1 行（606→607）。
- include/AI/neural_network/v3/train/train_profile.h：:19 悬空引用「手册 §15」→「手册 executor.md §10.4（关闭态零开销检索口径）」，+1 行（182→183）。
- docs/开发手册/ai/neural_network/operators/batch_norm_operator.md：§4.3 处理流程第 2/3 步改为单趟口径；新增 §5.8「反向单趟重写（T7）」——病根/改法/位级不变量/边界假设/前后性能表/归因复算/位级证据/取证命令/同 idiom 其余位置表（含第三处与不修理由）。
- docs/开发手册/ai/neural_network/v3/train.md：新增 §13.11「CPU 热点修复：BN 反向 O(C·E) → O(E)（T7）」——热点来源与 k 反解、改法、T6 协议前后读数表（v3 三次/v1 一次/profile）、v1 逐算子反向旧值→新值表、阶段与算子归因表、归因复算、命令、回归与位级门、未修登记。
- build\t7_bn\（新证据目录）：backward_before.txt、build_anchors.log、profile_on_noarg.log、profile_off_noarg.log、ctest_anchor.log、ctest_v1_regression.log、v3cpu_3runs.log、v1cpu_1run.log、realnet_run.log、realnet\（CSV/stages/JSON/summary.md）、realnet_before\（T6 质量轮 CSV+log 的副本，用同一脚本重算改前口径）、aggregate_profile.py、realnet_aggregate.txt。

## 关键决策
- 位级不变量（dbeta/dgamma）：改前固定通道 c 的元素按全局 idx 递增顺序到达并累加；改后外层样本、次层通道、内层空间 ⇒ idx 分段连续推进，同一通道的元素仍按全局 idx 递增顺序到达，且每元素仍直接累加到该通道的累加链上（局部量 sg/sgx 承接上一段的值再写回 dbeta[c]/dgamma[c]；x64 上 fp32 无扩展精度 ⇒ 与逐步写回累加器等价）。因此每个通道内部的浮点求和顺序逐次相同 ⇒ 逐位不变。
- dx 无归约：每个下标恰写一次、只读 g/xhat/dbeta/dgamma 的广播值，遍历顺序不影响结果；元素算式保持 (gc * inv_std) * ((g - sum_g) - xhat * sum_gx) 的左结合原序，未预计算 scale（避免改舍入点）。
- 边界条件：张量连续布局 ⇒ g_4d.size() == N*C*spatial（2D 时 spatial=1、3D 已 unsqueeze 成 4D）；「每样本 C 段 × 每段 spatial 元素」恰好整轮覆盖 N 个样本，末尾不存在不整除余段。H/W 与 spatial 的取法与改前逐字相同，未引入新的溢出面（base 的最大值等于 size，用 size_t 无符号环绕风险与改前同阶）。
- 不改数学/语义：mean/var 来源、inv_per_chan 口径、纯累积不除 batch 数的纪律、running EMA、GPU 反向全部未动；未新增 float_control 段（不借机改 FMA 收缩模式），因此编译作用域与改前一致。
- 共享算子裁定的落实：v1 与 v3 都走同一 backward ⇒ 允许连带受益，但必须 v1 回归全绿 + 登记旧值→新值。本轮 v1 功能回归无新增红，v1 逐算子反向登记在 train.md §13.11（batch_norm 49965→1575 ms，conv2d 9679→9082 ms 只动 BN 的反证）。

## 验证方式与结果
构建：构建前 Get-Process msbuild,cl,link,cmake = 0（active build procs: 0）；用 build 工具带 --config Release 一次重建 15 目标（10 锚定 + bench_train_baseline + test_dag_trainer/test_yolov8_e2e/test_checkpoint/test_model_manager + 共享库），日志 build\\t7_bn\\build_anchors.log 922 行、0 处 error；时间序：batch_norm_operator.cpp 15:50:12 → batch_norm_operator.obj 15:50:50（12171371 B）→ mylib_ai_neural_network.lib 15:57:10 → 各 exe 15:51:20-15:57:34。位级门：test_v3_train_profile.exe 与 test_v3_train_profile_off.exe 均打印 outputs fnv1a64=13099571715898345582（train_loss=23.6758，forward_rows=60/backward_rows=60），与改前基线逐位相同（build\\t7_bn\\profile_on_noarg.log / profile_off_noarg.log）。锚定回归：ctest -R 正则 10/10 Passed（总 2.94 s，build\\t7_bn\\ctest_anchor.log）。v1 功能回归：ctest -R ^(test_dag_trainer|test_yolov8_e2e|test_checkpoint|test_model_manager)$ ⇒ test_checkpoint/test_yolov8_e2e/test_model_manager 全 Passed，test_dag_trainer 11 例中 10 过 1 红；红例只有 run_injects_assigner_only_when_explicit（断言 loss_y == loss_z，test_dag_trainer.cpp:806，分配器注入语义，与 BN 无关）。注意：题述的 3 例既有红里，tail_parameterless_op_updates_upstream_params 与 export_onnx_embeds_config_and_parent_edges 本次 **Passed**——该 exe 是从 12/12 13:56 的旧构建重编的，会连带吸收工作树里他人的未提交改动，故这 2 例「红转绿」不能归因于 C1（C1 只改 BN 反向，不可能影响参数化尾算子/ONNX 导出元数据断言）；**无新增红**。v3 CPU 三次（bench_train_baseline.exe v3cpu 3，T6 协议）：158.419 / 155.834 / 154.078 s，中位 155.834 s，极差 4.341 s（2.78%），ms/图 1237.65/1217.45/1203.74（中位 1217.45），loss 三次恒 36.2248（改前 36.2248 ⇒ 逐位相同）（build\\t7_bn\\v3cpu_3runs.log，进程 wall 469.177 s，exit 0）。v1 CPU 一次（v1cpu 1，v1 冻结 shuffle=true）：105.015 s、820.43 ms/图、loss=36.0795（改前中位 371.393 s / 2909.49 ms 图 / 36.0795 ⇒ 逐位相同）（build\\t7_bn\\v1cpu_1run.log，exit 0）。真网 profile 一次（test_v3_train_profile.exe --real-dataset build\\t7_bn\\realnet）：epoch_s=152.411、1190.71 ms/图、train_loss=36.2248（与改前逐位相同）、node_rows=9472、plan 37/37、nc=2；阶段 total 152251.744 ms：data 804.301(0.53%)、forward 51931.662(34.11%)、loss 1335.552(0.88%)、backward 98005.480(64.37%)、step 174.748(0.11%)；按注册表算子键：c2f 67313.516(46.66%)、detect_head 49297.603(34.17%)、conv2d 16904.470(11.72%)、batch_norm 4924.204(3.41%)、silu 2431.610、sppf 2051.829、concat 852.143、upsample 494.209；反向细分：backward c2f 41259.595(1024 行/均 40.293)、backward detect_head 37003.922(128/289.093)、backward batch_norm 1365.288(896/1.524)。改前口径用 T6 质量轮 CSV 副本 + 同一聚合脚本重算（build\\t7_bn\\realnet_before\\summary.md）：backward 阶段 365603.226(86.21%)、backward c2f 230199.789、backward detect_head 54053.298、backward batch_norm 49980.089(896/55.781)、batch_norm 算子键合计 53573.993、epoch 424.265 s。前后表：v3 中位 436.732→155.834 s（−280.898 s/−64.32%）；v3 ms/图 3414.16→1217.45（−64.3%）；v1 中位 371.393→105.015 s（−266.378/−71.72%）；profile epoch 424.265→152.411 s（−64.08%）；profile backward 阶段 86.21%→64.37%（−73.19%）；BN 反向独立节点 49980.089→1365.288 ms（−97.27%，均 55.781→1.524 ms）；BN 算子键合计 53573.993→4924.204（−90.81%）；backward c2f −82.08%、backward sppf 12306.463→1079.712（−91.23%）；train_loss 36.2248→36.2248。归因复算（我自己算）：BN 反向省下 = 独立节点 48.615 s + c2f 内部 188.940 s + sppf 内部 11.227 s = 248.782 s ≈ 249 s（与 T7 模型外推 251 s 差 1%），占改前 epoch 436.732 s 的 56.9%、占本次 v3 总降幅 280.898 s 的 88.5%；剩余 32.1 s = backward 非 BN 18.8 s（detect_head 17.05 + conv2d 1.57 等）+ forward 4.0 s + data 0.24 s + 9.04 s 两套测量语境差。v1 逐算子旧值→新值（v1 自带 [t4-attr]）：bwd_cpu_multi_sum 284500→40540 ms（−85.7%）、batch_norm 49965→1575（−96.85%）、c2f 212239→28044（−86.8%）、sppf 11638→745（−93.6%）、conv2d 9679→9082（−6.2%）、t4dh_branch_bwd 24248→8017（−66.9%）、silu/concat/upsample 噪声级。

## 未完成项
- 【T8 候选，按 lead 指示登记、本轮不修】batch_norm_operator.cpp 里同 idiom 的第 3 处：sync_cpu_backward_cache_from_gpu() 末尾重建 cached_xhat_ 的循环（改后行号约 :1318-1347，含 if ((idx / spatial) % C != c) continue;），同为 O(C·E)。不修理由：它只在 GPU 反向回退到 CPU 时走，不在当前 CPU 训练热路径（见 risks 的调用点举证），不属 T7 热点证据。
- 【后续候选，按 lead 指示只登记不改】另外两处是「O(E) 带整除取模」而非 C× 冗余：c2f_operator.cpp:427、conv_bn_silu_operator.cpp:215，以及 BN 训练态均值/方差两趟（batch_norm_operator.cpp 约 :258-267）；收益上限小于本轮的 C× 冗余。
- profile 只跑 1 次（T6 口径允许单次，且与 3 次基线交叉核对：关态三臂中位 155.834 s vs 开态 152.411 s，开态不慢于关态）；未给真网轮次波动区间。
- v1 只跑 1 次（题述允许降级）：无 v1 极差；v1 改前中位 371.393 s 是 T6 口径历史值，未在本窗口重跑改前 v1。
- 改前的 v3 三次读数未在本窗口重跑（用 T6 中位 436.732 s）；因此 v3 的 −64.32% 含窗口差（T6 质量轮已记录同窗口关态复跑快 2.9-4.3%），drift 不敏感的证据是 profile 的同脚本前后对比（backward 86.21%→64.37%、BN −97.27%）与 loss 逐位相同。
- detect_head 反向 −17.05 s（54053.298→37003.922）未拆分是否含 BN（该复合算子内部无 BN 探针），故未计入 248.782 s 的 BN 归因。
- test_dag_trainer 的 tail_parameterless_op_updates_upstream_params 与 export_onnx_embeds_config_and_parent_edges 本次由红转绿，未追查是哪条他人脏项修掉的（只确认不是 C1 造成的、且无新增红）。

## 遗留风险
- 第三处（sync 重建 cached_xhat_）确定不在 CPU 热路径：全仓 grep sync_cpu_backward_cache_from_gpu 后，生产侧唯一调用点是 src/AI/neural_network/training/dag_trainer.cpp:1901-1908，包在 if (use_gpu && op->supports_gpu()) 内（且注释写明是 gpu_multi 未命中的真回退点）；CPU 训练 use_gpu=false ⇒ 不进；v3 训练执行体（src/AI/neural_network/v3/run/train_session.cpp）无该调用。其余命中全是复合算子内部转调（c2f/sppf/detect_head 等的 GPU 路径）与 tests。
- 位级论证依赖「MSVC 未对新循环做重结合式向量化」：dbeta/dgamma 的求和链在局部变量上，若将来有人加 /fp:fast 或把该段包进 float_control(fast)，求和顺序可能被重排而破位级。文档 §5.8 已写清「不得预计算 scale、不得改 FMA/收缩模式」。
- 位级证据的强度分层：镜像 ON/OFF 指纹（13099571715898345582）只覆盖合成小网（conv2d + c2f，无 BN），它是链接级而非 BN 数值级证据；BN 的位级由真网 train_loss 36.2248 逐位相同 + v3 三次 loss 恒 36.2248 + v1 loss 恒 36.0795 承担。若将来有人拿「指纹相同」当 BN 位级证明，属误用。
- 本轮的 exe 链接时间 15:51:20-15:57:34 与静态库时间 15:57:10 有交错（MSBuild 多目标串行重建），但 bench exe 15:56:01 跑出 155.8 s（改前 436.7 s）已行为性证明新 BN 代码在测得的二进制里；profile exe 15:55:00 同样跑出 152 s。
- 新建/重建的 test_dag_trainer 等 exe 会连带吸收工作树里他人未提交的改动（582 条脏项），故「红转绿」2 例的归因不属本谱系；质量轮若要复核 3 例既有红，必须用同一份二进制。
- 跨窗口比较：v1 改前中位 371.393 s 与改后 105.015 s 相隔约 2 小时且本机窗口漂移 3-4%；v1 的 drift 不敏感证据是其自带 [t4-attr] 的算子级 −96.85%（BN）与 conv2d 只 −6.2%。

## 下一步建议
T7 收口交质量轮（独立复跑：重建 15 目标 + 10 锚定 + v1 4 目标 + v3 三次 / v1 一次 / 真网单次 + 用同一 aggregate_profile.py 复算 BN 归因），之后按候选表决定是否做 C2（v3 执行面按 v1 同配方初始化：CPUDispatch::init + 池 hw 而非 hw/2，预计 5-10%）与 C3（conv 反向 4 趟标量遍历，5-7%）。T8 的 GPU 回退路径同款清理（sync 重建 cached_xhat_ 的 O(C·E)）已登记。另外 T6 结转的 3 处死注释/悬空引用已在本轮修完。
