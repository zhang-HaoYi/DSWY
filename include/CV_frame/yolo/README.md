# YOLO 模块

基于 ONNX Runtime 的 YOLO 目标检测模块，支持 YOLOv8 模型推理，提供目标检测、深度估计和可视化功能。

## 模块概述

本模块封装了 YOLO 系列模型的推理流程，主要特性：

- **ONNX Runtime 推理**：支持 CPU/CUDA 加速
- **YOLOv8 支持**：完整的 YOLOv8 模型推理与后处理
- **深度信息融合**：支持 RGB-D 相机的深度图融合
- **可视化工具**：内置检测结果可视化函数
- **COCO 80 类别**：预定义 COCO 数据集 80 个类别标签

## 支持的 YOLO 版本

| 版本 | 状态 | 说明 |
|------|------|------|
| YOLOv8 | ✅ 已支持 | 目标检测模型，输出形状 `[1, 84, 8400]` |

## 目录结构

```
yolo/
├── analysis/              # 分析模块
│   ├── analysis.h         # 分析模块入口
│   └── v8/
│       └── analysis.h     # YOLOv8 后处理实现
├── old/                   # 旧版本实现（已废弃）
│   ├── classes.h
│   ├── dataset.h
│   ├── model_warehouse.h
│   └── yolov8.h
├── utils/                 # 工具函数
│   ├── utils.h            # 工具模块入口
│   ├── coord_transform.h  # 坐标转换
│   ├── depth_utils.h      # 深度计算工具
│   └── visualize.h        # 可视化工具
├── COCO_80.h              # COCO 80 类别定义
├── yolo.h                 # 模块主接口
├── yolo_types.h           # 类型定义
└── yolo_types_impl.h      # 类型实现
```

## 核心类型

### yolo_task_token

推理任务令牌，封装模型配置与运行时状态：

```cpp
struct yolo_task_token {
    float CONF_THRESHOLD = 0.25f;    // 置信度阈值
    float NMS_THRESHOLD = 0.45f;     // NMS 阈值
    int   INPUT_SIZE = 640;          // 输入尺寸
    
    std::shared_ptr<cv::Mat> img_rgb;  // RGB 图像
    std::shared_ptr<cv::Mat> img_dep;  // 深度图（可选）
    float dep_scale = 1.0f;            // 深度缩放因子
    
    void init(std::string env_name = "yolo",
              std::filesystem::path model_path = "res/yolo/models/yolov8n.onnx",
              int onnx_threads = 1,
              bool use_cpu = true);
};
```

### yolo_class_type

检测结果类型：

```cpp
struct yolo_class_type {
    float cx, cy;           // 中心点坐标
    float z;                // 深度值（米）
    float confidence;       // 置信度
    std::string id;         // 类别名称
    cv::Rect box;           // 边界框
};
```

## 使用示例

### 基础目标检测

```cpp
#include "CV_frame/yolo/yolo.h"

int main() {
    // 1. 创建任务令牌并初始化
    CV::yolo::yolo_task_token token;
    token.init("yolo_env", "res/yolo/models/yolov8n.onnx", 1, true);
    
    if (!token.is_init) {
        std::cerr << "初始化失败" << std::endl;
        return -1;
    }
    
    // 2. 加载图像
    cv::Mat img = cv::imread("test.jpg");
    token.img_rgb = std::make_shared<cv::Mat>(img);
    
    // 3. 执行推理
    std::vector<Ort::Value> outputs = CV::yolo::inference(token);
    
    // 4. 解析结果
    std::vector<CV::yolo::yolo_class_type> results = 
        CV::yolo::analysis_v8(token, outputs, CV::yolo::COCO_80, true);
    
    // 5. 输出检测结果
    for (const auto& det : results) {
        std::cout << "检测到: " << det.id 
                  << " 置信度: " << det.confidence 
                  << " 位置: (" << det.cx << ", " << det.cy << ")" 
                  << std::endl;
    }
    
    return 0;
}
```

### RGB-D 深度融合检测

