# T6-pool-remove-实现轮

生成时间：2026-12-13T06:37:16.607Z
> 会话：s-28bb49618d

## 本轮目标
按 X4 数据判死删除 TrainSession 的 pool 执行形态，保留 driver 为唯一形态；删除后不引入替代形态、不复用错误码 V3TR1010，并同步手册与全部调用方，10 个锚定回归仍全绿。

## 变更文件
- include/AI/neural_network/v3/run/train_session.h（-20 行）：整删 TrainExecMode 枚举与 train_exec_mode_name 声明、mode()/set_mode()、mode_ 成员、forward_pool() 声明、kErrPoolUnavailable、错误码表 V3TR1010 条目；文件头两层前向形态段改写为 driver 单形态 + 删除理由；构造签名改为 explicit TrainSession(const Train::TrainPlan&)。
- src/AI/neural_network/v3/run/train_session.cpp（-85 行）：删 forward_pool() 实现（约 65 行）、forward_slots 的 pool 分支（恒走 forward_driver）、init() 池前置检查、train_exec_mode_name 实现；移除 runtime/thread_pool.hpp 与不再需要的 exception 头（algorithm/thread 仍被 find/fill/max 与 hardware_concurrency 使用）；文件头与 forward 入口注释同步。
- include/AI/neural_network/v3/train/train_profile.h（-5 行）：删除仅供 pool 使用的 V3TPROF_WAVE_DECL / V3TPROF_CAPTURE（开态与关态两处）+ 其注释，concurrency 字段注释改为 driver 恒 1。全仓 grep 确认无其他使用者。
- include/AI/neural_network/v3/train/trainer.h（-3 行）：删除 TrainerOptions::exec_mode 及其注释，结构头注去掉执行形态措辞。
- src/AI/neural_network/v3/train/trainer.cpp（1 行改）：TrainSession 构造改为只传 plan。
- tests/ai/neural_network/v3/test_train_session.cpp（-97 行）：删除 pool_unavailable_code 与 pool_forward_and_backward_parity 两个用例、ensure_pool、runtime/thread_pool.hpp 与 thread 头；全部构造调用去掉形态实参；用例清单与序号重排为 ①②③④。保留的 driver 位级/错误码用例未改断言。
- tests/ai/neural_network/v3/bench_train_baseline.cpp（-8 行）：删除 v3pool 臂分支与两处 usage 文本中的 v3pool、run_v3 的 mode 形参与 exec_mode 赋值；probe/v1cpu/v1dx12/v3cpu/copies/selfprod 保留；ensure_pool 保留（v3 算子内并行仍需要池），其注释里的 V3TR1010 措辞改为不涉及已删错误码。
- tests/ai/neural_network/v3/test_v3_train_profile.cpp、test_v3_trainer.cpp、test_trainer_onnx_export.cpp 各 -1 行：删 opts.exec_mode 一行。
- tests/ai/neural_network/v3/test_train_loss_bridge.cpp -8 行：8 处 TrainSession 构造去掉形态实参。
- tests/ai/neural_network/v3/probe/t17_lr_sweep.cpp -1 行、examples/model/train/train_v3.cpp -1 行：删 opts.exec_mode 行（examples/model 已核对无其他调用点，v3 引擎字段/菜单/路由未动）。
- src/AI/neural_network/CMakeLists.txt（+1/-1）：T1 段注释 driver/pool 两层前向改为 driver 单形态前向。
- docs/开发手册/ai/neural_network/v3/train.md（+24/-19，净 +5）：§11.1 由两层形态表改为「前向驱动形态（唯一形态：driver）」，写清 X4 数据理由（该形态单轮 >9 分钟 vs 同机 driver 7.3 分钟/轮）与结构理由（池任务上下文判单线程，两形态节点级互斥），并列出随删除消失且不复用的项；§11.5 错误码表删 V3TR1010 行；§11.7 取证表删 pool_unavailable_code 与 pool_forward_and_backward_parity 两行。
- docs/开发手册/ai/neural_network/v3/executor.md（+3/-2，净 +1）：§10.4 节点行口径的 wall_ms/concurrency 两条改为 driver 唯一形态、concurrency 恒 1；易错点新增一条登记 pool 形态按 T6 X4 删除、TrainExecMode/exec_mode/V3TR1010/波次宏随之消失且不复用。新增注释与文档段落不含加粗标记、反引号、代码围栏与 emoji。

## 关键决策
- 整删 TrainExecMode：删除 pool 后枚举退化为单值且不再被任何代码使用（全仓 grep TrainExecMode/exec_mode/train_exec_mode = 0），按「结构净减少」期望整枚举删除，而非保留 class TrainExecMode { driver }。
- forward()/forward_with_grads()/inject_dpred()/backward() 签名与语义不变，内部恒走原 forward_driver 路径；构造签名收敛为 explicit TrainSession(const train::TrainPlan&)，属于净减少而非替代形态。
- 不引入任何替代执行形态；V3TR1010 不复用（码随形态消失，错误码表与文档同步删除）。
- 错误码序列不重排：V3TR1011..V3TR1014 保持原编号与语义，避免牵连既有断言。
- runtime 线程池语义与 init 口径零改动：只移除本文件对 runtime::get_pool/in_pool_task 的使用与 runtime/thread_pool.hpp include，未触碰 src/runtime 与算子内并行闸门。
- bench_train_baseline 保留 ensure_pool：v3 臂的算子内并行依赖 runtime 池（v1 臂 DAGTrainer::run 自行初始化），删掉会让 v3 臂失去并行基线；只删 v3pool 臂本身。
- v1 训练栈（dag_trainer/loss/checkpoint_io/detect_dataset）零改动，netstat 与改前基线一致。

