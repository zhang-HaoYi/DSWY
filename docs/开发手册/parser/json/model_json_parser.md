# model_json_parser 模块手册

> 模块文件：include/parser/json/model_json_parser.h（header-only，无对应 .cpp）
> 职责：保存与加载模型 JSON 元数据及其伴生 .bin 二进制文件。
> 交叉链接：[README.md](../README.md)；JSON 值类型见 [json_value.md](json_value.md)；第三方 JSON 见 [nlohmann_compat.md](nlohmann_compat.md)。

## 目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [完整示例](#6-完整示例)
7. [常见问题](#7-常见问题)

## 1. 模块定位

| 范围 | 说明 |
|---|---|
| 负责 | JSON 元数据文件的读写、伴生 .bin 文件的读写、两者路径的互相推导 |
| 不负责 | JSON 内容语义校验；二进制数据的格式解析；文件锁与并发写入 |

设计要点：

- 全部方法在类内定义，header-only，不需要链接 `dswy_parser` 之外的解析实现。
- JSON 解析与序列化交给 `nlohmann::json`，错误经 `dswy::result` 返回，不抛异常。
- 伴生文件命名：把 `.json` 路径的扩展名换成 `.bin`，其余部分不变。

## 2. 引入方式与依赖

```cpp
#include <parser/json/model_json_parser.h>
```

头文件内部引入：

```text
model_json_parser.h
├── <string>、<vector>、<fstream>、<sstream>、<filesystem>、<cstdint>
├── <nlohmann/json.hpp>   → 第三方 nlohmann-json
└── "dswy/result.hpp"     → include/dswy/result.hpp（dswy::result、dswy::error_code；旧路径 include/mylib/result.hpp 为兼容转发头）
```

| 依赖 | 用途 |
|---|---|
| nlohmann-json | JSON 读写 |
| `std::filesystem` | 目录创建、路径推导、文件存在性检查 |
| `dswy::result` | 错误返回 |

## 3. 类型定义

### 3.1 `class ModelJsonParser`

| 类型别名 | 定义 | 用途 |
|---|---|---|
| `save_result` | `dswy::result<void>` | `save` 返回值 |
| `load_result` | `dswy::result<std::pair<nlohmann::json, std::vector<uint8_t>>>` | `load` 返回值 |
| `metadata_result` | `dswy::result<nlohmann::json>` | `load_metadata` 返回值 |

## 4. API 参考

### 4.1 `save`

```cpp
static save_result save(
    const std::string& json_path,
    const nlohmann::json& metadata,
    const void* binary_data = nullptr,
    std::size_t binary_size = 0);
```

| 参数 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `json_path` | `const std::string&` | 无 | JSON 文件路径 |
| `metadata` | `const nlohmann::json&` | 无 | 要写入的元数据 |
| `binary_data` | `const void*` | `nullptr` | 二进制数据指针，空则不写 .bin |
| `binary_size` | `std::size_t` | `0` | 二进制字节数 |

成功返回无值的 `save_result`；失败返回 `dswy::error_code` 与描述。

处理流程（与实现一致）：

1. `std::filesystem::create_directories(path.parent_path(), ec)` 创建父目录，失败返回 `io_error`。
2. 以文本模式打开 `json_path`，写入 `metadata.dump(4)`。打不开返回 `io_error`；`dump` 抛异常返回 `serialization_error`；写入后 `file.good()` 为 false 返回 `io_error`。
3. 若 `binary_data` 非空且 `binary_size > 0`，用 `derive_bin_path` 得到 .bin 路径，以二进制模式写入该区间。打不开或写入失败返回 `io_error`。
4. 全部成功返回 `save_result::success()`。

| 失败点 | 返回 | 附带描述 |
|---|---|---|
| 创建目录失败 | `io_error` | `Failed to create directory: ...` |
| JSON 文件打不开 | `io_error` | `Failed to open JSON file for writing: ...` |
| JSON 序列化异常 | `serialization_error` | `Failed to serialize JSON: ...` |
| JSON 写入失败 | `io_error` | `Failed to write JSON data to: ...` |
| .bin 打不开 | `io_error` | `Failed to open binary file for writing: ...` |
| .bin 写入失败 | `io_error` | `Failed to write binary data to: ...` |

### 4.2 `load`

```cpp
static load_result load(const std::string& json_path);
```

| 参数 | 类型 | 说明 |
|---|---|---|
| `json_path` | `const std::string&` | JSON 文件路径 |

成功返回 `std::pair<nlohmann::json, std::vector<uint8_t>>`。JSON 文件不存在或解析失败返回错误；伴生 .bin 不存在不算错误，二进制部分为空 vector。

处理流程（与实现一致）：

1. `fs::exists(json_path)` 为 false 返回 `not_found`。
2. 打开 JSON 文件，`file >> metadata`。打不开返回 `io_error`；`nlohmann::json::parse_error` 或其他 `std::exception` 返回 `parse_error`。
3. 若 `derive_bin_path` 指向的文件存在，按 `ios::binary | ios::ate` 读取全部字节。打不开或读取失败返回 `io_error`。
4. 返回 `success(make_pair(metadata, binary_data))`。

| 失败点 | 返回 | 附带描述 |
|---|---|---|
| JSON 文件不存在 | `not_found` | `JSON file not found: ...` |
| JSON 文件打不开 | `io_error` | `Failed to open JSON file: ...` |
| JSON 解析异常 | `parse_error` | `JSON parse error: ...` 或 `Failed to read JSON: ...` |
| .bin 打不开或读取失败 | `io_error` | `Failed to open binary file: ...` 或 `Failed to read binary data from: ...` |

### 4.3 `load_metadata`

```cpp
static metadata_result load_metadata(const std::string& json_path);
```

只读 JSON 文件，不触碰 .bin。失败点与 `load` 的 JSON 部分一致：`not_found`、`io_error`、`parse_error`。

### 4.4 `derive_bin_path`

```cpp
static std::filesystem::path derive_bin_path(const std::filesystem::path& json_path);
```

| 参数 | 类型 | 说明 |
|---|---|---|
| `json_path` | `const std::filesystem::path&` | JSON 路径 |

返回 `json_path.parent_path() / (json_path.stem().string() + ".bin")`。无参数错误处理。

## 5. 行为详解

| 场景 | 行为 |
|---|---|
| `binary_data == nullptr` 或 `binary_size == 0` | 只写 JSON 文件，不生成 .bin |
| .bin 不存在时 `load` | 成功，二进制为空 vector |
| 目标文件已存在 | `save` 直接覆盖，不提示、不备份 |
| 两步写入中断 | JSON 与 .bin 可能只写了一个，无回滚机制 |
| 扩展名不是 .json | `derive_bin_path` 仍把扩展名替换为 .bin，如 `a.txt` 得到 `a.bin` |

> ⚠️ `save` 是先写 JSON 再写 .bin，失败时已写入的 JSON 保留。需要原子性时由调用方先写临时文件再改名。

> ⚠️ 路径传 `const std::string&`，内部用窄字符 `ofstream` / `ifstream`。Windows 下含中文的绝对路径是否能打开取决于运行时代码页，与 [onnx_parser.md §4.2](../onnx/onnx_parser.md#42-parse_from_file) 的宽路径方案不同。

并发与内存：类无状态，静态方法可多线程调用；文件写入本身不加锁，同一路径并发写由调用方协调。

## 6. 完整示例

```cpp
#include <parser/json/model_json_parser.h>
#include <iostream>

int main() {
    namespace pj = parser::json;

    nlohmann::json meta = {{"name", "my_model"}, {"version", "1.0"}};
    std::vector<uint8_t> weights = {1, 2, 3, 4};

    // ① 保存 JSON 与伴生 .bin
    auto saved = pj::ModelJsonParser::save(
        "model/my_model.json", meta,
        weights.data(), weights.size());
    if (!saved.ok()) {
        std::cout << "save failed\n";
        return 1;
    }

    // ② 加载 JSON 与 .bin
    auto loaded = pj::ModelJsonParser::load("model/my_model.json");
    if (!loaded.ok()) {
        std::cout << "load failed\n";
        return 1;
    }
    std::cout << loaded.value().first.at("name").get<std::string>() << "\n";
    std::cout << loaded.value().second.size() << "\n";

    // ③ 只读元数据
    auto meta_only = pj::ModelJsonParser::load_metadata("model/my_model.json");
    std::cout << meta_only.value().at("version").get<std::string>() << "\n";
}
```

预期输出：

```text
my_model
4
1.0
```

> 示例未在本次任务环境中编译运行，依据源码签名与分支行为写成。

## 7. 常见问题

**`save` 只想写 JSON 怎么办？** 保持 `binary_data` 默认 `nullptr`，或传 `binary_size = 0`，实现会跳过 .bin 分支。

**为什么 `load` 不报 .bin 缺失？** 实现把 .bin 当可选伴生文件，缺失时返回空 vector。要区分“没有权重”和“文件损坏”，由调用方检查返回 vector 是否为空。

**`dswy::result<void>` 怎么判断成功？** 用 `ok()`，如 `if (!saved.ok())`。`value()` 对 void 特化的行为以 `include/dswy/result.hpp` 为准，本模块源码中只使用 `ok()` 与 `failure(...)`。