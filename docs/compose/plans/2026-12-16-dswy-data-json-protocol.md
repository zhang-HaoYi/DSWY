# DSWY_data_json 协议设计（数据集集合写盘格式）

> **适用范围：** 本方案定义本库专用数据集写盘协议 DSWY_data_json 的完整格式规范，是后续实现任务（读写器、校验器、源文件转换器、测试、开发手册）的唯一验收依据。
> **来源：** 参考两份魔改 coco-pose-json 标注文件设计；两份源文件均为 JSON、单文件、COCO 骨架。
> **参考文件：**
> - `examples/model/res/datasets/face-dataset2/annotations/instances.json`（下称 文件1，人脸检测集）
> - `E:\文档\work_space\python\除草机-框选-关键点模型\data\annotations\instances.json`（下称 文件2，除草机框选+关键点集）
> - `E:\文档\work_space\python\除草机-框选-关键点模型\src\keypoint_schema.py`（文件2 的 vis/保护框语义真源，佐证用）
> **规范依据：** `STANDARDS.md`（命名、注释、测试、手册同步）。

---

## 1. 背景与目标

### 1.1 任务原文（锚点）

用户任务原话（节选，语义完整保留）：

> 参考文档"文件1"与"文件2"，根据这两个标注文档，设计一个集合写盘文件，协议名称：DSWY_data_json。要求：在原生兼容上述协议下，新增关键点（注意：这里的关键点为通识关键点，每个点可带自己的id，1为遮挡2为准确，上述文件内的关键点属于所属关键点，该关键点与一个识别框严格绑定，一个识别框内有且只有一个关键点，且1为准确2为遮挡，同时，含有保护框，内部不允许存在所属关键点。这里的关键点说法都是第二个文档的说法），分割描述符。然后，拓宽数据集，使其不但支持图片，更支持视频（索引视频位置，解析视频帧，将视频帧看作图片，套用上述逻辑，允许多个视频）。

用户对「原生兼容」的澄清原话：

> 我提供的文件实际上都是原来为coco-pose-json的魔改格式，现在，转为DSWY格式，为本库专用格式，原生支持是指，名称变了，但还是json，单文件等这类原来coco-pose-json的语义。

### 1.2 目标

| 编号 | 目标 | 说明 |
|---|---|---|
| G1 | 协议 DSWY_data_json | 单文件 JSON、COCO 骨架的本库专用数据集写盘协议 |
| G2 | 原生兼容 | 名称变了，仍是 JSON、单文件、原 coco-pose-json 语义；旧文件可读、DSWY 文件可被旧读端消费 |
| G3 | 新增通识关键点 | 每点可带类型 id 与实例 id；两级挂载（image 级 + annotation 级） |
| G4 | 所属关键点规范化 | 与识别框严格 1:1 绑定，一框有且只有一个真实点 |
| G5 | 保护框显式化 | 保护框内不允许存在所属关键点，显式表达 + 强制校验 |
| G6 | 新增分割描述符 | polygon 与 RLE 两种 COCO 原生表示都收 |
| G7 | 视频支持 | 索引视频位置、解析视频帧、帧看作图片、允许多个视频 |

### 1.3 非目标

- 不定义训练管线、模型格式、预处理策略。
- 不做多文件分片：协议恒为单 JSON 文件。
- 不改变坐标体系：绝对像素，不引入归一化坐标。
- 不定义通识关键点的骨架连线（skeleton）表；预留扩展。
- 不约束视频编解码格式：解码由读端媒体层负责。
- 不定义标注工具 UI 协议。

---

## 2. 调研结论（源文件结构实态）

### 2.1 结构对照

