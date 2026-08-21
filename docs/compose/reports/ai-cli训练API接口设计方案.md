# ai-cli 训练 API 接口设计方案

**版本**: 1.1.0  
**创建日期**: 2026-07-19  
**作者**: AI Assistant  
**状态**: 已实施（MLP/XOR 训练工具 + 训练 API + 实时广播落地）

> **开发重点调整**：暂时剥离网页 UI 组件，专注于核心功能完善与优化。训练交互以命令行工具（`tools/`）与库内终端 UI 为核心，网页界面仅作辅助入口。

---

## 1. 概述

### 1.1 设计目标

为ai-cli示例程序添加模型训练API接口，实现以下目标：

1. **统一训练接口**：通过AI模块的兼容层，统一原生网络（MLP/CNN）和YOLOv8等模型的训练入口
2. **异步训练管理**：支持长时间训练任务的异步执行和状态监控
3. **实时进度反馈**：通过HTTP接口实时查询训练进度、损失、准确率等指标
4. **训练历史记录**：完整的训练历史记录和可视化图表生成
5. **多任务支持**：支持多个训练任务并行执行

### 1.2 核心设计原则

1. **兼容层优先**：所有训练请求通过`AI::network::api`层的统一接口处理
2. **RESTful风格**：遵循现有API设计规范，保持接口一致性
3. **渐进式接入**：Phase 5阶段提供模拟实现，Phase 6接入真实AI模块
4. **错误处理统一**：所有错误使用`mylib::result<T, E>`统一处理

---

## 2. 当前API接口梳理

### 2.1 现有API接口列表

| 方法 | 路径 | 功能 | 状态 |
|------|------|------|------|
| GET | `/api/status` | 后端状态监控 | ✅ 已实现 |
| POST | `/api/vision` | 图像目标检测 | 🔸 Phase 2接入 |
| POST | `/api/chat` | LLM对话 | 🔸 Phase 3接入 |
| POST | `/api/tts` | 语音合成 | 🔸 Phase 4接入 |
| GET | `/api/logs` | 日志查询 | ✅ 已实现 |

### 2.2 数据结构一致性

所有API响应遵循统一格式：

**成功响应**：
```json
{
  "success": true,
  "data": { ... }
}
```

**错误响应**：
```json
{
  "error": true,
  "code": "ERROR_CODE",
  "message": "可读错误描述"
}
```

---

## 3. 训练API接口设计

### 3.1 接口概览

新增5个训练相关API接口：

| 方法 | 路径 | 功能 | 优先级 |
|------|------|------|--------|
| POST | `/api/train/start` | 启动训练任务 | P0 |
| GET | `/api/train/status` | 查询训练状态 | P0 |
| POST | `/api/train/stop` | 停止训练任务 | P1 |
| GET | `/api/train/result` | 获取训练结果 | P0 |
| GET | `/api/train/history` | 查询训练历史 | P1 |

### 3.2 POST `/api/train/start` - 启动训练任务

#### 3.2.1 接口描述

启动一个模型训练任务，支持异步执行。返回任务ID用于后续查询。

#### 3.2.2 请求体（JSON）

```json
{
  "model_type": "mlp",
  "model_config": {
    "layers": [784, 256, 128, 10],
    "activation": "relu",
    "optimizer": "adam"
  },
  "training_config": {
    "epochs": 100,
    "batch_size": 32,
    "learning_rate": 0.001,
    "optimizer_type": "adam",
    "loss_function": "cross_entropy",
    "lr_scheduler": {
      "type": "cosine",
      "initial_lr": 0.001,
      "final_lr": 0.00001,
      "warmup_epochs": 5
    },
    "early_stopping": {
      "enabled": true,
      "patience": 10,
      "min_delta": 0.0001,
      "monitor": "val_loss"
    },
    "gradient_clipping": {
      "enabled": true,
      "max_norm": 1.0
    },
    "validation": {
      "split": 0.2,
      "freq": 1
    },
    "checkpoint": {
      "path": "res/models/checkpoints/",
      "save_best_only": true,
      "save_freq": 5
    },
    "device": "cpu",
    "mixed_precision": false,
    "random_seed": 42
  },
  "dataset": {
    "source": "memory",
    "train_data": [...],
    "train_labels": [...],
    "val_data": [...],
    "val_labels": [...]
  },
  "task_name": "mnist_training_task_01",
  "tags": ["mnist", "classification", "test"]
}
```

