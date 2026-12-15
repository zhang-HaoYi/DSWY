# T1-docs-inventory-实现轮

生成时间：2026-12-09T13:17:33.219Z
> 会话：s-f77ebcc957

## 本轮目标
[R1 / docs-inventory] 只读清点「V3 执行器性能专项」谱系遗留的开发手册欠账，产出可逐条落笔的修改清单（14 份文件 + 4 个收尾待处理项核实），零仓库写入。

## 变更文件
- 只读调研零仓库写入

## 关键决策
（无）

## 验证方式与结果
【零改动证明】开工 git status --porcelain = 522 行（20:47），收尾 = 521 行（21:09），连测三次恒 521。差额 −1 不是本会话造成：期间有并发写者改了 docs/开发手册/ai/neural_network/v3/gpu_backend.md（mtime 20:53:07）并删了 docs/compose/checkpoints/s-44fa8b5bcb/.handoff.json（其他会话）。本会话对仓库的写操作数 = 0（全部操作为 read/grep/glob/git show/git diff/Select-String）。收尾复验 gpu_backend.md 全文仍无 generation/世代/fold_cache/折权 字样，故本文引用的 gpu_backend 行号仍有效。

【源码事实基线（本清单所有「依据」列的行号，均以工作区为准）】
- include/AI/neural_network/compute/compute_context.h:153（initialize 成功出口 ++generation_）、:168（shutdown 末尾 ++generation_）、:223（generation()）、:231（advance_generation_for_test()）、:620-622（generation_ 成员与注释）
- src/AI/neural_network/operators/conv_bn_silu_operator.cpp:422-432（世代最先入键，:432 = fold_key_mix(cache_key, ctx.generation())）、:450-457（同世代 memcmp 命中语义）、:510-517（miss 后重折 + 新设备上传）
- include/AI/neural_network/operators/conv_bn_silu_operator.h:72-88（折权缓存注释 + invalidate_fold_cache/fold_cache_valid/hits/misses）、:110-114（成员）
- src/AI/neural_network/operators/conv_bn_silu_operator.cpp:83-87（MYLIB_CBS_FOLD_CACHE=0 关缓存）
- src/AI/neural_network/operators/conv2d_operator.cpp:89-142（列单元口径注释）、:163-174（conv_col_layout）、:179（conv_col_slice(c,n,j0,ncols)）、:421-438（total_units = 列单元）、:1960-1977（begin_forward_async 同口径）
- src/AI/neural_network/operators/batch_norm_operator.cpp:45-73（float_control(push)/(precise,on)/(pop) + bn_normalize_affine_loop）、:279-281（调用点）
- include/AI/neural_network/gpu/shaders/cbs_shader.h:21/87（fp32 GLSL/HLSL）、:154-159（k_conv_bn_silu_forward_fp16_glsl）、:241-244（k_conv_bn_silu_forward_fp16_hlsl，cbuffer 仍 13 int）
- src/AI/neural_network/operators/conv_bn_silu_operator.cpp:533-541（pick_shader 按 in_dtype 选 fp16 变体，name 后缀 _fp16）
- 工作区 src/AI/neural_network/v3/run/gpu_executor.cpp:654-665（注释「当前无显式拒绝 fp16 的键 ⇒ fp16_unsupported_nodes 恒 0」+ :659 const bool fp16_here = opts_.fp16;）—— cbs 已不排除；HEAD 版为 :311 `opts_.fp16 && pn.op_key != "conv_bn_silu"` + :314 ++fp16_unsupported_nodes
- tests/ai/neural_network/v3/test_gpu_parity_fp16.cpp:12-15/755-772（断言 unsupported_keys.empty() 且 cbs_ok；HEAD 版 :12/:496/:731-736 断言 ⊇{conv_bn_silu}）
- tests/ai/neural_network/test_gpu_dx12_cbs_silu.cpp:374-412（世代失效用例：同世代命中、shutdown→initialize 增量=2、gen2==gen0+2、misses0+2）
- include/AI/neural_network/v3/compile/compile.h:50-67（CompileOptions，:66 enable_fusion = false）
- include/AI/neural_network/v3/registry/registry.h:157-167（FusionRule 含 :165 weight_fold）；src/AI/neural_network/v3/registry/registry.cpp:270-284（融合节快照含 :280 has_weight_fold）
- src/AI/neural_network/v3/compile/exec_plan.cpp:189-193（canonical_json 含 rule_set_version）、:320-327（plan_hash = ir_hash|rule_set_version|bitmap_version）⇒ plan_hash 必然依赖 rule_set_version
- include/AI/neural_network/v3/run/profile_layer.h:132-174（timeline_sink / attach_rhi_timeline 声明）、src/AI/neural_network/v3/run/profile_layer.cpp:199-201/536-582（g_tl_sink/g_tl_attached 全仓无 set_timeline_sink 调用者 ⇒ timeline 恒空）；src/rhi_dx12/dx12_backend_register.cpp:70-73（T1 已注册 DX12 perf_timeline resolver）
- 顶层 CMakeLists.txt 实际 217 行（不存在 :2960）；tests/ai/neural_network/CMakeLists.txt:2958-2961 才是那条旧注释

================ 逐文件清单（可直接落笔） ================

### docs/开发手册/ai/neural_network/compute/compute_context.md
- 状态：需改（全新 API 面，当前零覆盖）
- 条目 1：行 85-95｜现文 initialize 流程第 7 步「7. `initialized_ = true`，返回 `true`。」与 shutdown「…→ `context_->shutdown()` → 复位状态」｜应改为：在 initialize 第 7 步后加第 8 步「8. `++generation_`：只有设备真正可用才推进（放最后，初始化失败路径不虚增世代）；随后返回 `true`。」；shutdown 顺序末尾补「→ `initialized_ = false` → **`++generation_`**（关闭边界同样推一次）」｜依据：compute_context.h:149-154、:158-169，既定事实 1
- 条目 2：行 97-101｜现文状态查询表只有 available()/backend()/last_error() 三行｜应改为：表下新增一段「**上下文世代 `generation()`**：`uint64` 单调计数，初始 0；`shutdown()` 末尾与**成功**的 `initialize()` 出口各 +1 ⇒ 一次完整 shutdown→initialize 跨**两个**世代（增量 = 2）；失败路径不推进。用途：算子级跨世代 GPU 驻留缓存（当前唯一消费方 = ConvBnSiLUOperator 的 `fold_cache_`）以它入键或据此失效，杜绝「同后端 shutdown→initialize 后命中上一世代已销毁设备的驻留 buffer」。纯追加字段，不改任何既有成员语义与调用点（未 shutdown 未重建 = 第 0 世代，与改前逐位一致）。」｜依据：compute_context.h:216-223，既定事实 1
- 条目 3：行 103-115（§4.2 之后）｜现文无 `advance_generation_for_test()` 任何记载｜应改为：新增小节「### 4.10 世代推进钩子」：「`std::uint64_t advance_generation_for_test()`：手动推进一次（等价「一次生命周期边界穿越」），仅供测试设施在无法物理重建设备时模拟世代失效；**生产代码零调用**（全仓仅定义处一处，调用者 0）——世代推进只由 `shutdown()`/`initialize()` 承担。」并给出消费方指针「`ConvBnSiLUOperator::fold_cache_` 键 + `invalidate_fold_cache` 注释同记」。｜依据：compute_context.h:225-231 + git grep 全仓 `advance_generation_for_test` 仅 1 处（定义），既定事实 1

