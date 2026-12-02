# rhi-debug-layer-rework

> 状态：方案定稿，待实施（2026-11-29 用户裁定：只写方案，另排时间执行）。
> 来源：V3 执行器性能专项日志减负；检测报告 `docs/compose/reports/2026-11-29-v3-training-overlap-detection.md` §7。
> 范围裁定（用户 2026-11-29）：**R3 + R1–R3 全部重整，统一挂到 `RHI_DEBUG_ENABLE`**；追加日志打印开销度量。
> 前置事实：`rhi/debug/*` 从未被编译、`tests/rhi` 无任何 debug 专项测试 ⇒ 腐化未知，先跑 R0 探针再估工。

## 0. 目标与范围

rhi 自己的 debug 层（`include/rhi/debug/` 12 个头）设计完整但**从未被任何 TU 包含**，是死代码；DX12 热路径（`dx12_command.h` 等）每 dispatch/每 submit 无条件 `print(MES::_log, ...)`，实测 ~9k 行/s、~0.5 MB/s、每 20 s 轮转 10–17 MB，训练侧计时被日志污染。

**关键未知**：`tests/rhi` 下 30 个测试**零包含** `rhi/debug/*`（唯一的 debug 相关用例在 AI v3 侧，覆盖 `perf_timeline`）。因此这一层「腐化」与「正常」都无法排除 —— 只能靠一次 `RHI_DEBUG_ENABLE=1` 的**编译探针**定性（R0）。

本方案把 debug 层做成**真正可用的 rhi 设施**，并顺手减负：

- 单一开关 `RHI_DEBUG_ENABLE`（rhi 自有，零 AI 依赖；缺省 `_DEBUG ? 1 : 0`）；
- 关闭态：零成本——无对象、无字符串、无分支（obj 字符串检索 0 命中）；
- 开启态：运行时级别控制——verbose 才输出热路径追踪，info 采 GPU/资源数据，**程序退出时打印报告**（直接 I/O，绕开 message）；
- R3：DX12 逐 dispatch/逐 submit 的 `[DEBUG]` 全部改为懒求值宏，关闭态连字符串拼接都不产生；
- R4：量化日志打印开销（A/B + 计数），把「日志占了多少秒」变成证据。

## 1. 硬约束（全程遵守）

