# T5-B-model-train-engine-质量轮

生成时间：2026-12-13T03:24:59.891Z
> 会话：s-2b3994ab7c

## 本轮目标
只读独立验收 T5-B（model 训练引擎 v1|v3 并排、v3 训练产物 ONNX-only、Trainer::save_onnx 导出）：回读源码原文，不用实现轮任何读数；独立重建/复跑，独立抓取 ONNX 产物解析，逐条判定 C1/C3/C5/C8/C9 与 9 项判据。

## 变更文件
- 只读验收：未改动任何源码/测试/CMake/手册/worktree（git status 前后均为 578 行脏、examples/model 仍仅 ?? 一项）
- build\t5b_evidence\ 取证日志：ctest_verbose.log、onnx_parse.txt、listing_midrun.txt、exe_run.log、exe_run2.log、parse_onnx.py、watcher.ps1、t5b_synth_det.onnx（21667 B）
- 测试自建临时目录 %TEMP%\mylib_t5b_trainer_onnx 取证后已清理

## 关键决策
- 结论：通过，0 阻塞项；C1/C3/C5/C8/C9 与 9 项判据均给独立证据
- 最关键判据 7 结论：不会静默产出错权重。compile_train 用 enable_fusion 缺省 true，但 Trainer 只调 compile::ensure_builtin_registered、从不调 registry::ensure_builtin_fusion_rules（全仓该函数的 src 调用点为 0，仅测试/示例调用），故 plan.fusions 为空、计划节点名=IR canonical 名；export_ir.cpp 对每个 ir 节点强制 weights.find(n.name)（:771-777 缺权重包即 V3C1032）并逐算子核槽数/元素数（不静默补/截），所以一旦未来启用融合，被折叠节点缺权重包会确定性失败（V3TR1027 包 V3C1032），非静默错权重
- 残余边界：槽数/元素数校验不校验权重 shape 与算子来源；若未来某融合规则使链末端节点参数槽数与融合算子恰好同元素数，理论上可静默错（当前 CBS 链末端是 silu=0 参数，不可达）；本轮测试只覆盖写盘失败，未覆盖「名不匹配必须失败」
- BN 导出取 running_mean/running_var（trainer.cpp:1022-1035），即推理语义；回读臂 BN 走 running 统计且 max_abs=0；v3 训练态 BN 为逐样本统计（batch=1）是用户裁定的设计差异，train_plan.cpp:99-106 已登记，不是缺陷