### docs/开发手册/ai/neural_network/operators/conv_bn_silu_operator.md
- 状态：需改（折权缓存 + 世代失效整段缺失；fp16 存储核未写）
- 条目 1：行 143-157（§4.4 GPU 快路径 API 列表）｜现文只列 forward_device/forward_gpu_impl/backward_gpu_tensor/warm_prologue_params 等，**无折权缓存接口**｜应改为：在列表后新增「**推理态折权缓存（T6）**：`invalidate_fold_cache()` / `fold_cache_valid()` / `fold_cache_hits()` / `fold_cache_misses()`；环境变量 `MYLIB_CBS_FOLD_CACHE=0` 可关闭（仅 A/B 取数，回到每次重折+重传，缺省启用）。缓存内容是折后 `W'/b'` 的 GPU 驻留张量（`share_buffer`，无 host 镜像）。」｜依据：conv_bn_silu_operator.h:72-88、conv_bn_silu_operator.cpp:83-87/510-517，既定事实 2
- 条目 2：行 159（forward_device 分模式段）｜现文「推理态走 `forward_gpu_impl`，把 BN gamma/beta 与 running 统计预合成后跑单一 CBS 核」｜应改为：该句后追加「**折权缓存键（含上下文世代）**：键 = `compute_context::generation()`（**最先混入**）+ conv W/b 与 BN γ/β 的 `Parameter::version` + running mean/var 内容哈希 + eps + 结构（IC/OC/K/S/P）+ `in_dtype` + layout + 后端。**世代一变 ⇒ 键必变 ⇒ 必 miss ⇒ 重折 + 新设备上传**；同世代同键则 `memcmp==0` 命中，直接复用上次折叠并驻留的缓冲（语义与改前一致）。`invalidate_fold_cache()` 保留为**世代之外**的显式失效入口（绕过 version 直接改权、测试构造）。」｜依据：conv_bn_silu_operator.cpp:418-458/510-517、conv_bn_silu_operator.h:80-85，既定事实 2
- 条目 3：行 200-209（§5.2 训练态/推理态对照表）｜现文「GPU 前向｜逐子算子委托｜BN 预合成 + 单一 CBS 核」，无 fp16 行｜应改为：该表新增一行「| GPU 精度轴 | 子算子各自按 dtype | **fp16 存储（路线 A）**：`pick_shader` 按输入 dtype 选 `k_conv_bn_silu_forward_fp16_{glsl,hlsl}`，name 后缀 `_fp16` 独立缓存键；无 native 源 ⇒ 只计 `fp16_nodes`、不记 `fp16_unsupported_nodes` |」｜依据：conv_bn_silu_operator.cpp:530-541、cbs_shader.h:154-159/241-244，既定事实 5
- 条目 4：行 289-291（常见问题末）｜现文「**GPU 前向失败会丢结果吗？** 不会。`fallback_forward` 调 CPU forward…」｜应改为：追加一条「**shutdown 再 initialize 后第一次前向为什么必慢一次？** 因为世代变了：折权缓存键含 `compute_context::generation()`，`shutdown()` 与成功 `initialize()` 各 +1 ⇒ 跨两个世代，上一世代驻留的 `W'/b'` 缓冲属于已销毁设备，必须重折并重新上传。这是**正确性设计**（杜绝命中悬空 buffer），不是缺陷；一次 shutdown→initialize 的增量恒为 2。」｜依据：compute_context.h:150-168、conv_bn_silu_operator.cpp:422-432，既定事实 1+2

### docs/开发手册/ai/neural_network/gpu/shaders/cbs_shader.md
- 状态：需改（§3 常量表与 §4.1 流程只有 fp32）
- 条目 1：行 44-47（§3 常量表）｜现文只有两行 `k_conv_bn_silu_forward_glsl`（GLSL 430）与 `k_conv_bn_silu_forward_hlsl`（HLSL，DX12 原生）｜应改为：表补两行「| `k_conv_bn_silu_forward_fp16_glsl` | GLSL 430（路线 A，packed half） | `local_size_x = 16, local_size_y = 16` |」「| `k_conv_bn_silu_forward_fp16_hlsl` | HLSL（DX12 原生，路线 A） | `numthreads(16, 16, 1)` |」，并加一句「四个常量由 `gpu::shaders::pick_shader(fp32_glsl, fp16_glsl, fp32_hlsl, fp16_hlsl, "conv_bn_silu_forward", is_dx12, in_dtype)` 按**输入 dtype** 选择；fp16 变体的 `cfg.name` 带 `_fp16` 后缀（着色器池化键，共名会错命中 fp32 管线缓存）。」｜依据：cbs_shader.h:154-159/241-244、conv_bn_silu_operator.cpp:530-541，既定事实 5
- 条目 2：行 74-79（§4.1 内核流程）｜现文四步只描述 fp32：`sum = bias'[oc]`、三层循环累加 `X*W'`、`sig=1/(1+exp(-sum))`、写 `Y=sum*sig`｜应改为：四步后加第 5 步「**fp16 变体（路线 A）**：语义与上四步逐字对应，仅存储层不同 —— binding 0/1/2/3 全部为 packed half，以 `uint` word 承载，逐半字 `unpackHalf2x16` 解包；输出相邻两元素共享一个 word ⇒ 半字掩码写（每元素仍单线程写）；push constant 槽位与 fp32 版**完全一致**（13 个 uint，含 9/10/11 三个占位），CPU 侧打包结构不变。fp32 累加/计算，只有存取是 half。」｜依据：cbs_shader.h:154-158（注释逐字）、:241-244，既定事实 5
- 条目 3：行 81-88（§4.2 边界表）｜现文 fp16 行「有 fp16 存储变体（路线 A，T6 起；GLSL/HLSL 半字打包，无 native 源）」——内容正确但孤立（§3/§4.1 无支撑）｜应改为：保留本行，并在其后补「⇒ 本核在 fp16 档**计入 `fp16_nodes`、不计 native、不记 `fp16_unsupported_nodes`**；`test_gpu_parity_fp16` 的 `fp16_unsupported_keys` 期望为**空集**。」｜依据：gpu_executor.cpp:654-665、test_gpu_parity_fp16.cpp:755-772，既定事实 5

