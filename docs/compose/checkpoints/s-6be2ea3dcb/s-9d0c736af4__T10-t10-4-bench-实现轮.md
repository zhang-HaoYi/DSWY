# T10-t10-4-bench-实现轮

生成时间：2026-11-21T07:04:51.958Z
> 会话：s-9d0c736af4

## 本轮目标
T10.4 第 3 部分性能验收：按方案 §8 取两干净窗（office 官方命令，cpu/rhi 同窗交替 ×2 组）、落 [BENCH-ENV]/[BENCH-RATIO]/fps/e2e 与退出码；显存三路口径落盘；不改源码/文档/CMake、不挑窗、不改阈值。

## 变更文件
- build/t10_4_bench_env.txt（新）：电源方案轨迹、exe 重建前后 hash、并发构建时间线、常驻进程、逐窗臂时长/退出码/作废理由、bench 口径限制、显存三路
- build/t10_4_bench_summary.txt（新）：从 .out 原行解析四窗逐臂 fps/e2e_p50/p95、v3 比值、RHI/CPU 比值、VERDICT 原行
- build/t10_4_bench_w1/{w1_cpu_1..2,w1_rhi_1..2}.out/.err + window.log（作废：厂商软件自切 Silent）
- build/t10_4_bench_w1b/*（重做#1：看门狗回钉 12 次，但热漂移 1.8–2.1×，作废）
- build/t10_4_bench_w2/*（干净窗 A：300s 静置，臂 169/155/168/156 s，电源 1 次回钉）
- build/t10_4_bench_w3/*（干净窗 B：与 W2 同协议，臂 163/141/163/144 s）
- build/t10_4_bench_vram_probe.out/.err（既有探针 --child=vram 重跑，exit=0）
- bench_inference_v1v2.exe 定向重建（只此 target；未改源码/CMake）

## 关键决策
- 陈旧 exe（11-18，比库旧 3 天）按 acceptance.md §2.1 先例定向重建后才开窗
- 开测前电源为 Silent（非协议首选）→ 显式切 Turbo；W1 实测厂商软件自切 Silent ⇒ 按 §8 作废
- 从 W1b 起用 1.5 s 采样+回钉看门狗固定电源方案，回钉次数逐条登记（W1b 12/ W2 1/ W3 1）
- W1b 热漂移作废；W2/W3 加 300 s 冷却（≥60 s 协议下限之上，非挑窗）作为两干净窗
- 显存三路用既有探针 t10_gpu_probe --child=vram 重跑（bench 无 VRAM 输出）
- 测毕恢复原 Silent 方案

## 验证方式与结果
"W1 作废（cpu2 起点 powercfg=Silent，13:56/14:00/14:04 自切记录）；W1b 作废（latency V1 e2e_p50 235.7→312.6 ms、real V1 6.94→3.28 fps）；W2/W3 每臂前后 build_procs=none、电源采样全 Turbo、300 s 冷却后臂时长稳定 ⇒ 干净。W2 CPU：real V1 6.72/6.77、V2 15.63/15.54（2.327/2.294 FAIL≥2.5）、V3m 16.89/17.75（2.446/2.573）、V3o 17.57/17.65（2.544/2.558）、latency V1 6.71/6.67（e2e 148.4/148.9）、V3m 6.92/6.98（142.7/142.1，lat 0.971/0.967 PASS）；W3 CPU：real V1 6.99/6.99、V2 17.93/17.77（2.565/2.544 PASS）、V3m 19.30/18.92、V3o 18.93/17.80、latency V1 6.89/6.92（145.0/144.9）、V3m 7.19/7.15（138.7/139.3，lat 0.955/0.959）。RHI/CPU：V1 real 1.524–1.820×、单帧 latency e2e 0.497–0.625×（GPU 快）；V2 real 0.538–0.699×（GPU 慢）；V3 臂 device 恒 CPU（源码 :1411），RHI/CPU≈1.00。显存：before 16.46 MB→frame1 49.34→frame2 77.40→release 77.40；pool bytes 0→16.78→41.94→46.14 MB；实测/几何=32.88/7.8=4.2×。exe=31CD0973…（重建后），adapter=NVIDIA RTX 5060 Laptop GPU，driver=unknown(AMD Radeon 610M)。"

## 未完成项
- T10.4 门的两条待勾选项由 lead 收口回填：显存三路已落盘（本文件）、两干净窗 GPU 相对 CPU 指标已落盘（W2/W3）
- V3 的 GPU 相对 CPU 指标（T10.3 单帧执行器）不在本 bench 口径内，未取；若门要求 V3 GPU 相对值需另用 t10_3_gpu_exec 口径

## 遗留风险
- 厂商软件（ArmouryCrate/GamePP/RadeonSoftware）间歇切 Silent：未加看门狗时窗即作废；看门狗只能保证 ≤1.5 s 的偏差
- 笔记本热饱和：连续负载 ~10 min 后同窗两组可差 1.8–2.1×（W1b）；W2/W3 靠 300 s 冷却规避
- V2 real 吞吐在两手净窗相差 14%（15.6 vs 17.9 fps），V2 ≥2.5× 门落在 2.29–2.57 之间摆动 ⇒ 该门在噪声带内
- bench 的 V3 臂恒 CPU ⇒ 本 bench 不能给出 V3 的 GPU 相对值；V3 GPU 性能须用 T10.3 探针另测
- [BENCH-ENV] 无电源方案字段；driver 字段为 unknown(AMD Radeon 610M)（匹配逻辑落首适配器）

## 下一步建议
lead 收口：把 W2/W3 数字与 build/t10_4_bench_env.txt 回填方案 §6 T10.4 两条未勾选项与 §8；判定口径（是否接受 V2 门摆动、V3 无 GPU 臂）由用户裁定，本子代理未改判定。
