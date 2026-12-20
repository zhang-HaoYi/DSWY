# detect_dataset

> **模块文件**：`include/AI/neural_network/data/detect_dataset.h` + `src/AI/neural_network/data/detect_dataset.cpp`
> **职责**：基于 COCO annotations 的流式检测数据集，构造时只解析元数据，get() 时按需加载图像并做 letterbox 预处理，用 LRU 缓存控制内存峰值。
> **相关手册**：[dataset.md](./dataset.md)、[letterbox.md](./letterbox.md)、[ndjson_converter.md](./ndjson_converter.md)、[dswy_dataset.md](./dswy_dataset.md)、[batch_visualizer.md](./batch_visualizer.md)

## 目录

- [1. 模块定位](#1-模块定位)
- [2. 引入方式与依赖](#2-引入方式与依赖)
- [3. 类型定义](#3-类型定义)
- [4. API 参考](#4-api-参考)
- [5. 行为详解](#5-行为详解)
- [6. 完整示例](#6-完整示例)
- [7. 常见问题](#7-常见问题)

## 1. 模块定位

DetectDataset 是 `Dataset` 基类（见 [dataset.md §3](./dataset.md)）的检测任务实现，承接 COCO 格式的图像检测数据。它的设计目标是把磁盘 I/O 推迟到 get() 阶段：构造时只读 annotations JSON 建立图像索引，图像本体按需加载并缓存，内存峰值与 cache_size 成正比而不是与数据集成正比。

模块在整条训练链路中的位置：

| 上游 | 本模块 | 下游 |
|------|--------|------|
| COCO annotations JSON、图像目录、ndjson_converter | 元数据解析、类别稠密化、按需加载、letterbox、LRU | DataLoader / trainer / dag_trainer / batch_visualizer |

几个贯穿全模块的口径：

- 边界框统一为画布系归一化 ltrb（l/t/r/b，取值 0~1），画布指 letterbox 之后的正方形输入。GT 框与网络输入同坐标系，无需训练侧再做映射。
- letterbox 数值语义与 [letterbox.md §5.2](./letterbox.md) 的 `letterbox_bgr_to_nchw` 逐位一致（等比缩放、灰底 114/255、BGR 转 RGB、NCHW float）。
- 原始 `category_id` 可能稀疏（COCO 常见 1..80 且不连续），模块在加载时做稠密化重映射，保证 `class_id < num_classes`，避免 loss 端类别通道索引越界。
- 全程使用 `mylib::result`，不抛异常；图像缺失不中断流程，退化为确定性占位噪声。

## 2. 引入方式与依赖

```cpp
#include "AI/neural_network/data/detect_dataset.h"
```

命名空间：`AI::neural_network::data`。

| 依赖 | 用途 |
|------|------|
| `mylib/result.hpp` | `mylib::result<T>`、`mylib::error_code` |
| `AI/neural_network/data/dataset.h` | `Dataset`、`Sample` 基类接口 |
| `AI/neural_network/data/ndjson_converter.h` | create() 的 NDJSON 转换、数据集名提取、图像目录定位 |
| `AI/neural_network/core/aligned_allocator.h` | `core::aligned_vector<float>` 像素缓冲 |
| `parser::json` | 项目自研 JSON 解析器，解析 COCO annotations |
| OpenCV（`USE_OPENCV` 宏门控） | `cv::imread` 读图；`cv::VideoCapture` 解码视频帧；未启用时 get() 全部返回占位噪声 |

## 3. 类型定义

### 3.1 DetectDataset::Box

```cpp
struct Box {
    int class_id = -1;
    float l = 0.0f;   // 左
    float t = 0.0f;   // 上
    float r = 0.0f;   // 右
    float b = 0.0f;   // 下
};
```

| 字段 | 类型 | 含义 |
|------|------|------|
| class_id | int | 稠密化后的类别 id（0..num_classes-1）；无效标注保留 -1 |
| l / t / r / b | float | 画布系归一化左边、上边、右边、下边，取值 0~1 |

⚠️ 源码中 `load_annotations_` 与 `load_coco` 的局部注释写作"归一化中心框"，与实际实现不符。实现走 `coco_bbox_to_canvas_ltrb`，产出的是 ltrb，与本结构体定义一致。以代码为准。

### 3.2 内部类型（了解即可）

| 类型 | 说明 |
|------|------|
| ImageEntry（私有） | file_name、width、height、split、boxes 列表，以及 video_id、frame_index、frame_count、has_video_id、has_frame_index（帧条目定位用），构造期解析的最小元数据 |
| cache_list_t | `std::list<std::pair<size_t, core::aligned_vector<float>>>`，LRU 链表 |
| cache_map_t | `std::unordered_map<size_t, cache_list_t::iterator>`，索引到链表节点 |

## 4. API 参考

### 4.1 构造函数

```cpp
DetectDataset(const std::filesystem::path& coco_path,
              const std::filesystem::path& images_dir,
              size_t img_size = 640,
              size_t cache_size = 32);
```

| 参数 | 含义 |
|------|------|
| coco_path | instances.json 路径 |
| images_dir | 图像文件目录 |
| img_size | letterbox 目标尺寸（正方形边长，如 640） |
| cache_size | LRU 缓存容量（最大缓存图像数） |

解析失败时构造函数不报错，把 `images_` 清空，表现为 `size() == 0`。需要错误信息请改用 `create()` 或 `load_coco()`。

### 4.2 create

```cpp
static mylib::result<DetectDataset> create(
    const std::filesystem::path& ndjson_path,
    size_t img_size = 640,
    size_t cache_size = 32,
    bool download_images = true);
```

从 NDJSON 数据集路径构造。内部链路：`ndjson_converter::load_or_convert` 取得 COCO JSON 路径，`extract_dataset_name` 与 `get_images_dir` 定位图像目录，再走私有构造。

| 失败分支 | error_code | message |
|----------|-----------|---------|
| load_or_convert 失败 | io_error | `DetectDataset::create: <转换层错误串>` |
| 构造后 size()==0 | parse_error | `DetectDataset::create: COCO annotations 解析为空/失败` |

### 4.3 get

```cpp
mylib::result<Sample> get(size_t index) const override;
```

| 场景 | 行为 |
|------|------|
| index >= size() | failure(out_of_range, "DetectDataset: 索引越界") |
| 缓存命中 | 命中节点移到链表头部，用缓存像素构建 Sample |
| 缓存未命中 | load_and_letterbox 加载，插入缓存（满则淘汰最久未用），构建 Sample |

返回的 Sample：`input` 为 `Tensor({3, img_size, img_size})`（NCHW float 0~1 RGB），`target` 为 `Tensor({num_boxes, 5})`，每行 `[class_id, l, t, r, b]`，无框时形状为 `{0, 5}`。

### 4.4 其他成员

```cpp
size_t size() const override;
std::vector<size_t> indices_by_split(const std::string& split) const override;
void clear_cache() const;
size_t cached_count() const { return cache_list_.size(); }
static std::map<std::string, size_t> count_splits(
    const std::filesystem::path& coco_path);
static mylib::result<DetectDataset> load_coco(
    const std::filesystem::path& coco_path,
    const std::filesystem::path& images_dir,
    const std::string& split_filter = "",
    size_t img_size = 640,
    size_t cache_size = 32);
std::map<std::string, size_t> split_counts() const;
int num_classes() const { return num_classes_; }
const std::vector<std::string>& class_names() const override;
const std::filesystem::path& images_dir() const { return images_dir_; }
bool supports_visualization() const override { return true; }
```

| 成员 | 说明 |
|------|------|
| size() | 已解析图像条目数（不含被跳过的无效条目） |
| indices_by_split | 线性扫描返回 split 完全匹配的索引列表，无匹配返回空表 |
| clear_cache / cached_count | 清空 LRU / 查看当前缓存图像数（const 方法，缓存成员为 mutable） |
| count_splits | 静态统计 JSON 中各 split 的图像数；文件缺失、打不开或 JSON 非对象时返回空 map，不报错 |
| load_coco | 静态加载，支持 split_filter 过滤（空串不过滤），详见 §5.5 |
| split_counts | 当前实例内已加载图像的 split 分布 |
| num_classes | 稠密化后的类别数（unique 数量） |
| class_names | 稠密 id 升序的类别名；categories 缺失时为空向量 |
| images_dir | 实际生效的图像目录（只读访问器） |
| supports_visualization | 恒 true，供可视化链路探测 |

## 5. 行为详解

### 5.1 错误码对照

| 出口 | error_code | message / 条件 |
|------|-----------|----------------|
| get() | out_of_range | "DetectDataset: 索引越界"，index >= size() |
| create() | io_error | "DetectDataset::create: " + load_or_convert 的错误串 |
| create() | parse_error | "DetectDataset::create: COCO annotations 解析为空/失败" |
| load_coco() | io_error | "COCO 文件不存在: <path>" / "无法打开 COCO 文件: <path>" |
| load_coco() | parse_error | "COCO JSON 解析失败" / "COCO 缺少 images 数组" / "过滤后无图像（split_filter=\"...\"）" |
| 构造函数 | 无 | 解析失败静默清空，size()==0 |
| count_splits | 无 | 任何异常路径返回空 map |
| load_annotations_（私有） | io_error / parse_error | 与 load_coco 同类 message，仅构造函数消费 |

### 5.2 坐标映射：COCO 像素框到画布系 ltrb

保护成员 `coco_bbox_to_canvas_ltrb(x, y, bw, bh, img_width, img_height, img_size)` 施加与 letterbox 完全相同的正映射（由匿名命名空间提升为保护静态成员，供 [dswy_dataset.md](./dswy_dataset.md) 复用；函数体与行为未变）：

```
scale  = img_size / max(img_width, img_height)
new_w  = img_width  * scale,   pad_x = (img_size - new_w) * 0.5
new_h  = img_height * scale,   pad_y = (img_size - new_h) * 0.5
l = (x * scale + pad_x) / img_size
t = (y * scale + pad_y) / img_size
r = ((x + bw) * scale + pad_x) / img_size
b = ((y + bh) * scale + pad_y) / img_size
```

| 规则 | 行为 |
|------|------|
| img_width/img_height/img_size 任一非正 | 退化为 `l=x, t=y, r=x+bw, b=y+bh`，不做归一化 |
| 标注框 w<=0 或 h<=0 | 该标注跳过，不进入 boxes |
| category_id 缺失 | class_id 记 -1，保留框但不参与类别监督 |

映射与 [letterbox.md §5.2](./letterbox.md) 的像素变换同源，GT 框与 letterbox 后的图像像素严格对齐。这也是训练侧、可视化侧（[batch_visualizer.md §5](./batch_visualizer.md)）统一按 ltrb 解释坐标的原因。

### 5.3 类别 id 稠密化与类别名

`densify_class_ids()` 收集全部 `class_id >= 0` 的原始值，按升序重映射为 0..N-1，并记录 `dense_orig_ids_[dense] = 原始 id`。动机写在源码注释里：loss 端直接拿 class_id 当类别通道下标，稀疏 id 会越界读堆内存，且正样本永远得不到正类监督，表现为置信度阴跌至全灭（top_boost 日志已实证）。

`fill_class_names()` 在稠密化之后运行：稠密 id i 经 dense_orig_ids_ 还原原始 category_id，再到 categories 数组取 name。categories 不是数组、或没有任何合法 id/name 对时保持空向量，调用方回退显示 cls 数值。

| 情况 | 结果 |
|------|------|
| category_id 稀疏（如 3、17、90） | 重映射为 0、1、2，num_classes=3 |
| class_id 缺失（-1） | 不参与稠密化，保持 -1 |
| categories 缺失 | class_names() 为空向量 |
| 某稠密 id 在 categories 找不到名字 | 对应槽位为空字符串 |

### 5.4 图像加载、letterbox 与占位噪声

帧条目的真实帧解码（has_video_id 与 has_frame_index 均为 true）：

- 以 video_id 在 videos[] 的 id 到 file_name 映射中定位视频文件（images_dir 下），不依赖帧条目的 file_name。
- `cv::VideoCapture::open` 打开视频，`set(CAP_PROP_POS_FRAMES, frame_index)` 定位后 `read` 取真实 BGR 帧，走 letterbox_bgr_to_nchw 产出 [N,5] 语义的 float。
- 同一 video_id 复用已打开的 VideoCapture（成员级缓存，按 video_id 索引），避免同视频多帧重复 open；切换视频时重开，缓存随数据集生命周期自动释放。
- frame_count 大于 0 时校验 frame_index 越界，越界、视频缺失或解码失败均打明确警告并落回确定性占位噪声，不中断训练。

普通图片条目 `load_and_letterbox(index)` 的判定顺序：

1. file_name 为空 → 占位噪声；
2. 原样路径 `images_dir/file_name` 存在 → 按原样加载（合法嵌套布局不回归）；
3. 原样不存在且 file_name 带子目录分隔符时回退 basename `images_dir/<basename>`，命中则按 basename 加载（历史 ndjson 转义遗留 train/ 前缀与磁盘平铺的对齐口径；回退命中不打 INFO 日志——该日志已注释，避免刷屏）；
4. 两级都未命中，或 `USE_OPENCV` 未定义（打警告）→ 占位噪声；
5. `cv::imread` 失败（空 Mat）→ 占位噪声；
6. `letterbox_bgr_to_nchw` 失败 → 打警告后占位噪声（imread 成功时宽高必为正，理论不可达）；
7. 成功 → NCHW float 0~1 RGB。

占位噪声 `generate_placeholder(index)` 是确定性图案：`((index*31 + c*17 + th*7 + tw*3) % 256) / 255`，同一 index 每次生成完全相同，保证训练可复现且流程不因缺图中断。每次生成会打警告日志 `使用占位图像（样本 i/N，源图像缺失）`。

### 5.5 load_coco 与 split 过滤

`load_coco` 是不依赖实例的静态入口，两遍解析：

1. 第一遍遍历 images 数组：先取 split 字段，split_filter 非空且不匹配则跳过；再校验 file_name 非空、width/height 为正，否则跳过；建立 id→index 映射。
2. 第二遍遍历 annotations：image_id 不在映射表则跳过，bbox 不足 4 项或 w/h 非正则跳过，否则转画布系 ltrb 并挂到对应图像。

过滤后图像为空返回 parse_error。成功时用私有构造直接建实例（避免重复解析 JSON），补填 class_names，并打 INFO 日志报告 train/val/test 分布。

`count_splits` 统计口径与之不同：不做过滤、不校验条目有效性，按每个 images 元素的 split 字符串（缺失记为空串）直接计数。

### 5.6 LRU 缓存

缓存由 `std::list` + `unordered_map` 实现，成员 mutable，get() 是 const 方法也能写缓存。命中时 `splice` 把节点移到链表头部；未命中加载后插到头部，容量满（`cache_list_.size() >= cache_size_`）时删除链表尾部（最久未使用）并同步清 map。

| 规则 | 行为 |
|------|------|
| 同一 index 反复 get | 只读一次磁盘 |
| 顺序扫描大数据集 | 命中率低，等价于流式读取 |
| clear_cache() | 下次 get 重新加载 |

⚠️ cache_size 传 0 时按代码路径会在空链表上调用 `back()`，属于未定义行为。请传 ≥1 的容量。

## 6. 完整示例

示例未在本环境编译，属源码推导。

### 6.1 从 NDJSON 创建并遍历

```cpp
#include "AI/neural_network/data/detect_dataset.h"

#include <cstdio>
#include <filesystem>

using AI::neural_network::data::DetectDataset;

void iterate_dataset(const std::filesystem::path& ndjson_path) {
    auto ds_res = DetectDataset::create(ndjson_path, 640, 32, true);
    if (!ds_res.ok()) {
        std::printf("create 失败: %s\n", ds_res.error_string().c_str());
        return;
    }
    DetectDataset& ds = ds_res.value();
    std::printf("图像数=%zu 类别数=%d\n", ds.size(), ds.num_classes());

    for (size_t idx : ds.indices_by_split("train")) {
        auto s = ds.get(idx);
        if (!s.ok()) continue;
        // s.value().input 形状 {3, 640, 640}；target 形状 {num_boxes, 5}
        // target 每行 [class_id, l, t, r, b]，画布系归一化
    }
}
```

### 6.2 直接加载 COCO JSON 并统计划分

```cpp
#include "AI/neural_network/data/detect_dataset.h"

using AI::neural_network::data::DetectDataset;

void load_split(const std::filesystem::path& coco,
                const std::filesystem::path& images_dir) {
    // 统计划分分布（失败返回空 map）
    auto counts = DetectDataset::count_splits(coco);

    // 只要 val 集
    auto ds_res = DetectDataset::load_coco(coco, images_dir, "val", 640, 16);
    if (!ds_res.ok()) return;
    DetectDataset& ds = ds_res.value();
    ds.clear_cache();  // 需要时手动释放已缓存像素
}
```

## 7. 常见问题

**Q：为什么不把全部图像一次性读进内存？**
A：检测数据集的图像体积远大于标注元数据。构造期只解析 JSON 建索引，像素按需加载并受 cache_size 约束，内存峰值可控。代价是随机访问时命中率低，训练侧按顺序索引访问更划算。

**Q：图像文件缺失或损坏会中断训练吗？**
A：不会。加载失败会退化为按 index 生成的确定性占位噪声并打警告日志，Sample 形状不变，训练流程继续。占位样本不含真实信息，长期大量出现说明图像目录配置有问题。

**Q：Box 到底是什么坐标口径？**
A：画布系归一化 ltrb。l/t/r/b 是 letterbox 后正方形画布上四条边的距离，取值 0~1。它和网络输入像素严格对齐，还原原图坐标时按 [letterbox.md §4.3](./letterbox.md) 的逆映射处理。源码里"归一化中心框"的注释是陈旧表述，以结构体定义和实现为准。

**Q：COCO 的 category_id 是稀疏的会出问题吗？**
A：不会，模块自动稠密化。原始 id 按升序映射成 0..N-1，`num_classes()` 返回 unique 数量，loss 端的类别通道下标始终安全。需要还原原始 id 时用类别名或 dense_orig_ids_ 的映射关系。

**Q：class_names() 返回空是怎么回事？**
A：annotations JSON 里缺 categories 数组或其中没有合法的 id/name 对。此时类别语义退化为数值 id，可视化侧回退显示 cls 数字。

**Q：构造函数报错了怎么查？**
A：查不了，构造函数把解析失败吞成 `size() == 0`。生产代码优先用 `create()` 或 `load_coco()`，两者都返回带 message 的 result。