| 维度 | 文件1（face-dataset2） | 文件2（除草机） |
|---|---|---|
| 顶层结构 | `info / categories / images / annotations` | 同左 |
| info | `description, task="detect", date_created` | `task="pose"` + 魔改字段：`schema_source, num_classes, class_names, kpt_shape=[3,3], flip_idx, keypoint_slot_by_category, keypoint_meaning_ascii, zero_coord_when_absent, protected_crop_keypoint_placeholder, note` |
| categories | 1 类（face），仅 `id, name` | 4 类：asparagus（supercategory=crop，`keypoints: []`）、grass_a/b/c（supercategory=weed，`keypoints: [3 个茎基点名]`，`skeleton: []`） |
| images | `id, file_name, width, height, split`（train/val），138 张 | 同左，108 张；`file_name` 带 `train/`、`val/` 子目录前缀 |
| annotations | `id, image_id, category_id, bbox, area, iscrowd`，142 条；**无关键点、无分割** | 同左字段 + `keypoints`（3 槽 × (x,y,v)，绝对像素）+ `num_keypoints`，325 条；**无分割** |
| 视频 | 无 | 无 |
| 分割 | 无 | 无 |

### 2.2 文件2 关键点实态（数据统计）

| 统计项 | 结果 |
|---|---|
| 各类标注数 | cat1(asparagus) 243、cat2(grass_a) 17、cat3(grass_b) 61、cat4(grass_c) 4 |
| 非零点数/框 | cat1 全部 0 个；cat2/3/4 全部恰好 1 个（17+61+4 = 82 框） |
| v 值分布（全部 975 个三元组） | v=0：893，v=1：79，v=2：3 |
| 保护框表达 | **隐式**：类别=PROTECTED_CROPS(asparagus) + `keypoint_slot_by_category["1"]=null` + annotation 全零占位（9 个 0）+ `num_keypoints=0` |
| 分割 | 0 条 |

### 2.3 文件2 语义真源（keypoint_schema.py 佐证）

| 常量 | 值 | 含义 |
|---|---|---|
| `VIS_ABSENT` | 0 | 该 slot 对本类别无意义 / 点不可见；坐标必须写 0（`strict_zero_padding`） |
| `VIS_PRESENT` | 1 | 本类别的有效主茎点（生成器统一写 1）→ 文件2 口径的「准确」 |
| `VIS_OCCLUDED` | 2 | COCO 语义「标注了但被遮挡」→ 文件2 口径的「遮挡」 |

其他佐证事实：

- 保护框 = 类别级声明 `PROTECTED_CROPS`：「只检测框，不回归关键点、永不是打击对象」，`CLASS_KEYPOINT_SLOT[cid] = None`。
- `check_visibility` 强制：非保护类**必须**在本类 slot 给出非 0 点，其余 slot 必须为 0 →「一个框有且只有一个所属关键点」是被校验器钉死的不变量。
- 文件2 的 YOLO 链路 `ALLOWED_VIS = (0, 1)`，其 instances.json 中 3 个 v=2 是该校验器不放行的值（源数据异常，见 §9.3）。
- 文件2 的 keypoints 为**绝对像素**（info.note 明示）；YOLO txt 导出才归一化。

---

## 3. 设计裁定记录（用户逐项确认）

| 编号 | 裁定问题 | 用户裁定（原话/选项） |
|---|---|---|
| R1 | 统一 flag 口径 | 首轮裁定「统一为 1遮挡2准确」；因我方选项描述证据有误（声称文件2 是 1遮挡2准确）而重新出示 `keypoint_schema.py` 证据（文件2 实为 1=准确、2=遮挡）后，用户复裁：**「维持裁定：1遮挡2准确」**。即 DSWY 统一 `0=不存在, 1=遮挡, 2=准确`，与官方 COCO 可见性一致；文件2 转换时机械翻转 1↔2（见 §9.2） |
| R2 | 「每个点可带自己的 id」的 id 含义 | **类型 id + 实例 id 都支持**（类型 id 必填或可推导，实例 id 可选携带） |
| R3 | 通识关键点挂载层级 | **两级都支持**：annotation 下可选挂载（一框 0..N 个，与所属点并存）+ image 级独立列表 |
| R4 | 保护框表达 | **类别级默认 + 框级覆盖**：categories 标记保护类，annotation 可带 protect 字段覆盖，两级均参与校验 |
| R5 | 分割描述符表示 | **polygon 与 RLE 都收**（COCO 原生两种，写盘由产出方任选） |
| R6 | 视频结构 | **符合，按此设计**：新增 videos[] 元数据表，帧作为 images[] 条目并带 video_id + frame_index，标注照常挂 image_id，允许多个视频 |
| R7 | 任务分期（方案更新追加） | 用户原话：「任务方案更新：一期：更新example下的数据集标注软件，将原coco-pose-json格式改为DSWY格式并添加视频支持。二期：更新库内的AI\neural_network分支下的数据集加载格式到dwsy格式。本次任务追加仅需要更改方案文档，不需要勘察（可以要求实现者实际勘察这些）」——本次仅更新方案文档、不勘察；标注软件与加载链路的实际勘察由一期/二期实现者执行 |

