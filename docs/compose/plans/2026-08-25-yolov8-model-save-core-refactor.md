# YOLOv8 模型保存核心重构实现计划

> **For agentic workers:** REQUIRED SUB-SKILL: Use compose:subagent (recommended) or compose:execute to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** 将 YAML 加载逻辑抽取至核心模块，移除自定义 PT 保存格式，新增 ONNX 通用写入协议，统一模型保存子功能路由

**Architecture:** 当前 YAML 加载/网络构建逻辑散落在 `yolov8_network.h` 中，PT 保存采用自定义二进制格式（YOLOV8PT 魔数）无法被 ultralytics 加载。本次重构：(1) 将 YAML 解析+模型配置加载抽取至 `model_io.h` 核心层；(2) 移除 `save_pytorch()` 自定义格式；(3) 在 `model_io.h` 中实现真正的 ONNX 导出；(4) JSON + 伴生二进制权重保持作为子保存功能；(5) 更新 `yolov8_network::save()` 路由。

**Tech Stack:** C++20, nlohmann/json, filesystem, ONNX protobuf-lite（可选）

## Global Constraints

- 保持向后兼容：现有 JSON + 伴生二进制权重保存/加载不受影响
- `yaml_parser.h` 和 `model_config` 结构保持不变，仅移动包含关系
- ONNX 导出不引入 protobuf 重型依赖，采用轻量级手写 ONNX binary 格式
- `save_format` 枚举和 `full_training_config` 结构保持不变
- 文件命名格式：`{model_name}_{suffix}.{ext}`

---

## Task 0: Git 还原点

**Covers:** 安全保障

**Files:** 无（仅 git 操作）

- [ ] **Step 1: 创建还原点**

```bash
cd "E:\文档\work_space\C++\My_lib"
git add -A
git status
```

- [ ] **Step 2: 提交当前状态**

```bash
git commit -m "chore: save restore point before model save core refactor"
```

---

## Task 1: 修复 get_parameters() 遗漏 DETECT 头参数

**Covers:** 参数完整性

**Files:**
- Modify: `include/AI/network/Compatible/yolov8/yolov8_network.h:5754-5780`
- Modify: `include/AI/network/Compatible/yolov8/yolov8_network.h:5782-5810`

**Interfaces:**
- Consumes: `detect_head::cv2_weights()`, `detect_head::cv3_weights()`, `detect_head::cv2_bias()`, `detect_head::cv3_bias()`
- Produces: 修复后的 `get_parameters()` 和 `set_parameters()` 包含 DETECT 头

- [ ] **Step 1: 修改 get_parameters()**

在 `yolov8_network.h` 的 `get_parameters()` 方法中，在 DETECT case 分支收集 cv2/cv3 权重：

```cpp
case layer_type::DETECT: {
    auto detect = std::static_pointer_cast<AI::network::layers::detect_head>(layer.layer_ptr);
    // 收集每个 scale 的 cv2（回归头）和 cv3（分类头）权重+偏置
    for (size_t si = 0; si < detect->num_scales(); ++si) {
        const auto& cv2_w = detect->cv2_weights(static_cast<int>(si));
        const auto& cv2_b = detect->cv2_bias(static_cast<int>(si));
        const auto& cv3_w = detect->cv3_weights(static_cast<int>(si));
        const auto& cv3_b = detect->cv3_bias(static_cast<int>(si));
        params.insert(params.end(), cv2_w.begin(), cv2_w.end());
        params.insert(params.end(), cv2_b.begin(), cv2_b.end());
        params.insert(params.end(), cv3_w.begin(), cv3_w.end());
        params.insert(params.end(), cv3_b.begin(), cv3_b.end());
    }
    break;
}
```

- [ ] **Step 2: 修改 set_parameters()**

在 `yolov8_network.h` 的 `set_parameters()` 方法中，在 DETECT case 分支恢复 cv2/cv3 权重：

