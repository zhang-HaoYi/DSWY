# Neural Network Model Manager Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use compose:subagent (recommended) or compose:execute to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** 新增模型管理类，支持标准 ONNX/JSON 解析写入，更新验证图片保存位置

**Architecture:** Header-only 实现，模型管理类位于 `include/AI/neural_network/models/`，ONNX/JSON 解析委托给 `parser/` 模块

**Tech Stack:** C++17, std::filesystem, 标准 ONNX protobuf

## Global Constraints

- Header-only 实现（所有方法在头文件中）
- 默认路径: `程序所在目录/res/models/模型名称/`
- ONNX 使用标准 protobuf 格式
- JSON 使用 JSON + 伴生 .bin 文件
- 验证图片保存到模型目录下 `validation/epoch_X`

---

### Task 1: 创建 ModelManager 类

**Covers:** S1 (模型管理)

**Files:**
- Create: `include/AI/neural_network/models/model_manager.h`

**Interfaces:**
- Produces: `neural_network::ModelManager` 类

- [ ] **Step 1: 创建头文件**

```cpp
#pragma once

#include <string>
#include <vector>
#include <filesystem>
#include <fstream>
#include <memory>
#include <chrono>
#include <sstream>
#include <iomanip>
#include <algorithm>
#include <iostream>

namespace neural_network {

class ModelManager {
public:
    // 模型信息结构
    struct ModelInfo {
        std::string name;
        std::string path;
        std::string format;  // "onnx", "json", "binary"
        size_t file_size;
        std::string created_time;
        std::string modified_time;
    };

    // 构造函数，指定基础目录（默认为程序所在目录/res/models/）
    explicit ModelManager(const std::string& base_dir = "") {
        if (base_dir.empty()) {
            base_dir_ = get_default_base_dir();
        } else {
            base_dir_ = std::filesystem::path(base_dir);
        }
        std::filesystem::create_directories(base_dir_);
    }

    // 获取默认基础目录：程序所在目录/res/models/
    static std::filesystem::path get_default_base_dir() {
        auto exe_path = std::filesystem::current_path();
        return exe_path / "res" / "models";
    }

    // 获取模型目录
    std::filesystem::path get_model_dir(const std::string& model_name) const {
        return base_dir_ / model_name;
    }

    // 获取模型文件路径
    std::filesystem::path get_model_path(const std::string& model_name, 
                                          const std::string& format = "onnx") const {
        auto ext = (format == "onnx") ? ".onnx" : 
                   (format == "json") ? ".json" : ".bin";
        return get_model_dir(model_name) / (model_name + ext);
    }

    // 获取验证图片目录
    std::filesystem::path get_validation_dir(const std::string& model_name, int epoch) const {
        return get_model_dir(model_name) / "validation" / ("epoch_" + std::to_string(epoch));
    }

    // 保存模型（ONNX格式）
    bool save_onnx(const std::string& model_name, const void* model_data, size_t data_size) {
        auto path = get_model_path(model_name, "onnx");
        std::filesystem::create_directories(path.parent_path());
        
        std::ofstream file(path, std::ios::binary);
        if (!file.is_open()) return false;
        
        file.write(static_cast<const char*>(model_data), data_size);
        return file.good();
    }

    // 保存模型（JSON格式，JSON + 伴生 .bin）
    bool save_json(const std::string& model_name, const std::string& json_data, 
                   const void* binary_data = nullptr, size_t binary_size = 0) {
        auto json_path = get_model_path(model_name, "json");
        auto bin_path = get_model_dir(model_name) / (model_name + ".bin");
        std::filesystem::create_directories(json_path.parent_path());
        
        // 保存 JSON
        {
            std::ofstream file(json_path);
            if (!file.is_open()) return false;
            file << json_data;
            if (!file.good()) return false;
        }
        
        // 保存伴生 .bin（如果有）
        if (binary_data && binary_size > 0) {
            std::ofstream bin_file(bin_path, std::ios::binary);
            if (!bin_file.is_open()) return false;
            bin_file.write(static_cast<const char*>(binary_data), binary_size);
            if (!bin_file.good()) return false;
        }
        
        return true;
    }

    // 加载模型（ONNX格式）
    std::vector<uint8_t> load_onnx(const std::string& model_name) const {
        auto path = get_model_path(model_name, "onnx");
        return load_binary_file(path);
    }

    // 加载模型（JSON格式）
    std::string load_json(const std::string& model_name) const {
        auto path = get_model_path(model_name, "json");
        std::ifstream file(path);
        if (!file.is_open()) return "";
        
        std::stringstream buffer;
        buffer << file.rdbuf();
        return buffer.str();
    }

    // 加载伴生 .bin
    std::vector<uint8_t> load_binary(const std::string& model_name) const {
        auto path = get_model_dir(model_name) / (model_name + ".bin");
        return load_binary_file(path);
    }

    // 列出所有模型
    std::vector<ModelInfo> list_models() const {
        std::vector<ModelInfo> models;
        
        if (!std::filesystem::exists(base_dir_)) {
            return models;
        }
        
        for (const auto& entry : std::filesystem::directory_iterator(base_dir_)) {
            if (!entry.is_directory()) continue;
            
            std::string model_name = entry.path().filename().string();
            auto model_dir = entry.path();
            
            // 检查各种格式
            for (const auto& [format, ext] : std::vector<std::pair<std::string, std::string>>{
                {"onnx", ".onnx"}, {"json", ".json"}, {"binary", ".bin"}}) {
                auto model_file = model_dir / (model_name + ext);
                if (std::filesystem::exists(model_file)) {
                    ModelInfo info;
                    info.name = model_name;
                    info.path = model_file.string();
                    info.format = format;
                    info.file_size = std::filesystem::file_size(model_file);
                    
                    auto mod_time = std::filesystem::last_write_time(model_file);
                    auto sctp = std::chrono::time_point_cast<std::chrono::system_clock::duration>(
                        mod_time - std::filesystem::file_time_type::clock::now() + 
                        std::chrono::system_clock::now());
                    auto t = std::chrono::system_clock::to_time_t(sctp);
                    std::stringstream ss;
                    ss << std::put_time(std::localtime(&t), "%Y-%m-%d %H:%M:%S");
                    info.modified_time = ss.str();
                    
                    models.push_back(info);
                }
            }
        }
        
        // 按修改时间排序
        std::sort(models.begin(), models.end(),
            [](const ModelInfo& a, const ModelInfo& b) {
                return a.modified_time > b.modified_time;
            });
        
        return models;
    }

    // 检查模型是否存在
    bool exists(const std::string& model_name) const {
        return std::filesystem::exists(get_model_dir(model_name));
    }

    // 删除模型
    bool remove(const std::string& model_name) {
        auto dir = get_model_dir(model_name);
        if (!std::filesystem::exists(dir)) return false;
        
        std::error_code ec;
        std::filesystem::remove_all(dir, ec);
        return !ec;
    }

    // 创建验证图片目录
    bool create_validation_dir(const std::string& model_name, int epoch) {
        auto dir = get_validation_dir(model_name, epoch);
        return std::filesystem::create_directories(dir);
    }

private:
    std::filesystem::path base_dir_;
    
    std::vector<uint8_t> load_binary_file(const std::filesystem::path& path) const {
        std::ifstream file(path, std::ios::binary | std::ios::ate);
        if (!file.is_open()) return {};
        
        auto size = file.tellg();
        file.seekg(0, std::ios::beg);
        
        std::vector<uint8_t> buffer(size);
        file.read(reinterpret_cast<char*>(buffer.data()), size);
        return buffer;
    }
};

} // namespace neural_network
```

