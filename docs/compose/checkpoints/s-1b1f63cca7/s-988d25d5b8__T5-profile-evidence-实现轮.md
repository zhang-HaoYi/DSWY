# T5-profile-evidence-实现轮

生成时间：2026-11-22T06:15:08.703Z
> 会话：s-988d25d5b8

## 本轮目标
用 T2 性能调试层（MYLIB_V3_PROFILE）在 office@640 上做 T5 取证：量化观察者效应（on/off 交错比值），产出逐算子表(37 节点)/并发度分布/投递分布/帧级分段、CPU 与 DX12 单帧 p50（含窗口质量），判定阶段 1 方向门带位，给出下一批候选优化面排序；收尾必须把开关回滚为 0 并重建（OFF）。

## 变更文件
- include/AI/neural_network/v3/run/profile_switch.h:18 —— 唯一源码改动：`#  define MYLIB_V3_PROFILE 0` → `1`（Step2 取证）→ 回 `0`（Step4 回滚）；开工/收尾 SHA256 均 BACC50E539D0DDCDE613BE475279631C6E0221DD657477A43B743BDF1FCF13A6，逐字相同
- old/t5_logs/env_step0.txt —— 开工环境（git 82e522c1、CPU 9955HX 16C/32T、电源 Silent、开关哈希、bench exe 3957760B@12:53）
- old/t5_logs/run_bench.ps1 —— 每次运行封装：typeperf \Processor(_Total)\% Processor Time -si 1 后台采样 + 运行前后 bg CPU + exe sha + git status 窗口校验 + 独立 cwd
- old/t5_logs/runs/{off_cpu_1,off_cpu_2,off_cpu_3,off_gpu_1,off_smoke,on_cpu_1..4,on_gpu_1,on_gpu_2}/ —— 每次运行独立 cwd：console.log/console.err.log/meta.txt/typeperf.csv，ON run 另有 v3_profile.{json,csv} 与 v3_profile_frames.csv
- old/t5_logs/T5_tables/*.csv（13 个）—— op_table_cpu_manual(37 行)/op_by_opkey_cpu/op_table_gpu_manual/op_by_opkey_gpu/concurrency_hist/concurrency_pool_nodes/effective_parallelism_cpu/dispatch_distribution_cpu/frame_segments(_gpu)/bench_p50_matrix/observer_effect_ab/window_quality
- old/t5_logs/T5_evidence.md —— 取证报告（20.4 KB，口径 + 表格 + 门带位 + 优化面排序 + 未完成/风险）
- old/t5_logs/analyze.py|analyze2.py|analyze3.py —— 分析脚本（只读日志/CSV）

## 关键决策
- 取证口径：不按 frame 号去重，按 (node, op_key, path) 聚合；同一 frame 号出现两次 = V3-manual / V3-ONNX 两个前端（第 1 次出现归 V3-manual）
- 观察者效应用「相邻交替对」的 frame_p50 比值（pair1 1.0089 / pair2 0.9436），绝对秒数只作参考；明确写「含编译差异+运行时插桩成本，不是纯插桩成本」
- 并发度结论严格按裁定 C 写成「pool 7 节点内块全部并发（peak==dispatched 7/7）」，不写「池未被用满」；另补一个与池无关的量化口径「有效并行度 = Σ(dispatched×task_ms)/frame_ms ≈ 1.0」来说明串行化来源
- 门带位只报数（C12）：CPU 带外、DX12 带内，不判 FAIL；同时给同窗相对值（V3man/V1、v3manual_lat_over_v1）作为可跨时间窗引用的口径
- 优化面排序按「占帧比 × 是否并行 × 证据独立来源数」：①c2f 节点内并行（73.2%、inline/peak=1、并行度 0.998）②BN+SiLU(+concat) 执行期融合（CPU 17.9%、GPU 20.0% 两侧一致）③GPU 逐节点同步/驻留（有计数无时间证据，证据强度中）④隐式 GEMM 证据不足暂列候选
- GPU p50 归一化占比用各 run 自身 V3-manual 帧均值（215.38/611.31 ms）而非 p50，使 37 节点占比合计 99.7% 自洽；CPU 仍用 p50 分母，逐行合计 100.7%，差异原因写进报告脚注
- 窗口质量统一用 typeperf 后台进程自动采样（off_cpu_1 早期用 CIM 法，已注明），并记录运行前后 bg CPU 与 git status sha 双重校验

## 验证方式与结果
【构建命令原文（串行，每次先 Get-Process msbuild,cl,link,cmake）-ErrorAction SilentlyContinue 等待为 0】cmake --build build --config Release --target mylib_ai_neural_network_v3_executor → cmake --build build --config Release --target bench_inference_v1v2（ON 后重建一次、回滚后再重建一次，共 4 次构建，均成功，仅有既存 rhi/compute_shader.h C4240 与 onnx_proto C4244 警告）。未用 ALL_BUILD/--clean-first/-D，未传 sandbox_permissions，无 LNK1104/LNK1181。
【运行命令原文（cwd = old/t5_logs/runs/<run>）】bench_inference_v1v2.exe --graphs office --tiers latency --latency-frames 5 --frames 5 --rounds 1 --warmup 10 --round-warmup 2 --interval-us 0；GPU 臂追加 --device rhi 且 latency-frames 3 --frames 3。ON 臂用同目录副本 bench_v3prof_on.exe（Step6 已删除）。全部 11 次运行 exit=0。
【灵敏度正/负对照】ON exe（4,004,864 B, sha B4C784BE…3344）strings：`v3_profile.json`=1、`v3_profile.csv`=1、`v3_profile_frames.csv`=1、`[v3-profile] rows=`=1；OFF exe（3,957,760 B）全部 0 命中。
【观察者效应（相邻交织 A/B，同参数，同进程 V3-manual frame_p50）】pair1 off_cpu_2 2305.790 → on_cpu_3 2326.273 = 1.0089；pair2 off_cpu_3 2444.416 → on_cpu_4 2306.557 = 0.9436；均值 0.9762、范围 0.9436–1.0089（±6%）。同构 OFF 三跑自身散度 2292.9→2444.4（+6.6%）⇒ 插桩成本不可分辨，|比值-1|<6% 只作上界；该比值含编译差异（两个 exe）不是纯插桩成本。
【CPU 单帧 p50（office@640 latency5）】ON 4 次 V3-manual：2420.545 / 2184.686 / 2326.273 / 2306.557（均值 2309.5 ms）；OFF 3 次：2292.855 / 2305.790 / 2444.416（均值 2347.7 ms）。同进程 V3man/V1 = 1.0145 / 0.4807(污染) / 0.9975 / 1.0292 ⇒ 可靠区间 0.98–1.03（V3 CPU 臂相对 V1 无收益）。
【DX12 单帧 p50（latency3，device=dx12，输入 640，未触发 77/SKIP）】off_gpu_1 272.539；on_gpu_1 195.688；on_gpu_2 592.134（污染窗）。同窗比值 v3manual_lat_over_v1 = 0.914 / 0.646 / 0.666（稳定），v3onnx 0.621/0.656/0.594。计数两 ON run 相同：gpu_nodes=37/帧、cpu_nodes=0、fallback=0、single=32、multi=5、downloads=37/帧、frame_uploads=0、zero_gpu_frames=0；帧级传输恒定 H2D 8,410,112 B / D2H 69,145,600 B。
【逐算子（CPU，V3-manual，4 次 ON 平均，37/37 节点）】前三热点：node10 c2f 259.886 ms=11.25%、node14 c2f 236.582=10.24%、node6 c2f 232.976=10.09%（合计 31.58%）。按算子：c2f 8 节点 1691.5 ms=73.2%、batch_norm 7 节点 412.6 ms=17.9%、sppf 4.20%、detect_head 4.11%、silu 0.57%、conv2d 0.49%、upsample 0.13%、concat 0.08%（逐行合计 100.7%）。
【并发度（裁定 C）】直方图 peak_max=1 → 31 节点，=2 → 6 节点。inline 30 节点占逐算子 wall 总量 99.5%（2314.1/2325.3 ms）；pool 7 节点（全 conv2d，dispatched 1–2 块）peak==dispatched 为 7/7、peak<dispatched 为 0 ⇒ 仅能说「该节点内块全部并发」，不宣称池未用满。另给量化口径有效并行度 = Σ(dispatched×task_ms_mean)/frame_ms = 0.9999/0.9988/0.9957/0.9986 ⇒ CPU 臂整帧并行度≈1.0（单核串行）。
【投递分布】每帧 dispatched=43（frames.csv 全 14 帧）= 30 inline + 6×2 + 1×1；pool task_ms p50=p90：0.799/1.133/1.263/1.513/2.186/4.318 ms；池承担帧时间 0.48%（11.24 ms）。
【帧级分段】CPU：frame_ms − Σwall = 12.2–20.9 ms = 0.49–0.89%（逐算子 wall 解释 99.1–99.5% 帧时间）；GPU：0.77/2.01 ms = 0.37%/0.35%。
【阶段 1 方向门带（C12 只报数）】CPU 2309.5 ms > 1.5 s ⇒ 带外（高出下沿 54%）；DX12 195.7 ms（干净窗）/592.1 ms（污染窗）< 1.0 s ⇒ 带内。相对基线 3.08 s：CPU≈0.75×、DX12≈0.064×（跨窗参考值）。
【窗口质量】11 次运行全部有 4–50% 第三方 CPU 波动；typeperf mean：on_cpu_1 14.9（max 36.7）、on_cpu_2 20.4（max 53.2）、off_cpu_2 16.1（运行前 bg 49%）、on_cpu_3 12.5、off_cpu_3 15.0、on_cpu_4 15.1、off_gpu_1 24.9、on_gpu_1 19.1、on_gpu_2 35.5（bg 20.7/22.7）、off_smoke 23.1；off_cpu_1 用 CIM 法 mean 7.1（已在报告注明方法差异）。每次运行前后 git status SHA256 未变（窗口内无并行写入）。
【Step6 收尾】bench_v3prof_on.exe 已删除（Test-Path=False，同目录仅剩 bench_inference_v1v2.exe 3,957,760B@13:57:44 sha 99AF2FC8…9EF8 + 既存 bench_stateA/B）；profile_switch.h:18 = `#  define MYLIB_V3_PROFILE 0`，SHA256 = 开工值逐字相同；主 bench OFF strings 全 0 命中；off_smoke（latency 2）exit=0、console.err.log 0 字节（OFF 不产 profile 文件）。
【最终 git】82e522c1；git status --porcelain = 113 行 / sha 4b54e440…5bef；扣除本任务 `?? old/t5_logs/` 后 = 112 行 / sha 02a0b0f9…79d5，与开工基线 111 行/77b7566c… 的差异恰为用户并行新增 `?? examples/数据集标注/`（非本任务，未读未改未暂存）。build/ 全在 .gitignore 内（git status build/ 为空）。未清理 old/t4_* 等既存日志。

## 未完成项
- 观察者效应只拿到上界（|on/off−1|<6%）：噪声底大于效应量，未做 ≥10 次相邻交替取中位，未取得确定性插桩成本数字
- 未跑 --input-hw 160 回退臂：640 下 DX12 可用（available=1、exit=0），未出现 SKIP/77，按协议不需要
- 测试 test_v3_profile_layer 未运行（T5 口径不依赖；T2 硬门已在第 2 棒闭环）
- 开发手册同步（docs/开发手册/ai/neural_network/v3/{executor.md,gpu_backend.md,parity.md}）不在本轮范围，未做
- GPU 侧「在算还是在等」无证据（裁定 D，timeline 恒 []、attach_rhi_timeline() 0 调用者），只能给 frame_ms/downloads/字节计数
- profile 输出未提供逐行控制台行（[v3-profile][row]/[frame]/[gate]），实测本实现只写汇总行到 stderr；方案 §6 前置条件 4 的描述与实现不一致，已在报告 §10.3 记录，待父会话裁定是否改方案口径或补控制台行

## 遗留风险
- 无干净窗：11 次运行背景 CPU 4–50% 波动，on_gpu_2 与 off_cpu_2/off_cpu_3 出现 3× 量级失真（V1 4544.5 ms、V3-ONNX 3773.4 ms、GPU 592 ms）。所有绝对值不可跨时间比较，只能引用比值；已在表格内逐项标注
- 观察者效应比值含编译差异（两个 exe：99AF2FC8…/B4C784BE…，体积差 47 KB），不能当作纯插桩成本；且方向为「ON 略快 2.4%」，纯属噪声，不得据此声称插桩无成本
- profile 层 begin_node_pool 在 drive_locked 锁内做 make_unique + 3 个 std::string + unordered_map 插入，registry_add 另持层互斥量；本次未观察到可分辨开销，但高并发 block 路径若被 T4 后续并行化放大，插桩成本可能上升，需在并行化后再复测 on/off
- CPU 臂有效并行度≈1.0 的结论来自 V3 inline 路径（30/37 节点 dispatched=1）——它是当前执行策略的产物，不是硬件或算子本身的性质；若 inline 策略变化（intraop 缺省翻转）该数字必须重取
- GPU 每帧 D2H 65.9 MB 的语义未完全确认（是否每节点取回中间张量）。69 MB/196 ms≈0.35 GB/s 远低于 PCIe 上限，故不能把字节量当瓶颈；若误按「传输是瓶颈」立项会打偏
- 帧号撞车（next_seq_ 实例级从 1 起）：本次按 (frame,node) 出现次序区分两个前端；若将来同进程同时开 CPU+GPU 双臂，两臂 frame 号会三重撞车，聚合会串行，必须先修 next_seq_
- 用户并行改动仍在进行（新增 examples/数据集标注/）；后续轮次若需重跑仍必须每次校验 git status sha 与构建进程，禁止 git checkout/stash/clean

## 下一步建议
父会话进入 T5 质量轮（独立验收）：核对 T5_evidence.md 与 T5_tables/*.csv 是否与 runs/*/console.log 原文一致（重点：37 节点表、前三热点 31.58%、有效并行度 0.998、门带位 CPU 带外/DX12 带内、观察者效应 0.9436–1.0089）、核对开关哈希与 OFF 重建状态（profile_switch.h=BACC50E5…、strings 0 命中、ON exe 已删）、核对窗口质量标注是否覆盖全部 11 次 run。质量轮通过后由父会话裁定两件事：①方案 §6 前置条件 4 的 `[v3-profile][row]/[frame]/[gate]` 控制台行描述与实现不符，是改口径还是补实现；②开发手册同步（executor.md/gpu_backend.md/parity.md）由谁做。T4 的 inline_intraop 缺省翻转裁定若采纳，则会直接放大 c2f 串行这一热点，届时需重跑本轮 A/B（并行化后必须复测 on/off 观察者效应）。
