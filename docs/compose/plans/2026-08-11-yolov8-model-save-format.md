# YOLOv8 模型保存格式路由实现计划

> **For agentic workers:** REQUIRED SUB-SKILL: Use compose:subagent (recommended) or compose:execute to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** 实现完整的模型保存逻辑，支持YOLOv8的.pt格式保存和多格式同时保存

**Architecture:** 核心模块保存模式路由，在检测到yolov8兼容时路由到yolov8兼容层下的pt保存模式，支持用户选择保存模型为所有当前框架支持的模型文件

**Tech Stack:** C++20, nlohmann/json, filesystem

## Global Constraints

- 保持向后兼容：现有JSON保存功能不受影响
- 接口签名不变，仅扩展配置选项
- 使用现有的 `model_io.h` 中的 `export_format` 枚举
- 文件命名格式：`{model_name}_{suffix}.{ext}`

---

## Task 1: 扩展 full_training_config 结构

**Covers:** [S3]

**Files:**
- Modify: `include/AI/network/api/training_types.h:189-223`

**Interfaces:**
- Consumes: 无
- Produces: `save_format` 枚举和 `full_training_config` 扩展字段

- [ ] **Step 1: 在 training_types.h 中添加 save_format 枚举**

在 `full_training_config` 结构体之前添加：

```cpp
// 模型保存格式
enum class save_format {
    AUTO,       // 自动检测（根据网络类型）
    JSON,       // JSON格式
    BINARY,     // 二进制格式
    ONNX,       // ONNX格式
    PYTORCH,    // PyTorch .pt格式
    ALL         // 所有支持的格式
};

// 获取格式对应的文件扩展名
inline std::string get_save_format_extension(save_format fmt) {
    switch (fmt) {
        case save_format::JSON:     return ".json";
        case save_format::BINARY:   return ".bin";
        case save_format::ONNX:     return ".onnx";
        case save_format::PYTORCH:  return ".pt";
        default:                    return ".json";
    }
}
```

- [ ] **Step 2: 在 full_training_config 中添加保存配置字段**

在 `full_training_config` 结构体中添加：

```cpp
// === 模型保存 ===
save_format model_format = save_format::AUTO;           // 默认保存格式
std::vector<save_format> save_formats;                  // 额外保存格式列表
```

- [ ] **Step 3: 编译验证**

Run: `cmake --build build --config Release --target test_yolov8`
Expected: 编译成功，无错误

- [ ] **Step 4: Commit**

```bash
git add include/AI/network/api/training_types.h
git commit -m "feat: extend full_training_config with save format options"
```

---

## Task 2: 实现 yolov8_network::save_pytorch 方法

**Covers:** [S6]

**Files:**
- Modify: `include/AI/network/Compatible/yolov8/yolov8_network.h:3398-3421`
- Create: `tests/test_yolov8_save.cpp`

**Interfaces:**
- Consumes: `yolov8_network::get_parameters()`, `yolov8_network::num_classes_`, `yolov8_network::input_height_`, `yolov8_network::input_width_`
- Produces: `yolov8_network::save_pytorch()` 方法

- [ ] **Step 1: Write the failing test**

创建 `tests/test_yolov8_save.cpp`：

```cpp
// test_yolov8_save.cpp - YOLOv8 模型保存格式测试
#include <debug/test.hpp>
#include "AI/network/api/network.h"
#include "AI/network/Compatible/yolov8/yolov8_network.h"
#include <filesystem>
#include <fstream>

DEBUG_TEST(yolov8_save, save_pytorch_format) {
    // 构建一个简单的YOLOv8网络
    AI::network::compatible::yolov8::parser::model_config cfg;
    cfg.nc = 1;
    cfg.backbone = {"conv", "conv"};
    cfg.head = {"conv"};
    
    auto result = AI::network::compatible::yolov8::yolov8_network::build_from_config(cfg, 640, 640);
    DEBUG_EXPECT_TRUE(result.ok());
    
    auto net = std::move(result.value());
    
    // 保存为.pt格式
    auto save_path = std::filesystem::temp_directory_path() / "test_yolov8.pt";
    auto save_result = net.save(save_path.string());
    DEBUG_EXPECT_TRUE(save_result.ok());
    DEBUG_EXPECT_TRUE(std::filesystem::exists(save_path));
    
    // 验证文件内容
    std::ifstream ifs(save_path, std::ios::binary);
    char magic[8];
    ifs.read(magic, 8);
    DEBUG_EXPECT_TRUE(std::string(magic, 8) == "YOLOV8PT");
    
    // 清理
    std::filesystem::remove(save_path);
}
```

