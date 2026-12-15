# T10-gpu-exec-实现轮

生成时间：2026-11-20T13:47:47.677Z
> 会话：s-6be2ea3dcb

## 本轮目标
给 V3 执行器接上 DX12 GPU（单帧）：plan 节点后端字段（不入 hash）+ 后端计划 + 单帧 GPU 执行器（GPU 槽 = plan.memory 槽、按输入数分流、权重编译期一次上传、回退/异常降级计数、fp16 两轨）；office ONNX/JSON 两前端跑通并逐节点对拍。

## 变更文件
- include/AI/neural_network/v3/compile/exec_plan.h — PlanNode 新增 backend 字段（"cpu"/"dx12"），显式不入 canonical_json/plan_hash（先例 block_kernel_kind）；注释写明 G7 理由
- include/AI/neural_network/v3/registry/registry.h — OperatorDesc 新增 gpu_backends（GPU 能力声明，不入 RuleSetVersion 快照）
- src/AI/neural_network/v3/compile/lower.cpp — gpu_capable_key() 声明 v1 有 GPU 入口的 12 个键，make_desc 填 gpu_backends={"dx12"}；backends 保持 {"cpu"} 不动（扩 backends 会改 RuleSetVersion ⇒ 破 plan_hash 台账，待用 test_plan_repro 取证）
- src/AI/neural_network/v3/compile/compile.cpp — 编译期后端落位：gpu_backends 含 dx12 且节点整数 cost>0 ⇒ PlanNode.backend="dx12"，否则 "cpu"
- include/AI/neural_network/v3/compile/gpu_device_plan.h + src/.../gpu_device_plan.cpp（新）— 后端计划：只认 backend==directx12；逐节点路由（plan_backend/exec_backend/arity/multi_entry/gpu_entry/reason）+ 设备自证串
- include/AI/neural_network/v3/run/gpu_executor.h + src/.../gpu_executor.cpp（新）— 单帧 GPU 会话：GPU 槽=plan.memory 槽号；按 arity 分流 forward_device/forward_multi_device 并计数；帧数据只取 ComputeOutput 返回值（禁读 gpu_output_cache_）；权重 upload_weights() 一次驻留；GPU 抛异常/failure/内部 CPU 结果三档降级为 CPU 回退+分计数；逐节点 CPU 参考（按 value 名快照，避免别名槽覆盖）给 max_abs/max_ulp/ulp@5e-2/max_rel/bit_equal；fp16 两轨 RAII 钉住 + conv_bn_silu 显式 fp32 计数
- src/AI/neural_network/CMakeLists.txt — ai_neural_network_v3_executor SOURCES 末尾纯追加 gpu_executor.cpp / gpu_device_plan.cpp

## 关键决策
- backend 不入 hash：PlanNode.backend 与 block_kernel_kind 同口径，canonical_json 不写该字段；规则集快照也不扩（backends 原样保留 {"cpu"}，GPU 能力另立 gpu_backends 不入快照）——因为 registry.cpp:243-245 把 backends 写进 RuleSetVersion，而 rule_set_version 进 canonical_json ⇒ 直接扩 backends 必改 plan_hash
- GPU 槽映射：槽号一律取 plan.memory.slots 的 slot 号（slot_of_value_ 由 plan.memory 建），每槽一份 CPU Tensor + 一份 GpuTensor；GPU 节点成功后写 GpuTensor 槽并下载一份 CPU 镜像（逐节点对拍/回退消费者/最终输出都用它）
- 分流判定：节点输入端口数（pn.inputs.size()）>1 ⇒ forward_multi_device，==1 ⇒ forward_device；计数单列 single_device_calls/multi_device_calls
- 异常降级：GPU 分支 try/catch 捕获 std::exception 与 …，连同 failure/空输出/下载失败四类都落到同一 CPU 回退（同一 Tensor& 调 op->forward / forward_multi）并按类计数；回退路径自身异常才是帧失败 V3R1003
- fp16：GpuExecOptions.fp16 + fp16_track（A: fp16_legacy_fp32=true；B: g_dx12_native_fp16_avail_override=1）用 RAII 钉住/复原；conv_bn_silu 恒 fp32 并计 fp16_unsupported_nodes，conv2d/dense 计 fp16_native_nodes

