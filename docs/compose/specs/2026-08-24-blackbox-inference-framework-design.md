# AI 模块黑盒推理框架设计

**日期**: 2026-08-24
**状态**: 核心已实施
**作者**: MiMoCode Compose

---

## [S0] 实施进度（2026-08-26 更新）

**状态：核心已实施** —— 设计落地为 `include/AI/inference/`（头文件）与 `src/ai_network/inference/`（源文件；因并入现有静态库 `mylib_ai_network`，源文件归入该库的 `inference/` 子目录，而非独立的 `src/AI/inference/`）。

### 已实施（对应 S11 步骤 1-3）
- **S11-1 基础设施**：`model_adapter_base` + `model_registry` + `device_selector` 全部落地。
- **S11-2 YOLOv8 适配器**：`yolo_adapter`（复用 `yolov8_network::load/predict` + `parse_detections`，自实现 letterbox(640) 预处理 + 逆映射回原图后处理；内含式识别 .pt/.json 的 `type="yolov8"` 与 .onnx 的 `ONNX` 魔数）。
- **S11-3 链式 API**：`inference_builder` + `inference_result`，`from().device().conf_threshold().iou_threshold().run().output<T>()` 统一入口可用。
- 附带落地 **S11-5 测试**：`tests/ai/test_inference_framework.cpp`（debug::test 框架，6 项全部通过：结果类型 / 设备选择 / 注册表 / can_load / 无效路径优雅失败 / YOLOv8 端到端 `from().run()`），已注册进 `tests/ai/CMakeLists.txt` 并加入 `test_ai` 聚合目标。

### 与设计文档的出入（按实现校正）
- **返回类型**：适配器 `load()` 返回 `mylib::result<std::shared_ptr<network_base>, network_error>`（不抛异常），而非设计的裸返回值。
- **`meta()`**：适配器返回 `const model_meta&` 引用（避免按值拷贝产生悬垂），而非按值返回。
- **编排钩子**：统一推理编排 `run()` 放入基类默认实现（preprocess → `net_->predict` → postprocess），并新增 `run_image()`（HWC 像素入口）与 `run_preprocessed()`（跳过内置预处理，供链式 API 覆盖预处理函数时调用）两个钩子；新增 `accepts_image()`、`apply_config()`（后处理阈值下发）虚函数。
- **Builder 扩展**：新增 `max_detections()`；`from()` 采用**延迟加载**（仅做适配器探测，首次 `run()` 才真正加载模型）；新增 `ok()`/`error()`/`model_path()`。
- **`inference_result`**：以 `std::any` 承载专用结果 `extra_`，`as<T>()` 与 `output<T>()` 等价；新增 `detections()` 便捷访问、`set<T>()`、`set_elapsed_ms()`。
- **文件归属**：源码位于 `src/ai_network/inference/`（并入 `mylib_ai_network` STATIC 库，CMake 源列表已登记 5 个 .cpp）。
- **注册机制**：`yolo_adapter` 的 `REGISTER_MODEL_ADAPTER` 置于头文件末尾——任何 include 本头的 TU 都会执行注册，规避静态库按需拉取 .obj 时注册对象被丢弃的链接问题。

### 后续待实施（S11 步骤 4、6）
- S11-4 **MLP 适配器**（`mlp_adapter`，复用 `native_network`）—— 待实施。
- S11-6 **ai_cli HTTP 推理端点**（`POST /inference/predict`）—— 待实施。
- CLI 工具 `ai_infer`（可选）—— 待实施。

---

## [S1] 问题

当前 AI 模块的推理入口分散在多个类中：

- `network::load()` + `network::predict()` 需要两步调用
- `yolov8_network` 的预处理/后处理硬编码在内部
- 无统一的模型文件→网络类型路由机制
- 推理结果只有 `inference_result`（raw tensor），缺乏类型安全的包装
- `inference_engine` 已有预/后处理但与 `yolov8_network` 内部逻辑重复

用户需要一个**加载即用、链式调用、结果类型安全**的统一推理入口。

---

## [S2] 目标

