# dataset_registry

> 模块文件：include/AI/neural_network/registry/dataset_registry.h（声明）+ src/AI/neural_network/registry/dataset_registry.cpp（实现）
> 职责：数据集全局注册表，注册接收 DatasetConfig 的数据集工厂，create 按 type 加 fallback 回退链依次尝试创建，并内置 ndjson、coco 与 dswy 三种静态自注册工厂。
> 交叉链接：[../README.md](../README.md)、[../data/dataset.md](../data/dataset.md)、[../data/detect_dataset.md](../data/detect_dataset.md)、[../data/dswy_dataset.md](../data/dswy_dataset.md)、[../data/ndjson_converter.md](../data/ndjson_converter.md)、[../core/config.md](../core/config.md)

## 目录

- [1. 模块定位](#1-模块定位)
- [2. 引入方式与依赖](#2-引入方式与依赖)
- [3. 类型定义](#3-类型定义)
- [4. API 参考](#4-api-参考)
- [5. 行为详解](#5-行为详解)
- [6. 完整示例](#6-完整示例)
- [7. 常见问题](#7-常见问题)

## 1. 模块定位

DatasetRegistry 托管数据集工厂映射，是四个注册表里唯一带 fallback 回退链的创建入口，也是唯一保留文件级静态自注册的注册表。

职责边界：

| 能力 | 归属 | 说明 |
|---|---|---|
| 工厂注册、回退链创建 | 本模块 | 类型名到 DatasetFactory 的映射 |
| 内置数据集工厂 | 本模块（静态 DatasetRegistrar） | ndjson / coco / dswy，不走 [builtin_registry.md](./builtin_registry.md) |
| 数据集读取语义 | [../data/dataset.md](../data/dataset.md)、[../data/detect_dataset.md](../data/detect_dataset.md) | 本模块不涉及 |
| ndjson 转换 | [../data/ndjson_converter.md](../data/ndjson_converter.md) | ndjson 工厂的第一步 |
| DSWY 直读 | [../data/dswy_dataset.md](../data/dswy_dataset.md) | dswy 工厂、ndjson 同名缓存命中分支与 instances.json 统一直读分支 |

设计要点：

1. 工厂失败的判定是「返回 nullptr 或 `size() == 0`」，两者都触发回退链的下一个类型。
2. 回退链顺序为 `config.type` 在前、`config.fallback` 依次在后，只对主类型去重。
3. ndjson、coco 与 dswy 三个内置工厂在程序启动时由文件级静态 `DatasetRegistrar` 注册，早于任何调用。
4. 工厂内部捕获 `std::exception` 转为 nullptr（返回失败），不把异常抛给调用方。
5. ndjson 工厂在缓存判定处有增量分支：instances.json 不存在时查同名平铺的 DSWY 文件，命中则直读并跳过转换与下载；该分支不改既有 has_coco_dataset 命中路径（R11）。
6. T5：instances.json 一律按 DswyDataset 语义直读（DswyDataset 是 DetectDataset 超集，向下兼容普通 COCO 框，保留关键点/v 口径/视频帧）；images_dir 从 dataset path 推导，不再只锚 exe 目录；ndjson 工厂在完整目录无 ndjson 文件时也可经转换器早退加载。

## 2. 引入方式与依赖

```cpp
#include "AI/neural_network/registry/dataset_registry.h"
```

头文件内部引入树：

```text
dataset_registry.h
├── #include "mylib/result.hpp"
├── #include "runtime/registry/type_registry.hpp"
├── #include "AI/neural_network/core/config.h"        → 相关配置类型
├── #include "AI/neural_network/data/dataset.h"       → data::Dataset / data::DatasetConfig
└── #include <string> <memory> <vector> <functional>
```

实现文件追加引入：

```text
dataset_registry.cpp
├── #include "AI/neural_network/data/detect_dataset.h"
├── #include "AI/neural_network/data/dswy_dataset.h"  → DSWY 直读工厂
├── #include "AI/neural_network/data/ndjson_converter.h"
├── #include "parser/dswy/dswy_codec.h"   → 同名缓存协议校验
├── #include "message/print.hpp"          → print / MES 日志
├── #include <filesystem>
└── #include <vector>
```

链接目标：静态库 `mylib_ai_neural_network`。

## 3. 类型定义

| 类型 | 定义位置 | 说明 |
|---|---|---|
| DatasetFactory | 本模块头文件 | `std::function<std::shared_ptr<data::Dataset>(const data::DatasetConfig&)>` |
| DatasetRegistry | 本模块 | 静态注册表类 |

工厂失败约定（头文件注释）：

| 工厂返回 | 判定 |
|---|---|
| nullptr | 创建失败，触发 fallback |
| `size() == 0` 的数据集 | 创建失败，触发 fallback |
| 非空且 `size() > 0` | 创建成功 |

DatasetConfig 消费的字段：

| 字段 | 使用方 | 说明 |
|---|---|---|
| type | create | 主类型名，可为空（此时全靠 fallback） |
| fallback | create | 回退类型名列表 |
| path | ndjson / coco / dswy 工厂 | 数据集路径（ndjson 源文件、COCO JSON 或 DSWY JSON） |
| images_dir | ndjson / coco / dswy 工厂 | 图片目录；ndjson 与 dswy 为空时自动推导 |
| download_images | ndjson 工厂 | 是否下载图片 |
| img_size | 三个工厂 | 传给 DetectDataset |
| cache_size | 三个工厂 | 传给 DetectDataset |

内置工厂行为：

| 类型名 | 流程 | images_dir 缺省 |
|---|---|---|
| ndjson | 缓存判定处增量查同名 DSWY，未命中则 `ndjson_converter::load_or_convert(path, dataset_name, download_images)` 得 COCO JSON 路径，再按 DswyDataset 语义直读 | T5 统一由 `resolve_images_dir` 推导：config.images_dir 优先，否则从 dataset path 结构定位 `<root>/images`，exe 侧同名缓存目录回退 |
| coco | 直接 `DetectDataset(path, images_dir, img_size, cache_size)` | 无推导，原样传入 |
| dswy | 支持完整目录（含 annotations/instances.json）、instances.json 文件、任意 dswy JSON；校验后 `DswyDataset::load_file` 直读，产出 [N,5] 与关键点 | T5 统一由 `resolve_images_dir` 推导，不再只锚 `dswy_path.parent()/images` |

T5 的 `resolve_images_dir` 推导规则（config.images_dir 非空时直接采用）：

| 输入形态 | images_dir |
|---|---|
| 完整目录 `<root>` | `<root>/images`（存在性校验，不存在则回退 exe 侧同名缓存） |
| `<root>/annotations/instances.json` | `<root>/images` |
| `<root>/xxx.dswy.json` | `<root>/images` |
| ndjson 文件 / 其他 | exe 侧 `<datasets_dir>/<stem>/images` 回退 |

## 4. API 参考

### 4.1 get_registry

```cpp
static ::runtime::registry::TypeRegistry& get_registry();
```

返回全局 TypeRegistry 引用（函数局部静态，首次调用构造）。无失败分支。

### 4.2 register_dataset

```cpp
static mylib::result<void> register_dataset(const std::string& type,
                                            DatasetFactory factory);
```

| 参数 | 说明 |
|---|---|
| type | 数据集类型名，如 `"ndjson"` |
| factory | 接收 `DatasetConfig` 返回 `shared_ptr<data::Dataset>` 的工厂 |

成功值：登记完成。失败值（转发 TypeRegistry）：

| 失败点 | 返回 |
|---|---|
| 类型名非法 | `invalid_argument` |
| 同名重复注册 | `already_exists` |

处理流程（与实现一致）：factory 包装为 `shared_ptr<DatasetFactory>` 存入 TypeRegistry（与 [optimizer_registry.md](./optimizer_registry.md) 的两段式一致）。

### 4.3 create

```cpp
static mylib::result<std::shared_ptr<data::Dataset>> create(
    const data::DatasetConfig& config);
```

| 参数 | 说明 |
|---|---|
| config | 含 type、fallback 与工厂所需数据的配置 |

成功值：`shared_ptr<data::Dataset>`，且 `size() > 0`。

失败值：

| 失败点 | 返回 |
|---|---|
| type 为空且 fallback 为空（或全部与 type 重复） | `invalid_argument`（消息注明数据集类型为空） |
| 回退链全部失败 | `not_found`（消息为 `所有类型均失败。` + 最后一次失败原因） |

处理流程（与实现一致）：

1. 组装 `types_to_try`：`config.type` 非空则放首位，随后追加 `config.fallback` 中不等于主类型的项。
2. 列表为空报 `invalid_argument`。
3. 逐类型尝试：TypeRegistry 查不到则记 `数据集类型未注册: "<type>"` 继续；取回 `DatasetFactory` 用 config 调用；返回 nullptr 记 `数据集工厂返回 nullptr` 继续；`size()==0` 记 `数据集为空 (size=0)` 继续。
4. 成功时打 info 日志（含类型名与样本数）并返回。
5. 全部失败时返回 `not_found`，消息拼上最后一次失败原因。

失败原因记录表（`last_error` 的取值）：

| 情形 | last_error 文本 |
|---|---|
| 类型未注册 | `数据集类型未注册: "<type>"` |
| 工厂返回 nullptr | `数据集工厂返回 nullptr: "<type>"` |
| 数据集为空 | `数据集为空 (size=0): "<type>"` |

### 4.4 registered_types

```cpp
static std::vector<std::string> registered_types();
```

返回全部已注册类型名（顺序不保证）。无失败分支。

### 4.5 is_registered

```cpp
static bool is_registered(const std::string& type);
```

返回 true 表示已注册。无失败分支。

## 5. 行为详解

### 5.1 错误码对照

| 错误码 | 触发点 |
|---|---|
| invalid_argument | 类型列表为空 |
| not_found | 回退链全部失败（含未注册、工厂返回空、数据集为空） |
| already_exists | register_dataset 重复注册 |
| （恒 success / bool） | get_registry、registered_types、is_registered 无错误分支 |

### 5.2 回退链语义

| 场景 | 行为 |
|---|---|
| type 成功 | 直接返回，不看 fallback |
| type 失败，fallback[0] 成功 | 返回 fallback[0] 的数据集 |
| type 为空，fallback 非空 | 只尝试 fallback |
| fallback 里有重复项 | 不去重，会重复尝试 |
| 全部失败 | `not_found`，消息含最后一次失败原因 |

### 5.3 内置工厂的失败处理

三个内置工厂捕获 `std::exception` 并打 warning 日志后返回 nullptr：

| 工厂 | 日志前缀 | 典型异常来源 |
|---|---|---|
| ndjson | `DatasetRegistry[ndjson]` | ndjson_converter 失败（打 warning 后返回 nullptr，不进 catch）、DetectDataset 构造异常、同名 DSWY 缓存直读失败 |
| coco | `DatasetRegistry[coco]` | DetectDataset 构造异常 |
| dswy | `DatasetRegistry[dswy]` | 文件不存在、DswyDataset 直读失败 |

> 注意：ndjson 工厂对 `load_or_convert` 的失败先打 warning 再返回 nullptr，create 侧看到的失败原因只有「工厂返回 nullptr」这一层，转换的具体原因要查日志。

### 5.4 注册时机

ndjson / coco / dswy 由文件级静态 `DatasetRegistrar` 在程序启动期注册（静态初始化），不依赖 `ensure_built_in_registered()`。这与 [builtin_registry.md](./builtin_registry.md) 的注释一致：数据集工厂涉及 DetectDataset 与 ndjson_converter 的复杂逻辑，保留在本文件的静态 Registrar。

### 5.5 同名 DSWY 缓存推导（R10 增量分支）

ndjson 工厂在调用 `load_or_convert` 之前插入只读判定，不改动转换器本身：

| 步骤 | 判定 |
|---|---|
| 1 | 取 `extract_dataset_name(path)` 得到 stem（如 `123.ndjson` 得 `123`） |
| 2 | `has_coco_dataset(stem)` 为真（instances.json 存在）→ 跳过增量分支，走原路径（旧行为零改动） |
| 3 | instances.json 不存在 → 依次查候选：`res/datasets/<stem>/annotations/dataset.dswy.json`、`res/datasets/<stem>/<stem>.dswy.json`、`res/datasets/<stem>/annotations/<stem>.dswy.json` |
| 4 | 候选文件经 `dswy_codec::load_file` 读入，必须 `info.has_protocol` 且 `info.protocol == DSWY_data_json` 才认；legacy 文件或解析失败一律跳过 |
| 5 | 命中 → `DswyDataset::load_file` 直读，返回数据集，跳过 NDJSON 转换与图像下载 |
| 6 | 未命中 → 原 `load_or_convert` 路径不变 |

该分支解决「同名 dswy = ndjson 缓存」的平铺布局判定，优先级低于既有 instances.json（两者共存时走 instances.json）。

### 5.6 instances.json 统一 DSWY 语义（T5）

instances.json 一律用 `DswyDataset::load_file` 直读，不再用 DetectDataset：

| 判定 | 处理 |
|---|---|
| info.protocol=DSWY_data_json | 按 DSWY 语义直读，保留关键点、v 口径、视频帧 |
| 无 protocol（ndjson 转出 / legacy COCO） | 仍按 DswyDataset 语义直读，DetectDataset 超集向下兼容普通 COCO 框；auto_detect 走 legacy 分支，v 不翻转 |
| 直读失败 | 打 warning 后返回 nullptr，触发 fallback |

`is_dswy_protocol` 仅做轻量判定用于日志区分，不改变"一律走 DswyDataset"的分流结果。ndjson 工厂在完整目录无 ndjson 文件时，经 `load_or_convert` 的 T5 早退拿到 instances.json 路径后同样走此语义。

### 5.7 v 口径分流（协议 §9.3）

| 路径 | 口径 | 是否降级 |
|---|---|---|
| dswy 工厂与 ndjson 同名缓存命中（DSWY 文件） | 统一 0=不存在、1=遮挡、2=准确 | v=2 不降级 |
| legacy / ndjson 转换的既有路径 | 文件2 式魔改口径（1=准确、2=遮挡） | 既有行为不变 |

两侧互不串：DSWY 读入全程经 T1 `dswy_codec` 的 auto_detect 分支，legacy 文件读入不翻转 v。

## 6. 完整示例

示例未在本环境编译，属源码推导。

### 6.1 带回退链创建

```cpp
#include "AI/neural_network/registry/dataset_registry.h"

using AI::neural_network::registry::DatasetRegistry;
using AI::neural_network::data::DatasetConfig;

int main() {
    DatasetConfig config;
    config.type = "ndjson";                 // ① 主类型
    config.fallback = {"coco"};             // ② ndjson 失败时回退 coco
    config.path = "data/train.ndjson";
    config.images_dir = "data/images";
    config.img_size = 640;
    config.cache_size = 8;

    auto ds = DatasetRegistry::create(config);
    return ds.ok() ? 0 : 1;                 // ③ not_found 表示整条链都失败
}
```

### 6.2 自定义数据集工厂

```cpp
#include "AI/neural_network/registry/dataset_registry.h"

using AI::neural_network::registry::DatasetRegistry;
using AI::neural_network::data::DatasetConfig;

void register_custom() {
    DatasetRegistry::register_dataset(
        "my_dataset",
        [](const DatasetConfig& config) -> std::shared_ptr<AI::neural_network::data::Dataset> {
            // 返回 nullptr 会触发 fallback，返回非空数据集必须 size() > 0
            return nullptr;
        });
}
```

### 6.3 错误处理范式

```cpp
#include "AI/neural_network/registry/dataset_registry.h"
#include "mylib/result.hpp"

std::shared_ptr<AI::neural_network::data::Dataset>
create_or_null(const AI::neural_network::data::DatasetConfig& config) {
    auto ds = AI::neural_network::registry::DatasetRegistry::create(config);
    if (!ds.ok()) {
        switch (ds.error()) {
            case mylib::error_code::invalid_argument:
                // type 与 fallback 都为空
                return nullptr;
            case mylib::error_code::not_found:
                // 消息含最后一次失败原因，ndjson 转换细节看 warning 日志
                return nullptr;
            default:
                return nullptr;
        }
    }
    return ds.value();
}
```

## 7. 常见问题

**Q：工厂返回了数据集但样本数为 0，算成功吗？**

不算。`size() == 0` 与 nullptr 同样触发回退链，只有非空且有样本的数据集才算创建成功。

**Q：`config.type` 为空时 create 会怎样？**

只尝试 `fallback` 列表。type 与 fallback 都为空才报 `invalid_argument`。

**Q：ndjson / dswy 的 images_dir 不填会用哪里？**

T5 起统一由 `resolve_images_dir` 从 dataset path 推导：完整目录或 instances.json 取 `<root>/images`，dswy JSON 取同目录 images，ndjson 文件回退 exe 侧同名缓存目录。显式填写 `images_dir` 则用填写值。推导出的目录不存在时回退 exe 侧缓存，保证旧行为不回归。

**Q：为什么 ndjson 转换失败的原因在错误消息里看不到？**

ndjson 工厂把转换失败转成 nullptr，`create` 只知道「工厂返回 nullptr」，具体原因打在 warning 日志（前缀 `DatasetRegistry[ndjson]`）里。排查要结合日志。

**Q：同名 dswy 与 instances.json 同时存在时走哪条？**

走既有 instances.json 路径。增量分支只在 instances.json 不存在时才查 DSWY 文件，旧缓存命中行为零改动。T5 起这条 instances.json 路径按 DswyDataset 语义直读（见 §5.6）。

**Q：怎样直接读一份 DSWY 文件而不经 NDJSON 转换？**

把 `DatasetConfig.type` 设为 `"dswy"`，`path` 指向 DSWY JSON 文件即可。数据集类型默认仍是 `"ndjson"`（R11 零改动）。