- [ ] **Step 2: Run test to verify it fails**

Run: `cmake --build build --config Debug --target test_yolov8_save && build/bin/Debug/test_yolov8_save`
Expected: FAIL with "save_pytorch not implemented"

- [ ] **Step 3: Write minimal implementation**

在 `yolov8_network.h` 中添加 `save_pytorch` 方法：

```cpp
inline AI::network::result<void> yolov8_network::save_pytorch(const std::string& path) {
    try {
        // 收集所有层的权重参数
        std::vector<float> all_params = get_parameters();
        
        // 构建元数据JSON
        nlohmann::json metadata;
        metadata["type"] = "yolov8";
        metadata["num_classes"] = num_classes_;
        metadata["input_height"] = input_height_;
        metadata["input_width"] = input_width_;
        metadata["num_layers"] = layers_.size();
        metadata["parameter_count"] = all_params.size();
        
        // 写入.pt文件（二进制格式）
        std::ofstream ofs(path, std::ios::binary);
        if (!ofs.is_open()) {
            return AI::network::result<void>::failure(
                AI::network::network_error::file_write_error, "无法打开文件: " + path);
        }
        
        // 写入魔数
        const char magic[] = "YOLOV8PT";
        ofs.write(magic, 8);
        
        // 写入元数据长度
        std::string meta_str = metadata.dump();
        uint64_t meta_len = meta_str.size();
        ofs.write(reinterpret_cast<const char*>(&meta_len), sizeof(meta_len));
        
        // 写入元数据
        ofs.write(meta_str.c_str(), meta_len);
        
        // 写入参数数据
        uint64_t param_count = all_params.size();
        ofs.write(reinterpret_cast<const char*>(&param_count), sizeof(param_count));
        ofs.write(reinterpret_cast<const char*>(all_params.data()), 
                  all_params.size() * sizeof(float));
        
        ofs.close();
        return AI::network::result<void>::success();
    } catch (const std::exception& e) {
        return AI::network::result<void>::failure(
            AI::network::network_error::file_write_error, 
            "保存失败: " + std::string(e.what()));
    }
}
```

- [ ] **Step 4: Run test to verify it passes**

Run: `cmake --build build --config Debug --target test_yolov8_save && build/bin/Debug/test_yolov8_save`
Expected: PASS

- [ ] **Step 5: Commit**

```bash
git add include/AI/network/Compatible/yolov8/yolov8_network.h tests/test_yolov8_save.cpp
git commit -m "feat: implement yolov8_network::save_pytorch for .pt format"
```

---

## Task 3: 修改 yolov8_network::save 路由逻辑

**Covers:** [S4]

**Files:**
- Modify: `include/AI/network/Compatible/yolov8/yolov8_network.h:3398-3421`

**Interfaces:**
- Consumes: `yolov8_network::save_pytorch()`, `yolov8_network::save_json()`
- Produces: 修改后的 `yolov8_network::save()` 路由逻辑

- [ ] **Step 1: Write the failing test**

在 `tests/test_yolov8_save.cpp` 中添加：

```cpp
DEBUG_TEST(yolov8_save, save_auto_routing) {
    // 构建YOLOv8网络
    AI::network::compatible::yolov8::parser::model_config cfg;
    cfg.nc = 1;
    cfg.backbone = {"conv"};
    cfg.head = {"conv"};
    
    auto result = AI::network::compatible::yolov8::yolov8_network::build_from_config(cfg, 640, 640);
    DEBUG_EXPECT_TRUE(result.ok());
    
    auto net = std::move(result.value());
    
    // 测试.pt格式路由
    auto pt_path = std::filesystem::temp_directory_path() / "test_routing.pt";
    auto pt_result = net.save(pt_path.string());
    DEBUG_EXPECT_TRUE(pt_result.ok());
    DEBUG_EXPECT_TRUE(std::filesystem::exists(pt_path));
    
    // 测试.json格式路由
    auto json_path = std::filesystem::temp_directory_path() / "test_routing.json";
    auto json_result = net.save(json_path.string());
    DEBUG_EXPECT_TRUE(json_result.ok());
    DEBUG_EXPECT_TRUE(std::filesystem::exists(json_path));
    
    // 清理
    std::filesystem::remove(pt_path);
    std::filesystem::remove(json_path);
}
```