## 验证方式与结果
构建前查进程 0 个 msbuild/cl/link/cmake（首两次构建因其他并发任务抢 .lib 报 LNK1104，等到串行窗口后第三次成功，see risks）。\nA 独立重建（build 工具）：cmake --build build --config Release --target model ⇒ model.vcxproj -> build\\bin\\Release\\model\\model.exe（6287872 B, 11:15:05）。6 个测试目标逐行成功：test_trainer_onnx_export.exe / test_v3_trainer.exe / test_onnx_roundtrip.exe / test_train_loss_bridge.exe / test_train_session.exe / test_train_plan.exe（均 build\\tests\\Release\\neural_network\\*）。train_v3 链入证据：train_v3.obj 含 ?run_training_v3@app@@YAXAEAUTrainAppConfig@1@@Z（dumpbin /symbols）；model link tlog 含 TRAIN_V3.OBJ；exe 字节含 5 条 train_v3.cpp 独有日志串（如 [v3] 产物: ONNX-only @5137680、[v3] 导出报告: nodes= @5137568）；LTCG exe 的 dumpbin /symbols 已抽名故无符号表。\nB 独立跑：ctest --test-dir build -C Release -R \"^(test_trainer_onnx_export|test_v3_trainer|test_train_loss_bridge|test_train_session|test_train_plan|test_onnx_roundtrip)$\" -V ⇒ 6/6 Test passed, 0 failed, 1.99 s；用例数 10(onnx_roundtrip)/5(train_plan)/6(train_session)/7(loss_bridge)/12(v3_trainer)/2(trainer_onnx_export)=42 全 PASS。test_trainer_onnx_export 2/2：①断言产物清单仅 class_name.txt+t5b_synth_det.onnx、无 _config.json、report 非空、回读 lower_onnx_file→compile→bind→前向 max_abs<=0；②断言写盘失败 result 非 ok 且消息含 V3TR1027（实测 V3TR1027 ... V3C1033）。\nC 独立产物取证（自跑 exe + 抢持有文件句柄阻止测试清理）：mid-run 目录清单 class_name.txt,t5b_synth_det.onnx（无 _config.json）；onnx 21667 B；report nodes=37 initializers=41 elements=3902 outputs=1 custom_nodes=0 ir_hash=b432250202e3a2f1；回读前向 len=22176 max_abs=0。自写 protobuf 解析（不依赖 onnx 包）独立复核：nodes=37、domains={'':37}（标准域）、initializers=41、graph_outputs=1、元素 3915（含 13 个 int64 形状常量；report 的 3902 为 float 载荷口径，见 export_ir.h:86）。\nD 静态：DemoTrainEngine 枚举 1（app_config.h:59）、train_engine 字段 1（:126）、状态行 1（train_menu.cpp:55）、第 19 项 1（train_config_menu.cpp:105）+ 分支 1（:308）、单一分发 1（start_training.cpp:329）；v1 体（start_training.cpp:53-323）内 v3/V3/train_v3 命中 0。git diff --numstat：include/.../training/dag_trainer.h 7/1、src/.../training/dag_trainer.cpp 29/22（与基线一致），loss/versioning/data 0 行。顶层 CMakeLists.txt mtime 2026-11-28、cmake/ 最新 2026-12-11 16:10（均早于 12-13 10:47 ⇒ 本轮未动）；inference_v3_run.cpp 2026-12-12 15:04:18 未动。examples/model/CMakeLists.txt 末尾 85-88 行纯追加（未跟踪，无 diff 基线）。tests CMake 的 T5-B 块在文件尾 3318-3340 全为 + 行（4 hunk 中 129 删除为 12-03 既有基线，见 s-1b1f63cca7/s-6e661c47ed__T15-pose-builder-质量轮.md:23）。V3TR1027 全仓仅 trainer.h:129/250、test:9/400/420、demo.md:658/660、train.md:744/803/812；V3TR10xx 全表 1001..1027 顺序无冲突。注释扫描：train_v3.h/.cpp + 新 test 反引号 0、围栏 0、emoji 0；** 命中 2 处为 Doxygen /** 与 char** argv（STANDARDS §3.2 允许）。手册同轮：demo.md §15（612-660，含「v1 训练冻结（唯一权威处）」）、train.md §13.7（V3TR1027 行）+ §13.9（save_onnx 口径）。

## 未完成项
- 未实跑 demo 侧 v3 训练（菜单需交互；--train 命令行无训练引擎开关，本轮未改 cli），故「v3 训练→v3 推理」人工闭环与 demo 配置映射的运行期正确性只有编译+静态证据
- v1 三件套产物「与改前逐字一致（同配置同种子）」未实跑；examples/model 整体未跟踪且无改前快照，v1 冻结只能由语义读码 + training/loss/versioning/data 的 numstat 基线间接证明
- 未构建 examples 聚合目标（§4.6），只定向重建 model 与 6 个受影响测试目标

## 遗留风险
- 多任务并发构建抢 build/ 产物：本轮前两次 cmake --build 在链接期分别撞 mylib_network.lib / mylib_parser.lib / mylib_ai_neural_network.lib LNK1104（其他任务同时构建），等串行窗口后重建成功；后续质量轮构建需先等 10-15 s 无 msbuild/cl/link/cmake 再起
- tests/ai/neural_network/CMakeLists.txt 的 git diff 为 +421/-129，删除行不可按本轮归因：129 删除是 12-03 既有基线（s-6e661c47ed T15 质量轮已登记 +236/-129），T5-B 追加块在文件尾且全为 + 行
- examples/model 为未跟踪目录，v1 冻结与 CMake 纯追加都缺改前 diff 基线；本轮只能以「v1 体内 v3 引用 0 + 受影响目录 numstat 与基线同值 + 追加块在文件尾」间接证明，逐字级验证需人工交互跑 v1 训练
- demo v3 配置映射（train_v3.cpp）与测试并非同一份代码，若在真实数据集上遇 val_interval 默认 10/无 val 划分、batch 与样本数关系等运行期问题，需 T6 或人工菜单才能暴露

## 下一步建议
父会话出 T5-B verdict。若要补强建议（不属本轮阻塞）：①save_onnx 增加「plan.fusions 非空 ⇒ 拒绝导出」守卫并补「权重名不匹配必须 V3TR1027 失败」用例；②补 demo 无头训练引擎开关或 T6 人工菜单验收，闭环 v3 训练→v3 推理；③未来启用 ensure_builtin_fusion_rules 时同步改导出键映射（当前训练器未注册融合规则）。
