# T5-C-v3-infer-onnx-priority-质量轮

生成时间：2026-12-13T03:38:25.365Z
> 会话：s-2b3994ab7c

## 本轮目标
只读独立验收 T5-C（examples/model v3 推理入口 ONNX 优先 + 单条受控回退）：回读源码/规范/方案/手册，独立重建模型程序并跑判定矩阵，核对台账读数与禁区足迹；并按用户质疑独立判定 office ONNX 加载是否走 v1 识别器桥接。

## 变更文件
- build\t5c_qr_evidence\：office_onnx.log、office_onnx_after_rebuild.log、old_both.log、no_fallback.log、no_fallback_std.log、cfgonly.log、none.log、absent.log、collide.log、make_std_min.py（仅取证/构造输入）
- build\bin\Release\model\res\models\t5c-{bad-onnx,cfg-only,none,collide,std-min} 临时判定目录（用后已全部删除；--list-models 复核仅剩 3 个真实模型）
- 未修改任何源码/测试/CMake/手册；仅删除 model 的 v3_entry_decision.obj/inference_v3_run.obj 后强制重编以独立验证编译面

## 关键决策
- 结论：通过（0 阻塞，5 条非阻塞注记）
- office = 外部 PyTorch 2.9.1 导出的 Ultralytics 形态标准 ONNX（非 v3/T4 自产）；其成功只证明「v3 matcher + 内置规则可加载 Ultralytics 形态标准图」，不证明 v3 训练产物可经 demo 加载
- old = producer=mylib_neural_network 的自定义域旧图；V3C1021 拒绝后 WARN 受控回退 JSON 是设计行为
- 无 v1 识别器桥接：v3 前端无 recognizer 调用、无 ultralytics_recognizer 日志前缀、office 无 DAG/CheckpointIO 行；四处 include 为死 include
- ONNX 规则是 Ultralytics YOLOv8 形态专用（非通用标准 ONNX）；最小 Conv+Relu 标准图实测 V3C1021
- old 模型每次启动多一次注定失败的 ONNX lowering：实测 26-28 ms，可接受；2×ERROR+1×WARN 噪音建议降级或一次性提示

