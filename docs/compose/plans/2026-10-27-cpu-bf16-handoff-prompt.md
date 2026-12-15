# neural_network CPU 侧 bf16 加速 接续提示词

> 交出方：DSH 会话 session-fffedde2-9351-4783-8a44-1c998bc5146b（2026-10-27）
> 计划文档：`docs/compose/plans/2026-10-27-cpu-bf16-accel.md`（硬约束 C1–C8、基线表、任务 T1–T6、风险 12 条、偏差台账 3 条）
> **接手前必读**：本文件 + 计划文档。**不要重新做方案探讨，直接进入实现阶段。**
> 入口动作：`longrun({"action":"adopt","file":"docs/compose/plans/2026-10-27-cpu-bf16-accel.md"})` —— **不要重新 plan**，重复 plan 会生成第二份文件、方案与偏差台账分叉。

---

## 0. 一句话现状

方案已**定稿并修订过一次**（用户在定稿后修正 bf16 计算语义 → 已按原生路线整体重写）。硬件/工具链可行性已由交出方**实测闭环**（原生 bf16 支持，见 §3）。你接手时**没有任何未结的探讨问题**，直接按计划 T1→T6 串行实现即可。

## 1. 用户裁决（2026-10-27 确认，**不得改判**）

| # | 裁决 |
|---|---|
| **E1 设备范围** | **纯 CPU 设备也激活**：解除 `dag_trainer.cpp:568` 的 CPU no-op 门（scope 门=autocast 含 CPU），并修订被 `test_dag_trainer.cpp:823-881` 钉死的断言；GPU 设备下的 CPU 段同样适用 |
| **E2 链路** | **仅训练**：推理链路（InferenceEngine）不新增精度入口 |
| **E3 标签表达** | **同一 autocast bool，自动选最高可用档** bf16>fp16>fp32；**零新增 TrainConfig 配置键**（母方案 C1b）；env 逃生键 `MYLIB_CPU_PRECISION=bf16|fp16|fp32`（先例 `MYLIB_GEMM_F16`） |
| **E4 计算语义（修订核心）** | **原生 bf16 计算**：操作数量化 bf16 后走原生 VDPBF16PS 点积，**累加恒 fp32**；**权重等一切存储恒 fp32**（不做 bf16 权重存储/序列化）；不支持时回退软解包+fp32 FMA。用户原话：「看看是否支持原生bf16，计算使用bf16，权重存储…使用fp32」「累加等计算需要fp32」 |
| **E5 覆盖范围** | **仅 conv2d 反向热点**（col 缓存 + dW GEMM，仿 P2-D/P2-E 样板）；dense/BN/激活等标量核不扩 |
| **E6 GPU 联动** | **不联动，CPU 专属**：GpuDType/shader/fp16_select 全部零改动（C6） |
| **E7 容差** | **按同公式换算**：dW 包络见 §5；e2e 三闸初值 ×2^3、定版走既有「实测×2 唯一校准」；**定版数值锁入测试前必须报用户确认（C8）**；ε₃ mAP=0.02 不放宽 |

沿用铁律（计划 §3 明确不做）：loss/optimizer/主权重/BN 统计 fp32 不翻案、检查点零改动、autocast=0 位级零变化（C2）、不改既有命名、不碰并行 t9 面。

## 2. 执行框架（longtask-workflow，与交出方同款）

1. **开场基线快照**：`git status` + `git log --oneline -1`。交出方收尾时基线 = **HEAD `6fdefcb9`**，脏文件 = `M docs/compose/plans/2026-10-27-t9-handoff-prompt.md`（并行 t9 任务，**不碰**）+ `?? docs/compose/plans/2026-10-27-cpu-bf16-accel.md`（本方案，未跟踪）+ 本提示词（未跟踪）。此后每轮以 git status 对比区分外部改动。
2. **路线 1、A 段严格串行**：T1 → T2 → T3 → T4 → T5 → T6，每任务「实现轮 → 只读质量轮 →（未过时）修复轮 → 修复审查轮」，**全部通过后最终质量轮**（全量编译+数据提取+跨模块对比）。A 段一旦开始必须全部跑完。
3. **每轮结束前写检查点**：`{系统临时目录}/dsh-checkpoints/T<N>-bf16-<轮次>.md`（任务名 ASCII，如 `T1-bf16-convert-实现轮`；路径以工具返回的 %TEMP% 为准，勿自己拼），交接摘要含完成项/未完成项/遗留风险/下一步建议。
4. **父会话不采信实现者自述，只信质量轮结论**；实现与质量轮一律 `subagent` 派发（子代理深度恒为 1，不得再派子代理）。
5. **C8 报数点（两处，必须停下来问用户）**：① T4 锁入 dW 包络公式具体系数前；② T5 e2e 三闸定版值锁入测试文件前。
6. 收尾按 skill 第四节：全部通过后**停下来询问用户**，不得自动收尾。

