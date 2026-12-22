# runtime-device-hwinfo-enhance

> 状态：已定稿，待实施（每任务 = 一子代理 + 质量门）
> 定稿时间：2026-12-21T14:33:44.410Z
> 会话：s-1a903b0d00（session-5330d540-fe93-4e64-b248-bdc3070fd94b）
> 路线裁定：B 段先跑 T0（债务收尾，独立闭环）→ A 段串行 T1→T2→T3→T4→T5（共享 runtime/device 模块，默认串行，不并发）→ A 段最终质量轮全量覆盖（含对照实测表、真实上下文取证、聚合构建、C1-C9 逐条落地检查）

---

## 0. 目标与范围

device 端显存/显卡探测从「comm 桥接 + nvidia-smi 启发式定位 + CIM 回退」演进为混合架构：hwinfo（lfreist-hwinfo，仅取已证实可信字段，路径2项目侧规避、不维护 overlay port）接管静态清单（CPU 补充字段/内存条/主板/磁盘/网络/OS/电池[标注不准]/GPU 名厂商驱动），显存总量与多卡枚举改由项目自研 DXGI GpuProbe 后端（进程内，覆盖 AMD/Intel/NVIDIA，滤虚拟适配器，根治 32 位 AdapterRAM 截断与子进程被拦截两个历史故障源），nvidia-smi 腿仅保留利用率/已用显存并在存在 NVIDIA 卡时条件化执行（启发式 DriverStore 递归搜索从主路径移除），同时填充 os_version/base_freq_ghz/ARM brand 等从不赋值的空位字段、填 gpu_backend/kind，新增环境拦截的 additive 诊断（probe_failed 语义严格不变），并收尾 12-10 前置债务（必红用例改写、CHANGELOG 补条目、灵枢手册同步）。验收：对照实测表（逐字段对权威值，>4GiB 卡不得出现 4095/4608 截断值）+ 真实上下文探测取证 + STANDARDS §4 测试全绿 + test_runtime 与 examples 聚合构建通过。Windows 为主，Linux 不破坏。

## 1. 硬约束（全程遵守）

| 约束 | 含义 | 落地检查 |
|------|------|----------|
| **C1 严格保持现有对外接口与 probe_failed 语义** | gpu_usage/query_gpu_usage/GpuProbe 签名与判定规则不变，灵枢与 ai_cli 调用方零改动；仅允许 additive 字段/新后端 | include/runtime/device 现有公开签名 diff 为空（新增除外）；examples/灵枢/src 与 examples/ai_cli/src 源文件无 diff；既有 probe_failed 四类判定测试口径不改 |
| **C2 路径2 项目侧规避：hwinfo 只取可信字段，不维护 overlay port** | 不建 overlay-ports、不打补丁改 hwinfo 源码；坏字段（WMI AdapterRAM 显存、available 口径、OS version/kernel 错位、电池桩值语义）一律不进权威取数口 | 仓库无 overlay-ports/补丁文件；vcpkg.json 仅新增依赖声明；对照表中显存总量不来自 WMI |
| **C3 显存总量与多卡枚举来自 DXGI（进程内），利用率/已用显存保留 nvidia-smi 腿** | CIM Win32_VideoController 腿删除（其数据 32 位截断+核显相加，只在主腿失效时暴露） | 对照实测表显存总量与 DXGI/任务管理器一致，>4GiB 卡不出现 4095/4608；gpu_discovery.cpp 无 AdapterRAM 查询残留 |
| **C4 不接入 rhi LUID 水位链** | query_gpu_usage 与 rhi 监视器共存不替换，避免复现 2026-11-01 绑错适配器事故 | rhi/directx12/dx12_vram_monitor 等 rhi 文件无 diff；05_api_device.md 与 multi_gpu.md 职责边界声明保留 |
| **C5 STANDARDS.md 全款遵守** | 命名/头源分离/注释禁令（无 **、反引号、围栏、emoji）/测试 test_ 命名+debug::test+CTest/手册同轮同步/§7 自查清单 | 新文件路径 include|src|tests 三侧同构；新测试注册 tests/runtime/CMakeLists；手册页与代码同轮 diff |
| **C6 验收含真实上下文取证，针对性覆盖「测试绿≠实际可用」历史剧本** | 除注入桩单测外，必须有真机对照实测表与真实/受限上下文下的探测取证（退出码与输出预览） | 方案验收产出对照表文件；质量轮独立复跑取证，不复用实现轮证据 |
| **C7 Windows 为主，Linux 不破坏** | hwinfo/DXGI 仅 Windows 接入（find_package 条件化）；非 Windows 保持 valid=false/降级口径，不新增 hwinfo 依赖 | build-linux 配置不因本任务失败；非 Windows 分支编译通过；既有非 Windows 测试口径不变 |
| **C8 改动范围隔离（用户并行编辑中）** | 不碰 src/communication（shell/ProcessPipe 及 uv/python 管道相关库文件）、不碰用户并行修改的 AI/rhi/debug 文件；开工重新快照 git 基线 | 最终 diff 仅含 runtime/device、tests/runtime、tests/ling_shu、docs、CHANGELOG、vcpkg.json 及明列文件；src/communication 与 AI/rhi 无 diff |
| **C9 T0 前置债务收尾纳入本方案** | 改写与现码冲突的必红用例、CHANGELOG 补 2026-12-10 条目、灵枢手册同步 probe_error/三级判定；上一轮 T2/T3 的质量覆盖并入本任务质量门 | test_lingshu_memory_budget 按现码口径改写后绿；CHANGELOG 含 12-10 条目；灵枢手册 grep 命中 probe_error/三级判定 |