## 验证方式与结果
进行中：尚未构建/运行。已核对前置（HEAD=d9425474、porcelain 97 行）、读方案 §0/§1.1/§1.2/§4/§6-T10.3 与 gpu_backend.md 全文、读执行器分流落点 executor.cpp:952/972/1145/1156 与 registry.cpp snapshot（确认 backends 进 RuleSetVersion）。待做：加 t10_3_gpu_exec 探针 target、定向 build、office 两前端跑通、test_plan_repro 4/4 复跑。

## 未完成项
- t10_3_gpu_exec harness 与 CMake target 未写
- mylib_ai_neural_network_v3_executor 未构建（新文件未经编译验证）
- office ONNX/JSON GPU 单帧未跑（无逐节点 max_abs/max_ulp 证据）
- plan_hash 复跑未做（test_plan_repro / office 三值）
- 回退 vs 全 CPU memcmp 证据未取
- inflight=2 确定性用例未做
- gpu_backend.md 回填未做
- git diff 零改动证明（runtime/thread_pool/v1v2）未取

## 遗留风险
- 任务书的 single_device_calls==11 与 13 键实际派发不符：13 键里 dfl_anchor 被编译期常量折叠、无节点可派发 ⇒ 可执行 12 键 = 10 单输入 + 2 多输入；11 只能作「按键分类」计数。计划按两列同时打印（classified 11/2 与 runtime 10/2）并注明原因
- office 全链 fp16 误差可能超 5e-3（探针只测单算子）；fp16 档先按诊断打印，门以 fp32 为准，如实记录
- GPU 输出 GpuTensor 的 shape 依赖算子 set_shape；缺失时 CPU 镜像退化为 1 维（可能让下游 CPU 回退节点形状不符）
- 构建需与并行 vk/C8 会话共享 build 目录，可能遇 msbuild 占用（按纪律 Sleep 重试）

## 下一步建议
1) 加 t10_3_gpu_exec 探针 target（EXCLUDE_FROM_ALL）与 harness（office ONNX/JSON 加载 + 设备自证 + 逐节点报告 + 13 键分流计数）；2) build 定向下 mylib_ai_neural_network_v3_executor 与 harness；3) 跑 test_plan_repro 4/4 与 office plan_hash 三值核对；4) 回填 gpu_backend.md；5) 更新本检查点 verification。

---

# T10-gpu-exec-实现轮

生成时间：2026-11-20T14:11:27.143Z
> 会话：s-6be2ea3dcb

## 本轮目标
（未填写）

## 变更文件
- include/AI/neural_network/v3/compile/exec_plan.h — PlanNode 新增 backend（"cpu"/"dx12"），不入 canonical_json/plan_hash
- include/AI/neural_network/v3/registry/registry.h — OperatorDesc 新增 gpu_backends（不入 RuleSetVersion 快照）；backends 保持 {"cpu"} 不动（扩 backends 会经 RuleSetVersion 改所有 plan_hash，违反 G7）
- src/AI/neural_network/v3/compile/lower.cpp — gpu_capable_key() 登记 12 个有 GPU 入口的键，make_desc 填 gpu_backends={"dx12"}
- src/AI/neural_network/v3/compile/compile.cpp — 编译期后端落位（gpu_backends 含 dx12 且位图整数 cost>0 ⇒ dx12）
- 新增 include/.../v3/compile/gpu_device_plan.h + src/.../v3/compile/gpu_device_plan.cpp — 后端计划：只认 directx12、逐节点路由（plan/exec backend、arity、multi_entry、gpu_entry、reason）、设备自证串
- 新增 include/.../v3/run/gpu_executor.h + src/.../v3/run/gpu_executor.cpp — 单帧 GPU 会话：GPU 槽=plan.memory 槽号；arity>1 ⇒ forward_multi_device、==1 ⇒ forward_device 并计数；帧数据只取 ComputeOutput 返回值；upload_weights() 编译期一次驻留；GPU 异常/failure/空输出/下载失败/算子内部 CPU 五类降级为 CPU 回退并分计数；逐节点 CPU 参考（按 value 名快照）给 max_abs/max_ulp/ulp@5e-2/max_rel/bit_equal；fp16 两轨 RAII 钉住 + conv_bn_silu 显式 fp32 计数；run_frame 只服务 infer 变体
- src/AI/neural_network/CMakeLists.txt — ai_neural_network_v3_executor SOURCES 纯追加 gpu_executor.cpp / gpu_device_plan.cpp
- 新增 tests/ai/neural_network/v3/probe/t10_3_gpu_exec.cpp + probe/CMakeLists.txt 追加 target t10_3_gpu_exec（EXCLUDE_FROM_ALL、无 add_test）：office ONNX/JSON 两前端 + 设备自证 + 逐节点对拍 + 回退 memcmp + 13 键分流矩阵 + fp16 两轨 + inflight 两帧 + 合成权重诊断档
- docs/开发手册/ai/neural_network/v3/gpu_backend.md — 新增 §11 T10.3 实现与实测（后端字段口径/槽映射/分流计数/异常降级/两前端实测/fp16/两条待裁定门）+ §9 加运行命令 + 抬头与目录同步
- docs/compose/plans/2026-11-18-t10-dx12-gpu-execplan.md — T10.3 质量门按实测逐条勾选（含两条未达门的口径修正说明）