1. **链式 API**：`inference::from("model.pt").run(inputs).output<detect_result>()`
2. **黑盒加载**：按文件头/扩展名自动路由到对应网络类型
3. **设备可选**：默认自动选择（RHI 最优 → CPU），可手动指定
4. **预处理可插拔**：内嵌默认值 + 链式覆盖
5. **类型安全结果**：tensor + 专用包装（detect_result / classify_result）
6. **部署形态**：库内调用为主，ai_cli 通过 HTTP 转发

---

## [S3] 架构分层

```
┌──────────────────────────────────────────────────────────────┐
│                     用户 API 层 (inference/)                    │
│  inference::from()  →  inference_builder  →  inference_result │
│  device() .preprocess() .conf() .iou() .run() .output<T>()   │
├──────────────────────────────────────────────────────────────┤
│                   模型适配层 (model_registry/)                  │
│  model_adapter_base → yolo_adapter / mlp_adapter / ...       │
│  预处理默认实现 + 后处理默认实现                                   │
├──────────────────────────────────────────────────────────────┤
│                   网络执行层 (network/)                        │
│  network_base::forward() → tensor_data                       │
│  (现有层系统 + GPU 加速，不变)                                   │
├──────────────────────────────────────────────────────────────┤
│                   设备选择层 (device/)                         │
│  device_selector → rhi_adapter / cpu_fallback                │
└──────────────────────────────────────────────────────────────┘
```

---

## [S4] 用户 API

### 4.1 核心入口

```cpp
namespace AI::inference {

// 从文件路径加载，返回 builder
inference_builder from(const std::string& model_path);

}  // namespace AI::inference
```

### 4.2 Builder（链式调用）

```cpp
// 预处理函数签名：原始数据 → 模型输入 tensor
using preprocess_fn = std::function<tensor_data(const tensor_data& raw)>;

// 模型元数据
struct model_meta {
    std::string model_type;       // "yolov8" | "mlp" | ...
    std::string file_path;        // 加载的文件路径
    int num_classes = 0;          // 类别数
    std::vector<int> input_shape; // 输入维度
    size_t param_count = 0;       // 参数量
    std::string device;           // 当前设备
};

// 设备配置
struct device_config {
    std::string type = "auto";    // "auto" | "cpu" | "rhi-gl" | "rhi-dx"
};

class inference_builder {
public:
    // 设备选择（默认 "auto"：RHI最优 → CPU）
    inference_builder& device(const std::string& dev);
    // "auto" | "cpu" | "rhi-gl" | "rhi-dx"

    // 预处理覆盖（默认模型内嵌配置）
    inference_builder& preprocess(preprocess_fn fn);
    inference_builder& conf_threshold(float t);  // YOLO 专用
    inference_builder& iou_threshold(float t);   // YOLO 专用

    // 执行推理
    inference_result run(const tensor_data& input);
    inference_result run(const std::vector<float>& image_data, int w, int h);

    // 获取模型元数据
    const model_meta& meta() const;

private:
    std::unique_ptr<model_adapter_base> adapter_;
    device_config device_;
    preprocess_fn custom_preprocess_;
    inference_config overrides_;
};
```

### 4.3 结果（类型安全包装）

```cpp
class inference_result {
public:
    // 底层 tensor
    const tensor_data& raw() const;

    // 类型安全提取
    template<typename T> T as() const;
    // T = detect_result | classify_result | tensor_data

    // 便捷方法
    bool ok() const;
    std::string error() const;
    float elapsed_ms() const;

private:
    tensor_data raw_;
    float elapsed_ms_;
    std::string error_;
};
```

### 4.4 专用结果类型

```cpp
struct detect_result {
    struct detection {
        float x1, y1, x2, y2;  // 坐标（已映射回原图）
        int class_id;
        float confidence;
        std::string label;
    };
    std::vector<detection> detections;
};

struct classify_result {
    int top_class;
    float confidence;
    std::vector<float> probabilities;
};
```

### 4.5 使用示例

