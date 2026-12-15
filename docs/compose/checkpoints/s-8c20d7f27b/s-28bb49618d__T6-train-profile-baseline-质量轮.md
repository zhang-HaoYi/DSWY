# T6-train-profile-baseline-质量轮

生成时间：2026-12-13T07:33:09.729Z
> 会话：s-28bb49618d

## 本轮目标
只读独立验收 T6（pool 删除 + 位级/零开销 + 真网热点表 + v1 DX12 臂 + 回归禁区），所有数字自跑自算，不复用实现轮读数；总判定：通过，0 阻塞项，4 条非阻塞问题。

## 变更文件
- build\t6_qa_evidence\ctest_anchor.log（我自己重建后 ctest 10 锚定）
- build\t6_qa_evidence\profile_on_noarg.log / profile_off_noarg.log（两 exe 无参指纹）
- build\t6_qa_evidence\scan_strings.ps1 / strings_scan.log（自写 strings 等价扫描）
- build\t6_qa_evidence\realnet\{v3_train_profile.csv,v3_train_profile_stages.csv,v3_train_profile.json}（我自己跑的真网产物）
- build\t6_qa_evidence\realnet_run.log（真网运行日志，含 node-map）
- build\t6_qa_evidence\aggregate_qa.ps1 / realnet_aggregate.txt / realnet_deviation.txt（自写聚合与偏差）
- build\t6_qa_evidence\dx12\v1dx12_run{1,2,3}.log / v1cpu_run1.log（我自跑的 3 次 DX12 + 1 次 CPU）
- build\t6_qa_evidence\ctest_plan_repro.log / ctest_bench.log / bench_copies.log（计划台账 + bench）

