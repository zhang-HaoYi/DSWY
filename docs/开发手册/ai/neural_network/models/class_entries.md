# class_entries

> 模块文件：`include/AI/neural_network/models/class_entries.h`（class_name.txt 格式、解析/序列化/写出声明）＋ `src/AI/neural_network/models/class_entries.cpp`（实现）；数据集元数据到条目的构造见 [class_entries_dataset.md](./class_entries_dataset.md)
> 职责：定义 class_name.txt 的扩展条目格式（类名 + 保护标记 + 关键点槽位 + kpt_shape），解析旧纯类名文件与扩展文件，提供序列化/写出与训练共用的数据集构造入口。
> 交叉链接：[README.md](../README.md) ｜ 相邻模块：[model_manager.md](./model_manager.md)、[class_palette.md](./class_palette.md)、[class_entries_dataset.md](./class_entries_dataset.md)、[../data/dswy_dataset.md](../data/dswy_dataset.md)、[../v3/demo.md](../v3/demo.md)

- [1. 模块定位](#1-模块定位)
- [2. 引入方式与依赖](#2-引入方式与依赖)
- [3. 类型定义](#3-类型定义)
- [4. API 参考](#4-api-参考)
- [5. class_name.txt 格式规范](#5-class_nametxt-格式规范)
- [6. 行为详解](#6-行为详解)
- [7. 完整示例](#7-完整示例)
- [8. T4 消费说明](#8-t4-消费说明)
- [9. 测试与验收](#9-测试与验收)
- [10. 易错点](#10-易错点)

## 1. 模块定位

class_name.txt 是模型目录（res/models/<model_name>/）里的类别清单，行序即类别 id（稠密化后 0-based 升序）。T3 之前它是纯文本：每行一个类名。T3 起在有 DSWY 关键点元数据时写扩展条目格式，让推理/绘制侧知道每类是否保护类、占用哪个关键点槽位以及模型的关键点槽位数 K；无关键点元数据的数据集保持旧纯类名格式，旧消费者不受影响。

| 与相邻模块的关系 | 说明 |
|---|---|
| [model_manager.md](./model_manager.md) | `load_class_names`（旧签名，返回纯类名）与 `load_class_entries`（完整条目）读取本格式；模型目录布局由 ModelManager 管 |
| [class_palette.md](./class_palette.md) | 颜色不写入 class_name.txt，由条目数经 `make_class_palette` 确定性派生 |
| [../data/dswy_dataset.md](../data/dswy_dataset.md) | `DswyDataset::meta()` 提供类别名、`protected_flag`、`keypoint_slot`、`kpt_shape` |
| [../v3/demo.md](../v3/demo.md) | model 交付程序 v1/v3 训练写出 class_name.txt 的调用点（start_training.cpp / train_v3.cpp） |
| [../../../../../examples/model/train/start_training.cpp](../../../../../examples/model/train/start_training.cpp)、[../../../../../examples/model/train/train_v3.cpp](../../../../../examples/model/train/train_v3.cpp) | v1/v3 训练写出调用点，共用本页的 `class_entries_from_dataset` + `save_class_entries_file` |

设计要点：

1. 纯类名旧文件必须原样可读：没有扩展头行时按旧语义逐行取类名（去行尾 CR，保留行内/行尾空白与空行）。
2. 扩展格式用首行精确头行 `#mylib-class-entries v1` 与旧文件区分；仅该精确整行是保留行。
3. 颜色不入文件，格式里没有任何颜色字段。
4. 非法扩展行确定性返回 `parse_error`（带 1-based 行号），不静默乱读。
5. 无关键点元数据时序列化保持旧纯类名逐行格式（det 训练产物与旧读者兼容）。

## 2. 引入方式与依赖

```cpp
#include "AI/neural_network/models/class_entries.h"          // 格式/条目/解析/序列化
#include "AI/neural_network/models/class_entries_dataset.h"    // 数据集 -> 条目
```

命名空间：`AI::neural_network`。

| 依赖项 | 用途 |
|---|---|
| `mylib/result.hpp` | mylib::result 返回解析/序列化/写出结果 |
| 标准库 `<string>`、`<vector>`、`<filesystem>` | 类型与路径（头文件）；`<fstream>`、`<sstream>` 仅在 .cpp |
| `AI/neural_network/data/dataset.h` | class_entries_dataset.h 引入，读取 class_names() |
| `AI/neural_network/data/dswy_dataset.h` | 仅 class_entries_dataset.cpp 引入，读取 meta() |

头文件只保留类型、常量与函数声明，实现位于 `src/AI/neural_network/models/class_entries.cpp`（class_entries_dataset 位于同目录 class_entries_dataset.cpp）；链接目标为静态库 `mylib_ai_neural_network`，仅含头文件不足，消费者须依赖该目标。

## 3. 类型定义

### 3.1 ClassEntry

| 字段 | 类型 | 默认 | 含义 |
|---|---|---|---|
| name | std::string | 空 | 类别名（可含空格；顺序即 class id 升序） |
| protected_flag | bool | false | 保护类：无关键点槽位，不绘制/不训练关键点 |
| keypoint_slot | int | -1 | 该类占用的关键点槽位（0..K-1）；-1 表示无槽位 |

### 3.2 ClassEntries

| 字段/方法 | 类型 | 含义 |
|---|---|---|
| entries | std::vector<ClassEntry> | 类别条目，行序即 class id 升序 |
| kpt_shape | std::vector<int> | [K,3]；空表示无关键点元数据（旧文件 / det） |
| keypoint_count() | int | 关键点槽位数 K（kpt_shape[0]）；无元数据返回 0 |
| has_keypoint_metadata() | bool | kpt_shape 是否非空 |
| names() | std::vector<std::string> | 纯类名列表（顺序与 entries 一致） |

### 3.3 常量

| 常量 | 值 | 含义 |
|---|---|---|
| kClassEntriesHeader | `#mylib-class-entries v1` | 扩展格式首行（精确匹配） |
| kClassEntriesPrefix | `#mylib-class-entries` | 扩展头行的公共前缀；仅精确头行触发扩展格式，旧类名可取其开头（精确头行整行除外） |

## 4. API 参考

```cpp
ClassEntries class_entries_from_names(const std::vector<std::string>& names);

mylib::result<ClassEntries> parse_class_entries(const std::string& content);
mylib::result<std::string> serialize_class_entries(const ClassEntries& entries);
mylib::result<void> save_class_entries_file(
    const std::filesystem::path& path, const ClassEntries& entries);

std::vector<int> unused_keypoint_slots(const ClassEntries& entries);

// class_entries_dataset.h
ClassEntries class_entries_from_dataset(const data::Dataset& dataset);
```

| 函数 | 行为 | 失败出口 |
|---|---|---|
| class_entries_from_names | 纯类名向量 -> 条目（无保护/无槽位/无 kpt_shape） | 无 |
| parse_class_entries | 解析全文；首行精确等于扩展头行走扩展格式，否则按旧纯类名格式逐行取类名 | parse_error |
| serialize_class_entries | 无关键点元数据且类名可逐行表示时写旧纯类名格式；否则写扩展格式 | serialization_error |
| save_class_entries_file | 序列化后覆盖写 path（二进制） | serialization_error / io_error |
| unused_keypoint_slots | 返回 [0,K) 中没有任何条目占用的槽位（升序）；无 kpt_shape 返回空表 | 无 |
| class_entries_from_dataset | DswyDataset 取 meta()（类别名/保护/槽位/kpt_shape）；其余数据集取 class_names() 纯类名 | 无 |

## 5. class_name.txt 格式规范

### 5.1 旧纯类名格式

- 首行不是精确的扩展头行 `#mylib-class-entries v1` 即按旧格式解析；以 `#mylib-class-entries` 开头但不是精确头行的行（如旧类名 `#mylib-class-entries v2`）仍按旧格式原样保留为类名。
- 每行一个类名（std::getline 语义：末尾换行不产生额外空行；空行保留为空类名）；仅去掉行尾 CR，其余空白（含行首/行尾空格、TAB）原样保留。UTF-8 BOM 在判定格式前剥离。
- 文件缺失由 ModelManager 返回空表；只有首行恰为扩展头行时按扩展格式解析（该精确头行是唯一保留行，旧类名不能以该整行表示）。

### 5.2 扩展条目格式（v1）

```
#mylib-class-entries v1
#kpt_shape=3,3
辣椒苗	protected
细长叶杂草	slot=1
针状叶杂草	slot=2
长圆叶
三角页
```

| 行型 | 语法 | 说明 |
|---|---|---|
| 头行 | `#mylib-class-entries v1` | 必须是首行且逐字匹配；不逐字匹配时整份内容按旧纯类名格式解析（不报不支持的版本头） |
| 元数据行 | `#kpt_shape=K,3` | K>=1，最多一行；重复/非法（非两整数、第二项非 3、K<1）报 parse_error；可位于任意位置，最终统一校验槽位 |
| 条目行 | `<类名>[TAB<属性>]` | 空行跳过；条目行的第一个 TAB 分隔类名与属性 |
| 属性 | `protected`、`slot=N`，以分号分隔 | `protected` 与 `slot=N` 互斥；重复属性报错；未知属性报错；属性两侧空白忽略 |
| 类名转义 | 反斜杠后接 反斜杠 / t / r / n，行首 # 前加反斜杠 | 类名可含空格；未知转义/悬空反斜杠报 parse_error |
| 其它 # 行 | 以 # 开头的未知元数据行 | parse_error |

槽位语义（与 DSWY 一致）：

- K = kpt_shape[0]，模型有 K 个关键点槽位（0..K-1）；DSWY 的 keypoint_slot_by_category 值即本文件的 slot（如辣椒苗数据集 category 2->slot1、category 3->slot2）。
- 每个槽位至多被一个类占用（DSWY 每类独占 slot）；重复占用、slot>=K、slot 未声明 kpt_shape、protected 与 slot 同时出现均为 parse_error。
- 未占用槽位 = [0,K) 中没有条目占用的槽位（例如辣椒苗 slot0 为 padding），由 unused_keypoint_slots 给出，不需要在文件中额外标记。

### 5.3 辣椒苗魔改模型样例

辣椒苗 DSWY 数据集 5 类、130 标注、kpt_shape=[3,3]、slot {细长叶:1、针状叶:2、其余无}、class 0（辣椒苗）为保护类；写出文本与 §5.2 示例逐字一致（见 [test_class_entries.cpp](../../../../../tests/ai/neural_network/test_class_entries.cpp) 的 chili_sample_exact_text 与真实数据集用例）。

## 6. 行为详解

### 6.1 错误码

| 出口 | error_code | message 形态 |
|---|---|---|
| parse_class_entries | parse_error | `line N: <原因>`（如 unknown metadata line / unknown attribute / malformed slot / protected entry cannot carry slot / empty class name / invalid escape in class name / duplicate attribute ...）；槽位语义错误为 `line N: entry I: <原因>`（slot X out of range K=Y / slot X already claimed by another class / slot declared without #kpt_shape metadata），N 为条目所在 1-based 行号、I 为条目在 entries 中的 0-based 序号 |
| serialize_class_entries | serialization_error | `entry I: ...` 或 `invalid kpt_shape (expect [K,3] with K>=1)` |
| save_class_entries_file | serialization_error / io_error | 序列化错误原样透传；打开失败 `Failed to open class_name.txt for writing: <path>`；写入失败 `Failed to write class_name.txt: <path>`；刷新失败 `Failed to flush class_name.txt: <path>`；关闭失败 `Failed to close class_name.txt: <path>` |

### 6.2 序列化格式选择

| 条件 | 输出格式 |
|---|---|
| 无 kpt_shape、无 protected、无 slot，类名不含 CR/LF，且首条类名不等于扩展头行 | 旧纯类名逐行格式（每类名一行，末尾换行） |
| 其它情况（含 kpt_shape / protected / slot / 类名需转义） | 扩展格式（头行 + 可选 #kpt_shape + 条目行） |

扩展格式下空类名不可表示（返回 serialization_error）；纯类名格式下空类名保留为空行（旧语义）。

### 6.3 数据集到条目（训练写出口径）

`class_entries_from_dataset(const data::Dataset&)`：

| 数据集 | 条目来源 | kpt_shape | 槽位/保护 |
|---|---|---|---|
| `DswyDataset` 且 `meta().categories` 非空 | `meta().categories`（稠密 class id 升序，index 即 class id） | `meta().kpt_shape` 仅当为合法 [K,3] 时写入 | `protected_flag` 原样；槽位仅在 kpt_shape 合法且类非保护时保留 |
| 其他（非 DSWY / meta 无类别表） | `dataset.class_names()` 逐行纯类名 | 空 | 无保护、无槽位 |

v1/v3 训练写出（examples/model/train/start_training.cpp 的 training_body_v1 与 train_v3.cpp 的 write_class_names）都只做「class_entries_from_dataset + save_class_entries_file」，不再自行拼行；条目为空时跳过写文件并告警「数据集未提供类别名元数据」。DSWY 数据集原先 class_names() 为空导致跳过写出的缺口在 T3 由 meta() 类别名补齐。

### 6.4 关键点元数据来源说明

class_name.txt 的 kpt_shape 来自数据集元数据（DSWY info.kpt_shape），描述关键点槽位数；模型是否输出关键点仍由模型自身结构（pose_head 输出）决定，T4 绘制只在模型给出 kp 数据时使用条目槽位。

## 7. 完整示例

```cpp
#include "AI/neural_network/models/class_entries.h"
#include "AI/neural_network/models/class_entries_dataset.h"
#include "AI/neural_network/models/model_manager.h"

#include <string>

using namespace AI::neural_network;

// 1) 旧纯类名文件 -> 纯类名（load_class_names 语义不变）
ModelManager mgr("res/models");
auto names = mgr.load_class_names("yolov8n");
if (names.ok()) {
    // names.value(): {"crop", "weed", ...}
}

// 2) 新格式文件 -> 完整条目
auto entries_r = mgr.load_class_entries("strawberry-pose-kpt");
if (entries_r.ok()) {
    const ClassEntries& ce = entries_r.value();
    // ce.keypoint_count() == 3（kpt_shape=3,3）
    // ce.entries[0].protected_flag == true, keypoint_slot == -1
    // ce.entries[1].keypoint_slot == 1, ce.entries[2].keypoint_slot == 2
}

// 3) 数据集写出（训练侧共用）
// ClassEntries ce = class_entries_from_dataset(dataset);
// auto wr = save_class_entries_file(checkpoint_dir + "/class_name.txt", ce);
```

## 8. T4 消费说明

1. 标签与颜色：`load_class_entries(model_name)` 失败或文件缺失时回退空表；类名取 `entries[i].name`（或旧 API `load_class_names`）。条目数（缺失时用模型 nc）作为 `make_class_palette(count)` 的输入（见 [class_palette.md](./class_palette.md)），按 class_id（绘制用 box 的 class_id）取色；颜色不读文件。
2. 关键点绘制开关：`entries[i].protected_flag == true` 或 `keypoint_slot < 0` 的类不绘制关键点；`keypoint_slot >= 0` 的类只使用该槽位。
3. 槽位到输出的映射：K = `entries.keypoint_count()`；pose 输出每个槽位 3 个通道（x、y、vis），槽位 s 对应通道 [3s, 3s+3)，与 v3 decode 的 `kpt_channel/3` 口径一致；不要按类别顺序重编号槽位。
4. 未占用槽位（如某些模型的 slot0 padding）永远不绘制；没有 kpt_shape（旧文件/det 模型）时 entries 的 keypoint_count()==0，不绘制关键点，框绘制仍按条目数取色。
5. 缺失/非法 class_name.txt：load API 返回空表（缺失）或 parse_error（非法扩展格式）；绘制侧按 cls<id> 回退并可用模型 nc 派生颜色。
6. 仓库真实 pose 资产：examples/model/res/models/yolov8n-pose-关键点-框选/class_name.txt 与 examples/yolov8_demo/res/models 下同名数据副本（仅数据一致性同步，不改 demo 代码/UI）已为扩展格式 `#mylib-class-entries v1` + `#kpt_shape=3,3` + `asparagus protected` / `grass_a slot=0` / `grass_b slot=1` / `grass_c slot=2`（TAB 分隔、LF、末尾换行、UTF-8）。语义来源仅 python 真源 src/keypoint_schema.py 的 PROTECTED_CROPS=(asparagus)、GRASS_SPECIES=(grass_a, grass_b, grass_c)、KPT_SHAPE=(3,3)、CLASS_KEYPOINT_SLOT（asparagus=None、grass_a=0、grass_b=1、grass_c=2），不是辣椒苗 5 类的 slot1/2+slot0 padding 口径。v3 推理据此走「类条目槽位」head spec 来源；旧纯类名文件仍兼容解析（无槽位）但不画关键点，且模型有 kp 输出时每次运行只打一条 WARN（examples/model/run/inference_v3_stage.cpp:487-502，V3PoseRunState::slot_metadata_notice 一次性门）；判定辅助 pose_entries_have_slot_metadata（examples/model/run/pose_spec_from_entries.h:34）。

T4 实现落点（2026-12-26）：examples/model/pose_model_detect.cpp（v1 pose 拒绝只读结构/模型元数据，不读本文件）、examples/model/run/outcome_data.cpp（V3FrameOutcome 关键点搬运）、examples/model/run/visual_style.cpp（调色板/取色/关键点绘制资格）、examples/model/run/pose_spec_from_entries.cpp（槽位 -> head spec；pose_entries_have_slot_metadata）。单测见 tests/ai/neural_network/test_model_linkage.cpp（keypoint_draw_gate / display_palette_and_color / pose_spec_from_entries / outcome_pose_alignment / real_pose_asset_slot_metadata），用法与取证见 [v3/demo.md](../v3/demo.md) §18。

## 9. 测试与验收

| 测试目标 | 文件 | 覆盖 |
|---|---|---|
| test_class_entries | tests/ai/neural_network/test_class_entries.cpp | 旧纯类名回归（顺序/空格/空行/CRLF/BOM/缺失/io_error、类名以 # 开头且非精确头行时原样保留）、扩展解析（保护/无槽位/未占用 slot/kpt_shape/仅头行/转义/CRLF/异常行/槽位错误带行号与 entry 序号/重复类名保留）、魔改模型 3 槽位样例、序列化往返与旧格式逐字节、调色板确定性/10 色基表逐项/去重/不入文件、非 DSWY 与合成 DSWY 数据集映射、真实辣椒苗资产存在时映射与样例一致 |

CTest 注册见 tests/ai/neural_network/CMakeLists.txt（`test_class_entries`，依赖 ai_neural_network debug_test parser，定义 SOURCE_DIR；真实辣椒苗资产缺失且其余断言全过时 main 返回 77，登记 SKIP_RETURN_CODE 77，CTest 记 Skipped）。

## 10. 易错点

| 易错点 | 后果 | 规避 |
|---|---|---|
| 旧文件首行恰为扩展头行 | 被当作扩展格式解析；非头行的 # 开头类名按旧格式原样保留 | 扩展头行是唯一保留整行；提交前确认首行不是旧类名 |
| 给 protected 类同时写 slot | parse_error | 保护类只写 `protected` |
| slot 写 1-based 之外的臆造编号 | 与 DSWY keypoint_slot_by_category 错配 | slot 直接取 DSWY 槽位值（0..K-1） |
| 颜色写进 class_name.txt | 违反 C5 用户裁定且旧读者误解 | 颜色只由 class_palette.h 派生 |
| 非 DSWY 数据集也写扩展头 | 旧 det 消费者把元数据当类名 | class_entries_from_dataset 对非 DSWY 只给纯类名，序列化自动落旧格式 |
| 直接按行数数 class_name.txt | 扩展格式下把头行/元数据行算进类别数 | 用 load_class_names/load_class_entries 解析 |
