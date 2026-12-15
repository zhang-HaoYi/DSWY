# 接续提示词 · My_lib 推理 V1/V2 定锚 + ONNX 协议（T1–T3 已收口；T0a/T0b 源码在盘、未编译未提交；T4a 未开始）

> 生成时间：2026-11-02T18:5x（Asia/Shanghai）
> 交接原因：**工具调用权限问题待用户修复**——子代理会话权限在启动瞬间固化，导致上一轮无法编译/测试/提交。修复前请先读 §4，再按 §5 恢复工作。
> 上一个父会话的实测证据见 §1、§2、§4，均已用只读命令核对（不是自述）。

## 0. 身份与第一动作

你是接续会话的父代理，执行 longtask-workflow。工作区：`E:\文档\work_space\C++\My_lib`。

1. 用 `read` 依次读三份流程文件（否则 `longrun` 会被拦）：
   - `C:\Users\QQ302\.dsh\skills\longtask-workflow\SKILL.md`
   - `C:\Users\QQ302\.dsh\skills\longtask-workflow\references\routes.md`
   - `C:\Users\QQ302\.dsh\skills\longtask-workflow\references\checkpoints.md`
2. `longrun {"action":"adopt","file":"docs/compose/plans/2026-11-01-infer-v1v2-parallel-and-onnx-protocol.md"}`
   —— **不要重新 plan**，重复 plan 会生成第二份文件，方案与偏差台账、检查点索引就分叉了。
3. 读该方案全文。它已含：C1–C12 硬约束、基线对照表、任务分解（T0a/T0b/T1–T6）、明确不做、风险、偏差台账、修订记录 R1–R6，以及开头**"执行口径（用户裁定）"4 条**（测试分级 / T6 挂起 / C7 口径 / 提权口径）。
4. 读两份既有实现轮检查点（上一轮子代理写的，**不要覆盖**）：
   - `C:\Users\QQ302\AppData\Local\Temp\dsh-checkpoints\T0a-onnx-fallback-实现轮.md`（5749 B）
   - `C:\Users\QQ302\AppData\Local\Temp\dsh-checkpoints\T0b-asset-skip-实现轮.md`（8008 B）
   （`%TEMP%` 下 `dsh-checkpoints` 目录会被清理；若已丢失，以本提示词 §2/§5 的实测状态为准。）

## 1. 当前阶段（实测，非推测）

| 项 | 状态 |
|---|---|
| HEAD | `5cf9bedb docs(training): cqglw_taa_assigner 的 office 夹具口径对齐 -old 配对产物` |
| T1 | 已收口（`70174d23` + `d432617d`，质量门通过） |
| T2 前置 | 已收口（`80da40bf`，attribute_type 枚举对齐官方 onnx.proto） |
| T2 | 已收口（`5fd9bc26` + `681dfd3a`，标准图双形态导出） |
| T3 | 已收口（`814eb313` + `fddef520` + `951e84bb`，ultralytics 识别器） |
| 文档口径修复 | 已收口（`111909fd` + `5cf9bedb`，`yolov8n-office/` → `-old/` 配对产物 11 处，全仓残留命中 0） |
| **T0a**（官方 onnx 直读回退入库 + 修三隐患） | **源码在盘，未编译、未测试、未提交** |
| **T0b**（资产缺失统一 SKIP_RETURN_CODE + MYLIB_REQUIRE_ASSETS） | **源码在盘，未编译、未测试、未提交** |
| T4a | **未开始** |
| T4b / T5 | 未开始 |
| T6 | 用户裁定挂起（预存缺陷，不实现不验收） |
| 最终质量轮 | 未开始 |

串行段：**T0a → T0b →（T4a → T4b → T5）**，路线 1（全部共享最终质量轮，共享 `tests/ai/neural_network/CMakeLists.txt` 与 `build/`）。A 段一旦开始必须整段跑完。

## 2. 工作区实体状态（实测 `git status --porcelain`）

**T0a/T0b 的未提交改动（属于本任务，必须收尾成两笔提交）**：