## 3. 原生 bf16 可用性——已实测，**不要重测**

| 项 | 结论 | 证据 |
|---|---|---|
| 硬件指令 | **支持** | 2026-10-27 一次性探针（%TEMP% 内 cl 编译）：`vdpbf16ps` 执行 reduce=32.0、`vcvtne2ps2bf16` 打包 0x3F00/0x3F80，SEH #UD 捕获未触发；`dumpbin /disasm` 确认发出的是原生指令（`62 F2 7E 48 52 C8 vdpbf16ps`） |
| 工具链 | **支持** | MSVC 14.51（`D:\Visual Studio\VC\Tools\MSVC\14.51.36231`）：`zmmintrin.h` 有 `_mm512_dpbf16_ps`/`_mm512_cvtne2ps_pbh`/`__m512bh`（注意 AVX512 系列在 **zmmintrin.h** 不在 immintrin.h，别搜错） |
| OS | 支持 | XCR0=0xE7（ZMM 态启用） |
| CPUID 位 | **矛盾挂账** | leaf7 EAX=0x00000001 EBX=0xF1BF97A9 ECX=0x00405FC6 **EDX=0x00000110**；候选位 EAX.5/EDX.17/EDX.23 全 0 但指令可执行——**位定义与实测不一致，未查明** |

**⇒ 运行时门控设计（已写入计划 §4，不得改成读 CPUID 位）**：`bf16_native_available()` = XCR0 ZMM 态 ∧ **一次性 SEH 执行实测（VDPBF16PS #UD 捕获 + 结果抽查）** ∧ 进程内缓存。这是本项目 fp16 探针「位读法必须配执行实测」纪律（`cpu_fp16_probe.cpp:15-19` 假阳性更正史）的正确用法。

探针残留（交出方产生，**收尾时清理**）：`%TEMP%\dsh-XOE9VZ\bf16_probe.{cpp,exe,obj}`。

## 4. 关键代码位置（省你重新调研）

### 4.1 混合标签机制（T2 主战场）

| 位置 | 事实 |
|---|---|
| `include/AI/neural_network/training/dag_trainer.h:62-66` | `TrainConfig::autocast` bool（唯一精度开关）+ loss_scale 字段 |
| `src/AI/neural_network/training/dag_trainer.cpp:565-582` | **门区**：`autocast_gpu = cfg.autocast && cfg.device != CPU`（:568，要拆）；`precision_scope(autocast_gpu)`（:572）；GradScaler 门（:582，**保持不变**） |
| `include/AI/neural_network/compute/compute_context.h:135-148` | `fp16_storage()` / `active_dtype()`（:146 返回 GpuDType，**值域不扩，C6**） |
| `include/AI/neural_network/compute/compute_context.h:537-567` | 单例 `fp16_storage_`（:540）+ RAII `precision_scope`（构造置位/析构复位，**契约不变**） |
| `include/AI/neural_network/gpu/gpu_tensor.h:30` | `enum class GpuDType { fp32, fp16 }`（**零改动**） |
| `tests/ai/neural_network/test_dag_trainer.cpp:823-881` | 钉死 autocast@CPU no-op 的双断言（告警文本+位级一致）——**按 E1 修订**：autocast=1+CPU 改档位/包络断言，autocast=0 位级断言**原样保留** |
| `examples/yolov8_demo/train_yolov8.cpp:526-537` | demo 菜单 CPU no-op 提示文案（同步改） |

