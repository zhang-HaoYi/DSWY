# lingshu-resource-gate-bugfix

> 状态：已定稿，待实施（每任务 = 一子代理 + 质量门）
> 定稿时间：2026-12-10T12:54:28.476Z
> 会话：s-fe2b6dee03（session-06a99c8a-6f7a-4d18-9bab-e5abff527a6b）
> 路线裁定：A 段串行：T1（探测加固，产出 probe_failed 接口）→ T2（需求与判定口径，消费该接口）→ T3 最终质量轮。两任务共享 resource_gate.cpp 判定链与 ResourceSnapshot 结构（接口依赖+同文件），不可并发；T3 在 A 段全部完成后统一进行。

---

## 0. 目标与范围

灵枢专项二 bug 返工（原方案完结，另立方案）：修复资源闸门「内存不足：可用 5230 MiB，需求 139370 MiB」类荒谬拒绝。双侧全修——需求侧：ctx 与实际下发的 --ctx-size 同源（消除 gguf 广告上限导致的 32~64 倍 KV 高估）、目录选 gguf 排除 mmproj；判定侧：改为「权重本体+最小驻留硬判、KV 等动态估算项超出只告警、总需求超物理内存+页面文件提交上限才拒」的分级口径；探测侧：查清本机 GPU nvidia-smi+CIM 两腿全空根因、修 shell 非零退出码静默成功、按用户授权先在 temp 写 hwinfo 探针测试证明可靠后改 vcpkg.json 引入替换现有 shell 探测、探测失败（probe_error 退 3）与真无 GPU（CPU 回退）语义分开。验收：单测回归+新口径钉住 + 本机两模型 --run 端到端过闸门 + hwinfo 读数对照留档。

## 1. 硬约束（全程遵守）

| 约束 | 含义 | 落地检查 |
|------|------|----------|
| **C1 需求数字回归合理量级：不得再出现 87488/139370 MiB 量级的估算** |  | 本机 gemma-4-E2B 与 Qwen3-4B --run 报出需求 ≤ 1.25×(权重+实际ctx的KV)+最小脚注；单测断言 predict 的 ctx 取实际下发值时 KV 估算量级正确 |
| **C2 ctx 同源：闸门估算 ctx 必须与 build_server_extra_args 实际下发的 --ctx-size 同值同源，v1 路径（当前空 params，v1_runtime.cpp:107）须显式传 context_length；不得再走 effective_context_tokens 的「4096=哨兵回落 gguf 上限」估算路径（runtime_params.h:90-95），history 预算的 T10b 既有裁定不动** |  | 单测：params 显式 context_length=4096 时闸门估算 ctx=4096 而非 gguf 上限；v1 启动计划含 --ctx-size 4096；grep 确认 predict_requirement 的 ctx 取值不经哨兵回落 |
| **C3 动态需求是估计不是硬基线：权重本体+最小驻留放不下才硬拒；KV 等动态估算项超出可用只告警放行** |  | 单测两分支：注入可用 < 权重驻留 → rejected 含「内存不足」；注入可用 < 权重+KV 但权重放得下 → allowed=true 且 detail/reason 含告警字样 |
| **C4 离谱必拒：总需求（权重+KV+余量）超过物理内存+页面文件提交上限、或权重本体放不下 → 仍拒绝加载** |  | 单测注入极小可用快照 → rejected 退 1；提交上限取值有实现与断言 |
| **C5 探测失败≠真无 GPU：拿到失败信号 → probe_error（退 3，fail-closed 明确报探测失败）；确认无 GPU 才走 CPU 回退并入 RAM（degraded）** |  | 单测两分支分别断言 status 与退出码；ResourceSnapshot 携带失败来源字段 |
| **C6 shell 探测不得静默成功：非零退出码/空输出必须上抛为失败** |  | 单测或探针测试钉住非零退出码路径返回错误而非「执行成功」 |
| **C7 hwinfo 先证明后替换：先在 temp 新增 hwinfo 内存/GPU 探针测试，读数与 GlobalMemoryStatusEx、nvidia-smi 对照一致并留档，之后才改 vcpkg.json 引入接入正式探测链；hwinfo 不可用则降级为只修 C6+失败信号并记录放弃理由** |  | temp 探针测试文件与其对照输出存在于检查点记录；vcpkg.json 变更出现在其后的实现轮；若放弃 hwinfo，检查点写明理由 |
| **C8 STANDARDS 与手册同轮：注释禁 ** / 反引号 / 围栏 / emoji；命名按 §1；测试用 debug::test 放 tests/<主分支>/；手册页与代码同轮变更；examples 聚合构建通过** |  | 提交前自查清单逐项过；质量轮核对手册 diff 与代码 diff 同轮；构建输出 |
| **C9 既有闸门测试回归绿：变更行为的测试按新口径改写，改写理由写进检查点** |  | test_lingshu_resource_gate、test_lingshu_memory_budget 及 runtime/device 相关测试全绿；改写项在检查点列明 |
| **C10 不动既有所有权与机制裁定：--run 前端不走闸门（T6）、T4 KV 预算硬拒机制、外部协调器协议、25% reserve 系数、hidden 开方启发式均维持** |  | diff 不触及上述裁定的语义；质量轮核对 |

