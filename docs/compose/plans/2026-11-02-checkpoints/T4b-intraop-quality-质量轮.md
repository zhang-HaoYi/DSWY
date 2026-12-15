# T4b-intraop-quality-质量轮

生成时间：2026-11-02T15:19:57.849Z

## 本轮目标
只读复核 T4b（conv2d/pooling/concat 算子内多线程内核 + 块执行器）：A 数值一致性、B 死锁与超额订阅、C V1 零变化、D 提交范围、E 文档一致性、F 定向回归、G 基准改动安全性、H 为 T4c 备查。

## 变更文件
（无）

## 关键决策
- 结论：未通过（代码/数值/死锁/提交/回归全绿，唯一不通过面是文档 C8+R12），@160 净退步 2.7~5.9% 按用户裁定不计入未通过，已登记为交 T4c 的已知限制
- test_inference 退出期 0xC0000005 按既有噪声判，以 [ PASSED ] 17 为准
- git log 第三层实为 aa37e587(T0b)，父会话预期的 5cf9bedb 是更早的 docs 提交：链 HEAD=911b6717(T4b)←138923de(T4a)←aa37e587(T0b) 语义等价，不计问题

## 验证方式与结果
A：直跑 test_intra_op_parallel（ASCII CWD=build）5/5 PASSED EXIT=0；conv2d 对拍 36 次 max=0.000 非逐位 0（parallel_calls=20 peak=9）、pooling 46 次 max=0.000（23/16）、concat 36 次 max=0.000（16/8），合计 118 次与实现者报数一致；读代码确认块内只改列/行归属、逐元素算式与单线程同源（conv2d 走同一 gemm_with_impl；pooling maxpool_row/avgpool_row 与单线程 kh,kw 顺序和 > 判据逐字同；concat 纯 memcpy 无归约）；gemm.cpp:229 是唯一路由点（t_intraop_subtasks>1 → gemm_mt），块体 scope(0) 后 gemm 走单线程 ⇒ 与 gemm_mt 二选一成立。B：intraop_parallel.cpp:116-127 池内退化（内联、不提交+等待、计 fallback_in_pool）；:144-148 投池块入口 scope(block_hint)；:158-160 调用线程跑块 0；:169-172 补做未入队块；块体不取 op_guards_/router_m，无自锁。test_parallel_inference 7/7 PASSED。C：git diff --stat aa37e587..HEAD -- inference_engine.cpp 为空；dag_builder.h:67 declare_intraop_subtasks=false、仅 parallel_inference_engine.cpp:217 置 true ⇒ num_subtasks 缺省 0；三算子均 hint>1 才进并行。D：911b6717 恰 14 路径全在允许面；status 与 HEAD 符合。F：ctest 定向 7 目标 6 Passed + test_inference SEGFAULT-on-exit（[PASSED] 17，既有噪声）；test_inference/async_inference/async_parallel/parallel_inference 直跑 17/14/8/7 全 PASSED。G：bench 同进程逐轮交替（run_intraop_tier round 内先 1 后 N）；:1583 tp_ratio>=2.5、:1589 lat_ok<=1.0 未动；intraop 档 :1466 continue 在 results.push_back 之前 ⇒ 不进断言；real/zero/latency 输出格式未变。E 不通过项：core/intraop_parallel.md:21 API 表把 get/reset 写成 :98/:101（实际 :105/:106）、:22 env 写 :104（实际 :109）；三篇算子手册性能表无机器负载说明（R12）、无「已知限制，待 T4c」标注；conv2d 表无日期；pooling :802-861 与 :1431-1491 的接线区间末尾落在单线程回退块内部（不精确）。README 计数 12/4/12 与 105/67/102 经物理计数核对一致（.md 104 = 102 模块手册 + 根级 README.md 与 ultralytics_model_loading.md 不计；.cpp 68 = 67 + operator_registry.cpp 按既有口径不计）。H：AI/neural_network 推理路径无任何负载/滑窗感知宽度决策；静态阈值 conv2d_operator.cpp:116（256 列）、pooling_operator.cpp:650（2048 元素）、concat_operator.cpp:55（16384 元素）；bitmap_manager::decide_subtask_count 仅在旧 AI::network 被 dag_scheduler/old dag_scheduler/yolov8_network.h 使用；RuntimeScheduler::submit_node runtime_scheduler.cpp:194-197 虽消费 decide_subtask_count，但 RuntimeScheduler::set_bitmap 全仓零调用方（bitmap_ 缺省 nullptr），runtime_scheduler.cpp:328 只是拷贝该 nullptr；DAGNode::set_subtasks_by_bitmap 全仓零调用方；V1/V2 推理引擎都不调用 RuntimeScheduler。

## 未完成项
- 文档整改项 1：docs/开发手册/ai/neural_network/core/intraop_parallel.md:21-22 的 file:line（get/reset :105/:106、env :109）
- 文档整改项 2：conv2d/pooling/concat 三篇 §5.7/§5.5 性能表补「采样日期 + 机器负载（如 8~11%）」并按 R12 声明禁止跨窗口比较；@160 退步补注「已知限制，待 T4c」
- 文档整改项 3（建议）：pooling 接线区间 :802-861 / :1431-1491 收敛到并行分支实际范围 :802-834 / :1431-1462

## 遗留风险
- 块执行器在非池线程阻塞等待自己派出的块：若调用方持有算子守卫时池 worker 全部堵在同一守卫上会互相等待；当前 ≤4 在飞帧 + 线性链使该组合不可达，已在实现轮遗留风险如实登记，T4c 接负载感知宽度时需复核
- 性能读数只在本窗口有效：R12 禁止跨窗口比较，本轮回合数字不得与 T4a/后续窗口横比

## 下一步建议
父会话指派 T4b 文档修复轮（仅改 4 个 md 文件，不动代码），修完即可进 T5；或裁定文档项留到最终质量轮一并修。
