# ai\_cli 重构方案

## 一、设计原则

### 1. 库优先原则

通用功能应作为库组件实现，而非 ai\_cli 专属：

- **数据集加载器** → `AI/network/api/data_loader.h`（已有），扩展至兼容层
- **模型管理** → `AI/network/api/model_io.h`（已有），扩展功能
- **日志系统** → 委托给 `message` 模块，ai\_cli 不维护
- **GPU 后端选择** → 扩展 `AI/network/gpu/gpu_backend.h`

### 2. 模块职责划分

| 模块                        | 职责                | 说明           |
| ------------------------- | ----------------- | ------------ |
| `AI::network`             | 原生网络训练/推理         | 核心能力         |
| `AI::network::compatible` | 兼容网络支持            | YOLOv8 等     |
| `AI::client`              | LLM 客户端           | 远程 API 调用    |
| `CV::yolo`                | ONNX Runtime YOLO | 推理回退方案       |
| `CV::gpu`                 | 图像 GPU 处理         | 缩放/插值        |
| `message`                 | 日志/输出             | ai\_cli 委托使用 |

***

## 二、ai\_cli 目录结构

```
ai_cli/
├── main.cpp                      # 主入口
├── cli_utils.h                   # CLI 专用工具（参数解析、格式化输出）
├── config.h                      # ai_cli 配置（非库配置）
│
├── commands/                     # 子命令
│   ├── chat_cmd.h                # 对话
│   ├── train_cmd.h               # 训练
│   ├── infer_cmd.h               # 推理
│   ├── model_cmd.h               # 模型管理
│   ├── image_cmd.h               # 图像处理
│   ├── camera_cmd.h              # 相机
│   └── test_cmd.h                # 测试入口
│       ├── test_bench.h
│       ├── test_gpu.h
│       ├── test_yolov8.h
│       └── test_unit.h
│
└── res/                          # ai_cli 资源（自维护）
    ├── config.json
    └── models/                   # 模型存储
        ├── native/
        └── compatible/
```

***

## 三、库层扩展需求

### 3.1 数据集加载器扩展

**位置**: `AI/network/api/data_loader.h`

**扩展内容**:

```cpp
namespace AI::network::api {

// 数据集格式枚举
enum class dataset_format {
    CSV,        // CSV 文件
    YOLO,       // YOLO 格式（图像 + 标注）
    COCO,       // COCO JSON 格式
    MNIST,      // MNIST 二进制格式
    MEMORY      // 内存生成（xor/spiral/sin/circle）
};

// 扩展数据集类
class dataset_loader {
public:
    // 从文件加载
    static std::shared_ptr<dataset> load(
        const std::string& path,
        dataset_format format,
        const dataset_config& config = {}
    );

    // 生成内置数据集
    static std::shared_ptr<dataset> generate(
        const std::string& type,  // xor, spiral, sin, circle
        const dataset_config& config = {}
    );

    // 图像数据集（用于 CNN/YOLO）
    struct image_dataset {
        std::vector<std::string> image_paths;
        std::vector<std::vector<float>> labels;  // 边界框/类别
        std::vector<std::string> class_names;
    };
    static image_dataset load_image_dataset(
        const std::string& path,
        dataset_format format  // YOLO, COCO
    );
};

} // namespace AI::network::api
```

**延伸至兼容层**: `AI/network/Compatible/yolov8/dataset_adapter.h`

```cpp
namespace AI::network::compatible::yolov8 {

// YOLO 数据集适配器
class yolov8_dataset_adapter {
public:
    // 加载 YOLO 格式数据集
    static api::dataset_loader::image_dataset load_yolo(
        const std::string& data_yaml_path
    );

    // 加载 COCO 格式数据集
    static api::dataset_loader::image_dataset load_coco(
        const std::string& annotation_json,
        const std::string& images_dir
    );

    // 数据增强
    static image_dataset augment(
        const image_dataset& source,
        const augment_config& config
    );
};

} // namespace AI::network::compatible::yolov8
```