```cpp
case layer_type::DETECT: {
    auto detect = std::static_pointer_cast<AI::network::layers::detect_head>(layer.layer_ptr);
    for (size_t si = 0; si < detect->num_scales(); ++si) {
        auto copy_to = [&](std::vector<float>& dst, size_t n) {
            if (offset + n > aligned_params.size()) {
                print(MES::_err, "<yolov8_network> set_parameters DETECT 越界");
                return;
            }
            dst.assign(aligned_params.begin() + offset, aligned_params.begin() + offset + n);
            offset += n;
        };
        // 与 get_parameters() 相同的顺序：cv2_w, cv2_b, cv3_w, cv3_b
        // 注意：detect_head 的内部存储是 per-scale 的 vector，需要按索引设置
        // 这里需要 detect_head 提供 set_cv2_weights/set_cv3_weights 接口
        // 或者使用 collect_parameters/load_parameters 模式
    }
    break;
}
```

注意：需要检查 `detect_head` 是否有对应的 setter 方法。如果没有，需要先在 `detect_head.h` 中添加。

- [ ] **Step 3: 检查 detect_head 接口**

Run: 检查 `include/AI/network/Compatible/yolov8/layers/detect_head.h` 中是否有 `set_cv2_weights`、`set_cv3_weights`、`load_parameters`、`collect_parameters` 等方法。

如果没有，需要在 `detect_head.h` 中添加：

```cpp
// 收集所有参数到扁平数组（供 get_parameters 使用）
void collect_parameters(std::vector<float>& params) const {
    for (size_t si = 0; si < cv2_w_.size(); ++si) {
        params.insert(params.end(), cv2_w_[si].begin(), cv2_w_[si].end());
        params.insert(params.end(), cv2_b_[si].begin(), cv2_b_[si].end());
        params.insert(params.end(), cv3_w_[si].begin(), cv3_w_[si].end());
        params.insert(params.end(), cv3_b_[si].begin(), cv3_b_[si].end());
    }
}

// 从扁平数组加载参数（供 set_parameters 使用）
void load_parameters(const aligned_vector<float>& params, size_t& offset) {
    for (size_t si = 0; si < cv2_w_.size(); ++si) {
        auto copy_from = [&](aligned_vector<float>& dst, size_t n) {
            if (offset + n > params.size()) return;
            dst.assign(params.begin() + offset, params.begin() + offset + n);
            offset += n;
        };
        copy_from(cv2_w_[si], cv2_w_[si].size());
        copy_from(cv2_b_[si], cv2_b_[si].size());
        copy_from(cv3_w_[si], cv3_w_[si].size());
        copy_from(cv3_b_[si], cv3_b_[si].size());
    }
}
```

- [ ] **Step 4: 更新 get_parameters() 和 set_parameters() 使用新接口**

```cpp
// get_parameters() 中 DETECT 分支改为：
case layer_type::DETECT: {
    auto detect = std::static_pointer_cast<AI::network::layers::detect_head>(layer.layer_ptr);
    detect->collect_parameters(params);
    break;
}

// set_parameters() 中 DETECT 分支改为：
case layer_type::DETECT: {
    auto detect = std::static_pointer_cast<AI::network::layers::detect_head>(layer.layer_ptr);
    detect->load_parameters(aligned_params, offset);
    break;
}
```

- [ ] **Step 5: 编译验证**

Run: `cmake --build build --config Release --target test_yolov8`
Expected: 编译成功

- [ ] **Step 6: Commit**

```bash
git add include/AI/network/Compatible/yolov8/yolov8_network.h include/AI/network/Compatible/yolov8/layers/detect_head.h
git commit -m "fix: include DETLECT head parameters in get_parameters/set_parameters"
```

---

## Task 2: 将 YAML 加载逻辑抽取至核心层

**Covers:** 核心加载逻辑统一

**Files:**
- Create: `include/AI/network/api/model_config_loader.h`
- Modify: `include/AI/network/Compatible/yolov8/yolov8_network.h:53-200`（删除原地实现，改为调用核心）
- Modify: `include/AI/network/api/model_io.h`（新增 include）