---

## 4. 协议总览

### 4.1 协议标识与兼容模型

| 规则 | 说明 |
|---|---|
| 载体 | 单个 UTF-8 JSON 文件，顶层为对象 |
| 标识 | `info.protocol = "DSWY_data_json"`、`info.protocol_version = "1.0"`，写端**必须**写入 |
| 读入兼容 | 顶层无 `info.protocol` 的文件 = 旧 coco-pose-json，读端按 legacy 模式直接读取（原生兼容读入） |
| 写出兼容 | DSWY 文件去掉全部新增字段后仍是合法 coco-pose-json：新增字段全部为**增量字段**，旧读端忽略未知键即可消费（原生兼容写出） |
| 前向兼容 | 读端对 `info` 与各表内的未知字段**原样透传**，不报错（文件2 的魔改 info 字段天然存活） |

### 4.2 顶层结构

```text
{
  "info":              { ... },   // 必有，协议标识 + 数据集元数据
  "categories":        [ ... ],   // 必有，框类别表
  "images":            [ ... ],   // 必有，图片与视频帧（帧即图片）
  "annotations":       [ ... ],   // 必有，可为空数组
  "videos":            [ ... ],   // 新增可选，视频元数据表；无视频数据集省略
  "keypoint_types":    [ ... ],   // 新增可选，通识关键点类型登记表；无通识点时省略
  "generic_keypoints": [ ... ]    // 新增可选，通识关键点表（两级挂载统一存放）
}
```

设计取舍：通识关键点采用**单一顶层表**（以可选 `annotation_id` 区分挂载级别），而不是分表嵌入 images/annotations——一套结构、一条校验路径，同时满足 R3 的两级挂载。

### 4.3 id 空间

`images / annotations / categories / videos / keypoint_types / generic_keypoints` 各表 id 独立唯一（沿用 COCO 各表独立 id 的语义）；跨表引用只经显式 `*_id` 字段。

---

## 5. 字段规范

### 5.1 info

| 字段 | 必有 | 类型 | 说明 |
|---|---|---|---|
| `protocol` | DSWY 文件必有 | string | 恒为 `"DSWY_data_json"`；缺失 = legacy 文件 |
| `protocol_version` | DSWY 文件必有 | string | `"1.0"` |
| `description` | 否 | string | 数据集描述（沿用两文件） |
| `task` | 否 | string | 登记值：`detect`、`pose`、`segment` 及其 `+` 组合（如 `detect+pose+segment`）；沿用文件1 `detect`、文件2 `pose` |
| `date_created` | 否 | string | 沿用两文件 |
| 其他 | 否 | 任意 | 文件2 魔改字段（`kpt_shape`、`flip_idx`、`keypoint_slot_by_category` 等）原样透传，读端不解释、不删除 |

### 5.2 categories[]（框类别表）

| 字段 | 必有 | 类型 | 说明 |
|---|---|---|---|
| `id` | 是 | int | 类别 id |
| `name` | 是 | string | 类别名 |
| `supercategory` | 否 | string | COCO 原生，沿用文件2（crop/weed） |
| `keypoints` | 否 | string[] | COCO 原生：**所属关键点**槽位名表；声明了它的类别为「参与关键点回归的类别」，其 annotation 的 `keypoints` 长度必须为 `3 × len(keypoints)` |
| `skeleton` | 否 | int[][] | COCO 原生，槽位下标连线表；沿用文件2（可为 `[]`） |
| `protected` | 否 | bool | **新增**：类别级保护默认标记（R4）；缺省 `false` |