```cpp
using namespace AI::inference;

// YOLOv8 目标检测
auto detections = from("yolov8n.pt")
    .device("auto")
    .conf_threshold(0.25f)
    .iou_threshold(0.45f)
    .run(image_data)
    .output<detect_result>();

for (auto& det : detections.detections) {
    std::cout << det.label << ": " << det.confidence << std::endl;
}

// MLP 分类
auto result = from("mnist_model.json")
    .device("cpu")
    .run(input_tensor)
    .output<classify_result>();

std::cout << "Predicted: " << result.top_class << std::endl;
```

---

## [S5] 模型适配层

### 5.1 适配器基类

```cpp
class model_adapter_base {
public:
    virtual ~model_adapter_base() = default;

    // 识别：能否加载此文件？
    virtual bool can_load(const std::string& path) const = 0;

    // 加载模型
    virtual std::shared_ptr<network_base> load(const std::string& path,
                                                const device_config& dev) = 0;

    // 默认预处理
    virtual tensor_data preprocess(const tensor_data& raw) const = 0;

    // 默认后处理
    virtual inference_result postprocess(const tensor_data& output) const = 0;

    // 模型元数据
    virtual model_meta meta() const = 0;
};
```

### 5.2 注册表

```cpp
class model_registry {
public:
    static model_registry& instance();

    // 自动注册（静态初始化期）
    bool register_adapter(const std::string& name,
                          std::function<std::unique_ptr<model_adapter_base>()> creator);

    // 查找适配器（按文件头/扩展名/名称）
    std::unique_ptr<model_adapter_base> find(const std::string& path) const;

    // 手动覆盖（高级场景）
    void override_adapter(const std::string& ext, const std::string& adapter_name);
};

// 注册宏
#define REGISTER_MODEL_ADAPTER(name, class_name) \
    static bool _registered_##name = \
        model_registry::instance().register_adapter(#name, \
            []() { return std::make_unique<class_name>(); });
```

### 5.3 路由逻辑

```
inference::from("model.pt")
    │
    ├─ 1. 检查文件头魔数（如 "YOLOV8PT"）→ 直接命中
    ├─ 2. 检查扩展名（.pt / .json）→ 查注册表
    ├─ 3. 尝试所有已注册 adapter 的 can_load() → 首个返回 true 的
    └─ 4. 全部失败 → 报错
```

### 5.4 YOLOv8 适配器

```cpp
class yolo_adapter : public model_adapter_base {
public:
    bool can_load(const std::string& path) const override {
        // 检查 .pt 魔数 "YOLOV8PT" 或 .json type="yolov8"
    }

    std::shared_ptr<network_base> load(const std::string& path,
                                        const device_config& dev) override {
        // 1. 调用 yolov8_network::load(path)
        // 2. 调用 network->set_device(dev)
        return network;
    }

    tensor_data preprocess(const tensor_data& raw) const override {
        // letterbox + normalize（使用模型内嵌的 input_size）
    }

    inference_result postprocess(const tensor_data& output) const override {
        // NMS + 解码 → detect_result
    }
};
```

---

## [S6] 设备选择

```cpp
class device_selector {
public:
    static device_config resolve(const std::string& requested);
};

// resolve 逻辑：
// "auto"  →  RHI 可用？ → 平台最优后端（Win: DX12, Linux: GL）→ CPU
// "cpu"   →  纯 CPU
// "rhi-gl" → 强制 OpenGL
// "rhi-dx" → 强制 DX12（仅 Win）
```

**复用现有代码**：
- `gpu_backend.h::select_best_backend()` — 平台最优后端选择
- `full_trainer::init_device()` — 提取为独立的 `device_init()` 工具函数

---

## [S7] 数据流

```
用户调用 inference::from("model.pt")
    │
    ├─ model_registry::find("model.pt")
    │    └─ yolo_adapter::can_load() → true
    │
    ├─ inference_builder::run(image_data)
    │    ├─ adapter->preprocess(raw)     ← 默认预处理（或用户覆盖）
    │    ├─ device_selector::resolve()   ← 选择设备
    │    ├─ network->forward(preprocessed) ← 黑盒前向
    │    └─ adapter->postprocess(output)  ← 默认后处理（或用户覆盖）
    │
    └─ inference_result { tensor_data, detect_result, elapsed_ms }
```

