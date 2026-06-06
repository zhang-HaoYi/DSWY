# ai_cli P0/P1 推进记录

## 记录日期
2026-06-06

## 已完成

### P0 - 测试整合
- [x] 创建 `commands/test_cmd.h` 统一测试入口
  - 支持 `ai_cli test bench|gpu|yolov8|all [options]`
  - 封装 bench/gpu/yolov8 为 test 的子命令
- [x] `main.cpp` 添加 test 命令分发

### 输出委托给 message 模块
- [x] `cli_utils.h` 输出函数底层改用 `::print()`（print_info/print_warn/print_error/print_title）
- [x] `main.cpp` 使用 `ansi::` 命名空间替代自定义 set_style/reset_style
- [x] `chat_mode.h` 移除 term_style/set_style/reset_style，改用 ansi::
- [x] `cli_utils.h` 进度条改用 ansi::green

### P1 - 库层扩展
- [x] 扩展 `data_loader.h` — 添加 dataset_format/dataset_config/dataset_loader/image_dataset
- [x] 扩展 `gpu_backend.h` — 添加 get_platform_priority/is_backend_available/select_best_backend
- [x] 扩展 `model_io.h` — 添加 export_format/model_exporter(export_model/convert/get_extension)
- [x] 创建 `Compatible/yolov8/dataset_adapter.h` — YOLOv8 数据集适配器

### 编译验证
- [x] `ai_cli` 编译通过，生成 ai_cli.exe

### 输出委托给 message 模块（已完成）
- [x] `cli_utils.h` 输出函数底层改用 `::print()`（print_info/print_warn/print_error/print_title）
- [x] 所有命令文件统一使用 `MES::print` 输出
- [x] `print_progress_bar` 标注为 UI 进度指示（直接使用 std::cout，不经过日志系统）

### 命令行解析委托给 argparse（已完成）
- [x] `bench_mode.h` parse_bench_args 改用 `argparse::ArgumentParser`
- [x] `train_mode.h` parse_train_args 改用 `argparse::ArgumentParser`
- [x] `gpu_mode.h` parse_gpu_args 改用 `argparse::ArgumentParser`
- [x] `yolov8_mode.h` parse_yolov8_args 改用 `argparse::ArgumentParser`
- [x] `chat_mode.h` parse_chat_args 改用 `argparse::ArgumentParser`
- [x] `cli_utils.h` 添加 `argv_to_vector()` 辅助函数
- [x] `test_cmd.h` + `main.cpp` 适配新接口
- [x] 编译验证通过

## 待推进

### P2 - 子命令增强（后续任务）
- [ ] 增强 `train_cmd.h` — 支持 YOLOv8 训练、配置文件加载
- [ ] 增强 `infer_cmd.h` — 推理命令实现
- [ ] 增强 `model_cmd.h` — 模型管理命令实现
- [ ] 增强 `image_cmd.h` — 图像处理命令实现
- [ ] 增强 `camera_cmd.h` — 相机命令实现

### P3 - 高级功能（未来计划）
- [ ] YOLOv8 训练（可能阻断）
- [ ] GGUF 支持
- [ ] Vulkan 后端

## 备注
- 遵循设计原则：日志委托给 message 模块，ai_cli 不维护日志系统
- 模型优先级：YOLO 推理优先使用 AI 模块，回退到 CV 模块
- 阻断点记录：见 docs/ai_cli_blocking_阻断性问题.md
- **P2/P3 进度**：见 docs/ai_cli_p2_p3_progress.md