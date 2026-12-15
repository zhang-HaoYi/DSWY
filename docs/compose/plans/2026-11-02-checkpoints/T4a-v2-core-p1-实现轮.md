# T4a-v2-core-p1-实现轮

生成时间：2026-11-02T12:25:05.690Z

## 本轮目标
T4a 第 1 子轮：抽出 IInferenceEngine 抽象契约并让 V1 InferenceEngine 挂基类（行为零变化）；新增 InferRev 枚举 + 工厂（缺省 V1、V2 明确错误出口不退化为 V1）；新增 AsyncParallelEngine 多帧在途骨架（max_inflight 缺省 3 可配 / 保序交付 / 满队列丢最旧并计 dropped / 复用既有线程池不二次 init / 接受单 IInferenceEngine 不复制引擎与权重）；用可编程假引擎补 8 组用例 + 注册 CMake 目标；手册补 V1 定锚 / InferRev / 在途语义三节。不做 V2 并行引擎本体。

## 变更文件
- include/AI/neural_network/inference/i_inference_engine.h（新增）：V1/V2 共同契约 + 共享值类型（Detection/PostProcessConfig/InferenceResult/IInferenceEngine::PostResult）+ supports_concurrent_predict() 缺省 false
- include/AI/neural_network/inference/infer_rev.h（新增）：enum class InferRev { V1, V2 } + infer_rev_name()
- include/AI/neural_network/inference/inference_engine.h（改）：继承 IInferenceEngine 并逐成员 override；值类型上移；PostResult 用接口定义别名；supports_concurrent_predict 恒 false
- src/AI/neural_network/inference/inference_factory.h / .cpp（新增）：create_inference_engine(InferRev = V1) + is_inference_rev_available()；V2 返回 nullptr 并打「T4a 第 2 子轮实现」错误
- include/AI/neural_network/inference/async_parallel_engine.h（新增）：Options{max_inflight=3} / AsyncResult{result,frame_id,seq,submit_tp} / Stats / submit / try|wait_take_result / stats / stop
- src/AI/neural_network/inference/async_parallel_engine.cpp（新增）：派发线程 + runtime::thread_pool 池任务（未初始化则内联，绝不 init）+ 按 seq 有序释放 + 满队列丢 pending 队首（无排队则丢本次）+ stop 等 executing_ 归零
- src/AI/neural_network/CMakeLists.txt（改）：AI_NEURAL_NETWORK_SOURCES 增 inference_factory.cpp、async_parallel_engine.cpp
- tests/ai/neural_network/test_async_parallel.cpp（新增）：假引擎 8 用例（池不 init / 工厂缺省 V1 与 V2 nullptr / 缺省上限 3 可配 / 上限并发峰值 / 乱序完成保序 / 丢最旧 dropped 计数 / 单帧失败不破序 / stop 拒收）
- tests/ai/neural_network/CMakeLists.txt（改）：注册 test_async_parallel（同 test_inference 的 opengl+dx12 WHOLE_ARCHIVE 补链 + src 根包含路径给工厂内部头）
- docs/开发手册/ai/neural_network/inference/inference_engine.md（改）：新增 §5.0「V1 定锚语义（三处强制同步，方案 C1）」+ 职责/相关手册/API 表补充
- docs/开发手册/ai/neural_network/inference/infer_rev.md（新增）：口径(C2) / API / 缺省 V1 自证 / V2 错误出口 / grep 自证命令 / 第 2 子轮后续
- docs/开发手册/ai/neural_network/inference/async_parallel_engine.md（新增）：在途语义(max_inflight/保序/丢最旧/dropped) + 统计字段 + file:line 实现位置 + 与 AsyncInferenceEngine 分工 + 已知边界
- docs/开发手册/ai/neural_network/inference/async_inference_engine.md（改）：相关手册补 async_parallel_engine 交叉链接
- docs/开发手册/ai/neural_network/README.md（改）：目录统计 inference 3/3/3→6/5/5、合计 103/65/100、模块对照表新增 3 行、目录树与「推理与解码」条目补链接