- [ ] **Step 2: Run test to verify it fails**

Run: `cmake --build build --config Debug --target test_yolov8_save && build/bin/Debug/test_yolov8_save`
Expected: FAIL（当前save不支持.pt格式）

- [ ] **Step 3: Write minimal implementation**

修改 `yolov8_network::save` 方法：

```cpp
inline AI::network::result<void> yolov8_network::save(const std::string& path) {
    try {
        // 检测文件扩展名
        auto ext = std::filesystem::path(path).extension().string();
        
        if (ext == ".pt") {
            return save_pytorch(path);
        } else {
            // 保持当前JSON保存逻辑
            std::ofstream ofs(path);
            if (!ofs.is_open()) {
                return AI::network::result<void>::failure(
                    AI::network::network_error::file_write_error, "无法打开文件: " + path);
            }
            
            nlohmann::json j;
            j["type"] = "yolov8";
            j["num_classes"] = num_classes_;
            j["input_height"] = input_height_;
            j["input_width"] = input_width_;
            j["num_layers"] = layers_.size();
            
            ofs << j.dump(4);
            ofs.close();
            
            return AI::network::result<void>::success();
        }
    } catch (const std::exception& e) {
        return AI::network::result<void>::failure(
            AI::network::network_error::file_write_error, "保存失败: " + std::string(e.what()));
    }
}
```

- [ ] **Step 4: Run test to verify it passes**

Run: `cmake --build build --config Debug --target test_yolov8_save && build/bin/Debug/test_yolov8_save`
Expected: PASS

- [ ] **Step 5: Commit**

```bash
git add include/AI/network/Compatible/yolov8/yolov8_network.h tests/test_yolov8_save.cpp
git commit -m "feat: add file extension routing in yolov8_network::save"
```

---

## Task 4: 修改 train_loop 支持多格式保存

**Covers:** [S7]

**Files:**
- Modify: `include/AI/network/api/network.h:1062-1118`

**Interfaces:**
- Consumes: `save_format` 枚举, `get_save_format_extension()`, `yolov8_network::save()`
- Produces: 修改后的 `train_loop` 多格式保存逻辑

- [ ] **Step 1: Write the failing test**

创建 `tests/test_yolov8_multiformat.cpp`：

```cpp
// test_yolov8_multiformat.cpp - 多格式保存测试
#include <debug/test.hpp>
#include "AI/network/api/network.h"
#include "AI/network/api/full_trainer.h"
#include <filesystem>

DEBUG_TEST(yolov8_multiformat, save_multiple_formats) {
    // 创建临时输出目录
    auto output_dir = std::filesystem::temp_directory_path() / "yolov8_multiformat_test";
    std::filesystem::create_directories(output_dir);
    
    // 配置训练参数
    AI::network::api::full_training_config cfg;
    cfg.dataset_path = "E:\\下载\\123.ndjson";
    cfg.yaml_path = "E:\\文档\\work_space\\C++\\My_lib\\res\\yolov8.yaml";
    cfg.model_name = "test_multiformat";
    cfg.device = "cpu";
    cfg.epochs = 1;
    cfg.batch_size = 1;
    cfg.output_dir = output_dir.string();
    
    // 指定多种保存格式
    cfg.model_format = AI::network::api::save_format::PYTORCH;
    cfg.save_formats = {AI::network::api::save_format::JSON};
    
    // 运行训练
    auto result = AI::network::network::train_from_config(cfg);
    
    // 验证生成了两种格式的文件
    bool has_pt = false, has_json = false;
    for (const auto& entry : std::filesystem::directory_iterator(output_dir)) {
        auto filename = entry.path().filename().string();
        if (filename.find("_best.pt") != std::string::npos) has_pt = true;
        if (filename.find("_best.json") != std::string::npos) has_json = true;
    }
    
    DEBUG_EXPECT_TRUE(has_pt);
    DEBUG_EXPECT_TRUE(has_json);
    
    // 清理
    std::filesystem::remove_all(output_dir);
}
```