## 关键决策
- backend 如何不入 hash：PlanNode.backend 与 block_kernel_kind 同口径（canonical_json 不写该字段）；GPU 能力另立 OperatorDesc::gpu_backends 且不进 RuleSetVersion 快照（registry.cpp 零改动），因此 rule_set_version 逐字节不变 ⇒ 所有 plan_hash 台账不受影响。实测：test_plan_repro 4/4 dc1972e3b1876bbb；office 两前端 bb0067336ec62d80；改动后重链接 demo 两入口 041c8bda42cf7007；9e329b572655bcbb 复核；同一 plan 把 backend 全改 cpu/dx12 后 hash 不变且 canonical_json 无 backend 键
- GPU 槽如何映射：槽号一律取 plan.memory.slots 的 slot；每槽一份 CPU Tensor + 一份 GpuTensor；GPU 节点成功后写 GpuTensor（来自 ComputeOutput 返回值 share_buffer）并下载一份 CPU 镜像（逐节点对拍/回退消费者/最终输出）；别名复用沿用计划，不引入第二套编号
- 分流如何判定：按节点输入端口数（pn.inputs.size()）——>1 走 forward_multi_device（concat/detect_head 只有该入口），==1 走 forward_device；两个计数分开。office 实测 multi=5（4 concat + 1 detect_head，等于 arity>1 节点数）、single=32；13 键最小计划档：分类 11 单 + 2 多，运行期 10 单 + 2 多（dfl_anchor 编译期折叠 ⇒ 0 次派发，任务书写的 single==11 只在分类口径成立）
- 异常如何降级：GPU 分支 try/catch 覆盖 std::exception 与 ...；抛异常 / 返回 failure / 空输出 / 下载失败 / 算子内部返回 CPU 五类都落到同一 CPU 回退（同一 Tensor& 调 op->forward / forward_multi）并分项计数（gpu_exception_fallback_nodes / gpu_fail_fallback_nodes / gpu_internal_cpu_nodes / no_gpu_entry_nodes）；只有回退路径自身再抛异常才判帧失败 V3R1003
- fp16：GpuExecOptions.fp16 + fp16_track（A: rhi::fp16_legacy_fp32=true；B: g_dx12_native_fp16_avail_override=1）用 RAII 钉住并在异常/提前返回时复原；conv_bn_silu 强制 fp32 并计 fp16_unsupported_nodes，conv2d/dense 计 fp16_native_nodes；每节点一个 precision_scope 以免嵌套 scope 破坏外层状态

