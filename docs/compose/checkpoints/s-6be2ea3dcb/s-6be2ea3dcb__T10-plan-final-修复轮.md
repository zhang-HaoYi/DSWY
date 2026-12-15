# T10-plan-final-修复轮

生成时间：2026-11-20T12:09:29.299Z
> 会话：s-6be2ea3dcb

## 本轮目标
只修 T10.1 定稿质量轮指出的 2 个必须修（dense 现状/行号全线过时、探针数字未统一到 19:48 最终批），并采纳 6 条建议中应采纳项（1/2/3/4/5/6），不扩写；三份文档锚点回核要求 MISMATCH=0 / VERDICT=PASS。文档轮：不构建、不改源码、不派子代理。

## 变更文件
- docs/compose/plans/2026-11-18-t10-dx12-gpu-execplan.md L5-6：定稿依据加「所有实测数字取 19:48 最终批（含 T10.0b 修复后 dense），19:06 批仅作修复前对照」；行号基线改为「d9425474 + 当前工作树」，注明 dense_shader.h / dense_operator.cpp 两文件已由 T10.0b 于 19:45–19:46 改动、行号按工作树
- 方案 §1 G2：最差 max_abs 4.77e-7→8.34e-7（dense@(4,256)）、余量 >200×→约 120×、良态 max_ulp 66→92、fp16 良态 ULP 改标 ulp@5e-2 1.77e5~2.36e5（原 1.8e4~2.4e4 实为 ulp@5e-1，属误标）；落地检查 git grep 限定路径 -- src/ include/（否则命中 gpu_backend.md 自述）并给出当前 11 命中基线
- 方案 §2：VK 行改「compute_context.h:92-96 的 try/catch 只包 get_device_info，:60 的 create_with_fallback 未受保护」；探针行改 OK=69 / SKIP=3 / N/A=1、无 GPU-FAIL、dense 六行全 OK
- 方案 §4 决策：dense 异常句加「修复前（19:06 批），19:48 批已转 OK」
- 方案 §5 R4：由「6 档全 GPU-FAIL」改写为「已修复（T10.0b）」+ 修复前证据 + 根因一句话（翻译器把 [numthreads] 挂到首个资源声明 → fxc (3,33) X3000，附翻译器实现锚点 dx12_shader.h:587）+ 19:48 dense 六行数据 + 两条遗留（翻译器未修、执行器回退仍待 T10.3）
- 方案 §6 T10.0b：标题改「已完成 2026-11-20 19:45–19:46」，5 条门全勾并附证据（[SUM] OK=69/hard_failures=0、dense 六行 OK、9 个 k_dense_*_hlsl 行号、四调用点行号），另加「证据边界」段如实说明本轮只读未跑 ctest
- 方案 §6 T10.3：门 2 的 single_device_calls ≥10 改 ==11、multi_device_calls ≥2 改 ==2（13 键 = 2 多输入 + 11 单输入）；门 4 的「dense 未完成必须回退」改「dense 已打通不得回退，回退即记缺陷」
- 方案 §7：加数据批次说明（19:48 批为口径、19:06 批为修复前对照并给旧值）；清单第 2 项数字全量替换（OK=69、8.34e-7、92、fp16 2.35534e-3、样本数 33/30/6）
- 方案 §9：加「行号按当前工作树，dense 两文件含未提交改动」；§9.2 dense 行由「无 HLSL 源/调用点不分后端」改为 9 个 k_dense_*_hlsl 行号 + 四调用点 + 判后端点；新增 attention 同型缺口行；§9.4 ② 删除无来源的 threads=2 → 14b7eef57e92e6dd
- 方案 §10：删除原第 4 项（T10.0b 补不上时 GPU 占比）并留关闭注记，attention 项升为第 4；第 2 项 skip 串改为实测串 [SKIP] 无可用 GPU 上下文 + exit 77 并附探针行号
- docs/开发手册/ai/neural_network/v3/gpu_backend.md：依据行加 19:48 批；§3.1 改为「try/catch 只包 get_device_info（:92-96），:60 create_with_fallback 未受保护」；§4.2 表头加批次、fp32 行改 8.34e-7/约 120×/92、fp16 行 ULP 分档改实测并在 fp16-B 注 2.35534e-3；§6 dense 行改「有 GLSL native + 9 个手写 HLSL」+ 六行全 OK 数据、表头加 19:48 批
- gpu_backend.md §8.1：由「T10.0b 修复中」改为「已修复」——已修复事实 + 修复前症状（含根因与翻译器锚点）+ 三类遗留（反向无长期回归、fp16 native 只有 forward、翻译器未修 ⇒ attention 同型）；§9 skip 约定改为实测串与 exit 77（附 t10_gpu_probe.cpp:1640-1642、:1773-1776），并写明 T10.4 沿用为新约定；§10 删除 dense 占比行、attention 行升为第 5 并留关闭注记
- docs/开发手册/ai/neural_network/v3/frontend_json.md §8：nofuse plan_hash 53ef9fbcef5a0fe0 → 9e329b572655bcbb，注明实测来源 build/Testing/Temporary/LastTest.log（[json] plan_hash(nofuse)= 与 [fold] plan_hash nofuse=，2026-11-18 22:28 批）与旧值作废；文末注意段同步改为 9e32…

