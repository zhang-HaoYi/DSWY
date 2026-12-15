# T1-train-session-质量轮

生成时间：2026-12-12T02:49:30.634Z
> 会话：s-8c20d7f27b

## 本轮目标
T1 质量轮：通过（无阻塞问题）。独立复核 TrainSession 实现轮产出，不采信实现者自述；逐条自查位级门、错误码、禁区零 diff、手册一致性与口径修正合理性，全部自跑取证。/n结论：实现轮 6 项质量门全部真实成立；仅 3 项非阻塞建议（头注错误码措辞、手册目录/页首索引未同步 §11、dPred 欠尺寸静默补零）与 1 项跨轮告知（tests CMakeLists 116 删除行属基线并行改动，非本轮）。

## 变更文件
- 读 tests/ai/neural_network/v3/test_train_session.cpp 全文 606 行：对拍基准为 v3train::TrainRunner(tpA, ForwardMode::sequential)（:366/:399/:455，显式枚举，非同一对象）；TrainSession 用独立编译的 tpB/trnD/trnP（:357-358/:390-391/:445-447）；init_weights 为确定性纯函数（:166-180）且两计划 plan_hash 结构相同；均喂同一 make_input()/make_inputs()（:374/:404/:458）。
- 核对断言完整性：forward_diff/bit_diff 逐 float memcmp 且长度不等即判非零（:256-274）；grad_bits_diff 遍历 param_grad_snapshot 全项（:276-285）；value_grad_diff 比对全 map + size（:287-300）；实测打印 outputs=2、params=6，非空容器（exe 输出）。
- 读 include/AI/neural_network/v3/run/train_session.h（194 行）与 src/AI/neural_network/v3/run/train_session.cpp（649 行）全文：driver 按 nodes[0,forward_node_count) 顺序整节点 forward + 每节点 core::intraop_subtask_scope(intraop_hint_threads())（cpp:308-328）；pool 用 runtime::get_pool() 且未 init/未新建（cpp:331-337），池任务内 intraop_subtask_scope(0)（cpp:351-365）；反向严格按 plan.backward_order（cpp:516-611）且每节点外层 intraop 作用域（cpp:564-593）。
- 块内核结构性禁用：全文件无 Executor/block/chunk/run_* 引用（grep 0 命中），只调 operators[i]->forward/forward_multi（cpp:292）；头注（h:31-37）与源注（cpp:6-8）写明 cached_input_/cached_col_ 依赖理由；conv2d_operator.cpp:545-548 证实 CPU backward 硬依赖两缓存（另 :1136 附近 GPU 前向缓存形状）。
- 梯度槽同源：cpp:89-129 与 train_runner.cpp:83-122 逐字段同构（grad_buffers 校验、arena offset、动态槽），未自造第二套语义。
- throw 取证：三个新文件 grep '\bthrow\b' 0 命中；错误码常量 h:77-84 与代码实际字符串一致（V3TR1006/1007/1009/1010/1011/1012/1013/1014），全部走 mylib::result。
- 就绪/成环检测：构造期 producer_of + 入度种子 + 后继表 + Kahn 预检（cpp:159-211）；driver 逐节点 indeg==0 校验（cpp:311-317）；pool 就绪集整层派发、空集且未跑完报 V3TR1012（cpp:338-388）——真实调度，非顺序伪装。
- 口径修正事实核验：train_plan.cpp:79 forward_node_count=nodes.size()（此时=推断计划节点数），:189 之后才 :189-200 追加 loss 节点但不追加 operators ⇒ operators.size()==forward_node_count < nodes.size()，故等长校验必错；train_runner.cpp:66-69 既有代码同样是 operators<forward_node_count。判定修正是必要且正确。
- 禁区核对：git status --porcelain 559 条=基线 556+3；相对 baseline-git-status.txt 集合差恰为 3 个 ??（train_session.h/.cpp、test_train_session.cpp），BASE-NOW=0；6 条白名单内条目均命中（3 ?? + 3 M）。train_runner.h/.cpp git diff 为空。executor.cpp/h mtime 仍 2026/11/21 22:06、2026/11/22 18:25；runtime/thread_pool.* mtime 2026/11/4；顶层 CMakeLists.txt mtime 2026/11/28；cmake/ 无条目；runtime 脏条目均属 runtime/device 且基线已含。
- CMake 核对：src/AI/neural_network/CMakeLists.txt diff 11/0（含 T5/T2 既有追加，T1 为 AI_NN_V3_TRAIN_SOURCES 末尾 4 行）；tests/ai/neural_network/CMakeLists.txt 328/116——逐行比对 113 条非空删除行全部在同 diff 内重新加回（0 条缺失，属基线已有块重排 + 其他任务新增 test_v3_profile_layer/test_pose_e2e/bench_cpu_operator_microbench/test_vis_per_sample_dump），T1 目标块在文件末尾（3260 行处，与 test_train_plan 配方一致）；train.md 82/4（4 条删除均为既有行号引用刷新：CMake 259→270、2645→2658、multitask.h 38→39、lower.cpp 206→360）。
- 注释 token：三新文件 ** 命中仅 1 处 char** argv（代码非注释），反引号/三反引号/emoji 均 0；命名/头源同构/命名空间 AI::neural_network::v3::run/debug::test 注册/CTest 均合规。
- 手册 §11 逐条对码：形态表、intraop 互斥依据（executor.cpp:1043-1050 与 gemm.h:991-996/1026-1029 的 in_pool_task 闸）、块内核禁用理由、梯度槽口径、错误码表（与 h:77-84 常量逐字一致）、与 TrainRunner 关系、§11.6 用例表——全部与代码一致；章节层级与既有 ## 1./### 1.1 同构、无 emoji。
- 独立复跑（未看实现者数字）：先确认 build 进程已全清（10:46 等待期间另一轮构建占用 cl/link/cmake，未并发）；cmake --build build --config Release --target test_train_session 成功；ctest -R test_train_session 1/1 Passed 0.16s；直接跑 exe 得 6 tests/PASSED 6/exit 0；回归 ctest 六目标 6/6 passed 2.87s。

