# YOLO - 目标检测模块

基于ONNX Runtime的YOLOv8目标检测实现，支持CPU和GPU推理。

## 功能特性

- **YOLOv8推理**: 支持YOLOv8系列模型（n/s/m/l/x）
- **多后端支持**: CPU推理（默认），可选CUDA GPU加速
- **深度信息集成**: 支持深度图输入，提供目标深度信息
- **COCO 80类**: 预定义COCO数据集80个类别标签
- **自动预处理**: Letterbox预处理，保持宽高比
- **NMS后处理**: 非极大值抑制，消除重复检测框
- **可视化输出**: 可选显示检测结果，包含边界框、类别、置信度和深度信息

## 文件结构

```
yolo/
├── yolo.h                  # 主入口头文件（包含所有功能）
├── yolo_types.h            # 核心类型定义（yolo_task_token, yolo_class_type）
├── yolo_types_impl.h       # 类型实现（init 函数）
├── COCO_80.h               # COCO 80类标签定义
├── analysis/               # 解析模块
│   ├── analysis.h          # 解析汇总头文件
│   └── v8/                 # YOLOv8 解析实现
│       └── analysis.h      # v8 解析函数
├── utils/                  # 工具模块
│   ├── utils.h             # 工具汇总头文件
│   ├── depth_utils.h       # 深度处理工具
│   ├── visualize.h         # 可视化工具
│   └── coord_transform.h   # 坐标转换工具
└── old/                    # 旧版本实现（归档）
    ├── classes.h           # 旧类别管理
    ├── dataset.h           # 旧数据集管理
    ├── model_warehouse.h   # 旧模型仓库
    └── yolov8.h            # 旧YOLOv8实现
```

## 核心组件

### 1. yolo_task_token 结构体

YOLO推理任务令牌，包含模型配置、输入数据和ONNX Runtime会话信息。

```cpp
struct yolo_task_token {
    // 模型配置
    float CONF_THRESHOLD = 0.25f;   // 置信度阈值
    float NMS_THRESHOLD = 0.45f;    // NMS阈值
    int INPUT_SIZE = 640;           // 模型输入尺寸（宽高相等）
    std::filesystem::path MODEL_PATH = "res\\yolo\\models\\yolov8n.onnx"; // 模型路径
    
    // 输入数据
    std::shared_ptr<cv::Mat> img_rgb = nullptr;  // 输入RGB图像
    std::shared_ptr<cv::Mat> img_dep = nullptr;  // 深度图像（可选）
    float dep_scale = 1.0f;  // 深度缩放因子
    
    // 初始化方法
    void init(std::string env_name="yolo", int onnx_threads = 1, bool use_cpu = true);
};
```

### 2. yolo_class_type 结构体

检测结果类型，包含类别、置信度、边界框和深度信息。

```cpp
struct yolo_class_type {
    float cx, cy;      // 中心坐标
    float z;           // 深度（米）
    std::string id;    // 类别名称
    cv::Rect box;      // 边界框
};
```

### 3. 核心函数

#### inference()
YOLO通用推理函数，输入原始图像，返回模型输出的所有类别置信度。

```cpp
std::vector<Ort::Value> inference(yolo_task_token& token);
```

#### analysis_v8()
解析YOLOv8模型输出，执行NMS后处理，返回检测结果。

```cpp
std::vector<yolo_class_type> analysis_v8(
    yolo_task_token& token,
    const std::vector<Ort::Value>& output_tensors,
    const std::vector<std::string>& class_names,
    bool show = false
);
```

#### letterbox()
Letterbox预处理：保持宽高比，填充至正方形。

```cpp
static cv::Mat letterbox(yolo_task_token& token, int target_size);
```

### 4. 工具模块

#### 深度处理工具
```cpp
namespace CV::yolo::utils {
    // 计算指定点的深度值（窗口平均）
    float compute_depth_at_point(const cv::Mat& depth, int cx, int cy, 
                                  float dep_scale = 0.001f, int half_win = 2);
}
```

#### 可视化工具
```cpp
namespace CV::yolo::utils {
    // 可视化检测结果
    void visualize_detections(cv::Mat& img, 
                              const std::vector<detection_visual_info>& detections,
                              bool log_enable = false);
}
```

#### 坐标转换工具
```cpp
namespace CV::yolo::utils {
    // Letterbox 坐标转原始图像坐标
    coord_transform_result transform_letterbox_to_original(
        float cx, float cy, float w, float h,
        int pad_left, int pad_top, float scale,
        int orig_width, int orig_height);
}
```

## 使用示例

### 基本使用

```cpp
#include "yolo/yolo.h"
#include "yolo/COCO_80.h"

int main() {
    // 1. 创建任务令牌
    CV::yolo::yolo_task_token token;
    
    // 2. 配置参数
    token.CONF_THRESHOLD = 0.5f;
    token.NMS_THRESHOLD = 0.45f;
    token.MODEL_PATH = "path/to/yolov8n.onnx";
    
    // 3. 初始化ONNX Runtime会话
    token.init("yolo_env", 1, true);  // 环境名, 线程数, 使用CPU
    
    // 4. 加载图像
    token.img_rgb = std::make_shared<cv::Mat>(cv::imread("test.jpg"));
    
    // 5. 执行推理
    auto outputs = CV::yolo::inference(token);
    
    // 6. 解析结果
    auto detections = CV::yolo::analysis_v8(token, outputs, CV::yolo::COCO_80, true);
    
    // 7. 处理检测结果
    for (const auto& det : detections) {
        std::cout << "类别: " << det.id 
                  << " 中心: (" << det.cx << ", " << det.cy << ")"
                  << " 深度: " << det.z << "m"
                  << std::endl;
    }
    
    return 0;
}
```

### 带深度信息的检测