- [ ] **Step 2: 提交代码**

```bash
git add include/AI/neural_network/models/model_manager.h
git commit -m "feat(neural_network): add ModelManager header-only class"
```

---

### Task 2: 更新 ONNX 解析器（标准实现）

**Covers:** S2 (ONNX 标准化)

**Files:**
- Modify: `include/parser/onnx/onnx_parser.h`
- Modify: `include/parser/onnx/onnx_writer.h`

**Interfaces:**
- Consumes: `parser::onnx::model`, `parser::onnx::graph`
- Produces: 标准 ONNX protobuf 格式

- [ ] **Step 1: 检查现有实现**

查看现有 `onnx_parser.h` 和 `onnx_writer.h` 是否已经是标准实现。如果是，跳过此任务。

- [ ] **Step 2: 如果需要更新，修改 onnx_parser.h**

确保解析器符合 ONNX 标准 protobuf 格式。

- [ ] **Step 3: 如果需要更新，修改 onnx_writer.h**

确保写入器生成标准 ONNX protobuf 格式。

- [ ] **Step 4: 提交代码**

```bash
git add include/parser/onnx/onnx_parser.h include/parser/onnx/onnx_writer.h
git commit -m "refactor(parser): standardize ONNX parser/writer to ONNX protobuf spec"
```

---

### Task 3: 更新 JSON 解析器（JSON + 伴生 .bin）

**Covers:** S3 (JSON 格式)

**Files:**
- Create: `include/parser/json/model_json_parser.h`

**Interfaces:**
- Produces: `parser::json::ModelJsonParser` 类

- [ ] **Step 1: 创建模型 JSON 解析器**

