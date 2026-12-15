# T10-gpu-exec-质量轮

生成时间：2026-11-20T14:30:34.174Z
> 会话：s-6be2ea3dcb

## 本轮目标
只读独立复核 T10.3 单帧 GPU 执行器：四个 plan_hash 硬值、backend 不入 hash 的代码证据、回退位级、分流口径、卫生零改动、异常降级、两条未达门的性质判断、文档回填与增量归因。

## 变更文件
- （只读轮，零文件改动、零构建、零 git 写）

## 关键决策
- 两条未达门判为「门的口径问题（算子级门被套到链级 + ULP 子门与 max_abs 子门不自洽）」，不是实现缺陷；未自行改阈值
- 实现者「37 层链累积」的归因只部分成立：首层 conv2d 已 832 ULP、syn 档 112，主因是数据幅度/相消，链累积是次要因素

## 验证方式与结果
在 HEAD=d9425474 上独立复跑（exe 均新于源码：v3 最大源码 mtime 21:47，主体 exe 22:03–22:23）。
1) plan_hash 四值全部命中：test_plan_repro 4/4 dc1972e3b1876bbb EXIT=0；test_frontend_json 3/3 9e329b572655bcbb；t10_3 both 两臂 bb0067336ec62d80（[HASH] backend_all_cpu=backend_all_dx12=bb0067336ec62d80 canonical_json_has_backend_key=no）；run_yolov8 --v3 onnx/json 两入口均 041c8bda42cf7007 EXIT=0。
2) backend 不入 hash 直接证据：exec_plan.cpp:178-233 canonical_json 的 node 只写 name/op_key/version/inputs/outputs/params/weight_axis_perm，无 backend/gpu_backends；exec_plan.h:60 PlanNode::backend（注释 G7 见 :54）；registry.h:108 OperatorDesc::gpu_backends；registry.cpp 的 RuleSetVersion 快照只写 d.backends（:243-245），且 git diff -- registry.cpp 为空。
3) 回退位级：t10_3 both 两臂 [MEMCMP] 回退档(整计划 CPU) vs 全 CPU memcmp=0 bytes=4838400；四类回退计数（no_gpu_entry/exception/fail/internal_cpu）在 [STATS] 齐备；fp16 档 fail_fallback=1 实证计数路径。注意：「回退档」是整计划 CPU，未构造混合计划中真实回退节点的逐字节对拍。
4) 分流口径：office 两臂 single=32 multi=5；multi 恰为 n21/n24/n29/n34 concat（arity=2）+ n36 detect_head（arity=3）；keys 模式 13 键 classified 11/2、runtime 10/2，dfl_anchor arity_class=single(常量折叠) dispatch=N/A(0)。single==11 与运行期 10 的差 1 是「按键分类 vs 运行期」口径，不是漏派。
5) 禁读 gpu_output_cache_：v3 树内仅注释提及（gpu_executor.cpp:9/355、gpu_executor.h:13、probe:870），无代码读取。但实现者用的 `git grep -- src/.../v3` 会跳过未跟踪新文件（4 个新文件均为 ??），零命中的证据方法有缺陷。
6) 零改动面：`git diff --stat -- include/runtime src/runtime **/thread_pool*` 为空；test_interpreter_vs_v1（22:21:32）memcmp_fail=0 TOTAL elems=1312416 EXIT=0；test_executor_parity（22:23:14）PASSED diff=0 EXIT=0。
7) 异常降级（代码审查）：gpu_executor.cpp:338-379 覆盖 抛异常(:349 gpu_exception_fallback_nodes)/failure(:352,:377)/下载失败(:368)/空输出(:377)/算子内部 CPU(:374)，统一落 :390-418 的 CPU 回退（同一 op->forward/forward_multi），仅回退自身再抛才 V3R1003。异常计数无任何用例实测（office/keys/fp16 均 exc=0）⇒ 该支仅代码审查。
8) 两条未达门判为「口径问题，非实现缺陷」：①n00 首层 conv2d 已 832 ULP（单算子、输入权重逐位同 CPU），syn 档同 conv2d 112、n31 174，说明主要是数据幅度/相消而非 37 层累积；②max_abs 4.959e-05 vs 1e-4（约 2×，JSON 5.7e-05 约 1.75×）；③回退档 memcmp=0；④gpu_backend.md §4.2 原文门「fp32 | max_abs ≤ 1e-4 | 良态 max_ulp ≤ 256（|ref| ≥ 5e-2）」的实测列取的是 19:48 算子级探针批（73 行/33 fp32 样本，§6 按 op_key），§4.4 报告表按 op_key，T10.3 是首次链级套用；且 5e-2 处 256 ULP ≈ 9.5e-7 绝对误差，比 1e-4 门紧约 100×，两条子门在链级不自洽。fp16 全链 0.25 同理属算子级门被套到链级 + 未做混合精度，非本轮缺陷。
9) fp16 钉轨：PINNED_OK，A=0.251915 vs B=0.257774 不恒等；RAII 复原（:107-124）。DXC 不可用的专用回退计数不存在：rhi 只有布尔探测缓存（fp16_env.h:112、dx12_shader.h:204），不可用时 pick 走 fp32/legacy，无计数器；本机 DXC 可用（fp16_native=1），该路径未实测。
10) 文档语义抽查 6 处：§11.1 hash 值/registry.cpp:243-245、§11.3 计数表 32/5/37/0、§11.4 最差节点 2848/2847/2688、§11.5 状态与实测一致；两处不一致：§11.4:360 ONNX 写「34/37 行超门」实测为 37/37（71 条 ROW-FAIL=37+34），TOC §2 锚点失配（#2-设备能力查询-api计划中 vs 实际 2-设备能力查询-api），锚点 MISMATCH=1 而非 0。方案 §6 T10.3 状态回填与实测一致（两条未达门为 [ ] 待裁定）。
11) git 增量归因：v3 恰为 4 M（exec_plan.h/registry.h/compile.cpp/lower.cpp）+ 4 新（gpu_device_plan.{h,cpp}、gpu_executor.{h,cpp}）；src/AI/neural_network/CMakeLists.txt 纯追加 4 行；probe 目录整体未跟踪（CMakeLists、t10_3_gpu_exec.cpp 新，t10_gpu_probe.cpp 为 19:03 旧轮）；2 份文档均未跟踪（gpu_backend.md、方案）。其余 rhi/vk/engine/examples 改动属并行会话。

## 未完成项
- 文档两处需小修：gpu_backend.md §11.4 ONNX「34/37 行超门」应为 37/37；TOC §2 锚点与标题（去掉「（计划中）」）失配 MISMATCH=1
- 实现者的禁读证据应改为含未跟踪文件（git grep --untracked 或 rg），当前命令对本轮 4 个新文件是盲区
- 异常回退支（gpu_exception_fallback_nodes）与 DXC 不可用路径无实测覆盖，仅代码审查
- 混合计划中真实回退节点的逐字节对拍未构造（现有 [MEMCMP] 为整计划 CPU vs CPU）

## 遗留风险
- 若用户在链级坚持 256 ULP，则需要改 ULP 定义/阈值，属口径变更而非实现修复
- fp16 全链 0.25 不可用是真实限制，T10.3 只承诺算子级，链级 fp16 需另立任务

## 下一步建议
lead 裁定两条未达门（建议：链级良态 ULP 不作为 T10.3 门/改相对口径；链级 fp16 另立混合精度任务），并安排文档小修（行数 + 锚点 + git grep 命令）；T10.4 补混合计划回退位级与异常注入用例。
