# T1-train-session-实现轮

生成时间：2026-12-12T02:34:19.107Z
> 会话：s-8c20d7f27b

## 本轮目标
新增 v3 执行器家族训练执行体 run::TrainSession：消费 train::TrainPlan，driver（缺省，验收基准）/pool（可选）两层前向 + 按 plan.backward_order 反向，梯度槽以 plan.memory 的 grad/<value> 为唯一来源，为 T2/T3 编排留口；不改 run::Session/Interpreter 与 train_runner，CMake 末尾纯追加，手册同步。

## 变更文件
- include/AI/neural_network/v3/run/train_session.h（新增）：TrainExecMode{driver,pool}、TrainGradSlot、V3TR 错误码常量、TrainSession 声明；头注写清两层形态互斥依据、块内核结构性禁用理由、梯度槽口径、与 TrainRunner 的零 diff 共存关系与一处刻意差异（每步清零）
- src/AI/neural_network/v3/run/train_session.cpp（新增）：构造期校验（variant/前向节点数/算子实例数/损失/反向序/梯度槽/参数/pool 可用性）、依赖入度与后继表 + Kahn 预检、driver 顺序整节点 forward（每节点 core::intraop_subtask_scope(hardware_concurrency) + 就绪校验）、pool 整层派发（任务内 intraop_subtask_scope(0)、复用 runtime::get_pool 不 init）、inject_dpred、backward 严格按 backward_order 逐节点（外层 intraop 作用域）、值梯度与参数梯度快照
- tests/ai/neural_network/v3/test_train_session.cpp（新增）：6 个 debug::test 用例（pool_unavailable_code / driver_forward_matches_runner / backward_grads_match_runner / pool_forward_and_backward_parity / error_codes_deterministic / rejects_infer_variant），构造配方照抄 test_train_plan（同一 IR 多份 train 计划 + 确定性权重）
- src/AI/neural_network/CMakeLists.txt（纯追加 4 行）：AI_NN_V3_TRAIN_SOURCES 末尾加 v3/run/train_session.cpp（与 train_runner 同库，避免既有 target 追加 DEPENDS 造成循环）
- tests/ai/neural_network/CMakeLists.txt（末尾纯追加 25 行）：test_train_session 目标 + WHOLE_ARCHIVE rhi 链接 + add_test + TIMEOUT 300，配方照抄 test_train_plan
- docs/开发手册/ai/neural_network/v3/train.md（末尾追加 §11）：两层形态表、互斥依据、块内核禁用理由、梯度槽口径、错误码表、与 TrainRunner 关系、取证用例表

## 关键决策
- 前向形态两层、构造期可选 + 运行期 set_mode：driver 为缺省与验收基准（调用线程整节点 forward + 每节点 intraop 作用域，与 V1 predict / 执行器内联路径同口径）；pool 为可选实验形态（池任务内显式 intraop_subtask_scope(0)）。依据：runtime::in_pool_task() 为真时 decide_intraop/gemm_mt 第一闸判单线程，两种并行在同一节点上不可叠加（executor.cpp:1043-1050 注释）
- 反向不并行：严格按 plan.backward_order 在调用线程顺序执行（TAA/累积顺序敏感）
- 块内核结构性禁用：训练执行体只调 op->forward/forward_multi 整节点执行；块内核不填 cached_input_/cached_col_，而 conv2d CPU backward 硬依赖这两个缓存，误用会读旧缓存或失败
- 梯度槽口径照搬 TrainRunner（静态槽进 arena、动态槽按需分配、容量按槽字节数），但每次 forward 清零梯度槽与参数梯度，保证单步梯度确定性可复现；TrainRunner 跨步累积是既有行为，不改也不照搬
- train 计划的 operators 只覆盖前向节点（损失节点无算子实例），故构造校验改为 operators.size() >= forward_node_count，而非等长
- 一次 forward 只允许一次 backward（backward 成功后 forward_done_ 复位，再次 backward 返回 V3TR1013），避免重复累积
- 错误码沿用 V3TR 段并扩展：1010 池不可用、1011 无就绪节点、1012 成环、1013 未先 forward、1014 坏 dPred；全部走字符串错误码不抛异常
- pool 形态对拍不上时的处置口径：标记实验性并如实记录，不放宽 driver 的门（本轮实测两者位级一致，未触发该分支）