### 5.3 videos[]（视频元数据表，新增，可选）

| 字段 | 必有 | 类型 | 说明 |
|---|---|---|---|
| `id` | 是 | int | 视频 id，表内唯一 |
| `file_name` | 是 | string | 视频文件路径（相对数据集根，沿用 images 的相对路径惯例） |
| `width` / `height` | 是 | int | 视频帧像素尺寸 |
| `fps` | 是 | number | 帧率 |
| `frame_count` | 是 | int | 总帧数（写端解析视频得到，用于 frame_index 越界校验） |
| `split` | 否 | string | 沿用 images 的 split 惯例（train/val） |

允许多个视频（R6）；`videos` 缺省或为空数组时，`images` 中不得出现 `video_id`。

### 5.4 images[]（图片与视频帧——帧即图片）

| 字段 | 必有 | 类型 | 说明 |
|---|---|---|---|
| `id` | 是 | int | 图片/帧 id，表内唯一 |
| `file_name` | 是 | string | 图片路径；**帧条目**取值 = 所属视频的 `file_name`（见 §7） |
| `width` / `height` | 是 | int | 像素尺寸；帧条目必须与所属视频一致 |
| `split` | 否 | string | 沿用两文件（train/val） |
| `video_id` | 帧条目必有 | int | **新增**：指向 `videos[].id`；普通图片缺省 |
| `frame_index` | 帧条目必有 | int | **新增**：0 基帧序号（索引视频位置）；与 `video_id` 成对出现 |

标注、分割、关键点对帧条目**完全复用** image_id 挂载逻辑（帧看作图片，套用上述逻辑）。

### 5.5 annotations[]（标注）

| 字段 | 必有 | 类型 | 说明 |
|---|---|---|---|
| `id` | 是 | int | 标注 id，表内唯一 |
| `image_id` | 是 | int | 指向 `images[].id`（图片或视频帧） |
| `category_id` | 是 | int | 指向 `categories[].id` |
| `bbox` | 是 | number[4] | COCO 原生 `[x, y, w, h]`，绝对像素 |
| `area` | 是 | number | COCO 原生；带 `segmentation` 时 SHOULD 为分割面积 |
| `iscrowd` | 是 | int | COCO 原生，0/1 |
| `segmentation` | 否 | polygon \| RLE | **新增**：分割描述符，两种 COCO 原生表示都收（R5，见 §5.8） |
| `keypoints` | 否 | number[3k] | 所属关键点，COCO-pose 原生三元组数组 `[x,y,v,...]`（见 §6.1） |
| `num_keypoints` | 否 | int | `keypoints` 中 `v>0` 的个数（COCO 原生语义） |
| `protect` | 否 | bool | **新增**：框级保护覆盖（R4）；缺省时继承 `categories[].protected` |

### 5.6 keypoint_types[]（通识关键点类型登记表，新增，可选）

| 字段 | 必有 | 类型 | 说明 |
|---|---|---|---|
| `id` | 是 | int | 类型 id，表内唯一；`generic_keypoints[].type_id` 指向它 |
| `name` | 是 | string | 类型名（如 `growth_point`、`leaf_tip`） |
| 其他 | 否 | 任意 | 透传扩展（描述、颜色等） |

存在任何 `generic_keypoints` 条目时本表必有（校验 R-V10）。

### 5.7 generic_keypoints[]（通识关键点表，新增，可选）

| 字段 | 必有 | 类型 | 说明 |
|---|---|---|---|
| `id` | 是 | int | **每个点自己的 id**，表内唯一（R2 的实例标识之一） |
| `image_id` | 是 | int | 挂载图片/视频帧 |
| `annotation_id` | 否 | int | 挂载识别框：**存在 = annotation 级**（一框 0..N 个，与所属点并存）；**缺省 = image 级**（R3 两级） |
| `type_id` | 是 | int | **类型 id** → `keypoint_types[].id`（R2） |
| `instance_id` | 否 | int | **实例 id**：同图同类型多点时区分实例（R2） |
| `x` / `y` | 是 | number | 绝对像素坐标 |
| `v` | 是 | 0\|1\|2 | `0=不存在`（此时 x=y=0 必须）、`1=遮挡`、`2=准确`（R1 统一口径） |

