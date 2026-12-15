# T5-B-model-train-engine-实现轮

生成时间：2026-12-13T03:09:45.328Z
> 会话：s-2b3994ab7c

## 本轮目标
在 examples/model 交付程序把训练引擎做成 v1|v3 并排可选（照推理界面五件套：枚举+状态行+子菜单+selected_id 分支+单一路由分发+LOG_INFO 回显），v3 训练产物 ONNX-only（<name>.onnx + class_name.txt，不写 _config.json），v1 训练路径与三件套产物逐字不变；为 v3 Trainer 补最小 ONNX 导出入口并配 test_ 用例。

## 变更文件
- examples/model/app_config.h：新增 DemoTrainEngine{V1,V3}（注释写明 v1 冻结/仅作数据导出与功能基线、v3 为新训练后端）、TrainAppConfig::train_engine（缺省 V1）、demo_train_engine_name 声明
- examples/model/app_config.cpp：demo_train_engine_name 实现（V1/V3/Unknown）
- examples/model/ui/train_menu.cpp：训练子菜单状态行追加 ' | 训练引擎: V1|V3'
- examples/model/ui/train_config_menu.cpp：新增第 19 项「训练引擎 (Train Engine)」子菜单（V1/V3 + [返回]，[已选] 标记，选中 LOG_INFO 回显并写回 app_cfg），1..18 编号与语义不变
- examples/model/train/start_training.cpp：原 training_body 原样改名为 training_body_v1（参数/顺序/日志零改动），新增单一路由分发 training_body（train_engine==V3 → run_training_v3，其余 → training_body_v1）
- examples/model/train/train_v3.h/.cpp（新增，248 行）：v3 训练体（网络解析同 v1 优先级但独立实现以冻结 v1；DatasetRegistry 建数据集；class_name.txt 同格式；TrainOptions 映射；Trainer::fit；Trainer::save_onnx 导出 <name>.onnx；不写 _config.json；日志「产物: ONNX-only」）
- examples/model/CMakeLists.txt：末尾纯追加 target_sources(model PRIVATE train/train_v3.cpp) + target_link_libraries(model PRIVATE mylib_ai_neural_network_v3_train)（上方源列表/链接面未改）
- include/AI/neural_network/v3/train/trainer.h：新增 kErrTrainerExport=V3TR1027、save_onnx(path, opts, report) 声明（frontend::OnnxExportOptions/Report 仅前置声明）、成员 Ir export_ir_
- src/AI/neural_network/v3/train/trainer.cpp：装配期留存同一份结构 IR（compile_train 之前 export_ir_=ir）；实现 save_onnx（权重=训练计划前向节点的 parameters()+BN running 统计递归序；只导前向节点；底层 V3C* 消息加 V3TR1027 前缀）
- tests/ai/neural_network/v3/test_trainer_onnx_export.cpp（新增，428 行，debug::test，2 用例）：① 1 epoch 训练→ONNX-only 产物清单→lower_onnx_file→compile→bind_frontend_weights→前向对拍；② 导出写盘失败确定性 V3TR1027
- tests/ai/neural_network/CMakeLists.txt：末尾纯追加 test_trainer_onnx_export 目标并 add_test（TIMEOUT 300）
- docs/开发手册/ai/neural_network/v3/demo.md：新增 §15「model 交付程序的训练引擎 v1|v3（T5-B）」——含「v1 训练冻结（唯一权威处）」段、界面三处接线、映射表、产物口径、错误码、取证读数
- docs/开发手册/ai/neural_network/v3/train.md：§13.7 错误码新增 V3TR1027 行；§13.9 新增 save_onnx 出口口径与取证

## 关键决策
- 界面五件套照抄推理界面（用户裁定 #2：属 v1 形制且在 v3 下成立）；产物与加载路径贴 v3 原生（ONNX-only、无 _config.json、走 T4 标准域导出链路）
- v3 导出入口放在 Trainer（save_onnx）而不是 demo 侧另拼 IR/plan：结构必须与训练计划同源，demo 侧重建 IR 会出现两份编译与命名分裂风险；trainer.h 只用前置声明引入 frontend 两个结构，不把 export_ir.h 拖进生产包含树
- app 配置 → TrainOptions 映射表：epochs→epochs；batch_size→batch_size；optimizer→optimizer；learning_rate→lr（起点 sample_scope_train_config()，默认 0.02 被覆盖）；weight_decay→weight_decay；lr_scheduler_type→lr_scheduler_type；warmup_epochs/warmup_lr/final_lr→同名字段；log_every→log_every；save_every→save_every；checkpoint_dir→checkpoint_dir；val_interval>0→evaluate_val；gpu_backend→device（一期固定 CPU，选 GPU 只告警）；momentum/max_grad_norm/seed 沿用缺省 0.937/10.0/42（demo 无对应项，不另造开关）
- 网络解析优先级在 train_v3.cpp 独立实现（文件>显式预设>model_name 匹配>默认预设），不抽公共函数：抽公共必然改 v1 训练体，违反 v1 冻结
- v3 训练一期固定 CPU；选 GPU 只告警不静默换设备（GPU 训练属 T8）
- examples/model/CMakeLists.txt 用末尾纯追加的 target_sources/target_link_libraries，未改上方源列表与链接面（满足「末尾纯追加」口径）
- 测试小网改用前端可识别的 CBS（conv→bn→silu）+ detect_head：裸 conv 顶层节点不被 v3 ONNX matcher 识别（既有支持面边界，非本轮引入）；前向对拍前把训练计划算子整表置 eval，使 BN 用训练后的 running 统计，与回读 plan（infer 变体）同口径
- 新错误码 V3TR1027（导出失败）单列而不复用 V3TR1021/1025，码表与手册 §13.7 同轮更新