### docs/开发手册/ai/neural_network/core/intraop_scheduler.md
- 状态：需改（§5.1 T4 注仍写「单向放松」，与既定事实 3 冲突）
- 条目 1：行 104-107｜现文「旧口径下 `total_units` 只是 `min(…)` 的一个封顶量，数目偏小但通常不紧（`N·Hout` 常 ≥ 数十）；新口径更精确（1600 列 → 100 个 tile 单元），对 `blocks = min(grain_blocks, width_budget, hint, total_units)` 只是去掉了「单元数被行数低估」这一潜在截断。」｜应改为：「旧口径下 `total_units` 是 `min(…)` 的一个封顶量；新口径换成列单元后**并非单向放松**——144 组合实测 **83 组更松 / 49 组更紧**（方向依形状而变：宽图尾列少时单元数变多，窄高图反而变少）。含义是**并行闸门对小图/宽图不是单调放宽**，不得引用为「并行度只增不减」，也不得据此预期 `blocks` 只会变大。`work_units`（MAC 数）逐字不变。」｜依据：conv2d_operator.cpp:163-174/421-438、parity.md:155，既定事实 3

### docs/开发手册/ai/neural_network/operators/conv2d_operator.md
- 状态：需改（§5.7 切分口径已同步，但缺「并非单向放松」与「缺省不翻」两条时效结论）
- 条目 1：行 331-335｜现文「> 为什么能重新打开 `inline_intraop`：…T4 把块界钉到 16 列口径后，非确定性根因消失（`test_intra_op_parallel` 连跑 3 次、6 个 hint 档 × 6 个形状全部 `max_abs=0`），于是该开关可以恢复。」｜应改为：把末句「于是该开关可以恢复」改为「⇒ 位级障碍已移除（**但「可以恢复」≠「已恢复」**：`SessionOptions::inline_intraop` 缺省仍为 `false`，用户 2026-11-22 已裁定**不翻缺省**，demo 的 CPU 臂显式开；翻缺省须另立裁定 + 全量回归）。」｜依据：parity.md:242/249/324、executor.md:97，既定事实 3 的位级门口径
- 条目 2：行 343-355（决策器接线表 + 注）｜现文只说明 `total_units` 换口径、`work_units` 不变，未写方向性｜应改为：在「> `work_units` 的 MAC 口径**不随单元切法改变**…故 T4 只改 `total_units`。」后追加「**方向性提醒**：单元数由行单元改列单元后**并非单向放松**——144 组合中 83 组更松 / 49 组更紧（宽图尾列少 ⇒ 单元变多；窄高图 ⇒ 单元变少）⇒ 不得把该改动当作「并行度只增不减」的收益来源；`blocks = min(grain_blocks, width_budget, hint, total_units)` 的封顶可能双向变化。」｜依据：parity.md:155、conv2d_operator.cpp:421-438，既定事实 3
- 条目 3：行 314-329（病根/修法段）｜现文已正确写列单元与 memcmp 口径（无错）｜应改为：**不改正文**，仅在段末补一句位级门口径锚点「位级门 = `test_intra_op_parallel` 在 `inline_intraop` 开/关两态 **`memcmp==0`**（不是「误差在容差内」），并附连跑三次归一化输出 SHA256 相同。」｜依据：parity.md:149，既定事实 3

### docs/开发手册/ai/neural_network/operators/batch_norm_operator.md
- 状态：需改（§5.7 已同步 T6，但性能行缺融合后新值与「收益未确认」）
- 条目 1：行 304｜现文「| office@640 单帧帧时（bench latency 5 帧，V3-manual） | —— | **276.224 / 274.262 ms**（改前同参 2499.887 ms 含探针开销；干净参考 2257.860 ms） |」｜应改为：补融合后读数「| office@640 单帧帧时（bench latency 5 帧，V3-manual） | 2309.5 ms（T5 历史基线，BN 修复前）/ 2499.887 ms（改前同参含探针开销） | **276.224 / 274.262 ms**（BN 修复后）→ **190–205 ms**（CBS 融合 arm；**融合对 CPU 的收益未确认**，只登记量级） |」｜依据：既定事实 6（2309.5 → 276 → 190–205，融合后 CPU 收益未确认）
- 条目 2：行 310｜现文「…`plan_hash` 两档逐字不变（`5952f002b21f1ab6` / `bb0067336ec62d80`）。」｜应改为：保留并在句末加「（**注**：该两值是 BN 修复批次的台账；CBS 融合 arm 与 T7 世代钩子批次的 plan_hash/bitmap/rule_set 另见 [../v3/parity.md](../v3/parity.md) §5.1/§9.4，**不得与本行混用**。）」｜依据：既定事实 8/9

