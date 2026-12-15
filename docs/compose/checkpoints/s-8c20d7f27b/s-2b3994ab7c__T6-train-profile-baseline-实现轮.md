# T6-train-profile-baseline-实现轮

生成时间：2026-12-13T05:18:26.571Z
> 会话：s-2b3994ab7c

## 本轮目标
把 v3 调试层接进训练路径（五阶段 + 逐前向/反向节点打点，产物独立、关闭态零开销、on/off 位级相同并进 ctest），并出同机三臂训练基线（v1 CPU / v1 DX12 / v3 CPU）、X4（driver vs pool）、X6（det 深拷贝）读数与 D 项（v3 训练体自产 ONNX-only 模型被 v3 推理端到端加载）。

## 变更文件
- include/AI/neural_network/v3/train/train_profile.h（新增）：训练调试层头，开关复用 MYLIB_V3_PROFILE（不新增开关），产物独立 v3_train_profile.{csv,stages.csv,json}，schema v3-train-profile/1，冻结 10 字段节点行 + 5 字段阶段行；V3TPROF_* 宏在关闭态展开为 (void)0（实参预处理期丢弃）
- src/AI/neural_network/v3/train/train_profile.cpp（新增）：阶段累加与逐节点采样（互斥量保护，pool 线程安全）、CSV 与 JSON 同源同一格式化函数、退出期只走 C stdio、flush_now 幂等
- src/AI/neural_network/v3/run/train_session.cpp：加 include + 三处插桩——forward_driver 逐节点、forward_pool 池任务内逐节点（并发度=同波次宽度）、backward 逐节点（grad_bytes=gin 总字节）
- src/AI/neural_network/v3/train/trainer.cpp：加 include + 五阶段计时（data/forward/loss/backward/step）与每样本上下文 V3TPROF_CONTEXT(epoch,batch,step=session forward_calls)
- src/AI/neural_network/CMakeLists.txt：末尾纯追加 target_sources(mylib_ai_neural_network_v3_train PRIVATE v3/train/train_profile.cpp)（既有 mylib_add_library 块未改）
- tests/ai/neural_network/v3/test_v3_train_profile.cpp（新增）：同一源文件两 target —— 镜像开态（7 个 v3/train TU 按 MYLIB_V3_PROFILE=1 编译，照 t10_pose_prof 的 COMPILE_DEFS 先例）与生产关态；断言字段表/键序冻结、前向行数=调用数×计划前向节点数（逐 step 亦检）、阶段 nodes 列=节点行数、阶段总时长≥节点墙钟和、反向行在 backward_order 内且 grad_bytes 非零、同 seed 有层/无层逐位相同并打印 fnv1a64 指纹
- tests/ai/neural_network/CMakeLists.txt：末尾纯追加 test_v3_train_profile / test_v3_train_profile_off / bench_train_baseline 三个目标与 add_test
- tests/ai/neural_network/v3/bench_train_baseline.cpp（新增）：固定协议的基线 bench（probe/v1cpu/v1dx12/v3cpu/v3pool/copies/selfprod 七模式），v1 臂用 Dataset 子集包装器把同一批 128 张交给 DAGTrainer
- docs/开发手册/ai/neural_network/v3/executor.md：新增 §10.4（阶段定义表、节点/阶段字段表、开关与产物、关闭态零开销检索实测、两条 ctest 与位级指纹、合成网阶段读数、易错点）
- docs/开发手册/ai/neural_network/v3/train.md：新增 §13.10（调试层取数口径、自产模型闭环证据链、画布与 stride 易错点）
- examples/model/res/models/t6-selfprod/{class_name.txt,t6-selfprod.onnx}（新增产物，24599B，无 _config.json）：由 bench selfprod 模式用 v3::train::Trainer 训练 4 张真实图（640 画布、batch 2、1 epoch、标准 stride 8/16/32）后 save_onnx 导出