### 4.2 fp16 样板（T3/T4 照抄对象）

| 位置 | 事实 |
|---|---|
| `include/AI/neural_network/core/fp16.h` | 全仓唯一 float↔half 单源（头注 :1-11 禁止第二份实现）；RNE 标量 :63-143、packed :156-189（奇数末字半空纪律）、F16C :203-252。**bf16.h 仿它写** |
| `include/AI/neural_network/core/gemm.h` | fp32 微核 AVX-512→AVX2→SSE→NAIVE 头内 inline；**P2-E half 操作数内核 `gemm_f16_micro_avx512` :708-851**；`gemm_f16/gemm_mt_f16` 声明 :1037-1056 |
| `src/AI/neural_network/core/gemm.cpp:327-530` | f16 分派、env `MYLIB_GEMM_F16`、`gemm_f16_set_force_fallback` 钩子、回退=unpack+fp32 路由。**bf16 分派照抄** |
| `src/AI/neural_network/operators/conv2d_operator.cpp` | :55-77 p2d pack/unpack + `p2d_half_storage()`（:62-64 接 fp16_storage）；:131-266 前向（col 打包 half 后真释放 fp32）；:342-470 反向（`f16_route` 判据 :359、dW 走 `gemm_mt_f16` :395-413、dX 恒 fp32 :446）；:1176-1187 sync 重建点。**行号已多刀漂移，先 grep 钉锚再动手（防盲搜，handoff-r2 §8.3 教训）** |
| `include/AI/neural_network/operators/conv2d_operator.h:137-160` | `cache_half_` + `cached_col_words_` per-instance 持久化模式（**档标记三值化的样板**）；四个填充点重置纪律（P2-D 修复轮实证的坑） |
| `src/AI/neural_network/core/cpu_dispatch.h/.cpp` | 指令集探测单例（GemmImpl 路由），**无精度轴**——bf16 门控落点候选 |

### 4.3 测试与手册

- 新增测试仿写对象：`test_fp16_convert`、`test_conv2d_half_cache`（dW 包络式在 :225-237）、`test_gemm_f16`（三位级纪律）、`test_yolov8_fp16_e2e`（三闸常量 :195-197：ε₁=5.39e-1、ε₂=1.569e-1、ε₃=0.02）、`test_fp16_perf_ab`（三臂）、`cpu_fp16_probe`（探针结构）。全部登记在 `tests/ai/neural_network/CMakeLists.txt`。
- 手册映射（一模块一手册）：新 `docs/开发手册/ai/neural_network/core/bf16.md`；改 `core/gemm.md`、`core/fp16.md`、`compute/compute_context.md`、`training/dag_trainer.md`、`operators/conv2d_operator.md`、`core/cpu_dispatch.md`（如动）、两份 README 汇总表。写作风格照抄同目录既有手册。
- 模块 README：`include/AI/neural_network/README.md`（GEMM 路由 :181-187 要补 bf16）。

## 5. 容差（C8 报数，已随方案呈报的初值）

- **dW 包络（双操作数量化，新式）**：`env = 2^-7·Σ|grad·col| + fp32 松弛（~eps·|dW| + 1e-4）`。推导：Δ=Σ(g·δc+c·δg+δg·δc)，|δ|≤2^-8|x| ⇒ (2^-7+2^-16)·Σ|g·c|。**锁入 test_conv2d_bf16_cache 前报用户确认**。
- **fp16 档原式不动**：`2^-11·Σ|grad| + 1e-4`（C7，env 强制后旧测试必须原样绿）。
- **e2e bf16 臂初值**：ε₁=4e-2、ε₂=8e-2、ε₃mAP=0.02（×2^3 换算，mAP 不放宽）；首轮实测后按既有唯一一次「实测×2」校准定版，**定版值报用户后才锁入**。

## 6. 环境陷阱（会浪费很多时间）