#### 3.2.3 参数说明

**model_type**（必需）：
- `"mlp"` - 多层感知机（原生网络）
- `"cnn"` - 卷积神经网络（原生网络）
- `"yolov8n"` / `"yolov8s"` / `"yolov8m"` / `"yolov8l"` / `"yolov8x"` - YOLOv8系列

**model_config**（必需）：
- 原生网络：`layers`、`activation`、`optimizer`
- YOLOv8：`num_classes`、`input_size`、`variant`

**training_config**（可选，有默认值）：
- 基础参数：`epochs`、`batch_size`、`learning_rate`
- 优化器：`optimizer_type`（SGD、Adam、AdamW等）
- 损失函数：`loss_function`（MSE、CrossEntropy等）
- 学习率调度器：`lr_scheduler`
- 早停机制：`early_stopping`
- 梯度裁剪：`gradient_clipping`
- 验证集：`validation`
- 模型保存：`checkpoint`
- 设备：`device`（cpu、gpu、auto）
- 混合精度：`mixed_precision`

**dataset**（必需）：
- `"memory"` - 内存数据集，直接提供`train_data`、`train_labels`等
- `"file"` - 文件数据集，提供`path`、`format`（支持NDJSON/COCO）
- `"builtin"` - 内置数据集，提供`name`（MNIST、CIFAR10等）

**task_name**（可选）：
- 任务名称，用于日志记录和结果查询

**tags**（可选）：
- 任务标签，用于分类和过滤

#### 3.2.4 成功响应

```json
{
  "success": true,
  "task_id": "train_20260719_143025_abc123",
  "message": "训练任务已启动",
  "estimated_time_seconds": 3600,
  "status_url": "/api/train/status?task_id=train_20260719_143025_abc123",
  "result_url": "/api/train/result?task_id=train_20260719_143025_abc123"
}
```

#### 3.2.5 错误响应

```json
{
  "error": true,
  "code": "INVALID_MODEL_TYPE",
  "message": "不支持的模型类型：transformer"
}
```

**错误代码列表**：
- `INVALID_MODEL_TYPE` - 不支持的模型类型
- `MISSING_REQUIRED_FIELD` - 缺少必需字段
- `INVALID_DATASET_FORMAT` - 数据集格式错误
- `TRAINING_ALREADY_RUNNING` - 同名任务已在运行
- `GPU_UNAVAILABLE` - GPU不可用但指定了GPU训练

---

### 3.3 GET `/api/train/status` - 查询训练状态

#### 3.3.1 接口描述

查询指定训练任务的实时状态，包括当前epoch、进度、损失、准确率等指标。

#### 3.3.2 查询参数

- `task_id`（必需）：训练任务ID
- `detail_level`（可选）：`summary`（默认）或 `full`

#### 3.3.3 成功响应（summary）

```json
{
  "success": true,
  "task_id": "train_20260719_143025_abc123",
  "status": "running",
  "progress": {
    "current_epoch": 45,
    "total_epochs": 100,
    "percentage": 45.0,
    "elapsed_time_seconds": 1800,
    "estimated_remaining_seconds": 2200
  },
  "metrics": {
    "train_loss": 0.234,
    "train_accuracy": 0.891,
    "val_loss": 0.287,
    "val_accuracy": 0.873,
    "learning_rate": 0.00085
  },
  "state": {
    "best_epoch": 42,
    "best_val_loss": 0.265,
    "improvement_wait": 3,
    "early_stopping_patience": 10
  }
}
```

#### 3.3.4 成功响应（full）

包含完整的历史记录：

```json
{
  "success": true,
  "task_id": "train_20260719_143025_abc123",
  "status": "running",
  "progress": { ... },
  "metrics": { ... },
  "state": { ... },
  "history": {
    "epochs": [
      {
        "epoch": 1,
        "train_loss": 2.345,
        "train_accuracy": 0.123,
        "val_loss": 2.456,
        "val_accuracy": 0.110,
        "learning_rate": 0.001,
        "time_seconds": 38.5
      },
      ...
    ],
    "total_records": 45
  }
}
```

#### 3.3.5 任务状态说明

- `pending` - 等待开始
- `running` - 正在训练
- `completed` - 训练完成
- `failed` - 训练失败
- `stopped` - 用户停止
- `paused` - 暂停中（未来功能）

#### 3.3.6 错误响应