## 关键决策
- 【测量协议（固定，T7/T8 沿用；改则须在本检查点追加偏差说明）】数据集 examples/model/res/datasets/weeds-and-crop-detection-v20v1iyolov8（instances.json + images，真实 jpg/标注；load_coco 报告 2721 张、train 1914/val 545/test 262）；取样 = Dataset::indices_by_split("train") 的**前 128 个**，顺序即数据集内部样本序，不洗牌；img_size=640、batch=4、seed=42、epochs=1；网络 = yolov8n 预设（AI/neural_network/config/yolov8_presets.h 的 YOLOV8N_JSON，与 examples/model 的 MODEL_PRESETS[0] 同一字符串），operator_fusion=false（训练态不融合），detect_head num_classes 显式钉为数据集类别数 2（预设是 auto）；epoch 墙钟含数据加载（v1 的 DataLoader 预加载、v3 的逐样本 get）；读数 = 总时长/样本数（ms/图）与 s/epoch，3 次原始值 + 中位 + 极差；三臂 = v1 CPU（compute_device::CPU）、v1 DX12（compute_device::RHI，本轮不可用）、v3 CPU（TrainExecMode::driver）；v3 臂运行前按 test_train_session 配方初始化 runtime 池（交付程序启动即初始化，否则 v3 跑在无池形态、pool 形态直接 V3TR1010）
- 【协议偏差（必须随读数一起引用）】①v1 的批序由 v1 DataLoader 固定 shuffle=true（dag_trainer.cpp:677，v1 冻结无开关）⇒ v1 臂 shuffle=true，v3 臂按协议 shuffle=false；批序不影响单图耗时口径。②v1 DX12 臂不可用（见未完成项）。③Python 对照不做同机复现，只引用用户口径（4s/轮、8 批 90 张 ≈44ms/图，来源=用户 2026-12-12 读数），本轮读数不与它相除/相减
- 【基线结论（本轮实测）】v1 CPU 中位 371.393 s/epoch（2901.51 ms/图，极差 1.3%）、v3 CPU 中位 436.732 s/epoch（3411.97 ms/图，极差 0.9%）⇒ v3/v1 = 1.176×，v3 比 v1 CPU 慢 17.6%；两臂 loss 各自逐次完全相同（v1 36.0795、v3 36.2248），1 epoch 不构成收敛/效果证据，本轮不作效果门
- 【调试层设计】训练调试层单独成 TU（v3/train/train_profile.*）而不是往推理 profile_layer 里加段：推理 13 字段 schema 冻结，独立 TU 让「关闭态整段 #if 剔除」与「产物独立」同时结构性成立；开关仍是同一个 MYLIB_V3_PROFILE（不新增 CMake option/-D/缓存变量）；产物 v3_train_profile.csv / _stages.csv / .json，schema v3-train-profile/1；阶段固定 5 条 data/forward/loss/backward/step，节点行 10 字段 phase/epoch/batch/step/node/op_key/wall_ms/concurrency/tasks/grad_bytes；阶段行的 nodes 列由节点行累加（唯一事实源）
- 【开态取证手段】不靠改生产头把 MYLIB_V3_PROFILE 置 1，而是照 t10_pose_prof 的先例用一个 target 级 COMPILE_DEFS MYLIB_V3_PROFILE=1 的镜像 target（把 v3/train 的 7 个 TU 与用例一起重编）；生产库保持 Release 缺省关，于是「关态零开销」与「开态位级相同」可同轮取证（两个 exe 的 fnv1a64 指纹同为 13099571715898345582）
- 【X6 结论】每样本 3 处 det 级深拷贝 = TrainSession::forward 把 det 槽拷进返回向量 / Trainer::forward_det 再拷一次 / LossBridge::step_sample 的 dpred.assign+clean_grad_slot；det=554400 元素（2.11MB），单次 Tensor 拷贝 0.303ms、dpred 拷贝 0.286ms ⇒ 每样本 0.892ms、128 张 114.1ms = v3 epoch 的 0.026% ⇒ 不是热点，T7 不必优先；另有一处第 4 拷贝（Yolov8Loss::gradient 返回值），已登记
- 【X4 判定方向】pool 形态单轮 >9 分钟未完成（driver 7.3 分钟/轮，进程 CPU 852s、峰值 WS 935MB）⇒ 数据不支持保留，按 T6 门应删；本轮到点未删，作为下一轮第一动作（见未完成项）
- 【D 项实现与口径】自产模型必须与推理端同画布同 stride：examples/model 的 v3 推理按 640 输入，故训练画布必须 640；det 头 strides 必须标准 8/16/32（4/8/16 的 scale_sizes 不随 ONNX 往返，回读后按标准 stride 重算 ⇒ 后处理确定性 V3P1001）；产物 24599B、nodes=41 init=47 elems=4518 custom=0、无 _config.json；推理端跑通且无后处理失败（校验和 0x10721701973643881802）
- 【零开销证据口径】训练 schema 串集合固定 5 个（schema id + 两个 CSV 名 + JSON 名 + 汇总行前缀），检索=按字节抽 ASCII 与 UTF-16 可打印串（等价 strings，不依赖 dumpbin）；灵敏度对照用同静态库 trainer.obj 的 V3TR1027（命中 2）与镜像开态产物（5/8 命中）
- 【git 足迹】工作树本身有并行任务的既有脏状态（500+ 项），本轮 10 个代码/文档路径 + 1 个产物目录逐条核对；v1 冻结路径 numstat 仅既有 dag_trainer.cpp 29/22，与本轮无关