### 5.8 segmentation（分割描述符，R5）

| 形态 | 判别 | 结构 | 约束 |
|---|---|---|---|
| polygon | 值为数组 | `[[x1,y1,x2,y2,...], ...]` | 每个多边形顶点数 ≥ 3（数值个数 ≥ 6、为偶数） |
| RLE | 值为对象 | `{"size": [h, w], "counts": <string 压缩 \| number[] 未压缩>}` | `size` 必须等于该图像 `[height, width]` |

- 同一 annotation 的 `segmentation` 只取一种形态；读端按形态判别分流。
- 两种形态均为 COCO 原生表示，旧 COCO 读端可直接消费。

---

## 6. 关键点语义

### 6.1 两类关键点

| | 所属关键点（文件2 语义） | 通识关键点（新增） |
|---|---|---|
| 存放位置 | `annotations[].keypoints`（COCO-pose 原生数组） | 顶层 `generic_keypoints[]` 表 |
| 与框的绑定 | **严格 1:1**：结构上住在 annotation 内即绑定该框 | 可选绑定：带 `annotation_id` 挂框（0..N），不带则 image 级 |
| 每框数量 | **有且只有一个**真实点（`v>0` 恰为 1；保护框为 0） | 一框 0..N 个，与所属点并存；image 级全图自由 |
| 点 id | 槽位即类型（`category.keypoints[slot]`），不单独携带 | `type_id`（必）+ `instance_id`（可）+ 表内 `id`（必）（R2） |
| v 枚举 | `0=不存在, 1=遮挡, 2=准确`（R1 统一） | 同左（R1 统一） |
| 坐标 | 绝对像素；`v=0` ⇒ `x=y=0` | 同左 |

### 6.2 保护框（R4）

- 生效判定：`effective_protect(annotation) = annotation.protect ?? category.protected ?? false`（框级覆盖类别级）。
- 硬规则：`effective_protect = true` 的 annotation **内部不允许存在所属关键点**（任何 `v>0` 三元组）——全零占位数组合法（文件2 式 ultralytics 兼容占位保留）。
- 保护框对**通识关键点不设限**：用户原话仅约束「所属关键点」，通识点挂在保护框上合法（设计边界，明示不设隐含规则）。

### 6.3 v 枚举统一（R1）

| v | DSWY 含义 | 坐标要求 |
|---|---|---|
| 0 | 不存在 / 未标注 | `x = y = 0`（必须） |
| 1 | 标注存在但被遮挡 | 有效坐标 |
| 2 | 标注存在且准确（可见） | 有效坐标 |

该口径与官方 COCO 可见性惯例（0 unlabeled / 1 occluded / 2 visible）一致：外部官方 COCO pose 数据进 DSWY **零重映射**。

---

## 7. 视频模型（R6）

```text
videos[]  1 ──* images[]（frame 条目） 1 ──* annotations[] / generic_keypoints[]
```

| 规则 | 说明 |
|---|---|
| 帧即图片 | 每帧是 `images[]` 的一条普通条目，额外带 `video_id` + `frame_index`；所有标注逻辑对帧完全复用 |
| 索引视频位置 | `frame_index`（0 基）+ `video_id` 唯一定位解码起点；读端按 `video_id → videos[].file_name` 打开视频、解码至 `frame_index` 得到帧图像 |
| file_name 冗余 | 帧条目的 `file_name` **必须**等于所属视频的 `file_name`（保持 COCO 字段完整性，旧工具至少能找到媒体文件；解码以 `video_id + frame_index` 为准） |
| 尺寸一致 | 帧条目 `width/height` 必须等于所属视频的 `width/height` |
| 多视频 | `videos[]` 任意多个，帧按 `video_id` 归属；普通图片与帧可混合存在于同一 `images[]` |
| 兼容 | 无 `video_id` 的 `images[]` 条目与旧文件逐字节同构；`videos[]` 整表缺省即纯图片数据集 |

---

## 8. 校验规则（写盘与读入共用，逐条可判定）