## 关键决策
- 抽象只抽对外契约：值类型整体上移 i_inference_engine.h，inference_engine.h 只 include 它；PostResult 用 using 别名保持 InferenceEngine::PostResult 同名可用，签名语义零变更
- 新增 supports_concurrent_predict()（基类缺省 false，V1 覆盖 false）：AsyncParallelEngine 用「引擎自报并发能力」决定引擎内并发上限（true→max_inflight，false→1），既落实「内部是否并行由引擎实现决定」，又让本子轮把 V1 接进来时天然安全（TensorRouter 裸 map 无锁）
- 满队列丢最旧分两种情形并在头文件写明：待派发 FIFO 非空→丢队首（最旧的未开始帧）并接受本次；FIFO 空（在途帧已全部进入 predict、不可取消）→丢本次提交。两种都计 dropped，submit 返回本次丢弃数（0/1，与 AsyncInferenceEngine 同一约定）
- 丢弃帧用 dropped_seq_ 单独记账、交付序列越过它：避免后续帧死等一个永不完成的 seq（保序 + 丢帧共存的关键）
- 投递队列按 max_inflight 封顶、满则丢最旧已交付结果并计 dropped_output：防调用方久不取导致内存线性增长，按序丢最旧不破坏剩余结果单调性
- 工厂 V2 出口选 nullptr + 明确日志 + is_inference_rev_available() 能力查询（不抛异常，符合库内 mylib::result 风格；不静默退化成 V1）
- 工厂头按任务要求落 src/AI/neural_network/inference/（内部头）：库的 include 路径只暴露 include/，故 .cpp 用同目录 #include "inference_factory.h"，测试目标额外加 ${CMAKE_SOURCE_DIR}/src
- 复用线程池的落地方式：始终只 submit_lightweight，从不 init；池在派发时刻未初始化（或投池抛异常）就由派发线程内联执行，语义正确且不改变池状态

## 验证方式与结果
构建（build 工具，Release）：cmake --build build --config Release --target test_async_parallel test_inference test_async_inference → 全部成功；产物时间戳 test_async_parallel.exe 20:19:33 / test_inference.exe 20:19:55 / test_async_inference.exe 20:20:17 / mylib_ai_neural_network.lib 20:20:02（均晚于开工 20:11）。ctest 精确锚定：ctest --test-dir build -C Release -R "^(test_async_parallel|test_inference|test_async_inference)$" --output-on-failure → 两次运行均 3/3 Passed（0.58s / 0.61s）。用例级数字：test_async_parallel 8/8 PASSED EXIT=0；test_async_inference 14/14 PASSED EXIT=0；test_inference 17/17 PASSED，直跑 EXIT=-1073741819（0xC0000005）。该退出码为既有噪声：同签名已登记于 docs/compose/plans/2026-10-14-fp16-p4-r3-handoff-prompt.md:52（「17/17 内容绿 + 退出阶段 0xC0000005，线程池×日志析构竞态，P4 零触碰 inference」）；且本次实测三支**改动前**构建的二进制同样退出 AV：test_conv_bn_silu_fusion(10/22) 3/3 + 0xC0000005、test_yolov8_e2e(10/26) 6/6 + 0xC0000005，说明与本轮改动无关；按仓内既定口径只以 [ PASSED ] 计数判红绿。C1 自证：git diff include/AI/neural_network/inference/inference_engine.h 仅继承/override/类型上移，inference_engine.cpp 零改动（三处强制同步位置 249/293/322/363/373/391/552/600 原样）。C2 自证：全仓 grep MYLIB_AI_INFER_REV 仅命中 infer_rev.h:5 的「禁止出现」注释；core/config.h 与 src/AI/neural_network/config 下无 rev；*.json 无 rev 键；CMakeLists 无 infer_rev/INFER_REV；InferRev 只出现在新推理 API、工厂、测试。