***

### 3.2 GPU 后端选择器扩展

**位置**: `AI/network/gpu/gpu_backend.h`

**扩展内容**:

```cpp
namespace AI::network::gpu {

// 平台默认优先级
inline std::vector<gpu_backend_type> get_platform_priority() {
#if defined(_WIN32)
    return {gpu_backend_type::dx12, gpu_backend_type::opengl};
#else
    return {gpu_backend_type::vulkan, gpu_backend_type::opengl};
#endif
}

// 自动选择最佳后端
inline gpu_backend_type select_best_backend() {
    for (auto backend : get_platform_priority()) {
        if (is_backend_available(backend)) {
            return backend;
        }
    }
    return gpu_backend_type::none;  // 回退 CPU
}

// 检查后端可用性
inline bool is_backend_available(gpu_backend_type type) {
    // 实现检测逻辑
    switch (type) {
        case gpu_backend_type::dx12:
            #ifdef _WIN32
            return true;  // 实际应检测
            #else
            return false;
            #endif
        case gpu_backend_type::opengl:
            return true;  // 跨平台
        case gpu_backend_type::vulkan:
            // 检测 Vulkan 可用性
            return false;  // 待实现
        default:
            return false;
    }
}

} // namespace AI::network::gpu
```

***

### 3.3 模型导出扩展

**位置**: `AI/network/api/model_io.h`

**扩展内容**:

```cpp
namespace AI::network::api {

// 导出格式枚举
enum class export_format {
    NATIVE,     // 原生二进制格式
    ONNX,       // ONNX 格式
    PT,         // PyTorch 格式（兼容层）
    GGUF        // GGUF 格式（未来）
};

// 模型导出器
class model_exporter {
public:
    // 导出模型
    static bool export_model(
        network_base* model,
        const std::string& output_path,
        export_format format,
        const export_config& config = {}
    );

    // 格式转换
    static bool convert(
        const std::string& input_path,
        const std::string& output_path,
        export_format input_format,
        export_format output_format
    );
};

} // namespace AI::network::api
```

***

## 四、子命令设计

### 4.1 chat - 对话命令

```bash
# 远程 API（AI::client）
ai_cli chat --backend ollama --model qwen2.5:7b --stream
ai_cli chat --backend openai --model gpt-4o

# 本地模型（未来支持 GGUF）
ai_cli chat --local --model ./models/qwen.gguf
```

**实现要点**:

- 使用 `AI::client` 模块
- 日志输出使用 `message` 模块的 `print()` 函数
- 本地模型推理待 GGUF 支持后实现

***

### 4.2 train - 训练命令

```bash
# 原生网络训练（委托 AI::network::network）
ai_cli train --type mlp --dataset xor --layers 2,8,1 --epochs 1000
ai_cli train --type cnn --dataset mnist --config train.yaml

# 兼容网络训练（委托 AI::network::compatible）
ai_cli train --type yolov8 --data ./coco.yaml --epochs 100

# 黑盒网络训练（委托 network_base）
ai_cli train --type blackbox --model ./model.onnx --data ./data.csv

# 配置文件
ai_cli train --config train.yaml
```

**训练配置示例** (`train.yaml`):

```yaml
type: yolov8
model: yolov8n.pt
data:
  path: ./coco128
  format: yolo
  classes: [person, car, dog]
training:
  epochs: 100
  batch_size: 16
  learning_rate: 0.001
  optimizer: adam
device: auto        # auto, cpu, gpu
export:
  format: native    # native, onnx
  path: ./output/model.bin
```

**实现要点**:

- 原生网络：委托 `AI::network::network::fit()`
- 兼容网络：委托 `AI::network::compatible::yolov8`（需完整反向传播）
- 黑盒网络：委托 `network_base::train()`
- GPU 后端：使用 `gpu::select_best_backend()`
- 数据加载：使用 `api::dataset_loader`

***

### 4.3 infer - 推理命令