| 编号 | 规则 | 违规处置 |
|---|---|---|
| V1 | 顶层必有 `info / categories / images / annotations`；`videos / keypoint_types / generic_keypoints` 可选 | 报错 |
| V2 | DSWY 文件 `info.protocol == "DSWY_data_json"` 且 `protocol_version` 可识别；缺失 = legacy，按旧格式读 | 协议版本不识别报错；缺失走 legacy 分支 |
| V3 | 各表 id 表内唯一 | 报错 |
| V4 | 引用可解析：`annotation.image_id/category_id`、`annotation.image_id→images`、`video_id→videos`、`generic.image_id→images`、`generic.annotation_id→annotations`、`generic.type_id→keypoint_types` | 报错 |
| V5 | `keypoints` 长度为 3 的倍数；类别声明了 `keypoints` 时长度 == `3 × len(category.keypoints)`；类别未声明时 `keypoints` 缺省或全零（文件2 式占位容忍） | 报错 |
| V6 | 所属关键点 1:1：`effective_protect=false` 且类别声明了 `keypoints` 的 annotation，`v>0` 恰为 **1**（有且只有一个）；`v>0` 数绝不 > 1 | 报错 |
| V7 | 保护框：`effective_protect=true` ⇒ 无任何 `v>0` 三元组 | 报错 |
| V8 | `v ∈ {0,1,2}`；`v=0` ⇒ `x=y=0`（所属与通识统一适用） | 报错 |
| V9 | 帧条目：`video_id` ⇔ `frame_index` 成对；`0 ≤ frame_count` 已知时 `frame_index < frame_count`；`file_name` 与 `width/height` 与所属视频一致；`videos` 空/缺省时不得有帧条目 | 报错 |
| V10 | 任何 `generic_keypoints` 条目存在 ⇒ `keypoint_types` 必有且 `type_id` 解析；`annotation_id` 存在时其 `image_id` 与该 annotation 的 `image_id` 一致 | 报错 |
| V11 | polygon：偶数长、≥6 数值、顶点 ≥3；RLE：`size == [image.height, image.width]` | 报错 |
| V12 | `split` 为自由字符串（现有登记值 train/val/test）；`area` 带分割时 SHOULD 等于分割面积 | 不报错（提示级） |

---

## 9. 源文件映射与转换规则

### 9.1 文件1（face-dataset2，detect）→ DSWY

| 动作 | 内容 |
|---|---|
| 透传 | `info / categories / images / annotations` 全部字段原样保留（含 `split`） |
| 新增 | `info.protocol` + `info.protocol_version` |
| 结果 | 结构上已是合法 DSWY（无关键点、无分割、无视频的最小形态），读端零改动 |

### 9.2 文件2（除草机，pose）→ DSWY

| 动作 | 内容 |
|---|---|
| 透传 | `info` 魔改字段全部透传；`categories` 增补 `protected`（asparagus ⇒ `true`，草种 ⇒ 缺省/false）；`images / annotations` 字段原样 |
| **flag 翻转（核心）** | 文件2 口径 `1=准确、2=遮挡` → DSWY 口径 `1=遮挡、2=准确`：**机械翻转 1↔2，0 不变**，语义无损 |
| 翻转影响面 | 全部 975 个三元组中：79 个 `v=1 → v=2`，3 个 `v=2 → v=1`，893 个 `v=0` 不变 |
| 保护框显式化 | 隐式（类别 + slot null + 全零占位）→ 显式 `categories[].protected=true`；占位数组可保留（V5/V7 合法） |
| 槽位语义 | `category.keypoints` 槽位表与 `annotation.keypoints` 长度关系由 V5 钉住，无需转换 |

### 9.3 转换注意事项（源数据异常与反向转换）

