# T6-c2f-composition-probe-实现轮

生成时间：2026-11-22T07:41:22.501Z
> 会话：s-988d25d5b8

## 本轮目标
给 C2fOperator::forward（CPU 路径）加 env 门控（MYLIB_C2F_PROFILE=1）的只读计时探针，测出 c2f 内部 conv/BN/SiLU/chunk/add/cat 的墙钟构成，判定 640/160 两档下 c2f 是 GEMM 主导还是内存/拷贝主导，并给出下一刀建议。不改数值、不改顺序、不动 GPU 路径与头文件。

## 变更文件
- src/AI/neural_network/operators/c2f_operator.cpp：+<chrono>/<cstdio>/<cstdlib>；匿名命名空间新增 C2fProfAccum（thread_local）、c2f_prof_enabled()（static const bool 读 env，未设恒 false）、C2fProfTimer（disabled 时构造不读 steady_clock）；run_chain 内对每个子算子 forward 外层按 op->type() 分类累计 conv/batch_norm/silu/other（非 prof 分支保持原单行调用）；forward 内计 chunk(:386)/add(:408)/cat(:425) 与 c2f 总时长，每次 forward 一行 fprintf(stderr) 打印；未设 env 时零时钟读取、零输出、张量路径逐字不变
- old/t6_c2f_logs/：runs/c2f_640、runs/c2f_160、runs/c2f_160_noenv、runs/c2f_640_rep2（stdout/stderr/cpu_pct）、analyze_c2f.py、aggregate_out.txt、conv_flops.py、conv_flops_out.txt、composition_report.md（新增全部未跟踪文件，未改其它源码/CMake/文档）

## 关键决策
- 计时用 thread_local 累加器 + 静态 bool 开关：单线程串行链下无锁、无跨线程污染；disabled 时 C2fProfTimer 不构造 t0，避免任何 steady_clock 读取
- 计时粒度落在 run_chain 的逐算子 forward 外层（op->type() == conv2d/batch_norm/silu），不侵入各算子内部，保证只读且不改算子行为
- Node 映射用 config 的 in_channels × 实测 H 唯一配对（c2f_1..c2f_8），避免对 graph 顺序的假设；192@80 与 192@40 的 out 通道分配不影响 CO²HW 拟合（两者组合值相同）
- 结论只依赖占比与结构（受窗口漂移 ±10% 影响小），绝对毫秒仅作参考并标注误差带
- BN 机制定为「高-」强度：代码结构 + 跨 16 组合恒定 ns/次双证，无采样级确认

## 验证方式与结果
构建：串行 cmake --build build --config Release --target mylib_ai_neural_network（成功，仅 compute_shader.h 既有 C4240 警告）→ --target bench_inference_v1v2（成功，LTCG 重链接）。运行：640 → c2f 每帧 1930.621 ms（57 帧 × 8 节点，456 行），占 frame_p50 75.4%（V1 2559.771）～80.8%；构成 conv 115.048（5.96%）/bn 1771.729（91.77%）/silu 31.957（1.66%）/chunk 1.431/add 0.928/cat 2.837（合计 0.27%）/未归属 6.690（0.35%），conv vs 非 conv = 5.96% vs 94.04%。160 → c2f 116.846 ms，conv 9.772（8.36%）/bn 105.018（89.88%）/silu 1.587（1.36%），占 frame_p50 71.1%～76.8%。机制：BN 归一化循环访问次数 ΣN·C²·H·W 与实测 16 组（8 节点 × 2 档）拟合，恒定 3.0–3.4 ns/次（640 3.218、rep2 2.948、160 3.052），对应 batch_norm_operator.cpp:208-219 的 for(c) × for(idx) + (idx/spatial)%C 过滤；反证：8 节点元素数差 12 倍而 bn 耗时持平（206.751–253.344 ms），每元素成本模型被否决。带宽：BN 95.85 MB/1771.729 ms = 0.0541 GB/s（160：0.0570 GB/s），为单线程 DRAM 上限（20–30 GB/s）的约 0.2% → 非内存受限。判定：GEMM 主导（conv 32.36 GFLOPS、仅占 6.0%）否决，内存/拷贝主导（chunk+add+cat 0.27%）否决，BN/SiLU 标量元素级算子主导（93.43%）成立。行为不变：160 不设 env 的对照 stderr 0 字节、exit 0、帧带 148.823–152.334 ms 与开 env 同带。收尾 git status 对比开工基线（118 行 / SHA256 99C77069…）只多 M c2f_operator.cpp 与 ?? old/t6_c2f_logs/，共 120 行，未回滚/暂存/清理用户改动。

## 未完成项
- 按 §7 落地第 1 刀：改写 batch_norm_operator.cpp:208-219 的逐通道 × 全元素扫描为通道连续遍历/向量化（预期单线程即可把 BN 从 1772 ms 压向个位数 ms）
- 落地后再评估 conv→BN→SiLU 融合与并行 BN/SiLU（当前形态下并行化只是给 O(C·N) 循环乘 16）
- cpu 采样缺口：160 两档、640 run1 无 CPU 数据（typeperf 传参问题），如需窗口质量可补 CIM 采样复跑
- c2f 体内 cached_flows_ = flows 每帧深拷贝（6.690 ms/帧，0.35%），可选改为 move/按需缓存

## 遗留风险
- CPU 采样只覆盖 c2f_640_rep2：typeperf 经 Start-Process 传参时计数器名被空格拆开导致前三次运行无 csv；改用 CIM 采到 640 rep2（n=96，mean 6.4%，max 25%），160 两档无采样
- 绝对值有 ±10% 级窗口漂移（640 跑两次 c2f 合计 1930.621 vs 1745.730，−9.58%），占比稳定（BN 89.88/91.77/92.97%），故只报结构结论
- 探针自身开销 ≤9% 量级且与窗口漂移不可分离（160 有/无 env p50 差 +2.17%~+9.06%），绝对帧时间读数需带误差带
- c2f_prof_enabled 用 static const bool 缓存 env，进程内改 env 无效（探针可接受）
- 同线程嵌套 c2f 会互相累加（本图不存在）；跨线程并行各线程独立计数
- 未做任何优化，§7 的 185×/370× 与 792.8 ms 帧下界均为上界推算，非实测

## 下一步建议
父会话按 §7 第 1 刀下达优化任务：优先修 BN 的 O(C·N) 归一化循环（单线程、无新依赖、不改数值语义），用同一探针复测 c2f 构成验证 BN 占比与 c2f 每帧毫秒下降；探针留在 c2f_operator.cpp（env 门控，未设时零开销），后续优化轮可直接复用。