## 关键决策
- A1 通过：TrainExecMode|exec_mode|train_exec_mode 在 include/、src/、tests/、examples/ 命中 0；V3TR1010 在代码命中 0，仅 docs 两处（executor.md:425、train.md:370-372）作为「已删除且不复用」的删除登记，未复用。
- A2 通过：train_session.h/cpp 原文无 pool 分支、forward_pool、池前置检查、train_exec_mode_name、mode_/mode()/set_mode()；<algorithm>/<thread>/<utility> 仍有 find/fill/max、hardware_concurrency、move 的真实使用，无死 include；src 已不 include runtime/thread_pool.hpp，该头在其余 50 处仍有真实使用者。遗留死注释 2 处（非阻塞，见 issues）：train_session.h:8「显式两层的执行形态」、train_session.cpp:4「前向由谁在哪个线程上驱动」。
- A3 通过（有基线限制）：当前实测行数 train_session.h 195 / .cpp 606 / train_profile.h 182 / trainer.h 330 / test_train_session.cpp 509 / bench 781 / test_v3_train_profile.cpp 735；include+src 生产结构净减 -113 行（-20/-85/-5/-3），无替代形态；这些 v3 文件全为 untracked（无 git 基线），「改前」侧只能取实现轮检查点数字，故 -113 为算术一致而非可 VCS 复算（限制已登记）。v1 冻结路径 git numstat 独立复核仍为 dag_trainer.h 7/1、dag_trainer.cpp 29/22，loss/versioning/data 0 命中。
- A4 通过：剩余 4 个用例（driver_forward_matches_runner 位级 memcmp=0、backward_grads_match_runner 参数/值梯度位级=0、error_codes_deterministic 覆盖 V3TR1009/1013/1011/1012/1014 与二次反向拒绝、rejects_infer_variant V3TR1006）；被删的 2 例（pool_unavailable_code、pool_forward_and_backward_parity）对应已删形态，未带走唯一断言，不是为过关减断言。
- A5 通过：executor.md §10.4 与 train.md §11.1 均已改为 driver 唯一形态并写明 X4 数据理由（pool 单轮 >9 分钟 vs driver 7.3 分钟/轮）与结构理由（池任务内 intraop 判单线程，两形态互斥）；train.md §5.2 的「两种前向驱动」是仍存在的 TrainRunner ForwardMode::sequential/parallel（不属删除范围），非残留。
- A6 通过：bench_train_baseline v3pool 臂与 usage 文本已删（grep 0 命中），probe/v1cpu/v1dx12/v3cpu/copies/selfprod 保留且我实测 probe/copies/v1cpu/v1dx12/无参均 exit 0。
- B7 通过：自建两 exe 无参运行均打印 outputs fnv1a64=13099571715898345582（train_loss=23.6758，forward_rows=60/backward_rows=60），与改前基线逐位相同；ON 侧确证活跃（写出 nodes=120 stages=5 三件产物，且镜像 obj 命中 5/5 schema 串），排除「两侧都关」假绿。
- B8 通过：自写 ASCII+UTF-16 可打印串扫描，生产 train_profile.obj（5812B）与关态 test_v3_train_profile_off.exe 对 5 个训练 schema 串（v3-train-profile/1、v3_train_profile.csv、v3_train_profile_stages.csv、v3_train_profile.json、[v3-train-profile] nodes=）全 0 命中；灵敏度：同库 trainer.obj 的 V3TR1027 命中 2、镜像开态 obj 5/5、开态 exe 1-3 次。
- C9 通过：我自己重跑 test_v3_train_profile.exe --real-dataset build\t6_qa_evidence\realnet，exit 0，plan forward_nodes=37 backward_order=37 nc=2 reg_max=16 img=640；默认无参仍只跑合成小网（ctest 0.19s，直跑 0.39s 含启动）。
- C10 通过（与实现轮偏差已算并指出，见 verification）：五阶段占比 data 0.25%/forward 13.19%/loss 0.31%/backward 86.21%/step 0.04%；节点前三 n36(detect_head) 16.10%、n10(c2f) 9.82%、n06(c2f) 9.26%；算子键口径 c2f 62.29%、detect_head 16.10%、batch_norm 12.89%；forward/backward 节点合计 12.99%/87.01%；concurrency/tasks 全 1（9472 行 distinct=[1]）。与实现轮相比：绝对 ms 因整轮快 2.92% 而同向小 2-3%（小阶段 loss/step/silu/concat/upsample 相对偏差 9-14%，绝对 0.07-0.28s），各类占比偏差 <=0.38pp、前三排序完全一致，未发现口径或排序分歧。
- C11 通过：节点行 9472 = 128 样本 x 37 前向 x 2（前向 4736 + 反向 4736）；37 个不同节点各出现 128 次；阶段 calls data/forward/loss/backward=128、step=32（batch=4），step samples=128；JSON 与 CSV 行数/阶段值一致（JSON nodes=9472 stages=5，schema v3-train-profile/1）。
- C12 通过：我真网开态墙钟 424.265 s（3314.57 ms/图）vs 关态基线中位 436.732 s ⇒ -2.855%（阶段合计 424.102 s，epoch 内含 0.16 s 收尾）；开态不慢于关态即无 profile 开销可测；但该窗口整机偏快（实现轮自己的关态 v3cpu 复跑 418.097 s = -4.3%，我这次 -2.9%），故只能判「无可测开销」，不能宣称精确相减。
- C13 通过：真网模式是 argv 触发的独立函数 run_real_dataset（在 #if MYLIB_V3_PROFILE 内），默认路径完全不经该分支；生产代码 0 处 realnet 串、mtime 11:51/14:23 早于用例改动 14:38；默认断言内容（字段表/行数/阶段一致性/JSON/有层无层位级）仍在，且默认指纹与改前基线相同可反证默认路径未变（untracked 文件无 git 基线，不能做逐字 diff，已登记为限制）。
- D14 通过：bench v1dx12 分支 force_register_all -> 复用或 initialize(directx12)，失败打印 last_error 并 return false 不降级报数，另有 ctx.backend()==directx12 硬校验；测量前/后各一行 [dx12-evidence] 六项；两臂 operator_fusion 恒 false、autocast 恒 false，唯一差异 = 计算设备，已打印 note。
- D15 通过：我自跑 3 次（每次独立进程）均带设备真建日志；s/epoch 51.1164/52.127/50.9311（中位 51.1164，极差 1.1959 s=2.34%）、ms/图 399.347/407.242/397.9（中位 399.347）、loss 三次恒 36.3156；对 v1 CPU 中位 371.393 s 为 7.266 倍（对本次 CPU 372.415 s 为 7.286 倍）。
- D16 通过：实现轮 7.16x，我 7.27x，方向（DX12 快）与量级（7 倍级）一致，远超 2 倍可分辨门；三次证据行齐全（pre/post 各 1、backend=DirectX12 4 处、DX12_Context 初始化成功 1 处、caps=adapter=NVIDIA GeForce RTX 5060 Laptop GPU）。
- D17 通过：v1cpu 1 次 372.415 s/2909.49 ms 图/loss=36.0795，loss 与历史三次逐位相同，墙钟落在 367.399-372.415 历史带内（对中位 +0.27%）；该日志 0 处 dx12-evidence/DX12_Context/DirectX12 命中。
- E18 通过：构建前 msbuild/cl/link/cmake=0；build 工具带 --config Release 重建 11 目标；ctest 锚定 10/10 Passed（3.98s），exe mtime 15:09:31-15:13:57 全部晚于源码（最晚 14:49:59）与本次构建起点。
- E19 通过：顶层 CMakeLists.txt（33/2）mtime 2026-11-28、cmake/ 无改动、include/runtime 与 src/runtime/device 脏项 mtime 2026-12-06/10 ⇒ 均为他人既有脏项非本轮；src/AI/neural_network/CMakeLists.txt 本轮为 37/0 纯追加；test_plan_repro 重建后 Passed 0.35s ⇒ 推理 plan_hash 台账未漂移。
- E21 通过：改动代码文件的注释无 **（唯一命中是 char** argv 代码）、无反引号、无围栏、无 emoji；新 test_ 用 debug::test 且注册 CTest（test_v3_train_profile/_off + bench_train_baseline）。

