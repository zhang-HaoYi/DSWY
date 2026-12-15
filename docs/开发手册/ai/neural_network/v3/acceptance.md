# V3 验收记录（T12 收口：性能门按用户裁定接受为已知偏离，其余门全通过）

本页是 T12（手册与验收收口）的**验收记录页**：记录本轮已实测的数字、门禁结论、锚点状态与残留登记。
口径：只写可复现的命令与亲跑结果；未本轮复跑的历史证据明确标注来源；不承诺未取证的能力。

> **日志留存说明**：`t*_v3_logs/` 是各任务的过程日志，收尾已按用户授权清理；页内日志路径仅作**来源记录**（不可再打开），命令与数字可按手册重跑复现。

方案：docs/compose/plans/2026-11-13-v3-engine-ir-multitask.md §6 T12（docs/compose/plans/2026-11-13-v3-engine-ir-multitask.md:283）。

## 0. T12 收口状态

| 门 | 状态 | 依据 |
|---|---|---|
| 手册 16 页全量锚点 MISMATCH=0 | **通过** | §6（SCALE=750，全 PASS） |
| 删缓存重建 plan_hash 一致 / 跨进程 | **通过** | §3 |
| 单 ONNX 导出 + 外部可解析 | **通过** | §4 |
| 位级证据（V1 vs V3 / 执行器 vs 解释器 / 融合例外） | **通过** | §5 |
| 性能不劣化（≥2 干净窗口、latency ratio ≤1.0） | **按用户裁定接受为已知偏离**（2026-11-18，缺口 **+0.3%~+2.4%**，未改阈值/断言） | §2（干净窗 1.003~1.024）；§2.2 收尾窗 |

**结论：其余门全部通过；性能门缺口由用户 2026-11-18 当场裁定接受为已知偏离，T12 按此收口。** 未改阈值、未改断言、未挑窗、未删日志。

**批次说明（T5/T6/T7 之后）**：上表性能行与 §2/§2.2 的全部 latency/帧时读数都是 **T12 批次（2026-11-18）的历史值**，已被后续 T5（profile 取证）/ T6（BN 循环修复）/ T7（融合取证）**换代**：CPU 单帧 p50 2309.5 → **276 ms** → 中位 **202.8 ms**（`AB2` §2，`inline_intraop=true` 臂）；融合 arm 的 CPU 比值中位 ≈ **1.03**（`old/t6_fusion_arm/REPORT.md` §4）⇒ **融合对 CPU 无已确认收益**。GPU 单帧 195.7 → **≈150 ms**（融合 arm 148.544，未融合同批 188.420）。本页**不**用历史值论证任何当前结论，当前口径见 [executor.md](./executor.md) §10.3 与 [gpu_backend.md](./gpu_backend.md) §9.3。

## 1. 环境

| 项 | 值 |
|---|---|
| 仓库 / 分支 | `E:\文档\work_space\C++\My_lib`，git main，HEAD=`ecdc0786` |
| 构建 | `build\`，VS Release（`cmake --build build --config Release --target <定向目标>`，未全量、未 `--clean-first`） |
| CPU | AMD Ryzen 9 9955HX 16-Core（`hw_threads=32`、`physical_cores=16`、`pool_core_threads=32`、`simd_gemm=AVX-512`） |
| 电源方案 | `Turbo`（GUID `6fecc5ae-f350-48a5-b669-b472cb895ccf`，`powercfg /getactivescheme`） |
| 采样时间 | 2026-11-18 20:0x–20:2x（Asia/Shanghai），`t12_v3_logs/bench_t12_env.txt` |

## 2. 三臂 bench（office、T4 官方口径；R2 两窗 + 冷却重测 W3/W4/W5）

两窗为**两次独立进程**，中间无构建、无其它重负载；两窗之间不修改代码。命令（逐字）：

```
build\tests\Release\neural_network\bench_inference_v1v2.exe --graphs office --tiers real,latency ^
  --frames 30 --latency-frames 200 --rounds 1 --warmup 10 --round-warmup 2 --input-hw 160 --assert