## 2. 目标与验收基线

| 指标 | 现状 | 目标 |
|------|------|------|
| gemma-4-E2B --run 闸门结果 | 拒绝：内存不足 可用 5262 MiB 需求 87488 MiB | 过闸门进入对话（需求回归 ~5 GiB 量级） |
| Qwen3-4B --run 闸门结果 | 拒绝：内存不足 可用 5230 MiB 需求 139370 MiB | 过闸门进入对话（需求回归 ~3 GiB 量级） |
| GPU 探测（本机 RTX 5060 8151 MiB） | nvidia-smi+CIM 两腿全空 → have_gpu=false，权重+KV 并入 RAM（日志 log_2026-12-10.txt 证据） | query_gpu_usage 返回独显容量且 probe_failed=false；探测失败场景显式失败信号 |
| shell 探测退出码处理 | shell.cpp:53 只判 _pclose==-1，非零退出码报「执行成功」 | 非零退出码/空输出上抛失败 |
| 判定口径 | need_ram > ram_available 零容忍硬比较，动态估算当硬基线 | 权重硬判+动态告警+提交上限离谱线三级（C3/C4） |
| 探测失败语义 | 拿不到 GPU 数据一律并入 RAM 判（与真无 GPU 不分） | 失败→probe_error 退 3；真无 GPU→CPU 回退 degraded（C5） |
| hwinfo 探针 | 不在 vcpkg 清单内，未引入 | temp 测试证明可靠并对照留档后引入接入（或按 C7 降级留档） |

## 3. 明确不做

- 不改 hidden=√(weights/…) 开方启发式与 25% reserve 系数（ctx 对齐后量级已回归，精度问题非本次 bug）
- 不改 effective_context_tokens 的 4096=哨兵规则本身及其 history 预算用途（T10b 既有用户裁定）
- 不改 T4 KV 预算硬拒机制、外部协调器 acquire/release 协议与 fail-closed 清单
- 不改 --run 前端所有权裁定（T6：前端不走闸门）
- 不调整 nvidia-smi 不含量核显的容量口径（本次只要求独显被正确探到；核显计入属后续议题）
- 不引入页面文件扩容、主动腾挪等运行时策略，提交上限只作为拒绝线
- 不支持 gguf 以外的模型格式
- 不处理 llama-server 缺 ggml/llama DLL 的真机运行问题（沿用桩口径）

## 5. 风险

- hwinfo 库在受限 vcpkg 清单下可能引入失败或平台能力不足（无 GPU 信息/仅 Linux）——按 C7 降级路径处置，不影响 C6/失败信号修复
- GPU 两腿全空的根因可能在沙箱/权限环境复现不出来（调研时 CIM 实测拒绝访问）——T1 需在本机真实运行环境取证
- 提交上限取值（物理内存+页面文件）在大页面文件机器上偏宽松——已由权重硬判兜底
- v1 显式传 context_length 后 --ctx-size 语义变化可能牵动 T4 钳制测试（test_lingshu_memory_budget）——需同步核对
- 用户并行编辑风险：基线 git status/哈希在方案定稿后立即补拍，区分本次变更与外部变更

---

## 6. 分阶段任务（每任务 = 一子代理 + 质量门）

### T1 · probe-hwinfo-hardening

**路线：** 路线 1
**改动意图：** 探测链路加固（先行，为 T2 提供 probe_failed 信号接口）：① 复现并查清本机 GPU 探测两腿全空根因（日志只记命令不记输出，直接执行探测命令取证）；② shell.cpp 非零退出码/空输出上抛失败，消灭「执行成功」假象；③ gpu_usage 结构暴露 probe_failed/失败原因信号；④ 按用户授权先在 temp 写 hwinfo 内存+GPU 探针测试，与 GlobalMemoryStatusEx、nvidia-smi 读数对照证明可靠后改 vcpkg.json 引入，hwinfo 接入正式探测链（shell 作回退或替换，按证明结果定）；hwinfo 不可用则降级只修②③并按 C7 留档理由。本任务不改 resource_gate.cpp。
**涉及范围：** src/runtime/device/gpu_discovery.cpp、include/runtime/device/gpu_discovery.hpp、src/runtime/device/memory_info.cpp（对照面）、src/communication/core/shell.cpp、include/runtime/device/ 下新增 hwinfo 探针头（如引入）、vcpkg.json（如引入）、temp 下 hwinfo 探针测试、tests/runtime/device/ 相关测试、手册 docs/开发手册/runtime/05_api_device.md 与 multi_gpu.md