- [ ] **Step 2: Run test to verify it fails**

Run: `cmake --build build --config Debug --target test_yolov8_multiformat && build/bin/Debug/test_yolov8_multiformat`
Expected: FAIL（当前只保存JSON格式）

- [ ] **Step 3: Write minimal implementation**

修改 `train_loop` 中的保存逻辑（约第1062-1118行）：

```cpp
// 确定默认保存格式
save_format default_format = save_format::JSON;
if (net_ref.get_impl<AI::network::compatible::yolov8::yolov8_network>()) {
    default_format = save_format::PYTORCH;
}

// 构建保存格式列表（去重）
std::vector<save_format> formats_to_save;
if (cfg.model_format == save_format::AUTO) {
    formats_to_save.push_back(default_format);
} else {
    formats_to_save.push_back(cfg.model_format);
}
for (auto fmt : cfg.save_formats) {
    if (std::find(formats_to_save.begin(), formats_to_save.end(), fmt) == formats_to_save.end()) {
        formats_to_save.push_back(fmt);
    }
}

// 保存最佳模型（所有指定格式）
for (auto fmt : formats_to_save) {
    std::string ext = get_save_format_extension(fmt);
    auto save_path = model_dir / (cfg.model_name + "_best" + ext);
    auto save_res = net_ref.save(save_path.string());
    if (save_res.ok()) {
        print(MES::_log, "  [模型] 最佳模型已保存: {}", save_path.string());
    }
}

// 保存最终模型（所有指定格式）
for (auto fmt : formats_to_save) {
    std::string ext = get_save_format_extension(fmt);
    auto save_path = model_dir / (cfg.model_name + "_final" + ext);
    auto save_res = net_ref.save(save_path.string());
    if (save_res.ok()) {
        print(MES::_inf, "  [模型] 最终模型已保存: {}", save_path.string());
    }
}
```

- [ ] **Step 4: Run test to verify it passes**

Run: `cmake --build build --config Debug --target test_yolov8_multiformat && build/bin/Debug/test_yolov8_multiformat`
Expected: PASS

- [ ] **Step 5: Commit**

```bash
git add include/AI/network/api/network.h tests/test_yolov8_multiformat.cpp
git commit -m "feat: support multiple save formats in train_loop"
```

---

## Task 5: 更新 test_yolov8 使用新保存格式

**Covers:** [S9]

**Files:**
- Modify: `tests/test_yolov8.cpp:60-82`

**Interfaces:**
- Consumes: `full_training_config::model_format`, `full_training_config::save_formats`
- Produces: 更新后的测试配置

- [ ] **Step 1: 修改 run_training 函数**

在 `tests/test_yolov8.cpp` 的 `run_training` 函数中添加保存格式配置：

```cpp
AI::network::api::full_train_result run_training(const std::string& device) {
    AI::network::api::full_training_config cfg;
    cfg.dataset_path = ndjson_path;
    cfg.yaml_path = yaml_path;
    cfg.model_name = "yolov8_" + device;
    cfg.device = device;
    cfg.epochs = epochs;
    cfg.batch_size = batch_size;
    cfg.learning_rate = 0.01f;
    cfg.warmup_epochs = 5;
    cfg.grad_clip_norm = 7000.0f;
    cfg.validation_freq = 10;
    cfg.val_images = 0;
    cfg.download_images = true;
    cfg.cosine_annealing = false;
    cfg.conf_threshold = 0.8f;
    cfg.iou_threshold = 0.7f;
    cfg.max_detections = 300;
    
    // 新增：保存格式配置
    cfg.model_format = AI::network::api::save_format::AUTO;  // 自动检测（YOLOv8 → .pt）
    // cfg.save_formats = {AI::network::api::save_format::JSON};  // 可选：同时保存JSON
    
    return AI::network::network::train_from_config(cfg);
}
```

- [ ] **Step 2: 编译验证**

Run: `cmake --build build --config Release --target test_yolov8`
Expected: 编译成功

