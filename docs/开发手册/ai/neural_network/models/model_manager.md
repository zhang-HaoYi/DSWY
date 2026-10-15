# model_manager

> **模块文件**：`include/AI/neural_network/models/model_manager.h`（header-only，无对应 cpp）
> **职责**：模型文件管理器，负责模型目录布局、ONNX/JSON+bin 两种格式的保存与加载、模型列表、存在性检查、删除与验证图片目录管理。
> **相关手册**：[../training/model_exporter.md](../training/model_exporter.md)、[../versioning/checkpoint_io.md](../versioning/checkpoint_io.md)、[../training/dag_trainer.md](../training/dag_trainer.md)

## 目录

- [1. 模块定位](#1-模块定位)
- [2. 引入方式与依赖](#2-引入方式与依赖)
- [3. 类型定义](#3-类型定义)
- [4. API 参考](#4-api-参考)
- [5. 行为详解](#5-行为详解)
- [6. 完整示例](#6-完整示例)
- [7. 常见问题](#7-常见问题)

## 1. 模块定位

ModelManager 管的是模型产物的落盘布局，不管模型内容的语义。权重序列化由 [checkpoint_io.md](../versioning/checkpoint_io.md) 负责，导出格式选择由 [model_exporter.md](../training/model_exporter.md) 负责，本模块只回答"文件放哪、叫什么、怎么取回"。

目录约定（base_dir 默认 `<exe_dir>/res/models/`）：

```
res/models/
└── <model_name>/
    ├── <model_name>.onnx / _best.onnx / _final.onnx
    ├── <model_name>.json + <model_name>.bin（伴生权重）
    ├── class_name.txt          （可选，每行一个类别名）
    └── validation/epoch_<N>/   （验证图片）
```

训练产出的 `_best`（验证集最优）与 `_final` 后缀被识别为同名模型的候选文件，解析优先级 `_best` > 无后缀 > `_final`。

## 2. 引入方式与依赖

```cpp
#include "AI/neural_network/models/model_manager.h"
```

命名空间：`AI::neural_network`（注意不是 models 子命名空间）。

| 依赖 | 用途 |
|------|------|
| `mylib/result.hpp` | mylib::result |
| `file/path.hpp` | file::get_executable_path 定位 exe 目录 |
| `<filesystem>`、`<fstream>` 等标准库 | 路径与文件操作 |

全部方法 inline 定义在头文件里，无链接负担。

## 3. 类型定义

### 3.1 ModelInfo

| 字段 | 类型 | 含义 |
|------|------|------|
| name | std::string | 模型名（子目录名） |
| path | std::string | 模型文件完整路径 |
| format | std::string | "onnx" / "json" / "binary" |
| file_size | size_t = 0 | 文件字节数 |
| modified_time | std::string | "YYYY-MM-DD HH:MM:SS" |
| file_name | std::string | 实际文件名（如 "xxx_best.onnx"） |

⚠️ 同目录同扩展名存在多个候选时按 `_best` > 无后缀 > `_final` 取首个，path/file_size/file_name 都指向该候选。

## 4. API 参考

### 4.1 构造与路径

```cpp
explicit ModelManager(const std::string& base_dir = "");
static std::filesystem::path get_default_base_dir();
std::filesystem::path get_model_dir(const std::string& model_name) const;
std::filesystem::path get_model_path(const std::string& model_name,
                                     const std::string& format = "onnx") const;
std::filesystem::path get_validation_dir(const std::string& model_name, int epoch) const;
const std::filesystem::path& base_dir() const;
```

| 方法 | 返回 |
|------|------|
| 构造 | base_dir 空则用 get_default_base_dir()，并静默创建目录（error_code 吞掉） |
| get_default_base_dir | `<exe_dir>/res/models` |
| get_model_dir | `<base_dir>/<model_name>` |
| get_model_path | `<model_dir>/<model_name><ext>`，ext 按 format：onnx→".onnx"、json→".json"、其他→".bin" |
| get_validation_dir | `<model_dir>/validation/epoch_<epoch>` |
| base_dir | 基础目录引用 |

### 4.2 解析与类别名

```cpp
mylib::result<std::filesystem::path> resolve_model_file(
    const std::string& model_name,
    const std::string& format = "onnx") const;

mylib::result<std::vector<std::string>> load_class_names(
    const std::string& model_name) const;
```

| 方法 | 行为 |
|------|------|
| resolve_model_file | 按 `_best` > 无后缀 > `_final` 找第一个存在的候选；全缺返回 not_found："No model file found for '<name>' in: <dir>" |
| load_class_names | 读 `class_name.txt`（每行一个，去行尾 \r，保留其他空白）；文件不存在 success 空表；打不开 io_error："Failed to open class_name.txt: <path>" |

### 4.3 保存与加载

```cpp
mylib::result<void> save_onnx(const std::string& model_name,
                              const void* model_data, size_t data_size);
mylib::result<void> save_json(const std::string& model_name,
                              const std::string& json_data,
                              const void* binary_data = nullptr,
                              size_t binary_size = 0);
mylib::result<std::vector<uint8_t>> load_onnx(const std::string& model_name) const;
mylib::result<std::string> load_json(const std::string& model_name) const;
mylib::result<std::vector<uint8_t>> load_binary(const std::string& model_name) const;
```

| 方法 | 行为 |
|------|------|
| save_onnx | 写 `<name>.onnx` 二进制 |
| save_json | 写 `<name>.json`；binary_data 非空且 size>0 时再写伴生 `<name>.bin` |
| load_onnx / load_binary | 读整文件到 uint8_t 向量 |
| load_json | 读 `<name>.json` 全文为字符串 |

### 4.4 查询与维护

```cpp
std::vector<ModelInfo> list_models() const;
bool exists(const std::string& model_name) const;
mylib::result<void> remove(const std::string& model_name);
mylib::result<void> create_validation_dir(const std::string& model_name, int epoch);
```

| 方法 | 行为 |
|------|------|
| list_models | 扫 base_dir 的子目录，每种格式出一条 ModelInfo，按修改时间字符串降序 |
| exists | `<model_dir>` 目录存在即 true，不要求模型文件存在 |
| remove | 删除整个模型目录（remove_all，破坏性） |
| create_validation_dir | 建 `<model_dir>/validation/epoch_<epoch>` |

## 5. 行为详解

### 5.1 错误码对照

| 出口 | error_code | message |
|------|-----------|---------|
| resolve_model_file | not_found | "No model file found for '<name>' in: <dir>" |
| load_class_names | io_error | "Failed to open class_name.txt: <path>" |
| save_onnx | io_error | "Failed to create directory: <ec>" / "Failed to open file for writing: <path>" / "Failed to write ONNX data" |
| save_json | io_error | "Failed to create directory: <ec>" / "Failed to open JSON file for writing: <path>" / "Failed to write JSON data" / "Failed to open binary file for writing: <path>" / "Failed to write binary data" |
| load_json | not_found / io_error | "JSON model file not found: <path>" / "Failed to open JSON file: <path>" |
| load_onnx / load_binary | not_found / io_error | "File not found: <path>" / "Failed to open file: <path>" / "Failed to read file data" |
| remove | not_found / io_error | "Model directory not found: <dir>" / "Failed to remove model directory: <ec>" |
| create_validation_dir | io_error | "Failed to create validation directory: <ec>" |

### 5.2 文件命名与候选优先级

`get_model_path` 只认 `<name><ext>` 无后缀形态。训练产出的 `_best`/`_final` 文件要经 `resolve_model_file` 解析，或由 list_models 的候选扫描体现。优先级固定为 `_best` > 无后缀 > `_final`，best 对应验证集最优权重。

format 到扩展名的映射是 if/else 链：onnx 与 json 之外的任何字符串都落到 `.bin`。⚠️ format="binary" 或拼错的格式名都指向 `<name>.bin`，没有格式名校验。

### 5.3 list_models 的口径

每个模型目录对三种格式各扫一次候选（onnx/json/binary），每命中一个产生一条 ModelInfo，所以一个目录最多出三条记录。修改时间从 `last_write_time` 经 clock 差值换算到 system_clock 后格式化。排序键是时间字符串降序，同格式文件的 `_best` 优先级在 path/file_name 中体现。base_dir 不存在时返回空表。

### 5.4 save_json 的非原子性

JSON 与伴生 .bin 分两次写：JSON 写成功后 bin 打开或写入失败会返回 io_error，此时磁盘上残留 JSON 但缺 bin。调用方重试 save_json 会整体覆盖两文件，单独修复半套文件需要自行处理。

### 5.5 class_name.txt 约定

每行一个类别名，行序即 class id 升序。仅去行尾 `\r`，类别名内空格保留。文件缺失返回空表（调用方回退显示 `cls<id>` 数字），与 [detect_dataset.md §5.3](../data/detect_dataset.md) 的类别名回退策略一致。

## 6. 完整示例

示例未在本环境编译，属源码推导。

### 6.1 保存并解析模型文件

```cpp
#include "AI/neural_network/models/model_manager.h"

#include <cstdio>
#include <string>

using namespace AI::neural_network;

void persist(const std::string& name,
             const std::string& json,
             const void* weights, size_t weight_bytes) {
    ModelManager mgr;  // 默认 <exe_dir>/res/models
    auto saved = mgr.save_json(name, json, weights, weight_bytes);
    if (!saved.ok()) {
        std::printf("保存失败: %s\n", saved.error_string().c_str());
        return;
    }
    // 训练产出 <name>_best.bin 时也能解析到
    auto file = mgr.resolve_model_file(name, "json");
    if (file.ok()) {
        std::printf("模型文件: %s\n", file.value().string().c_str());
    }
}
```

### 6.2 列表与验证目录

```cpp
#include "AI/neural_network/models/model_manager.h"

using namespace AI::neural_network;

void inspect(ModelManager& mgr) {
    for (const auto& info : mgr.list_models()) {
        // info.format / info.file_name / info.modified_time
    }
    mgr.create_validation_dir("yolov8n", 12);
    // 验证图片写入 <model_dir>/validation/epoch_12/
    auto dir = mgr.get_validation_dir("yolov8n", 12);
    (void)dir;
}
```

## 7. 常见问题

**Q：exists 返回 true 但加载失败？**
A：exists 只看模型目录是否存在，不检查目录里有没有模型文件。需要精确判断用 resolve_model_file。

**Q：_best 和 _final 文件同时存在会加载哪个？**
A：resolve_model_file 与 list_models 都按 `_best` > 无后缀 > `_final` 取第一个。load_onnx/load_json/load_binary 固定走无后缀 `<name><ext>`，不经候选解析，训练产出的 _best 文件要先改名或用 resolve_model_file 拿到路径后自行读取。

**Q：class_name.txt 缺失会报错吗？**
A：不会，返回空表让调用方回退数字显示。只有文件存在但打不开才报 io_error。

**Q：remove 删的是什么范围？**
A：整个模型目录（包含权重、类别名、validation 图片）。目录不存在报 not_found。这是不可逆操作，调用前确认模型名。

**Q：format 传 "binary" 和传乱写的字符串有区别吗？**
A：没有。扩展名映射只区分 onnx/json，其余一律 `.bin`。

**Q：base_dir 可以指到网络盘或自定义目录吗？**
A：可以，构造函数接收任意路径并尝试创建。但存在性与权限问题由各读写接口的 io_error 报告。