## 未完成项
- 第 2 子轮：ParallelInferenceEngine 并行本体（单引擎 + 单套算子 + 单份只读权重 + 帧间流水线重叠推进）
- 第 2 子轮：每帧独立路由与执行状态（RuntimeScheduler 的 st_ 无锁，不能多帧共用；需每帧独立调度状态或新写调度器）
- 第 2 子轮：每算子守卫（forward 期间独占防中转缓存踩踏）+ 输出以 shared_ptr<rhi::buffer> 句柄交接
- 第 2 子轮：DAG 节点 num_subtasks 补齐 + 把现有 gemm_mt 接进推理路径（算子内并行第一步）
- 第 2 子轮：V1/V2 同输入 ≤1e-5 对拍测试（含检测框集合一致、随机种子多轮）
- 第 2 子轮：bench_inference_v1v2 基准目标（3 帧在途吞吐 ≥2.5×V1、单帧延迟不劣于 V1，输出必须记录实际适配器与驱动版本）
- 第 2 子轮：工厂 V2 分支接 ParallelInferenceEngine，is_inference_rev_available(InferRev::V2) 转 true，ParallelInferenceEngine 覆盖 supports_concurrent_predict() 返回 true
- 第 2 子轮（T5 前置）：每帧一次批提交 / 合并读回属于 V2 路径，须等 DX12 多槽提交（T5）才真正落地；本子轮 V1 路径按 C1 明确不动

## 遗留风险
- test_inference 退出期 0xC0000005 为既有噪声（线程池×日志析构竞态），会让 ctest 判读不确定（本轮两次 ctest 均 Passed，单独直跑 6/6 次 AV）——质量轮必须按「只看 [ PASSED ] 计数」口径判读，不得据此判红，也不得为让它绿而放宽任何断言
- AsyncParallelEngine 目前没有任何生产装配点（工厂 V2 分支未实现），只能被测试驱动；第 2 子轮接 ParallelInferenceEngine 时须复核「引擎未声明并发安全时的串行压制」仍在
- supports_concurrent_predict() 是本轮新增的非纯虚能力查询（缺省 false）。这是对「只抽对外契约」的一处有意扩展，用于让引擎实现决定并行度；第 2 子轮必须让 ParallelInferenceEngine 覆盖为 true，否则 V2 的 3 帧并行会被压成串行（吞吐断言会红）且不报错
- 池未初始化时本类内联执行（不 init 池）：语义正确但失去线程重叠；若调用方后续自行 init 池，行为会随之变化（is_initialized 每次派发时刻查询），属预期但需在质量轮复核
- 本类不支持 GL 后端（池任务线程不固定，无法满足 GL 上下文线程亲和）；GL 下 V2 按方案在 T6 显式退化为 V1，本轮未接线也不得声称支持
- 手册中引用 include/rhi/compute_shader.h:196/733 属禁区文件（用户并行改动），行号存在漂移风险；质量轮核对时若已漂移只改手册、不动该文件
- 并发路径的正确性依赖交付序列记账（dropped_seq_/in_flight_/next_deliver_seq_）三者一致；本轮只覆盖了 5 类时序（闸门固定执行/排队/乱序完成/失败/stop），未做随机压力与长时间 soak，第 2 子轮接入真并行后建议补压力用例
- 满队列「FIFO 为空则丢本次提交」与既有 AsyncInferenceEngine 的「队满必丢最旧」在并发引擎下语义不同（在途帧不可取消），已在手册 §4.3 明示；若用户要求严格「永不丢本次」，需要在引擎层提供取消原语（本轮不做）

## 下一步建议
进入 T4a 第 2 子轮（ParallelInferenceEngine 并行本体）：先按本子轮的契约落 ParallelInferenceEngine（每帧独立路由/执行状态 + 每算子守卫 + 输出 shared_ptr<rhi::buffer> 句柄交接 + num_subtasks 与 gemm_mt 接线 + supports_concurrent_predict()=true），再接工厂 V2 分支，然后补 test_parallel_inference（V1/V2 ≤1e-5 对拍）与 bench_inference_v1v2 基准目标，最后跑定向 ctest（test_parallel_inference / test_async_parallel / test_inference / test_async_inference）。