```json
{
  "error": true,
  "code": "TASK_NOT_FOUND",
  "message": "未找到训练任务：train_invalid_id"
}
```

---

### 3.4 POST `/api/train/stop` - 停止训练任务

#### 3.4.1 接口描述

停止正在运行的训练任务。可选择保存当前模型或放弃。

#### 3.4.2 请求体（JSON）

```json
{
  "task_id": "train_20260719_143025_abc123",
  "save_checkpoint": true,
  "reason": "用户手动停止"
}
```

#### 3.4.3 成功响应

```json
{
  "success": true,
  "message": "训练任务已停止",
  "final_epoch": 45,
  "checkpoint_saved": true,
  "checkpoint_path": "res/models/checkpoints/train_20260719_143025_abc123_epoch45.json"
}
```

---

### 3.5 GET `/api/train/result` - 获取训练结果

#### 3.5.1 接口描述

获取训练任务的最终结果，包括模型文件、训练摘要、可视化图表等。

#### 3.5.2 查询参数

- `task_id`（必需）：训练任务ID
- `format`（可选）：`json`（默认）、`binary`、`onnx`

#### 3.5.3 成功响应（json格式）

```json
{
  "success": true,
  "task_id": "train_20260719_143025_abc123",
  "status": "completed",
  "summary": {
    "total_epochs": 100,
    "total_time_seconds": 3600,
    "best_epoch": 87,
    "best_val_loss": 0.123,
    "best_val_accuracy": 0.956,
    "final_train_loss": 0.089,
    "final_train_accuracy": 0.978
  },
  "model_info": {
    "type": "mlp",
    "layers": [784, 256, 128, 10],
    "total_parameters": 235146,
    "model_size_bytes": 940584
  },
  "files": {
    "model_json": "/models/train_20260719_143025_abc123.json",
    "model_binary": "/models/train_20260719_143025_abc123.bin",
    "visualization": "/models/train_20260719_143025_abc123_vis.png",
    "training_log": "/logs/train_20260719_143025_abc123.csv"
  },
  "training_history": {
    "csv_url": "/history/train_20260719_143025_abc123.csv",
    "total_records": 100
  }
}
```

#### 3.5.4 错误响应

```json
{
  "error": true,
  "code": "TASK_INCOMPLETE",
  "message": "训练任务尚未完成，当前状态：running"
}
```

---

### 3.6 GET `/api/train/history` - 查询训练历史

#### 3.6.1 接口描述

查询所有训练任务的历史记录，支持过滤和排序。

#### 3.6.2 查询参数

- `status`（可选）：按状态过滤（completed、failed等）
- `model_type`（可选）：按模型类型过滤
- `tags`（可选）：按标签过滤（逗号分隔）
- `limit`（可选）：返回数量限制（默认20）
- `offset`（可选）：偏移量（分页）
- `sort_by`（可选）：排序字段（start_time、duration等）

#### 3.6.3 成功响应

```json
{
  "success": true,
  "total": 15,
  "tasks": [
    {
      "task_id": "train_20260719_143025_abc123",
      "task_name": "mnist_training_task_01",
      "model_type": "mlp",
      "status": "completed",
      "start_time": "2026-07-19T14:30:25Z",
      "end_time": "2026-07-19T15:30:25Z",
      "duration_seconds": 3600,
      "best_val_accuracy": 0.956,
      "tags": ["mnist", "classification"]
    },
    ...
  ]
}
```

---

## 4. 数据结构设计

### 4.1 训练任务管理器

