# dswy_dataset

> 模块文件：include/AI/neural_network/data/dswy_dataset.h + src/AI/neural_network/data/dswy_dataset.cpp
> 职责：DSWY_data_json 协议的直读数据集，继承 DetectDataset 复用其 [N,5] 目标输出与 letterbox、图像加载、LRU 缓存，额外消费所属关键点与通识关键点（含视频帧条目）。
> 相关手册：[detect_dataset.md](./detect_dataset.md)、[dataset.md](./dataset.md)、[../registry/dataset_registry.md](../registry/dataset_registry.md) §5.5、[../../../parser/dswy/README.md](../../../parser/dswy/README.md)

## 目录

- [1. 模块定位](#1-模块定位)
- [2. 引入方式与依赖](#2-引入方式与依赖)
- [3. 类型定义](#3-类型定义)
- [4. API 参考](#4-api-参考)
- [5. 行为详解](#5-行为详解)
- [6. 完整示例](#6-完整示例)
- [7. 常见问题](#7-常见问题)

## 1. 模块定位

DswyDataset 是 DetectDataset 的派生类，承接 DSWY_data_json 协议文件的读入。它不重复实现 [N,5] 目标生成与图像加载：先把 DSWY 的 images/annotations 转成 DetectDataset 的 ImageEntry 与 Box，再调用保护构造函数完成类别稠密化与缓存初始化。关键点作为本模块新增数据独立保存。

模块在训练链路中的位置：

| 上游 | 本模块 | 下游 |
|---|---|---|
| DSWY JSON 文件（由 Registry 的 dswy 工厂或 ndjson 同名缓存命中触发） | 读入 images/annotations/所属关键点/通识关键点，产出 [N,5] 与关键点表 | DataLoader / trainer，关键点供需要姿态监督的消费方 |

贯穿本模块的口径：

- [N,5] 与 detect_dataset 完全一致：每行 class_id（稠密化后 0-based）加画布系归一化 ltrb（0~1），复用 DetectDataset::coco_bbox_to_canvas_ltrb，保证 bbox 映射不与训练/推理路径分叉。
- v 口径按协议 §9.3：DSWY 文件按统一口径 0=不存在、1=遮挡、2=准确，v=2 逐值透传不降级；legacy 文件（无 info.protocol）走 dswy_codec 的 legacy 分支，v 不翻转，且不被当作 DSWY 缓存命中。
- 视频帧条目（images 中带 video_id 与 frame_index）作为普通 ImageEntry 参与 [N,5] 与关键点挂载；无视频解码器时不影响其它样本（帧图像走占位噪声回退）。
- 全程 mylib::result，不抛异常穿透。

## 2. 引入方式与依赖

```cpp
#include "AI/neural_network/data/dswy_dataset.h"
```

命名空间：AI::neural_network::data。

| 依赖 | 用途 |
|---|---|
| mylib/result.hpp | mylib::result<T>、mylib::error_code |
| AI/neural_network/data/detect_dataset.h | 基类、Box、ImageEntry、保护构造与坐标映射 |
| parser/dswy/dswy_codec.h | T1 读写器，load_file 读入并自动识别 legacy/DSWY |
| parser/dswy/dswy_data.h | DSWY 数据结构与 visibility 枚举 |

链接目标：静态库 mylib_ai_neural_network（内部已链接 mylib_parser）。

## 3. 类型定义

### 3.1 dswy_visibility

| 枚举值 | 数值 | 含义 |
|---|---|---|
| absent | 0 | 不存在 |
| occluded | 1 | 遮挡 |
| visible | 2 | 准确 |

与协议 §6.3 的统一口径一致：DSWY 读入时 v=2 直接映射到 visible，不做降级。

### 3.2 DswyKeypoint

| 字段 | 类型 | 说明 |
|---|---|---|
| type_id | int | 关键点类型 id，对应 keypoint_types[].id；所属点无类型登记时为 -1 |
| instance_id | int | 可选实例 id；以 has_instance_id 区分缺省 |
| x / y | float | 图像绝对像素坐标 |
| v | dswy_visibility | 可见性，逐值映射 |
| image_index | int | 挂载图像的内部索引 |
| annotation_index | int | 挂载框的索引，-1 表示未挂框 |
| from_generic | bool | true 表示来自 generic_keypoints 表，false 表示 annotation 的所属点 |

## 4. API 参考

### 4.1 load_file

```cpp
static mylib::result<DswyDataset> load_file(
    const std::filesystem::path& dswy_path,
    const std::filesystem::path& images_dir,
    size_t img_size = 640,
    size_t cache_size = 32);
```

| 参数 | 说明 |
|---|---|
| dswy_path | DSWY JSON 文件路径；经 dswy_codec::load_file 以 auto_detect 读入 |
| images_dir | 图像目录；Registry 的 dswy 工厂在缺省时取 DSWY 文件父目录下的 images 子目录 |
| img_size | letterbox 目标尺寸 |
| cache_size | LRU 缓存容量 |

失败：dswy_codec 读入失败或 images 表为空时返回 parse_error。

### 4.2 keypoints_for_image

```cpp
std::vector<DswyKeypoint> keypoints_for_image(size_t image_index) const;
```

返回指定图像索引的全部关键点（所属点在前、通识点在后）；索引越界返回空向量。

### 4.3 继承接口

DswyDataset 继承 DetectDataset 的全部公共接口：size()、get(index)、indices_by_split(split)、num_classes()、class_names()、images_dir()、supports_visualization()、clear_cache()、cached_count()。其中 get() 产出 [N,5] target，与 ndjson/coco 路径逐位同口径。class_names() 需注意本模块口径（见 §5.1）：DswyDataset::load_file 未调用 fill_class_names，class_names() 返回空向量，调用方按 cls 数值回退显示——与 NDJSON/COCO 两路会填充类别名不同。

## 5. 行为详解

### 5.1 读入与转换流程

1. dswy_codec::load_file 读入，auto_detect 识别 protocol：有 DSWY_data_json 走 DSWY 分支，无 protocol 走 legacy 分支（v 不翻转）。
2. images[] 转成 ImageEntry，建立 COCO image id 到内部索引的映射；带 video_id 的条目标记 has_video_frames。
3. annotations[] 的 bbox 经 coco_bbox_to_canvas_ltrb 转成 Box，所属关键点三元组按 [x,y,v] 顺序收集（v 逐值透传）。
4. generic_keypoints[] 按 image_id 挂载，有 annotation_id 时同时记录 annotation_index；type_id、instance_id 保留。
5. 调用 DetectDataset 保护构造：类别 id 稠密化、num_classes 计算、LRU 初始化，与既有加载链同构。类别名口径例外：源码 load_file 未调用 fill_class_names（src/AI/neural_network/data/dswy_dataset.cpp:150-154 注明 DSWY 的 categories 经 T1 透传在 extra 中不直接可用，class_names 仅作展示），因此 DswyDataset 的 class_names() 为空向量；不要求 C9 类别名，调用方按 cls 数值回退显示。NDJSON/COCO 两路仍按 DetectDataset 既有逻辑填充类别名，行为未变。

### 5.2 v 口径不串

| 读入对象 | 口径 | 行为 |
|---|---|---|
| DSWY 文件（info.protocol 为 DSWY_data_json） | 0/1/2 统一口径 | v=2 映射为 visible，不降级 |
| legacy 文件（无 protocol） | 文件2 式魔改口径 | dswy_codec legacy 分支不翻转 v；本模块逐值映射，仅用于诊断标记 is_legacy()，不参与 DSWY 缓存命中判定 |

V3 分支 parse_coco_pose 的 v=2 降级规则只属于 V3 synthetic/测试链路，与本模块无关。

### 5.3 视频帧

帧条目作为 images[] 的普通成员参与 [N,5] 与关键点挂载，其标注、分割、关键点逻辑与图片条目一致。库内无逐帧解码 API 时，帧图像在 get() 阶段走 DetectDataset 的确定性占位噪声回退，不阻断其它功能。

## 6. 完整示例

示例为源码推导，可直接用于调试。

```cpp
#include "AI/neural_network/data/dswy_dataset.h"

using namespace AI::neural_network::data;

int main() {
    auto res = DswyDataset::load_file("data/annotations/dataset.dswy.json", "data/images", 640, 8);
    if (!res.ok()) return 1;
    DswyDataset ds = std::move(res.value());
    auto sample = ds.get(0);
    if (!sample.ok()) return 2;
    // sample.target 形状为 [N,5]：每行 class_id, l, t, r, b
    auto keypoints = ds.keypoints_for_image(0);
    return keypoints.empty() ? 0 : 0;
}
```

预期：对协议 §10 最小示例，size() 为 2，第一张图 target 形状 [1,5]、class_id 为 0（category 1 稠密化），关键点表含通识点 v=visible。

经注册表使用：

```cpp
AI::neural_network::data::DatasetConfig cfg;
cfg.type = "dswy";
cfg.path = "data/annotations/dataset.dswy.json";
auto ds_res = AI::neural_network::registry::DatasetRegistry::create(cfg);
```

## 7. 常见问题

**Q：DswyDataset 与 DetectDataset 的 [N,5] 会不一致吗？**

不会。DswyDataset 复用 DetectDataset 的 coco_bbox_to_canvas_ltrb 与保护构造，类别稠密化、坐标映射、target 组装走同一套代码。

**Q：同名 dswy 缓存命中时下载/转换会发生吗？**

不会。命中分支在 ndjson 工厂的缓存判定处直读 DSWY 并返回，不再调用 ndjson_converter::load_or_convert。判定细节见 [../registry/dataset_registry.md](../registry/dataset_registry.md) §5.5。

**Q：legacy 文件会被当成 DSWY 缓存吗？**

不会。同名缓存判定必须校验 info.protocol 等于 DSWY_data_json；legacy 文件没有该字段，直接跳过。

**Q：v=2 会被降级成 1 吗？**

DSWY 分支不会。v=2 逐值映射为 visible；降级仅存在于 V3 parse_coco_pose 的测试/synthetic 口径，与本模块隔离。

**Q：DswyDataset 的 class_names() 为什么是空的？**

load_file 没有调用 fill_class_names（源码 :150-154 如实注明：DSWY 的 categories 经 T1 透传在 extra 中不直接可用，class_names 仅作展示）。因此 DswyDataset 的 class_names() 为空向量，调用方回退显示 cls 数值；类别名不被 C9 要求，不影响 [N,5] 与关键点产出。NDJSON/COCO 两路仍由 DetectDataset 既有逻辑填充类别名，行为未变。