```
 M examples/yolov8_demo/run_yolov8.cpp                              +152 -?  (T0a)
 M tests/ai/neural_network/CMakeLists.txt                            +9      (T0b)
 M tests/ai/neural_network/test_onnx_standard_export.cpp             +43/-?  (T0b)
 M tests/ai/neural_network/test_ultralytics_recognizer.cpp           +49/-?  (T0b)
 M tests/ai/neural_network/test_yolov8_config.cpp                    +32/-?  (T0b)
?? tests/ai/neural_network/asset_skip.h                             (T0b，新文件)
```
diffstat 合计：5 文件、233 插入 / 52 删除（+ 1 新文件）。`git diff` 有 LF→CRLF 警告，无碍。

**用户并行改动（红线，任何提交都不得扫入、任何子代理不得触碰）**：

```
 M include/rhi/buffer_pool.h
 M include/rhi/opengl/gl_buffer_pool.h
 M include/rhi/opengl/gl_context.h
 M include/rhi/opengl/gl_device.h
 M include/rhi/opengl/gl_multi_gpu.h
 M include/rhi/opengl/gl_vram_monitor.h
 M tests/rhi/CMakeLists.txt
 M docs/compose/plans/2026-10-27-t9-handoff-prompt.md
?? tests/rhi/test_gl_buffer_pool_overflow.cpp
?? docs/开发手册/rhi/                      （整目录未跟踪）
?? docs/compose/plans/{2026-10-27-cpu-bf16-accel,2026-10-27-cpu-bf16-handoff-prompt,
   2026-10-31-cqglw-taa-v2-rev-draft,2026-10-31-cqglw-taa-v2-rev-handoff-prompt}.md
```

**必须删除的垃圾文件（不得提交）**：`examples/dsh_probe_tool.txt`（6 B，上一轮子代理探测写权限时留下，`write` 工具创建；其 `pwsh` 是 DENY 删不掉，父会话或新子代理可删）。`build/dsh_probe_tool.txt`（6 B，build 已忽略，可删可留）。

**方案文件本身未入库**（`?? docs/compose/plans/2026-11-01-infer-v1v2-parallel-and-onnx-protocol.md`）——按惯例 `docs/compose/plans/**` 一律不提交。

**构建产物时间戳证明未构建**（2026-11-02 实测）：`run_yolov8.exe` 为 2026-10-25 / 11-01，`test_onnx_standard_export.exe` 11-01 19:18，`test_ultralytics_recognizer.exe` 11-01 19:17，`test_yolov8_config.exe` 11-01 19:18 / 10-22，`build/Testing/Temporary/LastTest.log` 停在 2026-11-01 19:26。**2026-11-02 全天没有任何构建或 ctest 成功过。**

## 3. 用户已拍板的关键裁决（不要推翻）

