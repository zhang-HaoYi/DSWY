# ndjson_dataset

> 模块文件：include/AI/neural_network/data/ndjson_dataset.h（声明）+ src/AI/neural_network/data/ndjson_dataset.cpp（实现）
> 职责：把 NDJSON 文件逐行解析成 Sample 列表的文本数据集，支持对象行与纯数组行两种格式。
> 交叉链接：[../README.md](../README.md)、[dataset.md](./dataset.md)、[ndjson_converter.md](./ndjson_converter.md)、[../registry/dataset_registry.md](../registry/dataset_registry.md)

## 目录

- [1. 模块定位](#1-模块定位)
- [2. 引入方式与依赖](#2-引入方式与依赖)
- [3. 类型定义](#3-类型定义)
- [4. API 参考](#4-api-参考)
- [5. 行为详解](#5-行为详解)
- [6. 完整示例](#6-完整示例)
- [7. 常见问题](#7-常见问题)

## 1. 模块定位

NdjsonDataset 是 [dataset.md](./dataset.md) 的最简具体实现，构造时一次性把文件读进内存 vector<Sample>，get 只做数组下标访问。[../registry/dataset_registry.md](../registry/dataset_registry.md) 的内置 ndjson 数据集经 [ndjson_converter.md](./ndjson_converter.md) 转换后落到本类消费的文件格式。

职责边界：

| 能力 | 归属 | 说明 |
|---|---|---|
| 行解析、样本缓存 | 本模块 | nlohmann::json 解析 |
| 数据集接口 | [dataset.md](./dataset.md) | Dataset 基类 |
| 检测数据格式 | [detect_dataset.md](./detect_dataset.md) | 图像标注走那边 |
| 注册与按名创建 | [../registry/dataset_registry.md](../registry/dataset_registry.md) | 类型名 `"ndjson"` 系 |

## 2. 引入方式与依赖

```cpp
#include "AI/neural_network/data/ndjson_dataset.h"
```

头文件引入树：

```text
ndjson_dataset.h
├── #include "mylib/result.hpp"
├── #include "AI/neural_network/data/dataset.h"   → Dataset / Sample / Tensor
└── <string> <vector>
```

实现文件追加引入 `<fstream>` 与 `nlohmann/json.hpp`（第三方 JSON 库）。链接目标：静态库 `mylib_ai_neural_network`。

## 3. 类型定义

命名空间 `AI::neural_network::data`。

| 类型 | 说明 |
|---|---|
| NdjsonDataset | Dataset 派生类，内部持 vector<Sample> |

支持的两种行格式：

| 格式 | 示例 | input | target |
|---|---|---|---|
| 对象行 | `{"input":[1,2],"target":[3]}` | input 数组 | target 数组（可多元素） |
| 纯数组行 | `[1,2,3]` | 除末元素外的全部 | 末元素（单元素张量） |

## 4. API 参考

### 4.1 构造函数

```cpp
explicit NdjsonDataset(const std::string& path);
```

| 参数 | 说明 |
|---|---|
| path | NDJSON 文件路径 |

⚠️ 构造函数无法返回 result。文件打不开时静默清空样本表，调用方以 `size()==0` 判断失败，注意与"文件存在但零有效行"无法区分。

### 4.2 size / get

```cpp
size_t size() const override;
mylib::result<Sample> get(size_t index) const override;
```

| 接口 | 说明 |
|---|---|
| size | 已解析样本数 |
| get | 按下标取样本（拷贝返回） |

失败值：

| 失败点 | 返回 |
|---|---|
| index >= size | `out_of_range`，消息 `NdjsonDataset: 索引越界` |

### 4.3 parse_line（静态）

```cpp
static mylib::result<Sample> parse_line(const std::string& line);
```

| 参数 | 说明 |
|---|---|
| line | 一行 JSON 文本 |

失败值：

| 失败点 | 返回 |
|---|---|
| JSON 语法错误 | `parse_error`，消息 `NdjsonDataset: 行 JSON 解析失败: <异常文本>` |
| 对象行缺 input 或 target 键 | `parse_error`，消息 `NdjsonDataset: 对象行缺少 input/target 键` |
| input/target 含非数值元素或不是数组 | `parse_error`，消息 `NdjsonDataset: input/target 须为数值数组` |
| 纯数组行少于 2 个元素 | `parse_error`，消息 `NdjsonDataset: 纯数组行至少需 2 个元素` |
| 行不是对象也不是数组 | `parse_error`，消息 `NdjsonDataset: 行须为对象或数组` |

成功值：1D 张量 Sample，input 长度 = 输入元素数，target 长度按格式表。异常在内部捕获转 result，不外抛。

## 5. 行为详解

### 5.1 错误码对照

| 接口 | 失败分支 |
|---|---|
| get | `out_of_range` |
| parse_line | `parse_error`（五种情形见 §4.3） |
| 构造函数 | 无错误通道，失败表现为空数据集 |

### 5.2 构造期逐行处理

1. 每行先剥左侧空白（空格、Tab、回车），全空白行跳过。
2. 剥离后首字符为 `#` 的行按注释跳过。
3. 其余行走 parse_line，成功的入列。
4. 解析失败的行静默跳过，不计数不报错（容错向前兼容）。

结果是"能解析多少算多少"，坏行会让数据集变小而不留痕迹。排查数据问题时要对照源文件行数与 size()。

### 5.3 内存与拷贝

构造时全量载入，内存占用与文件大小同数量级。get 返回 Sample 拷贝（const 方法内 `samples_[index]` 复制），高频访问会有张量拷贝开销。

## 6. 完整示例

示例未在本环境编译，属源码推导。

### 6.1 加载并取样本

```cpp
#include "AI/neural_network/data/ndjson_dataset.h"

#include <string>

using AI::neural_network::data::NdjsonDataset;
using AI::neural_network::data::Sample;

int load_and_read(const std::string& path) {
    NdjsonDataset ds(path);
    if (ds.size() == 0) return -1;   // 文件打不开或零有效行

    auto sample = ds.get(0);
    return sample.ok() ? static_cast<int>(sample.value().input.size()) : -2;
}
```

### 6.2 单行解析（校验数据格式）

```cpp
#include "AI/neural_network/data/ndjson_dataset.h"

#include <string>

using AI::neural_network::data::NdjsonDataset;

bool line_valid(const std::string& line) {
    auto r = NdjsonDataset::parse_line(line);
    return r.ok();   // 失败时 r.message() 给出五类原因之一
}
```

## 7. 常见问题

**Q：构造后怎么知道加载成功？**

看 size()。文件打不开和零有效行都是 0，需要区分时先用 std::filesystem 检查文件是否存在、非空。

**Q：某一行 JSON 写错了，会报错吗？**

构造期不会。坏行被静默跳过，数据集变小。要严格校验就先用 parse_line 逐行检查。

**Q：纯数组行的 target 是什么？**

只有数组最后一个元素，input 是其余全部。要多元素 target 用对象行格式。

**Q：支持注释吗？**

支持。剥离行首空白后以 # 开头的行整行跳过，注释不进入解析。

**Q：get 为什么慢？**

它返回 Sample 拷贝。循环训练时更常见的做法是经 [dataset.md](./dataset.md) 的 DataLoader 一次切批，减少往返次数。