```cpp
#pragma once

#include <string>
#include <vector>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <nlohmann/json.hpp>

namespace parser {
namespace json {

class ModelJsonParser {
public:
    // 保存模型（JSON + 伴生 .bin）
    static bool save(const std::filesystem::path& json_path,
                     const nlohmann::json& metadata,
                     const void* binary_data = nullptr,
                     size_t binary_size = 0) {
        // 创建目录
        std::filesystem::create_directories(json_path.parent_path());
        
        // 保存 JSON
        {
            std::ofstream file(json_path);
            if (!file.is_open()) return false;
            file << metadata.dump(2);
            if (!file.good()) return false;
        }
        
        // 保存伴生 .bin
        if (binary_data && binary_size > 0) {
            auto bin_path = json_path;
            bin_path.replace_extension(".bin");
            std::ofstream bin_file(bin_path, std::ios::binary);
            if (!bin_file.is_open()) return false;
            bin_file.write(static_cast<const char*>(binary_data), binary_size);
            if (!bin_file.good()) return false;
        }
        
        return true;
    }
    
    // 加载模型（JSON + 伴生 .bin）
    static bool load(const std::filesystem::path& json_path,
                     nlohmann::json& metadata,
                     std::vector<uint8_t>& binary_data) {
        // 加载 JSON
        {
            std::ifstream file(json_path);
            if (!file.is_open()) return false;
            try {
                file >> metadata;
            } catch (...) {
                return false;
            }
        }
        
        // 加载伴生 .bin
        auto bin_path = json_path;
        bin_path.replace_extension(".bin");
        if (std::filesystem::exists(bin_path)) {
            std::ifstream bin_file(bin_path, std::ios::binary | std::ios::ate);
            if (bin_file.is_open()) {
                auto size = bin_file.tellg();
                bin_file.seekg(0, std::ios::beg);
                binary_data.resize(size);
                bin_file.read(reinterpret_cast<char*>(binary_data.data()), size);
            }
        }
        
        return true;
    }
    
    // 只加载 JSON（不加载 .bin）
    static bool load_metadata(const std::filesystem::path& json_path,
                              nlohmann::json& metadata) {
        std::ifstream file(json_path);
        if (!file.is_open()) return false;
        try {
            file >> metadata;
            return true;
        } catch (...) {
            return false;
        }
    }
};

} // namespace json
} // namespace parser
```

- [ ] **Step 2: 提交代码**

```bash
git add include/parser/json/model_json_parser.h
git commit -m "feat(parser): add ModelJsonParser with JSON + companion .bin support"
```

---

### Task 4: 更新验证图片保存位置

**Covers:** S4 (验证图片位置)

**Files:**
- Modify: `src/ai_network/api/full_trainer.cpp` (或 `src/AI/neural_network/` 下相关文件)

**Interfaces:**
- Consumes: `ModelManager::get_validation_dir()`

- [ ] **Step 1: 查找验证图片保存代码**

搜索 `validation` 和 `epoch_` 相关代码。

- [ ] **Step 2: 修改验证图片保存路径**

将 `out_dir / "validation" / ("epoch_" + std::to_string(ep))` 改为使用 `ModelManager::get_validation_dir()`。

- [ ] **Step 3: 提交代码**

```bash
git add src/ai_network/api/full_trainer.cpp
git commit -m "fix(training): save validation images to model directory"
```

---

### Task 5: 集成测试

**Covers:** S5 (验证)

**Files:**
- Create: `tests/ai/neural_network/test_model_manager.cpp`

**Interfaces:**
- Consumes: `neural_network::ModelManager`, `parser::json::ModelJsonParser`

- [ ] **Step 1: 创建测试文件**

```cpp
#include "AI/neural_network/models/model_manager.h"
#include "parser/json/model_json_parser.h"
#include <cassert>
#include <iostream>

void test_model_manager() {
    // 使用临时目录测试
    auto test_dir = std::filesystem::temp_directory_path() / "nn_model_test";
    neural_network::ModelManager mgr(test_dir.string());
    
    // 测试保存 ONNX
    std::vector<uint8_t> test_data = {0x01, 0x02, 0x03};
    assert(mgr.save_onnx("test_model", test_data.data(), test_data.size()));
    assert(mgr.exists("test_model"));
    
    // 测试加载 ONNX
    auto loaded = mgr.load_onnx("test_model");
    assert(loaded == test_data);
    
    // 测试保存 JSON
    nlohmann::json meta = {{"name", "test"}, {"version", "1.0"}};
    assert(parser::json::ModelJsonParser::save(
        mgr.get_model_path("test_model2", "json"), meta));
    
    // 测试列表
    auto models = mgr.list_models();
    assert(models.size() >= 2);
    
    // 清理
    mgr.remove("test_model");
    mgr.remove("test_model2");
    std::filesystem::remove_all(test_dir);
    
    std::cout << "All tests passed!" << std::endl;
}

int main() {
    test_model_manager();
    return 0;
}
```

- [ ] **Step 2: 编译运行测试**

```bash
g++ -std=c++17 -I include tests/ai/neural_network/test_model_manager.cpp -o test_model_manager
./test_model_manager
```

- [ ] **Step 3: 提交代码**

```bash
git add tests/ai/neural_network/test_model_manager.cpp
git commit -m "test(neural_network): add ModelManager unit tests"
```

---

### Task 6: 更新文档

**Covers:** S6 (文档)

**Files:**
- Modify: `include/AI/neural_network/README.md`

**Interfaces:**
- 无

- [ ] **Step 1: 更新 README**

添加 ModelManager 使用说明。

- [ ] **Step 2: 提交代码**

```bash
git add include/AI/neural_network/README.md
git commit -m "docs(neural_network): add ModelManager documentation"
```