- **V1 = 现有串行推理，行为零变化**：三处强制同步（逐算子 `submit_and_wait`、逐次 `get_as_cpu` 读回、调用线程内解码）是 V1 锚定内容；允许重构文件结构，但输出与语义层不变。
- **rev 只经引擎初始化参数传入**：不进 `NetworkConfig`、不进配置文件、不做 CMake 宏，缺省 V1。
- **V2 = 单引擎 + 单套算子 + 单份只读权重**；帧间流水线拉开推进距离，每算子用守卫防中转缓存踩踏。不允许 3 个引擎实例、不允许复制权重。
- **3 帧在途**由外部 `AsyncParallelEngine` 承接（`max_inflight` 缺省 3、可配、保序交付、满队列丢最旧并计 `dropped`）。
- **解码留在调用线程**（移线程会破坏运动补偿时序）；本期不拆运动补偿接口。
- **单帧延迟抓手**：帧内 inter-op、算子内多线程（先接线 `gemm_mt` + `num_subtasks`，再新写 conv2d/pooling/concat 多线程内核）、每帧一次批提交、DetectHead 合并读回。
- **结果等价口径**：V2 与 V1 ≤1e-5 且检测框集合一致。
- **性能验收**：新增基准目标自动断言"3 帧在途吞吐 ≥2.5×V1 且单帧延迟不劣于 V1"，基准必须打印实际适配器与驱动版本。
- **ONNX**：双形态导出已落地；外部 ultralytics onnx 库内直读（不引 onnxruntime）；识别器在 `versioning/onnx/`，命名 `ultralytics_recognizer`；旧 onnx 兼容不做。
- **GL 本期不做并行**：请求 V2 时退化为 V1 串行并标注。
- **生产后端顺序**：DX12 主用 → GL（DX≤11 回退）→ CPU 兜底；性能主战场是 DX12。
- **测试分级（R5）**：实现轮与只读质量轮不跑全量 ctest/重型探针，只跑定向单元测试；全量 Release 构建 + 104 个 ctest 目标 + 用例计数只在最终质量轮做一次。
- **T6 挂起（R5）**：GL 侧问题定性为预存缺陷，T6 不实现、不验收、不进最终质量轮。
- **C7 口径修正**：不是"1007 用例全绿"，而是"与基线红名单比对、不得新增红"；红名单须经用户裁定（用户已定：**留到最终质量轮再定性**）。
- **真实 ultralytics onnx 不入库**（`tests/ai/demo/yolov8/res/models/models/yolov8n/yolov8n.onnx`，12.8 MB，未跟踪）：依赖它的用例在文件缺失时显式 skip 并打印原因，不得静默、不得硬红。
- **资产口径（最新）**：
  - `examples/yolov8_demo/res/models/yolov8n-office/` = 官方模型直出（只有 `yolov8n-office.onnx`，**无 config**，走 T3 识别器）；
  - `examples/yolov8_demo/res/models/yolov8n-office-old/` = 转换后库内排序的配对产物（`-old.onnx` + `-old_config.json`），是测试唯一配对对象。
- **每任务按基线增量 git 提交一次**，只暂存本任务显式路径（用户并行编辑，禁止整库 add）。
- **R6（2026-11-02，T4a 派发前）**：
  1. **GPU 时段**：当前环境 RTX 5060 独占，**允许跑与本任务对应的单元测试**，**不允许全量探针**。
  2. **适配器绑定**：确认现有约定（只钉 RTX 5060；`NvOptimusEnablement` 仅在 demo 可执行 TU、不进库；基准必打印适配器名 + 驱动版本；GPU 用例串行、结束即回收）。
  3. **基线红名单**：3 个红（`test_yolov8` #6 three_backend_compare、`test_yolov8_memory`、`test_yolov8_wgeo_monitor_probe`）留到最终质量轮再定性，现在不豁免也不修。
  4. **A 项入库**：`run_yolov8.cpp` 官方 onnx 直读回退**单列 commit 入库并修三隐患** → 方案已新增 **T0a**。
  5. **资产缺失 = 绿灯**：本期统一改用 CTest `SKIP_RETURN_CODE`（另加 `MYLIB_REQUIRE_ASSETS` 严格模式）→ 方案已新增 **T0b**。
  6. **提权口径（覆盖 C10 的"提权重试"）**：审批策略 `never`、文件策略 `danger-full-access`，**任何命令不得再设 `sandbox_permissions`**。详见 §4。

## 4. ⚠️ 工具/权限现状（本次交接的直接原因，修复前勿盲目开工）

### 4.1 已确认的机制事实

1. **审批策略改为 `never`**：任何需要审批的操作**被自动拒绝**。因此**禁止再给命令设置 `sandbox_permissions`**（`workspace-write` 会被接受但 OS 仍拒，`danger-full-access` 每次被自动拒绝，不带参数又被 `[BUILD-EXEC-GUARD]` 拦截）。
2. **文件策略 = `danger-full-access`**，但**子代理的权限在启动瞬间固化，会话中途改策略不回溯**。上一轮子代理（`6947298a`）因此卡死：
   - 其 `pwsh` 恒为 `Mandatory Label\Low Mandatory Level`；
   - `build/`、`.git/`、`tests/`、`examples/` 对它全部 `Permission denied`（只有仓库根与 `%TEMP%` 可写）；
   - 实测错误：`CMake Error: Cannot open file for write: .../build/CMakeCache.txt.tmpd5bbf` / `System Error: Permission denied`；`git add` → `fatal: Unable to create '.../.git/index.lock': Permission denied`；`ctest` → `Cannot create log file: LastTest.log`。
