# T6-docs-and-batch-修复轮

生成时间：2026-11-22T10:29:13.713Z
> 会话：s-988d25d5b8

## 本轮目标
修完 T6 质量轮 docs-and-batch 的 8 个必修项：parity 文件表口径、executor 190–205 实测口径、mirror 三处计入、§4 补 T9_INLINE_INTRAOP_HW、V3R1016 登记（头表+executor.md §9）、gpu_backend 补命令批负结果小节并改「命令批未做」、test_gpu_parity_fallback 批 env 隔离、REPORT.md fp16 flush 归因。

## 变更文件
- docs/开发手册/ai/neural_network/v3/parity.md:144 — 「文件 2/3/5」→「文件 2/5」，并明写文件 3（test_intra_op_parallel.cpp）当前 16/0 恰等于 T4 修复轮全部贡献、不能算超出
- docs/开发手册/ai/neural_network/v3/parity.md §4 — 新增 T9_INLINE_INTRAOP_HW=<int> 说明（缺省 160、需与 T9_MEASURE_INLINE_INTRAOP=1 联用、160/320/640 门），使 §8 的「本页 §4 新增该参数化开关」引用成立
- docs/开发手册/ai/neural_network/v3/executor.md:290 — 「约 190–205 ms」改为 AB2 实测口径「i=1 四跑 185.0/199.4/206.2/238.4 ms、中位 202.8」并注明来源 §2
- docs/开发手册/ai/neural_network/v3/executor.md §9 — V3R1015 行补「三处计入」；新增 V3R1016 行（GPU 命令批帧末显式 end_batch_submit 失败、该帧不下载 outputs；frame_batch 析构兜底/显式关批先清 active/兜底错误被丢弃/begin 被拒不抢批）
- include/AI/neural_network/v3/run/executor.h — 错误码注释表 V3R1015 补三处计入，新增 V3R1016 条目（与 executor.md §9 同口径）
- docs/开发手册/ai/neural_network/v3/gpu_backend.md §11.6 — 物化表新增「调 GPU 前保守物化」「收输出物化」两行（原只有回退前），mirror_failure_nodes 定义改为三处之和，lazy_mirror_downloads 定义同步补三处
- docs/开发手册/ai/neural_network/v3/gpu_backend.md §9.3/§11.6⑥ — 「命令批未做」改为「已试验、整帧负结果、默认关闭」，并指向新 §11.7
- docs/开发手册/ai/neural_network/v3/gpu_backend.md 新增 §11.7 — 命令批 T6 M2：MYLIB_V3_GPU_BATCH/batch_kernels 缺省 false、[BATCH-D1] 两档位级、[BENCH-V3-GPU-BATCH] 字段、同窗 on/off 2.034/2.319 与 1.908/2.046（窗口 B 干扰强只支持方向）、根因（批内中间缓冲不可复用、150–170 个、显存 506.5→951.2/1228.4 MB）、子批 K=4 157–168ms/0.85–0.93× 明确标为探索性推断不得作验收数据、V3R1016、测试隔离说明
- tests/ai/neural_network/v3/test_gpu_parity_fallback.cpp — 新增 clear_batch_env_for_test() 并在 main 入口清除 MYLIB_V3_GPU_BATCH、打印 [FALLBACK-ENV] 取证行（测试隔离；批档只由 GpuExecOptions::batch_kernels 决定）
- old/t6_gpu_batch/REPORT.md §1 — fp16 flushes=3 归因由「2 输入+1 输出」改为「3 个输入镜像各 1 次 flush；输出在 end_batch_submit 之后下载不计 flush」

## 关键决策
（无）

## 验证方式与结果
构建：cmake --build build --config Release --target test_gpu_parity_fallback（串行定向，成功；pre-existing C4240/C4244 警告）。运行两档均 exit 0 / ALL PASSED hard_failures=0：①不设 env（日志 %TEMP%\t6_fix2_parity_nobatch.log）：LAZY-D1 memcmp=0、downloads eager 37 vs lazy 1、deferred=36；LAZY-D2/D3/D4 PASS；BATCH-D1 fp32 off 37/1/0/0/0、on 37/1/1/1/0、memcmp=0、flushes=0；fp16 off/on gpu_nodes=36 downloads=3、on flushes=3。②MYLIB_V3_GPU_BATCH=1（日志 %TEMP%\t6_fix2_parity_batch1.log）：[FALLBACK-ENV] 批 env=1 ⇒ 测试内已清除；D1/D2/D3/D4 全 PASS，BATCH-D1 两臂正常对拍（不再 SKIP）且 PASS，ALL PASSED。自查 grep：docs 内「190–205」「文件 2、3、5」「命令批未做」均 0 命中；V3R1016 在 executor.h 注释表与 executor.md §9 各 1 条同口径。开工/收工 git status --porcelain 均 136 行（未新增/删除任何文件；本次仅改已修改文件 + 未跟踪的 old/t6_gpu_batch/REPORT.md），终止快照 SHA256 97D5EDA786C1E9046AB7FFDBF4DB64FE640E8F4FF1ECF7D4A96D0455E63DF18F；未回滚/暂存/清理任何用户改动。

## 未完成项
- gpu_executor.h 顶部/字段注释仍把 lazy_mirror_downloads 写作「回退前为输入槽补镜像 + 帧末兜底」、mirror_failure_nodes 写作「回退前物化失败」，未列「调 GPU 前保守物化」（该文件不在本轮允许改动面内，仅手册已补全）
- V3R1016 与 mirror_failure_nodes>0 仍无失败注入用例（只做 RAII 代码走查 + D4 成功帧恒 0）
- 子批 K=4 无原始探针日志（runs/dbg* 为空），未重取同窗 A/B，仍属探索性方向
- 方案 2026-11-21-v3-executor-perf-profiling.md §8.1 仍写「T4 恰 4 文件」，本轮未改方案文件

## 遗留风险
- 测试隔离采用「main 入口删除 MYLIB_V3_GPU_BATCH」：该进程内无法再验证 env 覆盖语义（BATCH-D1 的 env 覆盖 SKIP 分支因此不再触发，保留作防御）；这是测试隔离的取舍，已在 gpu_backend §11.7 ⑦ 登记
- gpu_backend §9.3/§11.6⑥ 的 2× 结论仍只具方向性（窗口 B 强干扰），文档已写死限定

## 下一步建议
父会话可进入下一轮质量复验（只读）：核对 8 个必修项落点与两档测试日志；后续若继续 M2 需独立设计轮（子批先补探针日志+同窗 A/B+位级门）。