## 验证方式与结果
构建：先 Get-Process msbuild,cl,link,cmake=0；cmake --build build --config Release --target test_v3_trainer test_train_loss_bridge test_train_session test_train_plan test_onnx_roundtrip test_onnx_export_multitask test_op_parity_fusion test_trainer_onnx_export test_v3_train_profile test_v3_train_profile_off bench_train_baseline ⇒ 全成功（仅既有 C4530/C4240/C4244/LNK4075）；exe mtime/size：test_v3_trainer 15:09:31/4070912、test_train_loss_bridge 15:09:57/3071488、test_train_session 15:10:23/2917888、test_train_plan 15:10:47/2911744、test_onnx_roundtrip 15:11:13/3301888、test_onnx_export_multitask 15:11:40/3356160、test_op_parity_fusion 15:12:07/3495424、test_trainer_onnx_export 15:12:35/3396096、test_v3_train_profile 15:13:00/3464704、test_v3_train_profile_off 15:13:26/2998784、bench 15:13:57/4027904。ctest 锚定 10/10：onnx_roundtrip 0.18s、train_plan 0.14s、op_parity_fusion 0.34s、onnx_export_multitask 0.28s、train_session 0.11s、train_loss_bridge 0.31s、v3_trainer 2.06s、trainer_onnx_export 0.14s、v3_train_profile 0.19s、v3_train_profile_off 0.19s。指纹：ON 与 OFF 均 13099571715898345582（=改前基线，train_loss=23.6758）。零开销：生产 train_profile.obj 5 串全 0、OFF exe 全 0，灵敏度 trainer.obj V3TR1027=2、镜像 ON obj 5/5。真网（自跑）：epoch 424.265 s、3314.57 ms/图、train_loss=36.2248、node_rows=9472、stage_total=424101.712 ms；阶段 data 1045.879(0.25%)/forward 55943.798(13.19%)/loss 1327.123(0.31%)/backward 365603.226(86.21%)/step 181.686(0.04%)，calls 128/128/128/128/32；节点 forward 53982.066(12.99%)、backward 361656.870(87.01%)；前三节点 n36 66928.015(16.10%)、n10 40812.964(9.82%)、n06 38494.992(9.26%)；算子键 c2f 258894.560(62.29%)、detect_head 66928.015(16.10%)、batch_norm 53573.993(12.89%)、conv2d 19070.683(4.59%)、sppf 13343.591(3.21%)、silu 2466.621(0.59%)、concat 872.458(0.21%)、upsample 489.016(0.12%)；反向算子 c2f 230199.789(63.65% of bwd)；grad_bytes 前向 0/反向全非零合计 9646899200。与实现轮偏差：stage_total -2.92%、forward -2.29%、backward -2.95%、n36 -4.56%、n10 -1.77%、n06 -2.89%、c2f -2.25%、bn -2.93%、loss -14.39%(1550→1327ms)、step -14.02%、silu -10.13%、concat -9.58%、upsample -12.36%（占比偏差均 <=0.38pp，排序一致）。DX12（自跑 3 次）：51.1164/52.127/50.9311 s，中位 51.1164、极差 1.1959 s(2.34%)；ms/图 399.347/407.242/397.9；loss 恒 36.3156；每份日志 pre/post 证据各 1 行、backend=DirectX12 4 处、DX12_Context 成功 1 处、caps=adapter="NVIDIA GeForce RTX 5060 Laptop GPU"；倍数 371.393/51.1164=7.266。v1cpu（自跑 1 次）：372.415 s、2909.49 ms/图、loss 36.0795（与历史逐位相同）、0 处 DX12 证据。list_agents 深度恒 1，本会话未派子代理。