3. **父会话的 `pwsh` 受 longrun 写预算闸门约束**：连续第 3 次写操作前必须先 `longrun {"action":"note"}`，而 `note` 需要审批弹窗——在 `never` 策略下会**失败**。因此**父会话不能自己承担构建/测试/提交**，只能：只读工具（`read`/`grep`/`glob`）核实 + 派子代理干活。
4. **第二个子代理（`4f942675`）在新策略下启动，但被用户中途停止**，未留回报：无提交、无构建产物、无 `-done` 检查点（§2 的时间戳为证）。所以"新策略下新派子代理是否真的可写"**至今没有证据**。

### 4.2 修复后必须先做的三件事（新会话第一轮就该做）

1. **权限自检**：派出的第一个子代理，第 0 步必须实测并回报：
   ```
   whoami /groups | Select-String -Pattern "Mandatory Label"
   Set-Content -Path "build\_probe.txt" -Value x -ErrorAction Stop; Remove-Item "build\_probe.txt" -Force
   New-Item -Path ".git\index.lock" -ItemType File | Out-Null; Remove-Item ".git\index.lock" -Force
   ```
   任一项 `Permission denied` → **立即停手回报**，不要绕（不改 ACL、不 `icacls /setintegritylevel`、不取得所有权、不换构建目录、不关安全策略——见 `~/.dsh/AGENTS.md`）。
2. 若子代理仍不可写：这是一条**需要用户处理**的环境/策略问题（如把 build 等目录的完整性级别修回、或以更高权限启动子代理），按 AGENTS.md 向用户说明被拒程序、目录、错误原文并请求处理。
3. 每个子代理提示词都要写明：**不设 `sandbox_permissions`；被拒只记录原文不绕行；子代理深度恒为 1（禁止再派 subagent）**。

## 5. 立刻要做的收尾（T0a / T0b 未完成部分）

上一轮**只完成源码改动**，以下全部未做（方案 §6 的 T0a/T0b 质量门即验收依据）：

### T0a（`examples/yolov8_demo/run_yolov8.cpp`）

已落盘实现（已只读核对行号，可信）：
- `TempFusedOnnx` RAII 类 :244；析构 `cleanup()` :247；拷贝构造/赋值 `= delete` :249-250；
- `std::filesystem::temp_directory_path(tmp_ec)` :256，检查 ec 与 `create_directories` 失败 → `LOG_ERROR` + 走既有失败出口；
- 唯一化临时子目录 `%TEMP%\mylib_yolov8_fused_<pid>_<stamp>_<原子计数>\<model>_mylib_fused.onnx`，tag 拼接 :262；
- 使用点 :519；写出成功才置 `have_config`；析构删文件 + 删空目录，失败只 `LOG_WARN`；
- 未改"有 `_config.json`"、"`mylib_config` 重建"、"`engine->load` 与日志"既有路径；未动 `NvOptimusEnablement`；无新依赖。

待验证：
1. Release 构建 demo 目标（目标名以 `examples/yolov8_demo/CMakeLists.txt` 为准）。
2. 两次运行：`yolov8n-office/`（无 config → 识别器回退 + 临时融合图）与 `yolov8n-office-old/`（有 config）。各跑 **1 次**、单次超时 5 分钟。
3. 日志关键词核对：`T3 识别成功 …`、`库内融合形态已写出 <唯一子目录>`、`模型加载成功`。
4. 退出后 `%TEMP%\mylib_yolov8_fused_*` **必须消失**（文件与子目录都不残留）。
5. GPU 纪律：RTX 5060 独占，允许示例单跑，**禁止全量探针/全量 ctest/GPU 三后端对拍**；出现驱动级异常立即停。