### docs/开发手册/ai/neural_network/v3/executor.md
- 状态：需改（§10.3 ⑤ 基线表缺融合后新值；§10.1 时间轴段需按 T1 已交付改写）
- 条目 1：行 341（§10.3 ⑤ 基线变更登记表 office@640 行）｜现文「| office@640 V3-manual 单帧 p50（CPU） | **2309.5 ms**：T5 历史基线… | **276.224 / 274.262 ms**（BN 修复后，latency 5 帧）→ 运行期 `inline_intraop=true` 时中位 **202.8 ms**（185.0–238.4，`AB2` §2） | 两者**跨批**且非同窗…**不可相减** |」｜应改为：在该行后新增一行「| office@640 V3-manual 单帧 p50（CPU，**CBS 融合 arm**） | 2309.5 ms（T5 历史基线）/ 276 ms（BN 修复后） | **190–205 ms**（融合 arm） | **融合对 CPU 的收益未确认**：该区间与 276 ms 跨批、非同窗，且融合只改折权与 kernel 结构，CPU 侧无同窗 A/B ⇒ 只登记量级，不得写成「融合带来 X% 收益」 |」｜依据：既定事实 6
- 条目 2：行 294（DX12 单帧 195.688 ms 段）｜现文「DX12 单帧 **195.688 ms**（干净窗 `on_gpu_1`，**T5 历史读数**）= 同阶段 CPU 2309.5 ms 的 **0.085×**…」｜应改为：句首把 195.688 明确标为「**T5 历史值（已换代）**」，并在句末补「**当前口径**：GPU 单帧 ≈ **150 ms**（融合 arm **148.5 ms**）；195.688 ms 只作历史锚点，**不得**与 150/148.5 相减或重算 0.085×。」｜依据：既定事实 6
- 条目 3：行 265（§10.1 已知限制 timeline 条）｜现文「`timeline` 恒为 `[]`：`attach_rhi_timeline()` 全仓 0 调用者（裁定 D）…要升级必须补时间轴。」｜应改为：「`timeline` 恒为 `[]`（**T1 之后仍然如此**）：T1 已交付后端无关的时间戳抽象 `rhi::debug::perf_timeline`（DX12 实现已在 `src/rhi_dx12/dx12_backend_register.cpp:70-73` 注册 resolver，`get_perf_timeline()` 在 DX12 可用），**缺的是 v3 profile 侧的 sink 适配**——`attach_rhi_timeline()` / `set_timeline_sink()` 全仓仍 0 调用者 ⇒ `g_tl_attached` 恒 false ⇒ 标记全部 no-op。因此本层仍不能判断 GPU 是在算还是在等（S2）。要升级只需补一个 sink 适配器，不需要改执行器。」｜依据：include/rhi/debug/perf_timeline.h:99-112、src/rhi_dx12/dx12_backend_register.cpp:70-73、src/AI/neural_network/v3/run/profile_layer.cpp:199-201/536-547、profile_layer.h:132-174
- 条目 4：行 350（⑥ 未解决项）｜现文 ①「**融合的整网阈值**未测（C2 例外只在单 CBS 组断言，整网不宣称）」｜应改为：「①**融合的整网数值口径已登记但阈值未裁定**：整网融合 vs 未融合 CPU 对拍 `max_abs ≈ 3.81e-5`（75600 元素中 60558 差异、`max_ulp=180224`），按「**挂账 + 单次豁免**」登记（依据与适用范围见 [parity.md](./parity.md) §6/§9.4 与 [acceptance.md](./acceptance.md) §7），**不是**整网门；默认开启融合仍须用户裁定整网阈值。」｜依据：既定事实 7、parity.md:309

### docs/开发手册/ai/neural_network/v3/gpu_backend.md
- 状态：需改（GPU 数字换代 + 融合 arm 既定值 + cbs 折权世代对 GPU 路径的影响未登记）
- 条目 1：行 390（§9.3 表 V3-manual 单帧 frame p50 行）｜现文「| V3-manual 单帧 frame p50 | **195.688 ms**（干净窗 `on_gpu_1`，**T5 历史读数**）/ **592.134 ms**（污染窗 `on_gpu_2`） |」｜应改为：加一行「| V3-manual 单帧 frame p50（**当前口径**） | **≈150 ms**（融合 arm **148.5 ms**）；195.688 ms 为 **T5 历史值**，只作锚点、**不得相减** |」｜依据：既定事实 6
- 条目 2：行 396（0.085× 段）｜现文四点限定后「**④（2026-11-22 补）两个数都是 T5 历史读数**…该 0.085× **不能与 T6 之后的 CPU 数重算**」｜应改为：补第 ⑤ 点「⑤（本轮补）**GPU 侧也已换代**：当前 GPU 单帧 ≈ **150 ms**（融合 arm 148.5 ms）⇒ 0.085× 这个比值**两端的分子分母都是历史值**，本页不再用它做任何结论；如需跨设备比值，须在**同一窗口**重测 CPU 与 GPU 两臂。」｜依据：既定事实 6
- 条目 3：行 543-544（§11.6 硬承诺段）｜现文「**硬承诺**：本条只减少 D2H 次数，**不改任何 kernel / 执行顺序 / 数据** ⇒ 两条轨道（eager / lazy）的 `outputs` **逐字节相同**（`memcmp=0`），`plan_hash` **不变**。」｜应改为：保留，并追加「**注（T7 起）**：GPU 路径的**跨会话**正确性另有一条硬约束——`ConvBnSiLUOperator` 的折权缓存键**最先混入 `compute_context::generation()`**（`shutdown()`/成功 `initialize()` 各 +1）⇒ 同后端 shutdown→initialize 后上一世代驻留的 `W'/b'` 必然 miss 并重折+重传，**杜绝命中已销毁设备的 buffer**。故「同后端重建后第一帧 GPU 会多一次折权上传」是**预期行为**，不是回归；同世代内仍 `memcmp==0` 命中。」｜依据：conv_bn_silu_operator.cpp:422-432/450-457、compute_context.h:150-168，既定事实 2
- 条目 4：行 484 / 512 / 517（`[PLAN] plan_hash=bb0067336ec62d80`、`plan_hash` 不变门）｜现文三处引用 `bb0067336ec62d80`（office budget=4 未融合）作为「不变门」证据｜应改为：三处均补一句口径限定「**融合 arm 另有独立台账**：bench budget=2 ⇒ `nodes=23 / fusions=7 / plan_hash=49e728e2a748c095 / bitmap=263c9ee4b641ebf6`（未融合对照 `nodes=37 / plan_hash=5952f002b21f1ab6 / bitmap=1d023c569bc19417`）；GPU 整网对拍 budget=4 口径 ⇒ `plan_hash=87772fbffb433b0b / bitmap=35fc1a0fc5b372a8`。**同一张图的融合与未融合 plan_hash 不可互换比较**。」｜依据：既定事实 8/9
- 条目 5：行 191-198（§6 fp16 覆盖矩阵）｜现文表头「native fp16 源全仓只有 `conv2d`…与 `dense`；其余键没有 native 变体。」与 cbs 行「无 native 源；**有 fp16 存储变体**（路线 A…）」——内容正确｜应改为：**不改表**，仅在表下补「**注（T6 后）**：`conv_bn_silu` 的 fp16 支持是**存储路线 A**（半字存取 + fp32 计算），**不是** native 路线 B；执行器侧 `fp16_here` 已对 13 键同口径（不再排除 cbs），`fp16_unsupported_nodes` 恒 0。回退该代码时本节 §6/§11.5 与 [parity.md](./parity.md) §12.2 须同步回改。」｜依据：gpu_executor.cpp:654-665、cbs_shader.h:154-159/241-244，既定事实 5