| 项 | 说明 |
|---|---|
| 文件2 的 3 个 v=2 | 是其自身 YOLO 校验器（`ALLOWED_VIS=(0,1)`）不放行的值；翻转后变 DSWY `v=1`（遮挡），语义归位，不丢信息 |
| DSWY → 文件2 工具链 | 需反向翻转（DSWY `1→2`、`2→1`）再进入其 YOLO 链路，与其既有「v=2 先降 1」规则合并处理 |
| DSWY → 官方 COCO 工具 | v 语义天然一致，无需翻转；新增字段被忽略 |
| legacy 读端误读风险 | 按文件2 口径解读 v 的旧读端读 DSWY 文件会把 1/2 读反——凡按文件2 口径消费 DSWY 的链路**必须**经过显式翻转转换器，协议文档明示此红线 |

---

## 10. 示例（最小完整 DSWY 文件）

```text
{
  "info": {
    "protocol": "DSWY_data_json",
    "protocol_version": "1.0",
    "description": "示例：图片 + 视频帧 + 保护框 + 所属点 + 通识点 + 分割",
    "task": "detect+pose+segment",
    "date_created": "2026-12-16"
  },
  "categories": [
    { "id": 1, "name": "crop",  "supercategory": "object", "protected": true },
    { "id": 2, "name": "weed",  "supercategory": "object",
      "keypoints": ["stem_base"], "skeleton": [] }
  ],
  "keypoint_types": [
    { "id": 1, "name": "growth_point" },
    { "id": 2, "name": "leaf_tip" }
  ],
  "videos": [
    { "id": 1, "file_name": "clips/weed_01.mp4", "width": 1920, "height": 1080,
      "fps": 30.0, "frame_count": 900, "split": "train" }
  ],
  "images": [
    { "id": 1, "file_name": "img_001.jpg", "width": 1920, "height": 1080, "split": "train" },
    { "id": 2, "file_name": "clips/weed_01.mp4", "width": 1920, "height": 1080,
      "split": "train", "video_id": 1, "frame_index": 125 }
  ],
  "annotations": [
    { "id": 1, "image_id": 1, "category_id": 1, "bbox": [100, 120, 300, 260],
      "area": 78000, "iscrowd": 0,
      "segmentation": [[100, 120, 400, 120, 400, 380, 100, 380]] },
    { "id": 2, "image_id": 2, "category_id": 2, "bbox": [500, 300, 200, 400],
      "area": 80000, "iscrowd": 0,
      "segmentation": { "size": [1080, 1920], "counts": "g2X0" },
      "keypoints": [560.5, 640.2, 2], "num_keypoints": 1,
      "protect": false }
  ],
  "generic_keypoints": [
    { "id": 1, "image_id": 1, "type_id": 1, "x": 150.0, "y": 200.0, "v": 2 },
    { "id": 2, "image_id": 2, "annotation_id": 2, "type_id": 2,
      "instance_id": 0, "x": 610.0, "y": 500.0, "v": 1 }
  ]
}
```

逐条对照校验：

- annotation 1：类别 `protected=true`，无 `keypoints` 字段 → V7 合法（保护框内无所属点）；polygon 分割合法。
- annotation 2：类别声明 1 个槽位，`keypoints` 长度 3、`v=2` 恰 1 个真实点 → V5/V6 合法；RLE `size` 与图像一致 → V11 合法。
- generic 1：image 级通识点（无 `annotation_id`）；generic 2：annotation 级（挂 annotation 2，`image_id` 一致 → V10 合法），`v=1` 遮挡。
- image 2：帧条目，`video_id=1`、`frame_index=125 < 900`、`file_name/width/height` 与视频一致 → V9 合法。
- 示例中 RLE `counts` 为缩写占位，真实文件须为合法 RLE 编码。

---

## 11. 验收标准（判定口径）

| 编号 | 验收项 | 判定 |
|---|---|---|
| A1 | 两份源文件可按 §9 规则转换为 DSWY，且转换产物通过 §8 全部校验规则（V1–V11 强制、V12 提示级） | 逐规则可判定 |
| A2 | DSWY 读端可直接读取两份**未转换**的旧文件（legacy 分支），语义与源文件一致（flag 不翻转，按源口径解释） | 读回比对 |
| A3 | DSWY 文件去掉新增字段后是合法 coco-pose-json，旧读端可消费 | 结构比对 |
| A4 | flag 翻转规则（§9.2）双向无损：文件2 → DSWY → 文件2 还原后 975 个三元组逐值相等 | 逐值比对 |
| A5 | 视频：帧条目按 §7 解码定位，帧上的标注/分割/关键点与同结构图片条目行为一致 | 用例覆盖 |
| A6 | §8 每条强制规则均有正/反用例测试（STANDARDS §4，debug::test 框架） | 测试清单 |

