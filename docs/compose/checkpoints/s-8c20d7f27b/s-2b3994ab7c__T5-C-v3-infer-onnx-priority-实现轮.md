# T5-C-v3-infer-onnx-priority-实现轮

生成时间：2026-12-13T03:30:19.522Z
> 会话：s-2b3994ab7c

## 本轮目标
把 examples/model 的 v3 推理入口判定从「有 _config.json 就走 JSON」翻正为 ONNX 优先 + 单条受控回退：<名>.onnx 存在即主路径（两者都有也优先 ONNX）、仅 _config.json 存在时走 JSON 旧版兼容并标注遗留、两者都缺则确定性失败并列出两个候选路径；ONNX lowering 失败且存在 _config.json 时 LOG_WARN 明确回退，缺配置时禁止回退直接失败；判定抽成纯函数且被生产代码真实调用；手册写清新优先级并声明 v3 训练产物无需 _config.json。

## 变更文件
- examples/model/run/v3_entry_decision.h（新增）：V3EntryKind{onnx,json_legacy,none} + V3EntryDecision{kind,onnx_present,legacy_cfg_present,onnx_candidate,legacy_cfg_candidate,reason} + decide_v3_entry/v3_entry_kind_name 声明；注释写明优先级与候选后缀顺序与 ModelManager::resolve_model_file 一致
- examples/model/run/v3_entry_decision.cpp（新增）：判定唯一实现——ONNX 候选按 _best/无后缀/_final 存在性扫描；ONNX 存在即 onnx（不分是否有配置）；否则配置存在=json_legacy；都缺=none；reason 为不含路径的固定文案
- examples/model/run/inference_v3_run.cpp：删掉 has_legacy_cfg ? "json" : "onnx" 旧判定与「存在 ⇒ JSON 旧版兼容路径」旧文案，改为调用 decide_v3_entry + 一行「入口判定」日志（依据+两候选存在=是/否）；none ⇒ 三行 ERROR（判定失败+两候选路径）后 return false；onnx 成功=主路径，onnx 失败且 legacy_cfg_present ⇒ ERROR 失败原因/未识别节点 + LOG_WARN「受控回退…」后落 JSON 分支，失败且无配置 ⇒ ERROR「无可回退…不回退」return false；JSON 分支改为 if(!entry_loaded) 单一出口（entry_label/entry_note 区分「遗留入口」与「受控回退」）；旧 entry 字符串的两处引用（台账基线比对、退出汇总行）改用 entry_label
- examples/model/CMakeLists.txt：末尾纯追加 target_sources(model PRIVATE run/v3_entry_decision.cpp)，未改上方源列表/链接面
- docs/开发手册/ai/neural_network/v3/demo.md：§3.1 第 1 条标注「本节描述 examples/yolov8_demo，examples/model 自 T5-C 起为 ONNX 优先，权威段见 §16」；新增 §16「examples/model 的 v3 推理入口判定（T5-C：ONNX 优先 + 受控回退）」——三种组合优先级表、受控回退三态表（成功/失败有配置/失败无配置）、日志齐全性、易错点、四条实测取证表，并写明 v3 训练产物无需 _config.json

## 关键决策
- 判定抽成独立纯函数（examples/model/run/v3_entry_decision.{h,cpp}），生产代码真实调用、探针可单编译同一 TU：满足「优先级只有 1 处」，避免实现轮再写一份探针逻辑
- ONNX 候选按 _best/无后缀/_final 扫描（与 ModelManager::resolve_model_file 同序），但实际打开文件仍由 ModelManager 解析：判定只做存在性检查，不会与运行期路径分叉
- 回退只在「ONNX 失败 且 legacy_cfg_present」成立时发生，且先打 ERROR（原因+未识别节点）再打 WARN（已回退）；无配置时同一分支走 ERROR+return false——两条回退条件共用一个判据，不另写第二处
- JSON 分支保留原有整段代码（Parse→lower_json→v1 DAG→CheckpointIO→WeightBundle），只用 if(!entry_loaded) 统一入口，entry_note 区分「ONNX 缺失 ⇒ 遗留入口」与「ONNX 失败 ⇒ 受控回退」
- 行为取证走无头 CLI（--camera 9 强制无相机 ⇒ 确定性合成输入 3 帧），比另写探针更接近交付路径；三条合成目录覆盖「仅配置」「空目录」「ONNX 必失败且无配置」，跑完即删避免污染交付 exe 的 --list-models
- demo.md 的 §3.1 属 examples/yolov8_demo 口径，未改该程序故不篡改其文档，改为标注范围 + 新增 §16 作为 examples/model 的权威段