### docs/开发手册/ai/neural_network/v3/parity.md
- 状态：需改（T4 部分已同步；缺数值豁免登记 + 融合/GPU 新台账）
- 条目 1：行 306-309（§9.4 表）｜现文「| 结构 | `ir_nodes=37`、`ir_hash=c867bb5c76878de7`；融合后 **fused_nodes=23、fusions=7…** |」与「| 整网融合 vs 未融合（解释器对解释器） | …`max_abs=3.8147e-05`；`max_ulp=180224`…整网**不宣称位级**… |」｜应改为：结构行补三值「**融合 arm 台账（budget=2）**：`rule_set=aaf06e9a7a6677b5`、`plan_hash=49e728e2a748c095`、`bitmap=263c9ee4b641ebf6`；**非融合对照**：`nodes=37`、`plan_hash=5952f002b21f1ab6`、`bitmap=1d023c569bc19417`。**GPU 整网对拍（budget=4 口径）**：`plan_hash=87772fbffb433b0b`、`bitmap=35fc1a0fc5b372a8`、`rule_set=aaf06e9a7a6677b5`、`nodes=23`、`fusions=7`。」｜依据：既定事实 8/9
- 条目 2：行 309（整网 max_abs 行）｜现文只写「口径」与「不宣称位级」，未写**豁免依据与适用范围**｜应改为：句末追加「**数值豁免登记（挂账 + 单次豁免）**：`max_abs ≈ 3.81e-5` 超 C2 的单 CBS 组 `2e-5` 门，按『**挂账 + 单次豁免**』登记 —— **依据**：整网是 7 组 CBS + c2f/sppf/det 的复合，折叠误差跨组累积，单组门在整网不可加性成立；**适用范围**：仅 office 37→23 这一张图、解释器对解释器的**一次**对拍、预算 budget=4/2 两档，**不外推到**其它图、其它预算、GPU 档或训练态；**不构成**放宽 C2 单组门，也**不构成**整网门。执行器对解释器仍是 `memcmp==0`（无容差）。」｜依据：既定事实 7、parity.md:220/334
- 条目 3：行 388（§12.2 分类集合断言）｜现文「`fp16_native_keys={conv2d,dense}`、`fp16_unsupported_keys=∅`（13 键全部支持 fp16；cbs 自 T6 起计入 `fp16_nodes`）」——正确｜应改为：**不改**；仅在其后补「该空集结论依赖 cbs 的 fp16 存储核存在：`gpu_executor.cpp` 的 `fp16_here` 已不再排除 `conv_bn_silu`，`test_gpu_parity_fp16` 的断言由 `⊇{conv_bn_silu}` 改为 `== ∅`。若回退该代码改动，本节与 [gpu_backend.md](./gpu_backend.md) §6/§11.5 须同步回改。」｜依据：工作区 gpu_executor.cpp:654-665 vs HEAD:311、test_gpu_parity_fp16.cpp:755-772 vs HEAD:731-736，既定事实 5

### docs/开发手册/ai/neural_network/v3/acceptance.md
- 状态：需改（数值豁免必须落册；性能门段落须标为历史批次）
- 条目 1：行 179（§7 残留第 7 条）｜现文「7. **融合 arm 缺省关闭**：`enable_fusion` 缺省 false；整网融合 vs 未融合 max_abs=3.8147e-05 属非位级，默认开启需用户裁定整网阈值。」｜应改为：「7. **融合 arm 缺省关闭 + 整网数值豁免（挂账 + 单次豁免）**：`enable_fusion` 缺省 false（include/AI/neural_network/v3/compile/compile.h:66）；整网融合 vs 未融合 CPU 对拍 `max_abs ≈ 3.81e-5`（75600 元素中 60558 差异、`max_ulp=180224`）**超 C2 的单 CBS 组 2e-5 门**，按『挂账 + 单次豁免』登记：**依据** = 整网是 7 组 CBS + c2f/sppf/det 的复合、折叠误差跨组累积、单组门在整网不具可加性；**适用范围** = 仅 office 37→23 这一张图 + 解释器对解释器一次对拍 + budget=2/4 两档，**不外推**到其它图/预算/GPU 档/训练态，**不构成**放宽单组门、也**不构成**整网门；执行器对解释器仍 `memcmp==0`。默认开启融合仍须用户裁定整网阈值。」｜依据：既定事实 7、parity.md:309
- 条目 2：行 18/20（§0 性能门行与结论）｜现文「性能不劣化（≥2 干净窗口、latency ratio ≤1.0）｜**按用户裁定接受为已知偏离**（2026-11-18，缺口 **+0.3%~+2.4%**…）」｜应改为：保留（T12 历史裁定不动），并在行下加一段「**批次说明（T5/T6/T7 之后）**：本行与 §2/§2.2 的全部 latency/帧时读数都是 **T12 批次（2026-11-18）的历史值**，已被后续 T5（profile 取证）/T6（BN 循环修复）/T7（融合取证）**换代**：CPU 单帧 p50 2309.5 → **276 ms** → **190–205 ms**（融合 arm，**融合对 CPU 的收益未确认**）；GPU 单帧 195.7 → **≈150 ms**（融合 arm 148.5）。本页**不**用历史值论证任何当前结论，当前口径见 [executor.md](./executor.md) §10.3 与 [gpu_backend.md](./gpu_backend.md) §9.3。」｜依据：既定事实 6
- 条目 3：行 61（§2.1 陈旧二进制段）｜现文含「重建后 `plan_hash=5952f002b21f1ab6`（manual==onnx）、`bitmap=1d023c569bc19417`、`budget=2`、`nodes=37`」｜应改为：保留（历史事实），并在句末补「**（T7 之后）** 融合 arm 的对应台账为 `nodes=23 / fusions=7 / plan_hash=49e728e2a748c095 / bitmap=263c9ee4b641ebf6`；GPU 整网对拍（budget=4）为 `plan_hash=87772fbffb433b0b / bitmap=35fc1a0fc5b372a8`。两组互不替代。」｜依据：既定事实 8/9
- 条目 4：行 238（§10.1 pose ledger 行）｜现文「…+ `rule_set_version=680b0be2f26cef6b` + office `nodes=37 outputs=1`」｜应改为：**待核实后再改**（见「遗留风险 1」）：若融合规则/处理器快照确已变为 `aaf06e9a7a6677b5`，则本行须改为「`rule_set_version=aaf06e9a7a6677b5`」并同步 [gpu_backend.md](./gpu_backend.md) §11.1（:442）。在核实前**不得**直接改写，否则与 `test_pose_e2e` 的实跑断言冲突。｜依据：既定事实 8 与本轮交叉核对（见遗留风险 1）