- [ ] **Step 3: Commit**

```bash
git add tests/test_yolov8.cpp
git commit -m "feat: update test_yolov8 to use new save format config"
```

---

## Task 6: 添加单元测试验证

**Covers:** [S8]

**Files:**
- Modify: `tests/test_yolov8_save.cpp`
- Modify: `tests/CMakeLists.txt`

**Interfaces:**
- Consumes: `yolov8_network::save()`, `yolov8_network::load()`
- Produces: 完整的单元测试覆盖

- [ ] **Step 1: 添加加载测试**

在 `tests/test_yolov8_save.cpp` 中添加：

```cpp
DEBUG_TEST(yolov8_save, load_pytorch_format) {
    // 构建YOLOv8网络
    AI::network::compatible::yolov8::parser::model_config cfg;
    cfg.nc = 1;
    cfg.backbone = {"conv"};
    cfg.head = {"conv"};
    
    auto result = AI::network::compatible::yolov8::yolov8_network::build_from_config(cfg, 640, 640);
    DEBUG_EXPECT_TRUE(result.ok());
    
    auto net = std::move(result.value());
    
    // 保存
    auto save_path = std::filesystem::temp_directory_path() / "test_load.pt";
    auto save_result = net.save(save_path.string());
    DEBUG_EXPECT_TRUE(save_result.ok());
    
    // 加载
    AI::network::compatible::yolov8::yolov8_network loaded_net;
    auto load_result = loaded_net.load(save_path.string());
    DEBUG_EXPECT_TRUE(load_result.ok());
    
    // 验证参数数量一致
    DEBUG_EXPECT_EQ(net.get_parameter_count(), loaded_net.get_parameter_count());
    
    // 清理
    std::filesystem::remove(save_path);
}
```

- [ ] **Step 2: 更新 CMakeLists.txt**

在 `tests/CMakeLists.txt` 中添加测试目标：

```cmake
add_executable(test_yolov8_save test_yolov8_save.cpp)
target_link_libraries(test_yolov8_save PRIVATE mylib_core mylib_ai_network mylib_ai_compatible yolo_v8 nlohmann_json::nlohmann_json)
set_target_properties(test_yolov8_save PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
    DEBUG_POSTFIX "_debug"
)
```

- [ ] **Step 3: 运行所有测试**

Run: `cmake --build build --config Debug --target test_yolov8_save && build/bin/Debug/test_yolov8_save`
Expected: 所有测试通过

- [ ] **Step 4: Commit**

```bash
git add tests/test_yolov8_save.cpp tests/CMakeLists.txt
git commit -m "test: add comprehensive unit tests for model save formats"
```

---

## Task 7: 更新文档

**Covers:** [S9]

**Files:**
- Modify: `CHANGELOG.md`
- Modify: `README.md` (可选)

**Interfaces:**
- Consumes: 所有实现的任务
- Produces: 更新的文档

- [ ] **Step 1: 更新 CHANGELOG.md**

在 CHANGELOG.md 中添加：

```markdown
## [1.13.7] - 2026-08-11

### Added
- YOLOv8 模型保存格式路由：自动检测网络类型，YOLOv8默认保存为.pt格式
- `full_training_config` 新增 `model_format` 和 `save_formats` 字段，支持多格式同时保存
- `yolov8_network::save_pytorch` 方法：实现PyTorch .pt格式保存（权重+元数据）
- 文件命名格式：`{model_name}_best.{ext}`, `{model_name}_final.{ext}`

### Changed
- `yolov8_network::save` 现在根据文件扩展名自动路由到.pt或.json格式
- `train_loop` 支持多种格式同时保存

### Testing
- 新增 `test_yolov8_save.cpp` 单元测试
- 新增 `test_yolov8_multiformat.cpp` 多格式保存测试
```

- [ ] **Step 2: 编译完整项目**

Run: `cmake --build build --config Release`
Expected: 编译成功，无错误

- [ ] **Step 3: Commit**

```bash
git add CHANGELOG.md
git commit -m "docs: update CHANGELOG for model save format feature"
```

---

## 执行方式

根据任务数量（7个）和耦合程度（紧密耦合），建议使用 **Inline** 执行方式，在当前会话中逐步完成所有任务。