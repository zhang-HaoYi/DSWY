# AI/neural_network 分支开发手册

本目录是 My_lib 库 AI/neural_network 分支的开发手册，与源码目录树同构：一个模块（一个 .h 及其配套 .cpp）对应一本手册，外加本 README 做分支总览。手册以源码为唯一事实来源编写，示例均未在本环境编译，属源码推导。体例说明见文末变更说明。

## 目录

- [1. 这个分支是什么](#1-这个分支是什么)
- [2. 文件清单](#2-文件清单)
- [3. 文件引入树](#3-文件引入树)
- [4. 公共约定](#4-公共约定)
- [5. 最小开始与易错点](#5-最小开始与易错点)
- [6. 模块分工速查](#6-模块分工速查)
- [7. 依赖与平台](#7-依赖与平台)
- [8. 手册使用建议](#8-手册使用建议)
- [9. 待确认清单](#9-待确认清单)
- [10. 变更说明](#10-变更说明)

## 1. 这个分支是什么

AI/neural_network 是 My_lib 里的神经网络子库，覆盖从数据准备到训练、推理、导出的完整链路：

```
NDJSON/COCO 数据 → data/letterbox 预处理 → DataLoader
    → runtime/DAGBuilder 组网 → operators/ 算子前向反向
    → loss/yolov8_loss（training/ 分配器定正样本）→ training/optimizer 更新
    → training/dag_trainer 训练循环（lr_scheduler / grad_scaler / metrics / visualizer）
    → versioning/checkpoint_io 落盘 → models/model_manager 管理产物
    → inference/inference_engine + post_processor 推理解码
```

设计上的统一约束：全程 `mylib::result` 不抛异常；张量统一 NCHW；检测框统一画布系归一化 ltrb；训练配置经注册表与白名单键驱动；GPU 路径失败静默回退 CPU 并记入回退台账。

## 2. 文件清单

### 表 1：目录统计

| 目录 | 模块数（.h） | 实现文件（.cpp） | 手册数 |
|------|------------|----------------|--------|
| basic | 2 | 1 | 2 |
| builder | 1 | 1 | 1 |
| common | 1 | 0 | 1 |
| compute | 3 | 2 | 3 |
| config | 3 | 1 | 3 |
| core | 13 | 5 | 13 |
| data | 7 | 7 | 7 |
| gpu（含 shaders） | 20 | 0 | 19 |
| inference | 7 | 6 | 6 |
| loss | 1 | 1 | 1 |
| models | 4 | 4 | 4 |
| operators | 18 | 18 | 18 |
| registry | 7 | 7 | 7 |
| runtime | 4 | 4 | 4 |
| training | 12 | 8 | 12 |
| versioning | 10 | 9 | 9 |
| v3（`v3/` 子目录，头文件在 include/AI/neural_network/v3/） | 41 | 39 | 17 |
| 合计 | 154 | 113 | 127 |

> 口径注：`v3` 行按 `include/AI/neural_network/v3/`（41 个 `.h`）与 `src/AI/neural_network/v3/`（39 个 `.cpp`）物理清点，`v3/` 手册 17 页；其余各行沿用原统计。

### 表 2：模块与手册对照（手册即导航）

| 目录 | 模块 | 源文件 | 手册 |
|------|------|--------|------|
| basic | basic_network | basic_network.h + .cpp | [basic_network.md](./basic/basic_network.md) |
| basic | parameter | parameter.h | [parameter.md](./basic/parameter.md) |
| builder | network_builder | network_builder.h + .cpp | [network_builder.md](./builder/network_builder.md) |
| common | nms_config | nms_config.h | [nms_config.md](./common/nms_config.md) |
| compute | compute_context | compute_context.h + compute_context_vram.cpp | [compute_context.md](./compute/compute_context.md) |
| compute | compute_device | compute_device.h | [compute_device.md](./compute/compute_device.md) |
| compute | gpu_path_telemetry | gpu_path_telemetry.h + .cpp | [gpu_path_telemetry.md](./compute/gpu_path_telemetry.md) |
| config | config_parser | config_parser.h + .cpp | [config_parser.md](./config/config_parser.md) |
| config | yolov8_presets | yolov8_presets.h | [yolov8_presets.md](./config/yolov8_presets.md) |
| config | yolov8_pose_presets | yolov8_pose_presets.h | [yolov8_pose_presets.md](./config/yolov8_pose_presets.md) |
| core | aligned_allocator | aligned_allocator.h | [aligned_allocator.md](./core/aligned_allocator.md) |
| core | ciou_geometry | ciou_geometry.h | [ciou_geometry.md](./core/ciou_geometry.md) |
| core | config | config.h | [config.md](./core/config.md) |
| core | cpu_dispatch | cpu_dispatch.h + .cpp | [cpu_dispatch.md](./core/cpu_dispatch.md) |
| core | fp16 | fp16.h | [fp16.md](./core/fp16.md) |
| core | gemm | gemm.h + .cpp | [gemm.md](./core/gemm.md) |
| core | intraop_parallel | intraop_parallel.h + .cpp | [intraop_parallel.md](./core/intraop_parallel.md) |
| core | intraop_scheduler | intraop_scheduler.h + .cpp | [intraop_scheduler.md](./core/intraop_scheduler.md) |
| core | layout | layout.h | [layout.md](./core/layout.md) |
| core | loss | loss.h | [loss.md](./core/loss.md) |
| core | network | network.h | [network.md](./core/network.md) |
| core | operator | operator.h + operator_base.cpp | [operator.md](./core/operator.md) |
| core | tensor | tensor.h | [tensor.md](./core/tensor.md) |
| data | batch_visualizer | batch_visualizer.h + .cpp | [batch_visualizer.md](./data/batch_visualizer.md) |
| data | dataset | dataset.h + .cpp | [dataset.md](./data/dataset.md) |
| data | detect_dataset | detect_dataset.h + .cpp | [detect_dataset.md](./data/detect_dataset.md) |
| data | dswy_dataset | dswy_dataset.h + .cpp | [dswy_dataset.md](./data/dswy_dataset.md) |
| data | letterbox | letterbox.h + .cpp | [letterbox.md](./data/letterbox.md) |
| data | ndjson_converter | ndjson_converter.h + .cpp | [ndjson_converter.md](./data/ndjson_converter.md) |
| data | ndjson_dataset | ndjson_dataset.h + .cpp | [ndjson_dataset.md](./data/ndjson_dataset.md) |
| gpu | compute_io | compute_io.h | [compute_io.md](./gpu/compute_io.md) |
| gpu | gpu_operator | gpu_operator.h | [gpu_operator.md](./gpu/gpu_operator.md) |
| gpu | gpu_tensor | gpu_tensor.h | [gpu_tensor.md](./gpu/gpu_tensor.md) |
| gpu/shaders | batch_norm_shader | batch_norm_shader.h | [batch_norm_shader.md](./gpu/shaders/batch_norm_shader.md) |
| gpu/shaders | cbs_shader | cbs_shader.h | [cbs_shader.md](./gpu/shaders/cbs_shader.md) |
| gpu/shaders | center_weight_shader | center_weight_shader.h | [center_weight_shader.md](./gpu/shaders/center_weight_shader.md) |
| gpu/shaders | channel_slice_shader | channel_slice_shader.h | [channel_slice_shader.md](./gpu/shaders/channel_slice_shader.md) |
| gpu/shaders | concat_shader | concat_shader.h | [concat_shader.md](./gpu/shaders/concat_shader.md) |
| gpu/shaders | conv2d_gemm_shader | conv2d_gemm_shader.h | [conv2d_gemm_shader.md](./gpu/shaders/conv2d_gemm_shader.md) |
| gpu/shaders | conv2d_shader | conv2d_shader.h | [conv2d_shader.md](./gpu/shaders/conv2d_shader.md) |
| gpu/shaders | dense_shader | dense_shader.h | [dense_shader.md](./gpu/shaders/dense_shader.md) |
| gpu/shaders | detect_assemble_shader | detect_assemble_shader.h | [detect_assemble_shader.md](./gpu/shaders/detect_assemble_shader.md) |
| gpu/shaders | elementwise_add_shader | elementwise_add_shader.h | [elementwise_add_shader.md](./gpu/shaders/elementwise_add_shader.md) |
| gpu/shaders | elementwise_shader | elementwise_shader.h | [elementwise_shader.md](./gpu/shaders/elementwise_shader.md) |
| gpu/shaders | fp16_select | fp16_select.h | [fp16_select.md](./gpu/shaders/fp16_select.md) |
| gpu/shaders | layout_adaptor_shader | layout_adaptor_shader.h | [layout_adaptor_shader.md](./gpu/shaders/layout_adaptor_shader.md) |
| gpu/shaders | pooling_shader | pooling_shader.h | [pooling_shader.md](./gpu/shaders/pooling_shader.md) |
| gpu/shaders | pose_decode_shader | pose_decode_shader.h | [pose_decode_shader.md](./gpu/shaders/pose_decode_shader.md) |
| gpu/shaders | upsample_shader | upsample_shader.h | [upsample_shader.md](./gpu/shaders/upsample_shader.md) |
| inference | async_inference_engine | async_inference_engine.h + .cpp | [async_inference_engine.md](./inference/async_inference_engine.md) |
| inference | async_parallel_engine | async_parallel_engine.h + .cpp | [async_parallel_engine.md](./inference/async_parallel_engine.md) |
| inference | i_inference_engine | i_inference_engine.h（契约 + 共享值类型） | [inference_engine.md](./inference/inference_engine.md) §5.0 |
| inference | infer_rev | infer_rev.h（+ 工厂 inference_factory.cpp） | [infer_rev.md](./inference/infer_rev.md) |
| inference | inference_engine | inference_engine.h + .cpp | [inference_engine.md](./inference/inference_engine.md) |
| inference | parallel_inference_engine | parallel_inference_engine.h + .cpp | [parallel_inference_engine.md](./inference/parallel_inference_engine.md) |
| inference | post_processor | post_processor.h + .cpp | [post_processor.md](./inference/post_processor.md) |
| loss | yolov8_loss | yolov8_loss.h + .cpp | [yolov8_loss.md](./loss/yolov8_loss.md) |
| models | class_entries | class_entries.h + .cpp | [class_entries.md](./models/class_entries.md) |
| models | class_entries_dataset | class_entries_dataset.h + .cpp | [class_entries_dataset.md](./models/class_entries_dataset.md) |
| models | class_palette | class_palette.h + .cpp | [class_palette.md](./models/class_palette.md) |
| models | model_manager | model_manager.h + model_manager.cpp（历史方法内联保留） | [model_manager.md](./models/model_manager.md) |
| operators | activation_operator | activation_operator.h + .cpp | [activation_operator.md](./operators/activation_operator.md) |
| operators | attention_operator | attention_operator.h + .cpp | [attention_operator.md](./operators/attention_operator.md) |
| operators | batch_norm_operator | batch_norm_operator.h + .cpp | [batch_norm_operator.md](./operators/batch_norm_operator.md) |
| operators | c2f_operator | c2f_operator.h + .cpp | [c2f_operator.md](./operators/c2f_operator.md) |
| operators | channel_slice_operator | channel_slice_operator.h + .cpp | [channel_slice_operator.md](./operators/channel_slice_operator.md) |
| operators | composite_operator | composite_operator.h + .cpp | [composite_operator.md](./operators/composite_operator.md) |
| operators | concat_operator | concat_operator.h + .cpp | [concat_operator.md](./operators/concat_operator.md) |
| operators | conv2d_operator | conv2d_operator.h + .cpp | [conv2d_operator.md](./operators/conv2d_operator.md) |
| operators | conv_bn_silu_operator | conv_bn_silu_operator.h + .cpp | [conv_bn_silu_operator.md](./operators/conv_bn_silu_operator.md) |
| operators | dense_operator | dense_operator.h + .cpp | [dense_operator.md](./operators/dense_operator.md) |
| operators | detect_head_operator | detect_head_operator.h + .cpp | [detect_head_operator.md](./operators/detect_head_operator.md) |
| operators | elementwise_add_operator | elementwise_add_operator.h + .cpp | [elementwise_add_operator.md](./operators/elementwise_add_operator.md) |
| operators | layout_adaptor_operator | layout_adaptor_operator.h + .cpp | [layout_adaptor_operator.md](./operators/layout_adaptor_operator.md) |
| operators | pooling_operator | pooling_operator.h + .cpp | [pooling_operator.md](./operators/pooling_operator.md) |
| operators | pose_head_operator | pose_head_operator.h + .cpp | [pose_head_operator.md](./operators/pose_head_operator.md) |
| operators | silu_operator | silu_operator.h + .cpp | [silu_operator.md](./operators/silu_operator.md) |
| operators | sppf_operator | sppf_operator.h + .cpp | [sppf_operator.md](./operators/sppf_operator.md) |
| operators | upsample_operator | upsample_operator.h + .cpp | [upsample_operator.md](./operators/upsample_operator.md) |
| registry | assigner_registry | assigner_registry.h + .cpp | [assigner_registry.md](./registry/assigner_registry.md) |
| registry | builtin_registry | builtin_registry.h + .cpp | [builtin_registry.md](./registry/builtin_registry.md) |
| registry | dataset_registry | dataset_registry.h + .cpp | [dataset_registry.md](./registry/dataset_registry.md) |
| registry | loss_operators | loss_operators.h + .cpp | [loss_operators.md](./registry/loss_operators.md) |
| registry | loss_registry | loss_registry.h + .cpp | [loss_registry.md](./registry/loss_registry.md) |
| registry | operator_registry | operator_registry.h + .cpp | [operator_registry.md](./registry/operator_registry.md) |
| registry | optimizer_registry | optimizer_registry.h + .cpp | [optimizer_registry.md](./registry/optimizer_registry.md) |
| runtime | dag_builder | dag_builder.h + .cpp | [dag_builder.md](./runtime/dag_builder.md) |
| runtime | dag_node | dag_node.h + .cpp | [dag_node.md](./runtime/dag_node.md) |
| runtime | runtime_scheduler | runtime_scheduler.h + .cpp | [runtime_scheduler.md](./runtime/runtime_scheduler.md) |
| runtime | tensor_router | tensor_router.h + .cpp | [tensor_router.md](./runtime/tensor_router.md) |
| training | assigner | assigner.h | [assigner.md](./training/assigner.md) |
| training | confusion_matrix_calculator | confusion_matrix_calculator.h | [confusion_matrix_calculator.md](./training/confusion_matrix_calculator.md) |
| training | cqglw_taa_assigner | cqglw_taa_assigner.h + .cpp | [cqglw_taa_assigner.md](./training/cqglw_taa_assigner.md) |
| training | dag_trainer | dag_trainer.h + dag_trainer.cpp | [dag_trainer.md](./training/dag_trainer.md) |
| training | grad_scaler | grad_scaler.h | [grad_scaler.md](./training/grad_scaler.md) |
| training | lr_scheduler | lr_scheduler.h + .cpp | [lr_scheduler.md](./training/lr_scheduler.md) |
| training | model_exporter | model_exporter.h | [model_exporter.md](./training/model_exporter.md) |
| training | optimizer | optimizer.h + .cpp | [optimizer.md](./training/optimizer.md) |
| training | task_aligned_assigner | task_aligned_assigner.h + .cpp | [task_aligned_assigner.md](./training/task_aligned_assigner.md) |
| training | trainer | trainer.h + trainer.cpp | [trainer.md](./training/trainer.md) |
| training | training_metrics_collector | training_metrics_collector.h + .cpp | [training_metrics_collector.md](./training/training_metrics_collector.md) |
| training | training_visualizer | training_visualizer.h + .cpp | [training_visualizer.md](./training/training_visualizer.md) |
| versioning | checkpoint_io | checkpoint_io.h + .cpp | [checkpoint_io.md](./versioning/checkpoint_io.md) |
| versioning | model_handler | model_handler.h | [model_handler.md](./versioning/model_handler.md) |
| versioning | v1_handler | v1_handler.h + .cpp | [v1_handler.md](./versioning/v1_handler.md) |
| versioning | v2_handler | v2_handler.h + .cpp | [v2_handler.md](./versioning/v2_handler.md) |
| versioning | version_router | version_router.h + .cpp | [version_router.md](./versioning/version_router.md) |
| versioning/onnx | onnx_network_config | onnx_network_config.h + .cpp | [onnx_network_config.md](./versioning/onnx/onnx_network_config.md) |
| versioning/onnx | onnx_selfdesc | onnx_selfdesc.h + .cpp | [onnx_selfdesc.md](./versioning/onnx/onnx_selfdesc.md) |
| versioning/onnx | graph_ir | graph_ir.h + .cpp | [onnx_export.md](./versioning/onnx/onnx_export.md) |
| versioning/onnx | standard_exporter | standard_exporter.h + .cpp | [onnx_export.md](./versioning/onnx/onnx_export.md) |
| versioning/onnx | ultralytics_recognizer | ultralytics_recognizer.h + .cpp | [onnx_recognizer.md](./versioning/onnx/onnx_recognizer.md) |
| v3 | v3/compile | compile/compile.h + .cpp | [v3/compile.md](./v3/compile.md) |
| v3 | v3/exec_plan | compile/exec_plan.h + .cpp | [v3/exec_plan.md](./v3/exec_plan.md) |
| v3 | v3/run/executor | run/executor.h + .cpp | [v3/executor.md](./v3/executor.md) |
| v3 | v3/run/gpu_executor | run/gpu_executor.h + .cpp | [v3/gpu_backend.md](./v3/gpu_backend.md) |
| v3 | v3/run/processors | run/processors/** | [v3/postprocess.md](./v3/postprocess.md) |

v3 其余 12 页见 `v3/` 目录：[acceptance.md](./v3/acceptance.md) / [parity.md](./v3/parity.md) / [ir.md](./v3/ir.md) / [bitmap.md](./v3/bitmap.md) / [memory_plan.md](./v3/memory_plan.md) / [frontend_json.md](./v3/frontend_json.md) / [frontend_onnx.md](./v3/frontend_onnx.md) / [multitask.md](./v3/multitask.md) / [train.md](./v3/train.md) / [data.md](./v3/data.md) / [registry.md](./v3/registry.md) / [demo.md](./v3/demo.md)。

特殊配对：core/operator.md 同时覆盖 `src/core/operator_base.cpp`；compute/compute_context.md 同时覆盖 `src/compute/compute_context_vram.cpp`。

### 表 3：不成册的文件与性质

| 文件 | 性质 | 处理方式 |
|------|------|---------|
| src/training/dag_trainer.cpp.full_backup | dag_trainer.cpp 的整文件备份 | 不成册，在 dag_trainer.md 中注明性质 |
| src/training/official_upstream/README.md、loss.py、tal.py | 官方上游参考实现（Python），用于对齐语义 | 不成册，仅作对照资料 |
| src/operators/operator_registry.cpp | 旧 API 遗留实现，未被 CMakeLists 收录 | 不成册，在 registry/operator_registry.md 中注明 |
| include/AI/neural_network/README.md | 源码树自带的分支说明 | 属源码侧文件，不在本手册目录管理范围 |
| src/AI/neural_network/CMakeLists.txt | 构建清单 | 不成册 |

## 3. 文件引入树

```
AI/neural_network/
├── basic/        basic_network.h  parameter.h
├── builder/      network_builder.h
├── common/       nms_config.h
├── compute/      compute_context.h  compute_device.h  gpu_path_telemetry.h
├── config/       config_parser.h  yolov8_presets.h  yolov8_pose_presets.h
├── core/         aligned_allocator.h  ciou_geometry.h  config.h  cpu_dispatch.h
│                 fp16.h  gemm.h  intraop_parallel.h  intraop_scheduler.h
│                 layout.h  loss.h  network.h  operator.h  tensor.h
├── data/         batch_visualizer.h  dataset.h  detect_dataset.h  dswy_dataset.h
│                 letterbox.h  ndjson_converter.h  ndjson_dataset.h
├── gpu/          compute_io.h  gpu_operator.h  gpu_tensor.h
│   └── shaders/  batch_norm_shader.h  cbs_shader.h  center_weight_shader.h
│                 channel_slice_shader.h  concat_shader.h  conv2d_gemm_shader.h
│                 conv2d_shader.h  dense_shader.h  detect_assemble_shader.h
│                 elementwise_add_shader.h  elementwise_shader.h  fp16_select.h
│                 layout_adaptor_shader.h  pooling_shader.h  upsample_shader.h
│                 attention_shader.h
├── inference/    inference_engine.h  async_inference_engine.h  post_processor.h
│                 i_inference_engine.h（V1/V2 共同契约）  infer_rev.h  async_parallel_engine.h  parallel_inference_engine.h
├── loss/         yolov8_loss.h
├── models/       class_entries.h  class_entries_dataset.h  class_palette.h  model_manager.h
│                 （实现：src/AI/neural_network/models/class_entries.cpp  class_entries_dataset.cpp
│                  class_palette.cpp  model_manager.cpp）
├── operators/    activation_operator.h  attention_operator.h  batch_norm_operator.h
│                 c2f_operator.h  channel_slice_operator.h  composite_operator.h
│                 concat_operator.h  conv2d_operator.h  conv_bn_silu_operator.h
│                 dense_operator.h  detect_head_operator.h  elementwise_add_operator.h
│                 layout_adaptor_operator.h  pooling_operator.h  silu_operator.h
│                 sppf_operator.h  upsample_operator.h
├── registry/     assigner_registry.h  builtin_registry.h  dataset_registry.h
│                 loss_operators.h  loss_registry.h  operator_registry.h  optimizer_registry.h
├── runtime/      dag_builder.h  dag_node.h  runtime_scheduler.h  tensor_router.h
├── training/     assigner.h  confusion_matrix_calculator.h  cqglw_taa_assigner.h
│                 dag_trainer.h  grad_scaler.h  lr_scheduler.h  model_exporter.h
│                 optimizer.h  task_aligned_assigner.h  trainer.h
│                 training_metrics_collector.h  training_visualizer.h
└── versioning/   checkpoint_io.h  model_handler.h  v1_handler.h  v2_handler.h  version_router.h
    └── onnx/     onnx_network_config.h  onnx_selfdesc.h  graph_ir.h  standard_exporter.h
                  ultralytics_recognizer.h
```

## 4. 公共约定

| 约定 | 内容 | 详见 |
|------|------|------|
| 错误处理 | 全程 `mylib::result<T>`，错误码 + 文本 message，不抛异常 | 各手册 §5.1 错误码对照 |
| 张量布局 | NCHW，数据缓冲 `core::aligned_vector<float>` | [core/tensor.md](./core/tensor.md) |
| 检测框口径 | 画布系归一化 ltrb（0~1），画布=letterbox 后正方形输入；训练 GT 与推理输出同口径 | [data/letterbox.md](./data/letterbox.md) |
| 类别 id | 数据侧稠密化为 0-based 连续 id；COCO 文件里 category_id 从 1 起 | [data/detect_dataset.md](./data/detect_dataset.md) |
| 坐标变换 | COCO 像素框与 letterbox 像素变换同源（scale/pad 同一公式） | [data/detect_dataset.md](./data/detect_dataset.md) §5.2 |
| 配置键 | 白名单键累积语义：setup 多次调用，缺键保留旧值，非法值拒收保缺省 | [loss/yolov8_loss.md](./loss/yolov8_loss.md) §3.2 |
| 注册表 | 类型名 → 工厂，静态中继自注册；线程安全；重名注册失败 | [inference/post_processor.md](./inference/post_processor.md) |
| 训练/推理态 | set_training(false) 时 BatchNorm 走 running 统计 | [operators/batch_norm_operator.md](./operators/batch_norm_operator.md) |
| GPU 回退 | forward_device 失败或读回失败落 CPU，记入回退台账 | [compute/gpu_path_telemetry.md](./compute/gpu_path_telemetry.md) |
| JSON | 存在两套 JSON：parser/json（数据链）与 nlohmann（检查点/版本解析），不可混用 | [versioning/checkpoint_io.md](./versioning/checkpoint_io.md) |
| 包含顺序 | `registry/operator_registry.h` 必须在 `runtime/dag_builder.h` 之前包含（命名空间冲突） | [inference/inference_engine.md](./inference/inference_engine.md) §2 |
| 日志 | message 模块 MES::_inf/_log/_war/_err 分级 | 各手册行为详解 |

## 5. 最小开始与易错点

最小训练链路（示例未编译，属源码推导）：

```cpp
// 1. 数据：NDJSON → DetectDataset
auto ds = data::DetectDataset::create("faces.ndjson", 640, 32, true);

// 2. 组网与训练：NetworkConfig → DAGTrainer
training::TrainConfig cfg;
cfg.epochs = 50;
// cfg.loss_params / assigner_params 见 yolov8_loss.md §3
dag_trainer.run(cfg);

// 3. 推理：InferenceEngine + 解码器
inference::InferenceEngine engine;
engine.build_dag(net_config);
engine.set_postprocess_config(post_cfg);   // decoder="yolov8_decode"
auto res = engine.predict(input);          // detections 为画布系 ltrb
```

高频易错点：

| 易错点 | 后果 | 规避 |
|--------|------|------|
| include/src 里改代码 | 违反本手册任务边界 | 只写 docs/开发手册/AI/neural_network |
| GT 类别 id 与 num_classes 不一致 | 正样本无正类监督，置信度阴跌全灭 | 数据侧稠密化 + 看 yolov8_loss 一次性告警 |
| 把 format_loss 当批聚合 | 末样本值误读为批均值 | 批日志用 format_loss_batch |
| train/val 混用批分母口径 | val_loss 口径漂移 | eval 恒 sample 口径，是有意保留 |
| DAG 模式调 InferenceEngine::save | ops_ 为空写出空检查点 | 用 CheckpointIO::save 传 DAG 算子序列 |
| trainer.h 与 dag_trainer.h 同 TU 引入 | 同名 TrainConfig/TrainResult 冲突（ODR 风险） | 二选一，见 §9 待确认清单 |
| cache_size 传 0 | DetectDataset LRU 空链表 UB | 传 ≥1 |
| 修改 NDJSON 后不删缓存 | ndjson_converter 复用旧 instances.json | 手动删 annotations/instances.json |

## 6. 模块分工速查

| 要做的事 | 入口模块 |
|----------|---------|
| 读 NDJSON/COCO 数据集 | [data/detect_dataset.md](./data/detect_dataset.md)、[data/ndjson_converter.md](./data/ndjson_converter.md) |
| 直读 DSWY 数据集 | [data/dswy_dataset.md](./data/dswy_dataset.md)、[registry/dataset_registry.md](./registry/dataset_registry.md) §5.5 |
| 图像预处理与框还原 | [data/letterbox.md](./data/letterbox.md) |
| 组网（DAG） | [runtime/dag_builder.md](./runtime/dag_builder.md)、[core/config.md](./core/config.md) |
| 加算子 | [operators/](./operators/conv2d_operator.md)、[registry/operator_registry.md](./registry/operator_registry.md) |
| 训练循环 | [training/dag_trainer.md](./training/dag_trainer.md)（训练器）、[training/trainer.md](./training/trainer.md) |
| 损失与正样本分配 | [loss/yolov8_loss.md](./loss/yolov8_loss.md)、[training/cqglw_taa_assigner.md](./training/cqglw_taa_assigner.md) |
| 优化器与调度 | [training/optimizer.md](./training/optimizer.md)、[training/lr_scheduler.md](./training/lr_scheduler.md) |
| 混合精度 | [training/grad_scaler.md](./training/grad_scaler.md) |
| 指标与可视化 | [training/training_metrics_collector.md](./training/training_metrics_collector.md)、[training/training_visualizer.md](./training/training_visualizer.md) |
| 检查点与导出 | [versioning/checkpoint_io.md](./versioning/checkpoint_io.md)、[training/model_exporter.md](./training/model_exporter.md) |
| 标准算子图导出（双形态 / 内部⇄标准映射 / BN 恒等 / DFL） | [versioning/onnx/onnx_export.md](./versioning/onnx/onnx_export.md)；属性映射表见 [versioning/onnx/onnx_selfdesc.md](./versioning/onnx/onnx_selfdesc.md) |
| 标准算子图反向识别（ultralytics 检测图 → 融合 DAG，库内直读） | [versioning/onnx/onnx_recognizer.md](./versioning/onnx/onnx_recognizer.md)；手工对照见 [ultralytics_model_loading.md §10](./ultralytics_model_loading.md) |
| 模型文件管理 | [models/model_manager.md](./models/model_manager.md) |
| Ultralytics ONNX 转载 | [ultralytics_model_loading.md](./ultralytics_model_loading.md)（官方权重映射进本库：目录约定、权重重排、BN 恒等、连接序） |
| 推理与解码 | [inference/inference_engine.md](./inference/inference_engine.md)（含 §5.0 **V1 定锚语义：三处强制同步**）、[inference/async_inference_engine.md](./inference/async_inference_engine.md)、[inference/post_processor.md](./inference/post_processor.md) |
| 推理版本选型与在途语义 | [inference/infer_rev.md](./inference/infer_rev.md)（rev 只经初始化参数、缺省 V1）、[inference/async_parallel_engine.md](./inference/async_parallel_engine.md)（max_inflight / 保序交付 / 丢最旧 / dropped） |
| V2 并行推理 | [inference/parallel_inference_engine.md](./inference/parallel_inference_engine.md)（单引擎单套算子单权重 / 每帧独立路由 / 每算子守卫 / 帧内 inter-op / num_subtasks+gemm_mt / V1-V2 对拍 / 基准两档节奏） |
| GPU 加速 | [gpu/gpu_operator.md](./gpu/gpu_operator.md)、[gpu/shaders/](./gpu/shaders/conv2d_shader.md)；常驻反向两接口：单输入 `backward_gpu_tensor` / 多输入 `backward_gpu_multi_tensor`（R1–R8 全算子已覆写，trainer `bwd_gpu_multi` 接线见 [training/dag_trainer.md](./training/dag_trainer.md)） |

## 7. 依赖与平台

| 依赖 | 用途 | 平台注意 |
|------|------|---------|
| mylib/result.hpp | 错误处理基座 | 全平台 |
| nlohmann/json | 检查点 JSON、版本解析 | AI 库已链接 nlohmann_json |
| parser/json、parser/yaml、parser/onnx | 数据链 JSON、YAML 解析、ONNX protobuf | 全平台 |
| network/api/http_client | ndjson_converter 图像下载 | 超时 15s/60s，跟重定向 |
| file/path、message/print | exe 路径定位、日志 | 全平台 |
| OpenCV（USE_OPENCV 宏） | 图像读取、可视化渲染 | 未启用时数据退化为占位噪声、可视化仅 CSV/JSON |
| GPU/RHI（DX12 着色器） | 算子 GPU 前向 | 未启用走 CPU；回退行为见 gpu_path_telemetry |
| C++17（std::filesystem、std::any） | 路径与配置 | Windows 时间用 localtime_s，其余 localtime_r |

## 8. 手册使用建议

- 每本手册结构固定：§1 模块定位、§2 引入与依赖、§3 类型、§4 API（签名逐字抄自头文件）、§5 行为详解（含错误码对照表）、§6 完整示例、§7 常见问题。
- 排查错误先看对应手册 §5.1 错误码对照表，message 文本可直接在源码里 grep 定位。
- 交叉引用格式为 `[模块.md §x](相对路径)`，链接指向的文件都在本目录树内。
- 示例代码标注"未在本环境编译，属源码推导"，落地前请在目标工程编译验证。
- 注释与代码冲突处，手册一律以代码为准并用 ⚠️ 标注，冲突项汇总在 §9。

## 9. 待确认清单

以下是编写取证时发现的存疑项，未在手册正文下定论，需要源码维护者确认：

| # | 模块 | 存疑项 |
|---|------|--------|
| 1 | core/gemm | SIMD 路径 beta/alpha 语义与标量路径的偏差未验证 |
| 2 | gpu/gpu_operator | fence_wait_、desc_cache_ 的写入入口未在头文件声明，来源待核对 |
| 3 | common/nms_config | training/inference 两处 using 别名的定义位置待核对 |
| 4 | 全部手册 | 示例未编译验证（无构建环境） |
| 5 | operators/detect_head_operator | dfl_decode 与官方 DFL 存在 (reg_max-1) 因子差异，待研判是否为有意设计 |
| 6 | core/config | error_code 枚举完整取值待补核（internal_error 等） |
| 7 | operators/ 与 registry/ | src/operators/operator_registry.cpp 与 registry 版本共存，前者未被 CMake 收录，遗留处置待定 |
| 8 | operators/sppf_operator | sync 注释与 backward_gpu_tensor 行为冲突 |
| 9 | registry/loss_operators | FocalLoss compute 未钳制 log(1-p)，数值稳定性待确认 |
| 10 | training/assigner.h | 头注释称 Target 为 xcycwh，代码与下游均按 ltrb 解释，注释陈旧待修 |
| 11 | training/lr_scheduler | 头注释称"全程 result"，实际接口为 void/float；Cosine 超 total_epochs 后进度回升未钳制 |
| 12 | training/model_exporter | format_extension 对未知格式兜底返回 "."+format，注释称须受支持但不校验 |
| 13 | training/trainer.h 与 dag_trainer.h | 同命名空间下同名 TrainConfig/TrainResult 字段不同，同一 TU 不可共引（ODR 风险），命名待统一 |
| 14 | training/training_metrics_collector | fill_result 不写 losses_；record_epoch 忽略 epoch 参数；all_detections_/all_ground_truths_ 未使用 |
| 15 | training/confusion_matrix_calculator | 同类别贪心匹配导致混淆矩阵非对角元永不填充；num_thresholds==1 时阈值公式除零；compute_f1_curve 三数组不等长会越界 |
| 16 | training/training_visualizer | generate_report 只出 JSON 无 Markdown（save_markdown_report 无调用点）；normalized 参数失效；generate_all 的 model_name 未使用；JSON 手写不转义 |
| 17 | data/batch_visualizer | 无 OpenCV 分支存在 cv::Mat 未声明与 inline 桩和 cpp 定义重复疑点，未编译验证 |
| 18 | data/dataset | Augmentor"默认恒等"注释与纯虚接口冲突 |
| 19 | data/letterbox | 极端宽高比输入返回纯灰底图，语义是否符合预期待确认 |
| 20 | inference/inference_engine | 构造期算子 create/setup 失败静默跳过；predict 解码失败静默吞掉（result.ok 仍 true）；detect() 将多样本结果扁平化，样本边界丢失 |
| 21 | versioning/version_router | metadata.version 缺失时静默返回 0.0.0；version 非字符串时 nlohmann 类型异常不在捕获范围；工厂返回空指针不校验 |
| 22 | training/dag_trainer | run() 外层恒 success，真实成败在 TrainResult::ok + message，调用方易误判（各训练手册已标注，语义是否保留待定） |

## 10. 变更说明

- 本目录（docs/开发手册/AI/neural_network/）下全部 96 本模块手册与本 README 为本次任务新建，未找到 docs/开发手册 下的既有样例手册，采用 dev-manual-writer 默认体例（分支 README 骨架 + 模块手册骨架），特此标注。
- 编写过程只读取证 include/AI/neural_network 与 src/AI/neural_network 源码，未修改、未新增、未删除 include/ 与 src/ 下任何文件。
- 修正既有手册 gpu/shaders/cbs_shader.md 中的错字一处（"DX12 反影"改为"DX12 反射"），属文档内勘误。
- 手册内注释与代码冲突处以代码为准，均以 ⚠️ 标注并在 §9 汇总。
- 2026-10-18 未 GPU 化算子常驻反向任务：operators/ 下 activation/dense/channel_slice/concat/elementwise_add/layout_adaptor/detect_head/attention 八本手册增补「反向 GPU 通道」节；gpu/shaders/ 下 attention/detect_assemble/layout_adaptor/concat 四本增补 fp16/disassemble 变体说明；training/dag_trainer.md 同步 `bwd_gpu_multi` 多输出接线。
- 2026-11-01 ONNX 协议补全：新增 `versioning/onnx/onnx_export.md`（标准算子图双形态导出，覆盖 `graph_ir` + `standard_exporter` 两个模块），`versioning/checkpoint_io.md` 增补 §3.2 双形态字段、§3.4 metadata 键 `mylib_standard_form`、§5.7 双形态导出。**表 1 与表 2 的计数已按 `include/` `src/` `docs/开发手册/ai/neural_network/` 三处实际文件重新核对**：versioning 行 7/6/7 → 9/8/8，合计 97/60/96 → 99/62/97（表 2 数据行 96 → 98）。口径不变：`.cpp` 列只计被 CMake 收录的实现文件，故 `src/AI/neural_network/operators/operator_registry.cpp`（旧 API 遗留、未收录）不计入——这是表 1 里 operators 行 17 与物理文件数 18 的既有差异，非本次改动引入。
- 2026-11-01（T3）标准图反向识别：新增 `versioning/onnx/onnx_recognizer.md`（覆盖 `ultralytics_recognizer` 模块：识别规则、与导出侧的对称性、支持面、错误码、skip 语义），`ultralytics_model_loading.md` 增补 §10「库内直读」并更新开头两条路径说明与 §9 源码索引。**表 1 与表 2 计数按实际文件重新盘点**：versioning 行 9/8/8 → 10/9/9，合计 99/62/97 → 100/63/98（表 2 数据行 98 → 99）；§3 文件引入树补 `ultralytics_recognizer.h`，§6 速查表补「标准算子图反向识别」一行。口径不变（`.cpp` 只计 CMake 收录文件）。
- 2026-11-03（T4c）算子内并行宽度决策器：新增 `core/intraop_scheduler.md`（覆盖 `intraop_scheduler` 模块：决策模型公式、四个滑窗、常量与理由、拒绝原因表、帧上下文自动注入、`MYLIB_INTRAOP_TUNE` 标定、16/32 线程与异构核行为、本轮实测验证结论）。**表 1 与表 2 计数按 `include/`、`src/`、`docs/开发手册/ai/neural_network/` 三处物理清点**：core 行 12/4/12 → 13/5/13，合计 105/67/102 → 106/68/103；§3 引入树 core 行补 `intraop_parallel.h`（T4b 漏记）与 `intraop_scheduler.h`；`operators/{conv2d,pooling,concat}_operator.md` 的静态阈值章节改写为决策器（三处 `k*MinElemsPerBlock` 常量已从源码删除）。口径不变（`.cpp` 只计 CMake 收录文件）。
- 2026-12（V3 执行器性能专项收尾，T8 docs-sync）：v3 手册补 **compute_context 世代 API（`generation()` / `advance_generation_for_test()`，一次 `shutdown`→`initialize` 跨两个世代）**、**ConvBnSiLU 折权缓存的世代入键与失效语义**、**cbs fp16 存储核（路线 A）的着色器常量与流程**、**BN 推理归一化循环重写的位级口径**、**conv 算子内并行十六列对齐的「83 更松 / 49 更紧」方向性**、**融合 arm 与 GPU 整网对拍的挂账 + 单次豁免口径**，并把 T5 旧性能数字统一标为历史值。**表 1 与表 2 补 v3 行**：v3 按 `include/AI/neural_network/v3/`（41 个 `.h`）与 `src/AI/neural_network/v3/`（39 个 `.cpp`）物理清点、`v3/` 手册 17 页，合计 106/68/103 → **147/107/120**（表 2 补 5 行导航 + 12 页索引）。口径不变（`.cpp` 只计 CMake 收录文件）。
- 2026-12-26（T1）YOLOv8 pose 预设落盘：新增 `config/yolov8_pose_presets.md`（覆盖 `yolov8_pose_presets.h` 的两条 pose 预设、独立共享尾宏与层表对照），`config/config_parser.md` §3.3 补 `pose_head` 配置层放行口径；表 1 config 行 2/1/2 → 3/1/3、合计 148/108/121 → 149/108/122，表 2 补一行、§3 引入树 config 行补 `yolov8_pose_presets.h`。
- 2026-12-26（T2 修复轮）v3 pose 训练链：新增 `operators/pose_head_operator.md` 与 `gpu/shaders/pose_decode_shader.md`（pose_head CPU/GPU 前向与训练态反向、vis 概率 logit 空间直通、sync 重建回退缓存、push_constants 14 槽）；同步 `v3/train.md`（§3 kpt.vis 双口径与稀疏槽位布局、§14 T2 接入与修复轮语义）、`v3/executor.md` §12（pose_head GPU 入口/回退缓存/对拍）、`v3/multitask.md` 易错点 5、`data/dswy_dataset.md`（slot 语义：仅通识点为 -1）；表 1 gpu 行 19/0/18 → 20/0/19、operators 行 17/17/17 → 18/18/18，合计 149/108/122 → 151/109/124，表 2 已在索引中登记两新页。
- 2026-12-26（T3）class 条目扩展：新增 `models/class_entries.md`（class_name.txt 扩展条目格式 `#mylib-class-entries v1`：`#kpt_shape=K,3`、`protected`、`slot=N`、转义与解析错误、旧纯类名兼容、T4 消费说明）、`models/class_entries_dataset.md`（数据集元数据 -> 条目构造）与 `models/class_palette.md`（按条目数确定性调色板，颜色不入文件）；`models/model_manager.md` 同步 `load_class_names` 新旧格式语义与新增 `load_class_entries`；表 1 models 行 1/0/1 → 4/4/4、合计 151/109/124 → 154/113/127，表 2 models 四行（class_entries / class_entries_dataset / class_palette / model_manager 均含 .cpp），§3 引入树 models 行补四头文件与实现文件说明；`v3/demo.md` §15 与 `v3/train.md` §13.9 同步训练写出格式。
- 2026-12-26（T3 修复轮）头源分离与 SKIP 口径：`class_entries.h` / `class_entries_dataset.h` / `class_palette.h` 去 header-only 表述，实现拆到 `src/AI/neural_network/models/` 的四个 .cpp（含 model_manager.cpp 的 load_class_names/load_class_entries 实现），四文件登记 `mylib_ai_neural_network`；解析按精确头行判定，错误消息带 line N 行号，保存校验 flush/close；`test_class_entries` 真实辣椒苗资产缺失时 main 返回 77 并登记 SKIP_RETURN_CODE 77。