## 关键决策
- 判定通过：6 项质量门均有自跑证据，位级对拍非空非恒真（ref 侧梯度由 test_train_plan 的 300 步 loss 204.94→14.95 收敛与 loss=205.174/positives=3 交叉证明非零）。
- operators 只覆盖前向节点的事实成立，operators>=forward_node_count 修正是必要且正确；infer 侧 V3R1006（executor.cpp:406-409）不在用户改动 hunk 内、语义未变，且 infer 回归全绿。
- tests CMakeLists 的 116 删除行判定为非本轮：基线 10:16 快照已含该文件 M 状态、113 条非空删除行全部在同 diff 重新加回、涉及对象为 GPU/DX12/profile/pose/bench 等其他任务产物；T1 仅在文件末尾追加 25 行 test_train_session 块。
- 手册 §11 错误码表与代码常量逐字一致；章节层级/无 emoji 合规。
- 非阻塞问题：① train_session.h:48 头注仍写「算子数与节点数不符」，与实现/手册「算子实例数少于前向节点数」措辞不一致（仅注释）；② 手册 train.md 目录（:10-20）与页首「用例目标」未补 §11/test_train_session；③ inject_dpred 对欠尺寸 dPred 静默接受（add_value_grad 只拦超过槽容量，Tensor 构造按形状补零）且无测试覆盖 V3TR1014 超槽分支；④ 值梯度快照中注入名项来自 ref 复制（部分同义反复），但 grad/<value> 与参数梯度由反向真实计算。