### docs/开发手册/ai/neural_network/v3/compile.md
- 状态：需改（`CompileOptions::enable_fusion` 完全缺行 —— 这是融合 arm 的开关本体）
- 条目 1：行 43-47（§2.1 编译选项表）｜现文只有 `variant` / `thread_budget` / `run_ir_validation` / `weight_axis_perm` 四行｜应改为：表末补一行「| `enable_fusion` | include/AI/neural_network/v3/compile/compile.h:66 | **T9 前置 D：规则化融合开关，缺省 `false`**。false ⇒ 不跑 P3 融合 pass，未融合 plan 形态与 plan_hash 口径逐字节不变（T2 基线 `dc1972e3b1876bbb` 不受影响）；true ⇒ 按注册表 `FusionRule` 折叠（如 office CBS 37→23）并在 `plan.fusions` 记录溯源，供 `bind_frontend_weights` 做三源权重合成。融合规则本身仍只由注册表声明（C6），本开关只决定是否执行该 pass。 |」｜依据：compile.h:60-66，既定事实 8
- 条目 2：行 93（pass_fusion 行）｜现文「P3 快照枚举 FusionRule + `find_fusion`（决策 18）；链首后继唯一/链中前驱唯一判定；weight_transform 缺省取链首参数（v1 口径）」｜应改为：句末补「**该 pass 仅在 `CompileOptions::enable_fusion=true` 时执行**（缺省 false）；融合节快照自 T9 前置 D 起含 `has_weight_fold`（src/AI/neural_network/v3/registry/registry.cpp:280）⇒ RuleSetVersion 随『规则是否带三源权重合成』变化，故**融合计划的 plan_hash 与未融合计划不可互换比较**。」｜依据：registry.cpp:278-280、exec_plan.cpp:189-193/320-327，既定事实 8
- 条目 3：行 194（§8 范围与边界「融合后的数值/位级等价」行）｜现文「…整网口径 §7.3」｜应改为：补「**整网口径的现行结论**：融合 vs 未融合 CPU 对拍 `max_abs ≈ 3.81e-5`，按『挂账 + 单次豁免』登记（依据与适用范围见 [parity.md](./parity.md) §9.4、[acceptance.md](./acceptance.md) §7），**不构成**整网门，也不放宽 C2 单组门。」｜依据：既定事实 7

### docs/开发手册/ai/neural_network/v3/registry.md
- 状态：需改（`FusionRule::weight_fold` 与快照 `has_weight_fold` 双缺）
- 条目 1：行 48（`FusionRule` 行）｜现文「| `FusionRule` | include/AI/neural_network/v3/registry/registry.h:157 | name / pattern[] / replacement / weight_transform / validate / description |」｜应改为：「| `FusionRule` | include/AI/neural_network/v3/registry/registry.h:157 | name / pattern[] / replacement / weight_transform / validate / **weight_fold** / description。`weight_fold`（:165，可空）是 T9 前置 D 的三源权重合成入口：空 ⇒ 只做结构折叠（权重包必须与融合后节点逐槽对齐）；非空 ⇒ 载权时按本入口把多源权重折叠成融合节点的一组（如 CBS 的 conv W/b + BN γ/β + running 统计 → 4 参数槽 + 1 组统计）。 |」｜依据：registry.h:157-167，既定事实 8
- 条目 2：行 103（§4 快照规则第 3 条）｜现文「3. **融合节**：name、pattern、replacement、`has_weight_transform/has_validate`（0/1）、description。」｜应改为：「3. **融合节**：name、pattern、replacement、`has_weight_transform/has_validate`（0/1）、**`has_weight_fold`（0/1，T9 前置 D 新增，src/AI/neural_network/v3/registry/registry.cpp:280）**、description。未登记 `weight_fold` 的规则该字段恒 0 ⇒ T1–T8 既有规则集快照内容不变，**只在新增三源合成能力时 RuleSetVersion 才变**。」｜依据：registry.cpp:270-284，既定事实 8
- 条目 3：行 109（用途行）｜现文「用途：编译缓存键 = IR hash + RuleSetVersion + bitmap 版本（C12）；规则集变更 ⇒ RuleSetVersion 变 ⇒ 缓存失效重编译。」｜应改为：句末补「⇒ **plan_hash 也随之变**（`plan_hash = fnv1a64(canonical_json)`，canonical_json 含 `rule_set_version`，src/AI/neural_network/v3/compile/exec_plan.cpp:189-193/320-327）——所以「同一张图换注册表」必然换 plan_hash，比对台账前必须先确认 rule_set 同源。」｜依据：exec_plan.cpp:189-193/320-327

### docs/开发手册/ai/neural_network/v3/demo.md
- 状态：需改（T6 前的 cbs-fp16 回退读数仍在本页当实测）
- 条目 1：行 523｜现文「| `--device dx12 --fp16 --frames 1` | `ALL PASSED failures=0`；`fp16_nodes=37 fp16_native=7`；#36 `detect_head` 回退（`ConvBnSiLU GPU 回退缺少 CPU 输入`）；fp16 链级 `max_abs=3.708e-01` **只作诊断**、回退原因齐备 |」｜应改为：「| `--device dx12 --fp16 --frames 1` | `ALL PASSED failures=0`；`fp16_nodes=37 fp16_native=7`；**T6 起零回退**：`gpu_nodes=37/37 cpu_nodes=0 fallback_total=0`，`detect_head` **不再**回退（旧「#36 `detect_head` 回退 / `ConvBnSiLU GPU 回退缺少 CPU 输入`」与 `max_abs=3.708e-01` 是 **cbs 无 fp16 存储核时**的读数，**已作废**）；fp16 链级 `max_abs` 仍**只作诊断**、不当门 |」｜依据：parity.md:394、gpu_backend.md:524/535、cbs_shader.h:154-159，既定事实 5
- 条目 2：行 146（混合精度行）｜现文「仅 DX12 生效；逐帧精度档行随日志门默认关闭（门开后打印 `fp16=1 fp16_nodes=… fp16_native=… fp16_unsupported=…`）」｜应改为：补字段口径「`fp16_unsupported` 自 T6 起**恒 0**（13 键无显式拒绝 fp16 的键）；该行在 demo 侧的格式串标签仍写着 `fp16_unsupported(cbs)=`，属**历史标签**，取值已不指代 cbs 拒绝 fp16 —— 读日志时以字段值（0）为准，不以标签字面为准。」｜依据：examples/yolov8_demo/run_yolov8.cpp:2157-2160、gpu_executor.cpp:654-665，既定事实 5
- 条目 3：行 128（CPU 实时臂实测行）｜现文「…而**推理 ≈2.5 fps**（p50 ≈390–400 ms/帧）⇒ 相机已不再被推理拖动。」｜应改为：句末补「（该读数是**相机实时 + demo budget=32 + 未融合**配置；bench 口径的 CPU 单帧 p50 已换代到 **276 ms → 190–205 ms（融合 arm，收益未确认）**，两者配置不同，**不可横比**。）」｜依据：既定事实 6