## 未完成项
- 真网只跑 1 次（profile 采样有开销，按实现轮同口径单次 + 与 3 次基线交叉核验）， 未提供轮次波动区间
- A3 的「改前」行数侧无法用 VCS 独立复算：v3 训练相关文件全部 untracked，只能以当前实测行数 + 缺失代码不存在 + 实现轮检查点数字做算术一致核验
- 未跑 test_dag_trainer（不在 10 锚定清单；该 exe 为旧构建，重建成本高且不属本谱系），故未复核那 3 例既有基线红是否新增
- 未重建 examples/model（train_v3.cpp 改后 model.exe mtime 14:29:40 晚于源码 14:24:26，仅以 mtime 证明它已被实现轮编译过）

## 遗留风险
- 真网/三臂读数绑定本机本窗口：本窗口整机比 T6 基线窗口快约 3-4%（我 424.3 s vs 基线 436.7 s；实现轮关态 v3cpu 复跑 418.1 s），T7 跨轮比较必须同窗口或同轮 A/B
- 镜像开态 target 的 7 TU 需与生产库同步重建，否则 on/off 指纹比对会静默假绿（本轮已由「镜像 obj 命中 5/5 schema 串 + ON 产物 nodes=120」双向证明 ON 侧真实生效）
- bench v1dx12 在无 DX12 的机器上会打 [dx12-evidence][fail] 且不出读数（设计如此），CTest 无参跑法不覆盖该分支
- 训练节点行 op_key 列实际写的是计划节点名（不是注册表算子键），按算子类型聚合必须依赖 run.log 的 node-map 行；字段名与文档语义不一致（实现轮已登记，schema 冻结未改）

## 下一步建议
T6 收口（判定通过，0 阻塞）；非阻塞问题转 T7 或收尾修复轮：①补掉两处指代已删两形态的死注释 train_session.h:8 与 train_session.cpp:4；②修正 train_profile.h:19 的「手册 §15」悬空引用（应为 executor.md §10.4）；③决定 op_key 列语义（写算子键或改文档为节点名），当前按节点名 + node-map 聚合；④补真网 profile 第 2/3 次或登记单次口径限制。T7 排序输入采用本检查点表格：反向 c2f 230.2 s（占反向 63.65%/占全部节点 55.38%）> detect_head 66.9 s（16.10%，反向 54.1 s/均 422 ms）> batch_norm 反向 50.0 s（13.82%）。
