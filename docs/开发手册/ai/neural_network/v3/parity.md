# v3/parity

> 模块文件：`tests/ai/neural_network/v3/test_op_parity_common.h`（对拍公共件：ULP/绝对差统计 + 统一报告表 + 线程池）．`test_op_parity_operators.cpp`（注册算子全覆盖 + 执行矩阵 + conv 块内核专项 + dfl_anchor + inline_intraop 诊断档）．`test_op_parity_fusion.cpp`（融合等价性三档 + ONNX eps + office 37 节点端到端 + bind_weights 融合错误码）
> 职责：**每个注册算子都有「参考实现（解释器）vs 优化实现（并行执行器）」对拍**；默认 `memcmp==0` 位级门，融合折叠类按 2026-11-15 用户裁定的 **C2 显式例外**（容差门 + 恒等 BN 位级）验收；测试结束打印统一报告表，任一 FAIL 行 ⇒ 进程非 0。
> 交叉链接：[registry.md](./registry.md)、[compile.md](./compile.md)、[exec_plan.md](./exec_plan.md)、[executor.md](./executor.md)、[frontend_onnx.md](./frontend_onnx.md)、[ir.md](./ir.md)
> 命名空间：`AI::neural_network::v3`（用例侧只消费公开 API；不改执行器/算子数值内核）
> 构建目标：`test_op_parity_operators` / `test_op_parity_fusion`（tests/ai/neural_network/CMakeLists.txt:2758 / :2782，末尾纯追加）

## 目录