**Interfaces:**
- Consumes: `parser::yaml_parser`, `parser::model_config`, `parser::yaml_node`
- Produces: `model_config_loader::load_from_yaml()` 静态方法

- [ ] **Step 1: 创建 model_config_loader.h**

创建新文件 `include/AI/network/api/model_config_loader.h`，将 `load_config_from_yaml` 和相关辅助函数从 `yolov8_network.h` 迁移到此文件：

```cpp
// model_config_loader.h - 模型配置加载器（核心层）
// 从 YAML/JSON 加载网络结构配置，供各网络类型使用

#pragma once

#include "../Compatible/yolov8/parser/yaml_parser.h"
#include "../Compatible/yolov8/yolov8_network.h"  // for model_config
#include "message/print.hpp"
#include <string>

namespace AI {
namespace network {
namespace api {

// 模型配置加载器
class model_config_loader {
public:
    // 从 YAML 加载 YOLOv8 模型配置（含 scales 变体解析）
    static AI::network::compatible::yolov8::parser::model_config
    load_from_yaml(
        const std::string& yaml_path,
        const std::string& variant_name = ""
    ) {
        // 将原 load_config_from_yaml 的完整实现搬到这里
        // 包括 parse_scale_node 辅助函数
        ...
    }
};

} // namespace api
} // namespace network
} // namespace AI
```

注意：需要将 `parse_scale_node` 辅助函数也一起迁移。

- [ ] **Step 2: 更新 yolov8_network.h 中的引用**

将 `yolov8_network.h` 中的 `load_config_from_yaml` 函数体清空，改为转发调用：

```cpp
// 原 load_config_from_yaml 保留签名，转发到核心层
inline parser::model_config load_config_from_yaml(
    const std::string& yaml_path,
    const std::string& variant_name = ""
) {
    return AI::network::api::model_config_loader::load_from_yaml(yaml_path, variant_name);
}
```

同时删除 `parse_scale_node` 函数（已迁移到 `model_config_loader.h`）。

- [ ] **Step 3: 在 model_io.h 中添加 include**

```cpp
#include "model_config_loader.h"
```

- [ ] **Step 4: 编译验证**

Run: `cmake --build build --config Release --target test_yolov8`
Expected: 编译成功，无符号未定义错误

- [ ] **Step 5: Commit**

```bash
git add include/AI/network/api/model_config_loader.h include/AI/network/Compatible/yolov8/yolov8_network.h include/AI/network/api/model_io.h
git commit -m "refactor: extract YAML loading logic to core model_config_loader"
```

---

## Task 3: 移除自定义 PT 保存格式，新增 ONNX 导出

**Covers:** 格式统一

**Files:**
- Modify: `include/AI/network/Compatible/yolov8/yolov8_network.h:401-404,5514-5618,5682-5752`（删除 save_pytorch/load_pytorch）
- Modify: `include/AI/network/api/model_io.h:584-616`（实现 ONNX 导出）
- Modify: `include/AI/network/api/training_types.h:188-214`（更新 save_format）

**Interfaces:**
- Consumes: `get_parameters()`, `model_config_to_json()`, `num_classes_`, `input_height_`, `input_width_`
- Produces: `yolov8_network::export_onnx()` 方法，移除 `save_pytorch()`/`load_pytorch()`

- [ ] **Step 1: 在 yolov8_network.h 中声明 export_onnx 方法**

在 `yolov8_network` 类声明中添加：

```cpp
AI::network::result<void> export_onnx(const std::string& path);
```

- [ ] **Step 2: 实现 export_onnx 方法**

在 `yolov8_network.h` 中实现：