## 验证方式与结果
1) 构建：cmake --build build --config Release --target test_train_session → 成功，train_session.cpp 编入 mylib_ai_neural_network_v3_train.lib，test_train_session.exe 生成（build/tests/Release/neural_network/）。2) 回归：ctest --test-dir build -C Release -R "test_train_session|test_train_plan|test_executor_parity|test_executor_delivery_stats|test_compile_passes|test_plan_repro|test_interpreter_vs_v1" --output-on-failure → 7/7 Passed，0 failed（2.97s）。3) 位级对拍（用例内打印的真实读数）：driver_forward_matches_runner =[driver forward vs TrainRunner(sequential) bit-diff=0 outputs=2]；backward_grads_match_runner =[param_grad bit-diff=0 value_grad bit-diff=0 params=6]；pool_forward_and_backward_parity =[pool vs driver forward bit-diff=0 param_grad bit-diff=0 value_grad bit-diff=0]。4) 错误码：pool_unavailable_code 打印 [池未初始化 ⇒ V3TR1010 ...] 且断言通过；error_codes_deterministic 打印 [输入数不符 ⇒ V3TR1009 ...]、[坏 dPred ⇒ V3TR1014 ...]、[依赖缺生产者 ⇒ V3TR1011 ...]、[依赖成环 ⇒ V3TR1012 ...]，并断言未先 forward 就 backward/注入 = V3TR1013、二次 backward = V3TR1013。5) 注释 token：三个新文件 ** 命中 0（唯一 ** 出现在 char** argv 代码，非注释）、反引号 0、代码围栏 0、emoji 0。6) 零 diff 取证：git status 对 src/AI/neural_network/v3/train/ 与 include/.../train/ 无条目（train_runner.h/.cpp 零 diff）；executor.cpp/executor.h mtime 仍为 2026-11-21/22（早于本会话，未被本轮触碰），V3R1006 语义未改；顶层 CMakeLists.txt mtime 2026-11-28、cmake/ 无本轮条目。

## 未完成项
- T1 范围内无未完成项（第 ③ 步的 pool 形态与手册一节均已完成）
- 不在 T1 范围、留给后续任务：真实损失计算（Yolov8Loss/CQGLW-TAA）接入、优化器 step 编排、真实卷积网络（含 conv2d）上的 pool/driver 位级与性能取证

## 遗留风险
- pool 位级一致性只在合成小图（dense/silu，4x4/8/68 特征）上取证；真实卷积网络未验，若真实图上出现差异须按头注口径标记 pool 为实验性，driver 的门不放宽
- driver 每节点套 intraop_subtask_scope(hardware_concurrency)，而 TrainRunner 无 intraop 提示；两者位级一致依赖 gemm_mt/intraop 分块「逐位不变」的既有论证（core/gemm.h 注释），本机仅以小图 memcmp 取证
- pool 形态每层整层屏障 + 池任务内单线程，性能未测（本轮不做性能门）
- pool_unavailable_code 的 V3TR1010 首次覆盖依赖「本文件第一个用例且进程内池未初始化」；若将来有其他静态初始化先建池，该分支会走跳过打印（用例内已显式分支，不会假绿）
- 工作区有 556 条用户并行未提交改动：tests/ai/neural_network/CMakeLists.txt 的 116 行删除、include|src/runtime/device 的改动、executor.* 的改动均非本轮所为；本轮只新增 3 文件 + 两处 CMake 追加 + 手册追加，未 git add/revert/checkout
- 构建曾两次撞到瞬时 LNK1104（共享静态库并发链接/重建竞争），单目标串行重试后成功；不是代码问题，但后续并行构建需单目标串行

## 下一步建议
T2：把 v1 语义桥（Yolov8Loss + CQGLW-TAA + batch 分母两遍协议）接进编排层，产出的 d_outputs 直接喂 TrainSession::inject_dpred（接口已就绪，键为 plan.values 的 value 名）；T3：用 parameters()/param_grad_snapshot() 接 training::Optimizer/LRScheduler。质量轮建议追加：真实 conv2d 网络的 pool vs driver 位级取证与 intraop 开启/关闭对拍。
