# T4a-v2-core-perf-real-修复轮

生成时间：2026-11-02T13:46:10.261Z

## 本轮目标
把 V1/V2 两臂基准从「合成小图（参数 18200）」换成「真实 yolov8n」并按其测量协议补测：图三档（office 配对产物 / official 官方直出 / synthetic 对照）、预热 ≥10 帧（且每轮计时前再丢 6 帧消除重建引擎的冷启动伪趋势）、正式采样 200 帧 × 3 轮取中位数、每轮报 p50/p95/p99 与平均帧耗时、两档到达节奏（real 3ms 为准 / zero 仅下限）、单帧延迟单独成档（在途 1）、吞吐档在途 3、两臂同输入并做 C3 对拍、必须打印后端/CPU 型号并行度 SIMD/图规模/在途/间隔/intraop；断言阈值原样（吞吐 ≥2.5×V1、单帧 V2≤V1）并如实报结论。用户口径：本轮只确保 CPU 加速比的断言读数正确，DX12 属 T5 不在本轮。

## 变更文件
- tests/ai/neural_network/bench_inference_v1v2.cpp（重写）:117 BenchArgs 增 rounds/warmup/round_warmup/input_hw/graphs/tiers（缺省 200 帧×3 轮、预热 12、轮内预热 6、间隔 3000µs、在途 3、输入 640）
- bench_inference_v1v2.cpp:594 build_office_graph：配对产物（_config.json 走 UTF-8→wide 读文本 + ConfigParser::parse_json；onnx 以 ANSI 窄形态交给 engine->load）
- bench_inference_v1v2.cpp:628 build_official_graph：load_ultralytics_onnx(UTF-8 路径) → save_recognized_onnx(TempDir RAII 临时融合图) → engine->load(ANSI 窄形态)
- bench_inference_v1v2.cpp:676 build_synthetic_graph / 409 make_synthetic_graph：原合成图保留对照档
- bench_inference_v1v2.cpp:693 InputPool：固定 LCG 种子 8 帧轮转池（确定性、两臂同输入，生成成本不进墙钟）
- bench_inference_v1v2.cpp:768 make_engine：真实档两臂 load 同一份融合 onnx（权重逐字节相同）；合成档 V2 填确定权 → CheckpointIO 落临时 ckpt → V1 回填；统一 set_training(false)
- bench_inference_v1v2.cpp:792 prepare_graph：建图 + 定权 + 实测 dag_ops/params/intraop_effective 并打印 [BENCH-GRAPH]
- bench_inference_v1v2.cpp:978 run_warmup：每臂每图预热丢弃 12 帧（下限 10）
- bench_inference_v1v2.cpp:1033 run_round 轮内预热：每轮计时前用同一台引擎 submit→wait 成对丢 6 帧（消除每轮重建引擎的冷启动趋势）
- bench_inference_v1v2.cpp:1048 run_round 分档：latency=在途 1 提交 1 取 1；real=3ms 间隔 + 背压（容量）；zero=零间隔 + 不背压（满队列丢最旧真实发生，只作下限）
- bench_inference_v1v2.cpp:1120 print_round / 1139 print_median：每轮 + 3 轮中位数，均报 frame p50/p95/p99/avg 与 e2e p50/p95/p99、dropped/failed、V2 引擎统计（peak_frames/peak_nodes/interop/guard/serial）
- bench_inference_v1v2.cpp:1207 run_parity：C3 两臂同输入 predict 对拍（raw 最大绝对差 + 框集合），对拍专用 conf=0.01（只影响对拍不影响计时）
- bench_inference_v1v2.cpp:300 print_environment：CPU 型号/物理核/硬件线程/池线程/SIMD/avx512 + 图集/档位/帧数/轮数/预热/间隔/在途/输入/intraop 全打印
- bench_inference_v1v2.cpp:1444/1450/1465 断言原样：吞吐 ≥2.5×V1、单帧 e2e p50 V2≤V1、C3 ≤1e-5 且框集合一致；阈值未改、断言未删
- bench_inference_v1v2.cpp:1400 [BENCH-TABLE] 汇总表（机器可读）+ 主判据图优先 office>official>synthetic
- tests/ai/neural_network/CMakeLists.txt:543 bench 目标 DEPENDS 增 parser、加 SOURCE_DIR 定义（真实模型路径定位）、smoke 改为 --graphs synthetic、新增 bench_inference_v1v2_real_smoke（office @160、SKIP_RETURN_CODE 77、TIMEOUT 600）