## 2. 目标与验收基线

| 指标 | 现状 | 目标 |
|------|------|------|
| GPU 静态清单取数路径 | nvidia-smi 启发式定位（候选路径→PATH 扫描→DriverStore 递归）+ CIM 回退，comm 桥接子进程 | DXGI 进程内枚举为主 + hwinfo 可信字段补充，DriverStore 递归从主路径移除，CIM 腿删除 |
| AMD/Intel GPU 支持 | 无专用后端；gpu_backend/kind 探测端从不填；非 NVIDIA 仅 CIM（截断） | DXGI 后端枚举三厂商，滤虚拟/核显适配器，填 vendor/kind/backend |
| 显存总量正确性 | nvidia-smi 正常时 8151 MiB 正确；主腿失效时 CIM 4608/截断 4095（历史事故值） | DXGI 真值，对照表逐卡一致，任何场景不出现 4095/4608 截断值 |
| 空位字段 | os_version、base_freq_ghz 全仓从不赋值；ARM 不填 brand | 三者填充且有测试断言 |
| 静态清单能力 | device_info 仅 CPU/OS 名/GPU/内存快照 | 新增磁盘/网络/主板/电池（电池数据标注不准确）additive 纳入 |
| 静默旁路诊断 | 「未定位 nvidia-smi + CIM 0 行 → probe_failed=false」无任何疑似环境拦截提示 | additive 诊断字段/告警日志暴露疑似环境拦截，probe_failed 判定不变 |
| 12-10 前置债务 | test_lingshu_memory_budget 与现码冲突（应红）、CHANGELOG 缺 12-10 条目、灵枢手册未同步 | 用例改写后绿、CHANGELOG 补条目、手册同步 |
| 验收 | 上次 hwinfo 对照不通过被降级，三处不一致未解决 | 对照实测表通过 + 真实上下文取证 + test_runtime/examples 聚合构建全绿 |

## 3. 明确不做