- [1. 定位与口径（C2 位级 + 显式例外）](#1-定位与口径c2-位级--显式例外)
- [2. 框架结构](#2-框架结构)
- [3. 算子覆盖表与执行矩阵](#3-算子覆盖表与执行矩阵)
- [4. 运行与取证](#4-运行与取证)
- [5. conv2d 块内核位级专项（T4 遗留验收）](#5-conv2d-块内核位级专项t4-遗留验收)
- [6. 融合等价性（C2 显式例外）](#6-融合等价性c2-显式例外)
- [7. 融合 arm 三项前置](#7-融合-arm-三项前置)
- [8. inline_intraop 通道（残余）](#8-inline_intraop-通道残余)
- [9. 统一报告与实测汇总](#9-统一报告与实测汇总)
- [10. 残余风险与下一步](#10-残余风险与下一步)
- [11. 错误码与边界](#11-错误码与边界)
- [12. GPU 档对拍（T10.4）](#12-gpu-档对拍t104)

## 1. 定位与口径（C2 位级 + 显式例外）

| 项 | 口径 |
|---|---|
| 参考实现 | `v3::run::Interpreter`：只消费 `const ExecPlan&`，按 `plan.nodes` 顺序逐节点整节点 `forward`/`forward_multi`（[exec_plan.md](./exec_plan.md)） |
| 优化实现 | `v3::run::Session`（并行执行器）：块内核开/关（`use_block_kernels`）× `inline_policy`（`auto_single_frame`/`never`/`always`）× 在途帧 1/2；多线程块派发、驱动线程内联（[executor.md](./executor.md)） |
| 默认断言 | **逐张量逐字节 `memcmp==0`**（C2）；同时打印差异元素数 / `max_abs` / `max_ulp` 供取证（诊断量，不参与位级判定） |
| 唯一例外 | `conv(+bn)(+silu)` **折叠类融合**：融合 vs 三连 `max_abs ≤ 2e-5` 且良态 `max ULP ≤ 8`；恒等 BN 下必须 `memcmp==0`。例外范围与理由见 §6；其余所有对拍（含融合后计划在执行器/解释器之间的对比）仍是位级 |
| 覆盖真源 | **运行时** `registry::Registry::operator_keys()`（13 个）与本文件可构造集合做**双向集合断言**：缺一个 / 多一个都失败（见 §3） |
| 报告 | 测试结束打印「算子 / 是否位级 / max_abs / max_ulp / diff_elems / 用例数 / 结论」统一表（stdout 取证）；`FAIL` 行 ⇒ 进程非 0 |
| 非目标 | GPU 通道（T10 二期；容差门与回退承诺见 [gpu_backend.md](./gpu_backend.md)）、v1/v2 行为回归（既有用例负责）、性能与吞吐（bench 负责）、真实精度指标（只验链路与数值口径） |

**为什么这样设计**：V3 的执行同源（C4）意味着「参考」与「优化」消费同一份 `ExecPlan`、同一批算子实例；两条路径的**唯一合法差异**来自「在哪算、怎么切块、何时内联」（执行器语义），任何数值差异都必须是实现缺陷（融合折叠除外，见 §6）。对拍因此不需要第二套数值实现，只需要**逐字节**对比与「多配置穷举」——这正是「算子独立模块对拍」在 V3 的落地形态，DX12 二期把优化侧换成 GPU 后端即可复用同一框架（T10）。

## 2. 框架结构

| 文件 | 内容 | 关键点 |
|---|---|---|
| tests/ai/neural_network/v3/test_op_parity_common.h:1 | `CompareResult`（逐张量 memcmp + diff 元素数 + max_abs + max_ulp）、`Row`/`print_report`（统一表）、`ensure_pool`（复用 `runtime::get_pool`） | 用例私有头，不单独成 target；不新建线程池、不改 init 口径（C18） |
| tests/ai/neural_network/v3/test_op_parity_operators.cpp:441 | 门 1：运行时覆盖 + 13 算子执行矩阵（`registry_operator_coverage`） | 9 行报告 + conv sweep + dfl_anchor + 诊断档 |
| src/AI/neural_network/v3/compile/weight_layout.cpp:132 | `bind_weights` 融合溯源分支（v1 算子表 / checkpoint 路线） | 三源权重经 `FusionRule::weight_fold` 合成；不要求源算子数 == 计划节点数 |
| src/AI/neural_network/v3/compile/lower.cpp:193 | `batch_norm` 参数 schema 增 `eps`(float64, 可选；`snapshot_visible=false` 不进 RuleSetVersion) | ONNX `BatchNormalization.epsilon` 的 IR 落点；缺省仍 1e-5，既有 JSON plan_hash 不变 |
| src/AI/neural_network/v3/compile/compile.cpp:612 | `activation` 键的 v3 侧工厂（哲学修复轮 M1 重写） | 按 IR 的 `type` 实例化 v1 ActivationOperator（relu/sigmoid/tanh）；`leaky_relu` 由 v3 局部轻量算子承载 `negative_slope`；非 leaky 携带 slope / 未知 type ⇒ V3C1025；v1 注册表零改动 |
| tests/ai/neural_network/v3/test_op_parity_fusion.cpp:254 | 门 3：融合三档（良态 / 抵消 / 恒等 BN） | 断言按 C2 例外口径，两类配置都打印实测 |
| tests/ai/neural_network/v3/test_op_parity_fusion.cpp:624 | 门 5c：office-old 37 节点网端到端 | 融合 37→23、7 组 CBS、`bind_weights` 三源载权、解释器 + 执行器各一次 |

报告的列语义：

- `位级`：本行所有执行配置与解释器参照都 `memcmp==0` 且无形状不符；
- `max_abs` / `max_ulp` / `diff_elems`：最坏配置的实测值（位级行应为 0）；
- `用例数`：本行覆盖的执行次数（解释器参考 + 各执行配置；专项行 = 各预算档）；
- `结论`：`PASS` / `FAIL` / `记录（…）`。**「记录」行是显式登记的非位级诊断**（inline_intraop 通道 / 整网融合口径），不计入 PASS/FAIL；`FAIL` 行必然使进程非 0。

## 3. 算子覆盖表与执行矩阵

覆盖清单以 `Registry::operator_keys()` 运行时为准；每个算子在测试内**构造真实 IR → 编译 → 填确定性权重 → 解释器参照 → 执行器各档对比**。权重由用例确定性填充（同一 seed ⇒ 同字节），两条执行路径消费**同一份**算子实例，因此对拍与权重具体数值无关，但 stdout 可复现。

| op_key | 用例构造（IR 形态） | 权重来源 | 结果 |
|---|---|---|---|
| `conv2d` | [1,4,9,9]，4→6 k3 s1 p1 | 参数槽确定性填充 | 位级（含块内核专项，§5） |
| `batch_norm` | [1,6,5,5]，num_features=6 | gamma/beta + running 统计确定性填充 | 位级 |
| `silu` | [1,6,5,5] | 无参数 | 位级 |
| `max_pool2d` | [1,4,8,8]，k2 s2 p0（v1 缺省构造） | 无参数 | 位级 |
| `upsample` | [1,4,4,4]，nearest ×2（v1 缺省构造） | 无参数 | 位级 |
| `concat` | 两输入 [1,4,4,4] + [1,3,4,4]，dim=1 | 无参数 | 位级 |
| `c2f` | [1,8,8,8]，8→8 n=1 shortcut | 复合算子递归参数 + 内部 BN 统计 | 位级 |
| `sppf` | [1,8,8,8]，8→8 k5 mid=4 | 复合算子递归参数 + 内部 BN 统计 | 位级 |
| `detect_head` | 三输入 8/16/32 通道，nc=4 reg_max=16 depth=1 | 6 个头卷积参数确定性填充 | 位级 |
| `conv_bn_silu` | [1,4,9,9]，4→6 k3 s1 p1 | conv + 内部 BN 参数/统计 | 位级 |
| `dense` | [1,4]，4→8 | weight/bias | 位级 |
| `activation` | [1,6,5,5]，type=relu（无 slope） | 无权重；`activation_type_semantics` 另覆盖 sigmoid/tanh/leaky_relu（slope=0.1）与「非 leaky 带 slope ⇒ V3C1025」 | 位级 |
| `dfl_anchor` | 常量节点 → 唯一消费者 concat（P1 折叠后不进计划） | 无权重；折叠 payload 逐位比对 | 位级（折叠 payload 逐位相等） |

执行矩阵（每个算子 5 档 + 解释器参照 = 6 次执行，报告 `用例数=6`）：

| 配置 | 在途 | 块内核 | inline_policy | 断言 |
|---|---|---|---|---|
| `i1_auto` | 1 | 开 | `auto_single_frame`（缺省；单块节点由驱动线程内联） | memcmp==0、`inline_waits==0`、`blocks_dispatched==blocks_completed` |
| `i2_auto` | 2 | 开 | `auto_single_frame`（在途>1 ⇒ 不内联，池派发） | 同上 |
| `i1_never` | 1 | 开 | `never`（全部池派发，对照档） | 同上 |
| `i1_always` | 1 | 开 | `always`（强制内联，对照档） | 同上 |
| `i1_no_kernels` | 1 | **关**（整节点前向） | `auto_single_frame` | 同上 |

覆盖门断言（tests/ai/neural_network/v3/test_op_parity_operators.cpp:441）：

- `missing_builders` = 注册表中「测试无法构造」的算子（必须为 0）；
- `extra_builders` = 测试构造了但注册表没有的算子（必须为 0）；
- `builders.size() == operator_keys().size()`（当前 13）。

`dfl_anchor` 的口径（tests/ai/neural_network/v3/test_op_parity_operators.cpp:754）：它是**编译期常量节点**，P1 把 `values` payload 折进唯一消费者 `params["dfl_anchor"]` 并删除节点；因此对拍 = ①计划里不再有 `dfl_anchor` 节点；②折叠后的 `vector<double>` 与源 payload **逐字节相等**；③折叠后的计划（silu→concat）在执行器各档与解释器位级一致。

## 4. 运行与取证

```powershell
# 定向构建（只构建这两个 target；v3 静态库变更后既有 v3 用例也必须重链）
cmake --build build --config Release --target test_op_parity_operators test_op_parity_fusion

# 两个用例各独立跑两次 + SHA256 记录 + inline_intraop 诊断档（env 开关）
pwsh -File t9_v3_logs/run_t9_parity.ps1

# 既有 v3 用例回归（12 个 target，逐个跑并记录 exit code）
pwsh -File t9_v3_logs/run_v3_regression.ps1
```

取证口径：

- 每个测试**独立运行两次**，stdout 必须**逐字节一致**；SHA256 落 `t9_v3_logs/parity_sha256.txt`（含每档 exit code）。为满足该门，两个测试的 `main` 在 `debug::test::init` 前关掉日志的线程 id 前缀（`MES::get_thread_id_enable() = false`）——线程池 init 的 INFO 行原本带跨进程变化的 `[std::this_thread::get_id()]`，属日志呈现，不涉及断言/执行路径。
- `inline_intraop` 诊断档按定义**非确定**（见 §8），默认不测量、只打印固定说明；设 `T9_MEASURE_INLINE_INTRAOP=1` 才真实测量，结果落独立日志（不参与两次 SHA256 门）。
- 资产缺失（office-old 的 json+onnx 未入库）时，融合用例内的资产用例跳过，`test_op_parity_fusion` main 返回 **77**（CTest 记 Skipped）；`test_op_parity_operators` 的 office 诊断档仅跳过自身（其余用例照常 PASS）。

## 5. conv2d 块内核位级专项（T4 遗留验收）

执行器的 conv2d 块内核按**空间列轴**切块：块界落在 16 列边界或全局尾部余数区（src/AI/neural_network/v3/run/executor.cpp:845），使每列在块内与解释器整段 gemm 中落到**同一路径**（整 16 列 AVX 微核 FMA / 尾部标量余数），归约顺序不变 ⇒ 逐字节一致（[executor.md](./executor.md) §4）。

专项用例（tests/ai/neural_network/v3/test_op_parity_operators.cpp:480）用 **cost 固定、预算扫描** 的方式强制块数：

- `cost = in_channels × out_channels × k² = 64×64×6² = 147456`；`kGrain=4096` ⇒ `ceil(cost/kGrain)=36`；`blocks = min(36, budget)`；
- 输入 [1,64,26,26]、k=6 s1 p0 ⇒ 输出 21×21 = **441 列 = 27 个 16 列 tile + 9 列尾**，调度单元 36 ≥ 32（最大块数下每块都有真实列区间）；
- 预算 `1/2/3/4/8/13/16/32` ⇒ 计划 `schedule[0].blocks` 实测分别为 `1/2/3/4/8/13/16/32`（逐档断言），每档解释器 vs 执行器 `memcmp` 全等、diff=0、elems=28224；
- 对照档 `use_block_kernels=false`（整节点前向）diff=0。

实测表见 §9（`conv2d / block_count_budget_sweep`）。结论：**T4 遗留的「conv 块内核 16 列位级对齐」在 1~32 块与 8 种线程预算下逐字节成立**。

## 6. 融合等价性（C2 显式例外）

**事实**（T9 前置 D，2026-11-15 实测）：FP32 下 `conv_bn_silu` 与三连 `conv→bn→silu` **不可能位级相等**——未融合路径对 `z` 逐元素做 BN，融合路径改的是卷积乘加输入（`w·scale`），舍入点不同；折叠误差量级 ≈1e-6×`Σ|xw|`，经 SiLU 在 0 附近压缩后输出域 ULP 会被放大。

**用户裁定**（方案 §7，C2 例外项）：融合 vs 三连 ——

| 配置 | 断言 | 说明 |
|---|---|---|
| 良态（全正权重/正输入，无抵消） | `max_abs ≤ 2e-5` **且** `max ULP ≤ 8` | 两类配置都打印实测 |
| 抵消（u 可近 0，SiLU 压缩放大 ULP） | `max_abs ≤ 2e-5`（ULP 只打印，**不设门**） | 输出域 ULP 在该配置下不是稳定量 |
| 恒等 BN（γ=1 / β=0 / μ=0 / σ² 使 `float(σ²+eps)==1.0f`） | **`memcmp==0`（逐字节）** | 证明折叠机制本身零误差：先断言折叠后 `w′/b′` 与源 conv 权重逐位相等，再断言整链输出逐字节相等 |

用例：tests/ai/neural_network/v3/test_op_parity_fusion.cpp:254（良态）、:332（抵消）、:376（恒等 BN）。恒等 BN 的 σ² 在 `1−eps` 的 float 邻域内搜索，命中「FP32 下 `σ²+1e-5f` 恰为 1.0f」的值 ⇒ 未融合 BN 的 `inv_std==1.0f`、`u=z` 位级恒等；折叠侧 `scale=γ/√(σ²+eps)` 在 double 域算出与 1 的差约 6.8e-9（< 0.007 ULP），写回 float 时舍入回原值 ⇒ `w′==w`、`b′==b`。

**未融合路径与其余所有对拍仍为位级**；融合后计划在「执行器 vs 解释器」之间的对比同样要求 `memcmp==0`（执行器不引入容差）。

## 7. 融合 arm 三项前置

`enable_fusion` **缺省仍为 `false`**（[compile.md](./compile.md) §3）；默认开启的前置三项本轮状态：

### 7.1 ONNX `BatchNormalization.epsilon` → IR params

| 项 | 落点 | 实测 |
|---|---|---|
| IR 参数 schema | `batch_norm` 增可选 `eps`(float64)，且 `snapshot_visible=false` 不进 RuleSetVersion（src/AI/neural_network/v3/compile/lower.cpp:193；字段定义 include/AI/neural_network/v3/registry/registry.h:42） | 用例断言 schema 含 `eps` 且 `optional`/`float64` |
| matcher 读属性 | ONNX 前端读 `BatchNormalization.epsilon`；仅当 ≠ 缺省 1e-5 时写入 IR params（src/AI/neural_network/v3/frontend/onnx/matcher.cpp:1770） | 非缺省 eps 进 IR；缺省不写键（既有 hash 口径不变） |
| 导出端写回 | IR→ONNX 把 `params["eps"]`（缺省 1e-5）写回 `epsilon`（src/AI/neural_network/v3/frontend/onnx/export_ir.cpp:715） | IR→ONNX→IR：eps=0.001 保留为 `float(0.001)`；缺省 eps 归一化为「无键」 |
| 既有计划 hash | 缺省 eps 不进 IR params ⇒ 既有 JSON/ONNX 计划 `plan_hash` 口径不变 | `test_plan_repro` 仍为 `dc1972e3b1876bbb`（见 §9 回归） |

用例：tests/ai/neural_network/v3/test_op_parity_fusion.cpp:460（schema）、:484（roundtrip）。

### 7.2 `compile::bind_weights` 接融合溯源（v1 算子表 / checkpoint 路线）

`bind_weights(plan, src_names, src_ops, reg = nullptr)`（src/AI/neural_network/v3/compile/weight_layout.cpp:132）：

- `plan.fusions` 为空 ⇒ 旧口径（按同名算子逐槽回填），既有调用方三参不变；
- 非空 ⇒ **不再要求源算子数 == 计划节点数**：每个融合节点按 `plan.fusions` 的溯源取源算子（conv 的 `weight/bias`、BN 的 `gamma/beta` + `running_mean/running_var`、silu 空），调注册表 `FusionRule::weight_fold` 合成 4 个参数槽 + 1 组 running 统计，再逐槽回填；
- 合成公式只在注册表（`builtin_rules.cpp::fold_cbs_conv_bn_silu`），本函数零权重算术；
- 失败确定性码：`V3W1001`（缺源算子，报文含完整清单）/ `V3W1002`（参数个数不等）/ `V3W1003`（元素数或统计长度不符）/ `V3W1005`（缺注册表 / 规则无 `weight_fold` / 合成拒绝）。

用例：tests/ai/neural_network/v3/test_op_parity_fusion.cpp:796（3 源→1 融合成功、缺源 V3W1001、缺注册表 V3W1005）；office 端到端见 §7.3。

### 7.3 office-old 37 节点网端到端

用例：tests/ai/neural_network/v3/test_op_parity_fusion.cpp:624；取材 = `examples/yolov8_demo/res/models/yolov8n-office-old/{yolov8n-office-old_config.json,.onnx}`（37 operators / operator_fusion=false，T3/T4 的 37 节点证据基），输入 `1×3×160×160` 确定性 LCG。

| 项 | 口径 | 实测 |
|---|---|---|
| 结构 | 37 → 23、`conv_bn_silu`×7、`batch_norm`×0；每条融合溯源 `sources` 恰为 `conv2d→batch_norm→silu` | 见 §9 |
| 载权（7b） | `bind_weights(plan, ref->operator_names, ref->operators, &reg)`：`folded=7`、`fold_source_nodes=21`、`nodes_bound=23` | 见 §9 |
| 执行 | 融合 plan：解释器一次 + 执行器一次（块内核开、inline auto）；未融合 plan：解释器一次 | 见 §9 |
| 融合 vs 未融合（整网） | **口径声明**：整网是 7 组 CBS + c2f/sppf/det 等的复合，误差可跨组累积；门 3 的 2e-5 阈值在**单 CBS 组**用例断言，整网只打印 `max_abs/max_ulp/差异元素数` + 宽松健全性界（1e-3，tests/ai/neural_network/v3/test_op_parity_fusion.cpp:763 `DEBUG_EXPECT_LE(net_cr.max_abs, 1e-3)`），**不宣称位级** | 见 §9 |
| 覆盖边界（T12 登记） | 结构上 7 组 CBS 全量验证（`plan.fusions.size()==7` + 每组 sources 逐一验 `conv2d→batch_norm→silu`），但**数值上未逐组做「融合执行器 vs 解释器」对拍**：只有（a）单组三档（良态/抵消/恒等 BN）、（b）23 节点整体一次 `diff=0`。逐组数值对拍需按 `plan.fusions` 切子图，框架具备该溯源、尚未做 | t9_v3_logs/fusion_run1.out；T9 质量轮 L4 |
| 可复现性（T12 登记） | office 资产在 `examples/yolov8_demo/res/models/`，被 `.gitignore` 的 `res/` 规则忽略（`.gitignore:35`）；**资产缺失时本用例跳过、`main` 返回 77（CTest 记 Skipped）**，整网数字不可复现。故 §9.4 的整网数字只在带资产的本地工作区成立 | tests/ai/neural_network/v3/test_op_parity_fusion.cpp:17-18、:625 |
| 融合执行器 vs 融合解释器 | 执行器无容差 ⇒ 必须 `memcmp==0` | 见 §9 |

## 8. inline_intraop 通道（残余）

`SessionOptions::inline_intraop` 是 2026-11-15 用户裁定放行的通道：驱动线程内联执行单块复合节点时，在其 forward 外层套 `core::intraop_subtask_scope(hardware_concurrency)`（与 V1 `InferenceEngine::predict` 同口径，src/AI/neural_network/v3/run/executor.cpp:1135）。**缺省仍为 `false`**，原因是对拍实测非位级：

- `inline_intraop=false`（缺省）：office 37 节点 @160，内联执行 vs 解释器 **bit_equal=YES diff=0**（`nodes_inlined=30`、`inline_waits=0`）——内联只改「在哪算」，不改数值；
- `inline_intraop=true`：同一图同一输入，**bit_equal=NO**，且区间**运行相关**（同一二进制、同机、同一用例，逐次不同）。已登记的三次观测：

| 观测 | 差异元素 / 75600 | max_abs | max_ulp | 来源 |
|---|---|---|---|---|
| T9 实现轮 | 53913~59510 | 1.71661e-05~4.19617e-05 | 100352~196608 | T9 实现轮自述（t9_v3_logs） |
| T9 质量轮复跑 | 59911~61111 | 3.43e-05~4.58e-05 | 65536~294912 | T9 质量轮（方案 §7 2026-11-17 条） |
| T12 文档取证（2026-11-18） | **53836** | **1.52588e-05** | **65536** | t12_v3_logs/qa_docs_inline_intraop.out |

  ULP 极大值出现在近 0 输出，属 silu 压缩放大。**该档按定义非确定：数字只作量级证据（~5.4e4~6.1e4 / 7.56e4 元素、max_abs 1.5e-05~4.6e-05），不得当门**（当门即 flaky）。缺省 `false` 与此无关（缺省档是确定的 bit_equal=YES diff=0）。

原因（T4 已归因，本轮复测一致）：算子内 conv 并行按「行单元 = oh 段」切块，块首列 `j0=oh0*Wout`（office 图 Wout=40/20/10/5）**不是 16 列对齐**；gemm 向量微核按列在 N 中的位置分类（整 16 列 FMA / 尾列标量）⇒ 同一列在块内与整段里落到不同路径。输出层表现为 ULP 级差异：普通元素 1~3 ULP 量级，近 0 元素因 ULP 间距极小被放大到十几万（上表 `max_ulp`）。

**通道仍缺的条件**（不得为凑绿改 v1 数值内核或 `src/AI/neural_network/operators/**`）：把算子内 intraop 的列切分做成 16 列对齐（或让内联路径与解释器整段 gemm 走同一分块口径），之后把 `inline_intraop` 缺省改为 true 并重跑本框架全量门。在此之前缺省保持 `false`，[executor.md](./executor.md) §3.1 与本节一致。

诊断档运行方式：`pwsh -File t9_v3_logs/run_t9_parity.ps1` 会以 `T9_MEASURE_INLINE_INTRAOP=1` 跑一次并落 `t9_v3_logs/operators_inline_intraop.out`；因该档非确定，默认门只跑确定性子集。

## 9. 统一报告与实测汇总

### 9.1 算子覆盖（`test_op_parity_operators`，13 算子 × 5 执行配置 + conv 专项）

| 算子 | 位级 | max_abs | max_ulp | diff_elems | 用例数 | 结论 |
|---|---|---|---|---|---|---|
| activation | YES | 0 | 0 | 0 | 6 | PASS |
| batch_norm | YES | 0 | 0 | 0 | 6 | PASS |
| c2f | YES | 0 | 0 | 0 | 6 | PASS |
| concat | YES | 0 | 0 | 0 | 6 | PASS |
| conv2d | YES | 0 | 0 | 0 | 6 | PASS |
| conv_bn_silu | YES | 0 | 0 | 0 | 6 | PASS |
| dense | YES | 0 | 0 | 0 | 6 | PASS |
| detect_head | YES | 0 | 0 | 0 | 6 | PASS |
| dfl_anchor | YES | 0 | 0 | 0 | 6 | PASS |
| max_pool2d | YES | 0 | 0 | 0 | 6 | PASS |
| silu | YES | 0 | 0 | 0 | 6 | PASS |
| sppf | YES | 0 | 0 | 0 | 6 | PASS |
| upsample | YES | 0 | 0 | 0 | 6 | PASS |
| conv2d（块数扫描 1/2/3/4/8/13/16/32 + no_kernels） | YES | 0 | 0 | 0 | 9 | PASS |

### 9.2 conv2d 块数/预算扫描

| budget | blocks（实测） | 位级 | diff | elems | 结论 |
|---|---|---|---|---|---|
| 1 | 1 | YES | 0 | 28224 | PASS |
| 2 | 2 | YES | 0 | 28224 | PASS |
| 3 | 3 | YES | 0 | 28224 | PASS |
| 4 | 4 | YES | 0 | 28224 | PASS |
| 8 | 8 | YES | 0 | 28224 | PASS |
| 13 | 13 | YES | 0 | 28224 | PASS |
| 16 | 16 | YES | 0 | 28224 | PASS |
| 32 | 32 | YES | 0 | 28224 | PASS |
| 8（no_kernels） | — | YES | 0 | 28224 | PASS |

### 9.3 融合等价性（C2 例外）

| 配置 | elems | memcmp 位级 | diff_elems | max_abs | max_ulp | 结论 |
|---|---|---|---|---|---|---|
| 良态 | 216 | NO | 166 | 1.52588e-05 | 7 | PASS（绝对差 + ULP 门） |
| 抵消 | 216 | NO | 171 | 1.66893e-06 | 246 | PASS（绝对差门；ULP 记录） |
| 恒等 BN | 216 | **YES** | 0 | 0 | 0 | PASS（位级） |

（以上为 T9 前置 D 的已知数值，本轮用例按同一构造复测；恒等 BN 为本轮新增位级断言。）

### 9.4 office 37 节点端到端与融合前置

实测（`t9_v3_logs/fusion_run1.out`，输入 `1×3×160×160`，budget=4）：

| 项 | 实测 |
|---|---|
| 结构 | `ir_nodes=37`、`ir_hash=c867bb5c76878de7`；融合后 **fused_nodes=23、fusions=7、conv_bn_silu=7、batch_norm=0、chains_ok=YES** |
| 载权（7b，v1 算子表路线） | `nodes_bound=23`、`folded=7`、`fold_source_nodes=21`、`tensors_copied=240`、`elements_copied=3162480` |
| 融合执行器 vs 融合解释器 | **bit_equal=YES diff=0 elems=75600**（执行器无容差） |
| 整网融合 vs 未融合（解释器对解释器） | memcmp 位级 **NO**；差异元素 **60558 / 75600**；`max_abs=3.8147e-05`；`max_ulp=180224`。**口径**：整网是 7 组 CBS + c2f/sppf/det 等的复合，误差跨组累积；门 3 的 2e-5 阈值在单 CBS 组用例①断言，整网**不宣称位级**，只如实记录（超 2e-5 的原因即「多层折叠误差累积 + 复合算子内部 BN/SiLU 的输入差异」） |

### 9.5 两次运行 SHA256（stdout 逐字节一致）与回归

| 用例 | 两次运行 | exit | SHA256（两次相同） |
|---|---|---|---|
| `test_op_parity_operators` | run1 == run2（逐字节） | 0 / 0 | `86B667165E9A3D85E5ADBC5552FBDE7DC442D86B2A9FF82CF81CBA2D95C30ED8` |
| `test_op_parity_fusion` | run1 == run2（逐字节） | 0 / 0 | `1E9E3AB1C4D30A6046CF973952503B8BC77AA5C75095BFBB1F4C8893BA3BD72B` |
| `test_op_parity_operators`（`T9_MEASURE_INLINE_INTRAOP=1` 诊断档） | 只跑一次（非确定，不参与 SHA256 门） | 0 | `154ACD69E143F59798F8FC8D3DA14DF4BAF3C72DD2E1F0BAD11D9488FBBD8F94` |

指纹记录：`t9_v3_logs/parity_sha256.txt`。既有 v3 回归（12 个 target，`t9_v3_logs/v3_regression.txt`）：全部 exit 0；其中 `test_plan_repro` 的 `plan_hash` **dc1972e3b1876bbb** 与 T2 基线逐字节一致（本轮的 eps schema 用 `snapshot_visible=false` 不进 RuleSetVersion，因此未改 hash 口径），`test_compile_passes` 11/11、`test_executor_parity` 1/1、`test_fusion_weights` 7/7、`test_frontend_onnx_parity` 4/4、`test_frontend_json` 3/3、`test_target_adapter` 6/6、`test_multitask_head_spec` 4/4、`test_ir_model` 5/5、`test_ir_hash` 6/6、`test_ir_validate` 8/8、`test_ir_registry` 4/4。

## 10. 残余风险与下一步

1. **office 整网融合差异**不是单组门：整网 `max_abs` 可跨 7 组 CBS 与其他节点累积，可能超过 2e-5；本轮按 §7.3 口径如实打印，不宣称位级。若需要整网门，应由用户裁定阈值或改为逐组对拍（当前框架可扩展为「按融合组切子图对拍」）。
2. **inline_intraop 仍未默认开启**：缺 16 列对齐的算子内并行口径（§8）；在满足前不得改缺省、不得改 v1 数值内核。
3. **块内核只有 conv2d**：其余重节点（c2f/sppf/detect_head）在 plan 里是整节点前向（在途 1 时内联），块级并行度仍待后续任务；本框架的「每块内核必须有 vs 单线程位级用例」口径已就位，新增块内核应扩展 §5 式专项。
4. **dfl_anchor 无常量执行路径**：对拍口径是折叠 payload 逐位相等（§3），不是执行器执行该节点（引擎不支持常量节点直接进计划）。
5. **诊断档非确定**：inline_intraop=true 的数字不可作为 SHA256 门；只记录趋势/量级。
6. **资产依赖**：office 用例依赖 res/（.gitignore 忽略）；缺失时 fusion 用例 77 跳过，operators 的诊断档自行跳过。
7. **本轮对既有用例的两处契约对齐**（不是凑绿，均因 T9 前置 D / eps schema 的既定契约）：
   - `test_compile_passes::constant_fold_identity_bn` 的 (e) 子例原断言「int64 形态 eps=0 也折叠」；`batch_norm.eps` 声明为 float64 后该形态被确定性拒绝（V3C1001 / param_type_mismatch），用例改为断言拒绝（double eps=0 的折叠仍由 (d) 覆盖）。
   - `test_compile_passes::fusion_only_from_registry` 原依赖「注册表有规则即折叠」；T9 前置 D 已把融合改为 `CompileOptions::enable_fusion` 显式启用（缺省 false），用例的融合臂补 `enable_fusion=true`，断言语义不变。
8. **registry.md 锚点（T12 已闭环）**：本轮 `ParamSpec::snapshot_visible` 只在 [compile.md](./compile.md) 与本文登记；`registry.md` 的既有锚点漂移（T9 前置 D 起累计）已在 T9 修复轮回核（43/43）并列入 T12 全量 16 页回核（本页 §12），不再是收口项。
9. **TOTAL elems 读数波动（判读口径）**：`test_executor_parity` 的累计元素数随 `latest` 策略丢帧而变（实测出现 **898128 → 952560**；本轮 §9 记的是 108864/档 × 9 档 ≈ 925344 一类读数）。**判读口径：只看每档 `diff=0` 与「每档 elems 与 plan 输出元素数一致」，TOTAL 只是各档之和、不是门**；TOTAL 变化不得单独解读为回归（各档 diff 恒 0 即数值等价成立）。
10. **整网健全性界 1e-3 不是裁定门**：`tests/ai/neural_network/v3/test_op_parity_fusion.cpp:763` 的 `DEBUG_EXPECT_LE(max_abs, 1e-3)` 是防崩溃/防离谱的 sanity 界，**超出 C2 裁定的「单 CBS 组 2e-5」口径**；它既不放宽也不收紧裁定门，只作整网记录的行内断言（T9 质量轮 L2，T12 登记）。

## 11. 错误码与边界

| 码 | 触发 | 用例 |
|---|---|---|
| V3W1001 | 融合载权缺源算子（报文含完整清单）/ 同名节点缺失 | tests/ai/neural_network/v3/test_op_parity_fusion.cpp:796 |
| V3W1002 | 融合/普通载权参数个数不等 | 共用回填路径 |
| V3W1003 | 元素数 / BN running 统计长度不符 | 共用回填路径 |
| V3W1005 | 缺注册表（有融合节点但未提供 reg）/ 规则无 `weight_fold` / 合成拒绝 | tests/ai/neural_network/v3/test_op_parity_fusion.cpp:796 |

边界（本轮未改）：

- 未改 `thread_pool.*`、`runtime/**`、v1/v2 生产路径、`src/AI/neural_network/operators/**`、`examples/**`、顶层 CMake、`cmake/**`、`v3/run/processors/**`、`v3/train/**`、`v3/loss/**`、`v3/data/**`；
- v3 侧改动仅：`v3/compile/lower.cpp`（eps schema）、`v3/compile/compile.cpp`（activation 工厂补缺）、`v3/compile/weight_layout.{h,cpp}`（融合载权）+ 新增用例/测试公共头 + 本手册与相关手册段落。
- `registry::OperatorDesc::parity` 字段（T1 预留的「对拍声明」）本轮**未启用**：覆盖真源是 `operator_keys()` 运行时集合，不经声明字段（避免「声明了但没用例」的假绿）。

## 12. GPU 档对拍（T10.4）

> 范围：**13 键 × {GPU 档, 执行器回退档}**，GPU 档含 `fp32 / fp16-A / fp16-B` 三轨。GPU 通道按容差门（方案 §1 G2、[gpu_backend.md](./gpu_backend.md) §4.2/§4.4），**回退档仍位级**（§5）。用例 = `test_gpu_parity_ops` / `test_gpu_parity_fp16` / `test_gpu_parity_fallback` + `test_gpu_dense_backward_dx12`（4 个 ctest target）。本轮只改 `tests/**` 与 CMake 纯追加，未改库。
> 检查点：实现轮 `%TEMP%/dsh-checkpoints/s-9d0c736af4/T10-t10-4-parity-实现轮.md`、修复轮 `%TEMP%/dsh-checkpoints/s-9d0c736af4/T10-t10-4-parity-修复轮.md`；stdout 取证：`build/t10_4_ops_final.log`、`build/t10_4_fp16_final.log`、`build/t10_4_fallback_final.log`、`build/t10_4_densebwd_final.log`，修复轮复跑另见 `build/tmp_logseg/_fixpr_ops.log`、`build/tmp_logseg/_fixpr_dense.log`。

### 12.1 13 键覆盖表

判定口径（方案 §1 G2）：**fp32** `max_abs ≤ 1e-4` **且**良态（`|ref| ≥ 5e-2`）`max_ulp ≤ 256`（朴素 `max_ulp` 只打印不设门）；**fp16** `max_abs ≤ 5e-3`、ULP 只打印不设门、双参考以 CPU fp32 判定（GPU fp32 只作归因）。表中数值为最坏档位；`conv2d` 与 `dense` 各覆盖两档 shape，故 13 键展开为 15 行。

| key | 状态 | fp32 max_abs | fp32 ulp@5e-2 | fp16-A max_abs | fp16-B max_abs | verdict |
|---|---|---|---|---|---|---|
| activation | tested | 0 | 0 | 0.0002441 | 0.0002441 | PASS |
| batch_norm | tested | 4.47e-08 | 10 | 0.0003062 | 0.0003062 | PASS |
| c2f | tested | 5.96e-08 | 4 | 0.0003322 | 0.0003379 | PASS |
| concat | tested | 0 | 0 | 0.0002441 | 0.0002441 | PASS |
| conv2d@(1,3,160,160) | tested | 4.768e-07 | 52 | 0.002096 | 0.002096 | PASS |
| conv2d@(1,16,160,160) | tested | 4.768e-07 | 40 | 0.001961 | 0.002073 | PASS |
| conv_bn_silu | tested | 1.304e-08 | 0 | - | - | PASS（fp32）/ SKIP（fp16） |
| dense@(1,64) | tested | 2.384e-07 | 20 | 0.001104 | 0.0009623 | PASS |
| dense@(4,256) | tested | 8.345e-07 | 92 | 0.002013 | 0.002135 | PASS |
| detect_head | tested | 2.98e-07 | 40 | 0.001673 | 0.001673 | PASS |
| max_pool2d | tested | 0 | 0 | 0.0002441 | 0.0002441 | PASS |
| silu | tested | 1.192e-07 | 3 | 0.0007072 | 0.0007072 | PASS |
| sppf | tested | 5.96e-08 | 4 | 0.0003582 | 0.0003575 | PASS |
| upsample | tested | 0 | 0 | 0.0002441 | 0.0002441 | PASS |
| dfl_anchor | N/A | - | - | - | - | N/A |

- **fp16-B 列来源**：`test_gpu_parity_fp16` 对 12 个可测键都跑 A/B 两轨；`test_gpu_parity_ops` 的 B 轨只覆盖 native 键（`conv2d`/`dense`，数值与 fp16 用例一致）。`conv_bn_silu` 的 fp16 SKIP 原文：`conv_bn_silu 显式拒绝 fp16 存储（cbs 着色器无 fp16 变体）⇒ 不可测`；`dfl_anchor` 是编译期常量折叠（无算子实例/无节点）⇒ N/A（只验折叠位级：`folded_bitequal=YES`、`cpu_repeat_bitequal=YES`、`cpu_repeat_diff=0`）。
- **双向集合断言**：`probe_key_set=13 tested=12 skipped=0 na=1 union=13`（`registry_vs_probe13: missing=0 extra=0 => SAME`）；`tested ∪ skipped ∪ na == probe_key_set` 且三者互斥，缺一即 FAIL（`dfl_anchor` 计入 `na`；`conv_bn_silu` 的 fp16 SKIP 只影响行、不影响键集合，故该键仍记 `tested`、`skipped=0`）。
- **汇总行**：`表行 PASS=43 FAIL=0 SKIP=1 N/A=1 回退档行=12（回退 FAIL=0）`（`PASS=43` = GPU 档 31 行：14 fp32 + 13 fp16-A + 4 fp16-B；+ 回退档 12 行）。worst：fp32 `max_abs=8.345e-07`（`dense@(4,256)`）/良态 ULP **92**；fp16-A `2.096e-3`（`conv2d@(1,3,160,160)`）；fp16-B `2.135e-3`（`dense@(4,256)`）。
- **回退档**：12 行全 `memcmp=0`（每键一次；`dfl_anchor` 无执行档、无回退行）。示例（`activation`）：`plan_backend(all)=cpu reason=plan_backend=cpu bytes=819200 memcmp=0 no_gpu_entry=1 gpu_nodes=0 cpu_nodes=1 rows_bit_equal=1`；`conv2d` 回退 `bytes=204800`、`dense@(1,64)` 回退 `bytes=512`、`detect_head` 回退 `bytes=142800`（其余键同为 `memcmp=0`）。

### 12.2 fp16 双轨与计数

- **钉轨方法**：A 轨 `rhi::fp16_legacy_fp32=true`（fp32 算 + fp16 存）；B 轨 `rhi::g_dx12_native_fp16_avail_override=1`（强制 DXC native）。显式回读断言 + 同一 native 键 A/B 至少一档不恒等 ⇒ `[FP16-PIN] 两轨钉住自证: conv2d=DISTINCT dense=DISTINCT => PINNED_OK`（`conv2d`/`dense` 两档 shape 均 `A_vs_B bit_equal=0`）。
- **分类集合断言**：`fp16_native_keys={conv2d,dense}`、`fp16_unsupported_keys={conv_bn_silu}`（`⊇{conv_bn_silu}` 成立）；执行器逐键计数 **12 键**（`counts.size()==12`，`dfl_anchor` 不执行、不入计数）。
- **计数口径的已知偏差（如实登记）**：`fp16_native_nodes` 是**按键分类**（`conv2d`/`dense` 命中即计），**不反映 native 实际使用**；库无「实际 native 使用」计数器。因此 DXC 不可用档不强行断言该计数 `==0`，硬判据 = `dx12_native_fp16_available()==0` + 与 legacy A 轨逐字节一致（见 §12.3 第 3 条）。

### 12.3 T10.3 三条遗留（已补成用例并实测，`test_gpu_parity_fallback`）

1. **混合计划真实回退节点的逐字节对拍**：A1（2 个 GPU `max_pool2d` + 1 个 `plan_backend=cpu` 的 `upsample`）整帧 vs 全 CPU `bytes=2048 memcmp=0 gpu_nodes=2 cpu_nodes=1 no_gpu_entry=1`；A2（`concat` 有 CPU 输入 ⇒ GPU 入口本次不可执行 ⇒ `operator_internal_cpu`；回退节点在输出链上，另有 2 个 GPU 成功节点）整帧 `bytes=65536 memcmp=0 internal_cpu=1`。
2. **失败/异常降级计数**：B 档 office ONNX 37 节点 DX12+fp16 实测 `gpu_fail_fallback_nodes=1`（`gpu_exception_fallback_nodes=0`）、reason 非空、失败节点确为 `detect_head` node[36]；原因原文 `gpu_failure: DetectHead GPU: cls_heads[0] 前向失败或降级: DetectBranch GPU: 层[0] 前向失败: ConvBnSiLU GPU 回退缺少 CPU 输入（推理态）`。该回退行 `bit_equal=0` 是上游 fp16 存储的 fp32 镜像与「全 CPU」fp32 输入不同所致，位级承诺只对同一输入成立，不是缺陷。
3. **DXC 不可用路径**：C 档 `g_dx12_native_fp16_avail_override=0` ⇒ `dx12_native_fp16_available()==0`（`native_query=0`），输出与 legacy A 轨逐字节一致（`L_vs_A bit_equal=1`；`conv2d bytes=8192`、`dense bytes=2048`），与 native 轨不同（`L_vs_NAT bit_equal=0`）。

### 12.4 dense 反向 64 轮长期回归（`test_gpu_dense_backward_dx12`）

DX12 `dense(256→512, batch4)` 连续 64 次前向 + `run_gpu_backward`（每次 `clear_pending_param_grads`、fp32 无 `precision_scope`）⇒ `iters=64/64 first=last=1.43051e-06 min=max span=0 |last-first|=0 increasing_steps=0/63`；`∇x bit_same_as_first=64/64`（STABLE，**门**：必须 64/64 逐字节相同，不稳定即 FAIL）；前向**每轮核对**、门覆盖 64/64，worst `9.53674e-07`（≤`1e-4`）；`increasing_steps` 只作**诊断**（其判定作用由 `drift_ok` 覆盖）。判据：每次 `max_abs ≤ 1e-4` 且良态 ULP ≤256；无漂移 = `|last-first| ≤ 1e-5` 且 `span ≤ 1e-5`。

### 12.5 运行与判定

- **运行方式**：`ctest --test-dir build -C Release -R "^test_gpu_parity|^test_gpu_dense_backward_dx12" --output-on-failure` ⇒ **4/4 Passed、13.45 s（首跑）/ 13.71 s（修复后复跑）**（2026-11-21；13.45 s = 实现轮批次，13.71 s = 修复轮 13:46 复跑批次，见 `build/t10_4_fixp_ctest_final.log`；CMake `SKIP_RETURN_CODE 77`，TIMEOUT 900/900/900/600）。
- **无 DX12 机器**：打印 `[SKIP] 无可用 GPU 上下文: <last_error>` 并 `return 77`（CTest 记 Skipped），不静默、不算失败。
- **判定口径**：引用方案 §1 G2——fp32 `max_abs ≤ 1e-4` + 良态 `max_ulp ≤ 256`（朴素 ULP 只打印）；fp16 `max_abs ≤ 5e-3`、ULP 只打印、双参考以 CPU fp32 判定；回退档 `memcmp==0`。本页不新增阈值；§9 的 CPU 位级报告（T9）保持不变，GPU 门是独立一层。

### 12.6 本用例的已知局限（2026-11-21 质量轮复核）

1. **fp16 分类计数与库同源，不是「实际使用」证据**：`fp16_native_keys` / `fp16_unsupported_keys` 来自执行器计数，而 `gpu_executor.cpp` 在派发前按 `op_key` 硬判（`conv2d`/`dense` 命中即计、`conv_bn_silu` 命中即记 unsupported）⇒ 集合与库的分类逻辑同源，**不能证明 native fp16 实际被执行**。抗退化信号只有 A/B `bit_equal=0`（钉轨生效）与 fp16 `max_abs ≤ 5e-3`（数值未退化）；库侧**没有**「实际 native 使用」计数器，属挂账。
2. **A1/A2 的位级相等是构造保证的**：混合计划回退用例中的 GPU 节点刻意选为**纯取值/纯复制**算子（A1 `max_pool2d` 纯取值、A2 `upsample` 纯复制）⇒ 其 CPU 回退结果与全 CPU 输入天然同值。该用例只验证「路由正确 + CPU 镜像管线字节无损」，**不验证混合计划中计算算子（conv/bn/silu 等）的数值回退**；要该证据需另构造（受 `V3IR4001`「无消费者且不在 outputs[] 的死分支被拒」约束，不能靠不可达分支凑）。
3. **回退档比较是承诺的定义，不是独立对照**：回退档与参考两侧走**同一个** `op->forward` / `forward_multi` CPU 内核 ⇒ `memcmp==0` 正是「回退 = 全 CPU 位级一致」这条承诺自身的定义；它不是「两套实现互相对拍」的独立证据。
4. **`fallback-B` 的 `#36` 硬断言依赖 37 节点资产**：`detect_head_index==36` 只在 `plan.nodes==37` 时硬断言；资产变化（节点数不是 37）时该断言静默放宽（只计数/打印，不 FAIL）。当前命中：`plan_hash=bb0067336ec62d80`、`nodes=37`。
5. **fp16 A/B「不恒等」只按「至少一档」硬化**：native 键的 A/B 不恒等断言是「两档 shape 至少一档 `bit_equal=0`」；若某档 native 与 legacy 恰好同值，不判缺陷（不会误报），因此该断言不能证明每一档都真正走了两条不同路径。
6. **无 DX12 机器的 `skip(77)` 未真机验证**：`[SKIP] 无可用 GPU 上下文 + return 77` 分支已实现、CMake `SKIP_RETURN_CODE 77` 已登记，但本机为 DX12 真机（RTX 5060 Laptop / 12_2），该分支从未在无 DX12 机器上实际跑到；与 `gpu_backend.md` §10 第 2 行同源缺口。
7. **13 键清单绑定已落地（原「人工同集核对」局限关闭，2026-11-21 修复轮）**：13 键清单已由共享头文件 `tests/ai/neural_network/v3/t10_parity_keys.h` 绑定：对拍侧 `kExpected` 与探针侧 `kKeys` 同源（均取 `probe_key_set()` / `probe_key_vector()`），运行期打印 `[KEYS] bind=header kExpected=13 probe_key_set=13 dup=0 missing=0 extra=0 => SAME` 与 `[KEYS] bind=registry registry_operator_keys=13 kExpected=13 missing=0 extra=0 => SAME`，任一不符即硬失败；原先「两侧各写一份字面量、只靠人工同集核对」的口子已关闭。

### 12.7 本轮断言强度修复（2026-11-21）

1. **`skipped` 分区改用唯一写入口 + 纯集合代数判据 + 负向自检**：整键 SKIP 只经 `mark_key_skipped()` 写入（原先的 `g_skipped_keys` 是声明后无人写入的死变量，已改为唯一写入口），覆盖判据去掉硬编码 `12` / `1`，改为纯集合代数——`tested ∪ skipped ∪ na == probe_key_set`、三者两两互斥、`|tested| + |skipped| + |na| == |probe_key_set|`，任一不成立即 FAIL；另加负向自检证明判据不空转，实测 `[COV-SELFTEST] full-set(期望PASS)=PASS missing-one(期望FAIL)=FAIL-detected overlap(期望FAIL)=FAIL-detected skip-move(期望PASS)=PASS skipped-store(期望PUSH)=PUSH => PASS`（`skipped-store=PUSH` = 真实调用写入口后 `g_skipped_keys` 增长、随即复原；本用例当前无整键 SKIP 分支，`skipped=0` 是事实、不是变量失效）。
2. **13 键绑定已落地**（见 §12.6 第 7 条）：共享头文件 `tests/ai/neural_network/v3/t10_parity_keys.h` 为清单唯一真源，`[KEYS] bind=header` / `[KEYS] bind=registry` 两行运行期交叉核对 SAME，人工同集核对取消。
3. **dense 长期回归把确定性变成门**：`bit_same_as_first` 由「只打印」升级为**门**（必须 64/64 逐字节相同，不稳定即 FAIL）；前向由抽样改为**每轮核对**（门覆盖 64/64，worst `9.53674e-07` ≤ `1e-4`）；`increasing_steps` 降为**诊断项**（其判定作用已被 `drift_ok` 覆盖，冗余的 `mono_drift` 死判据已删除）。实测汇总：`[DENSE-BWD-SUM] 前向核对次数=64/64 worst_max_abs=9.53674e-07 判定(max_abs<=1e-4 且 64/64 全覆盖)=PASS`、`∇x 逐字节稳定性: bit_same_as_first=64/64 => STABLE`。

## 取证索引

| 工件 | 位置 |
|---|---|
| 覆盖门/执行矩阵 | tests/ai/neural_network/v3/test_op_parity_operators.cpp:441 |
| conv 块内核专项 | tests/ai/neural_network/v3/test_op_parity_operators.cpp:480 |
| dfl_anchor 折叠 | tests/ai/neural_network/v3/test_op_parity_operators.cpp:754 |
| inline_intraop 诊断档 | tests/ai/neural_network/v3/test_op_parity_operators.cpp:800 |
| 融合三档 | tests/ai/neural_network/v3/test_op_parity_fusion.cpp:254 / :332 / :376 |
| ONNX eps | tests/ai/neural_network/v3/test_op_parity_fusion.cpp:460 / :484 |
| office 端到端 | tests/ai/neural_network/v3/test_op_parity_fusion.cpp:624 |
| bind_weights 融合（fusion_of 溯源分支） | src/AI/neural_network/v3/compile/weight_layout.cpp:132 / :167 |
| 测试入口（CMake） | tests/ai/neural_network/CMakeLists.txt:2758 / :2782 |