## 验证方式与结果
环境：HEAD=d9425474，Windows，NVIDIA GeForce RTX 5060 Laptop GPU / DX12 12_2 / fp16_native=1(DXC) / compute_queue=1。
[1] 定向构建（build 工具，只定向 target）：`cmake --build build --config Release --target t10_3_gpu_exec` → `t10_3_gpu_exec.vcxproj -> build\tests\Release\neural_network\t10_3_gpu_exec.exe`（无 error C/LNK）；另 `--target test_plan_repro`、`--target run_yolov8` 各产出。
[2] office ONNX/JSON 单帧 GPU（`t10_3_gpu_exec.exe both`，日志 build\t10_3_gpu_exec_both.log）：
  两臂 [PLAN] plan_hash=bb0067336ec62d80 rule_set_version=37b1a7fc386bb6b1 bitmap_version=00d2fec441a14819 nodes=37 peak_bytes=0
  [CAP] backend=3 adapter="NVIDIA GeForce RTX 5060 Laptop GPU" feature_level=122 (12_2) fp16_native=1(dev=1,compiler=1) compute_queue=1 ssbo=1099511627775 vram=8281653248
  [DEV] available=1 backend=directx12；[DEVPLAN] nodes=37 gpu=37 cpu=0 multi=5
  [STATS] nodes=37 gpu_nodes=37 cpu_nodes=0 gpu_plan_fallback=0 no_gpu_entry=0 exc_fallback=0 fail_fallback=0 internal_cpu=0
  [DISPATCH] single_device_calls=32 multi_device_calls=5 weight_resident_nodes=37 downloads=37（两臂同值）
  [GATE] ONNX: worst_max_abs=0.000050（4.959e-05，detect_head）worst_ulp@5e-2=2848；JSON: worst_max_abs=0.000057 worst_ulp@5e-2=2176 ⇒ max_abs 门（≤1e-4）PASS、良态 ULP 门（≤256）FAIL
  [MEMCMP] 回退档(整计划 CPU) vs 全 CPU Interpreter: outputs=1 bytes=4838400 memcmp=0（两臂）
  [HASH] plan_hash=bb0067336ec62d80 backend_all_cpu=bb0067336ec62d80 backend_all_dx12=bb0067336ec62d80 canonical_json_has_backend_key=no => INVARIANT_OK（两臂）
[3] 13 键分流（`t10_3_gpu_exec.exe keys`，日志 build\t10_3_gpu_exec_keys.log）：每键 arity/plan_backend/dispatch 打印；`[DISPATCH-MATRIX] keys=13 ran=12 classified: single=11 multi=2 | runtime: single_device_calls=10 multi_device_calls=2`；concat/detect_head dispatch=multi_device，其余 single_device；dfl_anchor 常量折叠 N/A。
[4] 回退位级/异常：上述 memcmp=0；四类计数齐备（office 全 GPU ⇒ 异常/无入口回退为 0，keys/fp16 档实证计数路径）。
[5] plan_hash 台账：`test_plan_repro.exe` → `[repro] plan_hash=dc1972e3b1876bbb`、`[ PASSED ] 4`（EXIT=0）；改动后重链接的 run_yolov8.exe（mtime 22:09:48）`--v3 --entry onnx --model yolov8n-office --threads 4` 与 `--entry json --model yolov8n-office-old` 均 `plan_hash=041c8bda42cf7007`；`test_frontend_json.exe` → `[json] plan_hash(nofuse)=9e329b572655bcbb`。
[6] inflight（`t10_3_gpu_exec.exe inflight`，日志 build\t10_3_gpu_exec_inflight.log）：inputs_differ=1；frame1_max_abs=0.000050（帧 2 之后仍 0.000050）、frame2_max_abs=0.000042、frame1_vs_frame2ref_max_abs=7.944079 ⇒ 两帧各自正确且帧 1 不因帧 2 改变；`=== ALL PASSED ===`。
[7] fp16 两轨（`t10_3_gpu_exec.exe fp16`，日志 build\t10_3_gpu_exec_fp16.log）：fp16-A fp16_nodes=37 native=7 unsupported=0 failed=1 worst_max_abs=0.251915；fp16-B worst_max_abs=0.257774；两轨不恒等 ⇒ PINNED_OK；链级 max_abs 0.25 ≫ 5e-3 ⇒ 链级 fp16 FAIL（探针算子级 2.36e-3）。
[8] 合成权重诊断档（`t10_3_gpu_exec.exe syn`，日志 build\t10_3_gpu_exec_syn.log）：worst_max_abs=0.000004、worst_ulp@5e-2=446（仅 detect_head 超 256，其余 ≤112）⇒ ULP 门与权重幅度/相消相关。
[9] 禁读缓存：`git grep -n "gpu_output_cache" -- src/AI/neural_network/v3 include/AI/neural_network/v3` 零命中（exit 1）。
[10] 零改动：`git diff --stat -- include/runtime src/runtime **/thread_pool*` 为空；本次改动文件仅 v3 编译/执行侧 4 个既有文件 + 4 个新增文件 + CMake 纯追加 + 探针 + 两份文档。

## 未完成项
（无）

