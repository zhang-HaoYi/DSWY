# model_exporter

> 模块文件：include/AI/neural_network/training/model_exporter.h（全部方法 inline，无对应 .cpp）
> 职责：把训练得到的算子权重复用 CheckpointIO::save 按格式导出为文件，支持单格式与批量导出。
> 交叉链接：[../README.md](../README.md)、[dag_trainer.md](./dag_trainer.md)、[../versioning/checkpoint_io.md](../versioning/checkpoint_io.md)、[../core/operator.md](../core/operator.md)

## 目录

- [1. 模块定位](#1-模块定位)
- [2. 引入方式与依赖](#2-引入方式与依赖)
- [3. 类型定义](#3-类型定义)
- [4. API 参考](#4-api-参考)
- [5. 行为详解](#5-行为详解)
- [6. 完整示例](#6-完整示例)
- [7. 常见问题](#7-常见问题)

## 1. 模块定位

ModelExporter 是导出流程的薄封装。它负责拼文件名和遍历格式列表，真正的落盘工作全部委托给 [../versioning/checkpoint_io.md](../versioning/checkpoint_io.md) 的 CheckpointIO::save。

职责边界：

| 能力 | 归属 | 说明 |
|---|---|---|
| 文件名拼接、格式遍历 | 本模块 | 输出路径 = output_dir / model_name + 扩展名 |
| 序列化与落盘 | CheckpointIO::save | 本模块不接触文件内容 |
| 导出格式配置 | TrainConfig::ExportConfig（[dag_trainer.md](./dag_trainer.md)） | 构造时以 const 引用保存 |
| 导出时机 | [dag_trainer.md](./dag_trainer.md) | 训练收尾调用本类 |

⚠️ 头文件注释写"format 必须是 supported_formats() 中的值之一"，实现并不校验格式，未知格式按 `.<format>` 原样拼扩展名继续导出。以代码为准，该注释列入待确认清单。

## 2. 引入方式与依赖

```cpp
#include "AI/neural_network/training/model_exporter.h"
```

头文件引入树：

```text
model_exporter.h
├── #include "mylib/result.hpp"
├── #include "AI/neural_network/training/dag_trainer.h"      → TrainConfig::ExportConfig
├── #include "AI/neural_network/core/operator.h"            → OperatorBase
├── #include "AI/neural_network/versioning/checkpoint_io.h" → CheckpointIO::save
└── <string> <vector> <memory>
```

Header-only，无独立编译单元。链接目标：静态库 `mylib_ai_neural_network`（CheckpointIO 的实现所在）。

## 3. 类型定义

命名空间 `AI::neural_network::training`。

| 类型 | 定义位置 | 说明 |
|---|---|---|
| ModelExporter | 本模块 | 导出器类，无虚函数、无继承 |
| TrainConfig::ExportConfig | [dag_trainer.md](./dag_trainer.md) | 导出配置，本模块只读它的 formats 字段 |

构造函数：

```cpp
explicit ModelExporter(const TrainConfig::ExportConfig& cfg);
```

| 参数 | 说明 |
|---|---|
| cfg | 导出配置，以 const 引用保存到 export_cfg_，不拷贝 |

⚠️ 生命周期：export_cfg_ 是引用成员，ExportConfig 对象必须比 ModelExporter 活得久。训练侧的常规用法是在栈上用训练配置里的 export_cfg 构造，函数返回前一起销毁。

## 4. API 参考

### 4.1 export_model

```cpp
mylib::result<void> export_model(
    const std::vector<std::shared_ptr<neural_network::OperatorBase>>& ops,
    const std::string& model_name,
    const std::string& output_dir,
    const std::string& format) const;
```

| 参数 | 说明 |
|---|---|
| ops | 待导出的算子列表（含权重） |
| model_name | 文件名主体，不含扩展名 |
| output_dir | 输出目录，不做存在性检查 |
| format | 格式串，映射规则见 format_extension |

成功值：文件已写出。失败值：原样转发 CheckpointIO::save 的返回（错误码取值见 [../versioning/checkpoint_io.md](../versioning/checkpoint_io.md)）。

处理流程（与实现一致）：拼 `output_dir + "/" + model_name + format_extension(format)`，调 CheckpointIO::save 并直接返回其结果。

### 4.2 export_all_formats

```cpp
mylib::result<std::vector<std::string>> export_all_formats(
    const std::vector<std::shared_ptr<neural_network::OperatorBase>>& ops,
    const std::string& model_name,
    const std::string& output_dir) const;
```

| 参数 | 说明 |
|---|---|
| ops | 待导出的算子列表 |
| model_name | 文件名主体 |
| output_dir | 输出目录 |

成功值：成功导出的文件路径列表，顺序与 export_cfg_.formats 一致。失败值：

| 失败点 | 返回 |
|---|---|
| 任一格式落盘失败 | `io_error`，消息取 CheckpointIO 的失败消息 |

处理流程（与实现一致）：遍历 export_cfg_.formats，逐个拼路径并调 CheckpointIO::save；失败立即返回，成功则把路径压入列表。formats 为空时循环不执行，返回 success 加空列表。

### 4.3 supported_formats（静态）

```cpp
static std::vector<std::string> supported_formats();
```

返回 `{"json", "yaml", "onnx"}`。无失败分支。

### 4.4 format_extension（静态）

```cpp
static std::string format_extension(const std::string& format);
```

| format | 返回 |
|---|---|
| `"json"` | `.json` |
| `"yaml"` | `.yaml` |
| `"onnx"` | `.onnx` |
| 其他任意串 | `"." + format`（含空串，返回单独一个点） |

无失败分支，未知格式不报错。

## 5. 行为详解

### 5.1 错误码对照

| 接口 | 失败分支 |
|---|---|
| export_model | 转发 CheckpointIO::save，错误码不变 |
| export_all_formats | 任一格式失败统一包装为 `io_error`，丢失底层错误码 |
| supported_formats / format_extension | 无 |
| 构造函数 | 无 |

⚠️ 同一次落盘失败在两个接口里错误码口径不同：单格式导出保留 CheckpointIO 的原始错误码，批量导出压平成 io_error。批量失败要定位根因时，改用 export_model 逐格式复现。

### 5.2 文件命名与路径

路径公式：`output_dir + "/" + model_name + <扩展名>`。

| 情况 | 结果 |
|---|---|
| output_dir 带尾斜杠 | 出现双斜杠 `//`，多数文件系统可接受 |
| output_dir 为空串 | 生成 `"/model_name.ext"`，落到当前盘根目录语义由平台决定 |
| format 未知 | 扩展名兜底为 `.<format>`，文件照常写出 |
| formats 里有重复项 | 同一路径覆盖写，列表里出现重复路径 |

本模块不创建目录、不检查可写性，目录不存在时由 CheckpointIO::save 报错。

### 5.3 批量导出的残留

export_all_formats 失败即返回，已经写出的文件留在磁盘上，返回值里也拿不到这批路径。调用方要么接受残留，要么改用 export_model 循环并自行记录每步结果。

### 5.4 与训练流程的衔接

[dag_trainer.md](./dag_trainer.md) 的训练收尾用 TrainConfig 里的 export_cfg 构造本类，导出全部配置格式。本模块不感知训练状态，也不修改算子列表。

## 6. 完整示例

示例未在本环境编译，属源码推导。

### 6.1 单格式导出

```cpp
#include "AI/neural_network/training/model_exporter.h"
#include "mylib/result.hpp"

#include <memory>
#include <string>
#include <vector>

using AI::neural_network::OperatorBase;
using AI::neural_network::training::ModelExporter;
using AI::neural_network::training::TrainConfig;

mylib::result<void> export_json(
    const TrainConfig::ExportConfig& cfg,
    const std::vector<std::shared_ptr<OperatorBase>>& ops) {
    ModelExporter exporter(cfg);
    return exporter.export_model(ops, "model_v1", "out", "json");
}
```

### 6.2 批量导出与错误分流

```cpp
#include "AI/neural_network/training/model_exporter.h"
#include "mylib/result.hpp"

#include <cstdio>
#include <memory>
#include <string>
#include <vector>

using AI::neural_network::OperatorBase;
using AI::neural_network::training::ModelExporter;
using AI::neural_network::training::TrainConfig;

int export_all(
    const TrainConfig::ExportConfig& cfg,
    const std::vector<std::shared_ptr<OperatorBase>>& ops) {
    ModelExporter exporter(cfg);
    auto result = exporter.export_all_formats(ops, "model_v1", "out");
    if (!result.ok()) {
        std::printf("export failed: %s\n", result.message().c_str());
        return 1;
    }
    for (const auto& path : result.value()) {
        std::printf("exported: %s\n", path.c_str());
    }
    return result.value().empty() ? 2 : 0;  // formats 为空属于配置遗漏
}
```

## 7. 常见问题

**Q：传一个 supported_formats() 之外的格式会报错吗？**

不会。format_extension 对未知格式兜底成 `.<format>`，文件照常写出，内容仍是 CheckpointIO 的默认序列化。真正决定内容的是 CheckpointIO::save，不是格式串。

**Q：export_all_formats 的错误码为什么和单格式不一样？**

批量接口把任何底层失败统一包装成 io_error，只保留消息文本。需要区分权限、路径还是序列化问题时，用 export_model 逐个格式跑。

**Q：ExportConfig 里 formats 为空会怎样？**

返回 success 加空列表，属于"无操作成功"。配置遗漏时不会有任何提示，建议调用方检查返回列表是否为空。

**Q：ModelExporter 能存到容器里长期持有吗？**

不建议。它持 const 引用成员，ExportConfig 一销毁引用就悬空。用栈上短生命周期对象，或者保证配置对象的生命周期覆盖导出器。

**Q：导出的文件名能带子目录吗？**

model_name 只是文件名主体，里面写路径分隔符会拼进路径字符串，行为取决于平台文件系统。规范用法是把目录放 output_dir，model_name 不含分隔符。
