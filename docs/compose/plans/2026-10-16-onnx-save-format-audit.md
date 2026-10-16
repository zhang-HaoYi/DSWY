# ONNX 模型保存格式审查报告

日期：2026-10-16。审查方式：HEAD 源码 + 真实导出产物字节级解析（只读，未改代码）。动机：用户提出「当前 onnx 导出的格式里模型是顺序展开的，无 dag 信息，导致需要外部 json 文件保存模型构建」。

## 一、结论（用户原话定性）

- a)「图只有线性节点序」**为真**：节点按算子向量序编号、`input[0]` 恒为 `op_{i-1}_out`，concat/detect_head 的其余父边整体丢失，**真 DAG 边 = 0**（字节级实证，见 §2）。
- b)「builder 需要的 NetworkConfig 不可从 ONNX 推导」**为真**：connections 表与算子超参（零 attribute）全缺，`DAGBuilder::build(NetworkConfig)` 必须外部 JSON。
- c)「格式不标准」**为假**：确是标准 protobuf ModelProto（2026-10-12 标准化收尾声称经核验属实）——标准的是**格式**，不是**图保真**。
- 附加事实：**json/yaml/onnx 三种检查点都只存权重**（`build_json` 同样无 connections）——外部 `<name>_config.json` 是唯一结构载体（`train_yolov8.cpp:847-873` 注释直书；`run_yolov8.cpp:353-360` 缺文件拒载），属既有架构事实。

## 二、现状事实（四环节能力边界，file:line）

| 环节 | 能力 | 关键位置 |
|---|---|---|
| save | 标准 ModelProto；节点 `op_i` 线性链、input[0]=前序输出；graph.input 仅 `input`、output 仅末节点；metadata 仅 format/version/epoch/avg_loss；**零 attribute**；op_type=内部名+`mylib` 自定义域 | `checkpoint_io.cpp:287-377` |
| 字节实证 | 导出 yolov8n_best.onnx：37 节点含 4×concat+detect_head，**attributes=0、多数据输入节点=0、真 DAG 边=0**；对照 ultralytics yolov8n.onnx：262 节点、402 attributes、133 条跨节点分支边 | `build/bin/Release/yolov8_demo/res/models/yolov8n/yolov8n_best.onnx` |
| load | `load_onnx_into` 按**下标位置**回填权重+BN running，要求节点数/类型/参数元数与**已建好**算子逐一对齐；**图结构从不被消费** | `checkpoint_io.cpp:464-579` |
| 推理 | InferenceEngine 只吃已建结构；无 model_type 进不了 ai_network yolov8 分支（其亦明示「暂无图执行器」） | `inference_engine.h:79-122`、`onnx_adapter.cpp:76-80` |
| 训练重建 | `DAGBuilder::build(NetworkConfig)`；demo 落盘 `_config.json`；run_yolov8 缺此文件拒载 | `network_builder.cpp:16-54`、`run_yolov8.cpp:353-360` |

## 三、改进选项对比

| 选项 | 改动面 | 旧 onnx 兼容 | 配置驱动符合度 | 推荐 |
|---|---|---|---|---|
| **A. resolved NetworkConfig 塞 `metadata_props`（键 `mylib_config`）** | 小；**仓内已有先例**（`yolov8_onnx_io.cpp:43-44` 写键、`:122-137` 就地重建）；体积实测 9,451B ≈ 文件 1% | 旧件缺键→回退外部 json，零破坏 | 高（NetworkConfig 仍单一事实源） | **推荐** |
| B. graph 承载全部构建信息（标准 attribute + onnx→OperatorConfig 映射） | 极大：c2f/sppf/detect_head/conv_bn_silu 等复合算子无 1:1 标准算子，parser 侧映射代码现为零 | 旧件 0 attribute 仍不可重建 | 中（结构双源漂移风险） | 暂不推荐；仅当目标为 onnxruntime 互操作时立项 |
| C. onnx+json 单文件容器 | 中；失去「单 onnx 标准工具直读」 | 不变 | 高 | 低推荐（A 覆盖其收益） |
| **D. 附带修图保真**（concat/detect 补真实父边） | 小-中（load 不受影响，仅外部可读性/语义正确性） | 兼容 | 高 | **作为 A 的附带项** |

## 四、推荐任务定义（供接续构建）

> `CheckpointIO::save_onnx`（由 DAGTrainer 传入 resolved NetworkConfig）增写 `mylib_config` metadata 键（A）并修正多输入节点连线（D）；load/推理侧缺外部 json 时从该键经 `ConfigParser::parse_network` 重建 DAG，缺键回退 `<name>_config.json`（兼容）。

不推荐项 B/C 的理由已入表；验收建议：`test_onnx` 扩「metadata 含 mylib_config 且 parse_network 重建等价」「concat/detect 节点父边数正确」两断言 + run_yolov8 无 config.json 单 onnx 加载冒烟。
