# config_parser

> 模块文件：声明 `include/AI/neural_network/config/config_parser.h`（转发 `core/config.h` 的 `ConfigParser` 声明）＋ 实现 `src/AI/neural_network/config/config_parser.cpp`
> 职责：JSON 配置解析（文件/字符串 → `NetworkConfig`）与配置合法性校验。
> 交叉链接：[README.md](../README.md) ｜ 相邻模块：[../core/config.md](../core/config.md)、[../registry/builtin_registry.md](../registry/builtin_registry.md)、[../runtime/dag_builder.md](../runtime/dag_builder.md)

- [1. 模块定位](#1-模块定位)
- [2. 引入方式与依赖](#2-引入方式与依赖)
- [3. API 参考](#3-api-参考)
- [4. 行为详解](#4-行为详解)
- [5. 完整示例](#5-完整示例)
- [6. 常见问题](#6-常见问题)

## 1. 模块定位

`ConfigParser` 是配置 JSON 与 `NetworkConfig` 之间的桥。解析侧做字段映射与类型转换，校验侧检查名称、算子注册与连接引用。

| 与相邻模块的关系 | 说明 |
|---|---|
| [../core/config.md](../core/config.md) | 数据结构与接口声明所在地 |
| [../registry/builtin_registry.md](../registry/builtin_registry.md) | 解析入口先调 `ensure_built_in_registered()` 完成内置注册 |
| [../registry/operator_registry.md](../registry/operator_registry.md) | 校验算子类型是否已注册 |
| [../runtime/dag_builder.md](../runtime/dag_builder.md) | 校验通过的配置进入 DAG 构建 |

设计要点：

1. 解析入口先触发内置注册（幂等），保证校验阶段注册表非空。
2. 字段解析宽松：缺失的可选字段保持默认值；必填字段缺失才报错。
3. nlohmann 异常在内部捕获并转成 `mylib::result` 失败，不外抛。

## 2. 引入方式与依赖

```cpp
#include "AI/neural_network/config/config_parser.h"
```

该头只 `#include "AI/neural_network/core/config.h"`，转发声明。实现文件依赖：

| 依赖项 | 类型 | 用途 |
|---|---|---|
| `<fstream>` `<sstream>` `<set>` | 标准库 | 文件读取、集合去重 |
| `nlohmann/json.hpp` | 第三方（CMake `find_package(nlohmann_json)` 必需） | JSON 解析 |
| [../core/config.md](../core/config.md) | 本分支模块 | 配置结构 |
| [../registry/operator_registry.md](../registry/operator_registry.md) | 本分支模块 | 算子类型注册表 |
| [../registry/builtin_registry.md](../registry/builtin_registry.md) | 本分支模块 | 内置注册入口 |

## 3. API 参考

命名空间 `AI::neural_network`。

### 3.1 `parse_network`

```cpp
static mylib::result<NetworkConfig> parse_network(const std::string& config_path);
```

| 参数 | 类型 | 说明 |
|---|---|---|
| `config_path` | `const std::string&` | JSON 配置文件路径 |

处理流程（与实现一致）：

1. 调 `ensure_built_in_registered()`（幂等）。
2. `std::ifstream` 打开文件，失败返回 `mylib::error_code::io_error`，消息 `无法打开配置文件: <path>`。
3. `file >> j` 解析，捕获 `nlohmann::json::exception` 返回 `mylib::error_code::parse_error`，消息 `JSON 解析失败: <what>`。
4. 转 `json_to_config`（见 §4.1）。

### 3.2 `parse_json`

```cpp
static mylib::result<NetworkConfig> parse_json(const std::string& json_str);
```

处理流程同上，差别只在输入源：`nlohmann::json::parse(json_str)`，解析异常同样返回 `parse_error`。

### 3.3 `validate`

```cpp
static mylib::result<void> validate(const NetworkConfig& config);
```

处理流程（与实现一致）：

1. `config.name` 为空：`invalid_argument`，消息 `网络名称不能为空`。
2. `config.operators` 为空：`invalid_argument`，消息 `网络至少需要一个算子`。
3. 取 `OperatorRegistry::get_registry().names()`；非空时逐算子查 `type`，未注册返回 `invalid_argument`，消息 `算子类型未注册: "<type>" (算子名称: "<name>")。已注册的算子类型: <逗号列表>`（名称为空时省略括号段）。注册表为空时跳过此检查。例外：v3 专属复合算子 `pose_head` 由 v3 算子契约注册表声明与创建（v1 `OperatorRegistry::create("pose_head")` 仍确定性失败），validate 在配置层放行该类型，使 [yolov8_pose_presets.md](./yolov8_pose_presets.md) 的两条 pose 预设可通过校验；该放行不改变 v1 的创建能力。
4. 收集全部算子 `name`（不含 `type`）作为合法节点集，保留节点为 `input`、`output`。
5. 逐连接校验：
   - `from == to`：`invalid_argument`，消息 `连接不能自连: <from> -> <to>`。
   - `from` 不在节点集且不在保留节点：`invalid_argument`，消息 `连接引用的源节点不存在: <from>。可用的算子名称: <列表>（以及保留节点: input, output）`。
   - `to` 同规则，消息前缀 `连接引用的目标节点不存在`。
   - `input_index != -1 && input_index < 0`：`invalid_argument`，消息 `连接 input_index 非法: <from> → <to>，input_index=<n>（非 -1 时必须 >= 0）`。
6. 全部通过返回 `success`。

## 4. 行为详解

### 4.1 JSON 字段映射

顶层字段（缺失时取默认值）：

| JSON 字段 | 目标字段 | 要求 | 默认/缺失行为 |
|---|---|---|---|
| `name` | `NetworkConfig::name` | 必填，字符串 | 缺失或非字符串：`parse_error`，`配置缺少 name 字段或类型错误` |
| `version` | `NetworkConfig::version` | 可选字符串 | 缺失填 `"1.0.0"` |
| `operators` | `NetworkConfig::operators` | 可选数组 | 缺失为空列表 |
| `connections` | `NetworkConfig::connections` | 可选数组 | 缺失为空列表 |
| `loss` | `NetworkConfig::loss` | 可选对象 | 缺失保持 `LossConfig` 默认值 |
| `dataset` | `NetworkConfig::dataset` | 可选对象 | 缺失保持 `DatasetConfig` 默认值 |

`operators[]` 元素：

| JSON 字段 | 目标字段 | 要求 | 说明 |
|---|---|---|---|
| `type` | `OperatorConfig::type` | 必填字符串 | 缺失：`parse_error`，`算子缺少 type 字段或类型错误` |
| `name` | `OperatorConfig::name` | 可选字符串 | 连接引用键 |
| `params` | `OperatorConfig::params` | 可选对象 | 类型转换见 §4.2 |
| 无映射 | `bias_init_value`、`has_bias_init` |  | 保持默认 `0.0f` / `false` |

`connections[]` 元素：`from`、`to`（字符串，缺失则字段保持空）、`input_index`（整数，缺失保持 `-1`）。

`loss` 对象：`type`（字符串）、`params`（对象，见 §4.2）。

`dataset` 对象：

| JSON 字段 | 目标字段 | 要求 |
|---|---|---|
| `type` | 字符串 | 可选 |
| `fallback` | 字符串数组 | 数组内非字符串元素被忽略 |
| `path` / `images_dir` | 字符串 | 可选 |
| `img_size` / `cache_size` | 整数 | 可选 |
| `download_images` | 布尔 | 可选 |

### 4.2 `params` 值类型转换

算子 `params`（`std::map<std::string, std::any>`）：

| JSON 类型 | 存入 `any` 的类型 | 说明 |
|---|---|---|
| 整数 | `int` | |
| 浮点 | `double` | 注意是 `double`，消费方读 `float` 会 `bad_any_cast` |
| 字符串 | `std::string` | |
| 布尔 | `bool` | |
| 数组 | `std::vector<int>` | 仅收整数/浮点元素，浮点被截断为 `int`；其他元素跳过 |
| 对象/其他 | 不存 | 该键被跳过 |

损失 `params`：

| JSON 类型 | 存入 `any` 的类型 |
|---|---|
| 字符串 | `std::string` |
| 布尔 | `bool`（如 `center_weight` 开关，原样保存） |
| 任意数字 | `double`（整数同样存 `double`） |
| 数组/对象 | 跳过 |

> ⚠️ 浮点参数存的是 `double`、整数参数存的是 `int`，损失数字统一 `double`。消费方用 `std::any_cast<float>` 读算子浮点参数会抛 `std::bad_any_cast`，应读 `double` 后转换。这是参数读写双方的契约差异点。

### 4.3 校验范围

| 校验项 | 做 | 不做 |
|---|---|---|
| 网络名非空 | ✓ | |
| 至少一个算子 | ✓ | |
| 算子 type 已注册 | 注册表非空时 | 注册表为空时跳过 |
| 连接端点存在、不自连 | ✓ | |
| `input_index` 取值 | ✓ | |
| 无环 |  | 交给 [../runtime/dag_builder.md](../runtime/dag_builder.md) |
| 布局兼容 |  | 由算子 `check_layout`（[../core/operator.md](../core/operator.md) §4.11）在运行期校验 |
| `loss`/`dataset` 字段 |  | 不校验 |

### 4.4 错误码对照表

| 失败点 | 错误码 | 消息 |
|---|---|---|
| 配置文件打不开 | `mylib::error_code::io_error` | `无法打开配置文件: <path>` |
| JSON 语法错误 | `mylib::error_code::parse_error` | `JSON 解析失败: <what>` |
| 缺 `name` | `parse_error` | `配置缺少 name 字段或类型错误` |
| 算子缺 `type` | `parse_error` | `算子缺少 type 字段或类型错误` |
| 名称为空 | `invalid_argument` | `网络名称不能为空` |
| 无算子 | `invalid_argument` | `网络至少需要一个算子` |
| 算子未注册 | `invalid_argument` | 见 §3.3 第 3 步 |
| 自连/端点不存在 | `invalid_argument` | 见 §3.3 第 5 步 |
| `input_index` 非法 | `invalid_argument` | 见 §3.3 第 5 步 |

## 5. 完整示例

```cpp
#include <iostream>
#include "AI/neural_network/config/config_parser.h"

using namespace AI::neural_network;

int main() {
    // ① JSON 字符串解析（dense 已内置注册）
    const char* json = R"({
        "name": "mlp",
        "version": "1.0.0",
        "operators": [
            {"type": "dense", "name": "fc1", "params": {"in": 4, "out": 2}}
        ],
        "connections": [
            {"from": "input", "to": "fc1"},
            {"from": "fc1", "to": "output"}
        ]
    })";
    auto cfg = ConfigParser::parse_json(json);
    if (!cfg.ok()) {
        std::cout << cfg.message() << "\n";
        return 1;
    }

    // ② 校验
    auto v = ConfigParser::validate(cfg.value());
    std::cout << (v.ok() ? "valid" : v.message()) << "\n";

    // ③ 读算子参数（注意是 int 而不是 float）
    const auto& p = cfg.value().operators[0].params;
    std::cout << std::any_cast<int>(p.at("out")) << "\n";

    // ④ 文件不存在
    auto miss = ConfigParser::parse_network("no_such.json");
    std::cout << miss.message() << "\n";
    return 0;
}
```

预期输出：

```text
valid
2
无法打开配置文件: no_such.json
```

> 示例未在本环境编译，属源码推导。

## 6. 常见问题

**JSON 里的算子 `name` 和 `type` 有什么区别？**
`type` 决定实例化哪种算子（注册表键），`name` 是 DAG 里的节点名，`connections` 只认 `name`。同类型算子可以有多个不同 `name` 的实例。

**解析浮点参数后 `any_cast<float>` 为什么抛异常？**
解析器把 JSON 浮点存成 `double`，整数存成 `int`。按 §4.2 的表读取。

**校验通过但构建 DAG 失败？**
`validate` 不检查环、布局与张量形状，这些在 [../runtime/dag_builder.md](../runtime/dag_builder.md) 和运行期前向校验中完成。