```cpp
// training_task_manager.h - 训练任务管理器
// 管理所有训练任务的创建、执行、查询和停止

#pragma once

#include <string>
#include <memory>
#include <map>
#include <mutex>
#include <thread>
#include <atomic>
#include <chrono>
#include "AI/network/api/trainer.h"
#include "AI/network/api/network.h"

namespace ai_cli {
namespace training {

// 任务状态
enum class task_status {
    PENDING,
    RUNNING,
    COMPLETED,
    FAILED,
    STOPPED,
    PAUSED
};

// 任务进度
struct task_progress {
    int current_epoch;
    int total_epochs;
    float percentage;
    std::chrono::seconds elapsed_time;
    std::chrono::seconds estimated_remaining;
};

// 实时指标
struct task_metrics {
    float train_loss;
    float train_accuracy;
    float val_loss;
    float val_accuracy;
    float learning_rate;
};

// 任务状态
struct task_state {
    int best_epoch;
    float best_val_loss;
    int improvement_wait;
    int early_stopping_patience;
};

// 训练任务
struct training_task {
    std::string task_id;
    std::string task_name;
    std::string model_type;
    task_status status;
    
    // 时间记录
    std::chrono::system_clock::time_point start_time;
    std::chrono::system_clock::time_point end_time;
    
    // 训练对象
    std::unique_ptr<AI::network::network> model;
    std::unique_ptr<AI::network::api::trainer> trainer;
    std::shared_ptr<AI::network::api::dataset_base> dataset;
    
    // 实时状态
    std::atomic<int> current_epoch{0};
    task_progress progress;
    task_metrics metrics;
    task_state state;
    
    // 线程管理
    std::thread worker_thread;
    std::atomic<bool> should_stop{false};
    
    // 结果文件
    std::string model_path;
    std::string visualization_path;
    std::string log_path;
    
    // 标签
    std::vector<std::string> tags;
};

// 任务管理器（单例）
class training_task_manager {
public:
    static training_task_manager& instance();
    
    // 启动训练任务
    std::string start_task(
        const std::string& model_type,
        const nlohmann::json& model_config,
        const AI::network::api::training_config& training_config,
        std::shared_ptr<AI::network::api::dataset_base> dataset,
        const std::string& task_name = "",
        const std::vector<std::string>& tags = {}
    );
    
    // 查询任务状态
    std::optional<training_task> get_task(const std::string& task_id) const;
    
    // 获取任务进度
    task_progress get_progress(const std::string& task_id) const;
    
    // 获取实时指标
    task_metrics get_metrics(const std::string& task_id) const;
    
    // 停止任务
    bool stop_task(const std::string& task_id, bool save_checkpoint = true);
    
    // 获取所有任务
    std::vector<training_task> list_tasks(
        const std::optional<task_status>& status_filter = std::nullopt,
        const std::optional<std::string>& model_type_filter = std::nullopt,
        int limit = 20, int offset = 0
    ) const;
    
    // 清理已完成任务
    void cleanup_completed_tasks(int keep_last_n = 10);
    
private:
    training_task_manager() = default;
    
    // 生成任务ID
    std::string generate_task_id() const;
    
    // 训练线程工作函数
    void worker_thread_func(training_task& task);
    
    // 成员变量
    mutable std::mutex mutex_;
    std::map<std::string, std::unique_ptr<training_task>> tasks_;
};

} // namespace training
} // namespace ai_cli
```

### 4.2 数据集加载工厂

```cpp
// dataset_factory.h - 数据集加载工厂
// 支持从内存、文件、内置数据集加载

#pragma once

#include "AI/network/api/data_loader.h"
#include "parser/json/json_value.h"
#include <memory>
#include <string>

namespace ai_cli {
namespace training {

// 数据集格式
enum class dataset_format {
    MEMORY,     // 内存数据（JSON数组）
    FILE_NDJSON,// NDJSON格式
    FILE_COCO,  // COCO JSON格式
    FILE_YOLO,  // YOLO txt格式
    BUILTIN     // 内置数据集
};

// 数据集配置
struct dataset_config {
    dataset_format format;
    std::string source;           // 文件路径或数据集名称
    
    // 内存数据（当format=MEMORY时）
    std::vector<std::vector<float>> train_data;
    std::vector<std::vector<float>> train_labels;
    std::vector<std::vector<float>> val_data;
    std::vector<std::vector<float>> val_labels;
    
    // 验证集划分（当未提供val_data时）
    float validation_split = 0.0f;
    
    // 数据增强配置
    bool enable_augmentation = false;
    nlohmann::json augmentation_config;
};

// 数据集工厂
class dataset_factory {
public:
    // 从配置创建数据集
    static std::unique_ptr<AI::network::api::dataset_base> create(
        const dataset_config& config
    );
    
    // 从JSON创建内存数据集
    static std::unique_ptr<AI::network::api::dataset_base> from_json(
        const nlohmann::json& json_data
    );
    
    // 从NDJSON文件加载
    static std::unique_ptr<AI::network::api::dataset_base> load_ndjson(
        const std::string& file_path
    );
    
    // 从COCO格式加载（用于YOLOv8训练）
    static std::unique_ptr<AI::network::api::dataset_base> load_coco(
        const std::string& annotation_path,
        const std::string& images_dir
    );
    
    // 加载内置数据集
    static std::unique_ptr<AI::network::api::dataset_base> load_builtin(
        const std::string& name  // MNIST、CIFAR10等
    );
};

} // namespace training
} // namespace ai_cli
```