```bash
# 原生网络推理
ai_cli infer --model ./model.bin --input ./data.txt

# YOLO 推理（优先 AI 模块）
ai_cli infer --type yolov8 --model yolov8n --input ./image.jpg

# 回退到 CV::yolo（ONNX Runtime）
ai_cli infer --type yolov8 --model yolov8n.onnx --input ./image.jpg --backend onnx

# 批量推理
ai_cli infer --type yolov8 --model yolov8n --input ./images/ --batch

# 视频推理
ai_cli infer --type yolov8 --model yolov8n --input ./video.mp4 --output ./result.mp4
```

**推理优先级**:

1. **AI 模块优先**: `AI::network::compatible::yolov8`
2. **CV 模块回退**: `CV::yolo`（ONNX Runtime）

**实现要点**:

- YOLO 推理优先使用 AI 模块（原生实现）
- 若模型为 `.onnx` 格式或指定 `--backend onnx`，回退到 CV 模块
- GPU 后端自动选择

***

### 4.4 model - 模型管理命令

```bash
# 列出模型
ai_cli model list
ai_cli model list --type native
ai_cli model list --type compatible

# 模型信息
ai_cli model info yolov8n

# 导出模型（原生或兼容格式）
ai_cli model export ./model.bin --format native --output ./exported/
ai_cli model export ./model.bin --format onnx --output ./exported/
ai_cli model export ./yolov8n.pt --format compatible --output ./exported/

# 格式转换
ai_cli model convert yolov8n.pt yolov8n.bin --type native

# 删除模型
ai_cli model rm yolov8n
```

**实现要点**:

- 使用 `api::model_exporter` 进行导出/转换
- 模型存储在 `res/models/` 目录

***

### 4.5 image - 图像处理命令

```bash
# 图像缩放（CV::gpu）
ai_cli image upscale --input ./img.jpg --output ./out.jpg --scale 2.0
ai_cli image upscale --input ./img.jpg --output ./out.jpg --size 1920x1080

# 帧插值
ai_cli image interpolate --input ./frame1.jpg ./frame2.jpg --output ./frames/ --factor 2

# 批量处理
ai_cli image upscale --input ./images/ --output ./output/ --scale 2.0 --batch

# GPU 后端指定
ai_cli image upscale --input ./img.jpg --output ./out.jpg --scale 2.0 --gpu dx12
```

**实现要点**:

- 使用 `CV::gpu::upscale()` 等函数
- GPU 失败自动回退 CPU（CV 模块已实现）

***

### 4.6 camera - 相机命令

```bash
# 列出相机
ai_cli camera list

# 采集图像
ai_cli camera capture --device 0 --output ./capture.jpg

# 实时推理
ai_cli camera stream --device 0 --model yolov8n --show

# RealSense 支持
ai_cli camera realsense --mode depth --output ./depth.png
```

**实现要点**:

- 使用 `CV::camera` 模块
- 实时推理结合 infer 命令逻辑

***

### 4.7 test - 测试命令

```bash
ai_cli test bench --layers 784,256,10
ai_cli test gpu --backend auto
ai_cli test yolov8 --test-all
ai_cli test all
```

**实现要点**:

- 整合现有 `bench_mode.h`、`gpu_mode.h`、`yolov8_mode.h`
- 作为 `test` 子命令的子命令

***

## 五、GPU 后端策略

### 5.1 默认优先级

| 平台      | 优先级             |
| ------- | --------------- |
| Windows | DX12 > OpenGL   |
| Linux   | Vulkan > OpenGL |
| macOS   | Metal > OpenGL  |

### 5.2 自动选择流程

```cpp
// ai_cli 内部使用
auto gpu_type = AI::network::gpu::select_best_backend();

if (gpu_type == AI::network::gpu::gpu_backend_type::none) {
    print(MES::_warn, "GPU 不可用，使用 CPU");
    // 回退到 CPU
}
```

### 5.3 手动指定

```bash
ai_cli train --device gpu:dx12 ...
ai_cli infer --device gpu:opengl ...
ai_cli image upscale --gpu dx12 ...
```