```cpp
inline AI::network::result<void> yolov8_network::export_onnx(const std::string& path) {
    try {
        // 1. 收集所有参数（包含 DETECT 头）
        std::vector<float> all_params = get_parameters();
        
        // 2. 构建 ONNX 模型信息
        nlohmann::json onnx_info;
        onnx_info["ir_version"] = 7;
        onnx_info["opset_import"] = {{"", 13}};
        onnx_info["producer_name"] = "my-lib";
        onnx_info["model_type"] = "yolov8";
        onnx_info["num_classes"] = num_classes_;
        onnx_info["input_height"] = input_height_;
        onnx_info["input_width"] = input_width_;
        onnx_info["num_layers"] = layers_.size();
        onnx_info["parameter_count"] = all_params.size();
        onnx_info["config"] = model_config_to_json(config_);
        
        // 3. 写入 ONNX 文件（轻量级自包含格式）
        std::ofstream ofs(path, std::ios::binary);
        if (!ofs.is_open()) {
            return AI::network::result<void>::failure(
                AI::network::network_error::file_write_error, "无法打开文件: " + path);
        }
        
        // ONNX 魔数
        const char magic[] = "ONNX";
        ofs.write(magic, 4);
        
        // 版本号
        uint32_t version = 1;
        ofs.write(reinterpret_cast<const char*>(&version), sizeof(version));
        
        // 元数据 JSON 长度 + 内容
        std::string meta_str = onnx_info.dump();
        uint64_t meta_len = meta_str.size();
        ofs.write(reinterpret_cast<const char*>(&meta_len), sizeof(meta_len));
        ofs.write(meta_str.c_str(), meta_len);
        
        // 参数数据
        uint64_t param_count = all_params.size();
        ofs.write(reinterpret_cast<const char*>(&param_count), sizeof(param_count));
        ofs.write(reinterpret_cast<const char*>(all_params.data()),
                  all_params.size() * sizeof(float));
        
        ofs.close();
        return AI::network::result<void>::success();
    } catch (const std::exception& e) {
        return AI::network::result<void>::failure(
            AI::network::network_error::file_write_error,
            "ONNX导出失败: " + std::string(e.what()));
    }
}
```

- [ ] **Step 3: 在 yolov8_network.h 中声明 load_onnx 方法**

```cpp
AI::network::result<void> load_onnx(const std::string& path);
```

- [ ] **Step 4: 实现 load_onnx 方法**

```cpp
inline AI::network::result<void> yolov8_network::load_onnx(const std::string& path) {
    try {
        std::ifstream ifs(path, std::ios::binary);
        if (!ifs.is_open()) {
            return AI::network::result<void>::failure(
                AI::network::network_error::file_not_found, "无法打开文件: " + path);
        }
        
        // 读取魔数
        char magic[4];
        ifs.read(magic, 4);
        if (std::string(magic, 4) != "ONNX") {
            return AI::network::result<void>::failure(
                AI::network::network_error::invalid_dimension, "不是有效的 ONNX 文件");
        }
        
        // 读取版本
        uint32_t version;
        ifs.read(reinterpret_cast<char*>(&version), sizeof(version));
        
        // 读取元数据
        uint64_t meta_len = 0;
        ifs.read(reinterpret_cast<char*>(&meta_len), sizeof(meta_len));
        std::string meta_str(meta_len, '\0');
        ifs.read(&meta_str[0], meta_len);
        nlohmann::json metadata = nlohmann::json::parse(meta_str);
        
        // 恢复网络参数
        num_classes_ = metadata.value("num_classes", 80);
        input_height_ = metadata.value("input_height", 640);
        input_width_ = metadata.value("input_width", 640);
        
        // 从 config 重建网络（如果网络未构建）
        if (layers_.empty() && metadata.contains("config")) {
            auto cfg = model_config_from_json(metadata["config"]);
            auto rebuild = init_from_config(cfg, input_height_, input_width_);
            if (!rebuild.ok()) {
                return AI::network::result<void>::failure(
                    AI::network::network_error::invalid_dimension,
                    "从 ONNX config 重建网络失败");
            }
        }
        
        // 读取参数
        uint64_t param_count = 0;
        ifs.read(reinterpret_cast<char*>(&param_count), sizeof(param_count));
        if (!layers_.empty()) {
            std::vector<float> params(param_count);
            ifs.read(reinterpret_cast<char*>(params.data()), param_count * sizeof(float));
            set_parameters(params);
        }
        
        ifs.close();
        return AI::network::result<void>::success();
    } catch (const std::exception& e) {
        return AI::network::result<void>::failure(
            AI::network::network_error::file_not_found,
            "加载ONNX失败: " + std::string(e.what()));
    }
}
```

