# AI 黑盒推理框架（AI::inference）

「加载即用、链式调用、结果类型安全」的统一模型推理入口。命名空间 `AI::inference`，实现并入现有静态库 `mylib_ai_network`（源码 `src/ai_network/inference/`）。

设计文档：`docs/compose/specs/2026-08-24-blackbox-inference-framework-design.md`（状态：核心已实施，S11 步骤 1-3）。

## 职责

- **统一入口**：`from("model.pt").device(...).run(...)` 一步完成模型识别、加载、预处理、前向、后处理。
- **黑盒路由**：`model_registry` 按「文件扩展名 → 各适配器 `can_load()`（内容式探测）」自动路由模型类型，无需关心底层网络类。
- **类型安全结果**：`inference_result` 携带原始 `tensor_data` 与专用包装（`detect_result` / `classify_result`），`as<T>()` / `output<T>()` 提取。
- **设备可选**：`auto`（RHI 最优 → CPU 回退）/ `cpu` / `rhi-gl` / `rhi-dx`。

## 关键文件

| 文件 | 说明 |
|------|------|
| `inference.h` | 统一入口（聚合 include） |
| `inference_builder.h` | 链式 API：`from()`/`device()`/`preprocess()`/`conf_threshold()`/`iou_threshold()`/`max_detections()`/`run()`/`meta()` |
| `inference_result.h` | `tensor_data`、`detect_result`、`classify_result`、`inference_result` |
| `model_adapter.h` | `model_adapter_base`、`model_meta`、`device_config`、`inference_config` |
| `model_registry.h` | 文件→适配器路由 + `REGISTER_MODEL_ADAPTER` 宏 |
| `device_selector.h` | `resolve()`/`normalize()`/`to_network_device()`/`is_rhi()` |
| `adapters/yolo_adapter.h` | YOLOv8 适配器（注册宏置于头文件末尾） |

源码位于 `src/ai_network/inference/`：`inference_builder.cpp`、`inference_result.cpp`、`model_registry.cpp`、`device_selector.cpp`、`adapters/yolo_adapter.cpp`。

## 使用示例

```cpp
#include "AI/inference/inference.h"
using namespace AI::inference;

// YOLOv8 目标检测（HWC 像素 + 宽高）
auto res = from("yolov8n.pt")
    .device("auto")
    .conf_threshold(0.25f)
    .iou_threshold(0.45f)
    .run(image_data, w, h);

if (res.ok()) {
    auto det = res.output<detect_result>();   // 坐标已映射回原图
    for (auto& d : det.detections)
        std::cout << d.label << ": " << d.confidence << "\n";
    std::cout << "推理耗时: " << res.elapsed_ms() << " ms\n";
}

// 直接输入模型张量
auto out = from("model.pt")
    .device("cpu")
    .run(input_tensor)
    .output<tensor_data>();
```

## 依赖

- `AI::network`（`network_base::predict()` 等推理侧能力）
- `mylib::result`（`include/mylib/result.hpp`，错误承载，不抛异常）
- `mylib_ai_network` 静态库（链接后自动静态注册已 include 的适配器）