```cpp
// 加载深度图
token.img_dep = std::make_shared<cv::Mat>(cv::imread("depth.png", cv::IMREAD_UNCHANGED));
token.dep_scale = 0.001f;  // 深度图单位转换为米

// 执行推理（自动读取深度信息）
auto detections = CV::yolo::analysis_v8(token, outputs, CV::yolo::COCO_80, false);

// 检测结果包含深度信息
for (const auto& det : detections) {
    if (det.z > 0) {
        std::cout << det.id << " 距离: " << det.z << "米" << std::endl;
    }
}
```

### 自定义类别标签

```cpp
// 使用自定义类别标签
std::vector<std::string> custom_classes = {"cat", "dog", "bird"};
auto detections = CV::yolo::analysis_v8(token, outputs, custom_classes, false);
```

### 使用工具模块

```cpp
#include "yolo/yolo.h"

// 使用深度处理工具
float depth = CV::yolo::utils::compute_depth_at_point(*token.img_dep, 320, 240, 0.001f);

// 使用坐标转换工具
auto result = CV::yolo::utils::transform_letterbox_to_original(
    320.0f, 240.0f, 100.0f, 80.0f,
    token.pad_left, token.pad_top, token.scale,
    token.img_rgb->cols, token.img_rgb->rows);

// 使用可视化工具
std::vector<CV::yolo::utils::detection_visual_info> vis_info;
// ... 填充 vis_info ...
CV::yolo::utils::visualize_detections(*token.img_rgb, vis_info, true);
```

## 依赖项

### 必需依赖
- **OpenCV 4.x**: 图像处理和显示
- **ONNX Runtime**: 模型推理引擎
- **C++17**: 文件系统和语言特性

### 可选依赖
- **CUDA + cuDNN**: GPU加速（需编译时启用`USE_CUDA`宏）

### 模型要求
- **格式**: ONNX格式
- **输入**: `[1, 3, 640, 640]` RGB图像，归一化到[0,1]
- **输出**: `[1, 84, 8400]`（4个坐标 + 80个类别置信度）
- **推荐**: 使用Ultralytics官方导出工具

## 配置参数

### 模型参数
| 参数 | 默认值 | 说明 |
|------|--------|------|
| `CONF_THRESHOLD` | 0.25f | 置信度阈值，低于此值的检测框被过滤 |
| `NMS_THRESHOLD` | 0.45f | NMS IoU阈值，重叠度高于此值的框被抑制 |
| `INPUT_SIZE` | 640 | 模型输入尺寸（宽高相等） |
| `MODEL_PATH` | `res/yolo/models/yolov8n.onnx` | ONNX模型路径（跨平台） |

> **注**：`MODEL_PATH` 使用 `std::filesystem::path` 构造，自动适配 Windows/Linux 路径分隔符。

### 推理参数
| 参数 | 默认值 | 说明 |
|------|--------|------|
| `onnx_threads` | 1 | ONNX Runtime线程数 |
| `use_cpu` | true | 是否使用CPU推理（false时尝试CUDA） |
| `dep_scale` | 1.0f | 深度图缩放因子（单位转换） |

## 性能优化

### CPU优化
- 增加`onnx_threads`线程数（建议CPU核心数）
- 使用较小的模型（yolov8n < yolov8s < yolov8m）
- 降低`INPUT_SIZE`（如320或480）

### GPU加速
- 编译时定义`USE_CUDA`宏
- 链接ONNX Runtime CUDA提供者库
- 确保CUDA和cuDNN版本兼容

### 内存优化
- 复用`yolo_task_token`对象
- 避免频繁创建`cv::Mat`
- 使用`shared_ptr`管理图像数据

## 已知限制

1. **模型格式**: 仅支持ONNX格式，不支持PyTorch/TensorFlow直接推理
2. **输入尺寸**: 必须为正方形（宽高相等）
3. **深度信息**: 需要额外的深度图输入，否则深度值为0
4. **类别数量**: 默认支持80类（COCO），自定义模型需修改类别标签

## 调试选项

### 日志输出
```cpp
// 启用详细日志
MES::log_enable = true;

// 检测结果可视化
auto detections = CV::yolo::analysis_v8(token, outputs, CV::yolo::COCO_80, true);
```

### 输出信息
- 模型加载状态
- 输入/输出张量形状
- 检测框坐标和置信度
- 深度读取状态

## 示例模型

推荐使用Ultralytics官方预训练模型：
- `yolov8n.onnx` - 纳秒级推理，适合实时应用
- `yolov8s.onnx` - 平衡精度和速度
- `yolov8m.onnx` - 更高精度，较慢推理

下载地址: [Ultralytics YOLOv8](https://github.com/ultralytics/ultralytics)

## 架构设计

### 模块化设计原则

本模块采用分层架构设计，遵循单一职责原则：

1. **类型层** (`yolo_types.h`): 定义核心数据结构，无依赖
2. **实现层** (`yolo_types_impl.h`): 实现类型方法，依赖外部库
3. **工具层** (`utils/`): 提供通用工具函数，可独立使用
4. **解析层** (`analysis/`): 实现模型输出解析，按版本组织
5. **入口层** (`yolo.h`): 敟一对外接口，组合所有功能

### 扩展性设计

- **新版本支持**: 在 `analysis/` 下创建新版本目录（如 `v9/`, `v10/`）
- **自定义工具**: 在 `utils/` 下添加新的工具函数
- **类型扩展**: 在 `yolo_types.h` 中扩展数据结构

## 相关文档

- [ONNX Runtime文档](https://onnxruntime.ai/docs/)
- [OpenCV文档](https://docs.opencv.org/)
- [Ultralytics YOLOv8文档](https://docs.ultralytics.com/)

## 许可证

MIT License