***

## 六、阻断性问题处理

### 6.1 记录机制

遇到阻断性问题时：

1. 在 `docs/ai_cli_blocking_阻断性问题.md` 记录
2. 代码中添加 `TODO` 注释
3. 跳过该功能或停止开发

### 6.2 已知阻断点

| 问题        | 描述                  | 状态  |
| --------- | ------------------- | --- |
| YOLOv8 训练 | 需要完整的反向传播实现         | 阻断  |
| GGUF 支持   | 未来扩展，需要实现 GGUF 解析器  | 待开发 |
| Vulkan 后端 | 跨平台，需要实现 Vulkan RHI | 待开发 |

***

## 七、资源管理

### 7.1 ai\_cli 资源目录

```
ai_cli/res/
├── config.json           # ai_cli 配置
├── models/               # 模型存储
│   ├── native/           # 原生模型
│   └── compatible/       # 兼容模型
└── datasets/             # 数据集缓存（可选）
```

### 7.2 配置文件示例

```json
{
    "version": "1.0.0",
    "default_gpu": "auto",
    "model_dir": "./res/models",
    "log_level": "info",
    "cache_dir": "./res/cache"
}
```

***

## 八、实现优先级

### P0 - 测试整合（优先）

| 任务                                   | 工作量 |
| ------------------------------------ | --- |
| 创建 `test_cmd.h` 统一入口                 | 小   |
| 迁移 `bench_mode.h` → `test_bench.h`   | 小   |
| 迁移 `gpu_mode.h` → `test_gpu.h`       | 小   |
| 迁移 `yolov8_mode.h` → `test_yolov8.h` | 小   |
| 更新 `main.cpp`                        | 小   |

### P1 - 库层扩展

| 任务                      | 工作量 |
| ----------------------- | --- |
| 扩展 `data_loader.h`      | 中   |
| 扩展 `gpu_backend.h` 后端选择 | 小   |
| 扩展 `model_io.h` 导出功能    | 中   |
| YOLOv8 数据集适配器           | 中   |

### P2 - 子命令实现

| 任务                | 工作量 |
| ----------------- | --- |
| 增强 `train_cmd.h`  | 中   |
| 创建 `infer_cmd.h`  | 中   |
| 创建 `model_cmd.h`  | 中   |
| 创建 `image_cmd.h`  | 小   |
| 创建 `camera_cmd.h` | 小   |

### P3 - 高级功能

| 任务              | 工作量 |
| --------------- | --- |
| YOLOv8 训练（可能阻断） | 大   |
| GGUF 支持         | 大   |
| Vulkan 后端       | 大   |

***

## 九、预期用法总览

```bash
# 对话
ai_cli chat --backend ollama --model qwen2.5:7b

# 训练
ai_cli train --type mlp --dataset xor --epochs 1000
ai_cli train --type yolov8 --data ./coco.yaml --epochs 100

# 推理
ai_cli infer --type yolov8 --model yolov8n --input ./image.jpg

# 模型管理
ai_cli model list
ai_cli model export ./model.bin --format onnx --output ./exported/

# 图像处理
ai_cli image upscale --input ./img.jpg --output ./out.jpg --scale 2.0

# 相机
ai_cli camera stream --device 0 --model yolov8n --show

# 测试
ai_cli test all

# 版本
ai_cli version
```

***

## 十、注意事项

1. **日志委托**: 所有日志输出使用 `message` 模块的 `print()` 函数，ai\_cli 不自行维护日志系统
2. **库优先**: 通用功能优先扩展到库层，ai\_cli 仅作为 CLI 入口
3. **GPU 自动选择**: 默认使用 `gpu::select_best_backend()`，支持手动指定
4. **模型优先级**: YOLO 推理优先使用 AI 模块，回退到 CV 模块（但注意，cv模块也仅支持yolov8）
5. **阻断记录**: 遇到阻断性问题立即记录到 `docs/ai_cli_blocking_阻断性问题.md`