1. **cp936 代码页**：MSVC 编译含中文注释的 UTF-8 无 BOM 文件会 C4819 乱码、行号错乱、报一堆假错（探针实证）——**测试/头文件若含中文注释，注意编码**（既有源文件如何编码就如何保持）。
2. **BUILD-EXEC-GUARD**：一切构建类命令（cl/cmake/ninja/msbuild/ctest 间接构建）被拦时，**第一反应带 `sandbox_permissions`（最窄够用）原样重试同一命令申请提权**，被拒则停下向用户说明；**严禁** icacls/setintegritylevel、改 ACL、换构建目录、关安全策略（AGENTS.md 硬约束，且低完整性曾是上一任务崩溃根因）。子代理若回报无提权通道，转父会话执行并记偏差台账（t9 §7 有先例）。
3. **父会话写预算**：连续 2 次写操作后第 3 次会被 longrun 拦截 → 先 `longrun {"action":"note","reason":"…"}` 再继续；实现工作默认全派子代理。
4. **测试运行**：exe 落 `build/tests/<Config>/neural_network/`；65 个预存构建失败目标、e2e 间歇 0xC0000005（线程池×日志析构）是已知噪声——失败先复跑归因，**禁止放宽断言**。
5. **并行任务面**：t9 任务在改 `docs/compose/plans/2026-10-27-t9-handoff-prompt.md` 与 engine 侧，**基线之外一律不碰**。
6. **行号漂移**：dag_trainer/conv2d 经多刀，实现轮先 grep 关键符号钉锚，防盲搜。
7. web_search 工具当前无 API key（DEEPSEEK_API_KEY 缺失）；需要外部查证时用 web_fetch 抓已知 URL（raw.githubusercontent 不通，Bootlin Elixir 可用）。

## 7. 待办清单

| # | 事项 | 说明 |
|---|---|---|
| 1 | `adopt` 计划 + 基线快照 | §2 动作 1、2 |
| 2 | **T1** `core/bf16.h` 转换单源 + 单测 + 手册 | 软 RNE 为主、原生打包快路径门控且与软实现位级一致 |
| 3 | **T2** 标签三档化 + CPU 门解除 + test_dag_trainer 修订 + demo 文案 | E1/E3 落点；GradScaler 门不动 |
| 4 | **T3** `gemm_bf16/gemm_mt_bf16`（native+回退双路）+ 门控 + 测试 | E4；一致性用 γ_n 包络不断位级 |
| 5 | **T4** conv2d 反向接线 + bf16 缓存测试 + fp16 旧测归档 | **C8 报数点 ①**；四填充点重置纪律 |
| 6 | **T5** e2e bf16 臂 + 三臂性能 + 容差定标 | **C8 报数点 ②**；fp16 臂复测归因 |
| 7 | **T6** 文档汇总收口 | README/手册汇总表 |
| 8 | 最终质量轮（只读子代理，全量编译+数据提取+跨模块对比） | 父会话只信此结论 |
| 9 | 收尾（**先问用户**）：README/CONTEXT/里程碑 → 删临时件（含探针残留 %TEMP%\dsh-XOE9VZ）→ 提交（只暂存基线外本次路径） | skill 第四节 |

## 8. 已知风险（计划 §5 全 12 条，摘致命的）

1. **CPUID 位矛盾**：门控信猜测位会误判可用性——必须执行实测（§3）。
2. **dW 包络显著变宽 + e2e 初值 ×2^3 后首轮可能超限**：纪律是唯一一次「实测×2」校准；mAP 闸 0.02 失守 → **回报用户裁决，禁止二次放宽**。
3. **GPU 设备 CPU 段 fp16→bf16 会让已标定 fp16 臂漂移**：T5 必须复测，必要时 env 固定并归因。
4. **四填充点漏复位 → 陈旧档位错读**（P2-D 实证坑）；**奇数 ldb / 奇数 packed 末字半空**（fp16.h 纪律）。
5. **C1 位级铁律覆盖面极大**：autocast=0 轨零变化，bf16 路径完全分支隔离，禁止顺手重构。

## 9. 一句话交接

**原生 bf16 已实测支持、方案已按「原生计算+fp32 累加+fp32 权重存储」修订定稿，没有未结探讨。** 从 adopt 计划开始，按 T1→T6 串行走路线 1；三条不能忘：**门控用 SEH 执行实测不读 CPUID 位**、**两处 C8 报数必须停下来问用户**、**构建被拦第一反应申请提权、严禁降完整性/换目录**。