## 验证方式与结果
【构建】构建前 msbuild/cl/link/cmake 0 个（仅 vctip）。A：cmake --build build --config Release --target model ⇒ model.vcxproj -> build\\bin\\Release\\model\\model.exe（6294528 B，11:31:37；随后删两个 obj 强制重编，11:37:05 同尺寸，输出含 inference_v3_run.cpp / v3_entry_decision.cpp 编译行，告警仅既有 C4530 + onnx_proto.h C4244）。B 判定矩阵（--infer --engine v3 --camera 9，exe 目录 res/models）：①yolov8n-office（仅 .onnx）⇒ 入口判定 onnx、入口=onnx、源图 262/消费 262/未识别 0、IR nodes=37、plan_hash=994217e5d4df800d、权重 nodes_bound=23、校验和 0x12695833469466058055 与台账一致=3/3（重建后复跑同值）；②office-old（三件套）⇒ 入口判定 onnx（依据「同时存在 ⇒ ONNX 优先」）→ ERROR V3C1021 自定义域 mylib + 未识别 op_0(conv2d) → WARN 受控回退 → 入口=json（遗留）operators=37、plan_hash 同值、JSON 权重帧校验和 0x16395558381906335156（=T9 台账），submitted=3/completed=3；③ONNX 必失败+无配置：两套合成资产（old 的 .onnx 改名无配置 202ms；自建标准域 Conv+Relu 最小 ONNX 171ms）均 ERROR「无可回退…⇒ 不回退」并 return false；④仅 _config.json ⇒ 入口判定 json（遗留）、operators=37、随后确定性报「旧版 ONNX 权重缺失」；⑤空目录 ⇒ 入口判定 none + 两行候选一(ONNX)/候选二(旧版配置) 路径；真正不存在的目录名 ⇒ CLI 前置守卫「模型不存在…--list-models」exit 2（未进 decide）；⑥a.onnx 与 a_best.onnx 并存 ⇒ 选中 _best 且日志写明路径。【台账】office plan_hash/校验和与 demo.md §3.1/§10/§13 T9 基线同值；old plan_hash 同值、JSON 校验和与 §3.1 T9 同值；old 的 JSON 链路仍出 3 帧结果（旧版权重包 nodes=37 tensors=354 elems=3173072）。【静态】decide_v3_entry 全仓定义 1 处（v3_entry_decision.cpp:19）+ 声明 1 处 + 生产调用 1 处（inference_v3_run.cpp:519），无探针副本；has_legacy_cfg 与旧「入口自动判定」0 命中；新判定/日志/回退全在独立 TU 且生产真实调用；新文件注释 **/反引号/围栏/emoji=0；CMake 末尾 90-92 行独立追加块（T5-B 85-88 保留；examples/model 整体未跟踪，删除行 0 无 git 基线可证）。【禁区】v3 库 86 个文件中无 11:20 之后修改（本轮 0 行）；仅 trainer.cpp/h mtime 10:56（T5-B 轮）与 train_plan/runner 12-12 16:10:35-41 超出字面 cutoff，均非本轮；inference_v1v2.cpp mtime 12-12 15:04 未动；git diff --numstat 仍 dag_trainer.h 7/1、dag_trainer.cpp 29/22，loss/versioning/data 0；顶层 CMakeLists 11-28、cmake/ 最新 12-11 16:10。【手册】§16 优先级表/回退三态表/日志齐全性与代码逐条一致；§3.1 第 1 条已标注 yolov8_demo 口径 + 指向 §16；写明 v3 训练产物无需 _config.json；但 §16 脚注称「无配置不回退分支无法触发、本轮只做静态核对」与实现轮③及本轮实测不符（已用合成资产触发）。【用户质疑专项】office 加载链：main.cpp:42 → command_parser.cpp execute:958/case run:993/start_inference:1007 → start_inference.cpp:154/162 → inference_v3_run.cpp run_v3_demo:450 → decide_v3_entry:519 → lower_onnx_file:547 → frontend_onnx.cpp:357/365 parse_from_file → lower_onnx_model:240 → match_onnx_model(matcher.cpp:2878):251 → check_expand_rules:263 → compile::lower_network_config:270；运行时特征行「入口=onnx：… 源图节点 262、被规则消费 262、未识别 0；IR nodes=37」属 v3 frontend diag，v1 识别器行带「ultralytics_recognizer:」前缀，全部 9 份日志 0 命中；v3 前端源码无 recognizer 调用（全仓调用点仅 v1v2.cpp:878/896、yolov8_demo/run_yolov8.cpp:1475/1493、tests），office 日志无 CheckpointIO/DAG 行（old 的 JSON 分支才有「旧版权重包」）。office ONNX 元数据 producer=pytorch 2.9.1、opset 12、262 节点全标准域（Conv64/Sigmoid58/Mul60/Split8/Add9/Concat17/MaxPool3/Constant22/Resize2/Reshape8/Transpose2/Softmax1/Shape1/Gather1/Div2/Slice2/Sub2）⇒ 外部 PyTorch/Ultralytics 标准导出，非 v3/T4 自产；old 为 producer=mylib_neural_network、全部 37 节点域 mylib（c2f/sppf/detect_head 等自定义域）。规则面：builtin_rules.cpp:318-346 只登记 conv2d/batch_norm/silu/concat/upsample + c2f(要求 Split(2))/sppf(要求 MaxPool 三连)/detect_head(3 尺度 cls/reg + DFL anchor=arange)；matcher 对「无 BN」的官方导出在 :790-799 合成恒等 BN，DFL 后 dist2bbox 解码段（Shape/Gather/Slice/Sub/Div/Mul/Concat/Constant）按官方 exporter 集合吸收为常量（:77-86、:905-935）。自建最小标准域 Conv+Relu ONNX ⇒ V3C1021「顶层的 Relu 不属于任何已登记形态（支持面：yolov8 检测系列的 Conv/SiLU/Split/Concat/Add/MaxPool/Resize + detect 头）」⇒ 非 Ultralytics 标准图确定性失败。结论：v3 自有 matcher + Ultralytics 形态规则，无 v1 识别器桥接、无按模型名路由（唯一 model 名特判在 inference_v3_run.cpp:1037，仅台账校验和比对，不参与加载）。【风险读数】old 每次启动注定失败的 ONNX lowering 实测 26/27/28 ms（3 次，入口判定行→lowering 失败行），伴随 2×ERROR + 1×WARN；进程总时长 1.6-1.8 s，可接受但 ERROR 级噪音语义偏重。【非阻塞】死 include：inference_v3_run.cpp:67-68、inference_v3_stage.cpp:66-67、run_common.cpp:64-65、start_inference.cpp:65-66（run_menu.cpp:68 同）引入 ultralytics_recognizer.h/onnx_network_config.h，四处 0 符号使用；v3 推理失败不回传退出码（start_inference.cpp:162 (void)run_v3_demo ⇒ 失败用例 exit 0，改前既有）；「旧文案 grep 0」字面不成立（新 reason 文本含该子串 2 处）；CMake 纯追加与 inference_v3_run.cpp 逐行 diff 因 examples/model 未跟踪无法机械证明。

## 未完成项
- v3 自产 save_onnx 产物（<name>.onnx + class_name.txt，无 _config.json）尚未经 demo 推理入口端到端加载；目前仅 T5-B 库侧 lower_onnx_file→compile→bind_frontend_weights→前向 max_abs=0 证据（office 是外部 PyTorch 导出，old 是自定义域旧导出，均不可代替）
- CLI 退出码未回传 v3 推理失败（失败用例 exit 0）；缺目录名的 none 分支被 command_parser 前置守卫拦截（exit 2，不打印两候选）
- demo.md §16 脚注（无配置不回退分支只做静态核对）已过时，且 office 证据行未标注「外部 PyTorch 导出」来源
- v3 前端四处死 include（v1 识别器/onnx_network_config）未清理，易误读为桥接

## 遗留风险
- CLI exit 0 使脚本无法据返回值判 v3 推理失败，只能查日志（既有缺陷，非本轮引入）
- demo.md §16 脚注与 office 来源标注不准确，可能误导后续把外部模型当自产证据
- examples/yolov8_demo 仍为旧口径，若用它验证「ONNX 优先」会看到旧语义（已在 §3.1/§16 登记范围差异）
- 旧模型目录长期依赖回退会把 2×ERROR 训练成噪音；ONNX 标准域修复后应回主路径
- examples/model 未纳入 git，CMake 纯追加/逐行 diff 只能靠 mtime 与内容检查

## 下一步建议
T5-C 本体（优先级/回退/不静默/读数回归/C9）判通过，可进入 T6；父会话按需裁定是否补 ① run_v3_demo 返回值→CLI exit code ② demo.md §16 脚注与 office 来源标注 ③ 清理死 include ④ 用 T5-B save_onnx 产物补一次 demo 端到端加载。