## 遗留风险
- 链级良态 ULP≤256 未达（office 真实权重 2848/2176；合成权重档 446 仅 detect_head 超门）：判为「数据幅度/相消 + 37 层链累积」敏感，非实现缺陷指标（max_abs 有约 2× 余量、回退档位级一致），但阈值属用户裁定，本轮未改
- 链级 fp16 max_abs 0.25 ≫ 5e-3（探针算子级 2.36e-3）：fp16 只能按「部分覆盖 + 算子级双参考」验收；链级需混合精度策略另立任务
- fp16 档各有 1 个节点 GPU 失败回退（未逐行归因）
- office 两前端 plan.nodes 各 37、全部走 GPU；GPU 输出 shape 依赖算子 set_shape，缺失时 CPU 镜像退化为 1 维（本机未触发）
- 构建共享 build 目录；本轮未遇 msbuild 占用，LNK1104/LNK1181 未出现

## 下一步建议
T10.3 实现轮收口：两条未达门（链级良态 ULP、链级 fp16 max_abs）待用户/lead 裁定口径；T10.4 把逐节点报告迁入 test_gpu_parity_* 并补显存三路。

---

# T10-gpu-exec-实现轮

生成时间：2026-11-20T14:19:28.697Z
> 会话：s-6be2ea3dcb

## 本轮目标
（未填写）

## 变更文件
- t10_3_gpu_exec.cpp 追加终输出对比（[OUT]）与最差三节点定位（[WORST-ABS]/[WORST-ULP]）
- gpu_backend.md §11.4/§11.5 回填终输出 max_abs（ONNX 4.959e-05 / JSON 5.7e-05 PASS）与最差节点（conv2d n03 2848、batch_norm n04 2847、detect_head n36 2688）
- plan §6 T10.3 涉及范围按实际落地改写（gpu_backends 而非扩 backends 的理由入文）

## 关键决策
- 终输出对比作为 headline：ONNX max_abs=4.959e-05、JSON 5.7e-05，均 ≤1e-4；memcmp≠0 属 GPU 档预期（不承诺位级），回退档仍 memcmp=0
- plan_hash 台账用改动后重链接的二进制复核全部四值：dc1972e3b1876bbb(test_plan_repro 4/4)、bb0067336ec62d80(test_frontend_onnx_parity 4/4 重建后 + 本探针两臂)、041c8bda42cf7007(run_yolov8 重链接后 ONNX/JSON 两入口)、9e329b572655bcbb(test_frontend_json 重建后 3/3)

## 验证方式与结果
补充证据（2026-11-20 22:10–22:20，全部在改动后的二进制上）：
[11] 终输出：`t10_3_gpu_exec.exe both` → ONNX `[OUT] outputs=1 bytes=4838400 max_abs=4.959e-05 判定(max_abs<=1e-4)=PASS`；JSON `max_abs=5.7e-05 PASS`。
[12] 重建后的回归用例：`test_frontend_onnx_parity.exe` → `[plan] json_hash=bb0067336ec62d80 onnx_hash=bb0067336ec62d80 json_nodes=37 onnx_nodes=37`、`[ PASSED ] 4`；`test_frontend_json.exe` → `[json] plan_hash(nofuse)=9e329b572655bcbb`、`[ PASSED ] 3`；`test_plan_repro.exe` → `[repro] plan_hash=dc1972e3b1876bbb`、`[ PASSED ] 4`；重链接的 `run_yolov8.exe`（22:09:48）ONNX/JSON 两入口均 `plan_hash=041c8bda42cf7007`。
[13] 最差节点定位：ONNX `[WORST-ULP] n03 conv2d 2848 / n04 batch_norm 2847 / n36 detect_head 2688`；JSON `[WORST-ULP] n36 detect_head 2176 / n32 batch_norm 1409 / n31 conv2d 1408`；对应 max_abs 均 ≤5.7e-05。
[14] `git grep -n "gpu_output_cache" -- src/AI/neural_network/v3 include/AI/neural_network/v3` → 无输出（exit 1）；`git diff --stat -- include/runtime src/runtime **/thread_pool*` → 空。

## 未完成项
（无）

## 遗留风险
- 同一 plan 连续两次 run_frame 为顺序路径；真正并发的 inflight>1 未实现（任务只要求确定性结论，已给）
- GPU 下载镜像逐节点各一次（37 次/帧）——单帧诊断形态；性能形态需在 T10.4 做「只在回退消费者处下载」的优化

## 下一步建议
等 lead 对两条未达门（链级良态 ULP、链级 fp16）裁定口径；quality round 可直接读本检查点 + gpu_backend.md §11 复跑。