### docs/开发手册/ai/neural_network/README.md
- 状态：需改（仅索引；非本谱系引入的欠账，低优先）
- 条目 1：行 37-55（表 1 目录统计）｜现文合计「106 | 68 | 103」，目录清单无 `v3` 行（v3 实有 17 页手册）｜应改为：表 1 增一行「| v3 | —（v3 为 `v3/` 子目录，头文件在 include/AI/neural_network/v3/） | — | **17** |」并把合计改为「106 | 68 | **120**」；口径注补「v3 行的 `.h/.cpp` 列按子目录物理清点后填（本轮未清点，留实现轮补数）」。｜依据：`docs/开发手册/ai/neural_network/v3/*.md` 实有 17 页；README.md 全文 `v3` 命中 **0** 次
- 条目 2：行 57 起（表 2 模块与手册对照）｜现文 98 行数据全为 v1/v2 模块，**无一行指向 v3/**｜应改为：表 2 末尾补 5 行导航「| v3 | v3/compile | compile/compile.h + .cpp | [v3/compile.md](./v3/compile.md) |」「| v3 | v3/exec_plan | compile/exec_plan.h + .cpp | [v3/exec_plan.md](./v3/exec_plan.md) |」「| v3 | v3/run/executor | run/executor.h + .cpp | [v3/executor.md](./v3/executor.md) |」「| v3 | v3/run/gpu_executor | run/gpu_executor.h + .cpp | [v3/gpu_backend.md](./v3/gpu_backend.md) |」「| v3 | v3/run/processors | run/processors/** | [v3/postprocess.md](./v3/postprocess.md) |」，并注明「其余 12 页见 v3/ 目录（acceptance/parity/ir/bitmap/memory_plan/frontend_json/frontend_onnx/multitask/train/data/registry/demo）」。｜依据：同上
- 条目 3：行 346 起（§10 变更说明）｜现文最新条目停在 2026-11-03（T4c）｜应改为：追加一条「- 2026-12（V3 执行器性能专项收尾）：v3 手册补 **compute_context 世代 API（`generation()` / `advance_generation_for_test()`，一次 shutdown→initialize 跨两世代）**、**ConvBnSiLU 折权缓存的世代入键与失效语义**、**cbs fp16 存储核（路线 A）的着色器常量与流程**、**BN 推理归一化循环重写的位级口径**、**conv 算子内并行十六列对齐的「83 更松 / 49 更紧」方向性**、**融合 arm 与 GPU 整网对拍台账**，并把 T5 旧性能数字统一标为历史值。」｜依据：既定事实 1-9 汇总

### 已同步项（不硬凑条目，给证据）
- parity.md:135「T4 的真实改动面是 **5 个文件**（此前写「恰 4 文件」漏了第 5 个）」+ 表 5 行 —— **已同步**（方案 §8.1 仍写 4，属方案侧欠账）
- parity.md:155「144 组合中 **83 组更松 / 49 组更紧**」—— **已同步**（本清单只要求把同一句搬到 intraop_scheduler.md / conv2d_operator.md）
- parity.md:149「`test_intra_op_parallel` 在 `inline_intraop` 开/关两态 **memcmp==0**」—— **已同步**
- parity.md:244-249「T4 之后…T6 补 640 位级门…缺省不翻是裁定」—— **已同步**
- parity.md:161-166（BN 循环位级口径 2115 行多重集 0 差异）—— **已同步**（与 batch_norm_operator.md:306-310 一致）
- executor.md:103（块内核 16 列边界表）、:97/:225（时效限定）、:310（BN 循环改法）—— **已同步**
- intraop_scheduler.md:94（conv2d 行已改列单元公式）、:101-103（T4 变更段前半）—— **已同步**，仅 :104-107 方向性需改
- conv2d_operator.md:295-306（列单元公式）、:314-329（病根/三类块形态表）、:348-352（决策器接线）—— **已同步**
- registry.md:123（「实现表仍编译期固定」，`pick_block_kernel` src/AI/neural_network/v3/run/executor.cpp:1405）—— **已同步**
- cbs_shader.md:88（fp16 行本身正确）—— 半同步（§3/§4.1 缺支撑）

================ 额外要求：4 个「收尾待处理项」现状核实 ================

① 方案 §8.1「T4 恰 4 文件」——**仍未更正**。docs/compose/plans/2026-11-21-v3-executor-perf-profiling.md:228 原文仍是「改动面 = 恰 4 文件：`conv2d_operator.cpp`（主体）、`intraop_scheduler.h`（仅 1 行注释）、`test_intra_op_parallel.cpp`（纯追加 16/0…）、`conv2d_operator.md`（1 行表述）」。手册侧 parity.md:135-143 已改成 5 文件（多出 `intraop_scheduler.md`）⇒ **方案与手册不一致，方案是欠账方**。（本轮只对该文件做了一次模式匹配取证，未通读；按指令未读方案正文。）

② 「顶层 CMakeLists.txt:2960 旧注释」——**位置归属错误，需更正**。顶层 `CMakeLists.txt` 实际 **217 行**（HEAD 与工作区同；历史版本 140/161 行），**不存在 :2960**。真正带旧注释的是 **tests/ai/neural_network/CMakeLists.txt:2958-2961**：
```
2958 # ------------------------------------------------------------------------------
2959 # fp16 双轨：A 轨 fp16_legacy_fp32=true / B 轨 native override=1（显式钉轨），
2960 # 断言两轨数值不恒等 + fp16_native_keys=={conv2d,dense} + unsupported⊇{conv_bn_silu}。
2961 # ------------------------------------------------------------------------------
```
⇒ 应改为「`tests/ai/neural_network/CMakeLists.txt:2960`」，且该行 `unsupported⊇{conv_bn_silu}` 与现行 `test_gpu_parity_fp16`（期望 `∅`）**矛盾**，须改为 `unsupported==∅（cbs 自 T6 起有 fp16 存储核）`。**现状：仍未改**（git diff 显示该行在本次工作区改动中只是随 hunk 平移，文本逐字未变）。

③ `run_yolov8.cpp:1973 fp16_unsupported(cbs)` 标签 ——**行号已漂移，标签仍在**。实际位置 **examples/yolov8_demo/run_yolov8.cpp:2157-2160**（HEAD 版为 :1967）；:2158 原文 `"fp16_unsupported(cbs)={} gpu_plan_fallback={}",`。工作区未改该文本。⇒ 该项**仍未处理**，且行号应更正为 :2158。

④ `gpu_executor.cpp:649-655 cbs 排除在 fp16_here 外` ——**工作区已改，HEAD 仍是排除态**。工作区 src/AI/neural_network/v3/run/gpu_executor.cpp:654-665 已是：
```
654  // fp16 覆盖矩阵：13 键同口径 —— 全部按当前精度状态执行并按 `fp16_nodes` 计数；
655  // `conv_bn_silu` 自 T6 起有 fp16 存储核（路线 A，无 native 源 ⇒ 只计 `fp16_nodes`、不计 native）
657  // 当前无「显式拒绝 fp16」的键 ⇒ `fp16_unsupported_nodes` 恒 0（字段保留…）
659  const bool fp16_here = opts_.fp16;
```
而 `git show HEAD:...gpu_executor.cpp` 为 `:311 const bool fp16_here = opts_.fp16 && pn.op_key != "conv_bn_silu";` + `:314 ++report.stats.fp16_unsupported_nodes;`。⇒ 该项**已落地（未提交）**，行号应更正为 **:654-665**（不是 :649-655）。同理 `include/AI/neural_network/v3/run/gpu_executor.h:172` 注释与 `tests/.../test_gpu_parity_fp16.cpp:12/755-772` 均已翻新。

【既定事实 5「收尾项」连带面：5 处「显式拒绝 fp16」表述位置（须同批改，缺一即不一致）】
| # | 位置 | 现状 | 处置 |
|---|---|---|---|
| 1 | tests/ai/neural_network/CMakeLists.txt:2960 | **旧**（`unsupported⊇{conv_bn_silu}`） | 改为 `unsupported==∅` |
| 2 | examples/yolov8_demo/run_yolov8.cpp:2158 | **旧**（标签 `fp16_unsupported(cbs)`） | 改为 `fp16_unsupported_nodes`（去 `(cbs)`）或加注释说明历史标签 |
| 3 | docs/开发手册/.../gpu/shaders/cbs_shader.md §3:44-47 + §4.1:74-79 | **旧**（只写 fp32） | 按本清单 cbs_shader 条目 1/2 补 |
| 4 | HEAD src/.../v3/run/gpu_executor.cpp:311/314 | **旧**（工作区已改） | 已落地，随提交 |
| 5 | HEAD tests/.../v3/test_gpu_parity_fp16.cpp:12/496/731-736 | **旧**（`⊇{conv_bn_silu}`） | 工作区已改为 `empty()`（:755-772），随提交 |
（另：docs/compose/plans/2026-11-18-t10-dx12-gpu-execplan.md:40/225/230 三处历史表述，属方案存档，**建议不改**，只在手册里标注「历史口径」。）
⚠ 风险：上述 #4/#5 已在工作区翻转，`test_gpu_parity_fp16` 现在断言 `fp16_unsupported_keys==∅`。若有人把 #4 回退到 HEAD 形态而不回退 #5，该用例**必红**。这 5 处必须同批进出。

================ 遗留风险（父会话需裁定/核实，本轮只读不下结论） ================
1. **rule_set 新值 `aaf06e9a7a6677b5` 与既有 plan_hash 台账自相矛盾，必须先核实再落册**。既定事实 8 给出「融合 arm：`rule_set=aaf06e9a7a6677b5` + `plan_hash=49e728e2a748c095`」与「非融合：`plan_hash=5952f002b21f1ab6`」；但 `plan_hash = fnv1a64(canonical_json)` 而 canonical_json **含 `rule_set_version`**（exec_plan.cpp:189-193/320-327）⇒ 若 rule_set 真从 `680b0be2f26cef6b`（acceptance.md:238、gpu_backend.md:442 现行记录）变成 `aaf06e9a7a6677b5`，则**未融合 office budget=2 的 plan_hash 不可能仍是 `5952f002b21f1ab6`**（5 值台账也会全变，`test_pose_e2e` 的 ledger 用例会红）。两种可能：(a) 事实 8 的 `aaf06e9a7a6677b5` 与 `5952f002b21f1ab6` 来自**不同注册表/不同二进制**（如 bench 用含处理器注册表、tests 用另一份）；(b) 台账已整体换代但手册未登记。**建议**：实现轮先跑一次 `test_plan_repro` / `test_pose_e2e` 取当前 `rule_set_version` + 未融合 plan_hash，二者对齐后再决定 acceptance.md:238 / gpu_backend.md:442 是否改写。本轮**未**在清单里把 `680b0be2f26cef6b` 直接改成 `aaf06e9a7a6677b5`（避免制造假绿）。
2. **`gpu_backend.md` 在 20:53 被并发写者修改**（本会话只读、零写）。收尾复验其全文无 `generation/世代/fold_cache/折权` 字样，故本文引用的 :174/:197/:207/:326/:390/:396/:398/:420/:484/:512/:517/:524/:533/:535/:543/:571/:584/:589/:597/:600 仍有效；但实现轮落笔前应再核一次行号（有并发写者时锚点会漂）。
3. **`demo.md:523` 与 `parity.md:394` 的冲突**是本清单唯一「同一条实测在两页给出相反结论」的地方：parity/gpu_backend 已说 cbs-fp16 后 detect_head 不再回退，demo.md 仍把「#36 detect_head 回退 + 链级 0.3708」当实测。实现轮改 demo.md:523 时不要顺手改 demo 的其它 fp16 行（§7.4 日志门字段口径是另一件事）。
4. **T1 时间戳只到「抽象 + DX12 实现」，未到「v3 profile sink」**：`attach_rhi_timeline()` / `set_timeline_sink()` 全仓 0 调用者（src/include/tests 全部 grep 过）⇒ `timeline` 仍恒 `[]`。若父会话认为 T1 已闭环该证据缺口，需注意**结论仍是「不能判断 GPU 在算还是在等」**；本清单只把 executor.md:265 的归因从「要补时间轴」精确化为「抽象已就绪、缺 sink 适配」。
5. **融合对 CPU 的收益「未确认」**（既定事实 6 原文）：本清单所有落笔表述一律写成「190–205 ms（融合 arm，**收益未确认**）」，**不得**写成「融合带来 X% 提升」；`executor.md:300` 那句「融合可去掉一轮 HBM 往返…收益面同步缩小」也不得升级为收益结论。

【未完成项（本轮明确未做，按指令）】不构建、不运行任何程序、不改任何源码、不读方案正文、不派子代理。

## 未完成项
- rule_set_version 新值 aaf06e9a7a6677b5 与既有 5952f002b21f1ab6 台账的兼容性未核实（需跑 test_plan_repro/test_pose_e2e 对齐后才能改 acceptance.md:238 与 gpu_backend.md:442）
- README 表1 的 v3 行 .h/.cpp 计数未清点（本轮只确认 v3 有 17 页手册、README 对 v3 零覆盖）
- gpu_backend.md 20:53 存在并发写者，实现轮落笔前需再核行号锚点

## 遗留风险
（无）

## 下一步建议
实现轮按 14 份文件清单逐条落笔（建议顺序：compute_context.md → conv_bn_silu_operator.md → cbs_shader.md → intraop_scheduler.md → conv2d_operator.md → batch_norm_operator.md → executor.md → gpu_backend.md → parity.md → acceptance.md → compile.md → registry.md → demo.md → README.md）；落笔前先做「遗留风险 1」的 rule_set/plan_hash 对齐核实；cbs-fp16 的 5 处表述必须同批改。