- 温度/风扇/BIOS 数据源（用户裁定不纳入）
- AMD/Intel GPU 的利用率/已用显存（用户裁定不纳入；利用率仍仅 NVIDIA nvidia-smi）
- overlay port 补丁维护 hwinfo 源码（路径2裁定）
- 替换 rhi LUID 显存水位监视链（共存不替换）
- 任何既有接口语义变更（严格保持裁定；仅 additive）
- Linux 侧 hwinfo 接入与 Linux 能力增强
- 修改 src/communication 的 shell/ProcessPipe 及 uv/python 管道相关库文件
- 以独立形式补做上一轮 T2 质量轮/T3 最终质量轮（质量覆盖并入本任务质量门，不另立轮次）

## 4. 关键决策

- 用户裁定（目标架构）原话：「混合，但注意，显存总量与现有的显卡探测存在测试正常但实际使用存在问题的现状，作为bug多次修复未果，需要注意」
- 用户裁定（fixpath）：路径2 项目侧规避——hwinfo 只取可信字段，显存自研 DXGI GpuProbe，零 port fork
- 用户裁定（债务）：12-10 前置债务纳入本方案作为 T0
- 用户裁定（旁路）：新增诊断不改 probe_failed 语义（additive）
- 用户裁定（电池）原话：「先纳入吧，标注不准确。」
- 用户裁定：增强范围=AMD/Intel GPU 探测+既有空位字段填充+新增静态清单能力；兼容=严格保持；验收=对照实测表；平台=Windows 为主 Linux 不破坏
- 信息域 D 结论：同一失败族三次修复未闭环，验收必须含真实上下文取证；hwinfo 与 CIM 同读 WMI AdapterRAM，显存真值只能来自 DXGI/nvidia-smi

## 5. 风险

- hwinfo WMI 层 COM 初始化在宿主进程可能抛异常（RPC_E_TOO_LATE/CHANGED_MODE），封装层必须捕获降级，禁止让 device 查询崩溃
- 「测试绿≠实际可用」历史剧本可能重演：单测桩全绿而真机坏——由 C6 对照表+真实上下文取证强制对冲
- 本会话执行环境损坏：常规沙箱启动器因临时目录缺失无法启动进程，全程需 danger-full-access 提权；方案落盘后尝试修复，修复失败则请用户建目录或重启会话
- 用户在同工作区并行编辑（AI/rhi/debug 大量改动）：开工必须重新快照基线，diff 范围按 C8 严控
- 32 位进程 WOW64 重定向曾致 System32 nvidia-smi 不可见（历史根因之一）：nvidia-smi 条件化腿需保留该场景容错
- hwinfo CPU 缓存字段单位存疑（KB 当 Bytes）、利用率接口相差 100 倍：这些字段同样列入不可信清单不采用

---

## 6. 分阶段任务（每任务 = 一子代理 + 质量门）

### T0 · pre-debt-cleanup

