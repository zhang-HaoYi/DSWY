# T6-docs-and-batch-修复审查轮

生成时间：2026-11-22T10:34:15.031Z
> 会话：s-988d25d5b8

## 本轮目标
只读复核修复轮 8 项必修：parity 文件表/190–205 口径/mirror 三处/§4 HW 开关/V3R1016 登记/§11.7 命令批负结果/test env 隔离/REPORT fp16 归因；独立重跑 test_gpu_parity_fallback 不设 env 与 MYLIB_V3_GPU_BATCH=1 两档。

## 变更文件
- （无）只读轮：未改任何文件、未构建；仅运行现有 build/tests/Release/neural_network/test_gpu_parity_fallback.exe（mtime 2026-11-22 18:27:10，晚于测试源 18:26:23）两档。

## 关键决策
- PASS：8/8 必修落地；不设 env 与 MYLIB_V3_GPU_BATCH=1 两档独立重跑均 exit 0 / ALL PASSED；文档三项残留搜索 0 命中。
- 唯一新增发现是「begin 被拒不抢批」附带的「静默走逐节点提交」措辞不准（低；仅文档），不改变 8 项闭环与代码行为。

## 验证方式与结果
8/8 项均落地：①parity.md:144 已为「文件 2/5」并明写文件 3 当前 16/0 恰等于 T4 修复轮全部贡献；②executor.md:290 已改为「i=1 四跑 185.0/199.4/206.2/238.4 ms、中位 202.8（AB2 §2）」；③gpu_backend §11.6 物化表新增「调 GPU 前保守物化」「收输出物化」两行（L556-558），mirror_failure_nodes/lazy_mirror_downloads 定义改三处之和（L576），executor.md §9 V3R1015 与 executor.h L50 同步「三处计入」；④parity §4 L112 新增 T9_INLINE_INTRAOP_HW（缺省 160、需与 MEASURE 联用），§8 L245 引用成立；⑤executor.h L53-57 与 executor.md §9 L178 登记 V3R1016（帧末显式 end_batch_submit 失败⇒该帧不下载 outputs；显式关批先清 active/早退析构兜底/兜底失败丢弃；batch 缺省关），与 V3R1015 分列且 code 中 V3R1016 仅 gpu_executor.cpp L834，无冲突；⑥gpu_backend 新增 §11.7（L620+：开关、[BENCH-V3-GPU-BATCH] 字段、fp32/fp16 位级、2.034/2.319/1.908/2.046 且窗口 B 只支持方向、根因 150–170 缓冲、显存 506.5→951.2/1228.4、K=4 明确探索性、V3R1016），§9.3 L405 与 §11.6⑥ L617 已改为「已试验、整帧负结果、默认关闭」；⑦test 新增 clear_batch_env_for_test（L102-111）并在 main L1394 清除、打印 [FALLBACK-ENV]，批档只由 GpuExecOptions::batch_kernels 决定；⑧REPORT.md L44-46 改为「detect_head 3 个输入镜像各 1 次 flush；输出在 end_batch_submit 后下载不计 flush」。独立重跑：不设 env ⇒ [FALLBACK-ENV] 批 env=(unset) ⇒ 测试内已清除；LAZY-D1 lazy downloads=1/deferred=36/memcmp=0 PASS、LAZY-D3 PASS、BATCH-D1 fp32 off 37/1/0/0/0、on 37/1/1/1/0、memcmp=0，fp16 off/on 36/3、on flushes=3、memcmp=0，exit 0 / ALL PASSED hard_failures=0。设 MYLIB_V3_GPU_BATCH=1 ⇒ [FALLBACK-ENV] 批 env=1 ⇒ 已清除；LAZY-D1/D3 全 PASS、BATCH-D1 两臂不再 SKIP（off/on 各自正常对拍，fp32 memcmp=0/flushes=0，fp16 memcmp=0/flushes=3），exit 0 / ALL PASSED。文档自查：全仓 md/h/cpp/txt 搜 190–205（含 190-205）、文件 2/3/5（含 2、3、5）、命令批未做 ⇒ 0 命中。残留登记核对：gpu_executor.h L161/L165 字段注释仍只写「回退前/帧末兜底」、未列调 GPU 前保守物化（修复轮检查点未完成项 #1）；V3R1016 与 mirror_failure_nodes>0 无失败注入用例（检查点 #2、gpu_backend §11.7⑦①/§11.6⑥1）；K=4 探针 157–168ms/0.85–0.93× 已标探索性且 runs/dbg* 为空（检查点 #3、§11.7⑥）；方案 2026-11-21-v3-executor-perf-profiling.md §8.1 L228 仍写「T4 恰 4 文件」未改（检查点 #4）。

## 未完成项
- 可选轻修：executor.md:178 与 gpu_backend §11.7⑦① 的「begin_batch 被拒（已有别人的批）⇒ 静默走逐节点提交」措辞不准——dispatcher 在 batch_active 时只录制、不逐节点 submit（compute_shader.h:720-731）；实际是不抢批、calls=0、命令记入他人已开批。无场景/无测试，行为不受影响。
- 其余 4 项残留按修复轮检查点登记：gpu_executor.h 注释、V3R1016/mirror 失败注入、K=4 探索性、方案 §8.1 未勘误；均不阻塞本轮 8 项闭环。

## 遗留风险
- 两档测试均 PASS，但 env=1 档因测试内清除 env，BATCH-D1 的 env 覆盖 SKIP 分支不再被执行（测试隔离取舍，已登记）。
- gpu_executor.h 字段注释与手册三处定义仍不完全一致（仅手册/executor.h 已补三处，GPU 头字段注释未列调 GPU 前保守物化）。
- begin 被拒分支的「逐节点提交」措辞与 dispatcher 实际批内录制语义不符，属边缘场景且无测试。

## 下一步建议
父会话可关闭 docs-and-batch 闭环；仅当要再动文档时顺手改「逐节点提交」措辞并勘误方案 §8.1。M2 保持默认 false；子批 K=4 若推进需独立设计轮（先留探针日志、同窗 A/B、位级门）。