## 验证方式与结果
构建前 Get-Process msbuild,cl,link,cmake = 0（active build procs: 0）。构建全部走 build 工具、命令带 --config Release：
1) cmake --build build --config Release --target test_train_session test_v3_trainer test_trainer_onnx_export test_train_plan test_train_loss_bridge test_v3_train_profile test_v3_train_profile_off → 全成功（构建日志含 train_session.cpp / train_profile.cpp / trainer.cpp 按 MYLIB_V3_PROFILE=1 重编，on 态镜像目标生效；无 error，仅既有 C4530/C4240/C4244/LNK4075 警告）。
2) cmake --build build --config Release --target model test_onnx_roundtrip test_onnx_export_multitask test_op_parity_fusion → 全成功，产出 build\bin\Release\model\model.exe。
3) 最后一次注释改动后重建上述 7 个锚定目标 → 成功，保证二进制与最终源码一致。
ctest --test-dir build -C Release -R "^(test_v3_trainer|test_train_loss_bridge|test_train_session|test_train_plan|test_onnx_roundtrip|test_onnx_export_multitask|test_op_parity_fusion|test_trainer_onnx_export|test_v3_train_profile|test_v3_train_profile_off)$"：10/10 Passed，0 failed，3.25s（逐项：test_onnx_roundtrip Passed、test_train_plan Passed、test_op_parity_fusion Passed、test_onnx_export_multitask Passed、test_train_session Passed、test_train_loss_bridge Passed、test_v3_trainer Passed、test_trainer_onnx_export Passed、test_v3_train_profile Passed、test_v3_train_profile_off Passed）。
grep 门（不含 build 目录）：V3TR1010 在 include/ + src/ + tests/ = 0；TrainExecMode|exec_mode = 0；train_exec_mode = 0。pool 在本任务范围内 = 0（train_session.h/cpp、train_profile.h、trainer.h/cpp 全无命中）。其余 pool 命中均为无关模块，逐条说明见 risks/unfinished 之外的本轮报告：max_pool2d/MaxPool（lower/exec_plan/export_ir/matcher/builtin_rules 与 onnx/gpu_parity 测试）、推理执行器的线程池派发（executor.h/cpp、profile_layer.h/cpp、test_executor_*、test_v3_profile_layer）、buffer_pool/thread_pool 基础设施（CV/CV camera、rhi、runtime/memory）、op_parity 的 ensure_pool、bench_train_baseline 的 ensure_pool（v3 算子内并行需要池）。
位级门：test_v3_train_profile.exe 打印 fnv1a64=13099571715898345582，test_v3_train_profile_off.exe 同为 13099571715898345582（train_loss=23.6758，forward_rows=60，backward_rows=60）⇒ 两 exe 相同，且与改前基线 13099571715898345582 完全一致（删除只减形态分派，未改数值路径）。
净行数（untracked 文件以改前行数为基线实测）：train_session.h 215→195（-20）、train_session.cpp 691→606（-85）、train_profile.h 187→182（-5）、trainer.h 333→330（-3）、test_train_session.cpp 606→509（-97）、bench_train_baseline.cpp 709→701（-8）、test_v3_train_profile.cpp -1、test_v3_trainer.cpp -1、test_trainer_onnx_export.cpp -1、test_train_loss_bridge.cpp -8、t17_lr_sweep.cpp -1、train_v3.cpp -1、CMakeLists.txt +1/-1、train.md +24/-19、executor.md +3/-2。v1 冻结路径 numstat 未变：include/AI/neural_network/training/dag_trainer.h 7/1、src/AI/neural_network/training/dag_trainer.cpp 29/22，loss/versioning/data 三条路径 0 命中。

## 未完成项
（无）

## 遗留风险
- 多数 v3 训练文件在 git 中是 untracked（新功能未提交），因此净行数用改前实测行数作基线，无法用 git numstat 呈现逐文件 +/-；docs 两份文件在我改动前已有其他并行任务的脏项，+/- 只统计本轮我编辑的部分。
- tests/ai/neural_network/v3/probe/t17_lr_sweep.cpp 是 EXCLUDE_FROM_ALL 探针，本轮按调用方清理要求改了 exec_mode 一行但未单独构建该目标（不在 10 个锚定回归内）。
- 仓库历史 582 条脏项与本任务无关，未清理、未 git add、未 checkout/restore；构建期间检测到 tests/cv/CMakeLists.txt 被其他并行任务改动触发一次 CMake 重配置（与本轮无关）。
- bench_train_baseline 的 ensure_pool 与注释保留（v3 算子内并行需要用池），若要彻底去掉池初始化需另立任务，本轮不做。
- 构建输出里 C4530（/EHsc 展开语义）与 C4240/C4244 为既有警告，非本轮引入。

## 下一步建议
质量轮：独立复跑 10 个锚定回归（先确认 msbuild/cl/link/cmake=0，重建后跑 ctest），复核 grep 门（V3TR1010/TrainExecMode/exec_mode 在 include/src/tests 为 0，本任务范围 pool 为 0 并逐条核对剩余 pool 属无关模块）、两 profile exe 指纹一致、v1 冻结路径 numstat 仍为 7/1 与 29/22，并审查新增注释/文档段无加粗标记、反引号、代码围栏、emoji。