**路线：** 路线 2
**改动意图：** 收尾 12-10 前置债务：① 按现码口径（explicit_context_tokens 路径）改写 tests/ling_shu/test_lingshu_memory_budget.cpp:279-310 必红用例；② CHANGELOG 补 2026-12-10 资源闸门 bugfix 条目（症状/根因/修复/验证/挂账）；③ 灵枢开发手册同步 probe_error、三级判定、提交上限（当前 grep 零命中）。让本方案验收基线干净。
**涉及范围：** tests/ling_shu/test_lingshu_memory_budget.cpp、CHANGELOG.md、docs/开发手册/examples/灵枢/**

**质量门：**

- [ ] test_lingshu_memory_budget 按现码口径改写后 ctest 绿
- [ ] CHANGELOG 含 2026-12-10 条目且符合 STANDARDS §9 职责（症状/根因/修复/验证/挂账齐全）
- [ ] 灵枢手册 grep 可命中 probe_error 与三级判定说明
- [ ] 不触碰 runtime/device 与 src/communication

### T1 · hwinfo-trusted-fields

**路线：** 路线 1
**改动意图：** hwinfo 依赖接入与可信字段封装：vcpkg.json 声明 lfreist-hwinfo，根 CMake 条件 find_package（仅 Windows，Linux 不破坏），在 runtime/device 下新增封装层（头源同构），只暴露已证实可信字段清单：CPU modelName/vendor/核数/时钟（缓存与利用率字段因单位存疑列入不可信不采用）、内存条 modules 与标称总量、主板、磁盘、网络、OS（version/kernel 错位按实义映射）、电池（桩值，字段带不准确标注）、GPU name/vendor/driverVersion（显存绝不取自此处）。所有 WMI 异常捕获降级，查询失败返回无效标记而非抛出。
**涉及范围：** vcpkg.json、CMakeLists.txt（根）、include/runtime/device/hwinfo_snapshot.hpp（名随实现定）、src/runtime/device/hwinfo_snapshot.cpp、tests/runtime/test_hwinfo_snapshot.cpp

**质量门：**

- [ ] Windows 下 find_package 成功并链接，Linux 配置不因缺包失败（C7）
- [ ] 封装层对 WMI 初始化异常捕获降级，单测注入失败路径不抛穿（C5 测试规范）
- [ ] 对照表中 hwinfo 可信字段逐项与权威值一致，电池字段标注不准确
- [ ] 不可信字段（显存/缓存/利用率）在封装层无暴露口

### T2 · dxgi-gpu-probe

**路线：** 路线 1
**改动意图：** DXGI GpuProbe 后端与 query_gpu_usage 编排改造（本方案核心）：① 新增进程内 DXGI 枚举后端（CreateDXGIFactory 枚举适配器，取 name/vendor/dedicated 显存，滤虚拟与软件适配器，填 gpu_backend/kind/vendor）；② query_gpu_usage 改为 DXGI 主腿（静态总量/卡数）+ nvidia-smi 条件化腿（仅当 DXGI 识别到 NVIDIA 卡时执行，保留利用率/已用显存，保留 32 位 WOW64 与超时容错），删除 CIM 腿与主路径上的 DriverStore 递归启发式；③ GpuProbeService 默认后端编排调整为 DXGI 优先，NvidiaSmiProbe 静态清单角色由 DXGI 取代（保留类与可注册性，测试同步）；④ 新增环境拦截 additive 诊断字段/告警（不改 probe_failed 判定）。字段与语义严格不变（C1）。
**涉及范围：** include/runtime/device/gpu_info.hpp、gpu_discovery.hpp、types.hpp（additive）、src/runtime/device/dxgi_gpu_probe.cpp（新）、gpu_discovery.cpp、gpu_info.cpp、tests/runtime/test_gpu_discovery.cpp、test_device_probe.cpp、新测试

**质量门：**

- [ ] 对照实测表：多卡逐卡显存与 DXGI/任务管理器一致，>4GiB 卡不出现 4095/4608（C3）
- [ ] AMD/Intel/NVIDIA 三厂商机上均能枚举并正确填 vendor/kind/backend，虚拟适配器被滤除
- [ ] gpu_discovery.cpp 无 AdapterRAM/CIM 查询残留；主路径无 DriverStore 递归
- [ ] probe_failed 四类既有判定测试口径不变且全绿（C1）；additive 诊断在受限上下文可暴露
- [ ] 真实上下文取证：真机运行探测并留存退出码与输出预览（C6）
- [ ] rhi 水位链文件无 diff（C4）

### T3 · fill-empty-fields

**路线：** 路线 1
**改动意图：** 既有空位字段填充：os_version（Windows 取真实 OS 版本/build，非编译宏）、base_freq_ghz（x86 CPUID leaf 0x16 优先，hwinfo 时钟字段兜底，ARM 不适用置 0）、ARM 分支填 brand、gpu_backend/kind 由 T2 后端供给。to_string 同步输出。
**涉及范围：** src/runtime/device/device.cpp、cpu_info.cpp、include/runtime/device/types.hpp（如需）、tests/runtime/test_device.cpp

**质量门：**

- [ ] os_version、base_freq_ghz 非恒 0/空，单测断言取值合理区间
- [ ] ARM brand 填充路径有测试（可用纯函数缝测试）
- [ ] 既有测试全绿，接口无破坏（C1）

### T4 · static-inventory

**路线：** 路线 1
**改动意图：** 新增静态清单能力纳入 device_info：磁盘（型号/容量/剩余）、网络（接口/MAC/IP）、主板（厂商/型号）、电池（hwinfo 桩值，字段与文档明确标注数据不准确——用户裁定原话「先纳入吧，标注不准确。」）。types.hpp 结构 additive 扩展，device_info::to_string 同步，非 Windows 侧 valid=false 口径保持。
**涉及范围：** include/runtime/device/types.hpp、device.hpp、src/runtime/device/device.cpp、hwinfo 封装层、tests/runtime/test_device.cpp、docs/开发手册/runtime/05_api_device.md

**质量门：**

- [ ] 新增字段为 additive，既有字段布局与语义不变（C1）
- [ ] Windows 真机取数合理（对照表含磁盘/网络/主板行），电池行标注不准确
- [ ] 非 Windows 返回 valid=false 且既有测试口径不变（C7）
- [ ] 手册同轮同步（C5）

### T5 · diag-and-docs

**路线：** 路线 1
**改动意图：** 环境拦截诊断完善与文档同步：additive 诊断字段/告警日志在「疑似环境拦截」（子进程被拒/输出被拦/DXGI 异常）时给出可辨识信号（含上下文信息：本机是否检出 NVIDIA 驱动等），probe_failed 判定不动；开发手册 runtime/05_api_device.md、README.md 能力矩阵、CHANGELOG 同轮更新；hwinfo 不可信字段清单与电池不准确标注写入手册易错点。
**涉及范围：** include/runtime/device/gpu_discovery.hpp（additive）、src/runtime/device/gpu_discovery.cpp、docs/开发手册/runtime/**、CHANGELOG.md

**质量门：**

- [ ] 受限上下文模拟下单测断言诊断触发（additive，不改语义）（C1）
- [ ] 手册能力矩阵含 DXGI/hwinfo 后端与新增清单，易错点含不可信字段清单（C5）
- [ ] CHANGELOG 条目按 §9 规范记录

路线定义与串行规则见 `~/.dsh/skills/longtask-workflow/references/routes.md`。

---

## 7. 偏差台账

（父会话直接改、跳过派发或偏离 skill 的地方逐条记录：`longrun {action:"note"}` 追加到这里）

- 收尾补录：T5 实现轮新增两行构建规则修复（cmake/InstallRules.cmake 的 MYLIB_ALL_TARGETS 增 mylib_runtime_hwinfo；根 CMakeLists.txt 对 lfreist-hwinfo::hwinfo 用 BUILD_INTERFACE 包装），位于 T5 原列范围外。该修复是 T4 将 mylib_runtime_device 的 DEPENDS 提升为 runtime_hwinfo 后 install(EXPORT) 必须通过的最小补齐，T5 只读质量轮裁定可保留、无运行期逻辑影响。
- 收尾补录：multi_gpu.md:40 仍写旧「nvidia-smi 主腿 + CIM 回退」架构描述；C4 要求 rhi 零 diff 且用户未单独授权同步，本谱系不动，作为已知挂账保留。

## 8. 检查点索引

（`longrun {action:"checkpoint"}` 追加：`<任务>-<轮次> → 路径`）
- [s-1a903b0d00] T-P0-research-summary-实现轮 → C:\Users\QQ302\AppData\Local\Temp\dsh-checkpoints\s-1a903b0d00\T-P0-research-summary-实现轮.md
- [s-1d487b8677] T-FINAL 质量轮结论：通过（3 个问题）
- [s-1d487b8677] T-FINAL-a-final-quality-质量轮 → C:\Users\QQ302\AppData\Local\Temp\dsh-checkpoints\s-1d487b8677\T-FINAL-a-final-quality-质量轮.md