### T0b（`asset_skip.h` + 三个测试 + CMakeLists）

已落盘实现（已只读核对，可信）：
- 新文件 `tests/ai/neural_network/asset_skip.h`：`inline constexpr int k_skip_return_code = 77`（:32）、`k_strict_fail_return_code = 1`、`strict_mode()` 读 `MYLIB_REQUIRE_ASSETS`（:38）、宽字符 exists、`missing_assets()`、`missing_assets_exit_code()`（:78 打印 `[REQUIRE-ASSETS] …`，:83 返回 77）。
- 三个测试 `main` 出口优先级：**先看 `run_all_tests()` 真失败（真失败永不被跳过码掩盖），再按资产缺失排 77/1**。`test_yolov8_config` 的 office 用例**仅在 config 不存在时** `[SKIP]` 后 return；"文件在但解析失败"仍走真失败。
- `tests/ai/neural_network/CMakeLists.txt`：仅三处 `set_tests_properties(... SKIP_RETURN_CODE 77)` —— :580 `test_onnx_standard_export`、:607 `test_ultralytics_recognizer`、:674 `test_yolov8_config`（后者位于 :648 的 `if(nlohmann_json_FOUND)` 内，正确）；其余 100+ 目标零改动（本目录是逐个 `add_test`，无公共注册宏）。

待验证：
1. Release 构建三个目标。
2. 精确锚定 ctest（**禁止宽过滤器**）：
   ```
   ctest --test-dir build -C Release -R "^(test_onnx_standard_export|test_ultralytics_recognizer|test_yolov8_config)$" --output-on-failure
   ```
3. **在位**：三目标全绿；`DEBUG_EXPECT` 计数与改动前基线对比只增不减。
   **改动前基线（ASCII CWD 实测）**：`test_onnx_standard_export` 7/7、`DEBUG_EXPECT=167`；`test_ultralytics_recognizer` 5/5、`DEBUG_EXPECT=83`；`test_yolov8_config` 12/12、`DEBUG_EXPECT=130`。
4. **缺失**：默认 → ctest 记 **Skipped**（不是 Passed）；`MYLIB_REQUIRE_ASSETS=1` → **Failed**。制造缺失用"临时改名 → 跑 → 立刻改回"（改名前 `Get-FileHash`、改回后复核哈希一致；**禁止删除或提交资产**）。
5. **已知环境现象（本轮之前就有，只记录不修）**：以 `build/tests/Release/neural_network`（路径含中文"文档"）为 CWD 时，`test_onnx_standard_export` 有约 2 个用例因写临时文件失败而红；ASCII CWD 下全绿。最终质量轮比对红名单时必须先扣掉这一类。

### 收尾动作

1. 删除 `examples/dsh_probe_tool.txt`（垃圾文件，勿提交）。
2. **两笔独立提交，只暂存显式路径**：
   ```
   # T0a
   git add -- examples/yolov8_demo/run_yolov8.cpp
   git commit -m "fix(yolov8-demo): 官方 onnx 直读回退入库并修临时文件三隐患"
   # T0b
   git add -- tests/ai/neural_network/CMakeLists.txt tests/ai/neural_network/asset_skip.h \
              tests/ai/neural_network/test_onnx_standard_export.cpp \
              tests/ai/neural_network/test_ultralytics_recognizer.cpp \
              tests/ai/neural_network/test_yolov8_config.cpp
   git commit -m "test(infra): 资产缺失统一 SKIP_RETURN_CODE 并加 MYLIB_REQUIRE_ASSETS 严格模式"
   ```
   提交前 `git status --porcelain` 核对暂存集合，提交后 `git show --stat --oneline HEAD` 复核；提交后 `git status --porcelain` 必须仍能看到 §2 的全部用户并行改动。
