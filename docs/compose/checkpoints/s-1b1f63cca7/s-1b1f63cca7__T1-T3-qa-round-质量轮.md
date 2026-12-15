# T1-T3-qa-round-质量轮

生成时间：2026-11-21T13:00:57.588Z
> 会话：s-1b1f63cca7

## 本轮目标
只读复核 T1 rhi timestamp 与 T3 bench GPU 臂

## 变更文件
- 无代码改动（只读轮）

## 关键决策
- T1 判定=通过（签名/零后端依赖/DX12 真实 query/关闭态零开销/回归全部自测复现）；但 collect 帧内 allocator 复用为真实正确性缺陷，需 T2 接线前修
- T1 关键事实：方案文件内不存在逐字签名契约，实现者“与方案逐字一致”不可证——实际契约由 T1 自定并经 T2 适配层对接（T2 用 __has_include + 函数指针 sink 适配，未发现错配）
- T1 关键事实：fence 埋点在 HEAD 中本来就无条件存在，本次仅用 #if 包裹既有调用点（纯追加 +N/-0），缺省 MYLIB_PERF_FENCE_STATS=1 ⇒ 缺省构建行为不变；零开销需显式 -D...=0，实现者自述与事实相符
- T1 关键事实：install_perf_timeline 只在 DX12 register_backend 内、且受 MYLIB_PERF_TIMELINE 门控；GL/VK 返回 null 的自述属实，但成因非“后端未接”而是“编译期开关未开（缺省 OFF）”，DX12 在缺省构建下同样返回 null
- T1 观测者效应核实：每个 mark 额外 1 次 allocator Reset+List Reset+Close+ExecuteCommandLists（每次 mark 两条提交，begin/end 各一条），属真实观测者效应；但 v3 每节点本身即 submit_and_wait，故相对开销小；且该设施当前未被 v3 消费（get_perf_timeline 全仓 0 调用者），对 v3 逐节点计时当前影响=0
- T3 判定=通过。删除行恰 4 行且逐行命中白名单；8 项断言串计数与 HEAD 零差异；compare_per_node=false 为硬编码；--device rhi 真走 GpuExecSession（我方独立跑 200 帧 gpu_nodes=7400 cpu_nodes=0 fallback=0）；无 DX12 走 [SKIP]+77 不静默退化；只改 bench 一个文件
- T3 gpu_nodes=111/cpu_nodes=0 属实且合理：该臂 fp16=false（纯 fp32），历史 detect_head 回退记录属 fp16/训练语境，不构成矛盾；且 fallback_nodes 已把 gpu_internal_cpu_nodes 计入仍为 0
- T3 窗口漂移：三次 V3-manual frame_p50=106.977/294.879/168.257 与实现者自述一致；我方独立跑得 233.479，漂移至 2.76×。绝对秒数不可用，但 gpu_nodes=37/帧恒定 + device=dx12 属结构性不变量，存在性证据成立

## 验证方式与结果
（未填写）

## 未完成项
（无）

## 遗留风险
（无）

## 下一步建议
修复轮：1) collect/帧内 allocator 复用正确性；2) 头部行数与 FENCE_STATS 缺省口径的文档口径裁定；3) T2 接线前后需重测 GPU 时间轴端到端