---

## [S8] 与现有代码的耦合

### 8.1 复用的组件（不修改）

| 组件 | 位置 | 用途 |
|------|------|------|
| `network_base::predict()` | `api/network_base.h` | 底层推理执行 |
| `model_serializer` | `api/model_io.h` | .pt/.json 文件解析 |
| `yolov8_network::load()` | `Compatible/yolov8/yolov8_network.h` | YOLOv8 模型加载 |
| `gpu_backend::select_best_backend()` | `gpu/gpu_backend.h` | 平台最优 GPU 选择 |
| `device_type` enum | `api/network_base.h` | 设备类型枚举 |

### 8.2 需要提取为独立函数的逻辑

| 现有函数 | 提取为 | 原因 |
|----------|--------|------|
| `full_trainer::init_device()` | `device_init(device_config)` | 推理不应依赖训练模块 |

### 8.3 新增的独立组件

| 组件 | 文件 | 说明 |
|------|------|------|
| `model_adapter_base` | `include/AI/inference/model_adapter.h` | 适配器基类 |
| `model_registry` | `include/AI/inference/model_registry.h` | 文件→适配器路由 |
| `inference_builder` | `include/AI/inference/inference_builder.h` | 链式 API |
| `inference_result` (新) | `include/AI/inference/inference_result.h` | 类型安全结果 |
| `device_selector` | `include/AI/inference/device_selector.h` | 设备自动选择 |
| `yolo_adapter` | `include/AI/inference/adapters/yolo_adapter.h` | YOLOv8 适配器 |
| `mlp_adapter` | `include/AI/inference/adapters/mlp_adapter.h` | MLP 适配器 |

### 8.4 不涉及的代码

- RHI 底层 — 通过 `network_base` 间接使用
- UI 模块 — 完全无关
- Runtime 模块 — 通过内部调用链使用
- Parser 模块 — 仅 YOLOv8 yaml_parser 使用

---

## [S9] 部署集成

- **库内调用**：`#include <AI/inference/inference.h>` 链接 `mylib_AI`
- **ai_cli 转发**：新增 `POST /inference/predict` 端点，内部调用同一 API
- **CLI 工具**（可选）：`ai_infer --model model.pt --input image.jpg --output result.json`

---

## [S10] 文件结构

```
include/AI/inference/
├── inference.h                    # 统一入口 #include
├── inference_builder.h            # 链式 API
├── inference_result.h             # 类型安全结果
├── model_adapter.h                # 适配器基类
├── model_registry.h               # 文件路由注册表
├── device_selector.h              # 设备选择
└── adapters/
    ├── yolo_adapter.h             # YOLOv8 适配器
    └── mlp_adapter.h              # MLP 适配器

src/ai_network/inference/          # 并入 mylib_ai_network 静态库（非独立 src/AI/inference）
├── inference_builder.cpp
├── inference_result.cpp
├── model_registry.cpp
├── device_selector.cpp
└── adapters/
    ├── yolo_adapter.cpp           # ✅ 已实现
    └── mlp_adapter.cpp            # ⏳ 待实施（S11-4）

tests/ai/
└── test_inference_framework.cpp   # 推理框架测试（✅ 已实现，6 项通过）
```

---

## [S11] 实施顺序

1. **基础设施**：`model_adapter_base` + `model_registry` + `device_selector` — ✅ 已完成
2. **YOLOv8 适配器**：`yolo_adapter`（复用现有 `yolov8_network::load/predict`）— ✅ 已完成
3. **链式 API**：`inference_builder` + `inference_result` — ✅ 已完成
4. **MLP 适配器**：`mlp_adapter`（复用现有 `native_network`）— ⏳ 待实施
5. **测试**：`test_inference_framework.cpp` — ✅ 已完成（6 项通过，已入 `test_ai` 聚合）
6. **ai_cli 集成**：HTTP 推理端点（另含可选 CLI 工具 `ai_infer`）— ⏳ 待实施
