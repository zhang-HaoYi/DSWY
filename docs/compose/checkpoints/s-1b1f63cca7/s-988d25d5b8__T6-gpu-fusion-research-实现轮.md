# T6-gpu-fusion-research-实现轮

生成时间：2026-11-22T08:43:58.518Z
> 会话：s-988d25d5b8

## 本轮目标
只读调研并交付 GPU 逐节点开销归因 / 驻留改造可行性 / IR 融合（pass_fusion）可行性 / 排序建议 的设计报告 old/t6_gpu_design/GPU_FUSION_DESIGN.md

## 变更文件
- old/t6_gpu_design/GPU_FUSION_DESIGN.md — 新增设计报告（225 行，7 节 + 附录）；只读调研产物，未改任何源码/CMake/测试
- 无源码改动：git status 仅新增 old/t6_gpu_design/ 与本检查点

## 关键决策
- 归因结论：195.7 ms 中 Σnode_wall=185.4（94.8%）、算力 ≤5 ms；D2H 65.9 MB 推断占 40–60 ms，100+ 次内核 submit_and_wait 推断占 60–100 ms
- GPU 中间张量已经是驻留的（gpu_slots + share_buffer），改造本质是『别每节点刷 CPU 镜像』⇒ 惰性 ensure_cpu_mirror，downloads 37→1，零数值变化/零 plan_hash 变化
- 融合是双门：必须在 bench/demo 装配处注册融合规则 + 设 enable_fusion=true；只翻开关会静默无效
- 注册融合规则会改 rule_set_version ⇒ 该进程所有计划 plan_hash 变（不仅融合计划）——台账重录要求比原设想更强
- 排序：先驻留（−20~30%，零数值变化）→ 再命令批 → 最后 IR 融合（−13%，非位级 + fp16 冲突 + GPU 融合核无 bench 史）
- 新发现风险：conv_bn_silu GPU 核硬拒 fp16 输入（conv_bn_silu_operator.cpp:338）与 demo 缺省 mixed_precision=true 冲突；且融合权重每次前向重折/重传（:375-427，无 version 缓存）

## 验证方式与结果
未构建、未跑 bench（本轮为只读调研）。证据全部来自既有日志/CSV 与源码行号：(1) downloads=37 调用点 gpu_executor.cpp:430-432，uploads 计数器无 ++（dead counter）；(2) 每节点 submit_and_wait：compute_shader.h:240/819 + dx12_perf_timeline.h:44，且 v3 目录 grep begin_batch 为空；(3) 下载三段式 + 每次 fence：dx12_device.h:663-725；(4) 跨尺寸回归由 T5_tables/op_table_gpu_manual.csv 37 行复算（silu 0.94 ms/MB、bn 0.74、concat 0.59、upsample 0.49，截距 0.06–1.83 ms）；(5) 37 行 download 求和 = 69,145,600 B = T5_evidence.md:208 的 D2H 值，复核一致；(6) 融合 37→23 双源（frontend_json.md:100 + parity.md:193）；(7) enable_fusion 仅测试设置、bench/demo 未设，且 ensure_builtin_fusion_rules 只在 4 个测试调用；注册规则即改 snapshot（registry.cpp:266-280）⇒ 全进程 plan_hash 变。

## 未完成项
- M1 驻留改造未实施（本轮只读）
- 命令批（begin_batch/end_batch_submit）收益未实测
- 融合 arm 的 bench 装配与 fused plan_hash（bench budget=2 + 融合规则）未知，需实测
- BN 修复后的全帧逐算子 CPU 表缺失，融合 CPU 收益只能按元素数×带宽推断（−20~−27 ms）
- c2f 各节点的 n/shortcut 未从配置核实，内部 kernel 数只给 13–18 区间

## 遗留风险
- GPU 时间轴恒空（裁定 D）⇒『在算还是在等』无直接证据，所有拆分均为跨尺寸回归推断
- lazy 下载会新增一档失败态：回退前物化 CPU 镜像失败 ⇒ 需独立错误码，不得混入 gpu_fail_fallback_nodes
- downloads 从 37→1 会推翻 T5 台账字面值（需登记为『语义未变、数值随实现改进』）
- 融合整网 max_abs 3.8147e-05 超单组 2e-5 ⇒ 默认开启需用户裁定整网阈值，不是技术缺陷
- 融合 + fp16 的交互未实测：可能有若干 CBS 节点回退 CPU（推断）

## 下一步建议
父会话按 §4 选刀：建议先落 M1（gpu_executor.cpp 惰性下载 + 双态就绪 + downloads 计数门 + eager/lazy 输出 memcmp 用例），预期 office@640 downloads 37→1、frame p50 195.7→~135–155 ms；M2 命令批用 diagnostics::note_batch_flush()==0 作判据；M3 融合先只做 bench 的 fusion arm（不改缺省、打印 fusions 数/节点数/plan_hash/max_abs）。