```cpp
#include "CV_frame/yolo/yolo.h"

int main() {
    CV::yolo::yolo_task_token token;
    token.init("yolo_env", "res/yolo/models/yolov8n.onnx");
    
    // 加载 RGB 图像
    cv::Mat rgb = cv::imread("rgb.jpg");
    token.img_rgb = std::make_shared<cv::Mat>(rgb);
    
    // 加载深度图
    cv::Mat depth = cv::imread("depth.png", cv::IMREAD_UNCHANGED);
    token.img_dep = std::make_shared<cv::Mat>(depth);
    token.dep_scale = 0.001f;  // 深度单位转换（毫米转米）
    
    // 执行推理
    auto outputs = CV::yolo::inference(token);
    auto results = CV::yolo::analysis_v8(token, outputs, CV::yolo::COCO_80, true);
    
    // 输出带深度的检测结果
    for (const auto& det : results) {
        std::cout << "目标: " << det.id 
                  << " 位置: (" << det.cx << ", " << det.cy << ", " << det.z << "m)"
                  << std::endl;
    }
    
    return 0;
}
```

### 自定义置信度与 NMS 阈值

```cpp
CV::yolo::yolo_task_token token;
token.CONF_THRESHOLD = 0.5f;   // 提高置信度阈值
token.NMS_THRESHOLD = 0.3f;    // 降低 NMS 阈值
token.INPUT_SIZE = 640;        // 输入尺寸

token.init("yolo", "yolov8n.onnx");
```

### 使用 CUDA 加速

```cpp
CV::yolo::yolo_task_token token;
// use_cpu = false 启用 CUDA（需编译时定义 USE_CUDA）
token.init("yolo", "yolov8n.onnx", 4, false);
```

## 工具函数

### 坐标转换

将 letterbox 处理后的坐标转换回原图坐标：

```cpp
#include "CV_frame/yolo/utils/coord_transform.h"

auto result = CV::yolo::utils::transform_letterbox_to_original(
    cx, cy, w, h,           // letterbox 坐标
    pad_left, pad_top,      // 填充偏移
    scale,                  // 缩放比例
    orig_width, orig_height // 原图尺寸
);

if (result.valid) {
    // 使用 result.x, result.y, result.width, result.height
}
```

### 深度计算

计算指定点的深度值：

```cpp
#include "CV_frame/yolo/utils/depth_utils.h"

float depth = CV::yolo::utils::compute_depth_at_point(
    depth_image,    // 深度图
    cx, cy,         // 中心点坐标
    0.001f,         // 深度缩放因子
    2               // 采样窗口半径
);
```

### 可视化

绘制检测结果：

```cpp
#include "CV_frame/yolo/utils/visualize.h"

std::vector<CV::yolo::utils::detection_visual_info> detections;
// ... 填充 detections

CV::yolo::utils::visualize_detections(img, detections, true);
cv::imshow("result", img);
cv::waitKey(0);
```

## 依赖关系

### 外部依赖

| 依赖 | 版本要求 | 说明 |
|------|----------|------|
| OpenCV | >= 4.0 | 图像处理、DNN 模块 |
| ONNX Runtime | >= 1.0 | 模型推理引擎 |

### 内部依赖

| 模块 | 说明 |
|------|------|
| `message/print.hpp` | 日志输出 |
| `file/path.hpp` | 路径处理 |
| `CV_frame/cv_frame.h` | CV 框架基础 |

## 模型格式

支持 ONNX 格式的 YOLOv8 模型：

- 输入：`[1, 3, 640, 640]` (NCHW)
- 输出：`[1, 84, 8400]` (YOLOv8 格式)

模型导出示例（Python）：

```python
from ultralytics import YOLO

model = YOLO("yolov8n.pt")
model.export(format="onnx", imgsz=640)
```

## 注意事项

1. **模型路径**：支持相对路径和绝对路径，相对路径基于可执行文件所在目录
2. **深度图格式**：支持 `CV_16U`、`CV_32F`、`CV_16S` 三种深度图格式
3. **CUDA 支持**：需在编译时定义 `USE_CUDA` 宏
4. **线程数**：`onnx_threads` 参数控制 ONNX Runtime 的推理线程数

## API 参考

### 命名空间

```cpp
namespace CV::yolo {
    // 主接口
    std::vector<Ort::Value> inference(yolo_task_token& token);
    std::vector<yolo_class_type> analysis_v8(...);
    
    // 类别标签
    const std::vector<std::string> COCO_80;
    
    namespace analysis {
        namespace v8 {
            std::vector<yolo_class_type> analysis_v8(...);
        }
    }
    
    namespace utils {
        // 工具函数
        coord_transform_result transform_letterbox_to_original(...);
        float compute_depth_at_point(...);
        void visualize_detections(...);
    }
}
```