---

## 12. 任务分期与拆解（按 STANDARDS 执行）

> 分期裁定见 §3 R7（用户追加原话）。本方案更新时**未勘察**标注软件与 AI/neural_network 加载链路现状——勘察是各期实现者的首要步骤；本拆解只定任务边界与验收，**不定具体文件路径**（路径由实现者勘察后按 STANDARDS §1/§2 落定）。

### 12.1 一期：examples 数据集标注软件 → DSWY + 视频支持

验收锚点：A1、A3、A4、A5（写侧）、A6。

- [ ] T2-1 勘察（实现者执行）：定位 examples 下数据集标注软件，摸清程序入口、coco-pose-json 读写点、图像列表与媒体处理现状；产出「文件路径 + 一句话摘要」清单
- [ ] T2-2 协议核心：DSWY 数据结构 + JSON 读写器（legacy 分支 + 未知字段透传）+ 校验器 V1–V12；落点按勘察结果与 STANDARDS §1/§2 定，优先复用库内既有 JSON 能力（STANDARDS §8 反哺）
- [ ] T2-3 标注软件写盘改造：coco-pose-json → DSWY（协议标识、所属/通识关键点、保护框显式化、分割双形态）；examples 目录结构按 STANDARDS §5
- [ ] T2-4 标注软件视频支持：videos[] 登记、帧索引（video_id + frame_index）、帧即图片复用标注逻辑、多视频混合
- [ ] T2-5 转换器：文件1/文件2 → DSWY（flag 翻转 1↔2、保护框显式化，§9），转换样例入 res，供 A1/A4 验收
- [ ] T2-6 测试：V1–V12 正/反用例、A4 逐值还原比对、标注软件读写回归（debug::test + CTest，STANDARDS §4）
- [ ] T2-7 开发手册 + README/CHANGELOG/CONTEXT 同步（STANDARDS §6/§9）+ 聚合回归（STANDARDS §4.6）

### 12.2 二期：AI/neural_network 数据集加载 → DSWY

验收锚点：A2、A5（读侧）、A6；**旧文件加载回归不许破坏**。

- [ ] T3-1 勘察（实现者执行）：摸清 AI/neural_network 分支的数据集加载链路——dataset_base 及其派生、annotation 解析点、coco-pose-json 依赖面、训练/预览消费路径；产出「文件路径 + 一句话摘要」清单
- [ ] T3-2 加载器适配 DSWY：新增 DSWY 分支（消费 videos/keypoint_types/generic_keypoints 新表与新字段）+ 保留 legacy 分支（未转换旧文件可直接读，A2）
- [ ] T3-3 v 口径分流（§9.3 红线）：DSWY 分支按统一口径 `0/1/2（1遮挡2准确）`；legacy 分支按勘察确认的既有魔改口径（文件2 式 1准确2遮挡）解释，内部归一后再交训练侧，两侧口径不得串
- [ ] T3-4 视频帧加载：video_id + frame_index → 解码 → 帧图像走既有图片路径（解码器选型由实现者勘察后定）
- [ ] T3-5 测试（旧文件回归 + DSWY 新特性 + 视频帧）+ 手册同步 + 聚合回归

---

## 13. 遗留风险

| 风险 | 缓解 |
|---|---|
| 文件2 的 3 个 v=2 源数据异常 | 转换规则已归位（翻转为 DSWY v=1）；转换器测试覆盖该 3 条 |
| 按文件2 口径的旧消费方误读 DSWY 的 v | §9.3 红线明示：必须经显式翻转转换器 |
| 单表 + `annotation_id` 的通识点结构若不合预期 | 结构已在 §4.2 明示取舍，实现前可复议 |
| 视频解码依赖媒体层（ffmpeg/解码器可用性） | 协议只约定索引与字段；解码器选型归实现任务 |