**质量门：**

- [ ] temp hwinfo 探针测试存在且读数与 GlobalMemoryStatusEx/nvidia-smi 对照一致，输出留档
- [ ] 本机实测 query_gpu_usage 返回 RTX 5060 容量（~8151 MiB）且 probe_failed=false；注入失败场景 probe_failed=true
- [ ] shell 单测：非零退出码路径返回错误，不再报执行成功
- [ ] runtime/device 相关既有测试回归绿；测试用 debug::test 编排
- [ ] vcpkg.json 变更（若引入）可配置通过
- [ ] 手册 05_api_device.md、multi_gpu.md 同轮同步
- [ ] 受影响聚合构建通过

### T2 · gate-demand-decision

**路线：** 路线 1
**改动意图：** 需求与判定口径修复（消费 T1 的 probe_failed 信号）：① ctx 同源——v1 路径显式传 context_length（下发 --ctx-size 4096），predict_requirement 取值与 build_server_extra_args 实际下发同一口径，不经 4096 哨兵回落 gguf 上限（history 的 T10b 裁定不动）；② 目录选 gguf 复用 find_weight_gguf 排除 mmproj（resource_gate.cpp:245-251 当前取第一个 gguf）；③ evaluate 三级判定——权重+最小驻留硬判（C3）、KV 动态项超出只告警、总需求超物理内存+页面文件提交上限才拒（C4）；④ 消费 probe_failed → probe_error 退 3，与真无 GPU 的 CPU 回退 degraded 分开（C5）；⑤ 拒绝/告警文案带口径说明（当前只报数字无从判断 RAM 还是合并口径）。
**涉及范围：** examples/灵枢/src/resource/resource_gate.h、resource_gate.cpp、examples/灵枢/src/v1/v1_runtime.cpp、examples/灵枢/src/commands/run_plan.cpp（ctx 取值口径所需最小改动）、tests/ling_shu/test_lingshu_resource_gate.cpp、test_lingshu_memory_budget.cpp（如需）、手册 docs/开发手册/examples/灵枢/（v1_api.md、config.md、external_memory.md、resource gate 相关页）

**质量门：**

- [ ] 本机实测：gemma-4-E2B 与 Qwen3-4B --run 均过闸门进入对话，不再报 87488/139370 量级拒绝（端到端）
- [ ] 单测钉住：显式 ctx=4096 估算不回落 gguf 上限（C2）；权重放不下拒、权重放得下 KV 超出仅告警（C3）；极小可用+超提交上限拒（C4）；probe_failed→probe_error 退 3、真无 GPU→CPU 回退（C5）
- [ ] 既有闸门测试回归绿；按新口径改写的断言逐条在检查点列明理由（C9）
- [ ] 手册 v1_api.md/config.md/external_memory.md 同轮同步判定口径与文案
- [ ] examples 聚合构建通过；STANDARDS 提交前自查清单逐项过

### T3 · final-quality-round

**路线：** 路线 1
**改动意图：** 最终质量轮（A 段收口，覆盖 T1+T2）：只读验收——全量构建（examples 聚合 + test_<主分支> 聚合）、全部灵枢与 runtime/device 测试独立复跑、本机两模型 --run 端到端复验、hwinfo 对照留档核验、手册与代码同轮一致性审查、STANDARDS §7 自查清单逐项核对、C1-C10 逐条落地检查复核。
**涉及范围：** 全量构建与测试、本机端到端、temp hwinfo 对照留档、全部手册页、STANDARDS 自查

**质量门：**

- [ ] C1-C10 每条落地检查均有独立证据（复跑而非采信实现轮自述）
- [ ] 全量构建与全部相关测试绿
- [ ] 两模型端到端过闸门复验通过
- [ ] 手册 diff 与代码 diff 同轮且一致
- [ ] STANDARDS §7 自查全过

路线定义与串行规则见 `~/.dsh/skills/longtask-workflow/references/routes.md`。

---

## 7. 偏差台账

（父会话直接改、跳过派发或偏离 skill 的地方逐条记录：`longrun {action:"note"}` 追加到这里）

## 8. 检查点索引

（`longrun {action:"checkpoint"}` 追加：`<任务>-<轮次> → 路径`）
- [s-fe2b6dee03] T1-probe-hwinfo-hardening-质量轮 → C:\Users\QQ302\AppData\Local\Temp\dsh-checkpoints\s-fe2b6dee03\T1-probe-hwinfo-hardening-质量轮.md
- [s-fe2b6dee03] T1 质量轮结论：通过（4 个问题）
- [s-fe2b6dee03] 固化全部任务 → E:\文档\work_space\C++\My_lib\docs\compose\checkpoints\s-fe2b6dee03（本次 3 个文件，载体共 3 个）