3. 写两份检查点（**用 `-done` 名字，不要覆盖已有的 `-实现轮`**）：`T0a/onnx-fallback-done/实现轮`、`T0b/asset-skip-done/实现轮`，路径以 `longrun` 返回值为准。
4. 然后才进入 T4a（`infer-v2-core`）。

## 6. 已实测确认的事实（可直接引用，省重复调研）

### 推理链路

- `predict(inference_engine.cpp:516)` → `forward_dag(:431)` → `execute_dag_forward_(:249)` 是单线程逐算子 for（:262）。
- GPU 路径无批录制，每次 dispatch 即 `submit_and_wait`；`begin_batch`/`end_batch_submit` 只有训练链用。
- CPU 消费者走 `get_as_cpu` 逐次读回；DetectHead 三输入逐个取（未用 `get_as_cpu_multi`）。
- 解码（DFL + 每 anchor×类 sigmoid + NMS sort）在调用线程同步跑，每帧新建解码器并抢注册表锁。
- `tensor_router` 是裸 `std::map`，入口无条件 `clear()` ⇒ 同一引擎并发 predict 必互踩。
- `compute_context` 进程级单例、单 device、单 dispatcher；`deferred_pending_` 单槽无锁。
- 算子带前向结果级缓存：`gpu_operator.h:223-226`（`gpu_input_cache_`/`gpu_output_cache_`）、`conv2d_operator.h:172-184`（`cached_input_`/`cached_col_`/`gpu_weight_cache_`）；`GpuTensor` 持 `shared_ptr<rhi::buffer>` ⇒ 句柄交接后替换成员缓存不毁数据，但 buffer 回收必须按在途帧而非全局序号。
- `Parameter` 按值持 `Tensor` ⇒ 复制算子会连权重一起复制。
- `RuntimeScheduler` 有全局线程池与权重优先就绪队列，但推理链零调用；`st_` 无锁、ready 全量 drain ⇒ 不能多帧共用，V2 需每帧独立调度状态或新写调度器；`num_subtasks` 从未设置（默认 0）。
- 线程池：`thread_pool.hpp:49` 默认 `hardware_concurrency()`（逻辑核），`thread_pool.cpp:64` 的 ×2 只是临时扩容上限；`init` 全进程只能调一次，重复抛异常，`core_threads==0` 降级为 1 ⇒ V2 必须复用既有池。
- RHI：DX12 三队列 + 独立 fence 已落地，但每队列仅 1 个 `fence_event` 且硬契约"同一时刻至多一次 DIRECT fence CPU 等待"；帧数硬编码 2；`dx12_command_pool` allocator 池无锁；RHI 抽象层无 queue 句柄（需 downcast）；GL 单上下文线程亲和；`gl_buffer_pool` 全篇无 mutex。

### ONNX

- 真实源模型：262 节点 / 127 initializer / 3,151,904 参数（= 卷积权重 3,146,160 + 卷积偏置 5,728 + DFL 16）/ opset 12 / ir_version 7 / input `images [1,3,640,640]` / output `output0` / DFL anchor 0–15。
- 源直方图：Conv64 Mul60 Sig58 Concat17 Add9 Split8 MaxPool3 Reshape8 Transpose2 Softmax1 Resize2 + Constant22 Div2 Gather1 Shape1 Slice2 Sub2。
- 本库标准图：281 节点 / 361 init / 3,173,088 参数；直方图 Conv64 BN57 Sig58 Mul57 Concat16 Add6 Split8 MaxPool3 Reshape8 Transpose1 Softmax1 Resize2；差额账 262 = 281 − 57 + 30 + 8，参数账 3,173,088 = 3,146,160 + 5,728 + 21,184(4×5,296 恒等 BN) + 16。
- 差额归因：Mul 少 3 = #244/#247(Slice 索引算术) + #259(dbox×stride)；Add 少 3 = #240/#252/#253；Concat 少 1 = #257；Transpose 少 1 = DFL 第二个转置(#229+#231 单转置等价)；Constant/Div/Gather/Shape/Slice/Sub 全在 anchor-grid+decode 段；Reshape 8 两侧构成相同。
- 语义分层：标准图检测头是官方语义（DFL 解码 + cls Sigmoid + dbox|cls，`[N,4+nc,ΣHW]`），融合图是库内 raw flat，两者数值不等价，靠 metadata `mylib_graph_form` 区分；标准图不乘各尺度 stride。
- T3 识别：262 节点全消费 → 37 内部算子（conv2d×7 batch_norm×7 silu×7 c2f×8 sppf×1 concat×4 upsample×2 detect_head×1）；丢弃官方解码段 15 节点；nc=80/reg_max=16/scales=3/branch_depth=3；与脚本产物两臂 raw 302,400 元素差 0、框集合/坐标/分数差 0。
- 支持面：仅 yolov8 检测系列（三尺度 8/16/32 + C2f + SPPF + nearest×2）；seg/pose、四尺度 P2、其他 backbone、动态 batch、多输入/多输出一律确定性报错 + 未识别节点清单。