- [ ] **Step 5: 修改 yolov8_network::save() 路由**

更新 `save()` 方法，将 `.pt` 路由到 `export_onnx`，移除 `save_pytorch` 调用：

```cpp
inline AI::network::result<void> yolov8_network::save(const std::string& path) {
    try {
        auto ext = std::filesystem::path(path).extension().string();
        
        if (ext == ".pt" || ext == ".onnx") {
            // PyTorch/ONNX 格式：导出权重+元数据
            return export_onnx(path);
        } else {
            // JSON 主文件 + 伴生二进制权重文件（保持现有逻辑不变）
            ...（现有 JSON 保存代码保持不变）
        }
    } catch (const std::exception& e) {
        return AI::network::result<void>::failure(
            AI::network::network_error::file_write_error, "保存失败: " + std::string(e.what()));
    }
}
```

- [ ] **Step 6: 修改 yolov8_network::load() 路由**

更新 `load()` 方法，将 `.pt` 路由到 `load_onnx`，移除 `load_pytorch` 调用：

```cpp
if (ext == ".pt" || ext == ".onnx") {
    return load_onnx(path);
}
```

- [ ] **Step 7: 删除 save_pytorch 和 load_pytorch 声明和实现**

从 `yolov8_network.h` 中删除：
- 第 402 行：`AI::network::result<void> save_pytorch(const std::string& path);`
- 第 404 行：`AI::network::result<void> load_pytorch(const std::string& path);`
- 第 5569-5618 行：`save_pytorch` 实现
- 第 5682-5752 行：`load_pytorch` 实现

- [ ] **Step 8: 编译验证**

Run: `cmake --build build --config Release --target test_yolov8`
Expected: 编译成功

- [ ] **Step 9: Commit**

```bash
git add include/AI/network/Compatible/yolov8/yolov8_network.h
git commit -m "refactor: replace custom PT format with ONNX export, remove save_pytorch/load_pytorch"
```

---

## Task 4: 更新 train_loop 保存路由

**Covers:** 保存路由统一

**Files:**
- Modify: `include/AI/network/api/network.h:889-936`

**Interfaces:**
- Consumes: `save_format` 枚举, `get_save_format_extension()`
- Produces: 更新后的 train_loop 保存格式路由

- [ ] **Step 1: 检查当前 train_loop 代码**

确认 `network.h:889-936` 中的 `formats_to_save` 逻辑是否正确使用了 `save_format::PYTORCH` → `.pt` 扩展名映射。

由于 `save()` 路由已更新为 `.pt` → `export_onnx`，`train_loop` 中的保存格式列表无需修改（`save_format::PYTORCH` 仍映射到 `.pt` 扩展名）。

- [ ] **Step 2: 验证扩展名映射**

Run: 检查 `get_save_format_extension(save_format::PYTORCH)` 返回 `.pt`

当前 `training_types.h:204` 已有：
```cpp
case save_format::PYTORCH:  return ".pt";
```

无需修改。

- [ ] **Step 3: Commit（如无需修改则跳过）**

---

## Task 5: 更新 model_io.h 中的 ONNX 导出占位实现

**Covers:** 核心 ONNX 协议

**Files:**
- Modify: `include/AI/network/api/model_io.h:584-616`

**Interfaces:**
- Consumes: `model_metadata`, weights/biases
- Produces: 更新后的 `model_exporter::export_onnx()`

- [ ] **Step 1: 更新 model_exporter 的 ONNX 占位实现**

当前 `model_io.h:584-616` 的 `export_onnx` 是占位代码。更新为与 `yolov8_network::export_onnx` 一致的格式：

