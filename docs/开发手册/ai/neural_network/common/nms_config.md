# nms_config

> 模块文件：声明 `include/AI/neural_network/common/nms_config.h`（header-only，纯数据结构，无对应 `.cpp`）
> 职责：训练与推理共用的 NMS（非极大值抑制）配置结构 `NMSConfig`。
> 交叉链接：[README.md](../README.md) ｜ 相邻模块：[../inference/post_processor.md](../inference/post_processor.md)、[../operators/detect_head_operator.md](../operators/detect_head_operator.md)

- [1. 模块定位](#1-模块定位)
- [2. 引入方式与依赖](#2-引入方式与依赖)
- [3. 类型定义](#3-类型定义)
- [4. 行为详解](#4-行为详解)
- [5. 完整示例](#5-完整示例)
- [6. 常见问题](#6-常见问题)

## 1. 模块定位

`NMSConfig` 原先在 training 与 inference 两个命名空间各有一份定义，本模块把它们收敛成单一定义，消除重复。

| 与相邻模块的关系 | 说明 |
|---|---|
| [../inference/post_processor.md](../inference/post_processor.md) | `detect_dfl_nms` 解码路径消费阈值与最大检测数 |
| [../operators/detect_head_operator.md](../operators/detect_head_operator.md) | 检测头 decode 后的 NMS 参数来源 |
| [../loss/yolov8_loss.md](../loss/yolov8_loss.md) | 训练侧评估也用同一配置 |

设计要点：

1. 定义在 `AI::neural_network` 命名空间，training 与 inference 侧通过 `using` 引入保持接口兼容（头文件注释约定）。
2. 三个字段都有默认值，默认即常用推理阈值。

## 2. 引入方式与依赖

```cpp
#include "AI/neural_network/common/nms_config.h"
```

| 依赖项 | 类型 | 用途 |
|---|---|---|
| 无 |  | 头文件不引入任何标准库 |
| `mylib_ai_neural_network` | 链接目标 | `src/AI/neural_network/CMakeLists.txt` 中的静态库目标 |

## 3. 类型定义

### 3.1 `struct NMSConfig`

命名空间 `AI::neural_network`。

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `conf_threshold` | `float` | `0.25f` | 置信度阈值 |
| `iou_threshold` | `float` | `0.45f` | IoU 阈值 |
| `max_detections` | `int` | `300` | 最大检测数 |

## 4. 行为详解

| 约定 | 说明 |
|---|---|
| 命名空间 | 主定义在 `AI::neural_network`；头注释指明 training / inference 命名空间经 `using` 引入，旧代码写 `training::NMSConfig` 不必改 |
| 校验 | 结构无成员函数，不做取值校验；阈值越界由消费方解释 |
| 初始化 | 聚合初始化或逐字段赋值均可（无构造函数） |

> ⚠️ 默认 `conf_threshold=0.25`、`iou_threshold=0.45` 只是初值，结构本身不校验范围。把 `iou_threshold` 设成大于 1 等极端取值时行为由 NMS 实现决定。

## 5. 完整示例

```cpp
#include <iostream>
#include "AI/neural_network/common/nms_config.h"

int main() {
    // ① 默认构造
    AI::neural_network::NMSConfig nms;

    // ② 改阈值
    nms.conf_threshold = 0.5f;
    nms.max_detections = 100;

    // ③ 打印
    std::cout << nms.conf_threshold << " " << nms.iou_threshold
              << " " << nms.max_detections << "\n";
    return 0;
}
```

预期输出：

```text
0.5 0.45 100
```

> 示例未在本环境编译，属源码推导。

## 6. 常见问题

**`training::NMSConfig` 还能用吗？**
能。按头文件注释，training 与 inference 命名空间通过 `using` 引入同一类型，两种写法指向同一个 `NMSConfig`。

**`max_detections` 是先截断还是先排序？**
本结构只提供配置，截断与排序时机在 [../inference/post_processor.md](../inference/post_processor.md) 的解码实现。
