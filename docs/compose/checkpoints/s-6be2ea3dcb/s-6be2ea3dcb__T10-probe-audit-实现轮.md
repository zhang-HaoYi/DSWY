# T10-probe-audit-实现轮

生成时间：2026-11-20T10:33:53.425Z
> 会话：s-6be2ea3dcb

## 本轮目标
T10.0 前半段只读审计（任务号在工具侧登记为 T10，覆盖 T10.0）：核实设备能力查询入口、V3 13 键的 v1 GPU 实现有无、gpu_output_cache_ 在途踩踏、GL batch/fence 能力、MemoryPlan 与 buffer_pool 的显存路径、探针最小可行落点；不改生产代码。

## 变更文件
- 本轮只读，无文件变更（未写/未构建/未做任何 git 变更；仅 git status/log 只读命令）

## 关键决策
- 设备能力：唯一通用入口是 backend_registry::is_backend_registered + context_factory::select_backend + device::get_device_info/supports_feature；DX12 feature level/adapter 名/fp16/compute queue 均无通用查询（feature level 只在 dx12_context.h:898-914 局部打印，adapter 名仅 m_selected_gpu_name、device_info.device_name 为占位 "DirectX 12 Device"）⇒ G8 需新增 API，不是只改回退语义
- 13 键 GPU 实现：12 键有 v1 GPU 核（concat/detect_head 入口是 forward_multi_device 而非 forward_device），dfl_anchor 为编译期折叠无算子；conv_bn_silu 的 fp16 被显式拒绝（cbs_shader 无 fp16 变体），native fp16 只有 conv2d/dense（dense 仅 GLSL）
- inflight=2 踩踏：gpu_output_cache_ 为每实例可变成员且在 run_gpu_forward 入口清空、成功处覆写；V1/V2 靠每算子互斥+守卫内交接，V3 靠 forward_busy_ 同节点跨帧单飞行；当前 V3 全程无 GPU 调用（grep 0 命中）⇒ 今日不踩；T10.3 上 GPU 后必须用显式 GPU 槽/返回值传递，禁止读 gpu_output_cache_ 当帧数据
- GL 结论：需补 X（单帧 compute+fence 已具备：begin_batch/end_batch_submit/deferred/wait + glFenceSync/glClientWaitSync + 8 帧槽；缺在途帧并发验证（V2 明确 GL 帧级串行）、GL set_frame_count 不支持、队列层无按帧在飞登记/跨队列衔接）
- 显存：MemoryPlan 是编译期逻辑槽，与 buffer_pool 无预分配关系；office 两前端不传形状 ⇒ 所有槽 dynamic、peak_bytes=0、arena_bytes=0，§7 第 5 条按 plan 取值必为 0，须改走 query_vram/buffer_pool stats/几何推算
- 探针建议：tests/ai/neural_network/v3/probe/t10_gpu_probe.cpp + option(MYLIB_T10_PROBE OFF) 守卫的 add_subdirectory，target 名 t10_gpu_probe，链接配方照抄 tests/ai/neural_network/CMakeLists.txt:2745-2767（test_op_parity_operators），无 add_test，cmake --target 定向构建

## 验证方式与结果
git rev-parse --short HEAD = d9425474；git status --porcelain 审计前 73 项、审计末 75 项（并行 vk 会话在写）；grep src/AI/neural_network/v3 与 include/AI/neural_network/v3 的 forward_device|run_gpu_forward|compute_context 全 0 命中；读码覆盖 include/rhi/context.h:55-358、device.h:29-192、dx12_context.h:175/826-844/898-990、dx12_device.h:341-402、fp16_env.h:73-127、dx12_shader.h:184-235、vk_backend.h:47-117、vk_device.h:187-281/379-383、multi_gpu.h:35-50、backend_registry.h:126-179、compute_shader.h:245-374/1318-1346/1744-1854、command_queue.h:318-405/588-702、gl_command.h:641-713、dx12_command_queue.h:87-468、buffer_pool.h:30-160、gl_buffer_pool.h:70-154、dx12_staging_buffer.h:524-679、exec_plan.h:99-147、compile.cpp:423-568/883-906、lower.cpp:149-251/333-362、executor.cpp:487-503/635/880-992/1010-1160、parallel_inference_engine.cpp:12-27/124-152/900-940、13 个 v1 算子头尾与 cpp 门禁行、memory_plan.md:47-65；office 640 几何推算（config+connections，脚本只算不落盘）得 plan 级单帧峰值 13,107,200B、两帧 26,214,400B；tests 树 test_gpu_*.cpp=31（tests/ai/neural_network=26）、shaders 头=15+fp16_select。

## 未完成项
- 未跑任何探针/未构建（本轮只读；且沙箱与纪律禁止构建），§7 第 1/2/6 条缺实测数据
- 未验证 DX12 真实 feature level/fp16 DXC 可用性（需运行探针）
- 未验证 GL 在途帧并发正确性（需运行探针）
- 未与并行 vk 会话协调工作区基线（其改动仍在写入）

## 遗留风险
- 工作区非干净基线（75 项未提交，含 6 个 rhi 头与 CMakeLists），且并行 vk 会话持续写入：审计结论以当前脏树为准，plan §9 行号已漂移
- VK 已从占位推进到真实后端（vk_backend.h:107-117），C9「vk 失败不回退直接抛」（context.h:325-353）+ auto 候选 Win={dx12,vulkan,gl}（context.h:298-303）：DX12 失败时 AI compute 可能落 VK 或抛异常穿出 compute_context::initialize（未捕获），GL 次选被 vk 挡在前面；与 G4/§4 描述冲突
- executor 多输入节点走 forward_multi（executor.cpp:972/1156），T10.3 若只按「固定 forward(Tensor)」设计会漏掉 concat/detect_head，GPU 入口必须是 forward_multi_device
- office 计划 memory peak=0（无形状传播），按 plan 估算显存会得到 0；buffer_pool stats 的 bytes=free+pending 不含活跃缓冲，不能当峰值
- AI 批处理在 DX12 也用软 gl_submitter（compute_shader.h:1752 + command_queue.h:608-609），dx12_submitter 只在 tests 使用：方案中「GL 与 dx12_submitter 的差距」口径需修正

## 下一步建议
T10.0 后半段：按报告第 6 节落 t10_gpu_probe（option 守卫、非 ctest、--target 定向构建），优先做设备矩阵与 13 键 fp32/fp16 对拍，其次显存实测；GL 结论（需补 X）与 VK/C9 现状交 T10.1 定稿裁定。
