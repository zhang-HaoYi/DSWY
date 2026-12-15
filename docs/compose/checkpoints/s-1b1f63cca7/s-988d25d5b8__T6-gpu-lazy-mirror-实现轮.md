# T6-gpu-lazy-mirror-实现轮

生成时间：2026-11-22T09:11:27.570Z
> 会话：s-988d25d5b8

## 本轮目标
M1 惰性 CPU 镜像：GPU 中间张量不再逐节点下载（只物化 plan.outputs / 回退前输入镜像 / compare_per_node），输出逐字节不变，downloads 37→1。

## 变更文件
- src/AI/neural_network/v3/run/gpu_executor.cpp — 新增嵌套 FrameSlots（ready/cpu_ready/gpu_ready≡has_gpu_buffer(owner)/mirror_done）+ ensure_cpu_mirror（幂等、按 value 名、别名守卫）+ ensure_input_mirrors；GPU 成功分支只置 gpu_ready，仅 plan.outputs（或 eager 轨道）立刻物化并 ++deferred_nodes；!gpu_done 分支回退前先物化每个输入镜像（失败= V3R1015 + mirror_failure_nodes，不混 gpu_fail_fallback_nodes）；新增 op_gpu_path_never_needs_cpu_input 显式白名单（13 键，含 _channel_slice/_elementwise_add；白名单外 conservatively eager）；ctor 解析 eager 有效档（compare_per_node > env MYLIB_V3_GPU_EAGER(0/1) > opts.eager_downloads）；CPU 回退写入换了主人的槽时清残留 GPU 缓冲（别名加固）
- include/AI/neural_network/v3/run/gpu_executor.h — GpuExecOptions 加 eager_downloads=false（含 env 与语义注释）；GpuFrameStats 加 download_bytes / lazy_mirror_downloads / deferred_nodes / mirror_failure_nodes（downloads 定义不变）；头注释增惰性镜像条目
- tests/ai/neural_network/v3/test_gpu_parity_fallback.cpp — append [LAZY-D1] office 37 节点 eager vs 惰性同 plan 同帧 memcmp==0 + 计数门 + 参考帧时；[LAZY-D2] pool×2+计划级 CPU 回退节点，验证回退前物化输入镜像且 memcmp==0；[LAZY-D3] 白名单外 activation 走保守分支；main 注册三档
- old/t6_gpu_lazy/ — REPORT.md、run_arm.ps1、runs/{eager1,lazy1,eager2,lazy2,eager3_f10,lazy3_f10,test_gpu_parity_fallback,regress}/（console.log + cpu.csv）

## 关键决策
- 就绪态用 ready + cpu_ready + gpu_slots.has_gpu_buffer() 三份（不新增 gpu_ready 数组：本来按缓冲判），另加按 value 名的 owner/mirror_done 防槽别名覆盖
- 只做消费者驱动的按需物化，绝不帧末批扫（plan.memory.slots 可别名复用）
- 回退前物化输入镜像；失败给独立 V3R1015 + mirror_failure_nodes，不混入 gpu_fail_fallback_nodes
- compare_per_node=true 强制 eager（诊断对拍语义不变）；eager_downloads + env MYLIB_V3_GPU_EAGER=0/1 供同二进制 A/B，env 只认 0/1
- 算子审计结论：白名单内 13 个算子的 GPU 成功路径都不依赖 in.cpu（形状优先 gpu.shape()，且 GPU 链产生方都 set_shape）；白名单外一律保持改前每节点下载
- 同一进程内两臂会话并存测得的帧时不可用（1.068），改为两臂顺序口径（0.602）并明确标注不作为性能证据

## 验证方式与结果
位级：test_gpu_parity_fallback exit 0 / ALL PASSED —— [LAZY-D1] memcmp=0、eager downloads=37 & download_bytes=69145600（=T5 台账）、惰性 downloads=1 & 4838400 & deferred=36 & lazy_mirror=0；[LAZY-D2] lazy downloads=1/lazy_mirror=1/deferred=2/cpu_nodes=1 且与全 CPU、eager 均 memcmp=0；[LAZY-D3] activation 路由 dx12、lazy_mirror=1、memcmp=0。性能（env 切档零重建、eager→lazy→eager→lazy、每跑独立 cwd）：3 轮比值 lazy/eager = 0.470/0.412、0.462/0.801、0.566/0.554（10 帧稳态档 0.554–0.566）；计数门全过：惰性 gpu_nodes=37/帧、cpu_nodes=0、fallback_nodes=0、downloads=1/帧；eager downloads=37/帧；[BENCH-V3-PLAN-EQ] equal=1、plan_hash=5952f002b21f1ab6 两臂六跑一致。回归：test_gpu_parity_ops exit 0（PASS=43/FAIL=0）、test_gpu_parity_fp16 exit 0、test_v3_acceptance（cpu 臂）exit 0、test_v3_acceptance --device dx12 exit 0（plan_hash=041c8bda42cf7007 同台账、gpu_nodes=37/帧、compared=111、max_abs=4.959e-05 同改前值、回退=0）。显存峰值：未测（bench 只有总 vram）。

## 未完成项
- V3R1015 未登记进 include/AI/neural_network/v3/run/executor.h:37-44 的错误码注释表（本轮范围限定三个文件）
- 文档未同步：docs/开发手册/ai/neural_network/v3/executor.md §9（错误码）、gpu_backend.md（downloads 37→1 口径登记 / MYLIB_V3_GPU_EAGER / 新计数）
- 显存峰值未测（需 bench 或 device 侧加峰值查询）
- 白名单外算子（activation 等）仍 eager，未逐行审计扩表

## 遗留风险
- 别名覆盖若被计划活值分析违反，会以 V3R1015/『拒绝物化』响亮失败而非静默错值 —— 需质量轮用非 office 计划抽验
- bench 窗口被其它进程占用 30–72% CPU：绝对值不可跨窗比较，只报比值；10 帧档比值 0.554–0.566 可能被 CPU 争用放大（下载路径 CPU 驱动）
- 白名单覆盖不了的算子/新图会退回每节点下载（收益缩水但不影响正确性）
- CPU 回退时清理换主人槽的残留 GPU 缓冲是本次附带的行为收紧（office 0 回退不受影响；A1/A2 回退用例位级仍 PASS）

## 下一步建议
质量轮独立验收：复核别名守卫与回退前物化（含计划级 CPU 节点、算子内部回退两条路径）、重跑位级与 bench 双对；随后补 V3R1015 错误码表与文档同步（下一刀 M2 命令批之前）。
