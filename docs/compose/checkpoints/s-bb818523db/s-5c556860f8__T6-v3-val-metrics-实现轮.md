# T6-v3-val-metrics-实现轮

生成时间：2026-12-20T02:08:40.392Z
> 会话：s-5c556860f8

## 本轮目标
在 T5 验证轮输出基础上实现 v3 检测评估指标表（逐类+all 的 P/R/mAP50/mAP50-95），接入 Artifacts 验证轮打印，补合成测试、CMake 注册与手册 §13.22，不改 v1/训练数值语义。

## 变更文件
- include/AI/neural_network/v3/train/validation_metrics.h（新增）：ValDetection/ValGroundTruth/ValClassMetrics/ValMetricsResult + compute_validation_metrics 声明；命名空间 AI::neural_network::v3::train
- src/AI/neural_network/v3/train/validation_metrics.cpp（新增）：纯计算实现——按图按类贪心 IoU 匹配（>=阈值、同分取更小 GT 下标）、101 点插值 AP、IoU 0.5:0.05:0.95 十阈值、最大 F1 处 P/R、conf>=0.001、空集/无检测/无 GT 全 0 不 NaN、all=逐类算术均值
- src/AI/neural_network/v3/train/artifacts.cpp：include validation_metrics.h；on_epoch 在 val_due 轮调用 print_validation_metrics；新增该函数——collect_val_preview 同批取样、低 conf 0.001 单独解码（NmsConfig.conf_threshold=0.001）、merge_det_kpt+check_raw_prediction+decode_detections、to_batch_targets 取 GT；库侧 print(MES::_inf,...) 打印头行 [trainer] Class Images Instances Box(P R mAP50 mAP50-95) 与逐类/all 行；解码失败打 _war 不崩；不改验证图 0.25 口径/best/可视化
- include/AI/neural_network/v3/train/artifacts.h：声明 print_validation_metrics（private）
- src/AI/neural_network/CMakeLists.txt：末尾纯追加 target_sources(mylib_ai_neural_network_v3_train PRIVATE v3/train/validation_metrics.cpp)
- tests/ai/neural_network/CMakeLists.txt：末尾纯追加 test_validation_metrics 目标（DEPENDS train/v3/ai_neural_network/debug_test + WHOLE_ARCHIVE opengl/dx12 + vfulkan if target + add_test + TIMEOUT 300），照 test_v3_save_artifacts 配方
- tests/ai/neural_network/v3/test_validation_metrics.cpp（新增）：debug::test 框架 7 用例（完美检测/无检测/错类/重复框/IoU=0.5 边界/空集无GT/逐类与all自洽），main=init(&argc,argv)+run_all_tests(config)
- docs/开发手册/ai/neural_network/v3/train.md：末尾新增 §13.22（算法口径表/Artifacts 集成/测试/局限），§13.20/§13.21 锚点不动

## 关键决策
- 指标模块做成纯计算 TU（不读模型/不解码/不写盘/不打日志），由 artifacts.cpp 验证轮喂入按图 detections/GT——与方案'输入按图 detections/GT'一致，便于独立复算测试
- 评估复用 collect_val_preview 同批取样（seed+epoch 可复现、eval 态前向不改训练状态），代价是验证轮多一次前向；只用于诊断，val_loss 与 best 仍由 trainer.cpp:1298-1302 既有逻辑负责
- all 行四项指标取逐类算术均值（与 YOLOv8 汇总行惯例一致），images=验证集图片数、instances=全部 GT 框数
- IoU 匹配用 >= 阈值判定（边界 0.5 命中），同分 tie-break 取 GT 下标更小者保证确定性
- 重复框由解码端 NMS 处理，本模块不另做 NMS（符合任务'重复框（NMS 后指标合理）'口径）

## 验证方式与结果
["构建前 Get-Process cmake,ninja,msbuild,cl,link 无活跃进程", "cmake --build build --target test_validation_metrics test_v3_save_artifacts --config Release（Release, MYLIB_DEBUG_LAYER=OFF）成功；validation_metrics.cpp 编入 train 库", "ctest -C Release -R 'validation_metrics|v3_save_artifacts|v3_trainer' → 3/3 全过（test_v3_trainer 1.90s / test_v3_save_artifacts 0.75s / test_validation_metrics 0.24s）", "test_validation_metrics.exe 直接跑：7/7 用例全过（--debug_list_tests 列出 7 个）", "扩展 v3 训练回归 ctest 14/14 全过（含 test_v3_train_gpu/batch/parity/cmd_epilogue 等）", "test_v3_save_artifacts.exe 实跑输出确认库侧 print 表头与逐类/all 行可见（crop/weed/all 三行，Class Images Instances Box(P R mAP50 mAP50-95)），无裸 stdout", "git diff --check：我的 C++/h 源文件无 trailing whitespace；tests/ai/neural_network/CMakeLists.txt 的 trailing whitespace 全部来自 CRLF 行尾与并行既有 debug 层改动（T5 检查点已记同类现象），无真实行尾空格"]

## 未完成项
- T6 质量轮（独立只读复跑验收）未做——本轮仅实现轮
- C1/C2 干净 OFF bench 复测（batch8 中位≤125、batch10≤196.062）未在 T6 实现轮重跑（T5 质量轮已达标：batch8 115.654、batch10 116.535；本轮改动只在验证轮增加诊断前向，evaluate_val=false 的 bench 口径不受影响）
- model 侧 zhizhiworkroom 实跑验证输出格式（T7 质量轮范围）未做
- 本轮未 commit/stage/清理并行改动

## 遗留风险
- 指标表在验证轮多调用一次 collect_val_preview（多一次 eval 态前向），若验证集很大或 val_preview_samples 设很大会增加验证轮耗时；bench（evaluate_val=false/非验证轮）不受影响
- mAP 口径为 101 点插值 + 10 阈值、归一化框、同分取更小 GT 下标，与 YOLOv8 Python 的 COCO 官方实现接近但不逐字等价；仅作本库可复算诊断，不对外声称 COCO 口径
- tests/ai/neural_network/CMakeLists.txt 的 CRLF 行尾触发 git diff --check 告警（与 T5 既有并行改动同属一类），非真实空格；后续收尾统一处理时需核对不属于本次引入
- train.md §13.22 为纯追加，§13.20/§13.21 锚点未动；但 train.md 在初始 git status 已是 M（含 T5 改动），需质量轮确认本轮只追加未改既有段

## 下一步建议
"派 T6 独立质量轮子代理：只读复跑 ctest（validation_metrics|v3_save_artifacts|v3_trainer + v3 训练回归），按 file:line 核验算法口径（101 点插值/十阈值/最大 F1/低 conf/空集确定性）、库侧 print 纪律与 val_loss 同轮可见、CMake 纯追加、手册 §13.22 与 C5/v1 冻结边界；确认后交父会话决定是否进 T7。"