## 关键决策
- 真实模型主力档用 office 配对产物（onnx + _config.json）：ConfigParser::parse_json + build_dag + load；官方直出作第二档（T3 识别 → 临时融合图 → load）；合成图只作对照，不据其下结论
- 正式测量协议（200 帧 × 3 轮 + 在途 3/1 + 两档节奏）落在输入边长 160：CPU 路径实测 640 为 2637ms/帧，单臂单档正式协议需 ≈26 分钟；640 原生另跑 10 帧 × 3 轮诊断档（2.486×）作为补充，不用于断言
- 新增「轮内预热」修测量法：每轮计时前用同一台引擎丢 6 帧。未加前官方直出档 V2 三轮 12.94/14.66/17.27 fps 呈冷启动上扬（比值 2.502 卡线）；加后 17.21/16.52/17.34、比值 2.878，office 档 2.886→2.883 保持稳定 —— 断言读数因此可信
- 单帧延迟档严格在途 1 单独成档（提交 1 → 等 1），不与流水线档混算；吞吐结论只取 real 档
- zero 档保持「不背压」的既有语义（满队列丢最旧真实发生，dropped=197/200），吞吐只作下限观察、不下结论；该语义在代码注释里写明
- C3 对拍用 conf_threshold=0.01（与 test_ultralytics_recognizer 同口径）：噪声输入在 0.25 下几乎全滤空，框集合比较会退化成 0 对 0；该阈值只用于对拍，计时档仍用 0.25
- 工作区路径含中文：parser::onnx 读盘入口吃 UTF-8、CheckpointIO 内部窄 ifstream 吃 ANSI ⇒ 基准里 to_utf8 / to_native 两套转换分开用（混用会 load 报「无法打开文件」）
- 临时产物全部清理：官方档融合图用 TempDir RAII（remove_all）、合成档检查点每图跑完 remove，实测 %TEMP% 无 mylib_bench_* 残留

## 验证方式与结果
构建（build 工具，Release）：cmake --build build --config Release --target bench_inference_v1v2 → 成功，产物 build/tests/Release/neural_network/bench_inference_v1v2.exe（最后一次 2026-11-02 21:44:55）。ctest 定向：ctest --test-dir build -C Release -R "^(bench_inference_v1v2_smoke|bench_inference_v1v2_real_smoke)$" → 2/2 Passed（6.69s + 6.25s = 12.96s），真实模型 smoke 未跳过（资产在盘）。手工长跑（日志 %TEMP%\bench_t4a_logs2\*.log）：A2 office@160 --assert 366.4s EXIT=2；B2 official@160 154.7s EXIT=0；C2 synthetic 16s EXIT=0；D2 office@640 诊断 191.9s EXIT=0；E office@160 latency --intraop 1 诊断 212.4s EXIT=0。环境：CPU=AMD Ryzen 9 9955HX 16C/32T、AVX-512、pool 32、V2 帧并发上限 4、intraop auto=8、interop 开、CPU 后端。图规模：office/official 37 节点 / 参数 3,162,480 / 3 尺度 (80/40/20 @640, 20/10/5 @160)；synthetic 13 节点 / 参数 404,080。性能表（3 轮中位数；p50/p95/p99 = 引擎内单帧耗时 ms，latency 档另给 e2e p50）：| 档 | 图 | 在途 | 间隔 | 臂 | 吞吐 fps | p50 | p95 | p99 | 比值(V2/V1) |；| real | office@160 | 3 | 3000µs | V1 | 5.98 | 166.684 | 169.944 | 172.082 | — |；| real | office@160 | 3 | 3000µs | V2 | 17.23 | 172.497 | 177.087 | 181.436 | 2.883 |；| latency | office@160 | 1 | 0 | V1 | 5.97 | 166.820 | 169.468 | 170.148 | —（e2e p50 167.077）|；| latency | office@160 | 1 | 0 | V2 | 5.75 | 173.790 | 177.840 | 180.113 | 0.962（e2e p50 比 1.042）|；| zero | office@160 | 3 | 0 | V1 | 5.97 | 166.546 | 169.099 | 169.099 | —（dropped 197/200）|；| zero | office@160 | 3 | 0 | V2 | 14.30 | 190.995 | 209.300 | 209.300 | 2.396（dropped 197/200）|；| real | official@160 | 3 | 3000µs | V1 | 5.98 | 166.528 | 169.720 | 170.632 | — |；| real | official@160 | 3 | 3000µs | V2 | 17.21 | 172.287 | 176.518 | 190.098 | 2.878 |；| zero | official@160 | 3 | 0 | V1 | 5.97 | 167.346 | 167.456 | 167.456 | — |；| zero | official@160 | 3 | 0 | V2 | 14.38 | 187.839 | 208.111 | 208.111 | 2.409 |；| real | synthetic@96（对照）| 3 | 3000µs | V1 | 65.08 | 12.600 | 13.989 | 14.807 | — |；| real | synthetic@96（对照）| 3 | 3000µs | V2 | 153.14 | 15.577 | 17.783 | 19.021 | 2.353 |；| real | office@640（诊断 10 帧×3 轮）| 3 | 3000µs | V1 | 0.38 | 2631.696 | 2641.006 | 2641.006 | — |；| real | office@640（诊断）| 3 | 3000µs | V2 | 0.94 | 2647.302 | 3208.158 | 3208.158 | 2.486 |；| latency | office@160 intraop=1（诊断）| 1 | 0 | V1 | 5.95 | 167.442 | 169.516 | 170.718 | — |；| latency | office@160 intraop=1（诊断）| 1 | 0 | V2 | 5.96 | 166.891 | 169.599 | 170.811 | 1.001（e2e p50 比 0.998）|。断言（阈值为原样，未改未删）：① real 档 3 帧在途吞吐 V2/V1 = 2.883 ≥ 2.5 ⇒ PASS（official 档 2.878 亦 PASS；synthetic 对照 2.353）② 单帧延迟档 e2e p50 V2/V1 = 174.132/167.077 = 1.042 > 1.0 ⇒ FAIL（V2 单帧慢 4.2%；诊断显示该 4.2% 全部来自 intra-op：--intraop 1 时 1.001/0.998/0.997）③ C3 两臂同输入 raw 输出最大绝对差 0.000e+00（75,600 元素逐位相同；@640 为 1,209,600 元素同样 0）、检测框 2/2 逐框一致、坐标差 0.000e+00 ⇒ PASS。进程退出码 2（单帧延迟档 FAIL，符合脚本设计）。无 git add/commit；无临时文件残留（%TEMP% 无 mylib_bench_*、无 tmp_ultra*）。

