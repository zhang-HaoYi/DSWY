# dswy_data 模块手册

> 模块文件：include/parser/dswy/dswy_data.h（声明）+ src/parser/dswy/dswy_data.cpp（实现）
> 职责：DSWY_data_json 协议 §5 各表的数据结构、枚举与常量定义。
> 交叉链接：[README.md](README.md)；读写见 [dswy_codec.md](dswy_codec.md)；校验见 [dswy_validator.md](dswy_validator.md)。

## 目录

1. [模块定位](#1-模块定位)
2. [引入方式](#2-引入方式)
3. [类型定义](#3-类型定义)
4. [常量与枚举](#4-常量与枚举)
5. [辅助函数](#5-辅助函数)
6. [字段映射](#6-字段映射)

## 1. 模块定位

| 范围 | 说明 |
|---|---|
| 负责 | 协议 §4.2 顶层结构与 §5 各表的 C++ 表达、segmentation 双形态、可见性口径 |
| 不负责 | JSON 解析与序列化（由 dswy_codec 负责）、校验（由 dswy_validator 负责） |

设计要点：

- 各结构体只承载数据，不含解析逻辑。
- 未知字段集中在各结构体的 extra 成员（json_value 对象），供读写器原样透传。
- 可选字段的有无通过独立的布尔标记区分，避免缺省值与显式 0 混淆。

## 2. 引入方式

```cpp
#include <parser/dswy/dswy_data.h>
```

头文件引入 parser/json/json_value.h，用于未知字段透传；不引入第三方 JSON 库。

## 3. 类型定义

| 类型 | 对应协议表 | 说明 |
|---|---|---|
| info | §5.1 info | 协议标识与数据集元数据 |
| category | §5.2 categories | 框类别，含 protected 类别级默认与所属关键点槽位表 |
| video | §5.3 videos | 视频元数据 |
| image | §5.4 images | 图片与视频帧（帧即图片） |
| annotation | §5.5 annotations | 标注，含 segmentation、所属关键点、框级保护覆盖 |
| keypoint_type | §5.6 keypoint_types | 通识关键点类型登记 |
| generic_keypoint | §5.7 generic_keypoints | 通识关键点，两级挂载统一存放 |
| segmentation | §5.8 | polygon 与 RLE 双形态 |
| dataset | §4.2 | 顶层数据集，聚合各表与可选表存在标记 |

## 4. 常量与枚举

| 名称 | 取值或枚举值 | 说明 |
|---|---|---|
| kProtocolName | DSWY_data_json | 协议标识 |
| kProtocolVersion | 1.0 | 当前可识别版本 |
| visibility::absent | 0 | 不存在，坐标必须为 0 |
| visibility::occluded | 1 | 标注存在但被遮挡 |
| visibility::visible | 2 | 标注存在且准确 |
| segmentation_kind::none | - | 无分割 |
| segmentation_kind::polygon | - | 多边形数组形态 |
| segmentation_kind::rle | - | RLE 对象形态 |
| read_mode::auto_detect | - | 有 protocol 走 DSWY，无 protocol 走 legacy |
| read_mode::legacy | - | 强制 legacy，v 不翻转 |
| read_mode::dswy | - | 强制 DSWY，校验协议标识与版本 |

## 5. 辅助函数

### 5.1 segmentation 构造

| 函数 | 说明 |
|---|---|
| make_polygon | 构造 polygon 形态，参数为每个多边形的扁平坐标序列 |
| make_rle_string | 构造 RLE 压缩串形态，参数含 size 与 counts 字符串 |
| make_rle_array | 构造 RLE 未压缩计数形态，参数含 size 与 counts 数组 |

### 5.2 effective_protect

```cpp
bool effective_protect(const annotation& ann, const dataset& data);
```

推导标注的有效保护标记：框级 protect 存在时覆盖类别级 protected，否则继承类别级，都没有则为 false。对应协议 §6.2。

## 6. 字段映射

| 协议字段 | 结构体成员 | 备注 |
|---|---|---|
| info.protocol | info::protocol | 另见 has_protocol |
| categories[].protected | category::protected_flag | 键名仍写作 protected |
| images[].video_id / frame_index | image::video_id / frame_index | 另见 has_video_id / has_frame_index |
| annotations[].segmentation | annotation::segment | 形态由 segmentation::kind 判别 |
| annotations[].protect | annotation::protect | 另见 has_protect |
| generic_keypoints[].v | generic_keypoint::v | visibility 枚举 |
| videos / keypoint_types / generic_keypoints | dataset 同名向量 | 另见 has_videos 等存在标记 |
