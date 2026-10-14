# dataset

> 模块文件：include/AI/neural_network/data/dataset.h（声明）+ src/AI/neural_network/data/dataset.cpp（实现）
> 职责：数据集抽象（Sample/Batch/Dataset/Augmentor）与批量加载器 DataLoader（切批、可选洗牌、可选增强）。
> 交叉链接：[../README.md](../README.md)、[detect_dataset.md](./detect_dataset.md)、[ndjson_dataset.md](./ndjson_dataset.md)、[../training/dag_trainer.md](../training/dag_trainer.md)

## 目录

- [1. 模块定位](#1-模块定位)
- [2. 引入方式与依赖](#2-引入方式与依赖)
- [3. 类型定义](#3-类型定义)
- [4. API 参考](#4-api-参考)
- [5. 行为详解](#5-行为详解)
- [6. 完整示例](#6-完整示例)
- [7. 常见问题](#7-常见问题)

## 1. 模块定位

Dataset 给训练循环提供统一的"按索引取样本"接口，DataLoader 把数据集切成 Batch 列表。[../training/dag_trainer.md](../training/dag_trainer.md) 与 [../training/trainer.md](../training/trainer.md) 都只认这两个抽象，具体数据格式由 [detect_dataset.md](./detect_dataset.md)、[ndjson_dataset.md](./ndjson_dataset.md) 等子类实现。

职责边界：

| 能力 | 归属 | 说明 |
|---|---|---|
| 样本与批结构、数据集接口 | 本模块 | 纯抽象 |
| 切批、洗牌、增强调度 | 本模块 DataLoader | 逐样本调 Dataset::get |
| 具体数据解析 | 各数据集子类 | 本模块不碰文件 |
| 增强算法 | Augmentor 实现类 | 本模块只定义接口 |

## 2. 引入方式与依赖

```cpp
#include "AI/neural_network/data/dataset.h"
```

头文件引入树：

```text
dataset.h
├── #include "mylib/result.hpp"
├── #include "AI/neural_network/core/tensor.h"   → Tensor
└── <vector> <cstddef> <random>
```

实现文件追加引入同头（std::shuffle 来自 `<random>` 的传递引入）。链接目标：静态库 `mylib_ai_neural_network`。

## 3. 类型定义

命名空间 `AI::neural_network::data`。

| 类型 | 说明 |
|---|---|
| Sample | 单样本：input + target 两个 Tensor |
| Batch | 批：inputs 与 targets 两个向量，按下标一一对应 |
| Dataset | 数据集抽象基类 |
| Augmentor | 数据增强接口 |
| DataLoader | 批量加载器 |

## 4. API 参考

### 4.1 Dataset

```cpp
virtual size_t size() const = 0;
virtual mylib::result<Sample> get(size_t index) const = 0;
virtual bool supports_visualization() const;                          // 默认 false
virtual std::vector<size_t> indices_by_split(const std::string&) const; // 默认空表
virtual const std::vector<std::string>& class_names() const;          // 默认空表
```

| 方法 | 说明 |
|---|---|
| size | 样本总数 |
| get | 按索引取样本，失败分支由子类定义 |
| supports_visualization | 子类返回 true 后训练循环才调可视化 |
| indices_by_split | 按 train/val/test 过滤索引，默认空表（训练器安全跳过） |
| class_names | 类别名（class_id 0..N-1 升序），无元数据时返回空表，调用方回退显示数值 |

### 4.2 Augmentor

```cpp
virtual Sample apply(const Sample& sample) const = 0;
```

⚠️ 类注释写"默认恒等"，实际是纯虚函数，没有默认实现，具体增强类必须自己写 apply。

### 4.3 DataLoader

```cpp
DataLoader(size_t batch_size, bool shuffle, unsigned seed);
mylib::result<std::vector<Batch>> load_batches(const Dataset& ds) const;
mylib::result<std::vector<Batch>> load_batches(const Dataset& ds,
                                               const std::vector<size_t>& indices) const;
size_t batch_size() const;
bool shuffle() const;
void set_augmentor(const Augmentor* augmentor);
```

| 参数 | 说明 |
|---|---|
| batch_size | 批大小，0 在加载时报错 |
| shuffle | 是否打乱索引顺序 |
| seed | 洗牌随机种子 |
| augmentor | 可选增强器裸指针，nullptr 关闭 |

load_batches(ds) 先取 0..size()-1 全量索引再转调索引版。失败值：

| 失败点 | 返回 |
|---|---|
| batch_size_ == 0 | `invalid_argument`，消息 `DataLoader: 批大小不能为 0` |
| Dataset::get 失败 | 原样转发其错误码与消息 |
| 数据集为空 / 索引为空 | success 加空列表（不算失败） |

## 5. 行为详解

### 5.1 错误码对照

| 接口 | 失败分支 |
|---|---|
| load_batches | `invalid_argument`（批大小 0）；转发 get 的错误 |
| Dataset 各虚函数 | 由子类定义 |
| 构造、访问器、set_augmentor | 无 |

### 5.2 切批与洗牌

| 项 | 行为 |
|---|---|
| 批边界 | 按 batch_size 顺序切，末尾不足一批按剩余成批（最后一批偏小） |
| 洗牌对象 | 只洗索引序列，索引值不动 |
| 洗牌随机性 | 每次 load_batches 都用 `std::mt19937(seed_)` 重新洗，同一实例两次调用得到相同顺序 |
| 批数量 | `(total + batch_size - 1) / batch_size`，提前 reserve |

### 5.3 增强时机

augmentor 在每样本入批前调用：`augmentor_->apply(sample)`，未设置时直接 move 原样本。增强器是观察指针，DataLoader 不负责其生命周期，调用方保证它比 DataLoader 活得久。

### 5.4 失败原子性

任一样本 get 失败时整个 load_batches 立即返回失败，已切好的批次丢弃，不做部分返回。

## 6. 完整示例

示例未在本环境编译，属源码推导。

### 6.1 最小数据集与加载

```cpp
#include "AI/neural_network/data/dataset.h"
#include "AI/neural_network/core/tensor.h"

#include <vector>

using AI::neural_network::Tensor;
using AI::neural_network::data::Batch;
using AI::neural_network::data::DataLoader;
using AI::neural_network::data::Dataset;
using AI::neural_network::data::Sample;

class TinyDataset : public Dataset {
public:
    size_t size() const override { return 4; }

    mylib::result<Sample> get(size_t index) const override {
        if (index >= 4) {
            return mylib::result<Sample>::failure(
                mylib::error_code::out_of_range, "index 越界");
        }
        Sample s;
        s.input = Tensor({2});
        s.target = Tensor({1});
        s.input.data()[0] = static_cast<float>(index);
        s.input.data()[1] = 1.0f;
        s.target.data()[0] = 0.5f;
        return mylib::result<Sample>::success(std::move(s));
    }
};

int load_demo() {
    TinyDataset ds;
    DataLoader loader(2, /*shuffle=*/true, 42);
    auto batches = loader.load_batches(ds);
    return batches.ok() ? static_cast<int>(batches.value().size()) : -1;
}
```

### 6.2 split 子集加载

```cpp
#include "AI/neural_network/data/dataset.h"

#include <vector>

using AI::neural_network::data::Batch;
using AI::neural_network::data::DataLoader;
using AI::neural_network::data::Dataset;

mylib::result<std::vector<Batch>> load_train_split(const Dataset& ds, unsigned seed) {
    DataLoader loader(8, true, seed);
    std::vector<size_t> idx = ds.indices_by_split("train");
    if (idx.empty()) {
        return loader.load_batches(ds);          // 无划分概念时全量加载
    }
    return loader.load_batches(ds, idx);
}
```

## 7. 常见问题

**Q：batch_size 传 0 会怎样？**

load_batches 返回 `invalid_argument`。构造时不校验，报错推迟到加载时。

**Q：shuffle 开着，每个 epoch 的顺序一样吗？**

一样。每次加载都用同一个 seed_ 起新随机数引擎。要每轮不同顺序，构造 DataLoader 时逐轮换 seed。

**Q：最后一个 batch 会补零吗？**

不会，末批按剩余样本成批。下游按 batch.inputs.size() 实际大小处理即可。

**Q：indices_by_split 返回空是错误吗？**

不是。空表表示数据集没有划分概念，训练器会回退全集或安全跳过，属于正常语义。

**Q：增强器可以中途换吗？**

可以，set_augmentor 随时调用，传 nullptr 关闭。下一次 load_batches 生效。

**Q：class_names 空表意味着什么？（2026-10-14，r1）**

数据集没有类别元数据（基类默认实现即空表），训练可视化/推理侧回退显示 `cls<id>` 数值。DetectDataset 两路（NDJSON/COCO）都会按稠密 id 升序填充该表；train_yolov8 训练启动后写 `checkpoint_dir/class_name.txt`（逐行），加载侧 `ModelManager::load_class_names` 读取——缺文件同样回退空表。