---

## 5. 兼容层实现设计

### 5.1 统一训练接口

```cpp
// unified_trainer.h - 统一训练接口
// 兼容原生网络和YOLOv8等模型

#pragma once

#include "AI/network/api/trainer.h"
#include "AI/network/api/network.h"
#include "AI/network/Compatible/yolov8/yolov8.h"
#include <variant>

namespace ai_cli {
namespace training {

// 支持的模型类型
using model_variant = std::variant<
    std::unique_ptr<AI::network::network>,
    AI::network::compatible::yolov8::model_variant
>;

// 统一训练器
class unified_trainer {
public:
    // 构造函数
    explicit unified_trainer(const std::string& model_type);
    
    // 配置模型
    void configure_model(const nlohmann::json& config);
    
    // 配置训练
    void configure_training(const AI::network::api::training_config& config);
    
    // 设置数据集
    void set_dataset(std::shared_ptr<AI::network::api::dataset_base> dataset);
    
    // 启动训练（异步）
    void start_async(std::function<void(int epoch, const AI::network::api::training_history&)> callback = nullptr);
    
    // 停止训练
    void stop();
    
    // 获取当前状态
    AI::network::api::training_history get_history() const;
    
    // 保存模型
    void save_model(const std::string& path) const;
    
    // 生成可视化
    bool generate_visualization(const std::string& output_path) const;
    
private:
    std::string model_type_;
    model_variant model_;
    std::unique_ptr<AI::network::api::trainer> trainer_;
    std::shared_ptr<AI::network::api::dataset_base> dataset_;
    AI::network::api::training_config training_config_;
    
    // 训练线程
    std::thread worker_thread_;
    std::atomic<bool> should_stop_{false};
    
    // 内部训练方法
    void train_native_network(std::function<void(int, const AI::network::api::training_history&)> callback);
    void train_yolov8(std::function<void(int, const AI::network::api::training_history&)> callback);
};

} // namespace training
} // namespace ai_cli
```

### 5.2 训练流程集成

**原生网络训练流程**：
```
1. 解析model_config -> 创建network对象
2. 创建trainer对象 -> 配置优化器、学习率调度器、早停机制
3. 创建data_loader -> 批量加载、打乱、多线程
4. 训练循环 -> 前向传播 -> 计算损失 -> 反向传播 -> 权重更新
5. 记录历史 -> 每个epoch记录loss、accuracy、lr、time
6. 保存模型 -> JSON/Binary格式
7. 生成可视化 -> 训练曲线图（使用training_visualizer）
```

**YOLOv8训练流程**：
```
1. 解析model_config -> 创建YOLOv8模型结构
2. 加载预训练权重（如果有）
3. 配置训练参数 -> batch_size、image_size、optimizer
4. 加载COCO/YOLO格式数据集
5. 训练循环 -> 前向传播 -> 计算CIoU+DFL+BCE损失 -> 反向传播
6. 评估验证集 -> 计算mAP指标
7. 保存模型 -> YOLOv8格式
```

---

## 6. HTTP路由集成

### 6.1 路由表更新

在现有路由表基础上新增：

| 方法 | 路径 | 处理函数 | 说明 |
|------|------|----------|------|
| POST | `/api/train/start` | `handle_train_start` | 启动训练任务 |
| GET | `/api/train/status` | `handle_train_status` | 查询训练状态 |
| POST | `/api/train/stop` | `handle_train_stop` | 停止训练任务 |
| GET | `/api/train/result` | `handle_train_result` | 获取训练结果 |
| GET | `/api/train/history` | `handle_train_history` | 查询训练历史 |

### 6.2 处理函数实现示例