## 关键决策
- 探针口径唯一定源 19:48 批（t10_gpu_probe.log）：OK=69 / SKIP=3 / N/A=1、无 GPU-FAIL、[THRESH] fp32 samples=33 max_abs=8.34465e-07 ulp[>=5e-2]=92；19:06 批（run_stdout.txt: samples=31 / 4.76837e-07 / 66 / OK=63 / GPU-FAIL=6）仅作「修复前」对照并标明差异
- dense 根因按工作区源码与翻译器实现核实后落笔：dense_shader.h:32 的 layout(local_size_x = 256) in; 位于 :34-37 buffer 声明之前，翻译器 include/rhi/directx12/dx12_shader.h:585-587 就地 replace 成 [numthreads(256,1,1)] 并删尾随 in; ⇒ fxc (3,33) X3000；T10.0b 以手写 HLSL 解决、未改翻译器
- 行号自洽：头部与 §9 均声明「d9425474 + 当前工作树」，点名 dense_shader.h / dense_operator.cpp 两文件按工作树取行号，避免「基线 d9425474」与「工作区已前进」矛盾
- T10.0b 5 条门勾选但增加「证据边界」段：本轮只读未构建/未跑 ctest，门 3 的 ctest 与门 5 的构建日志尚无本机证据，明确由 T10.3 开工前补跑 ctest -R ^test_gpu_dense 并记入 T10.3 检查点（不虚构绿）
- 建议 1 采纳为删除：threads=2 → 14b7eef57e92e6dd 全仓无来源，G7 与 §9.4 ② 均删，保留 D1 实测 041c8bda42cf7007
- 建议 2 采纳并写精确：方案 §2 VK 行与手册 §3.1 均改为「:92-96 的 try/catch 只包 get_device_info，:60 的 create_with_fallback 未受保护」，删除「内部没有 try/catch」的错误表述
- 建议 3 采纳为「实测串 + 新约定」：手册 §9 与方案 §10-2 统一写 [SKIP] 无可用 GPU 上下文: <last_error>（exit 77），附探针行号，并声明 T10.4 沿用该串/退出码、替换早先草案的 [SKIP] no dx12
- 建议 4 采纳：T10.3 门由 single_device_calls ≥ 10 改为 == 11，multi_device_calls 由 ≥ 2 改为 == 2，并注「13 键 = 2 多输入 + 11 单输入」
- 建议 5 采纳为删除 + 收敛：方案 §10 删原第 4 项、手册 §10 删 dense 占比行，各留一句「随 T10.0b 落地关闭」的注记，attention 项相应升号
- 建议 6 采纳：frontend_json.md 的 nofuse 值同步为实测 9e329b572655bcbb（LastTest.log 双处印证），旧值标作废；G2 的容差泄漏检查限定路径 -- src/ include/ 并给出当前 11 命中基线（CV 遮挡 epsilon / synthetic 退化 / detect_head 噪声 σ / dt_epsilon，均与容差无关）

## 验证方式与结果
锚点回核（Root=E:\文档\work_space\C++\My_lib，pwsh docs/compose/tools/check_anchors.ps1）：方案 SCALE=160 OK=160 MISMATCH=0 NOTFOUND=0 EMPTY=0 VERDICT=PASS；gpu_backend.md SCALE=57 OK=57 MISMATCH=0 VERDICT=PASS；frontend_json.md SCALE=24 OK=24 MISMATCH=0 VERDICT=PASS。逐条实读核对：dense_shader.h 确为 764 行、9 个 k_dense_*_hlsl（409/443/476/509/537/589/636/677/711）；dense_operator.cpp 四调用点 401/574/625/675，ctx.backend() 判后端点 407/580/631/681；git HEAD=d9425474 而两文件为工作区 M（T10.0b 未提交）；19:48 日志 [SUM] OK=69/SKIP=3/N/A=1/hard_failures=0、[THRESH] fp32 samples=33 max_abs=8.34465e-07 ulp[>=5e-2]=92、dense 六行全 OK；child_inflight.log 3.57628e-07 与 §7-3 一致、child_vram.log 16.46/49.34/77.40 MB 与池 16.78/41.94/46.14 MB 与 §7-5 一致；compute_context.h:92-96 只包 get_device_info、:60 create_with_fallback；probe 源 :1640 sayf [SKIP] 无可用 GPU 上下文 + :1642 return 77；LastTest.log:576/632 为 9e329b572655bcbb；git diff 仅 frontend_json.md 2 行改动，另两份为新文件（未跟踪），未触碰源码/构建。

## 未完成项
- T10.0b 门 3 的 ctest -R ^test_gpu_dense 与门 5 的定向构建日志：本轮文档只读轮未跑，需在 T10.3 开工前补跑并记入 T10.3 检查点
- T10.3 / T10.4 均未开工（方案口径已定稿，实现与对拍未开始）
- 方案 §10 剩余 4 项开放项（机型固定、无 DX12 机器 skip/硬失败、两干净窗协议、attention 同型缺口）仍待用户裁定

## 遗留风险
- 翻译器未修 ⇒ 任何把 layout(local_size_*) 写在首个资源声明前的 GLSL 仍会在 DX12 编译失败；attention 的 4 个 dense-着色器调用点已确认同型（/*dx12=*/false 且 hlsl 实参是 GLSL），仅记入 §10-4 / 手册 §8.1 遗留③，未修
- DX12 dense 反向三核只有源码改判，长期回归门（test_gpu_dense）尚未跑绿；若反向 pick_shader 实参有误，T10.3 前无法被自动门发现
- dense fp16 native 只有 forward；反向 fp16 仅 fp16-A（fp16 存 + fp32 算），若 T10.4 报告把 dense 反向计入 fp16_native_keys 会与 G6 断言冲突

## 下一步建议
父会话复审本次修复的 diff（3 份文档）与锚点结果；确认后将 T10.0b 门 3 的 ctest 回归补跑作为 T10.3 开工前置，再进入 T10.3 实现轮；T10.4 起按 §1 G2 的 19:48 批阈值落对拍报告。
