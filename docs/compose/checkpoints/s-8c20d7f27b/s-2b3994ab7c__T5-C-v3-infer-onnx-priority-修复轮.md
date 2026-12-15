# T5-C-v3-infer-onnx-priority-修复轮

生成时间：2026-12-13T03:42:55.678Z
> 会话：s-2b3994ab7c

## 本轮目标
只闭环质量轮四件事：F1 清理五个文件的死 include（v1 识别器/onnx_network_config）；F2 修正 demo.md §16 三处不精确（脚注、office 来源、grep 口径）并补能力边界；F3 旧模型 ONNX lowering 注定失败路径的启动噪音由 2×ERROR+1×WARN 降为 1×WARN（不丢 V3C1021 与首个未识别节点，不改回退与优先级）；F4 手册两张表与代码逐条一致复核。不做顺手优化、不改 v3 库与 v1/v2 路径。

## 变更文件
- >examples/model/run/inference_v3_run.cpp — F1 删 2 条死 include（onnx_network_config.h / ultralytics_recognizer.h）及其注释；F3 把「ONNX 失败 + config 存在 ⇒ 回退」分支由 2×ERROR+1×WARN 改为单行 WARN（V3C1021 与首个未识别节点并入同一行，其余未识别节点降 INFO，legacy_domain 前缀按消息含「自定义算子域」判定）；「失败 + 无 config」分支保持 3×ERROR + return false
- >examples/model/run/inference_v3_stage.cpp — F1 删同两条死 include 及注释（0/3）
- >examples/model/run/run_common.cpp — F1 删同两条死 include 及注释（0/3）
- >examples/model/run/start_inference.cpp — F1 删同两条死 include 及注释（0/3）
- >examples/model/ui/run_menu.cpp — F1 删同两条死 include 及注释（0/3）
- >docs/开发手册/ai/neural_network/v3/demo.md — F2 脚注改为「已实测」（合成 old-onnx 无配置目录 + 自建 Conv+Relu 标准域图均触发 3×ERROR 不回退）；office 证据行与新增「模型来源」块标注外部 PyTorch 2.9.1 导出（producer=pytorch、opset 12、262 节点全标准域）且明确不是 v3 自产件，office-old 为 producer=mylib_neural_network、37 节点全 mylib 域旧图，两者不同类；旧文案口径改为「旧判定分支 0 处 + 新 reason 子串 2 处属新语义」并给 rg 命令与命中数；新增「能力边界」段（非 Ultralytics 标准图确定性 V3C1021，不能称通用标准 ONNX 支持）；回退表两行按单行 WARN 与 3×ERROR 同步；新增「修复轮更动与自查」段（F4）
- >build/t5c_fix_evidence/ — 取证产物：pre/（改动前快照 6 文件）、office_after_fix.log、old_after_fix.log、nofb_after_fix.log、grep_evidence.txt、onnx_meta.py

## 关键决策
- 死 include 直接删除、不留解释性注释，避免五个文件里再出现识别器/配置头文件名而污染 grep 证据
- WARN 前缀用 lowering 消息是否含「自定义算子域」（fused_graph_input 来源）动态选择：只有旧模型这类确定性失败才写「旧版自定义域、属预期」，其余 ONNX 失败仍写「ONNX lowering 失败」，不把任意失败伪装成预期
- 只降级「失败 + config 存在 ⇒ 回退」这条预期路径；「失败 + 无 config」保持 3×ERROR 与 return false（质量轮已实测的禁止回退语义原样保留）
- office/old 的模型来源写进 §16 正文并给出复核方法（onnx 1.23.2 读元数据），不只放在证据行，防止后续把外部模型当自产证据

## 验证方式与结果
【构建前】msbuild/cl/link/cmake 活跃进程 0。A：cmake --build build --config Release --target model ⇒ 「model.vcxproj -> E:\...\build\bin\Release\model\model.exe」，exe 6296064 B / 2026-12-13 11:41:10（删除死 include 后不依赖两头文件，也无 transitivity 缺口；新增行仅既有 C4244/LNK4075/MSIL 告警，无 error）。B：office 复跑（--infer --engine v3 --model yolov8n-office --camera 9，exit 0）⇒ 入口判定 onnx、入口=onnx、源图 262/消费 262/未识别 0、IR nodes=37、plan_hash=994217e5d4df800d、权重回填 nodes_bound=23、校验和 0x12695833469466058055 与台账基线一致=3/3，与质量轮同值。C：office-old 复跑（exit 0）⇒ 入口判定 onnx ⇒ 单行 WARN「受控回退: 该模型 ONNX 为旧版自定义域，v3 前端不支持，属预期（原因: V3C1021 … 自定义算子域 mylib）…；未识别首项: op_0 (conv2d)」⇒ 入口=json（旧版兼容/遗留）operators=37 connections=42、plan_hash=994217e5d4df800d、JSON 校验和 0x16395558381906335156、submitted=3 completed=3；ONNX/回退相关行数 2×ERROR+1×WARN → 0×ERROR+1×WARN（相机 9 缺失的既有 WARN/ERROR 与判定无关、未变）。另复测无配置分支（old.onnx 改名到无配置目录，exit 0）⇒ 仍 3×ERROR（lowering/未识别/无可回退）+ return false、不出结果，回退行为与优先级未变，临时目录已删。D：五个文件对两头的 include 命中 0（Select-String 逐文件计数）；全 examples/model 仅余 inference_v1v2.cpp:65-66（v1/v2 路径未动）；demo.md 脚注/office 来源/能力边界/回退表/修复轮段已按 F2 改写（原文见 demo.md:684-719）；rg 「存在 ⇒ JSON 旧版兼容路径」=2（v3_entry_decision.cpp:49、.h:15，新语义）、has_legacy_cfg=0。E：本轮 11:38 后修改的源码/文档仅上述 6 个文件（mtime 11:39:58-11:42:26；include/、src/ 0 个），对 pre 快照 git diff --no-index：4 文件 0/3、inference_v3_run.cpp 24/11、demo.md 21/6；examples/model 整体未跟踪、demo.md 原本即为 M，故全仓 git status 的既有噪声非本轮引入。

## 未完成项
- 本轮四件事均已闭环，无范围内未完成项
- 既有挂账（明确不做）：CLI 失败仍 exit 0；不存在目录名被 command_parser 前置守卫拦截（exit 2，不进 decide）

## 遗留风险
- 单行 WARN 很长（含完整 lowering 原因、配置绝对路径与首节点），若后续日志行宽/采集工具受限需再拆行
- examples/model 整体未纳入 git：本轮改动只能靠 pre 快照 diff（4×0/3、24/11、21/6）与 mtime 证明，git status 无法区分
- office 成功仍只覆盖外部 PyTorch 导出的 Ultralytics 形态；v3 自产 save_onnx 产物经 demo 端到端加载仍无证据（T6）

## 下一步建议
交回父会话走质量轮复验；若通过，T5-C 收尾（§16 已同步代码与读数）。后续 T6 补 v3 自产 Trainer::save_onnx 产物经 examples/model v3 推理入口的端到端加载取证；CLI exit code 与目录守卫两条挂账由父会话裁定。