```cpp
// main.cpp - HTTP处理函数

// POST /api/train/start
void handle_train_start(const network::http_request& req, 
                        network::http_response& res) {
    // 1. 解析JSON请求体
    auto json_body = parser::json::parse(req.body);
    if (!json_body.is_object()) {
        res.status = 400;
        res.body = error_response("INVALID_JSON", "请求体不是有效的JSON");
        return;
    }
    
    // 2. 验证必需字段
    if (!json_body.has("model_type") || !json_body.has("dataset")) {
        res.status = 400;
        res.body = error_response("MISSING_REQUIRED_FIELD", "缺少必需字段");
        return;
    }
    
    // 3. 解析配置
    std::string model_type = json_body["model_type"].as_string();
    nlohmann::json model_config = json_body["model_config"];
    AI::network::api::training_config training_config = parse_training_config(json_body["training_config"]);
    
    // 4. 加载数据集
    auto dataset = dataset_factory::create(parse_dataset_config(json_body["dataset"]));
    if (!dataset) {
        res.status = 400;
        res.body = error_response("INVALID_DATASET_FORMAT", "数据集加载失败");
        return;
    }
    
    // 5. 启动训练任务
    std::string task_name = json_body.get_optional("task_name").value_or("");
    std::vector<std::string> tags = json_body.get_optional("tags").value_or(std::vector<std::string>{});
    
    std::string task_id = training_task_manager::instance().start_task(
        model_type, model_config, training_config, dataset, task_name, tags
    );
    
    // 6. 返回任务ID和状态URL
    res.status = 202;  // Accepted
    res.body = success_response({
        {"task_id", task_id},
        {"message", "训练任务已启动"},
        {"status_url", "/api/train/status?task_id=" + task_id},
        {"result_url", "/api/train/result?task_id=" + task_id}
    });
}

// GET /api/train/status
void handle_train_status(const network::http_request& req, 
                         network::http_response& res) {
    // 1. 获取task_id参数
    auto task_id = req.get_query_param("task_id");
    if (task_id.empty()) {
        res.status = 400;
        res.body = error_response("MISSING_TASK_ID", "缺少task_id参数");
        return;
    }
    
    // 2. 查询任务状态
    auto task = training_task_manager::instance().get_task(task_id);
    if (!task) {
        res.status = 404;
        res.body = error_response("TASK_NOT_FOUND", "未找到训练任务");
        return;
    }
    
    // 3. 构建响应
    auto progress = training_task_manager::instance().get_progress(task_id);
    auto metrics = training_task_manager::instance().get_metrics(task_id);
    
    res.body = success_response({
        {"task_id", task_id},
        {"status", status_to_string(task->status)},
        {"progress", {
            {"current_epoch", progress.current_epoch},
            {"total_epochs", progress.total_epochs},
            {"percentage", progress.percentage},
            {"elapsed_time_seconds", progress.elapsed_time.count()},
            {"estimated_remaining_seconds", progress.estimated_remaining.count()}
        }},
        {"metrics", {
            {"train_loss", metrics.train_loss},
            {"train_accuracy", metrics.train_accuracy},
            {"val_loss", metrics.val_loss},
            {"val_accuracy", metrics.val_accuracy},
            {"learning_rate", metrics.learning_rate}
        }}
    });
}
```

---

## 7. 错误处理规范

### 7.1 错误代码表

| 错误代码 | HTTP状态码 | 说明 |
|----------|-----------|------|
| `INVALID_MODEL_TYPE` | 400 | 不支持的模型类型 |
| `MISSING_REQUIRED_FIELD` | 400 | 缺少必需字段 |
| `INVALID_DATASET_FORMAT` | 400 | 数据集格式错误 |
| `TRAINING_ALREADY_RUNNING` | 409 | 同名任务已在运行 |
| `TASK_NOT_FOUND` | 404 | 任务不存在 |
| `TASK_INCOMPLETE` | 400 | 任务尚未完成 |
| `GPU_UNAVAILABLE` | 503 | GPU不可用 |
| `TRAINING_FAILED` | 500 | 训练过程失败 |
| `OUT_OF_MEMORY` | 507 | 内存不足 |

### 7.2 日志记录规范

遵循项目规范：

- **MES::_inf**：非重复关键点（任务启动、完成、错误）
- **MES::_log**：详细处理流程（epoch进度、指标更新）
- **MES::_war**：异常条件（早停触发、验证集缺失）
- **MES::_err**：严重错误（训练崩溃、模型保存失败）

---

## 8. 实施计划

### 8.1 阶段划分

