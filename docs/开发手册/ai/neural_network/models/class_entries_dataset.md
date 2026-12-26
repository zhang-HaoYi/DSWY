# class_entries_dataset

> 模块文件：`include/AI/neural_network/models/class_entries_dataset.h`（声明）＋ `src/AI/neural_network/models/class_entries_dataset.cpp`（实现）
> 职责：把数据集元数据统一转换为 class_name.txt 类别条目（训练 v1/v3 写出共用），DSWY 取 meta()、其余数据集取 class_names()。
> 交叉链接：[README.md](../README.md) ｜ 相邻模块：[class_entries.md](./class_entries.md)、[model_manager.md](./model_manager.md)、[class_palette.md](./class_palette.md)、[../data/dswy_dataset.md](../data/dswy_dataset.md)、[../v3/train.md](../v3/train.md)

- [1. 模块定位](#1-模块定位)
- [2. 引入方式与依赖](#2-引入方式与依赖)
- [3. API 参考](#3-api-参考)
- [4. 行为详解](#4-行为详解)
- [5. 完整示例](#5-完整示例)
- [6. 测试与验收](#6-测试与验收)
- [7. 易错点](#7-易错点)

## 1. 模块定位

训练写出 class_name.txt 的数据源只允许有一个口径：examples/model 的 v1（start_training.cpp）与 v3（train_v3.cpp）训练都先调 `class_entries_from_dataset` 构造 `ClassEntries`，再调 [class_entries.md](./class_entries.md) 的 `save_class_entries_file` 落盘。本模块只读取数据集元数据，不写文件、不改训练链语义，也不猜类别名或槽位。

| 与相邻模块的关系 | 说明 |
|---|---|
| [class_entries.md](./class_entries.md) | 定义 `ClassEntry` / `ClassEntries`、序列化与写出；本模块只产出条目 |
| [../data/dswy_dataset.md](../data/dswy_dataset.md) | `DswyDataset::meta()` 提供类别名、保护标记、关键点槽位与 kpt_shape |
| [../v3/train.md](../v3/train.md) | v3 训练写出调用点 train_v3.cpp 的 write_class_names |

## 2. 引入方式与依赖

```cpp
#include "AI/neural_network/models/class_entries_dataset.h"
```

命名空间：`AI::neural_network`。

| 依赖项 | 用途 |
|---|---|
| `AI/neural_network/models/class_entries.h` | ClassEntry / ClassEntries 类型 |
| `AI/neural_network/data/dataset.h` | data::Dataset 基类（class_names()） |
| `AI/neural_network/data/dswy_dataset.h` | 仅 .cpp 引入，读取 DswyDataset::meta() |

头文件只留函数声明，实现位于 `src/AI/neural_network/models/class_entries_dataset.cpp`；链接目标为静态库 `mylib_ai_neural_network`。

## 3. API 参考

```cpp
ClassEntries class_entries_from_dataset(const data::Dataset& dataset);
```

| 函数 | 行为 | 失败出口 |
|---|---|---|
| class_entries_from_dataset | DswyDataset 且 meta().categories 非空时取类别表；否则取 dataset.class_names() 纯类名 | 无（只读，不抛异常） |

## 4. 行为详解

| 数据集 | 条目来源 | kpt_shape | 槽位/保护 |
|---|---|---|---|
| `DswyDataset` 且 `meta().categories` 非空 | `meta().categories`（顺序即稠密 class id，index 即 class id） | `meta().kpt_shape` 仅当为合法 [K,3]（K>=1、第二项 3）时写入；否则留空 | `protected_flag` 原样；槽位仅在 kpt_shape 合法且类非保护时保留，否则为 -1 |
| 其他（非 DSWY / meta 无类别表） | `dataset.class_names()` 逐行纯类名 | 空 | 无保护、无槽位 |

要点：

1. DSWY 类别表的顺序就是 class id 顺序，本函数不按名称排序、不重编号。
2. 保护类不携带关键点槽位（即使数据集元数据给了槽位也置 -1），与 [class_entries.md](./class_entries.md) 的 protected/slot 互斥一致。
3. kpt_shape 非法时整体不写关键点元数据，槽位一并丢弃，避免写出无法解析的条目文件。
4. 非 DSWY 数据集走旧纯类名语义；序列化自动落旧纯类名格式，旧 det 消费者不受影响。
5. 条目为空时由调用方（训练写出）跳过写文件并告警，本函数不返回错误。

## 5. 完整示例

```cpp
#include "AI/neural_network/models/class_entries.h"
#include "AI/neural_network/models/class_entries_dataset.h"

using namespace AI::neural_network;

void write_class_names(const data::Dataset& dataset, const std::string& dir) {
    const ClassEntries ce = class_entries_from_dataset(dataset);
    if (ce.entries.empty()) return;  // 调用方告警并跳过
    save_class_entries_file(dir + "/class_name.txt", ce);
}
```

预期输出（辣椒苗 DSWY 数据集，5 类、kpt_shape=[3,3]）：

```
#mylib-class-entries v1
#kpt_shape=3,3
辣椒苗	protected
细长叶杂草	slot=1
针状叶杂草	slot=2
长圆叶
三角页
```

## 6. 测试与验收

tests/ai/neural_network/test_class_entries.cpp 覆盖：

| 用例 | 覆盖 |
|---|---|
| non_dswy_keeps_plain_names | 非 DSWY 数据集取 class_names()，无保护/无槽位/无 kpt_shape，序列化为纯类名 |
| dswy_mapping_and_write_file | 合成 DSWY 数据集：类别名、保护、槽位、kpt_shape 与写出读回 |
| real_chili_dataset_mapping | 真实辣椒苗 DSWY 资产存在时映射与样例逐字一致；资产缺失时该用例跳过、main 返回 77 由 CTest 记 SKIP |

CTest 目标 `test_class_entries`（SKIP_RETURN_CODE 77）。

## 7. 易错点

| 易错点 | 后果 | 规避 |
|---|---|---|
| 用 dataset.class_names() 代替 meta() 取 DSWY 类别 | DSWY class_names() 可能为空，写出被跳过 | 统一走 class_entries_from_dataset |
| 把 kpt_shape 当作模型输出关键点的充分条件 | det 模型也可能带槽位元数据 | 绘制开关以模型实际 kp 输出为准（见 class_entries.md §6.4） |
| 保护类保留槽位 | 写出 protected 与 slot 冲突（序列化报错） | 依赖本函数的置 -1 规则 |
| 直接按数据集类别表顺序重编号槽位 | 与 DSWY slot 语义错配 | 槽位原样取 meta().keypoint_slot |