## 验证方式与结果
构建（build 工具，禁止 pwsh 里直调 cmake）：cmake --build build --config Release --target model → 通过（model.vcxproj -> build\bin\Release\model\model.exe，含 train_v3.cpp 编译与 v3_train 链接）；cmake --build build --config Release --target test_trainer_onnx_export → 通过；重建既有回归目标 test_v3_trainer/test_train_plan/test_train_session/test_train_loss_bridge → 通过。ctest -C Release 锚定 6 项 100% passed（test_onnx_roundtrip 0.61s、test_train_plan、test_train_session、test_train_loss_bridge、test_v3_trainer、test_trainer_onnx_export 0.14s）。证据 C 实跑：test_trainer_onnx_export 2/2 PASS——合成 CBS 小网（画布 64/stride 4,8,16/nc=2/reg_max=16）+ 合成数据集 max_train_samples=8、batch=4、1 epoch（train_loss=25.0118，batches=2，steps=2）⇒ 目录清单 class_name.txt + t5b_synth_det.onnx（21667 B，无 _config.json）；export report nodes=37 initializers=41 elements=3902 outputs=1 custom_nodes=0 ir_hash=b432250202e3a2f1；lower_onnx_file→compile→bind_frontend_weights 回读前向与训练计划（同权重、eval 语义）len=22176、max_abs=0（逐位相同）；写盘失败路径消息 V3TR1027 …（V3C1033）。证据 B v1 冻结：git diff --numstat 对 src|include/AI/neural_network/training、loss、versioning、data 仍为 7/1 与 29/22（与 T5 decouple 检查点基线逐字一致，本轮 0 行新增）；start_training.cpp 内 train_engine 仅 1 处（分发条件），v1 体只有函数签名行变化。证据 D 静态核对 grep：DemoTrainEngine 枚举 1 处(app_config.h:59)、train_engine 字段 1 处(:126)、demo_train_engine_name 声明/实现各 1 处、状态行 1 处(train_menu.cpp:55)、第 19 项 1 处(train_config_menu.cpp:105)+分支 1 处(:308)、单一分发 1 处(start_training.cpp:329-333)；手册 demo.md 已写「v1 训练冻结（唯一权威处）」与 v1|v3 选择说明。证据 E：本轮改动路径＝examples/model/{app_config.h,app_config.cpp,CMakeLists.txt,ui/train_menu.cpp,ui/train_config_menu.cpp,train/start_training.cpp,train/train_v3.h,train/train_v3.cpp}、include/AI/neural_network/v3/train/trainer.h、src/AI/neural_network/v3/train/trainer.cpp、tests/ai/neural_network/v3/test_trainer_onnx_export.cpp、tests/ai/neural_network/CMakeLists.txt、docs/开发手册/ai/neural_network/v3/{demo.md,train.md}。注释禁令自查：新增/变更 .h/.cpp 中 ** 仅命中 Doxygen /** 头注与 char** argv（既有风格），反引号 0、emoji 0。

## 未完成项
- demo 的 v3 训练体未做无头实跑：--train 命令行没有「训练引擎」开关（本轮未改 cli/command_parser.cpp，避免扩大范围），菜单路径需交互，故 demo 侧只有编译通过 + 静态接线证据；闭环实跑证据由库侧 test_trainer_onnx_export 覆盖（它与 train_v3.cpp 的映射表逐项同源但非同一份代码）
- 未用真实 det 数据集跑 demo 的 v3 路径做端到端（现有真实数据集资产回归在 test_v3_trainer，本轮未新增真实数据训练）
- examples 聚合目标（§4.6）未全量重编：只定向构建 model 与受影响 tests，其他 examples 未动

## 遗留风险
- demo 的 v3 训练体只有编译 + 静态证据，无交互/无头实跑：若其配置映射在实际数据集上出现运行期失败（如 val_interval 默认 10 但数据集无 val 划分、batch_size 与样本数关系），要等 T6 或人工菜单验收才能暴露
- save_onnx 依赖「计划前向节点名 == 结构 IR canonical 节点名」；当前 Trainer 未注册融合规则（plan.fusions 空）故成立，若未来 trainer 侧启用 enable_fusion，导出会因权重键缺失确定性失败（V3TR1027）而不是静默错权重——需在启用融合时同步改导出键映射
- v3 训练 lr 直接取 demo 的 learning_rate（缺省 0.01），而 sample 口径标定推荐 0.02；同 lr 下 v3 收敛会慢于标定值，属调用方配置语义，未做隐式缩放（已在代码注释与手册写明）
- 工作树本身为 500+ 行脏状态（多任务并行产物），examples/model 整体未跟踪，git 无法给出本轮的逐文件 diff；v1 冻结的客观证据只有 training/loss/versioning/data 的 numstat 与 T5 检查点基线一致（7/1、29/22）

## 下一步建议
质量轮独立复跑：① cmake --build build --config Release --target model 与 test_trainer_onnx_export；② ctest 锚定 6 项；③ grep 五件套各 1 处 + 手册 §15/§13.9 存在；④ 核对 start_training.cpp 的 v1 体是否逐字未变（与改前快照比对）与 train_v3.cpp 无 _config.json 写入；⑤ 复核 save_onnx 的权重键与 export_ir 的 canonical 节点名一致性风险（若 Trainer 未来启用 fusion，plan 名与 IR 名会分裂）。