| 阶段 | 任务 | 优先级 | 预计工作量 |
|------|------|--------|-----------|
| Phase 5.1 | 实现训练任务管理器 | P0 | 2天 |
| Phase 5.2 | 实现数据集工厂 | P0 | 1天 |
| Phase 5.3 | 实现统一训练接口 | P0 | 2天 |
| Phase 5.4 | 集成HTTP路由 | P0 | 1天 |
| Phase 5.5 | 编写单元测试 | P1 | 1天 |
| Phase 5.6 | 编写集成测试 | P1 | 1天 |
| Phase 6.1 | 接入真实AI模块 | P2 | 2天 |
| Phase 6.2 | 性能优化 | P2 | 1天 |

### 8.2 依赖关系

```
Phase 5.1 (任务管理器)
    ↓
Phase 5.2 (数据集工厂) ←───┐
    ↓                      │
Phase 5.3 (统一训练接口) ───┘
    ↓
Phase 5.4 (HTTP路由集成)
    ↓
Phase 5.5 + 5.6 (测试)
    ↓
Phase 6.1 (接入真实模块)
    ↓
Phase 6.2 (优化)
```

---

## 9. 验收标准

### 9.1 功能验收

- [ ] 能够通过HTTP API启动MLP/CNN/YOLOv8训练任务
- [ ] 能够实时查询训练进度、损失、准确率
- [ ] 能够手动停止训练任务并保存检查点
- [ ] 训练完成后能够获取模型文件和可视化图表
- [ ] 支持从内存/文件/内置数据集加载训练数据
- [ ] 多个训练任务能够并行执行

### 9.2 性能验收

- [ ] 训练任务启动响应时间 < 100ms
- [ ] 状态查询响应时间 < 50ms
- [ ] 支持10个并发训练任务
- [ ] 内存占用不超过系统可用内存的70%

### 9.3 稳定性验收

- [ ] 训练过程崩溃能够自动记录错误日志
- [ ] 网络中断不影响正在运行的训练任务
- [ ] 异常情况能够正确清理资源
- [ ] 所有API返回符合规范的JSON格式

---

## 10. 文档更新计划

### 10.1 需要更新的文档

1. **主README**：`examples/ai_cli/README.md`
   - 添加训练API接口说明
   - 更新快速开始示例

2. **API设计文档**：`examples/ai_cli/ai-cli 重新开题 —— 完整开发方案与 API 设计.md`
   - 添加训练接口详细定义
   - 更新路由表

3. **开发手册**：`docs/ai_module_dev_log.md`
   - 记录训练接口实现进度
   - 添加遇到的问题和解决方案

4. **CONTEXT.md**：根目录
   - 记录训练API接口的架构决策

### 10.2 新增文档

- **训练API使用指南**：`examples/ai_cli/docs/training_api_guide.md`
  - 详细的API使用示例
  - 各模型类型的配置说明
  - 常见问题解答

---

## 11. 风险与应对

### 11.1 技术风险

| 风险 | 影响 | 概率 | 应对措施 |
|------|------|------|---------|
| GPU训练兼容性问题 | 高 | 中 | 提供CPU fallback，完善错误提示 |
| 大规模数据集内存溢出 | 高 | 低 | 实现流式加载，限制批处理大小 |
| 训练过程死锁 | 高 | 低 | 添加超时机制，监控线程状态 |
| 模型保存失败 | 中 | 低 | 提供临时目录fallback，增加重试机制 |

### 11.2 工程风险

| 风险 | 影响 | 概率 | 应对措施 |
|------|------|------|---------|
| API设计变更频繁 | 中 | 中 | 遵循RESTful规范，保持向后兼容 |
| 测试覆盖不足 | 高 | 中 | 优先编写关键路径测试，逐步补充 |
| 文档同步滞后 | 低 | 高 | 在实现代码时同步更新文档 |

---

## 12. 总结

本设计方案为ai-cli添加了完整的模型训练API接口，通过兼容层统一了原生网络和YOLOv8等模型的训练流程。设计遵循RESTful规范，与现有API保持一致，支持异步训练任务管理和实时状态监控。

**核心创新点**：
1. **兼容层统一接口**：通过`unified_trainer`屏蔽不同模型的训练差异
2. **异步任务管理**：支持长时间训练任务的并行执行和实时监控
3. **灵活的数据集支持**：内存、文件、内置数据集多种加载方式
4. **完整的错误处理**：统一的错误代码和日志记录规范

**后续扩展方向**：
- 支持分布式训练（多GPU、多节点）
- 支持训练任务恢复（从检查点继续）
- 支持超参数自动调优（Hyperparameter Tuning）
- 支持模型压缩和量化训练

---

**文档结束**