## 验证方式与结果
真实命令与输出摘要（本机 2026-12-12 10:46-10:52）：/n1) Get-Process msbuild,cl,link,cmake 等待至全清（期间检测到另一轮构建 10:35 启动的 cmake/MSBuild+cl，未并发）。/n2) build 工具执行 cmake --build build --config Release --target test_train_session → 成功：mylib_ai_neural_network_v3_train.lib、build/tests/Release/neural_network/test_train_session.exe；仅 1 条 LNK4075(/INCREMENTAL 因 /LTCG 被忽略) 警告。产物时间：train_session.obj 10:27:58 > 源 10:27:39；test_train_session.obj 10:27:13 > 源 10:26:52；exe 10:46:43（本次链接）。/n3) ctest --test-dir build -C Release -R "test_train_session" --output-on-failure → 1/1 Test #196 Passed 0.16s；100% tests passed, 0 failed。/n4) 直接运行 test_train_session.exe → 6 tests ran / PASSED 6 / exit 0；打印：[session] 池未初始化 ⇒ V3TR1010...；driver forward vs TrainRunner(sequential) bit-diff=0 outputs=2；backward ... param_grad bit-diff=0 value_grad bit-diff=0 params=6；pool vs driver forward bit-diff=0 param_grad bit-diff=0 value_grad bit-diff=0；输入数不符⇒V3TR1009、坏 dPred⇒V3TR1014、缺生产者⇒V3TR1011、成环⇒V3TR1012、infer⇒V3TR1006。/n5) 回归 ctest -R "test_train_plan|test_executor_parity|test_executor_delivery_stats|test_compile_passes|test_plan_repro|test_interpreter_vs_v1" → 6/6 Passed（0.14/0.39/1.11/0.82/0.14/0.25s，总 2.87s），0 failed（与实现者 7/7 合并口径一致）。/n6) test_train_plan.exe 直跑交叉证据：[loss] total=205.174 cls=3.69678 box=24.6333 dfl=11.0904 positives=3；[conv] steps=300 loss[0]=204.944 loss.back=14.9515；[parity] param_grad bit-diff=0 params=6 ⇒ ref 侧梯度真实非零。/n7) git status --porcelain=559；NOW-BASE 恰 3 条（三新文件），BASE-NOW=0；train_runner 双文件 git diff 为空；numstat：src CMake 11/0、tests CMake 328/116、train.md 82/4、顶层 CMakeLists 33/2（基线既有）；cmake/ 无条目；executor.* / runtime thread_pool / 顶层 CMakeLists mtime 均早于本会话。/n8) 注释 token：`**` 仅 char** argv 1 处（代码），反引号/围栏/emoji 0；throw 0；命名/注册/CTest 合规。/n9) 手册 §11 与代码逐条核对一致（错误码表 8 项与 h:77-84 常量逐字相同）。

## 未完成项
- 无阻塞未通过项。
- 无法完全证明项：tests/ai/neural_network/CMakeLists.txt 的 116 删除行“基线即存在”只能由基线状态快照（该文件在 10:16 已为 M）+ 内容分析（113 条非空删除行 0 缺失地重新加回、对象为其他任务产物）推断；快照未含内容哈希，无法做位级基线对比。已如实记录，不判为 T1 违规。
- 未覆盖（不阻塞）：V3TR1014“数据超过槽字节数”分支无用例；V3R1006 无专门断言用例（仅靠 executor.cpp 源码未变 + infer 回归绿）；pool 位级仅在合成 dense/silu 4x4/8/68 小图上取证，未在真实 conv2d 网络上对拍。

## 遗留风险
- pool 形态位级一致仅在合成小图取证；真实卷积网络（含 conv2d 缓存语义）未验，若出现差异须按头注口径把 pool 标记实验性、不放宽 driver 门。
- driver 每节点套 intraop_subtask_scope(hw) 与 TrainRunner 位级一致依赖 gemm_mt/分块“逐位不变”论证，本机仅小图 memcmp 取证；大矩阵并行分块下的位级不变性仍属既有论证而非本轮实测。
- inject_dpred 接受欠尺寸 dPred 并静默零填充（Tensor 构造按形状 resize 补 0，不抛异常、无 V3TR 报错），T2 若 dPred 尺寸口径错可能被静默掩盖；建议下一轮补“注入尺寸必须等于槽容量”的显式校验 + 超/欠尺寸用例。
- 值梯度快照中注入的 dPred 名项值直接来自 ref 复制（该部分对拍同义反复），真正的反向产出是 grad/<value> 与参数梯度（这两项非平凡）；建议断言注入项之外至少一条 grad/ 项非零，防未来回归成空对拍。
- 手册目录与页首“用例目标”未同步 §11（与 STANDARDS §6.2 目录要素有偏差，非阻塞）。

## 下一步建议
T2 进入前建议（不阻塞 T1 通过）：① 在 T2 的 loss 桥里注入 dPred 前先校验尺寸==plan 槽容量，并补超/欠尺寸用例钉 V3TR1014 两分支；② 质量门追加真实 conv2d 网络的 pool vs driver 位级对拍（含 intraop 开关对拍）；③ 手册补目录 §11 与页首用例目标 test_train_session；④ 头注 h:48 措辞改为“算子实例数少于前向节点数”；⑤ 可给 V3R1006 加一行显式断言用例（train 变体喂 Session ⇒ V3R1006），把“语义不变”从源码未变升级为用例钉住。