## 验证方式与结果
构建（build 工具；构建前查得仅 vctip 无 msbuild/cl/link/cmake）：cmake --build build --config Release --target test_v3_train_profile test_v3_train_profile_off、再 bench_train_baseline ⇒ 均成功（仅既有 C4530/C4240 告警）。ctest -C Release -R "^test_v3_train_profile" ⇒ 2/2 Passed（test_v3_train_profile 0.18s、test_v3_train_profile_off 0.15s）。【A 零开销】Release 生产 obj build/src/AI/neural_network/mylib_ai_neural_network_v3_train.dir/Release/train_profile.obj 对 5 个训练 schema 串（v3-train-profile/1、v3_train_profile.csv、v3_train_profile_stages.csv、v3_train_profile.json、[v3-train-profile] nodes=）0 命中；关态 exe test_v3_train_profile_off.exe 0 命中；灵敏度对照：同静态库 trainer.obj 的 V3TR1027 命中 2、V3TR 前缀命中 40；镜像开态 obj 5/5、exe 8 命中（检索为按字节抽 ASCII+UTF-16 可打印串，等价 strings）。【A 位级】镜像开态与生产关态两个可执行打印的 [v3-train-profile][gate] outputs fnv1a64 同为 13099571715898345582（12 样本/batch4/1epoch/seed42、train_loss=23.6758）⇒ 插桩对训练数值零影响；开态内另有「有层 vs 无层」两次训练参数快照+批 loss memcmp 相等的断言。【A 产物一致】开态产物 nodes=120（forward 60 + backward 60）、stages=5；forward 行数=12 步×5 前向节点；阶段表 data/forward/loss/backward/step 的 calls=12/12/12/12/3、nodes=0/60/0/60/0、total_ms=0.515/5.048/36.191/8.145/0.029；阶段总时长≥节点墙钟和与 CSV/JSON 同字段逐字符一致由用例断言。产物留档 build/t6_train_profile_evidence/。【B 三臂基线（build/t6_evidence/baseline_*.log）】v1 CPU 3 次：371.393/372.192/367.399 s/epoch（2901.51/2907.75/2870.30 ms/图），中位 371.393，极差 4.793 s（1.3%），loss 恒 36.0795；v3 CPU 3 次：436.732/438.715/434.703 s/epoch（3411.97/3427.46/3396.12 ms/图），中位 436.732，极差 4.012 s（0.9%），loss 恒 36.2248 ⇒ v3/v1 = 1.176×（v3 慢 17.6%）；v1 DX12 不可用（见未完成项），单次 368.032 s/2875.25 ms/图、loss 36.0795 与 CPU 臂逐位相同，不作为 DX12 读数登记。【C X6】copies 模式：det 554400 元素/2.11MB；单次 Tensor 深拷贝 0.30276ms、dpred 向量拷贝 0.286075ms，每样本 3 处拷贝 0.891595ms，128 样本合计 114.124ms = v3 epoch(436732ms) 的 0.026% ⇒ det 拷贝不是热点（T7 不必优先）。【C X4】pool 单轮起跑后 9 分钟仍未完成（driver 7.3 分钟/轮，进程 CPU 852s 且峰值工作集约 935MB）⇒ 数据不支持保留 pool。【D 端到端】bench selfprod（真实 det 数据集 train 前 4 张、640 画布、batch 2、1 epoch、lr 0.02）train_loss=59.5302 ⇒ examples/model/res/models/t6-selfprod/ 目录清单恰为 class_name.txt + t6-selfprod.onnx（24599B，无 _config.json），export report nodes=41 init=47 elems=4518 custom=0；复制到 build/bin/Release/model/res/models 后跑 build\bin\Release\model\model.exe --infer --engine v3 --model t6-selfprod --camera 9（build/t6_evidence/selfprod_infer.log）：入口判定 onnx（ONNX 存在且无 _config.json）、源图节点 41/被规则消费 41/未识别 0、IR nodes=16 outputs=1、权重回填 nodes_bound=6 tensors=32 elems=4422 bn_running=5、帧 submitted=3 completed=3 delivered=3 failed=0、校验和 0x10721701973643881802、无后处理失败；--list-models 显示 res/models 共 4 个含 t6-selfprod。【C1 冻结】git diff --numstat 对 training/**、loss/yolov8_loss.*、versioning/**、data/detect_dataset.* 只有既有的 dag_trainer.cpp 29/22（与 T5-B 检查点基线逐字一致），本轮 0 行新增；未触碰顶层 CMakeLists.txt 与 cmake/、未改 include|src/runtime、未改推理 Session/Interpreter 与 13 字段 schema。【足迹】本轮路径：include|src/AI/neural_network/v3/train/train_profile.*、src/AI/neural_network/v3/{run/train_session.cpp,train/trainer.cpp}、src/AI/neural_network/CMakeLists.txt、tests/ai/neural_network/{CMakeLists.txt,v3/test_v3_train_profile.cpp,v3/bench_train_baseline.cpp}、docs/开发手册/ai/neural_network/v3/{executor.md,train.md}、examples/model/res/models/t6-selfprod/*；注释禁令自查：新增/改动 .h/.cpp 中 ** 仅命中 char** argv（代码，不在注释）、反引号 0、emoji 0。

## 未完成项
- X4 的删除动作未做：pool 单轮 9 分钟未完成（driver 7.3 分钟/轮）⇒ 按 T6 门应删 pool 路径（train_session.h 的 TrainExecMode::pool + forward_pool + V3TR1010、trainer.h TrainerOptions.exec_mode、tests/ai/neural_network/v3/test_train_session.cpp 的 pool 用例、bench 的 v3pool 模式、executor.md §10.4 与 train.md §11 的 driver/pool 描述）——到点未执行，列为下一轮首要动作
- v1 DX12 读数缺：bench 未创建 rhi DX12 设备，DAGTrainer device=RHI 静默回退 CPU（368.032s 与 CPU 臂同量级、loss 逐位相同）⇒ 本轮不出 DX12 读数，需在初始化 rhi DX12 设备的程序里取（T8 起点）
- 真网（yolov8n@640/128 张）的阶段/节点热点表未取：现有阶段表是合成小网（64px、5 前向节点）口径，真网需在开态镜像 target 里跑一轮（约 7 分钟）才能给 T7 的阶段占比与前三热点
- 受影响回归未复跑：mylib_ai_neural_network_v3_train 新增了一个 TU，test_train_session / test_v3_trainer / test_trainer_onnx_export 需重建后复跑（到点未执行）
- bench 的 v1dx12/v3pool 模式保留在源码里但本轮读数不可用（DX12 静默回退、pool 未跑完），下一轮删 pool 时一并删 v3pool 模式

## 遗留风险
- pool 路径未按门删除：若下一轮直接按现有 TrainExecMode 继续开发，会把「已知不快」的形态当可用选项；删除会牵动 test_train_session 的 pool 用例与手册两处，需整轮处理
- v1 DX12 无读数：T8 的 GPU 基线起点为空；且 v1 的 RHI 设备缺失会静默回退 CPU（无告警），后续任何「DX12 读数」都必须先证明设备真的创建成功
- 基线只跑 1 epoch 且只到中位/极差，不覆盖多 epoch 的稳态与内存增长；T7 若跨轮比较，必须沿用本检查点的协议（取样/画布/batch/seed/网络/含数据加载）并注明窗口
- 真网热点未取：合成网的 loss 阶段占 72%（36.19/50ms）这一构成在真网上未必成立，T7 排序若直接引用合成表可能指错方向
- 本轮新增的镜像开态 target 把 7 个生产 TU 再编一遍：库源码一改就要两处重建，后续若忘记重建镜像 target，on/off 位级门的指纹比对会静默失效（指纹相等变成假绿）

## 下一步建议
1) 先删 pool 路径并同步 test_train_session/手册/bench，然后重建 + 全量回归（test_train_session/test_v3_trainer/test_trainer_onnx_export/test_v3_train_profile*）。2) 建 rhi DX12 设备的驱动里补 v1 DX12 读数（与 v1 CPU 同协议，3 次）。3) 用开态镜像 target 在真网 640/128 张上跑一轮，出阶段占比与前三节点热点表，作为 T7 排序输入。4) 复核 D 项产物的 det 元数据缺口（非标准 stride / 64 画布会 V3P1001）作为 T7 的 ONNX 侧候选。
