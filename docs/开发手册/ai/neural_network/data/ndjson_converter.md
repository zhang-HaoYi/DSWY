# ndjson_converter

> **模块文件**：`include/AI/neural_network/data/ndjson_converter.h` + `src/AI/neural_network/data/ndjson_converter.cpp`（实现整体内联于头文件，cpp 仅承载编译单元）
> **职责**：把 Ultralytics 风格 NDJSON 数据集转换为标准 COCO instances.json，负责解析、坐标换算、图像下载与本地缓存管理。
> **相关手册**：[detect_dataset.md §4.2](./detect_dataset.md)、[dataset.md](./dataset.md)、[letterbox.md](./letterbox.md)、[dswy_dataset.md](./dswy_dataset.md)、[../registry/dataset_registry.md §5.5](../registry/dataset_registry.md)

## 目录

- [1. 模块定位](#1-模块定位)
- [2. 引入方式与依赖](#2-引入方式与依赖)
- [3. 类型定义](#3-类型定义)
- [4. API 参考](#4-api-参考)
- [5. 行为详解](#5-行为详解)
- [6. 完整示例](#6-完整示例)
- [7. 常见问题](#7-常见问题)

## 1. 模块定位

ndjson_converter 是数据集的资源准备器，位置在 DetectDataset 之前。上游是一份 NDJSON 文件（每行一个 JSON 对象），下游是磁盘上的 COCO 标准目录结构。DetectDataset::create() 拿到的 `instances.json` 路径就来自这里（见 [detect_dataset.md §4.2](./detect_dataset.md)）。

模块从旧分支原样搬迁，只改了命名空间并把路径工具改为内部自实现，目的是新旧分支共享同一份缓存，避免重复下载数据集。路径约定：

```
<exe_dir>/res/datasets/<dataset_name>/
    ├── annotations/instances.json
    └── images/
```

数据集名取 NDJSON 文件名去扩展名（`extract_dataset_name`），所以缓存共享的前提是新旧分支使用同名 NDJSON 文件。

NDJSON 输入两行格式示例：

| 行 | 格式 |
|----|------|
| 首行（元数据） | `{"type":"dataset","task":"detect","name":"xxx","class_names":{"0":"cls0"},"bytes":...}` |
| 后续行（图像） | `{"type":"image","file":"img.jpg","url":"https://...","width":832,"height":1216,"split":"train","annotations":{"boxes":[[class_id, xc, yc, w, h], ...]}}` |

## 2. 引入方式与依赖

```cpp
#include "AI/neural_network/data/ndjson_converter.h"
```

命名空间：`AI::neural_network::data`。

| 依赖 | 用途 |
|------|------|
| `mylib/result.hpp` | `mylib::result<T, ndjson_error>` |
| `parser/json/json_value.h` | 逐行 JSON 解析与 COCO JSON 序列化 |
| `network/api/http_client.hpp` | 图像下载（全限定名 `::network::api::http_client`） |
| `file/path.hpp` | `file::get_executable_path` 定位 exe 目录 |
| `message/print.hpp` | 日志（MES::_inf/_log/_war/_err） |

`ndjson_converter.cpp` 只有一行 `#include`，作用是让转换逻辑（含 http_client、json 依赖）在链接 AI 静态库时被编入并解析符号。所有实现都是静态内联成员。

## 3. 类型定义

### 3.1 ndjson_error

```cpp
enum class ndjson_error {
    success = 0,
    file_not_found,
    parse_failed,
    no_images,
    mkdir_failed,
    coco_build_failed,
    write_failed
};
```

| 取值 | 含义 | error_message() 返回 |
|------|------|---------------------|
| success | 成功（必须为 0） | "成功" |
| file_not_found | NDJSON 文件不存在/打不开/文件名提不出数据集名 | "NDJSON 文件不存在" |
| parse_failed | JSON 解析失败 | "JSON 解析失败" |
| no_images | 未找到图像记录 | "未找到图像记录" |
| mkdir_failed | 数据集目录创建失败 | "数据集目录创建失败" |
| coco_build_failed | COCO JSON 生成失败 | "COCO JSON 生成失败" |
| write_failed | 文件写入失败 | "文件写入失败" |

`error_message(ndjson_error)` 通过 ADL 被 `mylib::result::error_string()` 找到，未匹配分支返回"未知错误"。

### 3.2 ndjson_metadata

| 字段 | 类型 | 来源 |
|------|------|------|
| task | std::string | 元数据行 `task`（detect / segment / pose ...） |
| name | std::string | 元数据行 `name` |
| description | std::string | 元数据行 `description` |
| class_names | std::vector<std::pair<int, std::string>> | `class_names` 对象，键为 0-based class_id，已按 id 升序 |
| total_bytes | int64_t = 0 | 元数据行 `bytes`（可选） |

### 3.3 coco_image_info

| 字段 | 类型 | 含义 |
|------|------|------|
| id | int = 0 | COCO 图像 ID，从 1 递增 |
| file_name | std::string | 图像文件名（如 "img (82).jpg"）；解析期恒取 basename（源 file 带子目录前缀时剥离，见 §5.3） |
| url | std::string | 下载 URL |
| width / height | int = 0 | 像素尺寸 |
| split | std::string | train / val / test，可为空 |

## 4. API 参考

### 4.1 路径工具（全部静态）

```cpp
static std::filesystem::path get_datasets_dir();
static std::filesystem::path get_dataset_dir(const std::string& dataset_name);
static std::filesystem::path get_annotations_dir(const std::string& dataset_name);
static std::filesystem::path get_images_dir(const std::string& dataset_name);
static std::filesystem::path get_coco_annotations_path(const std::string& dataset_name);
static bool has_coco_dataset(const std::string& dataset_name);
static bool ensure_dataset_dirs(const std::string& dataset_name);
static std::string extract_dataset_name(const std::filesystem::path& ndjson_path);
static std::string extract_dataset_name_from_path(const std::filesystem::path& path);
static std::filesystem::path find_instances_in_dir(const std::filesystem::path& dataset_dir);
```

| 成员 | 返回 |
|------|------|
| get_datasets_dir | `<exe_dir>/res/datasets` |
| get_dataset_dir | `<datasets_dir>/<dataset_name>` |
| get_annotations_dir | `<dataset_dir>/annotations` |
| get_images_dir | `<dataset_dir>/images` |
| get_coco_annotations_path | `<annotations>/instances.json` |
| has_coco_dataset | instances.json 是否存在（缓存判据） |
| ensure_dataset_dirs | 建 annotations + images 目录，filesystem_error 时返回 false |
| extract_dataset_name | 文件名去扩展名（"123.ndjson" → "123"） |
| extract_dataset_name_from_path | T5 新增：从任意路径提目录标识——完整目录取目录名、instances.json 取 annotations 的父目录名、其余取文件名去扩展名 |
| find_instances_in_dir | T5 新增：给定数据集根目录，返回其中的 annotations/instances.json（存在才返回，否则空路径）；不锚 exe 目录 |

### 4.2 load_or_convert

```cpp
static mylib::result<std::filesystem::path, ndjson_error> load_or_convert(
    const std::filesystem::path& ndjson_path,
    bool download_images = true
);

// T5 重载：显式指定 dataset_name，用于 config.path 指向目录/instances.json 的场景
static mylib::result<std::filesystem::path, ndjson_error> load_or_convert(
    const std::filesystem::path& path,
    const std::string& dataset_name,
    bool download_images = true
);
```

智能入口：完整目录早退或缓存命中直接返回 `instances.json` 路径；未命中则执行解析、自动分流、建目录、下载图像、生成并写入 COCO JSON。

T5 早退顺序（在 ndjson 存在性硬校验之前）：

| 顺序 | 候选 | 说明 |
|------|------|------|
| 1 | `find_instances_in_dir(path)` | path 指向完整目录时，直接取其中的 annotations/instances.json |
| 2 | path 本身为 instances.json | 直接返回该路径 |
| 3 | exe 侧同名缓存 `<datasets_dir>/<stem>/annotations/instances.json` | 存在即返回，等价于把原缓存命中前移 |

早退命中即返回，去掉"必须放一个空白 ndjson 占位"的隐式依赖。早退未命中时保持旧口径：ndjson 文件必须存在，dataset_name 显式传入优先、否则从文件名提取。

| 失败分支 | ndjson_error | message |
|----------|-------------|---------|
| 早退未命中且文件不存在或路径为空 | file_not_found | "NDJSON 文件不存在: <path>" |
| 文件名提不出数据集名 | file_not_found | "无法从文件名提取数据集名称" |
| 打不开文件（parse_ndjson） | file_not_found | "无法打开 NDJSON 文件: <path>" |
| 解析后 images 为空 | no_images | "NDJSON 中未找到图像记录" |
| 建目录失败 | mkdir_failed | "无法创建数据集目录: <path>" |
| build_coco_json 返回空串 | coco_build_failed | "COCO JSON 生成失败" |
| write_file 失败 | write_failed | "无法写入 COCO 标注文件: <path>" |

成功路径的 INFO 日志报告图像数、标注数、类别数与输出路径。早退命中打 INFO "完整目录 early-return"。

## 5. 行为详解

### 5.1 缓存优先策略

`load_or_convert` 第一步做 T5 早退：path 自身是完整目录或 instances.json 时直接返回其中的标注文件；否则查 exe 侧同名缓存 `has_coco_dataset(dataset_name)`。只要 instances.json 存在，直接返回该路径，不重新解析 NDJSON、不比对新旧内容。这条设计服务于"共享旧分支缓存"的搬迁目标，副作用是更新 NDJSON 后旧缓存仍会被复用，需要手动删除 `<dataset_dir>/annotations/instances.json` 才会重新转换。早退使"加载完整目录"不再要求旁边放一个空白 ndjson 文件占位。

本模块自身不识别 DSWY 文件。同名 dswy 作为 ndjson 缓存的增量判定位于调用方 [../registry/dataset_registry.md](../registry/dataset_registry.md) §5.5：ndjson 工厂在调用本转换器之前，若 instances.json 不存在则检查同 stem 平铺缓存目录内的 DSWY 文件，命中即直读并跳过本转换器的解析与下载；两者共存时仍走本转换器（instances.json 优先）。转换器函数体与本模块的缓存判据零改动。

### 5.2 逐行解析与坏行处理

`parse_ndjson` 逐行读取，处理规则：

| 行内容 | 行为 |
|--------|------|
| 空行或纯空白 | 静默跳过 |
| 首个非空白字符不是 `{` | 警告"非 JSON 对象，已跳过" |
| JSON 解析失败 | 警告"JSON 解析失败，已跳过" |
| type=dataset | 调 parse_metadata 填元数据 |
| type=image | 调 parse_image，成功才推进 next_image_id |
| 其他 type | 警告"type 字段未知" |

坏行只跳过不中断，整份文件读完才返回 success。⚠️ 单行解析失败不会触发 `ndjson_error::parse_failed`，该枚举值目前没有实际返回点，属于预留。

### 5.3 图像行与边界框换算

`parse_image` 要求 file_name 非空且 width/height 为正，否则警告并跳过。image_id 从 1 递增，只分配给有效图像。

`annotations.boxes` 每项为 `[class_id, x_center, y_center, width, height]`（YOLO 归一化 0~1）。不足 5 项的框警告跳过；元素非数字的框静默跳过。换算公式（`convert_bbox`）：

```
x_min = (x_center - width  / 2) * img_width
y_min = (y_center - height / 2) * img_height
w     = width  * img_width
h     = height * img_height
```

输出为 COCO 像素左上角坐标 `[x_min, y_min, w, h]`。坐标不做钳制，越界框会带着超出图像范围的值写入 JSON。

类别 id 做一次偏移：`category_id = class_id + 1`，因为 COCO 约定 category_id 从 1 开始而 YOLO class_id 从 0 开始。下游 [detect_dataset.md §5.3](./detect_dataset.md) 会再做稠密化，把任意稀疏 id 重映射为 0-based 连续 id，训练侧不受这层偏移影响。

file 字段恒取 basename：源 file 带子目录前缀（历史 ndjson 转义遗留，如 `train/img (82).jpg`）时在 parse_image 阶段剥离，转换产物 images[].file_name 恒为纯文件名，与 images/ 平铺落盘对齐（ndjson 缓存同属 DSWY 系列的平铺口径裁定）。已有非空 split 等其余字段语义不变。

### 5.4 自动分流

`auto_split_images` 在解析完成后、写盘前运行：

| 条件 | 行为 |
|------|------|
| 任一图像已有非空 split | 尊重原始划分，不改动 |
| 全部无 split 且 N >= 30 | 固定 seed 42 的 mt19937 打乱索引，7/1/2 划分 train/val/test |
| 全部无 split 且 N < 30 | 不分流（split 保持全空），下游走现有 fallback |

比例换算：`n_val = N/10`（10%）、`n_test = 2N/10`（20%）、`n_train` 取剩余。固定 seed 保证同一 NDJSON 多次转换划分一致。

### 5.5 图像下载

`download_images_to_dir` 用单个 http_client 复用连接池（connect 15000ms、read 60000ms、follow_redirects=true）逐张下载到 `images/<basename(file_name)>`（落盘恒平铺，不在 images/ 下建子目录）：

| 情况 | 行为 | 计数 |
|------|------|------|
| 目标文件已存在 | 跳过下载 | 算成功 |
| url 为空 | 警告跳过 | 不计 |
| 下载成功且 file_size > 0 | 保留 | 算成功 |
| 下载失败 | 警告并删除残留空文件 | 不计 |
| 抛异常 | 警告并删除残留文件 | 不计 |

全部失败只打警告（"训练时将使用占位图像"），不返回错误。`download_images=false` 时整段跳过并打 INFO。

### 5.6 COCO JSON 生成

`build_coco_json` 用 `parser::json::json_value` 拼装并 `serialize()`：

| 节点 | 内容 |
|------|------|
| info | description、task、date_created（本地时间 "YYYY-MM-DD HH:MM:SS"，Windows 用 localtime_s，其余 localtime_r） |
| categories | metadata.class_names 每项输出 `{id: class_id+1, name}`；表为空且有图像时回填默认类别 `{id:1, name:"object"}` |
| images | id、file_name（parse 侧已保证 basename 平铺口径）、width、height，split 非空才写 |
| annotations | id 从 1 递增、image_id、category_id、bbox [x_min,y_min,w,h]、area=w*h、iscrowd=0 |

生成空串视为失败（coco_build_failed）。`write_file` 会先建父目录，二进制截断写入，异常时返回 false。

## 6. 完整示例

示例未在本环境编译，属源码推导。

### 6.1 转换并交给 DetectDataset

```cpp
#include "AI/neural_network/data/ndjson_converter.h"
#include "AI/neural_network/data/detect_dataset.h"

#include <cstdio>
#include <filesystem>

void prepare(const std::filesystem::path& ndjson_path) {
    using AI::neural_network::data::ndjson_converter;
    using AI::neural_network::data::DetectDataset;

    auto coco = ndjson_converter::load_or_convert(ndjson_path, true);
    if (!coco.ok()) {
        std::printf("转换失败(%d): %s\n",
                    static_cast<int>(coco.error()),
                    coco.error_string().c_str());
        return;
    }
    // coco.value() 即 <dataset_dir>/annotations/instances.json
    auto ds = DetectDataset::create(ndjson_path, 640, 32, true);
    (void)ds;
}
```

### 6.2 只查路径与缓存状态

```cpp
#include "AI/neural_network/data/ndjson_converter.h"

using AI::neural_network::data::ndjson_converter;

bool cache_ready(const std::filesystem::path& ndjson_path) {
    std::string name = ndjson_converter::extract_dataset_name(ndjson_path);
    if (name.empty()) return false;
    auto images_dir = ndjson_converter::get_images_dir(name);  // <dataset>/images
    (void)images_dir;
    return ndjson_converter::has_coco_dataset(name);           // instances.json 是否存在
}
```

## 7. 常见问题

**Q：缓存命中时会不会自动重新转换？**
A：不会。instances.json 存在就直接返回，这是刻意设计（共享旧分支缓存、避免重下 70MB 数据）。改了 NDJSON 后要手动删掉 `<dataset_dir>/annotations/instances.json` 才会重新生成。

**Q：完整目录旁边没有 ndjson 文件还能加载吗？**
A：能。T5 早退在 ndjson 存在性校验之前，path 指向完整目录或 instances.json 时直接返回标注文件路径，不再要求空白 ndjson 占位。同名缓存命中语义前移，转换/下载链路（早退未命中时）保持不变。

**Q：旧缓存里 file_name 带 train/ 前缀的 instances.json 需要迁移吗？**
A：不需要。旧缓存按原样保留，读端 [detect_dataset.md §5.4](./detect_dataset.md) 的 basename 回退会在原样路径不存在时按文件名兜底命中平铺图片；本转换器只保证新产出的 file_name 恒为 basename（平铺口径）。

**Q：同名 dswy 文件会被本转换器当缓存吗？**
A：不会。本模块只认 instances.json。同名 dswy 的缓存推导在调用方 dataset_registry 的 ndjson 工厂增量分支中完成（见 [../registry/dataset_registry.md](../registry/dataset_registry.md) §5.5），命中后直接走 DswyDataset 直读，不会进入本转换器。

**Q：图像下载失败会中断转换吗？**
A：不会。单张失败只删残留文件并继续，全部失败也只警告。下游 get() 时找不到图像会用确定性占位噪声顶上（[detect_dataset.md §5.4](./detect_dataset.md)），训练流程不断。

**Q：为什么 category_id 要加 1？**
A：COCO 格式约定 category_id 从 1 开始，而 NDJSON 里的 class_id 是 0-based。写盘时统一加 1，读取侧再做稠密化，语义闭环。

**Q：没有 split 字段的数据集怎么划分？**
A：图上 30 张时按固定 seed 42 打乱后 7/1/2 分成 train/val/test；不足 30 张保持全空，由下游 fallback 处理。只要有一张图带了 split，就完全尊重原始划分。

**Q：坏行、缺字段的行会报错吗？**
A：不报错，逐行警告后跳过。文件里只要最终留下至少一条有效图像记录就继续转换，一条都没有才返回 no_images。

**Q：`.cpp` 文件为什么只有一行 include？**
A：转换逻辑全部静态内联在头文件里，cpp 只作为编译单元保证 http_client、json 等依赖符号被编进 AI 静态库。