## 验证方式与结果
构建（build 工具，构建前查得仅 vctip 无 msbuild/cl/link/cmake）：cmake --build build --config Release --target model ⇒ 成功，末行 model.vcxproj -> E:\文档\work_space\C++\My_lib\build\bin\Release\model\model.exe，编译日志含新 TU「v3_entry_decision.cpp」与「inference_v3_run.cpp」；新增告警仅 C4530（工程级 /EHsc 既有）与 onnx_proto.h 既有 C4244 模板告警，无新错误。行为取证（build\bin\Release\model\model.exe --infer --engine v3 --camera 9，--camera 9 强制「本次无相机 ⇒ 确定性合成输入」3 帧无人值守）：①yolov8n-office（仅 .onnx）⇒ 入口判定 onnx（依据「ONNX 存在且无 _config.json ⇒ ONNX 主路径」）、入口=onnx、plan_hash=994217e5d4df800d、权重回填 nodes_bound=23、校验和「样本=3 与台账基线一致=3/3」=0x12695833469466058055（与 T9 台账同值 ⇒ 改后与改前逐位一致）；②yolov8n-office-old（三件套齐全）⇒ 入口判定 onnx（依据「ONNX 与 _config.json 同时存在 ⇒ 按 ONNX 优先」）、ONNX 失败 ERROR V3C1021「节点属于自定义算子域 mylib」+ 未识别节点 op_0(conv2d)、WARN「受控回退: ONNX lowering 失败（原因…）且 …_config.json 存在 ⇒ 回退 JSON 旧版路径」、入口=json（旧版兼容/遗留）operators=37、JSON 帧校验和 0x16395558381906335156（与 §3.1 T9 台账同值）；③t5c-bad-onnx（ONNX 存在且 lowering 必失败、无配置，合成目录）⇒ ERROR「无可回退的 JSON 旧版配置（…不存在）⇒ 不回退，本次按确定性失败处理」；④t5c-cfg-only（仅配置，合成目录）⇒ 入口判定 json（遗留）、随后 ERR 旧版 ONNX 权重缺失（入口判定本身正确）；⑤t5c-none（空目录，合成目录）⇒ 入口判定 none + 两行分别列出候选一(ONNX)/候选二(旧版配置)路径后失败；⑥yolov8n-pose-关键点-框选（仅 .onnx）⇒ 入口 onnx、IR nodes=38 outputs=2、多任务七步管线、运行结束。三个合成目录跑完即删除，日志留 build\t5c_evidence\{office_onnx,old_both,cfgonly,none,no_fallback,pose_onnx}.log。静态核对：decide_v3_entry 定义 1 处（v3_entry_decision.cpp:19）、生产调用 1 处（inference_v3_run.cpp:519），examples/model 内 has_legacy_cfg 与「存在 ⇒ JSON」0 命中、「入口自动判定」0 命中；注释禁令自查：两个新文件 tick/反引号 0、** 0、围栏 0，inference_v3_run.cpp 的 2 处 ** 均为既有字符串字面量（如「**本次无相机**」）不在注释；git 足迹扫描（examples/docs/include/src/tests 中 11:20 之后修改）恰为 5 个文件：examples/model/{CMakeLists.txt, run/inference_v3_run.cpp, run/v3_entry_decision.cpp, run/v3_entry_decision.h}、docs/开发手册/ai/neural_network/v3/demo.md；v3 库 git diff 的 24 个文件 mtime 全在 12-12 16:10 之前（并行任务既有脏树，本轮 0 行）；v1/v2 推理路径 examples/model/run/inference_v1v2.cpp 无 diff；training/loss/versioning/data numstat 仍为 7/1 与 29/22（与 T5-B 基线逐字一致）。

## 未完成项
- examples/yolov8_demo 的入口判定仍是旧口径（存在 _config.json ⇒ JSON）：本轮范围只允许改 examples/model，故 demo.md §3.1 只能标注差异并登记为后续同步项，两程序口径暂不一致
- v3 推理失败不回传退出码：examples/model/run/start_inference.cpp 以 (void)run_v3_demo(opt) 丢弃返回值（改前同形），实测 t5c-none/t5c-bad-onnx 的 exit code 仍为 0；本轮未改（会牵动菜单路径与 CLI 退出码语义）
- 未跑任何 test_ 目标与 examples 聚合构建：本轮零库改动（v3 库/inference_v1v2.cpp 均无 diff），受影响面只有 model exe；位级等价由 office 帧校验和 3/3 命中 T9 台账代替

## 遗留风险
- examples/yolov8_demo 与 examples/model 入口口径已分叉：若用户后续只用 run_yolov8 验证「ONNX 优先」，会看到旧语义（存在配置即 JSON），属两程序不一致而非本轮回归
- v3 推理失败不进退出码（start_inference.cpp 的 (void) 丢弃返回值）：脚本无法据 exit code 判失败，只能靠日志；本轮未动，登记待裁定
- ONNX 优先后，三件套齐全的旧模型目录（yolov8n-office-old）每次启动都会先做一次注定失败的 ONNX lowering（本机实测毫秒级、随后 WARN 回退）：这是「优先」的代价，若旧模型目录多会累计日志噪音，需按「ONNX 修复后应回到主路径」推进而不是长期依赖回退
- examples/model 整目录未纳入 git 跟踪（git status 仍为 ?? examples/model/），本轮 5 个文件的 diff 无 git 基线，只能靠 mtime 足迹与 numstat 基线间接证明

## 下一步建议
质量轮独立复跑：①查进程后 cmake --build build --config Release --target model；②用同一组 --infer --engine v3 --camera 9 命令复跑 office / office-old / 合成三组合（合成目录按 checkpoint 命令重建：res\models\t5c-cfg-only 放 <名>_config.json、t5c-bad-onnx 放 office-old 的 .onnx、t5c-none 空目录），核对四条判定与两条回退文案；③核对 office 校验和 0x12695833469466058055 与 old 的 0x16395558381906335156 是否仍命中台账；④grep 确认 decide_v3_entry 定义 1 处/调用 1 处、旧文案 0 命中；⑤复核 v3 库与 inference_v1v2.cpp 无本轮改动、demo.md §16 与 §3.1 差异标注存在。