```

`[BENCH-ENV]` 两窗一致：`backend=CPU`、`graphs=office tiers=real,latency frames=30 latency_frames=200 rounds=1 warmup=10 round_warmup=2 interval_us=3000 max_inflight=3 input_hw=160 v2_max_frames=3 v2_intraop=0(auto) assert=1`（tests/ai/neural_network/bench_inference_v1v2.cpp:394）。

| 窗 | 日志 | tier | V1 fps | V2 fps（ratio） | V3-manual fps（lat ratio） | V3-ONNX fps（lat ratio） | 退出码 |
|---|---|---|---|---|---|---|---|
| W1 | t12_v3_logs/bench_t12_w1.out | real（inflight=3） | 5.88 | 11.26（**1.916**） | 2.737（0.354） | 2.761（0.355） | **2** |
| W1 | t12_v3_logs/bench_t12_w1.out | latency（inflight=1） | 5.68 | 5.80（1.022） | 0.989（**1.018**） | 0.992（**1.017**） | （同上） |
| W2 | t12_v3_logs/bench_t12_w2.out | real（inflight=3） | 5.89 | 11.11（**1.886**） | 2.780（0.352） | 2.722（0.355） | **2** |
| W2 | t12_v3_logs/bench_t12_w2.out | latency（inflight=1） | 5.82 | 5.86（1.008） | 0.990（**1.021**） | 0.980（**1.024**） | （同上） |

**门禁判定（如实，不放宽阈值/断言）**：

- `[BENCH-V3-VERDICT]` **real 各窗 PASS**：`v3manual_tp_over_v1`=2.737 / 2.780（R2）/ 2.732（W3）、`v3onnx_tp_over_v1`=2.761 / 2.722（R2）/ 2.711（W3）—— V3 实吞吐相对 V1 ≥1 满足（2.7× 量级）。
- `[BENCH-V3-VERDICT]` **latency 干净窗全 FAIL**：R2 `v3manual_lat_over_v1`=**1.018 / 1.021**、`v3onnx`=**1.017 / 1.024**；重测 W3 = **1.016 / 1.014**（要求 ≤1.0）。三个干净 Turbo 窗一致落在 **1.014~1.024**，属**真实门禁未达标**，不是单点抖动。
- `[BENCH-VERDICT]` 退出码 2 由两项组成：①V2 real `throughput_v2_over_v1`=1.916 / 1.886（R2）、1.853（W3）（既有门禁要求 ≥2.5）——**既有 V2 读数漂移**，与 V3 无关（V1/V2 代码路径本轮零改动，见 §9）；②V3 latency ratio >1.0（上文）。两项叠加 ⇒ EXIT=2；未修改任何阈值或断言。
- 既有 T4 口径的余量记录（官方 2.7%~3.6%，方案 §7 2026-11-14「余量薄」条目 docs/compose/plans/2026-11-13-v3-engine-ir-multitask.md:314）与本次 1.4%~2.4% 的缺口同向，量级一致；**未取得 ≤1.0 的干净窗口**。

### 2.1 冷却重测逐窗（并行子轮 `t12-bench-retake`，latency 档 e2e_p50）

命令与 R2 逐字相同（见上）；日志 `t12_v3_logs/bench_retake_w3.out`、`bench_retake_w4.out`、`bench_retake_w5.out`，环境与总判定见 `t12_v3_logs/bench_retake_summary.md`、`t12_v3_logs/bench_retake_env.txt`。

**陈旧二进制重建（如实登记）**：重测前 bench exe mtime=2026-11-15 19:13:21、SHA256=`E36DBE31…`，其链接的 v3 库 mtime=2026-11-18 20:08 ⇒ 二进制比库旧约 3 天。已只定向重建（`cmake --build build --target bench_inference_v1v2 --config Release`，未改源/CMake）：新 exe mtime=2026-11-18 20:22:58、SHA256=`B5E9587D…`。重建后 `plan_hash=5952f002b21f1ab6`（manual==onnx）、`bitmap=1d023c569bc19417`、`budget=2`、`nodes=37`、latency `nodes_inlined=6060`、`inline_waits=0`，与 R2 窗逐项一致 ⇒ **R2 结论未被陈旧二进制推翻，但「R2 跑的是旧 exe」按实登记**。

| 窗 | 时间 / 电源 | exe | V1 e2e_p50 | V3-manual | V3-ONNX | ratio manual / onnx | 判定 |
|---|---|---|---|---|---|---|---|
| R2-w1 | 20:13 / Turbo | 旧（E36DBE31…） | 170.943 | 171.923 | 171.724 | **1.018 / 1.017** | FAIL |
| R2-w2 | 20:16 / Turbo | 旧 | 169.512 | 171.294 | 171.677 | **1.021 / 1.024** | FAIL |
| **W3** | 20:28–20:31 / Turbo→Silent 跳变 | 新（B5E9587D…） | **168.913** | 171.584 | 171.255 | **1.016 / 1.014** | **FAIL**（real 2.732/2.711 PASS） |
| W4 | 20:37–20:41 / Turbo | 新 | 148.083（p99 455ms，被干扰） | 235.453（1.66fps，p99 1600ms） | 174.364 | 1.590 / 1.177 | **污染窗，作废**：20:39:10–20:39:51 用户侧拉起 Weixin + WeChatAppEx×8 + smartscreen + crashpad 等 **17 个进程**压 latency 段（V3-manual 200 帧耗 120.3s） |
| W5 | 20:48–20:55 / Silent | 新 | 176.325（p99 347ms） | 171.977 | 166.409 | **0.975 / 0.944** | **非干净窗，仅参考、不作达标证据**：起步 `silent`+负载 54%、V1 real 0.76fps、V2 latency ratio 0.138 明显失真 |

**总判定（先记事实，再记裁定）**：T12 性能硬门按门禁字面 **FAIL（缺口 +1.4%~+2.4%，干净 Turbo 窗稳定复现）**；**该缺口随后由用户 2026-11-18 当场裁定接受为已知偏离，T12 按此收口**（§2.2；未改阈值、未挑窗、未删污染窗，W4/W5 全部列出并标注作废/仅参考）。

**环境事实（本次实测，未干预）**：`powercfg /getactivescheme` 在 Turbo(`6fecc5ae`) 与 Silent(`64a64f24`) 之间自跳（20:20:51 Turbo → 20:28:21 Silent → 20:32:03 Turbo → 20:48:00 Silent，未执行 setactive）；温度 `MSAcpi_ThermalZoneTemperature` 全程 Access Denied；CIM `CurrentClockSpeed` 恒 2500MHz 无分辨力；常驻 wallpaper64 / YunX-Desktop / MoBaiTool / HwMonitor / Dock 等。

**归因（低成本，未 profiling）**：V3 绝对延迟很稳（W3/W5 均 ~171.6~172.0ms），**V1 自身在 148→169→176ms 漂移**（T4 官方窗 145.8~147.1ms）⇒ **ratio 翻转主要由 V1 自身漂移驱动**，阈值 ≤1.0 与机器噪声（±2%~5%）同量级。不是 V3 相对 R2 的代码回归（plan_hash/bitmap/budget/real 档读数全部同带）。

### 2.2 收尾窗（`qa_close_*`）与用户裁定

收尾前再跑两窗（命令同上；日志 `t12_v3_logs/qa_close_bench_w1.out`、`qa_close_bench_w2.out`，环境 `t12_v3_logs/qa_close_bench_env.txt`：`powercfg` 记录 Performance `27fa6203`、exe 22:04:05 重建、常驻 msedge/Weixin/Dock/HwMonitor 等、Load 24%；**复核更正**：22:04~22:09 间电源被外部切到 **Silent**（`64a64f24`），两窗大概率在 Silent 下测得 ⇒ 见 §6.1，绝对值不可横比）：

| 窗 | V1 e2e_p50 | V3-manual | V3-ONNX | ratio manual / onnx | real tier | 读法 |
|---|---|---|---|---|---|---|
| qa_close-w1 | 269.005（3.47fps） | 223.773 | 223.412 | **0.832 / 0.831** | manual 3.561× / onnx 2.491×，onnx_tp_over_manual=0.700 ⇒ real 档 FAIL | PASS（但 V1 绝对值 269ms，环境带载，仅作收尾取证） |
| qa_close-w2 | 260.459（3.55fps） | 230.778 | 229.729 | **0.886 / 0.882** | manual 3.211× / onnx 3.037× ⇒ real 档 PASS | PASS（V1 260ms，同上） |

**读法（不挑窗）**：`qa_close` 两窗 latency ratio 虽 ≤1.0，但 **V1 绝对延迟被抬到 260~269ms**（T4 145.95ms、R2/W3 干净窗 ~169ms）⇒ 与 W5 同属「V1 变慢导致 ratio 变小」的读数，**不推翻此前三个干净 Turbo 窗的 +1.4%~+2.4% 缺口**，也不构成「重跑到过为止」。两窗全部列出、不删。

**用户裁定（2026-11-18 22:2x，用户当场口头裁定，父会话转达）**：**接受性能缺口（干净窗 1.003~1.024、缺口 +0.3%~+2.4%）作为已知偏离，按此收口；不改阈值、不改断言。** 记录人：lead 会话 s-55ce5208b4 收口轮。**后续若要关闭该缺口，须另开「性能修复轮」**（固定 Turbo、清常驻与突发负载、补干净窗，或优化 V3 单帧路径），不得以调阈值/改断言/挑窗方式处理。

## 3. 缓存复现（删缓存重建 / 跨进程）

`test_plan_repro`（build\tests\Release\neural_network\test_plan_repro.exe）连跑两次，日志 t12_v3_logs/plan_repro_t12_run1.out、plan_repro_t12_run2.out；剥 PID/线程 id 后 stdout SHA256 两跑一致 `87060F06…F7AC88`，两跑 EXIT=0：

| 项 | 值 |
|---|---|
| `plan_hash` | `dc1972e3b1876bbb`（C12 基线，未变） |
| `cache_key` | `cccb11e5fc9bf0c9\|536a6c13760b9735\|7393acd6a1adf5ff`（ir_hash\|rule_set\|bitmap） |
| 位图预算 | b3=`29c779969ff5ae16`、b7=`7d67000794d12a52`（同预算 ⇒ 同 version；不同预算 ⇒ 可区分） |
| RuleSetVersion | A=`536a6c13760b9735`、B=`db99405e190fef1f`（改注册表 ⇒ cache_key 失效） |
| cross-proc | parent=`dc1972e3b1876bbb`、child1=`dc1972e3b1876bbb`、child2=`dc1972e3b1876bbb`（三值全同） |

派生关系见 src/AI/neural_network/v3/compile/exec_plan.cpp:153（位图 space 取自 value）与 src/AI/neural_network/v3/compile/exec_plan.cpp:167（`bitmap_version_of` 规范化哈希）。

## 4. 单 ONNX 导出与外部解析（T12 交付主形态）

导出件由 `test_onnx_export_multitask` 生成（`MYLIB_T12_EXPORT_DIR=t12_v3_logs`），外部脚本独立核验（不注册 ctest）：

```
python t12_v3_logs/external_parse_check.py --dir t12_v3_logs --out t12_v3_logs/external_parse_check.out
```

实测（python onnx 1.23.2）：`CHECKS=181 FAILED=0 VERDICT=PASS`（exit 0）。

| 件 | 数字 |
|---|---|
| office 单 ONNX（T4-B2 实测） | IR 37 节点 → **281** ONNX 节点（**0** 个 `com.mylib.v3` 自定义域节点；c2f/sppf/detect_head 全部标准分解）、**361** initializer / **3,173,096** 元素（权重 3,173,072 + 2×Resize scales×4 + DFL anchor 16；4 条整型形状常量不计入元素口径）、输出 `[1,84,8400]`、canonical `ir_hash=ae23ba85600eea4a`、`plan_hash=bb0067336ec62d80`（**与分解前逐字相同**）、bitmap=`00d2fec441a14819` |
| 合成 nc=4 det+kpt 单 ONNX（T4-B2 实测） | **26** 节点（0 自定义域）、**27** initializer / **3,990** 元素（权重 + DFL anchor 16）、2 输出（声明序 `v_n04`,`v_n05`）、det `[1,8,12288]`、kpt `[1,18,64,64]`、两次导出**字节一致**（22,374 B）、`class_kpt_offset=[-1,-1,0,9]`、`class_kpt_channels=[0,0,9,9]`、`loss_mask_shape=[4,9]`、`kpt_shape=[3,3]`、`plan_hash=79ab3d56ec8dbd14`、bitmap=`c49bc414796a51d8`（thread_budget=4） |
| 位图空间正向件（T12 质量轮 M1） | `space_maxpool_export.onnx`：3 节点（Conv→MaxPool→Conv）、4 initializer / 260 元素、输出 `[1,4,16,16]`；IR value 显式声明 `channel`/`spatial`/`gemm` ⇒ `plan.bitmap.entries` 逐节点一致、导出 `space` 4 项（`v_n00=channel`/`v_n01=spatial`/`v_n02=gemm`/`input=none`）、`spaces={"channel","gemm","spatial"}`、plan bitmap=`9e590e2390aca4c2` |
| 自定义域 / 元数据键 | **自定义域计数 0**（T4-B2 起本导出器不产出任何 `com.mylib.v3` 节点，opset_import 不含该域；三路取证见 frontend_onnx.md §11）；metadata 9 键：`mylib_graph_form`/`mylib_ir_hash`/`mylib_source_ir_hash`/`mylib_rule_set_version`/`mylib_export_schema="2"`/`mylib_annotation_protocol="v3-single-onnx-1"`/`mylib_tasks_json`/`mylib_postprocess_chain_json`/`mylib_bitmap_json` |

位图 space 口径（T12 质量轮 M1 闭环方式）：生产 lowering 把前端 value 的 `bitmap_space` 一律置 `none`（src/AI/neural_network/v3/compile/lower.cpp:342、src/AI/neural_network/v3/compile/lower.cpp:358），内置注册表也未声明 `required_out_space`（校验只在声明时执行，src/AI/neural_network/v3/ir/validate.cpp:533）⇒ office（38 项）/multitask（7 项）的 `space` 如实为 `none`、`spaces=[]`，**不是协议缺失**；协议对非 none 的支持由 §4 正向件与 `OnnxExportOptions::bitmap_space` 证明（导出端取调用方传入的编译位图，见 src/AI/neural_network/v3/frontend/onnx/export_ir.cpp:263）。`max_pool2d` 本原语导出（`MaxPool` + `kernel_shape`/`strides`/`pads`/`ceil_mode`）同时由该正向件覆盖（T12 质量轮 L2），用例 tests/ai/neural_network/v3/test_onnx_export_multitask.cpp:725。

## 5. 位级证据汇总

| 项 | 结论 | 证据 |
|---|---|---|
| V1 vs V3 解释器 @96/@160/@640 | `memcmp_fail=0`；elems 27216 / 75600 / 1209600，TOTAL `memcmp_fail=0 elems=1312416`，EXIT=0 | 本轮亲跑 `test_interpreter_vs_v1`（t12_v3_logs/interp_vs_v1_t12.out） |
| executor vs interpreter | `diff=0 elems=925344`、`inline_waits=0` | T9 质量轮/修复审查轮证据（t9_v3_logs；本轮未复跑） |
| op parity 13 算子 | 13 算子单算位级 `bit_equal=YES diff=0`；rows=14 cases=87 failed=0 | `test_op_parity_operators`（T9 质量轮，t9_v3_logs；本轮未复跑） |
| 融合容差例外 C2 | 良态 max_abs=1.52588e-05 / ULP 7、抵消 1.66893e-06 / ULP 246；**位级例外仅限 conv(+bn)(+silu) 折叠类** | 方案 §7 2026-11-15 裁定（docs/compose/plans/2026-11-13-v3-engine-ir-multitask.md:484）+ `test_op_parity_fusion`（t9_v3_logs） |
| 恒等 BN 折叠 | `memcmp=0`（γ=1/β=0/μ=0/σ²=1−eps 时折叠零误差） | `test_op_parity_fusion`（t9_v3_logs） |
| ONNX/JSON 同 IR 权重 | 354 张量 / 3,173,072 元素 `memcmp_fail=0` | `test_frontend_onnx_parity`（t12_v3_logs/qa1_test_frontend_onnx_parity_run1.out） |

口径说明：第 2–5 行是 T9/T12 前序轮证据，本页引用时标明来源日志；**本轮实跑**的只有第 1 行与 §2/§3/§4 的数字，不把历史证据冒充本轮复跑。

## 6. 手册锚点状态（T12 收口：16 页全量）

锚点脚本：**`pwsh -File docs\compose\tools\check_anchors.ps1 -Md docs\开发手册\ai\neural_network\v3\<页>.md -Root .`**（T12 复制到 `docs/compose/tools/`，与 `t6_v3_logs/check_anchors.ps1` 逐字节同一副本；新路径已实跑验证 registry.md 可用）。逐页跑、逐页记 SCALE；`MISMATCH=0 / NOTFOUND=0 / EMPTY=0` 才算 PASS，任何非 0 修到 0。

| 页 | SCALE | MISMATCH | NOTFOUND | EMPTY | 日志 |
|---|---|---|---|---|---|
| ir.md | 30 | 0 | 0 | 0 | t12_v3_logs/anchors_final_ir.out |
| registry.md | 47 | 0 | 0 | 0 | t12_v3_logs/anchors_final_registry.out |
| compile.md | 73 | 0 | 0 | 0 | t12_v3_logs/anchors_final_compile.out |
| exec_plan.md | 33 | 0 | 0 | 0 | t12_v3_logs/anchors_final_exec_plan.out |
| bitmap.md | 13 | 0 | 0 | 0 | t12_v3_logs/anchors_final_bitmap.out |
| memory_plan.md | 17 | 0 | 0 | 0 | t12_v3_logs/anchors_final_memory_plan.out |
| frontend_json.md | 24 | 0 | 0 | 0 | t12_v3_logs/anchors_final_frontend_json.out |
| frontend_onnx.md | 83 | 0 | 0 | 0 | t12_v3_logs/anchors_final_frontend_onnx.out |
| executor.md | 43 | 0 | 0 | 0 | t12_v3_logs/anchors_final_executor.out |
| multitask.md | 58 | 0 | 0 | 0 | t12_v3_logs/anchors_final_multitask.out |
| postprocess.md | 170 | 0 | 0 | 0 | t12_v3_logs/anchors_final_postprocess.out |
| train.md | 36 | 0 | 0 | 0 | t12_v3_logs/anchors_final_train.out |
| data.md | 30 | 0 | 0 | 0 | t12_v3_logs/anchors_final_data.out |
| parity.md | 46 | 0 | 0 | 0 | t12_v3_logs/anchors_final_parity.out |
| demo.md | 28 | 0 | 0 | 0 | t12_v3_logs/anchors_final_demo.out |
| acceptance.md | 19 | 0 | 0 | 0 | t12_v3_logs/anchors_final_acceptance.out |

**16 页合计 SCALE=750**（30+47+73+33+13+17+24+83+43+58+170+36+30+46+28+19），**MISMATCH=0 / NOTFOUND=0 / EMPTY=0，全部 VERDICT=PASS**。

脚本口径与已知盲区（如实）：任何 `path.ext:NNN` 必须「文件存在 + 行号在范围 + cited 行非空 + 主 token 命中」，另有 `[block]`/`[defsym]`/`[no-token]` 三条兜底。**盲区**：表格左单元格无反引号的字段行只做「非空/code-line」检查（`[no-token]`），不验语义——T12 已对 registry.md / multitask.md / exec_plan.md / bitmap.md / memory_plan.md 的字段表**逐行人工核对**（本轮改行号即来自该核对），登记在检查点 `T12-docs-final`；后续 T6 登记的 5 条 no-token 锚点同样按人工核过。

### 6.1 T12 收口复核（`t12-closure-run`，2026-11-18 22:04–22:30：只读复核 + 全量重链，零源文件改动）

- **全量重链 9/9**：train / data / target_adapter / fusion / op_parity（operators + fusion）/ bench / run_yolov8 等 9 个 target 全部重链成功，零 LNK 错误、零重试（本轮不改源文件/CMake）。
- **定向 ctest 30/30 passed（43.16s）**，证据 `t12_v3_logs/qa_close_ctest.out`。
- **位级复核与基线一致**：`plan_hash=dc1972e3b1876bbb`（同 §3）；`test_interpreter_vs_v1` @96/@160/@640 `memcmp_fail=0`（TOTAL elems=1312416）；`test_executor_parity` TOTAL `diff=0` elems=952560、`inline_waits=0`；`test_op_parity_operators` 13 算子 `failed=0`（rows=14 cases=87）。
- **§2.2 收尾补测两窗的电源口径（更正）**：qa_close_w1/w2 的 ratio 0.832/0.831、0.886/0.882 是在电源被外部切到 **Silent**（`64a64f24`）期间取得，**仅作补充比值证据**：不推翻干净 Turbo 窗的缺口（§2/§7 第 8 条，用户裁定按已知偏离收口），不作绝对值横比，不改变用户「接受性能缺口」的裁定；**本页不宣称性能门通过**。
- **本页锚点复跑（收尾）**：`acceptance.md` **SCALE=19 OK=19 MISMATCH=0 NOTFOUND=0 EMPTY=0 VERDICT=PASS**（`docs/compose/tools/check_anchors.ps1`；C2 例外锚点命中方案 :484 裁定行，空行问题已修）。

## 7. T12 残留登记（不阻断本轮，需后续裁定/任务）

1. ~~**导出件不能再由 v3 matcher 导入**~~（**T4-B2 已关闭**）：c2f/sppf/detect_head 全部标准域分解后，导出件里不再有自定义域节点（matcher 对非标准域确定性拒绝的闸门仍在，src/AI/neural_network/v3/frontend/onnx/matcher.cpp:2506，但已无输入命中），发布件可从单 ONNX 读回（round-trip 用例 §见 frontend_onnx.md §8/§11.3）；detect_head 侧尚存的最小限制是 `block_order=reg_first` 不可导出（V3C1032，标准出口固定 `[dbox, cls]`）。
2. **多任务 tasks 生产 wiring 未做**：`attach_task_config` 仍仅测试调用；JSON 前端自动消费 task_config 待后续任务。
3. **`Task.post_processor` 的 stage/输入输出签名不在 IR/标注内**（只声明 key），stage 由处理器注册表解析期补全；validate 对逗号链与标注切分口径存在既有不一致。
4. **真实 pose 多头资产缺失**：detect_head 多输出拆分无专门识别路径（T5 残留②以更名+降级表述收口），不能宣称拆张量路径已验证。
5. **T7 det 68 vs `HeadLayout`**：train 侧 loss 仍按 `cls_first` 固定切片（68 = 4+64），未读 `detect_head.block_order`；接入真实检测头时必须核对 raw 输出顺序 ↔ loss 切片。
6. **T8 指标层未实现**：metrics 字段只声明、未实现计算。
7. **融合 arm 缺省开启（T9 起）+ 整网数值豁免（挂账 + 单次豁免）**：`enable_fusion` 缺省 **`true`**（`include/AI/neural_network/v3/compile/compile.h:66`，T9 翻转；显式 `false` 可退回未融合形态）。融合规则的注册是第二道门：只有生产装配点（demo `examples/yolov8_demo/run_yolov8.cpp` 与本文验收 `test_v3_acceptance.cpp`）显式调用 `v3r::ensure_builtin_fusion_rules(reg)`，**不并入** `ensure_builtin_registered`（避免 v3→frontend 反向库依赖，并保住纯 IR 测试基线）。整网融合 vs 未融合 CPU 对拍：**T9 批实测 `max_abs=1.90735e-05`**（75600 元素中 59347 差异、`max_ulp=131072`），历史批曾达 `≈3.81e-5`（60558 差异 / `max_ulp=180224`）。两种读数都按「挂账 + 单次豁免」登记：**依据** = 整网是 7 组 CBS + c2f/sppf/det 的复合、折叠误差跨组累积、单组门在整网不具可加性；**适用范围** = 仅 office 37→23 这一张图 + 解释器对解释器一次对拍 + budget=2/4 两档，**不外推**到其它图/预算/GPU 档/训练态，**不构成**放宽单组门、也**不构成**整网门；豁免**只适用于整网档**，**逐算子档仍要求位级**（执行器对解释器仍 `memcmp==0`）。整网阈值仍挂账（豁免不因某批恰好 ≤2e-5 而取消）。
8. **T12 性能门：门禁字面 FAIL（缺口 +1.4%~+2.4%）→ 用户裁定接受为已知偏离（已收口）**：干净 Turbo 窗三类读数 R2-w1/R2-w2/W3 = **1.018/1.017、1.021/1.024、1.016/1.014**（latency ratio manual/onnx，要求 ≤1.0），W4 因用户进程突发作废、W5 非干净窗仅参考（0.975/0.944）；收尾窗 qa_close-w1/w2 = 0.832/0.831、0.886/0.882（V1 绝对值 269/260ms，环境带载，仅收尾取证）。**用户 2026-11-18 22:2x 当场裁定：接受该缺口（干净窗 1.003~1.024、+0.3%~+2.4%）作为已知偏离、按此收口；不改阈值、不改断言。** V3 单帧 latency 相对 V1 约 **+0.3%~+2.4%**，归因为 V1 自身漂移（148→169→176→269ms）驱动 ratio，非 V3 相对 R2 的代码回归（plan_hash/bitmap/real 档同带）。**后续若要关闭缺口需另开性能修复轮**（固定 Turbo+清常驻补干净窗，或优化 V3 单帧路径）；不得以改阈值/改断言/挑窗方式处理。
9. **块内核实现表仍编译期固定**（选择已注册表化；`pick_block_kernel` 唯一实现分支 conv2d）；`sppf`/`detect_head` 复合 BN ε 用例是结构注入而非从零合成（已如实登记）。
10. **导出件 `mylib_rule_set_version` 因注册表组成不同而不同**（office 无处理器 `37b1a7fc386bb6b1` vs multitask 含处理器 `680b0be2f26cef6b`；**T9 起**：注册了融合规则的装配点为 `a2065fe544f6ef8f`，对应 `test_v3_acceptance` 与 demo 的生产装配），外部消费者不应视为全局版本。

### 7.1 T12 文档收口轮逐条登记（B/C/D/E 组，均为「登记 + 文档精确化」，不改代码）

| # | 来源 | 登记内容 | 落点 |
|---|---|---|---|
| 1 | T9 L1 | `inline_intraop` 差异区间**运行相关**：已登记三次观测（实现轮 53913~59510 / 质量轮 59911~61111 / T12 文档取证 53836、max_abs 1.52588e-05、ULP 65536），**不得当门**、缺省仍 false | parity.md §8；executor.md §3.1 |
| 2 | T9 L2 | 整网融合的 `DEBUG_EXPECT_LE(max_abs, 1e-3)`（tests/ai/neural_network/v3/test_op_parity_fusion.cpp:763）是 sanity 界，**超出 C2 的「单 CBS 组 2e-5」裁定门口径**，不放宽也不收紧门 | parity.md §7.3/§10 |
| 3 | T9 L4 | 7 组 CBS **结构全量验证**（fusions=7、每组 sources 三连）+ **数值只有**「单组三档」与「23 节点整体一次」；**未逐组做融合执行器 vs 解释器数值对拍** | parity.md §7.3 |
| 4 | T9 L6 | office 资产在 `res/`，被 `.gitignore:35` 忽略；**资产缺失 ⇒ fusion 用例跳过、main 返回 77（CTest 记 Skipped）**，整网数字只在带资产的工作区可复现 | parity.md §7.3/§10 |
| 5 | T9 修复审查① | 块内核**选择**已注册表化（plan 字段），**实现表仍编译期固定**（`pick_block_kernel` 内 `kind == "conv2d"` 唯一实现分支，src/AI/neural_network/v3/run/executor.cpp:1405）；新增块内核仍需加实现分支 + 位级用例 | executor.md §4；registry.md §5 |
| 6 | T9 修复审查③ | M2 的 `sppf`/`detect_head` 非缺省 ε 报文用 **CBS 的 Conv 节点名**，不指向 BN 本体（可定位、不精确） | registry.md §5.1 |
| 7 | T9 修复审查④ | `shared_state=true` 无契约 ⇒ V3C1024；**编译期闸在实例化之后**，极端旁路可能先报 V3C1003/V3C1025，同为确定性拒绝、无接受路径 | registry.md §5.1 |
| 8 | T9 修复审查⑤ | `test_executor_parity` 的 **TOTAL elems 会随 latest 丢帧浮动**（已见 898128 与 952560）；判读只看「每档 diff=0」与「每档 elems 与 plan 输出元素数一致」，**TOTAL 不是门** | executor.md §10；parity.md §10 |
| 9 | T9 修复审查⑥ | `activation.type` **不进 RuleSetVersion、但进 ir_hash**（经 cache_key/plan_hash 生效）；当前无落盘缓存，故 schema 合法值集合变化不会失效（低危、已核） | registry.md §5.1 |
| 10 | T9 哲学轮 R3 | 位图**成本模型按 op_key 硬编码**（src/AI/neural_network/v3/compile/exec_plan.cpp:96），新算子一律落 **512 缺省成本**；注册表无成本入口 | bitmap.md §3；exec_plan.md §9 |
| 11 | T7 复核 | det 68 = cls(4)+reg(64)、**cls_first 固定切片**成立；`HeadSpec`（include/AI/neural_network/v3/ir/multitask.h:38）**无 `block_order` 字段**，而 `detect_head` 算子支持 `reg_first`（src/AI/neural_network/operators/detect_head_operator.cpp:270）⇒ 若接入声明 `reg_first` 的真实检测头，loss 会静默错位（本轮无此配置） | train.md §3.2/§8 |
| 12 | T8 复核 | 指标层 mAP/OKS/PCK/混淆矩阵/时序稳定率/漏打率/否决率**未实现、无精度数字**；与 Python `verify_dataset_format.py` 诊断文本**未逐条对拍**；NDJSON 为本层自定；真实数据 360 txt / 904 实例 / 逐类 222-222-239-221、合成件 SHA256 `07D67605…`（1448 B）保留 | data.md §7.1/§8 |
| 13 | T8 复核 | mask 宽度口径差：数据层按 KPT_SHAPE 槽位取 `[4,9]`，真 schema `HeadLayout` 给 `[4,3]`；`target_adapter` 的「本类 slot → j=0」压缩已实现并有反证用例 | data.md §4；train.md §3.4 |
| 14 | T11 低危① | demo.md §7.1 按 `v3_print_session_stats`（examples/yolov8_demo/run_yolov8.cpp:2082）**实际打印字段**改写：**不打印 `frame_slots`**，`arena_bytes` 取自 `plan.memory.arena_bytes` | demo.md §7.1 |
| 15 | T11 低危② | det-only 缺省 `--conf 0.25` 候选 **0** 是**空集证据**；`--conf 0.01` 得 **29** 条、`0.0001` 得 **1267** 条（同一输入三档，证明解码正常） | demo.md §5/§10 |
| 16 | T6 移交 | 时序计数由**调用方适配层**并列消费（D1-v3 起落在 tests：`print_temporal_stats`，tests/ai/neural_network/v3/test_v3_acceptance.cpp:668；demo 仅在推导出多任务时持有 store），`SessionStats` **无时序字段**、未内置；关联容差按解码后**被边界裁剪的框短边**计算，接真实后端需复核 | demo.md §6/§11；postprocess.md §9.8 |
| 17 | T6 移交 | `RawPrediction` 仍是「4+nc+kpt_channels 行 × anchors」合并口径；det/kpt 双张量 → 合并的通用适配未做；真实多任务资产缺失、导出布局待接 | demo.md §6 |
| 18 | T11 结论 | demo **不参与三臂对拍**、不作比值来源；本页 bench 全部来自 bench/tests | demo.md §11；本页 §2 |

## 8. 临时产物清理清单（清单与归属；2026-11-18 已按用户授权清理）

2026-11-18 用户授权收尾清理：本轮提交前已删除 `t1_v3_logs/` … `t12_v3_logs/`、`t9pre_v3_logs/`、`t11_v3_logs/` 与 `t3_fix_review2_smoke.*`；下列路径仅作**来源记录**（不可再打开），命令与数字可按手册重跑复现。

| 目录/文件 | 归属 | 处置 |
|---|---|---|
| `t1_v3_logs/` … `t11_v3_logs/`、`t9pre_v3_logs/`、`t12_v3_logs/` | 各任务取证（T1–T12） | 2026-11-18 用户授权清理：**已删除**（仅留本页来源记录） |
| `t12_v3_logs/{office,multitask,space_maxpool,roundtrip_*}.onnx` | T12 导出证据 | 随 `t12_v3_logs/` 清理（可重跑 `test_onnx_export_multitask` 复现） |
| `t12_v3_logs/qa1_*`、`anchors_final_*.out`、`bench_t12_w*.out`、`qa_docs_inline_intraop.out` | T12 质量轮/文档收口取证 | 随 `t12_v3_logs/` 清理（仅作来源记录） |
| `t6_v3_logs/check_anchors.ps1` | 锚点工具原文件（跨任务复用） | 随 `t6_v3_logs/` 清理；正式副本见下行 |
| `docs/compose/tools/check_anchors.ps1` | 锚点工具的**正式副本**（T12 新建目录） | 保留；用法 `pwsh -File docs\compose\tools\check_anchors.ps1 -Md <页> -Root .` |
| `_ros_cmake_probe/`、`src/rhi_vulkan/`、`include/rhi/vulkan/`、`tests/rhi/*` | 用户并行改动 | **不清理、不改动** |
| `include/engine/asset/model/pmx_model.*`、`tests/engine/test_model_dispatcher.cpp` | 外部并行改动（非本任务） | **不清理、不改动** |

## 9. 提交边界

- 各收口子轮**未做任何 git 回滚/暂存/提交**（§7 台账记录口径）；最终提交由 T12 收尾子轮（`t12-cleanup-commit`）按下方白名单执行（无 amend、无 reset、无回滚）。
- 提交时只暂存本方案路径（docs/compose/plans/…、v3 源码/测试/手册、README/CONTEXT 的 V3 记录），不夹带 §8 表中用户并行改动与外部改动；`t*_v3_logs` 取证目录已按授权清理、**不入提交**。
- 截止本页写作时：HEAD `ecdc0786`；`git status --porcelain` **97 行**（开工 97 行）；本收口轮只改 `docs/开发手册/ai/neural_network/v3/*.md` 与**新增** `docs/compose/tools/check_anchors.ps1` 及 `t12_v3_logs/` 内新日志（未增删跟踪文件、未改任何源码/测试/CMake/方案既有行）。

## 10. pose 接入验收（T7 用例索引 + T8 文档同步口径）

方案：docs/compose/plans/2026-11-29-yolov8-pose-原生接入与提速.md §6 T7/T8。本节只登记**可复现的用例与口径**；数字取自 T7 实跑（证据 `build/t14_pose_evidence/t7_*.log`）。

### 10.1 test_pose_e2e 四个逻辑用例（进 ctest，`SKIP_RETURN_CODE 77`）

| 用例名（debug::test 套件 `pose_e2e`） | 覆盖 | 关键断言 / 实测 |
|---|---|---|
| `pose_e2e.e2e` | 真实魔改 pose 端到端：lowering → 真实权重绑定 → CPU 执行 → 公共合并 → **裁剪链 4 步** → 时序（1f 与 3f 按帧序）；并入 pose_head 创建路径覆盖 | `records/targets/vision_pass=2/2/2`（1f）；3f frame0 `targets=0 temporal_unstable`、frame1/2 `=2`；`trace` 精确 4 步；`priority=0`、`d/ao=null`；`plan_hash=4cd7338e233d2fb5` `nodes=38 outputs=2`；v1 `create("pose_head")` 失败 + 删 `kpt_shape` ⇒ `V3C1001 + V3IR2003` |
| `pose_e2e.native` | 原生 pose A 案（单类 17 点、类无关共享通道 51）：lowering → 执行 → 解 17 点 → 显式 not_applicable → **不调 `run_postprocess`** | 17 点全 finite 且 `vis∈(0,1)`；7 项 not_applicable 清单打印 + 6 项在清单断言；`g_run_postprocess_calls` **delta=0** |
| `pose_e2e.crop` | 作物 kp 正负实证：`gather_keypoint` 作物 ⇒ `nullopt`、非作物 ⇒ 原样；`finalize_pose_records` 作物带 kp ⇒ `V3P1006` | 正反两向断言齐备（真帧 `crop_records=0` 是「本帧无作物类检出」，不是过滤） |
| `pose_e2e.ledger` | 5 个 `plan_hash` 台账**实跑**断言（不是硬编码打印） | `dc1972e3b1876bbb` / `994217e5d4df800d` / `f8efbc7059e7284a` / `bb0067336ec62d80` / `9e329b572655bcbb` + `rule_set_version=a2065fe544f6ef8f`（前两行，注册了融合规则）+ office `nodes=37 outputs=1`（**IR** 37 节点；融合后 plan 为 23 节点）。**T9 换值**：`3438dcde6ccf0240` → `994217e5d4df800d`（demo_office，budget=32）、`041c8bda42cf7007` → `f8efbc7059e7284a`（accept_office，budget=4）、`680b0be2f26cef6b` → `a2065fe544f6ef8f`（RuleSetVersion，多一条融合规则）；`dc1972e3b1876bbb` / `bb0067336ec62d80` / `9e329b572655bcbb` **逐字未变**（这三行的注册表不含融合规则） |

用例注册位置：tests/ai/neural_network/v3/test_pose_e2e.cpp:1452 / :1461 / :1466 / :1471（注册顺序 e2e → native → crop → ledger，`crop` 依赖 `e2e` 写入的计数）。

**日志标记新口径（T7 修复轮已迁 `debug::test`，旧标记作废）**：

| 项 | 新口径（手册引用测试输出一律用这个） | 已废口径 |
|---|---|---|
| 单用例 | `[ RUN ] pose_e2e.e2e` → `[ OK ] pose_e2e.e2e` | ~~`[T7-CASE] PASS e2e`~~ |
| 汇总 | `[==========] 4 tests ran` / `[ PASSED ] 4`（失败时 `[  FAILED  ]`） | ~~`[T7] summary passes=131 failures=0`~~ |
| 业务取证行 | 仍在（printf，非框架标记）：`[T7-POSE]` / `[T7-NATIVE]` / `[T7-LEDGER]` | — |
| 断言计数 | 框架只报用例级 PASSED；静态 `DEBUG_EXPECT_*` = 94 处（与迁移前 `ck.expect=94` 1:1） | 旧动态 `passes=131` 不再打印 |

### 10.2 资产缺失 ⇒ `[SKIP]` + 77（三路前置分支 + ctest 口径）

| 路 | 触发 | 行为 | 位置 |
|---|---|---|---|
| 1 | `--simulate-missing-asset` | 先打印 `[SKIP] …` 再 `return 77` | tests/ai/neural_network/v3/test_pose_e2e.cpp:1478 |
| 2 | 环境变量 `MYLIB_FORCE_ASSET_SKIP` 非空 | 打印 `[SKIP] …` + `return 77` | tests/ai/neural_network/v3/test_pose_e2e.cpp:1485 |
| 3 | 真实资产缺失（`test_assets::missing_assets`） | 打印缺失清单 + `return 77`（严格模式返 1 为既有设计） | tests/ai/neural_network/v3/test_pose_e2e.cpp:1494 |

- 三路全部位于 `run_all_tests` 之前 ⇒ **不静默通过**；CMake 登记 `SKIP_RETURN_CODE 77`（tests/ai/neural_network/CMakeLists.txt 的 `test_pose_e2e` 目标）。
- ctest 口径：缺失时该用例显示 `***Skipped` 并列入 `did not run`（exit 0）；`ctest --output-on-failure` 对 Skipped 用例**不回显** `[SKIP]` 行（既有口径），`[SKIP]` 与 77 需直跑 exe 验证。
- **依赖资产（缺失即 77）**：`examples/yolov8_demo/res/models/yolov8n-pose-关键点-框选/yolov8n-pose-关键点-框选.onnx`、`examples/yolov8_demo/res/models/yolov8n-office/yolov8n-office.onnx`、`examples/yolov8_demo/res/models/yolov8n-office-old/yolov8n-office-old_config.json`、`build/t14_pose_evidence/input_letterbox_C_real.npy`（T1 确定性 letterbox 输入，`fnv1a64=15984778463476286400`，gitignored）——**T9 必须在同一工作区保留该 .npy**。

### 10.3 原生 pose A 案：fixture 口径（★ 主落点，三处标注不得撤）

工作区**没有**原生 17 点真实资产（T2 登记）。`pose_e2e.native` 采用「**对真实资产做受控图形手术**」生成 fixture：

| 口径 | 说明 |
|---|---|
| 拼贴方式 | 共享主干 initializer **全部真实**；仅 cv4 尾 1×1 conv `9→51`（真实 kernel 循环拼贴）、cv3 尾 `4→1`（取 channel 0）、8 个 reshape 常量与输出通道改 `K=17 / nc=1` |
| **数值不当原生真值** | 只验证「**K 无关支持面**」：lowering 成功 + 可执行 + 解出 17 点 + 显式 not_applicable + `run_postprocess` delta=0。**其数值绝不可当作原生 yolov8n-pose 的真值**，也不得用作任何精度/对拍结论 |
| **K 无关性仅形式成立** | fixture 的权重是拼贴/截取产物 ⇒ 「K 任意都成立」只在**结构/形式**上成立（K=17 能过 `kpt_shape`/`3K` 自洽与执行），**不是**对官方 17 点模型的数值验证 |
| **三处标注不得撤** | ①用例日志首行；②`build/t14_pose_evidence/t7_SUMMARY.txt`；③T7 检查点（`docs/compose/checkpoints/s-1b18a62da4/s-195081ce58__T7-pose-tests-实现轮.md`）。**后续任何轮次不得删除这三处标注**，除非补上真实官方 `yolov8n-pose.onnx` 资产并重做数值取证 |
| 备选出口 | 原生资产缺失时整体 SKIP 77（用例已留该路径） |
| 上游登记 | T7 质量轮判定「可接受为支持面证明」，**最终裁定属 T9**（原生 fixture 可接受性） |

交叉链接：支持面与 `pose_head` 契约见 [frontend_onnx.md](./frontend_onnx.md) §6.1/§6.3；4 步链与字段口径见 [postprocess.md](./postprocess.md) §13。

### 10.4 原生 A 案的 7 项 `not_applicable` 清单

`v3.pp.nms` / `v3.pp.class_gather` / `v3.pp.box_gate` / `v3.pp.safety_zone` / `v3.pp.allowed_offset` / `v3.pp.temporal` / `v3.pp.risk_grading` —— **全 7 项**逐条打印 `not_applicable`（原生 A 案只要求 lowering/执行/解 17 点，不伪造作物/打击语义），并断言其中 6 项（除 `nms` 外）在清单内；`run_postprocess` 调用计数 **delta=0**、无 `FrameDocument` 产生。位置：tests/ai/neural_network/v3/test_pose_e2e.cpp:1157（清单）/ :1170（delta 断言）。

### 10.5 其它 pose 相关用例

| 用例/入口 | 覆盖 | 位置 |
|---|---|---|
| `matcher` 套件 8/8 | 含两条 pose 前端负例（`pose_exit_concat_third_path_unrecognized` / `pose_missing_kpt_shape_constant_rejected`）+ 资产缺失 `[SKIP]`+77 | tests/ai/neural_network/v3/test_frontend_onnx_matcher.cpp:577 / :602 |
| `test_v3_acceptance --pose` | 由 IR 图上事实自动派生 task JSON；`--model` 支持目录名/路径（UTF-8/ANSI 双候选，`wmain` 重解析宽字符命令行支持中文目录）；pose 分支接 4 步裁剪链 | tests/ai/neural_network/v3/test_v3_acceptance.cpp:1363 |
| `--task <json>` | 显式给任务/草种表配置（UTF-8 JSON）；缺省不给 ⇒ 不 attach | tests/ai/neural_network/v3/test_v3_acceptance.cpp:1364 |
| 台账回归 | 5 值逐条实跑（见 §10.1 ledger 行） | tests/ai/neural_network/v3/test_pose_e2e.cpp:1443 |