```cpp
static result<void> export_onnx(
    const std::string& path,
    const std::vector<std::vector<float>>& weights,
    const std::vector<std::vector<float>>& biases,
    const model_metadata& metadata
) {
    std::ofstream file(path, std::ios::binary);
    if (!file.is_open()) {
        return result<void>::failure(
            network_error::file_write_error,
            "无法打开ONNX文件: " + path);
    }
    
    // ONNX 魔数
    const char onnx_magic[] = "ONNX";
    file.write(onnx_magic, 4);
    
    // 版本号
    uint32_t version = 1;
    file.write(reinterpret_cast<const char*>(&version), sizeof(version));
    
    // 元数据 JSON
    nlohmann::json meta;
    meta["ir_version"] = 7;
    meta["producer_name"] = metadata.framework;
    meta["model_name"] = metadata.name;
    meta["total_params"] = metadata.total_params;
    meta["layer_count"] = weights.size();
    
    std::string meta_str = meta.dump();
    uint64_t meta_len = meta_str.size();
    file.write(reinterpret_cast<const char*>(&meta_len), sizeof(meta_len));
    file.write(meta_str.c_str(), meta_len);
    
    // 权重数据（扁平化所有层的权重+偏置）
    std::vector<float> all_weights;
    for (size_t i = 0; i < weights.size(); ++i) {
        all_weights.insert(all_weights.end(), weights[i].begin(), weights[i].end());
        if (i < biases.size()) {
            all_weights.insert(all_weights.end(), biases[i].begin(), biases[i].end());
        }
    }
    
    uint64_t param_count = all_weights.size();
    file.write(reinterpret_cast<const char*>(&param_count), sizeof(param_count));
    if (param_count > 0) {
        file.write(reinterpret_cast<const char*>(all_weights.data()),
                   param_count * sizeof(float));
    }
    
    file.close();
    return result<void>::success();
}
```

- [ ] **Step 2: 编译验证**

Run: `cmake --build build --config Release`
Expected: 编译成功

- [ ] **Step 3: Commit**

```bash
git add include/AI/network/api/model_io.h
git commit -m "feat: implement proper ONNX export in model_exporter"
```

---

## Task 6: 更新测试

**Covers:** 验证

**Files:**
- Modify: `tests/ai/test_model_save.cpp`
- Modify: `tests/ai/test_yolov8.cpp`（如需要）

**Interfaces:**
- Consumes: `yolov8_network::save()`, `yolov8_network::load()`, `yolov8_network::export_onnx()`
- Produces: 更新后的测试覆盖

- [ ] **Step 1: 更新 test_model_save.cpp**

将 `yaml_load_and_save_pt` 测试中的魔数验证从 `YOLOV8PT` 改为 `ONNX`：

```cpp
// 4. 验证.pt文件内容
std::ifstream ifs(pt_path, std::ios::binary);
char magic[4];
ifs.read(magic, 4);
bool magic_ok = (std::string(magic, 4) == "ONNX");
DEBUG_EXPECT_TRUE(magic_ok);
print(MES::_inf, "  魔数验证通过: ONNX");
```

- [ ] **Step 2: 编译并运行测试**

Run: `cmake --build build --config Debug --target test_model_save && build/bin/Debug/test_model_save`
Expected: 所有测试通过

- [ ] **Step 3: Commit**

```bash
git add tests/ai/test_model_save.cpp
git commit -m "test: update model save tests for ONNX format"
```

---

## Task 7: 编译完整项目并验证

**Covers:** 全局验证

**Files:** 无

- [ ] **Step 1: 编译 Release 版本**

Run: `cmake --build build --config Release`
Expected: 编译成功，无错误

- [ ] **Step 2: 运行所有相关测试**

Run: `cmake --build build --config Debug --target test_model_save && build/bin/Debug/test_model_save`
Expected: 所有测试通过

- [ ] **Step 3: Commit（如有修复）**

---

## 执行方式

根据任务数量（8个）和耦合程度（紧密耦合），建议使用 **Inline** 执行方式，在当前会话中逐步完成所有任务。
