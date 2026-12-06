# examples-灵枢 --search/--run/--show 增强与模型运行底座

> 状态：已定稿，待实施（每任务 = 一子代理 + 质量门）
> 定稿时间：2026-12-04T14:44:02.408Z
> 会话：s-6fff76e699（session-18ab6923-5165-444a-bf17-a8f67a0e424d）
> 路线裁定：A 段（库级反哺，可并行）：T1、T2 先行；B 段（灵枢命令层）：T3、T4 随后可并行；C 段（运行底座，串行）：T5→T6→T7；D 段收口：T8

---

## 0. 目标与范围

examples/灵枢 三项 CLI 增强（--search 缓存+大小展示、--run 拉起 llama-server 仿 ollama 交互循环、--show 默认参数）+ 模型运行底座（config 运行参数键、gguf 固定内参、模型注册表、统一资源闸门、/api/resource/* 旁路接口），其中 SSE 通用流式 HttpTransport 与显存/内存探测反哺库（comm::llama 注入点、runtime::device GpuProbe 接缝）。架构决策：--run 交互循环在前端进程内直连 llama 监听端口（后端同步 handler 无法中转 SSE 长流）；资源闸门为所有模型加载统一前置；OpenAI 端点与 TTL 驻守只设计注册表/计时接缝、本次不实现。选型已按 STANDARDS §8 以 docs/开发手册 核对完毕（结论存于调研块）。

## 1. 硬约束（全程遵守）

| 约束 | 含义 | 落地检查 |
|------|------|----------|
| **C1 前端禁业务操作** | 除 --run 前端直连 llama 监听端口读流外，前端不得新增任何业务操作 | 审查前端代码路径：除 --run 直连 llama 端口的流式读外，所有业务请求仍走 /api/command JSON |
| **C2 temp 目录命名统一** | 缓存目录命名与现有 %TEMP%/lingshu/ 统一（小写 lingshu），不复述用户原文的 ling_shu | grep 确认无 ling_shu 混用；临时目录统一 lingshu 小写 |
| **C3 退出码矩阵延续** | 保持 0/1/2/3 语义；--force 等新增附加限定参数单独出现退 2（与 --update 之于 --install 同构） | cli_parser 互斥表回归 + test_lingshu_config 覆盖 |
| **C4 中文路径与输出通道** | 中文路径走 config/path_text.h u8 通道；退出路径只用 std::cout/cerr 不走 MES（0xC0000409 规避） | 新文件读写走 config/path_text.h 通道；--run 循环输出仅 std::cout/cerr |
| **C5 停机链不破坏** | 优雅停机唯一链=置 g_running→http_server.stop() 不破坏；llama-server 主线无 shutdown 端点，置空 shutdown_path 走强杀兜底 | stop 路径测试覆盖；--run Ctrl+C 走既有 g_running 链 |
| **C6 端口 8765 保护区** | 用户自有实例占 8765 勿动勿杀；端到端验证一律独立端口 | T7 端到端命令显式指定独立端口；全仓脚本无 kill 8765 |
| **C7 测试与命名登记** | 新测试用 debug::test + CTest 登记；反哺代码用 comm::llama / runtime::device 命名空间并同步手册 | CTest 全量通过；反哺库新文件在 comm::llama / runtime::device 命名空间内 |
| **C8 选型优先库能力** | 优先复用库能力：LlamaServer/gguf_parser/periodic_timer/write_bytes atomic/http_server 路由均已核对可用；http_client 禁用于流式与 chunked 大响应 | 实现轮逐项核对选型表（b2 块存续），偏离须记偏差台账 |

## 2. 目标与验收基线

| 指标 | 现状 | 目标 |
|------|------|------|
| --search 缓存与大小展示 | --search 每次联网拉全量，无缓存，不显示大小 | 命中 %TEMP%/lingshu/search/<名称>/ 不联网，--force 强刷，展示模型大小 |
| --run 运行能力 | RunMode 无 run 项，无交互循环，llama_run_config 仅三态占位 | 后端经 LlamaServer 拉起，前端 SSE 流式仿 ollama 循环，退出即停 |
| --show 默认参数 | config 白名单仅 port/models_dir，--show 无参数展示 | 展示全局运行参数键现值 + 该模型固定内参（gguf 读取） |
| 资源闸门 | 无显存/内存查询能力（GpuProbe 无后端、无内存查询） | 加载前置统一闸门：gguf 启发式预测 + 探测接口（外部启动时一次/内部加载时） |
| /api/resource/* 旁路接口 | 无 | 查询可满足性 + 释放指定模型（run_registry.json + run-token 双通道，强制终止） |
| 回归 | 6 目标全绿 + examples 聚合回归通过（基线 272 行用户并行改动之上） | 新增测试全绿且既有 6 目标不回归，独立端口端到端跑通 |

## 3. 明确不做

- 不实现 OpenAI 通用端点与 TTL 驻守逻辑（只留接缝）
- 不精确建模显存预测（gguf 启发式即可，误差由闸门余量吸收）
- 不杀用户自有 llama 实例（8765 保护区）
- 不改动 llama.cpp 源码或其构建链
- 不引入新第三方依赖（复用 parser/json、file、network、runtime）

## 4. 关键决策

- --run 前端直连 llama 端口读流，不经后端中转：后端 http_server 同步 handler 无法转发 SSE 长流
- SSE 做成 comm::llama 通用 HttpTransport 反哺而非应用层私有实现：用户明确选择
- 资源闸门为所有模型加载统一前置（--run 与未来 API 驻守同门）：防止绕过闸门爆显存/内存
- 外部协调器启动时探测一次 + 内部判断仅在加载时：避免高频轮询显存
- 固定内参兼作设置校验基准（ctx≤训练上限、gpu 层≤总层数，gguf 读取）：--set 合理性校验有据
- 停机走强杀兜底（llama-server 主线无 shutdown 端点，置空 shutdown_path）：不引入对 llama.cpp 的改动
- OpenAI 端点与 TTL 本次只留注册表/计时接缝不实现：控制爆炸半径

## 5. 风险

- ProcessPipe::detach 句柄继承导致 stdout 无 EOF（src/communication/core/process_pipe.cpp:561-616 已知坑）：--run 读流不得依赖 EOF，须按 SSE 事件边界判结束
- http_client chunked 4096 静默截断缺陷：T1 流式 transport 必须绕开 http_client 直接走 socket 读（参照 dechunk_body 先例）
- periodic_timer 回调阻塞会拖垮定时线程：TTL/注册表扫描重活 post 到 runtime::get_pool()
- SSE 读线程与主线程共享 LlamaApi 非线程安全：每线程各构实例
- gguf 元数据缺 ctx/层数键时固定内参退化：校验基准需容错（缺键跳过校验不报错）
- 外部协调器协议先行无真实对端：T6 用测试桩验证，端到端留 T8 手工验收项

---

## 6. 分阶段任务（每任务 = 一子代理 + 质量门）

### T1 · comm::llama 通用流式 HttpTransport 反哺（SSE）

**路线：** 路线 1
**改动意图：** 在 include/communication/llama/llama_transport.hpp 的 HttpTransport 注入点新增通用流式实现：绕开 http_client（其 chunked 4096 静默截断缺陷），参照 examples 网关 plugin_proxy.cpp::dechunk_body 的应用层分帧解码先例，实现 send() 期间的逐块读取与 SSE 事件（data: 行）解析回调；不改变既有收齐式行为。同步手册 docs/开发手册/communication/llama/ 与测试 tests/communication/llama（test_llama 目标）。
**涉及范围：** include/communication/llama/、src/communication/llama/、tests/communication/llama/、docs/开发手册/communication/llama/

**质量门：**

- [ ] comm::llama 新增流式 transport 头/源文件并在 CMake 登记
- [ ] 对本地 llama-server（测试桩或 mock socket）完成逐行事件回调测试
- [ ] 既有 test_llama 不回归

### T2 · runtime::device 显存/内存探测反哺

**路线：** 路线 1
**改动意图：** 在 runtime::device 的 GpuProbe 接缝补探测后端：优先 nvidia-smi 子进程查询（通用、免链接图形 API），实现 gpu_info.vram_bytes 填充；新增系统内存可用量查询（GlobalMemoryStatusEx 包装，同属 device 模块）。同步手册 docs/开发手册/runtime/05_api_device.md。
**涉及范围：** include/runtime/device/、src/runtime/device/、tests/runtime/、docs/开发手册/runtime/

**质量门：**

- [ ] query_all() 在测试机返回非空 gpu_info（vram_bytes>0）或明确降级记录
- [ ] 内存可用量查询经 GlobalMemoryStatusEx 实现
- [ ] runtime 测试目标登记并通过

### T3 · --search 缓存与大小展示

**路线：** 路线 2
**改动意图：** 搜索结果缓存至 %TEMP%/lingshu/search/<名称或llama>/（file::write_bytes atomic 原子写 + json serialize；命中即返回不联网）；--force 作为 --search 的附加限定参数强刷（单独出现退 2，与 --update 之于 --install 同构）；输出增加模型大小（魔搭 RemoteDetail.StorageSize / GitHub release 资产大小）。temp 目录用 std::filesystem::temp_directory_path() + file::mkdir（path_exists 视为成功）。
**涉及范围：** examples/灵枢/src/commands/（search 相关）、cli/、tests/ling_shu/

**质量门：**

- [ ] 首次搜索联网并落盘缓存，二次搜索 0 网络请求（日志/测试桩验证）
- [ ] --force 附加限定单独出现退 2
- [ ] 大小字段在 --search 输出可见

### T4 · 运行参数键 + --show 默认参数 + 固定内参

**路线：** 路线 2
**改动意图：** config 白名单扩展一组运行参数键（上下文长度/gpu 层数/线程池大小/n_batch/mlock/kv 在 gpu/FA/kv 量化等，仿 lm studio 命名）；--set 写入、--show 在现有信息后追加展示默认参数（全局现值 + 该模型固定内参两段）；每模型固定内参由 gguf_parser（include/AI/network/Compatible/gguf/gguf_parser.h:141）读取元数据建合理缺省并兼作 --set 合理性校验基准（ctx 不超训练上限、gpu 层数不超总层数，缺键跳过校验）。json_value parse 抛 std::runtime_error 须 try/catch。
**涉及范围：** examples/灵枢/src/config/、commands/、cli/、tests/ling_shu/

**质量门：**

- [ ] --show 输出含全局运行参数与模型固定内参两段
- [ ] --set 新键可写、非法值被固定内参基准拒绝
- [ ] json parse 异常路径有测试覆盖

### T5 · 模型注册表 + 统一资源闸门

**路线：** 路线 2
**改动意图：** 运行注册表 run_registry.json（exe 旁，原子写，记录 run-token/模型/参数/PID），--run 会话登记；统一资源闸门：所有模型加载前置——显存/内存需求预测（gguf 元数据启发式）+ 探测接口（外部协调器存在则其启动时已探测一次、内部判断仅在加载时执行，nvidia-smi + GlobalMemoryStatusEx 经 T2 通道），不满足则拒绝加载返回错误；多模型并发仅在闸门放行后允许。
**涉及范围：** examples/灵枢/src/commands/、新增 registry/资源模块、tests/ling_shu/

**质量门：**

- [ ] 注册表读写原子且有并发保护测试
- [ ] 闸门拒绝路径返回明确错误（退 1/2 语义正确）
- [ ] 预测函数对已知 gguf 样本给出合理量级

### T6 · /api/resource/* 旁路端点

**路线：** 路线 2
**改动意图：** 现有后端 http_server 加 /api/resource/* 端点：①查询指定模型显存/内存需求是否可满足 ②要求释放对应模型（作用于任意持有人：强制终止 --run 会话并卸载）。鉴权复用 ctl token + 每请求 run-token（注册表+HTTP 双通道）。handler 内自判方法（method::get 匹配任意方法的坑）、prefix 路由段边界自判。
**涉及范围：** examples/灵枢/src/roles/role_server.cpp、commands/、tests/ling_shu/

**质量门：**

- [ ] 测试桩经 /api/resource/* 完成查询-释放闭环
- [ ] 释放可强制终止 --run 会话（集成测试）
- [ ] token 校验失败退 3 语义不变

### T7 · --run 拉起与交互循环

**路线：** 路线 2
**改动意图：** 后端经 comm::llama::LlamaServer 拉起 llama-server（置空 shutdown_path 走强杀兜底）；前端 --run 进内部循环：经 T1 流式 transport 直连 llama 监听端口取 SSE 流式输出（不经后端中转），逐 token 打印，结束后等用户输入下一轮（仿 ollama CLI）；退出（Ctrl+C/exit）停机并清注册表。闸门与 /api/resource/* 联动：加载前查询/放行，外部释放可强制终止会话。
**涉及范围：** examples/灵枢/src/roles/、cli/、commands/、tests/ling_shu/

**质量门：**

- [ ] 独立端口端到端：--run 拉起→流式输出→多轮输入→退出停机全程无残进程
- [ ] 闸门拒绝与外部释放路径联调通过
- [ ] Ctrl+C 退出无 MES 崩溃

### T8 · 手册同步 + 聚合回归与端到端

**路线：** 路线 2
**改动意图：** 同步 docs/开发手册/examples/灵枢/ 各分册（cli/config/commands/server/llama_repo 新分册按需）；CTest 全量 + examples 聚合回归；--run 端到端验证用独立端口（8765 保护区勿动），覆盖拉起→流式→多轮→退出→注册表清理全链。
**涉及范围：** docs/开发手册/examples/灵枢/、tests/、构建脚本

**质量门：**

- [ ] CTest 全量绿（含既有 6 目标）
- [ ] examples 聚合回归通过
- [ ] 手册与实现一致性抽查无漂移

路线定义与串行规则见 `~/.dsh/skills/longtask-workflow/references/routes.md`。

---

## 7. 偏差台账

（父会话直接改、跳过派发或偏离 skill 的地方逐条记录：`longrun {action:"note"}` 追加到这里）
- [2026-12-05T03:23:41.233Z] T4 实现偏离方案 §6 字面复用 gguf_parser.h 的 C8 选型：质量轮实证字面 #include "AI/network/Compatible/gguf/gguf_parser.h" 因基线既有编译错误必然失败（include/AI/network/core/gemm.h:66/82/93/97 MES/print 未声明；core/tensor.h:366 network_error::invalid_operation 未定义且缺 <stdexcept>；core/binary_parser.h:120/167-170/259 从 const ifstream/ofstream 调非 const tellg），这些头均在基线禁碰范围、不在 T1–T4 改动集；Compatible/gguf/ 目录无独立 metadata 子头可干净复用（gguf_inference.h:13 同样 include 受污染的 gguf_parser.h）。故在 examples/灵枢/src/commands/runtime_params.cpp 内实现与 gguf_parser.h:43-86/131-137/347-437 逐字节等价的 GgufMetadataReader（类型枚举/小端字节序/存储字段/错误文案/元数据键名一致，额外加 len 越界防护），并以最小合法 gguf 夹具测试证明读取正确。质量轮核验等价性成立、7/8/8 测试全绿。裁定：接受兜底，待基线修复核心头后再改回字面 include。另 T4 为 --set 校验目标引入 model= 伪键（command_router.cpp:148-152 不落盘、仅作校验目标），质量轮实证不破坏白名单/不违 C1，裁定保留。
- [2026-12-05T03:44:04.179Z] T5 run_registry 并发策略偏离"跨进程强一致"的潜在预期：实现仅用进程内 std::mutex 串行化读-改-写 + file::write_bytes(atomic=true) 整文件原子替换，无跨进程文件锁（质量轮全仓 grep lockfile/flock/file_lock/CreateMutex/OpenMutex 仅命中无关的 server/ctl_file.cpp:104）。两独立 --run 进程同时 register 时后写可能覆盖先写（文件不损坏但丢更新）。裁定接受：run_registry 是本地单用户 CLI 场景，方案 §3/§4 未要求多进程强一致，原子写已满足"不半截写"；若日后需强一致再引入 lock file。另确认闸门接线责任：方案 §6 T5:117-127 只要求模块+预测+闸门接口，/api/resource/* 在 T6，"闸门与 /api/resource/* 联动：加载前查询/放行"在 T7:141-151，故实际加载前置调用接线归 T7 集成，T5 范围正确。T5 其他非阻断瑕疵：hidden 体积反推启发式（25% 余量兜底）、set_external_snapshot 全局单例、并发测试仅覆盖进程内多线程。
- [2026-12-05T04:24:08.116Z] 移交载体谱系补全：handoff 工具把本会话误当作谱系起点，未纳入前序会话 s-6fff76e699 的 T0 检查点（前序 .handoff.json 仍健在、文件实际存在）。已手工复制 T0 检查点到新载体；现在必须父会话直接编辑 .handoff.json 的 files 数组补一行（纯 JSON 元数据、非实现代码），才能让接续会话 adopt 后看到完整谱系。这是交接收尾的元数据修补，派子代理反而会引入不必要的上下文与写冲突，故直接改。
- [2026-12-06] T10b 用户追加需求偏离方案字面「8 轮 + 3000 字节硬编码」：用户裁定把多轮 history 自维护放在**前端**（examples/灵枢/src/roles/run_chat.cpp 内存 vector），不进 --server 后端常驻进程（C1）；轮次与字节预算合并为单键 `cil_max_history`（默认 8，为后续 UI 多对话窗预留），预算 chars 动态推导 = `context_length`（用户 --set 值，缺省取 gguf 最大上下文，再缺省 4096）× 1.5 字节/token，满后滑窗丢最旧整轮。理由：用户原话「自维护上下文应该在前端 cil，这个逻辑不属于后端常驻进程」「轮次能够更改（为后续 ui 界面设定对话轮次打基础），3000 字节裁剪同样改为能够更改，且满后滑窗，默认引用 config 用户 set 的上下文」。质量轮 11/11 + 最终轮通过。
- [2026-12-06] T10b `context_length=4096` 语义歧义如实标注：显式设为 4096 与「未设置取默认 4096」不可区分，`effective_context_tokens` 只能以「显式且 != 4096」判定用户是否设置（examples/灵枢/src/commands/runtime_params.h:65-67 注释已载明）。另 1.5 字节/token 为估算系数、--show 键表硬编码需手动同步，均属非阻塞遗留。
- [2026-12-06] T11 后端退出 llama 常驻修复复用既有能力而非自研：进程收管采用 examples/Robot Control/src/package_manager.h:371-390 已有 Job Object（KILL_ON_JOB_CLOSE）模式，进程句柄取 `LlamaServer::native_process_handle()`（commit 77c086c5 既有 API，规避 OpenProcess/PID 复用竞态），未自研新进程管理层；启动期 `prune_dead_entries` 只清死条目不 kill。非阻塞遗留：强杀收割真机人工验收未做、native_handle() 裸 HANDLE 所有权由注释约束（调用方不得关闭）。
- [2026-12-06T03:50:36.623Z] 用户已明确授权完整收尾（ask_user_question 答案「授权完整收尾（推荐）」），收尾文档（方案 §7 台账 / README / CHANGELOG / CONTEXT）更新是 longtask-workflow SKILL.md 第四节规定的父会话收尾职责，非实现轮代码改动。三处文档锚点已由父会话定位、改动均为既成事实的机械记录（T10/T11/T10b 结论 + 14/14 验证 + 遗留风险），派发子代理反而引入不必要的上下文膨胀与写冲突。记录此偏差以完成剩余 CONTEXT.md 收尾更新。

## 8. 检查点索引

（`longrun {action:"checkpoint"}` 追加：`<任务>-<轮次> → 路径`）
- [s-6fff76e699] T0-plan-round-实现轮 → C:\Users\QQ302\AppData\Local\Temp\dsh-checkpoints\s-6fff76e699\T0-plan-round-实现轮.md
- [s-089de0adee] T9-rhi-runtime-probe-relation-实现轮 → C:\Users\QQ302\AppData\Local\Temp\dsh-checkpoints\s-089de0adee\T9-rhi-runtime-probe-relation-实现轮.md
- [s-089de0adee] T3 质量轮结论：通过
- [s-089de0adee] T4 质量轮结论：通过
- [s-089de0adee] T5 质量轮结论：通过
- [s-089de0adee] 固化全部任务 → E:\文档\work_space\C++\My_lib\docs\compose\checkpoints\s-089de0adee（本次 14 个文件，载体共 14 个）
- [s-74fbbda8f6] T6 质量轮结论：通过（6 个问题）
- [s-74fbbda8f6] T6 质量轮结论：通过（4 个问题）
- [s-74fbbda8f6] T7 质量轮结论：通过（5 个问题）
- [s-74fbbda8f6] 固化全部任务 → E:\文档\work_space\C++\My_lib\docs\compose\checkpoints\s-089de0adee（本次 5 个文件，载体共 20 个）
- [s-d1cd67ea36] 固化全部任务 → E:\文档\work_space\C++\My_lib\docs\compose\checkpoints\s-089de0adee（本次 6 个文件，载体共 26 个）
- [s-d1cd67ea36] T10-chat-template-manual-qa-质量轮 → C:\Users\QQ302\AppData\Local\Temp\dsh-checkpoints\s-d1cd67ea36\T10-chat-template-manual-qa-质量轮.md
- [s-d1cd67ea36] 固化全部任务 → E:\文档\work_space\C++\My_lib\docs\compose\checkpoints\s-089de0adee（本次 7 个文件，载体共 27 个）
- [s-a7073299c8] 固化全部任务 → E:\文档\work_space\C++\My_lib\docs\compose\checkpoints\s-089de0adee（本次 9 个文件，载体共 36 个）