## 7. 测试与环境命令

- 构建目录 `build/`（VS 18 2026 生成器，`MYLIB_BUILD_TESTS=ON`，Debug/Release 都编过）。
- `cmake --build build --config Release --target <目标>`
- `ctest --test-dir build -C Release -R "<精确锚定>" --output-on-failure`
- **不设 `sandbox_permissions`**（见 §4）。被策略拒绝：记录原文与完整错误，不绕行。
- ctest `-R` 必须精确锚定，例：`-R "^(test_onnx|test_checkpoint|test_onnx_format|test_onnx_standard_export|test_ultralytics_recognizer)$"`。宽过滤器会卷入 40 个目标（含 GPU 三后端对拍与 10/22 陈旧训练探针，后者久不返回）。
- **禁止全量 ctest、禁止任何 GPU/DX12/GL 三后端对拍**（`test_yolov8`、`test_yolov8_memory`、`test_yolov8_wgeo_monitor_probe`）。GPU 用例曾导致核显驱动崩溃；用户裁定：RTX 5060 独占、只跑对应单测、不许全量探针。
- `build/` 与用户并行构建共享：`LNK1104` / ctest `BAD_COMMAND [resource busy or locked]` **先重试再判**。
- 环境：NVIDIA RTX 5060 Laptop（32.0.16.1742）+ AMD 610M（32.0.21045.16010）均 OK；只钉 RTX 5060，demo 侧用 `NvOptimusEnablement`（不进库）。
- 检查点路径一律以 `longrun` 返回值为准，不要自己拼 `%TEMP%`（各子会话的 `TEMP` 可能是 `%TEMP%\dsh-*` 子目录）。
- longtask 会话状态可能在重连后丢失（表现为 `pwsh` 被拦为"本会话无已定稿方案"）：重新 `adopt` 同一份方案即可，不要 plan。

## 8. 每轮怎么做

1. 每个任务派一个子代理做实现轮（深度恒为 1）。提示词自包含：任务、涉及文件、验收标准、检查点路径、读写边界、**不设 sandbox_permissions**、测试范围与禁区。
2. 实现轮结束前子代理必须 `longrun {"action":"checkpoint", ...}` 写检查点，round 取 实现轮/质量轮/修复轮/修复审查轮，每轮独立文件、不得覆盖（`longrun` 会追加同名文件，接手方读时注意可能含多节）。建议 ASCII 任务名：T0a=`onnx-fallback`、T0b=`asset-skip`、T4a=`infer-v2-core`、T4b=`infer-intraop`、T5=`v2-dx12`。
3. 质量轮另派**只读**子代理（不改代码），拿检查点索引本轮全部改动，输出通过/未通过 + 具体问题（file:line + 命令 + 实测输出）。父会话只信质量轮结论，不采信实现者自述；实现者报的数字要质量轮独立复算。
4. 未通过 → 修复轮（只处理质量轮所指问题）→ 修复审查轮。
5. 要求子代理：提交前 `git status --porcelain` 核对、提交后 `git show --stat --oneline HEAD` 复核；禁止带进 `include/rhi/**`、`tests/rhi/**`、`docs/开发手册/rhi/**`、`docs/compose/plans/**`。
6. 全部通过后做最终质量轮（全量 Release `ALL_BUILD` + 104 个 ctest 目标 + 用例计数 + 基准两臂 + 手册全量核对），然后停下来问用户，不得自动收尾。