| 约束 | 含义 | 落地检查 |
|---|---|---|
| **C1 rhi 零 AI 依赖** | rhi 头不得 `#include` AI/，`RHI_DEBUG_ENABLE` 不得由 AI 头派生；联动只允许「rhi 与 AI 各自包含中立头 `include/mylib/debug_profile.h`」 | `git grep -n "AI/" include/rhi src/rhi*` 零匹配；`mylib/debug_profile.h` 不含 rhi/AI 头；联动实现处无 rhi→AI 包含 |
| **C2 不动顶层 CMake / cmake/** | 开关走头文件宏，不加 CMake option、不加 `-D` | `git diff --stat -- CMakeLists.txt cmake/` 为空 |
| **C3 关闭态零成本** | 关闭构型下 debug 类型/函数/字符串全部消失 | 目标 obj/exe `strings` 检索 `[RHI_DEBUG]`/`rhi-debug`/`profiler` 等 0 命中；同 obj 内 `V3R1003` 一类既有串可命中作灵敏度对照 |
| **C4 关闭态行为不变** | 训练/推理输出逐字节一致 | 关闭构型下重跑既有用例，输出 memcmp==0 或 bit-diff==0 |
| **C5 不动 message 模块语义** | 不新增全局 env、不改 print 语义 | `git diff --stat -- src/message include/message` 为空（R4 若需改另评） |
| **C6 退出期不得走 message** | 历史 0xC0000409 / 0xC00005 退出竞态 | 退出打印路径只用 fwrite/std::fputs 到 stderr 或显式文件句柄；grep 证明无 print/MES |
| **C7 包装不破坏动态类型** | `debug_device` 包装后 `rhi::get_active_device()` 的 `dynamic_cast<dx12_device*>` 必须仍成立 | 包装时把 inner 设为 active device（或 debug_device 提供 get_inner 并让解析走它）；perf_timeline 可用性用例保持 PASS |
| **C8 构建纪律** | 构建串行、定向 target、走 build 工具；demo 进程运行中不覆盖其 exe | 每轮构建前查 msbuild/link 进程；只构建库与测试 target |
| **C9 观测者效应如实标注** | R4 的计时本身有开销，报告里单列 | R4 报告区分「A/B 差值」与「计数器自身开销」 |

## 2. 验收基线

| 指标 | 现状 | 目标 |
|---|---|---|
| 关闭态日志量（DX12 训练） | ~9k 行/s、~0.5 MB/s、20 s 轮转 10–17 MB | **0 行/秒**（事件级日志保留） |
| 开启态（RHI_DEBUG_ENABLE=1，缺省级别） | — | 默认不输出热路径（level=error）；显式 verbose 才输出；采样数据 info 级 |
| 退出报告 | 无 | 启用时程序退出打印一次（GPU/资源/帧统计），关闭时不存在该代码 |
| 日志开销 | 未量化 | 同 exe 运行时级别 A/B：`level=none` vs `level=verbose`，给出 4.5 s/批 的差值（用户口径基线） |
| 训练 4.5 s/批 | 用户口径（含日志） | 关闭态下重测，差值即日志开销 |

## 3. 明确不做

- 不做 GL/VK 的真实时间轴（保留 `unavailable_perf_timeline` 位，不伪造数据）；
- 不改 `perf_timeline` 既有契约（`available()/begin_mark/collect` 语义不动）；
- 不把 debug 层接到 AI/v3 侧（AI 若要用，自行 `#include <rhi/debug/...>`，方向不变）；
- 不重写 message 模块、不改 print 的过滤语义；
- 不做多线程 profiler 的锁重构（先保持现有单锁，够用即可）。

## 4. 关键决策

- **单一开关**：`RHI_DEBUG_ENABLE`，定义在 `include/rhi/debug/rhi_debug_config.h`（新，极简、只含标准库），`debug_macros.h` 改为包含它（兼容旧名）。
- **两层控制**：编译期开关决定代码存在与否；运行时 `debug_level`（none/error/warning/info/verbose）决定输出多少。同一 exe 内可切级别做 A/B，无需重编。
- **追踪宏懒求值**：`RHI_TRACE(level, expr)` 展开为 `if (should_log(level)) print(MES::_log, expr);`，关闭态 `((void)0)`；`expr` 只在通过检查后才求值 ⇒ 关闭/低级别时不拼字符串。
- **GPU 数据来源**：DX12 用 T1 的 `perf_timeline`（QUERY_HEAP_TIMESTAMP）；GL 的 `gpu_timer.h` 维持 GL 专用、不纳入 DX12 路径。
- **退出打印**：profiler/statistics 在 `debug_context` 析构或显式 `shutdown()` 时汇总并**直接 I/O** 输出；不用 atexit、不碰 message。
- **包装透明**：`debug_device` 只转发、不改语义；创建时把 inner 设为 `rhi::set_active_device`，避免 `dynamic_cast` 断言（C7）。
- **调试联动（用户追加，2026-11-29；同日定稿）**：**不走运行期 bool 门**（分支预测再好也比不上 `#if` 整段剔除）。"AI 侧检测宏后直接 `#define RHI_DEBUG_ENABLE`" 不可行——宏是 TU 局部的：`profile_switch.h` 只被 v3 的 TU 包含，rhi 自己的 TU 看不到，同一个 inline 类型/函数在不同 TU 会编译出不同定义（ODR 违规/链接怪象），且方向变成 rhi→AI。可行解 = **把主开关定义点移到中立头** `include/mylib/debug_profile.h`：那里定义 `MYLIB_V3_PROFILE`（沿用 AI 旧名，缺省 `_DEBUG ? 1 : 0`）并派生 `MYLIB_DEBUG_PROFILE`；`rhi_debug_config.h` 里 `RHI_DEBUG_ENABLE` 缺省派生自 `MYLIB_DEBUG_PROFILE`，`profile_switch.h` 改为只 `#include` 该中立头 + 保留 0/1 自检。⇒ **改 `MYLIB_V3_PROFILE=1` 一处，两个调试层同时编译开启**，字面满足「AI 开后 rhi 自动开」，且无 rhi→AI 依赖、无运行期分支。
- **运行期级别只存在于「已编译进来的 debug 构建」内**：`debug_level`（none/error/warning/info/verbose）决定编译进来之后输出多少、是否采样；**不需要**它来决定代码是否存在，因此 Release 关闭构建里没有 `set_enabled` 这类热路径判定。
- **顺序**：R0（编译探针，定性腐化）→ R1a（中立主开关 + `RHI_DEBUG_ENABLE`/`MYLIB_V3_PROFILE` 派生 + `RHI_TRACE` 宏）→ R3（立刻减负）→ R1b（复活 profiler/statistics/device 包装）→ R2（接线 + 退出打印 + 联动）→ R4（开销度量）。R0 结果决定 R1b/R2 是「小修」还是「重写」，先做 R0 再估工。

## 5. 风险

- 死代码腐化：整层从未编译，可能出现宏/类型/命名空间冲突；R1 的代价不可预估，先跑一次 `RHI_DEBUG_ENABLE=1` 的编译探针再估工。
- `debug_device` 包装改变所有设备调用的转发路径；`active_device` / `dynamic_cast` / RHI 用例的假设需要逐条核对（C7）。
- `profiler` 单例 + `resource_tracker` 静态析构顺序；退出期打印若晚于日志管理器析构会崩（C6 的直接 I/O 已规避 message，但文件句柄仍需自查）。
- `gpu_timer.h` 硬依赖 `GL/glew.h`，若被 DX12 TU 误包含会破坏无 GL 构建。
- R4 的计时有观测者效应；A/B 用运行时级别切换可把重编噪声降到最低，但仍需标注窗口质量（沿用「无干净窗 ⇒ 用比值」的既有口径）。
- 训练进程正在运行，构建只能定向库/测试 target，demo exe 待用户停止后再重建。

## 6. 分阶段任务

### R0 · 编译探针（先定量，再动手）

**改动意图**：新增一个不入 ctest 的探针 TU（`build/` 下临时工程，或 `tests/rhi/probe/*.cpp` + `EXCLUDE_FROM_ALL`，同 `t10_gpu_probe` 口径），在 `RHI_DEBUG_ENABLE=1` 下逐个包含 debug 层头（`debug_layer.h`、`debug_device.h`、`debug_resource.h`、`profiler.h`、`statistics.h`、`frame_history.h`、`resource_viewer.h`、`buffer_inspector.h`、`texture_preview.h`），记录每个头「单独能否编译 + 报错清单」。只读取证，不改任何产品头。

**质量门**
- [ ] 每个头一份「可编译 / 失败原因」清单
- [ ] 失败项分类：缺 include / API 漂移 / 与现名冲突 / 依赖 GL
- [ ] 产出 R1b 的工作量结论（小修 vs 重写），作为是否继续 R1b/R2 的判据
- [ ] 探针不注册进 ctest、不改仓库 CMake

**两层头分工（R0 修复审查轮实验裁定，2026-11-29）**：这是 R1/R3 能否成立的分界，实测证据见 `build/_r0probe/rev/rev_report.md`。

- **宏层（永远编译）** `rhi_debug_config.h`：只含标准库 + `print.hpp`，定义 `RHI_DEBUG_ENABLE`、`debug_level`、`should_log`、`RHI_TRACE` 等宏。**不受 `#if` 包裹**——它自己就是开关。关闭态下 `RHI_TRACE` 展开为 `((void)0)`，不引用任何 debug 类。
- **重头（整头 `#if RHI_DEBUG_ENABLE` 包裹）**：`profiler.h`、`statistics.h`、`frame_history.h`、`debug_device.h`、`debug_resource.h`、`debug_layer.h`、`resource_viewer.h`、`buffer_inspector.h`、`texture_preview.h`、`metrics_timer.h`、`gpu_timer.h`。（`perf_timeline.h` 已于 2026-12-01 移出本名单，见下。）

**`perf_timeline.h` 不做整头包裹（2026-12-01 父裁定，R1b 前）**：该头已有自洽开关 `MYLIB_PERF_TIMELINE`（派生自 T1 的 `MYLIB_PERF_PROFILE`，未定义时整个接口消失，关闭态零成本已由 T1 契约达成），且是被产品真实包含的活跃设施（`dx12_perf_timeline.h:55`、`dx12_backend_register.cpp`、`profile_layer.cpp:33`）。若再套 `RHI_DEBUG_ENABLE`，在 `MYLIB_PERF_TIMELINE=1 && RHI_DEBUG_ENABLE=0` 组合（如 Release + 显式 -DMYLIB_PERF_PROFILE）下会使 `dx12_perf_timeline.h` 的 `#if MYLIB_PERF_TIMELINE` 段引用不到 `rhi::debug::perf_timeline` ⇒ C2039，破坏 T1 契约。它的 C3 由自身开关保证，不叠加第二层。
- **两类调用点纪律**（实测，二者不可混）：① **`RHI_TRACE` 调用点不需要 `#if`**（`mixed_gated.cpp` 两态全绿、E0=11406、`showIncludes` 只拉 1 个 debug 头）；② **重头类型/函数调用点必须 `#if`**（`mixed_ungated.cpp` E0 报 7 错，全部落在重头行：`C2039 render_statistics`、`C3861 record_draw`，`RHI_TRACE` 行 0 错）。
- **包含序规则**：任何写 `RHI_TRACE` 的头必须自己**直接无条件** include 宏层头。不能靠重头间接带入——`statistics.h` 根本不含 `debug_macros.h`，靠它带入会 C3861（E0 与 E1 都编不过）。
- **`debug_macros.h` 必须「删除迁走实体」**：把宏定义搬进宏层后，`debug_macros.h` 不能只写一句 `#include`（会 10 条 C2011/C2084 重复定义）；必须是「实体已迁走、本头仅留兼容 include」的形态（实测 `draft2` 两态全绿：E0 11390 / E1 57263，残留全 0）。

### R1 · 开关头与编译复活

**改动意图**：R1a 新增中立主开关 `include/mylib/debug_profile.h`——在其中**定义** `MYLIB_V3_PROFILE`（沿用 AI 旧名，缺省 `_DEBUG ? 1 : 0`）并派生 `MYLIB_DEBUG_PROFILE`；`rhi_debug_config.h` 的 `RHI_DEBUG_ENABLE` 缺省派生自 `MYLIB_DEBUG_PROFILE`，`profile_switch.h` 改为只 `#include` 中立头并保留 0/1 自检（定义点迁移，不改使用语义）。`rhi_debug_config.h` 另定义 `debug_level` + `should_log` + `RHI_TRACE` 宏（仅标准库/print.hpp 依赖），**`debug_macros.h` 的宏实体迁入它（迁移，不是转发**，见上「包含序规则」）；R1b 按 R0 清单修掉 `profiler.h`/`statistics.h`/`frame_history.h`/`debug_device.h`/`debug_resource.h`/`debug_layer.h` 的编译腐化；`gpu_timer.h` 保持 GL-only 不进 DX12 路径。

**C3 落地口径（R0 质量轮 + 修复审查轮裁定，2026-11-29 追加）**：R0 实测现有 `RHI_DEBUG_ENABLE` 只包住 94/4602 行（2.04%），**没有包住任何类定义**，只在 include 探针上会得到「obj 被整体丢弃」的**假绿**（Release 关闭态合并 obj 仅 649 字节、`rhi::debug::` 0 命中），直到 R2 真接线才爆。因此 R1b 的动作集除「按 R0 清单修编译腐化」外，**必须**追加：

1. **重头整头 `#if RHI_DEBUG_ENABLE` 包裹**：除宏层外的全部 debug 头（含新增 `metrics_timer.h`），照 `profile_layer.cpp:13` 的写法；实测 13 头 × 2 态 = 26 次编译 errors=0。**只包裹、不迁移实体是不够的**。
2. **`debug_macros.h` 的 `set_debug_level` 必须处理**：其函数体（原 L121-124）无条件 `print(MES::_log, "[RHI_DEBUG] 调试级别设置为: " + ...)`，是关闭态唯一**字符串**残留源（关闭态 obj 内 `[RHI_DEBUG]`=1、`调试级别设置为`=1）。**但只给它加 `#if` 不够**——实测 `whatif5a` 字符串归零后 `@debug@rhi@@` 符号仍剩 **669 个**（obj 237932）。C3「类型/函数/字符串全消失」只有整头 `#if` 满足。
3. `RHI_DEBUG_ERROR` 补级别门（现为无门无条件求值）；`RHI_DEBUG_API_CALL` 去掉死可变参；宏体改 `std::string_view` 省一次分配。

**质量门**
- [ ] `RHI_DEBUG_ENABLE=0` 与 `=1` 两态均可编译（编译探针 TU 各一次）
- [ ] **关闭态 C3 用「真实调用 TU」验证**（不是只 include）：TU 内实际调用 debug 层入口（含 `set_debug_level`、`render_statistics` 等重头类型），目标 obj 内 `[RHI_DEBUG]`/`调试级别设置为`/`rhi::debug::`/`@debug@rhi@@` 符号 **0 命中**；**同 obj 内对照串必须 >0 且是外部链接**（放匿名 namespace 只被 `RHI_TRACE` 引用会随宏丢弃，两态都读 0，自证不了检索有效性）。**口径裁定（2026-12-01，R1a 质量轮 P4 交裁）**：本条拆两层执行——① **字符串层**：无论调用点是否门控，`[RHI_DEBUG]`/`调试级别设置为` 等目标串在关闭态必须 0 命中（R1a 实测非门控直调亦为 0，PASS）；② **符号层**：以「产品真实形态」为准——`RHI_TRACE` 宏调用点零 `#if`（R3 形态）与重头调用点 `#if` 门控（R1b 形态）下，关闭态 `should_log`/`rhi::debug::`/`@debug@rhi@@` 必须 0；**非门控直调宏层 inline 实体**（`set_debug_level` 等）在关闭态残留少量实体符号属 `rhi_debug_config.h` 刻意设计（实体两态保留，头注释①C3 反证前提②R1b 优雅降级），不判 FAIL。**产品代码禁止非门控直调宏层实体**——该纪律对 R2 接线处生效。
- [ ] `RHI_DEBUG_ENABLE=1` 态同 TU 可编译并保留上述串与符号（证明不是把代码删掉冒充关闭）
- [ ] Debug `/Od` 构型同样达标（实测 whatif5 E0 obj 仅 11407 字节；Debug /Od 下 whatif5 才清零，`whatif5a` 仍有 49 处 `rhi::debug::`）
- [ ] rhi 头零 AI 引用（C1）

### R2 · 接线与退出报告

**改动意图**：context/device 创建处按 `RHI_DEBUG_ENABLE` 包 `debug_context`/`debug_device`；`profiler` 启停；退出期打印一份报告（帧数/平均帧时/GPU 时间轴/资源计数/泄漏检查结果），直接 I/O；包装不破坏 `active_device` 解析（C7）。**联动**由 R1a 的中立主开关完成（编译期，一处生效），R2 不再引入任何运行期门；`debug_level` 只控制「已编译进来的调试设施输出多少/是否采样」。

**质量门**
- [ ] 启用 + DX12：跑一次 demo/用例，退出时输出报告且进程退出码 0
- [ ] 关闭：不产生任何额外输出、行为与基线一致（C4）
- [ ] `perf_timeline` 可用性用例仍 PASS（包装后设备解析未断）
- [ ] 退出路径无 print/MES（C6 grep 证明）
- [ ] **联动**：`MYLIB_DEBUG_PROFILE=1` 构建里，打开 neural_network 调试层即得到 rhi 追踪与退出报告（无需第二个开关、无运行期 `set_enabled`）；`MYLIB_DEBUG_PROFILE=0` 构建里 rhi debug 符号/字符串 0 残留（C3）

### R3 · DX12 热路径减负

**改动意图**：`dx12_command.h`（逐 dispatch 的 `[DEBUG]`：根常量/描述符/句柄/Dispatch）、`dx12_command_queue.h`、`dx12_staging_buffer.h`、`dx12_descriptor_set.h` 的热路径日志改为 `RHI_TRACE(info/verbose, ...)`；`_err/_war` 与生命周期「创建/销毁」保留（info 级）。

**调用点纪律（R0 修复审查轮实验裁定，2026-11-29：不需要门控）**：R3 是纯文本替换，**每个调用点不写 `#if`**。实测依据：`RHI_TRACE` 只依赖永远编译的宏层头 `rhi_debug_config.h`，关闭态展开为 `((void)0)`；零 `#if` 写 13 处 `RHI_TRACE` 的 TU 在 Release E0 下：obj=11563、13 个采样串全 0、`[RHI_DEBUG]`=0、`should_log` 符号=0、`print@@` 符号=0、`@debug@rhi@@`=0、对照串=2、`/showIncludes` 只拉 1 个 debug 头；E1 下 obj=85602、14 串各=1；Debug `/Od` E0 obj=248407 同样全 0。反证：`should_log` 是 inline 函数（E1 下有真实修饰名，含正控直调 =4），同 TU E0 下 should_log=0 ⇒ 0 是真没引用而非搜不到。

**唯一的前置动作**：每个要写 `RHI_TRACE` 的头**自己直接无条件 `#include "rhi/debug/rhi_debug_config.h"`**（不能靠重头间接带入，见 §6 R1「包含序规则」）。实测 dx12 头现状：`RHI_DEBUG_` / `rhi::debug::` / `rhi/debug/` 出现次数 **0**，与 debug 层完全解耦；各 dx12 头 `print(MES::` 共 **314** 处（R3 的改造面）。

> 已撤回的错误结论：修复轮曾主张「整头 `#if` 必须配套调用点门控 ⇒ R3 每处调用写 `#if`」。对**重头类型/函数**调用点成立，对 `RHI_TRACE` **不成立**；其两难论证建立在「`RHI_TRACE` 住在被整头包的 `debug_macros.h` 里」这一错误前提上。`RHI_TRACE` 迁到永远编译的宏层后该两难不存在。

**质量门**
- [ ] 关闭态：日志 0 行/秒（目标：训练时日志文件不再增长，或仅事件行）
- [ ] 开启 verbose：原 `[DEBUG]` 信息仍可复现（抽样对照旧日志字段）
- [ ] 关闭态 obj 中无 `[DEBUG]` 串残留（C3）；无字符串拼接（代码复核）
- [ ] **关闭态用「真实调用 TU」验**：同一 TU 实际走 dispatch/submit 路径，目标 obj 内 `[DEBUG]` / `<DX12_Cmd>` 等串 0 命中，**同 obj 外部链接对照串 >0**；开启态同 TU 串仍在
- [ ] 既有 DX12 用例通过（同批次前后对比）

### R4 · 日志打印开销度量

**改动意图**：同 exe 运行时级别 A/B——`level=none` vs `level=verbose`，在相同窗口内跑同一负载，给比值；辅以 rhi 侧计数（调用数、字节估算、累计 print 耗时，仅启用态计数）。若需 message 侧精确耗时，另立小项评审（C5）。

**质量门**
- [ ] 给出 A/B 比值与窗口质量标注（无干净窗口径）
- [ ] 给出调用数/秒、估算字节/秒，与 `log_*.txt` 实测字节率交叉核对
- [ ] 报告单列计数器自身开销（C9）
- [ ] 关闭态该段代码不存在（strings 0 命中）

## 7. 偏差台账

### 7.1 R0 阶段（2026-11-29）

| 项 | 性质 | 处置 |
|---|---|---|
| **新增 `include/rhi/debug/metrics_timer.h`** | 实现细节，非方案偏差 | R0 实测 `statistics.h` 用了 `cpu_timer`/`frame_time_recorder`（定义在 **GL 专用**的 `gpu_timer.h`）却没包含它，直接补 `#include "gpu_timer.h"` 会把 GL 硬依赖传染进统计类（已实测无 GL 构建 C1083）。故把这 119 行纯标准库内容搬到新头，`statistics.h` 改包含它。方案只规定结果不规定手段，不触碰 C1–C9；该头同样受「整头 `#if`」约束。 |
| **R1b 动作集追加「整头 `#if` 包裹」+ `set_debug_level` 加 `#if`** | 方案内覆盖，补落地细节 | C3 原文已要求关闭态「类型、函数、字符串全部消失」，但 R0 前的 §6 R1 改动意图只写「修编译腐化」，未写如何达成 C3。已把落地口径补进 §6 R1（见该节「C3 落地口径」）。不修订 C1–C9 条文。 |
| **R0 探针产物位置** | 执行偏差（预期内） | 放在 `build/_r0probe/` 而非 `tests/rhi/probe/`，未改仓库 CMake、未注册 ctest。整目录为一次性产物，收尾时删除。 |

### 7.2 R0 实现轮与质量轮的事实订正

R0 实现者（子代理）在写完产物、未写检查点时崩溃；质量轮独立复核后订正三处笔误，结论不受影响：

- `device.h` 虚函数计数应为 **27 virtual / 21 pure**（报告误写 26/22）；`command_buffer` 的 33/28 正确。
- `profiler` 无 GL 构建的 C1083 实际定位在 `rhi/opengl/glew_init.h(7,10)`（经 `gl_utils.h` 链），非 `gpu_timer.h:13`。
- `debug_macros.h` 受 `#if` 包裹行数为 **72**（非 78）；全局实测 **94/4602 = 2.04%**。
- 12 个头 E0/E1 两态日志 **SHA256 逐字节相同**（强于报告「失败集一致」的表述）。

### 7.3 R0 修复轮 / 修复审查轮的结论订正（2026-11-29）

| 项 | 性质 | 处置 |
|---|---|---|
| **撤回「R3 每处调用写 `#if`」** | 证伪，已订正 | 修复轮主张「整头 `#if` 必须配套调用点门控」。实验证明该结论**只对重头类型/函数调用点成立**，对 `RHI_TRACE` 不成立（其两难建立在「`RHI_TRACE` 在被整头包的 `debug_macros.h` 里」的错误前提上）。已写入 §6 R3「调用点纪律」。 |
| **两层头分工与包含序规则** | 方案内补落地细节 | `rhi_debug_config.h`（宏层，永远编译）vs 其余重头（整头 `#if`）。任何写 `RHI_TRACE` 的头须自己直接无条件 include 宏层头（`statistics.h` 不含 `debug_macros.h`，靠间接带入会 C3861）。已写入 §4 与 §6 R1。 |
| **`debug_macros.h` 必须「删除迁走实体」** | 方案内补落地细节 | 只写一句 `#include` 会 10 条 C2011/C2084 重复定义；须「实体已迁走、本头仅留兼容 include」（实测 `draft2` 两态全绿：E0 11390 / E1 57263）。 |
| **C3 对照串必须外部链接** | 方案内补验收口径 | 对照串若放匿名 namespace 且只被 `RHI_TRACE` 引用，会随宏丢弃、两态都读 0，自证不了检索有效性。已写入 §6 R1/R3 质量门。 |
| **R1b 估工上调** | 订正 | 原估「~150 行机械样板 + 1 个新头」→ **~352 行**（整头包裹 13 头 × 约 +16 行 = +202 行，`debug_macros.h` 因把开关块提出去只 +10）+ 1 个新头 `metrics_timer.h` + 1 条包含序契约 + C3 验收口径改造。量级仍为小修（零算法、零数据结构、类型层零悬空）。 |
| **`r0_fix_report.md` 对质量轮的一处反订正** | 事实订正 | 质量轮记 `log/all12.E1.log` 为 26 条错误，实测 **19 条**（C2065×9 + C2664×2 + C3646×2 + C3668×3 + C3861×1 + C4430×2），重编 E0/E1 各 19 条，三者一致。 |

### 7.4 R1a 质量轮裁定与问题处置（2026-12-01）

| 项 | 性质 | 处置 |
|---|---|---|
| **P4 符号层口径**（关闭态非门控直调宏层 inline 实体残留少量 `rhi::debug::` 符号） | 验收口径裁定 | 按 §6 R1 质量门第 2 条的「口径裁定（2026-12-01）」执行：字符串层 0 命中硬性、符号层以产品真实形态为准、非门控直调宏层实体残留不判 FAIL（刻意设计）。**R1a 判 PASS**；产品代码禁止非门控直调宏层实体，该纪律对 R2 接线处生效。 |
| **`perf_timeline.h` 移出整头包裹名单** | 方案字面 vs T1 契约冲突，以契约为准 | 方案 §4「两层头分工」原名单含 `perf_timeline.h`；该头已有自洽开关 `MYLIB_PERF_TIMELINE`（T1 契约）且被产品真实包含，叠加 `RHI_DEBUG_ENABLE` 会在 `MYLIB_PERF_TIMELINE=1 && RHI_DEBUG_ENABLE=0` 组合下产生 C2039。已按 2026-12-01 父裁定移出名单（见 §4 该处说明）。 |
| **P1 悬空引用**（4 个文件头注释指向不存在的「R1a 报告（build/_r1a/）」） | 注释腐化 | **R1b 轮修正注释**，改指本方案文件或开发手册；`build/` 为一次性产物、收尾即删，不得作为注释引用目标。影响面分析实存于 `build/_r1a/qa/qa_report.md` §6。 |
| **P2 手册不同步**（`debug_macros.md` 严重过时、缺 `rhi_debug_config.md`、`rhi/README.md` L42/L191） | 文档同步欠账 | **R1b/R2 轮同步**开发手册（`docs/开发手册/rhi/debug/*.md`）。 |
| **P3 「缺省 0」过时自述 ×3**（`test_v3_profile_layer.cpp:6`、`tests/ai/neural_network/CMakeLists.txt:3088-3091`、`profile_layer.h:6`） | 注释文本过时 | **R1b 轮顺带修正**（仅注释文本，不改行为）。 |
| **P5 实现者自述 E1 obj=167553 系 stale**（源码晚于 obj） | 事实订正 | 新鲜值 **167588**，不需修复，以此为准。 |
| **P6 沙箱导致 `r1a_build.ps1` 未原样运行** | 环境事实 | 记录在案；数值结论不受影响。 |
| **语义变化（`MYLIB_V3_PROFILE` Debug 缺省 0→1）编译级 PASS**（5 个受影响 TU 翻转态 0 错） | 已验证 / 部分 DEFERRED | 编译级 PASS；**运行级验证 DEFERRED → R2/最终质量轮**。 |
- [2026-12-01T11:45:01.426Z] 把用户刚裁定的两条 STANDARDS.md 符合性结论（§1.1 类名只记录不改名、§3.2 注释只清本轮新增面）写进方案 §7.5 偏差台账，作为后续修复轮与质量轮的判据。该编辑只有 1 处追加、不涉及代码，但按流程仍应由子代理执行；此处申请直接写入以免裁定悬空。

### 7.5 STANDARDS.md 接入与规范符合性裁定（2026-12-01）

用户于 2026-12-01 17:49 新建仓库根 `STANDARDS.md`（18:44 定稿，README L12 已挂入口），R1b 实施窗（17:30–18:15）实现者当时看不到该定稿。本轮起**新增审查维度 H（规范符合性）**，只如实记录差距、不判 R1b 违规。两条用户裁定：

| 项 | 性质 | 处置 |
|---|---|---|
| **§1.1 类名大驼峰 vs `include/rhi/debug/` 47 个蛇形类**（`cpu_timer`、`frame_time_recorder`、`debug_device`、`resource_tracker`…） | 规范符合性，**用户裁定 2026-12-01：只记录，本轮不改名** | 存量 45 个按 §0「未触碰的历史文件暂时容忍」不整改；R1b 新建 `metrics_timer.h` 带入的 `cpu_timer`/`frame_time_recorder` 一并容忍，改名留作独立整改任务。理由：R2/R3 未开工时先动 API 面会扩大改动面（含手册 13 份与 `debug_resource`/`debug_device` 全部引用），与「小修」定性不符。 |
| **§3.2 注释禁令（反引号 / `**` 加粗标记）** | 规范符合性，**用户裁定 2026-12-01：只清本轮新增/新建的文件** | 清理范围：`rhi_debug_config.h`（170/54）、`debug_profile.h`（54/16）、`metrics_timer.h`（44/6）、`debug_macros.h`（48/16）、`profile_switch.h`（30/14），以及 11 个整头包裹重头的 L4/L9 英文包裹注释（各 4/1）。`perf_timeline.h`（0/17）本轮按父裁定未触碰，按 §0 容忍。整行分隔线（=====、-----）保留，§3.2 明确允许；Doxygen 块注释起始符 `/**` 不算违规。只动注释、不动代码，改完重跑两态编译矩阵。 |

全库基线（父会话实测，供判定「历史惯性 vs 本方案引入」）：`include/` 下 392 个 .h/.hpp 带同类注释违规。⇒ 该禁令在存量上是普遍未落实状态，本轮只做「不扩大违规面 + 清理本方案新增面」。

### 7.6 测试债与聚合目标（STANDARDS §4.2 / §4.6，2026-12-01）

用户新增仓库根 `STANDARDS.md`（266 行，2026-12-01 定稿）中有两条此前未落实，用户已裁定并入本方案、作为 **R2 的前置任务（R1c 轮）**：

- **§4.2**「逐步删除腐化测试：长期红、断言空转、无断言纯打印的测试，修复或删除，不留僵尸目标。」
- **§4.6**「聚合构建目标 `test_<主分支>`（前缀沿用 test_，先例 `tests/ai/CMakeLists.txt:587` 的 `add_custom_target(test_ai DEPENDS ...)`），用途是「库代码改动后回归构建受影响的 test_<主分支> 与 examples」；腐化处置「允许直接摘除腐化项目（源与目标），但仅限文件最后改动时间明显久远者；近期改动的失败须查明修复，不得摘除」。

#### 7.6.1 用户三条裁定（2026-12-01）

| 编号 | 裁定 | 落地范围 |
|---|---|---|
| **J1 聚合目标命名** | 采用「腾出 test_rhi 给聚合目标」：把当前占用 `test_rhi` 目标名的单测改名/删除，让 `test_rhi` 成为 rhi 分支的聚合目标。**本轮只处理 rhi 分支**，其余分支同类撞名记入待办、不动。 | 删 `tests/rhi/test_rhi.cpp` + 其注册行 ⇒ 目标名空出 ⇒ `add_custom_target(test_rhi ...)` |
| **J2 腐化处置** | **删除** rhi 分支 4 个纯打印目标（源文件 + 全部注册段 + 聚合列表引用）。 | 见 7.6.2 表 |
| **J3 范围** | 并入本方案，作为 **R2 前置任务**（R1c 轮）。 | 只动 `tests/rhi/CMakeLists.txt` + `README.md` + 4 个源文件删除 |

#### 7.6.2 待删 4 目标的实测依据（2026-12-01 复核）

| 文件 | 行数 | 断言数 | mtime | 腐化形态 |
|---|---|---|---|---|
| `tests/rhi/test_rhi.cpp` | 14 | 0 | 2026-08-17 09:34 | 纯 `print(MES::_inf, ...)` 6 条 + `return 0`；零断言、零被测代码 |
| `tests/rhi/test_rhi_opengl.cpp` | 13 | 0 | 2026-08-17 09:34 | 同上 5 条 print + `return 0` |
| `tests/rhi/test_rhi_web.cpp` | 255 | 0 | 2026-08-17 09:34 | 纯 print + `system("mkdir ...")`（L18/L20）+ 写 HTML 文件 + `system("rmdir ...")`（L248/L250），唯一 `return 0` 在末尾（L254），**无任何失败路径**；`system()` 有副作用 |
| `tests/rhi/test_hlsl_compile.cpp` | 63 | 0 | 2026-08-17 09:34 | 读 `log/test_shader.hlsl` 打印字节 + D3DCompile；**该资产不存在**（`log/test_shader.hlsl` 无，全库无同名文件）⇒ 必然 `return 1`；且**本来就没注册 CTest**（`tests/rhi/CMakeLists.txt:215` 注释「开发辅助程序，不注册 CTest」） |

四者 mtime 均为 2026-08-17 09:34（距本轮 2026-12-01 约 3.5 个月），符合 §4.6「文件最后改动时间明显久远」的摘除前提。

`tests/rhi` 其余目标全部有真断言（`assert` / `DEBUG_EXPECT_` / 自写 `check()` + `g_failures`），**一个都不删**。复核计数（断言 token 数）：test_command_bridge 40、test_command_queue 16、test_command_queue_triple 69、test_device_caps 48、test_dx12_buffer_pool 75、test_gl_bind_state 45、test_gl_buffer_pool_overflow 20、test_http_server 11、test_resource_manager 12、test_rhi_deferred_submit 71、test_rhi_dx12 60、test_rhi_fallback_matrix 31、test_rhi_fp16_ext_probe 3、test_rhi_register_fallback 36、test_rhi_vk_buffer_pool 107、test_rhi_vk_context 50、test_rhi_vk_device_info 53、test_rhi_vk_resources 114、test_ui_rhi_batch 19、test_ui_rhi_batch_gl 21、test_websocket_server 18、test_webui_buffer 21、test_webui_device 25、test_webui_texture 15、test_webui_types 8。`test_copy_isolate`（213 行）为**手工运行的隔离实验**（`main` 内 `verify()` 比对 + 失败 `return 1`），有真实校验逻辑、非纯打印，保留并纳入聚合列表（它无 `add_test`，不是腐化）。

#### 7.6.3 命名冲突事实：`test_<分支>` 已被单测占用

全库 6 个分支的 `test_<分支>` 目标名当前都被该分支的「冒烟」单测占用（均为 `mylib_add_simple_test`）：

| 分支 | 占用位置 | 本轮处置 |
|---|---|---|
| communication | `tests/communication/CMakeLists.txt:11` | **不动**（记入待办） |
| message | `tests/message/CMakeLists.txt:11` | **不动**（记入待办） |
| network | `tests/network/CMakeLists.txt:11` | **不动**（记入待办） |
| parser | `tests/parser/CMakeLists.txt:11` | **不动**（记入待办） |
| **rhi** | `tests/rhi/CMakeLists.txt:11` | **本轮腾出**：删该行与 `test_rhi.cpp`，目标名改给聚合目标 |
| runtime | `tests/runtime/CMakeLists.txt:31` | **不动**（记入待办） |

全库 `add_custom_target(test_*)` 目前只有 `tests/ai/CMakeLists.txt:587` 的 `test_ai` 一处先例。其余 5 个分支的撞名腾挪是独立任务，需各自确认其「冒烟单测」是否有真断言（有则改名保留、无则按 §4.2 删除），不在本轮范围。

#### 7.6.4 聚合目标实现口径

- **条件目标必须用列表变量收集**：本目录的目标创建分布在 `if(WIN32)`、`if(WIN32 AND TARGET mylib_rhi_dx12)`、`if(TARGET mylib_rhi_vulkan)`、`if(OpenGL_FOUND AND glfw3_FOUND)`、`if(TARGET mylib_ui_rhi AND OpenGL_FOUND AND GLEW_FOUND)`、`if(_RHI_FALLBACK_LEN GREATER 2)`、`if(WIN32 AND TARGET mylib_rhi_dx12)` 等多个条件段内，**不能**像 `test_ai` 那样把目标名硬写进 `add_custom_target DEPENDS`（硬写不存在的目标名会让 CMake 在配置期或构建期报错）。口径：在**创建该目标的同一条件段内** `list(APPEND _RHI_ALL_TEST_TARGETS <name>)`，末尾统一 `add_custom_target(test_rhi DEPENDS ${_RHI_ALL_TEST_TARGETS})`。
- **Vulkan foreach 段**：目标名来自循环变量 `${_vk}`，在循环体内逐次 `list(APPEND ...)`（与 `mylib_add_simple_test` 同一处），不能硬写 4 个名字——其中 `test_rhi_vk_*` 只在 `MYLIB_RHI_WITH_VULKAN=ON` 且 `find_package(Vulkan)` 成功时存在。
- **空列表防御**：`list(LENGTH ...)` 判空后 `message(WARNING ...)`，避免 `add_custom_target` 静默建成空目标（空目标「构建成功」是假绿）。
- **不得与同名可执行目标共存**：`add_custom_target(test_rhi)` 与 `add_executable(test_rhi)` 同名会直接 CMake 报错，所以**必须先删 `test_rhi.cpp` 与其注册行**，再建聚合目标（J1 的顺序要求）。
- **R2 接入点**：R2 新增 `test_rhi_debug_layer` 时必须同步 `list(APPEND _RHI_ALL_TEST_TARGETS test_rhi_debug_layer)`，否则聚合目标漏构建该新测试。

#### 7.6.5 本轮明确不做

| 不做项 | 依据 |
|---|---|
| **examples 聚合目标** | `MYLIB_BUILD_EXAMPLES` 在 `cmake/Variables.cmake:30` 缺省 OFF（注：`build/CMakeCache.txt` 本地缓存被显式置 ON，属本地构型，非缺省）；且建 examples 聚合目标要动顶层或 `examples/CMakeLists.txt`，与 C2「不动顶层 CMake / cmake/」及本轮「只碰 tests/rhi + README」的范围冲突。§4.6 的 examples 聚合目标另立任务。 |
| **其余 5 个分支的 `test_<分支>` 撞名** | 见 7.6.3 待办；各自需先判定冒烟单测有无真断言，属独立整改。 |
| **其余分支的腐化测试扫描** | §4.2/§4.6 是全库规范，但本轮只清 rhi 分支已实测确认的 4 个；其余分支的腐化普查另立任务。 |
| **顶层 CMakeLists.txt / cmake/ 任何改动** | C2 硬约束；聚合目标写在 `tests/rhi/CMakeLists.txt` 内即可，`add_custom_target` 无需上层登记。 |
| **历史文档中的旧目标名** | `docs/compose/plans/`、`old/`、`docs/rhi_dev_log.md`、`CHANGELOG.md`、`CONTEXT.md` 与 `docs/开发手册/engine/core/context_host.md` 里的 `test_rhi_opengl` / `test_rhi_web` 是**当时的记录**，不改写历史。 |

### 7.7 R2 质量轮裁定（2026-12-02，会话 s-7e051fb436）

R2 质量轮总裁定 **PASS**（证据 `build/_r2/qa2/qa2_report.md`，检查点 T-R2-r2-qa-质量轮；关键数值全部独立重编重数，未采信实现者自述）。处置裁定：

| 项 | 裁定 | 内容 |
|---|---|---|
| **D debug_device 默认关闭** | **父裁定：接受** | 质量轮实测 include/rhi 下 97 处 `dynamic_cast<dx12_/gl_/vk_*>` 结构性分派（dx12_command.h:155 抛 rhi_error、:746 静默 return）；「解析走 get_inner」救不了资源层包装。默认关闭是唯一不破坏 C4 与后端分派的选择。代价：启用态退出报告资源计数恒 0，设备 API 追踪/资源登记在产品路径不生效；资源包装感知另立任务。 |
| **P-qa2-1 §3.2 注释违规 9 处** | 并入 R4 实现轮清理 | debug_exit_report.h `**`×3（L22/32/33）、debug_hook.h 反引号×2（L11/12）+ `**`×2（L6/18）、test_rhi_debug_layer.cpp `**`×2（L10/57）。只动注释，改后重编两态确认零破坏。 |
| **P-qa2-2 check_leaks→print C6 旁路** | 不阻塞，记最终质量轮必查 | debug_context::shutdown→check_leaks() 在泄漏场景走 `print(MES::_err)`（debug_resource.h:90/96/99 无 #if），启用态泄漏时退出期触碰 message；本轮泄漏=0 未触发。 |
| **P-qa2-3 dx12_command.h:746 静默 return** | 记录 | 包装失效形态是静默 return 而非抛异常，比实现轮描述更隐蔽，强化 D 项默认关闭正确性。 |
| **P-qa2-4 debug_exit_report.md L26 表述** | 记录 | 手册把 std::cerr 列禁与实现缺省写 stderr 并存，表述易误读，最终轮顺带澄清。 |
| **C4 memcmp / 运行级联动 / 真实 DX12 退出报告** | DEFERRED → 最终质量轮 | 沿用 §7.4 先例；编译级根因已闭合。 |

### 7.8 R4 实现轮裁定与结论（2026-12-02，会话 s-7e051fb436）

R4 实现轮完成（证据 `build/_r4/r4_report.md`，检查点 T-R4-r4-impl-实现轮），待质量轮复核。度量结论（质量轮复核前为暂定）：合成负载 6 窗口交错，none 窗口 4–5 µs vs verbose 窗口 7.75–8.85 s，主结论取绝对差值 **≈272 µs/次输出**（3 万次 / 8.167 s；比值 1.6e6–2.1e6 因 none 微秒级抖动离散，按无干净窗口径不取比值）；历史训练日志交叉核对 186 s / 92.8 MB / 997,635 行 ≈0.5 MB/s、5,364 行/s，与计数器估算闭环（误差 <8%）。计数段在 trace_write 内部、none 态不进函数 ⇒ 差值不含观测者效应（C9 达标）；计数器自身 ≈55–90 ns/次（0.02–0.03%）单列。

| 项 | 裁定 | 内容 |
|---|---|---|
| **U3 R4 度量设施去留** | **父裁定：保留** | 计数设施放宏层 rhi_debug_config.h（trace_stats_aggregate + read/reset，`#if RHI_DEBUG_ENABLE` 内），关闭态不存在（strings 0 命中已证），产品代码零改动。保留供 U1 训练窗口复测；最终收尾时用户可要求整体回退（删 trace_write 计数段 + 2 函数）。 |
| **U1 真实训练 A/B** | **DEFERRED** | 需用户配合训练窗口（C8：不得打扰训练进程/覆盖其 exe）。合成负载 + 历史字节率交叉核对作为替代证据，报告如实标注；训练窗口可用时用保留设施复测。 |
| **U2 message 侧精确耗时** | 维持 C5 不做 | 另立小项。 |
| **P-qa2-1 处置** | 已闭环待复核 | 9 处 §3.2 违规清零，复扫 0/0/0，两态编链实跑 exit 0。 |

### 7.9 R4 质量轮裁定（2026-12-02，会话 s-7e051fb436）

R4 质量轮总裁定 **PASS**（A–I 全项通过，证据 `build/_r4/qa/qa_report.md`，检查点 T-R4-r4-qa-质量轮；关键数值全部独立重编重测复算）。核心结论独立复现：日志 180,013 行与 6×30,000 精确闭环；272.2 µs/次；trace_write 占比 99.89%；字节率闭环误差 1.2%；C9 观测者效应排除成立；历史日志 92,770,382 B / 997,635 行 / 35,050 dispatch 三数精确复现，12-02 日志 dispatch 计 0。**引用 r4_report.md §3.4 数字时以质量轮重算值为准**（该报告是 build/ 下临时产物，收尾清理，P1–P3 文本订正不派修复轮）。272 µs/次为合成负载口径，U1 真实训练 A/B 维持 DEFERRED（§7.8）。

### 7.10 最终质量轮（路线 1 收口）与修复闭环（2026-12-02，会话 s-7e051fb436）

最终质量轮（final-qa）首轮总裁定 **FAIL（阻塞 B1）**，修复轮（final-fix）+ 修复审查轮（final-review）后**改判 PASS**（证据：`build/_final_qa/final_qa_report.md`、`build/_final_qa/fix/fix_report.md`、`build/_final_qa/fix/review/review_report.md`；检查点 T-FINAL-final-qa-质量轮 / T-FINAL-final-fix-修复轮 / T-FINAL-final-review-修复审查轮）。

**B1（本轮拦下的真实回归）**：R2 在 context.h:41 引入 debug_hook.h include 后，宏层 `namespace rhi::debug`（永编译）经 gl_context/gl_device.h 传导，test_gl_bind_state + test_rhi_fp16_ext_probe 两 TU 报 C2872「debug 不明确」（全局 ::debug vs rhi::debug），聚合目标两态构建失败。R1c 全量聚合（20:12）早于 R2（22:33），R2/R4 只定向编过新测试，全量聚合从未重编 ⇒ 由最终质量轮拦下。**最小修复**：两 TU 共 5 处 `debug::test::` → 显式 `::debug::test::`；修复审查轮独立重编两态全量 27 目标 errors=0/warnings=0、2 exe 真跑 exit 0。**结构性风险记录**：顶级撞名未做结构性修复，未来新 TU 写 debug::test 需复用 `::debug::test::` 根限定写法。

**修复轮其余项（修复审查轮全确认）**：F2 dx12_staging_buffer.h:769 `(void)e2;`（C4101 清零，语义不变）；P-FINAL-1 debug_layer.h 3 处 + profiler.h 1 处 §3.2 注释清零；P-qa2-2 check_leaks :100/:104 裸 `print(MES::_err)` → `RHI_TRACE(error)`（C6 旁路闭合，关闭态整头剔除无影响）。

**终态结论（对 §2 验收基线全达标）**：关闭态 DX12 日志 0 行/秒（12-02 日志 dispatch=0 复扫）；启用 verbose 可复现且 272.2 µs/次合成口径（质量轮订正值）；退出报告两态存在性差异成立；真实 DX12 退出报告五项齐全、timeline_available=1 为真实 QUERY_HEAP 取值；运行级联动探针 8/8 PASS（C7 真机 RTX 5060 成立）；C4 同构比对 PASS（22/23 ctest，唯一失败与 R3 基线逐字一致=D3DCompile 中文路径环境问题；3 个 DX12 用例日志规范化 diff=0）；C1/C2/C5/C6 终验全 0；聚合 test_rhi 27 目标两态全量构建全绿。

**维持 DEFERRED / 另立任务（非阻塞）**：U1 真实训练 A/B（需训练窗口，设施已保留）；F3 退出报告 MYLIB_RHI_DEBUG_REPORT 中文路径 fopen 失败静默回退 stderr（产品 build/bin 中文路径 ⇒ 文件落盘实际不可用，stderr 兜底正常）；F5 rhi/README L6 计数（实为 16 头/15 册）；P4 rhi_debug_config.h:187 注释「一次时钟读取」实为 2 次；R3 U2 dx12 手册 API 表残留 19 处；其余 12 dx12 头 226 处 print(MES::（范围外）；其余 5 分支 test_<分支> 撞名；examples 聚合目标；U2 message 侧精确耗时；R4 设施保留（父裁定 §7.8，收尾可整体回退）。

## 8. 检查点索引

（实施后追加）
- [s-9a424f738c] 固化全部任务 → E:\文档\work_space\C++\My_lib\docs\compose\checkpoints\s-9a424f738c（本次 4 个文件，载体共 4 个）
- [s-8fec9a9f5a] 固化全部任务 → E:\文档\work_space\C++\My_lib\docs\compose\checkpoints\s-9a424f738c（本次 3 个文件，载体共 7 个）
- [s-410cad07ad] T-R3-r3-impl-实现轮 → C:\Users\QQ302\AppData\Local\Temp\dsh-checkpoints\s-410cad07ad\T-R3-r3-impl-实现轮.md
- [s-410cad07ad] 固化全部任务 → E:\文档\work_space\C++\My_lib\docs\compose\checkpoints\s-9a424f738c（本次 7 个文件，载体共 14 个）
- [s-7e051fb436] T-R2-r2-qa-质量轮 → %TEMP%\dsh-checkpoints\s-7e051fb436\（R2 质量轮 PASS，裁定见 §7.7）
- [s-7e051fb436] T-R4-r4-impl-实现轮 → 同目录（R4 实现轮，裁定见 §7.8）
- [s-7e051fb436] T-R4-r4-qa-质量轮 → 同目录（R4 质量轮 PASS，裁定见 §7.9）
- [s-7e051fb436] T-FINAL-final-qa-质量轮 → 同目录（最终质量轮首轮 FAIL，阻塞 B1）
- [s-7e051fb436] T-FINAL-final-fix-修复轮 → 同目录（B1+F2+P-FINAL-1+P-qa2-2 修复）
- [s-7e051fb436] T-FINAL-final-review-修复审查轮 → 同目录（确认 B1 闭环）
- [s-7e051fb436] T-FINAL-final-qa2-质量轮 → 同目录（修复后质量轮 PASS，verdict 通过，终态见 §7.10）
- [s-7e051fb436] T-R4 质量轮结论：通过（4 个问题）
- [s-7e051fb436] T-FINAL 质量轮结论：通过（3 个问题）