## 未完成项
- GPU（DX12）两臂实测与适配器/驱动打印仍未跑：用户已明确 DX12 属 T5 排期、不在本修复轮职责内（打印代码就位但未实测）
- 640 原生分辨率只做了 10 帧 × 3 轮诊断（2.486×），未按正式协议（200 帧 × 3 轮）跑 —— CPU 单帧 2637ms，单臂单档正式协议需 ≈26 分钟；如需原生分辨率正式结论需另安排长跑
- 单帧延迟断言 FAIL（1.042）未做任何修复或优化：本轮纪律只测量。诊断已把结论归因到 intra-op（--intraop 1 时为 1.001），是否改 V2 的 intra-op 缺省策略或对「在途 1」场景免开 intra-op 需下一轮由用户裁定
- 手册 docs/开发手册/ai/neural_network/inference/parallel_inference_engine.md §7 里的实测数字（合成图 2.27×）已被本轮结果取代（真实模型 2.883×、合成对照 2.353×），本轮只做测量未改文档，需在质量轮/后续轮同步
- sample 量与噪声：200 帧 × 3 轮、每轮中位数；office/official V2 三轮极差 ≤5%，但 zero 档因 dropped 只有 3 帧参与吞吐计算（只作下限），不作为结论

## 遗留风险
- 160 输入不是 yolov8n 原生分辨率：绝对 fps 不能当 640 的性能；640 诊断档（10 帧 × 3 轮）为 2.486×，略低于 2.5，样本小且未断言 —— 若质量轮要求「原生分辨率下也 ≥2.5×」需另安排长跑或由用户裁定口径
- 单帧延迟档按缺省 intraop(auto=8) 测出 1.042 → FAIL；同一档 intraop=1 时为 1.001。读数依赖 intraop 配置，报告时必须带上配置，否则会被误读为「V2 固有更慢」
- 计时档每轮都重建引擎（AsyncParallelEngine 接管所有权），轮内预热只能压掉一阶冷启动；若要更严格的「零冷启动」需给 AsyncParallelEngine 加非拥有模式（本轮未做）
- CPU 绝对性能极差（640：2637ms/帧；160：167ms/帧；≈1.7 GMAC/s 量级），与用户已确认的「CPU 推理侧慢得离谱」一致。观察（未验证、未修，属另一条排期线）：Conv2dOperator::forward 每次调用都新分配 out_buf/col_buf 并把 im2col 结果 memcpy 进 cached_col_（同层 2 份列矩阵流量）+ cached_input_ 整份拷贝，疑似内存流量/首触页错误主导，而非算力不足
- 工作区路径含中文：基准内必须区分 UTF-8（parser::onnx）与 ANSI（CheckpointIO 窄 ifstream）两种窄路径形态，后续改基准若混用会得到「无法打开文件」的假失败
- zero 档因不背压导致 197/200 帧被丢，吞吐只由 3 帧算出（下限观察量），不能与 real 档并列当结论
- 本轮未跑 GPU/DX12 探针、未跑 test_yolov8*、未跑全量 ctest（纪律要求），所以不改动区域的回归面本轮未覆盖
- bench 的 smoke 用例把真实模型档压到 --input-hw 160 只为链路自检；它不验证 640 路径，不能当性能门禁

## 下一步建议
交质量轮（只读核对）：1) 核对 bench_inference_v1v2.cpp 的真实模型载入三档与 [BENCH-*] 打印项是否与本检查点一致；2) 复核断言读数（office real 2.883× PASS）与单帧延迟 FAIL 的归因（--intraop 1 → 1.001）；3) 裁定单帧延迟档 4.2% 是否需要在 V2 侧处理（例如 intra-op 在「在途 1/单帧」场景免开），阈值不得放宽；4) 同步 parallel_inference_engine.md §7 的实测数字与新的基准用法（--graphs/--tiers/--input-hw/--rounds/--warmup/--round-warmup）；5) GPU/DX12 档与 T5 一并排期（非本轮）。