## 9. 两个必须盯住的坑

- **帧间错位的收益依赖真实帧节奏**：基准必须出"真实到达间隔"与"零间隔"两档；结论以真实档为准，零间隔只作下限观察；不达 2.5× 时调调度错位策略，**不许调断言**。
- **V2 一致性**：引入算子内多线程后 GEMM 分块归约顺序会变，必须固定累加顺序或按块累加，否则 ≤1e-5 会被打破。

## 10. 待用户裁定 / 仍开放的事项

1. **出框判据偏弱**（非拦路）：目前 1 个框 + 320×320 合成正弦 + conf 门 0.01，只证"非 NaN/非退化"；"检测正确"实际由两臂 raw 逐元素差 0 兜底。是否补一条不依赖 `res/` 资产的金标准用例（编译期嵌入固定输入，断言 top-k 类别与分数区间）待定。
2. **基线红名单**：3 个红（`test_yolov8` #6、`test_yolov8_memory`、`test_yolov8_wgeo_monitor_probe`，exe 时间戳全为 2026-10-22，早于本期全部提交）——用户已定留到最终质量轮再定性。此外需并入"中文路径 CWD 下 2 个临时文件写失败用例"这一类环境性红。
3. **权限机制本身**：§4 —— 是否由用户修好 build/.git 的完整性级别或子代理启动策略，决定后续每轮能否常规推进。

## 11. 已知遗留债务（按序处理，不阻塞主链）

- 文档口径已清零（`111909fd` + `5cf9bedb`）：全仓 `yolov8n-office_config.json`、`yolov8n-office/convert_yolov8n.py` 两模式命中 0；现存 23 处 `-old` 引用均为合法配对产物表述。残留风险：`ultralytics_model_loading.md:12/209` 写"转换脚本仅历史构建产物 build/bin/** 中留存"，依赖 `build/` 未被清理，clean 后会失效。
- `checkpoint_io.cpp:505-506` 与 `onnx_selfdesc.h/.cpp` 的"不写 shape"同源措辞（实际 writer 恒写空 `TensorShapeProto`）。
- `docs/开发手册/parser/onnx/onnx_writer.md:95` 仍写"f（has_f）"，实际已改为 `type==float_`。
- `onnx_proto.h:53`、`test_onnx.cpp:355` 注释"复数型"应为"序列型"。
- `graph_ir.cpp` 的 detect_head note 写"逐尺度 DFL"，实现是先跨尺度拼接再单份 DFL。
- README 表 3 `src/operators/operator_registry.cpp` 路径笔误（实际 `src/AI/neural_network/operators/…`）；§10 未点名根级 `ultralytics_model_loading.md` 的排除口径。
- `detect_cls_flat_shape()` 识别侧未使用（内联重写且不校验最后一维）；`matches_reshape_shape` 对 `want[i]<-1` 不比较。
- `apply_recognized_weights` 只比 `values().size()`，`push_param` 记录的 shape 从未校验 ⇒ 元数相同的错序会静默写入错权重（质量轮判为弱约束，建议用 `tensor::value().shape()` 与 `ro.params[p].shape` 比对）。

## 12. 本次父会话产生的记录

- 方案文件已更新（**未入库**，按惯例）：新增 §6 的 **T0a / T0b** 两个任务小节；修订记录新增 **R6**（五条裁定）；开头"执行口径"新增第 4 条**提权口径**（覆盖 C10 的提权重试部分）。当前方案共 270 行左右。
- 两份实现轮检查点已在 §0.4 列出（上一轮子代理写的，内容如实记录"未构建/未测试/未提交"）。
- 已删除的假设：`4f942675` 被停止且无产出，不构成任何进度。
