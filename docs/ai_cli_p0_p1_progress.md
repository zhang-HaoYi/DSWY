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

## 待推进

### 输出委托给 message 模块
- [ ] `cli_utils.h` 输出函数底层改用 `MES::print`
- [ ] 所有命令文件统一使用 `MES::print` 输出

### 命令行解析委托给 argparse
- [ ] 各命令的 parse_*_args 函数改用 `argparse::ArgumentParser`
- [ ] `main.cpp` 命令分发改用 argparse

## 备注
- 遵循设计原则：日志委托给 message 模块，ai_cli 不维护日志系统
- 模型优先级：YOLO 推理优先使用 AI 模块，回退到 CV 模块
- 阻断点记录：见 docs/ai_cli_blocking_阻断性问题.md