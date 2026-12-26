# yolov8_pose_presets

> 模块文件：声明 `include/AI/neural_network/config/yolov8_pose_presets.h`（header-only，全部内容为内联常量字符串，无对应 `.cpp`）
> 职责：两份 YOLOv8 pose 预设网络配置 JSON 字面量（标准 yolov8n-pose 与框选-关键点魔改变体）及独立的 pose 共享尾宏。
> 交叉链接：[README.md](../README.md) ｜ 相邻模块：[yolov8_presets.md](./yolov8_presets.md)、[config_parser.md](./config_parser.md)、[../operators/detect_head_operator.md](../operators/detect_head_operator.md)、[../v3/multitask.md](../v3/multitask.md)、[../v3/executor.md](../v3/executor.md)、[../v3/train.md](../v3/train.md)、[../loss/yolov8_loss.md](../loss/yolov8_loss.md)

- [1. 模块定位](#1-模块定位)
- [2. 引入方式与依赖](#2-引入方式与依赖)
- [3. 类型定义](#3-类型定义)
- [4. 行为详解](#4-行为详解)
- [5. 完整示例](#5-完整示例)
- [6. 常见问题](#6-常见问题)

## 1. 模块定位

预设把 YOLOv8-pose 的 backbone、PANet neck 与 Pose 头拓扑固化成可直接喂给 `ConfigParser::parse_json` 的 JSON 字面量。两份预设层结构逐点对应，只有关键点分支与顶层关键点元数据不同：一份对齐上游 Ultralytics `yolov8-pose.yaml`，一份对齐 python 先验工程（`configs/dataset.yaml` 的 `kpt_shape=[3,3]`、`flip_idx=[0,1,2]`）。

| 与相邻模块的关系 | 说明 |
|---|---|
| [yolov8_presets.md](./yolov8_presets.md) | det 预设同族模块；pose 预设自带独立共享尾宏，不复用 det 尾宏 |
| [config_parser.md](./config_parser.md) | 预设字符串是 `parse_json` 的输入；`pose_head` 作为 v3 专属类型在 validate 层放行 |
| [../operators/detect_head_operator.md](../operators/detect_head_operator.md) | `detect` 节点（`detect_head`）承载 box/cls 分支 |
| [../v3/multitask.md](../v3/multitask.md) | `pose_head` 算子契约（7 个必填参数）与 head spec 布局 |
| [../v3/executor.md](../v3/executor.md) | `pose_head` 复合算子执行（三尺度 CBS + 1x1 尾） |
| [../v3/train.md](../v3/train.md) | kpt 损失键与 det+kpt 任务训练口径 |
| [../loss/yolov8_loss.md](../loss/yolov8_loss.md) | 共享尾的 det 损失键由 v1 `Yolov8Loss::setup` 与分配器消费 |
| [../../../../../examples/model/train/train_presets.h](../../../../../examples/model/train/train_presets.h) | 训练侧 `MODEL_PRESETS` 注册两条 pose 预设 |

设计要点：

1. 两个来源分别忠实落盘。标准条逐键对齐 `ultralytics/cfg/models/v8/yolov8-pose.yaml`（scale n，depth 0.33 / width 0.25）；魔改条层结构同源（python 工程同样加载 `yolov8n-pose.yaml`），只把关键点分支的 `kpt_shape` 改为 `[3,3]` 并按 python 真源写出 `flip_idx`。
2. Ultralytics 的 Pose 头是 Detect 分支加 cv4 关键点分支的复合头。本库把它拆成 `detect_head` 节点（名 `detect`）与 `pose_head` 节点（名 `pose_head`），两者吃同一组三尺度特征 `c2f_6` / `c2f_7` / `c2f_8`；共享尾 connections 同时含两类入边，最后三条指向 `pose_head`。
3. 共享尾（`version` + `loss` + `connections`）用宏字面量加相邻字符串字面量在编译期拼接，物理只存一份；宏用完立即 `#undef`，不泄漏到包含方。
4. `num_classes` 统一落 `detect_head.params.num_classes="auto"`（`read_nc_state` 支持字符串 `auto`），由 v3 训练器从数据集类别数派生；不把源 yaml 的 `nc`（标准 1 / python 4）写成顶层键。
5. 魔改条的 `kpt_shape` 与 `flip_idx` 是顶层结构来源元数据，`ConfigParser` 忽略未知顶层键；算子契约中的 `kpt_shape` 仍在 `pose_head.params` 内，二者取值由测试钉住一致。

## 2. 引入方式与依赖

```cpp
#include "AI/neural_network/config/yolov8_pose_presets.h"
```

| 依赖项 | 类型 | 用途 |
|---|---|---|
| `<string>` | 标准库 | 字面量载体 |
| 无链接依赖 |  | `inline constexpr char[]`，任意翻译单元可用 |

## 3. 类型定义

命名空间 `AI::neural_network::yolov8::presets`。

### 3.1 `YOLOV8N_POSE_JSON`

```cpp
inline constexpr char YOLOV8N_POSE_JSON[];
```

上游 Ultralytics `yolov8-pose.yaml` 标准结构（scale n）。拓扑 38 算子 / 45 连接。

| 项目 | 取值 |
|---|---|
| `name` | `yolov8n-pose` |
| 顶层 `kpt_shape` | `[17, 3]`（上游 yaml；无 `flip_idx` 键） |
| 通道 | `[16, 32, 64, 128, 256]`（base x 0.25） |
| backbone repeats | `[1, 2, 2, 1]` |
| head repeats | `[1, 1, 1, 1]` |
| `sppf` | `in=256, out=256, kernel_size=5, mid_channels=128` |
| `detect` | `in_channels_list=[64,128,256]`、`num_classes="auto"`、`reg_max=16`、`branch_depth=3`、`reg_branch_channels=[64,64,64]`、`cls_branch_channels=[64,64,64]` |
| `pose_head` | `in_channels_list=[64,128,256]`、`strides=[8,16,32]`、`decode_folded=true`、`branch_depth=3`、`kpt_channels=51`、`kpt_shape=[17,3]`、`cbs_channels=[51,51,51] x 3` |

### 3.2 `YOLOV8N_POSE_KEYPOINT_JSON`

```cpp
inline constexpr char YOLOV8N_POSE_KEYPOINT_JSON[];
```

框选-关键点魔改变体（python 真源 `kpt_shape=[3,3]`）。拓扑 38 算子 / 45 连接，除 `pose_head` 参数外与标准条逐键一致。

| 项目 | 取值 |
|---|---|
| `name` | `yolov8n-pose-kpt` |
| 顶层 `kpt_shape` | `[3, 3]` |
| 顶层 `flip_idx` | `[0, 1, 2]` |
| 通道与 repeats | 同标准条 |
| `detect` | 同标准条（`num_classes="auto"`、`[64,64,64]` 分支通道） |
| `pose_head` | `kpt_channels=9`、`kpt_shape=[3,3]`、`cbs_channels=[16,16,9] x 3`（其余同标准条） |

`cbs_channels` 按 scale-major 展平：每尺度三层（3x3 Conv-BN-SiLU、3x3 Conv-BN-SiLU、1x1 Conv 尾），由 `c4 = max(ch[0]/4, nk)` 与 `nk = K*3` 推出：标准条 `max(16,51)=51`，魔改条 `max(16,9)=16`。魔改条通道已对照仓内真实资产 `examples/yolov8_demo/res/models/yolov8n-pose-关键点-框选/yolov8n-pose-关键点-框选.onnx` 的 `model.22.cv4.{0,1,2}.{0,1,2}` 权重形状（`[16,64,3,3]`/`[16,16,3,3]`/`[9,16,1,1]` 三尺度同构：输出通道模式相同，首层输入通道分别为 64/128/256）。

### 3.3 共享尾（两版一致）

| 段 | 内容 |
|---|---|
| `version` | `"1.0"` |
| `loss.type` | `"yolov8"` |
| `loss.params` det 键 | `assigner_type=cqglw_taa`、`behavior_rev=V1`、`beta=2`、`stage_a_score_ema=0.9`、`conflict_rule=order`、`min_pos_iou=0.2`、`denom_scope=sample`、`size_weighted_loss=1`（沿用 [yolov8_presets.md](./yolov8_presets.md) §3.3 的校准值） |
| `loss.params` kpt 键 | `loss_pose=12.0`、`loss_vis=1.0`（[../v3/loss/loss.h](../../../../../include/AI/neural_network/v3/loss/loss.h) 的 `LossWeights` 键名；取 python `configs/train.yaml` 的 `pose=12.0` 与 `kobj=1.0`） |
| `connections` | 45 条：backbone 链 19 条 + head 20 条 + `detect` 三条 + `pose_head` 三条 |

关键点布局键（`nc` / `reg_max` / `max_k` / `class_kpt_offset` / `class_kpt_channels`）由 v3 从 head spec 派生后合并，不写进尾段（`ConfigParser` 的 `loss.params` 只解析标量，不解析数组）。

## 4. 行为详解

### 4.1 层表与上游 yaml 的对应

| yaml 层号 | yaml 层 | 本预设算子 |
|---|---|---|
| 0 | Conv 64, k3 s2 | `conv_1` -> `bn_1` -> `silu_1` |
| 1 | Conv 128, k3 s2 | `conv_2` -> `bn_2` -> `silu_2` |
| 2 | C2f 128, repeats 3 | `c2f_1`（n=1, shortcut=true） |
| 3 | Conv 256, k3 s2 | `conv_3` -> `bn_3` -> `silu_3` |
| 4 | C2f 256, repeats 6 | `c2f_2`（n=2, shortcut=true） |
| 5 | Conv 512, k3 s2 | `conv_4` -> `bn_4` -> `silu_4` |
| 6 | C2f 512, repeats 6 | `c2f_3`（n=2, shortcut=true） |
| 7 | Conv 1024, k3 s2 | `conv_5` -> `bn_5` -> `silu_5` |
| 8 | C2f 1024, repeats 3 | `c2f_4`（n=1, shortcut=true） |
| 9 | SPPF 1024, k5 | `sppf` |
| 10 | Upsample nearest x2 | `up_1` |
| 11 | Concat([-1, 6]) | `concat_1`（入：`up_1`、`c2f_3`） |
| 12 | C2f 512, repeats 3 | `c2f_5`（384->128, n=1, shortcut=false） |
| 13 | Upsample nearest x2 | `up_2` |
| 14 | Concat([-1, 4]) | `concat_2`（入：`up_2`、`c2f_2`） |
| 15 | C2f 256, repeats 3 | `c2f_6`（192->64, n=1, shortcut=false） |
| 16 | Conv 256, k3 s2 | `conv_6` -> `bn_6` -> `silu_6` |
| 17 | Concat([-1, 12]) | `concat_3`（入：`silu_6`、`c2f_5`） |
| 18 | C2f 512, repeats 3 | `c2f_7`（192->128, n=1, shortcut=false） |
| 19 | Conv 512, k3 s2 | `conv_7` -> `bn_7` -> `silu_7` |
| 20 | Concat([-1, 9]) | `concat_4`（入：`silu_7`、`sppf`） |
| 21 | C2f 1024, repeats 3 | `c2f_8`（384->256, n=1, shortcut=false） |
| 22 | Pose([15,18,21], nc, kpt_shape) | `detect`（`detect_head`）+ `pose_head`，入：`c2f_6`、`c2f_7`、`c2f_8` |

注：repeats 的 yaml 原值经 depth=0.33 取整后为 backbone `[1,2,2,1]`、head `[1,1,1,1]`。Conv 在 yaml 中是 Conv-BN-SiLU 一体，本预设拆成 `conv2d`+`batch_norm`+`silu` 三个算子（与 [yolov8_presets.md](./yolov8_presets.md) 同口径）。

### 4.2 两版差异

| 项 | 标准条 | 魔改条 |
|---|---|---|
| 来源 | 上游 `yolov8-pose.yaml` | python 真源（同一 yaml + `kpt_shape` 覆盖） |
| 顶层 `kpt_shape` | `[17, 3]` | `[3, 3]` |
| 顶层 `flip_idx` | 无（上游 yaml 无此键） | `[0, 1, 2]` |
| `pose_head.kpt_channels` | `51` | `9` |
| `pose_head.kpt_shape` | `[17, 3]` | `[3, 3]` |
| `pose_head.cbs_channels` | `[51,51,51] x 3` | `[16,16,9] x 3` |
| 其余算子 / 共享尾 | 两版逐键相等 | 同左 |

### 4.3 `num_classes` 与数据集派生（D10）

两份预设的 `detect` 节点都写 `num_classes="auto"`。v3 训练器的 `read_nc_state` 接受正整数、`-1` 与字符串 `auto`（缺键也按 auto），遇 auto 时从数据集的 `class_names`（或 `DetectDataset::num_classes()`）解析类别数并回填节点参数；解析不到则确定性拒绝。因此 python 真源的 `nc=4` 与 e2e 数据集的 5 类都不固化进预设，结构键（`kpt_shape` / `flip_idx` / 层结构）仍逐键对齐来源。

### 4.4 与解析器 / v3 的接口

- 预设字符串是完整 JSON 顶层对象，含 `name`、`operators`、`version`、`loss`、`connections`（魔改条另有顶层 `kpt_shape` / `flip_idx`，标准条有顶层 `kpt_shape`），可直接传给 `ConfigParser::parse_json`。
- `ConfigParser::validate`：`pose_head` 是 v3 专属复合算子，在 v1 算子工厂注册表中不存在（`OperatorRegistry::create("pose_head")` 仍确定性失败，见 [config_parser.md](./config_parser.md) §3.3）；validate 对该类型做配置层放行，因此两条 pose 预设可通过校验。该放行只影响校验，不改变 v1 创建能力。
- v3 JSON 前端（`lower_json_config`）把 `detect_head` 与 `pose_head` 两个节点都收为图输出：有 `detect_head` 收 det，有 `pose_head` 再收 kpt（det 在前 kpt 在后）；两者参数 schema 分别为 `detect_head`（8 项；本预设只写 6 键）与 `pose_head`（7 键），见 [../v3/multitask.md](../v3/multitask.md)。
- 训练侧 `MODEL_PRESETS`（[../../../../../examples/model/train/train_presets.h](../../../../../examples/model/train/train_presets.h)）注册 `yolov8n-pose` 与 `yolov8n-pose-kpt` 两条，训练界面按名称列出。

### 4.5 测试锚点

`tests/ai/neural_network/test_pose_config.cpp`（CTest 目标 `test_pose_config`）：

| 用例 | 钉住 |
|---|---|
| `parse_and_validate_both_presets` | 两条 JSON 过 `parse_json` 与 `validate`；算子 38 / 连接 45；`loss.params` 含 `loss_pose` / `loss_vis`；v1 `create("pose_head")` 仍失败 |
| `standard_matches_upstream_yaml` | 标准条顶层 `kpt_shape=[17,3]`、无 `flip_idx`；38 算子层表与 45 连接逐条对齐上游 yaml |
| `keypoint_variant_matches_python_source` | 魔改条顶层 `kpt_shape=[3,3]`、`flip_idx=[0,1,2]`；`pose_head` 的 `kpt_channels=9` / `cbs_channels=[16,16,9] x 3`；除 `pose_head` 外算子与标准条逐键相等；loss/connections/version 共用同一尾 |
| `model_presets_register_pose` | `MODEL_PRESETS` 含 `yolov8n-pose` / `yolov8n-pose-kpt` 且指向对应预设数组，det 预设未丢 |

## 5. 完整示例

```cpp
#include <iostream>
#include "AI/neural_network/config/config_parser.h"
#include "AI/neural_network/config/yolov8_pose_presets.h"

using namespace AI::neural_network;

int main() {
    const char* presets[] = {
        yolov8::presets::YOLOV8N_POSE_JSON,
        yolov8::presets::YOLOV8N_POSE_KEYPOINT_JSON,
    };
    for (const char* text : presets) {
        auto cfg = ConfigParser::parse_json(text);
        if (!cfg.ok()) {
            std::cout << cfg.message() << "\n";
            continue;
        }
        auto v = ConfigParser::validate(cfg.value());
        std::cout << cfg.value().name
                  << " ops=" << cfg.value().operators.size()
                  << " conns=" << cfg.value().connections.size()
                  << " valid=" << (v.ok() ? 1 : 0) << "\n";
    }
    return 0;
}
```

预期输出：

```text
yolov8n-pose ops=38 conns=45 valid=1
yolov8n-pose-kpt ops=38 conns=45 valid=1
```

> 示例与真实测试同输入；`test_pose_config` 覆盖断言，示例仅演示最小调用。

## 6. 常见问题

**为什么一份 pose 预设里有 detect 与 pose_head 两个头？**
Ultralytics 的 Pose 头 = Detect 分支（cv2 box / cv3 cls）+ cv4 关键点分支。本库的 `detect_head` 只承载检测分支、`pose_head` 只承载关键点分支（见 [../v3/multitask.md](../v3/multitask.md) 与 [../operators/detect_head_operator.md](../operators/detect_head_operator.md)），det+kpt 训练需要两条分支同时存在；少了 detect 分支则没有框与类别的监督。共享尾因此同时含两类入边，最后三条指向 `pose_head`。

**为什么 `concat_3` 的第二入是 `c2f_5`、`concat_4` 的第二入是 `sppf`，和 "yolov8_presets.md" 的 det 预设不同？**
pose 预设按上游 `yolov8-pose.yaml` 的 `from` 字段逐条落盘：层 17 `Concat([-1, 12])` 的 12 是层 12 的 `C2f`（即 `c2f_5`），层 20 `Concat([-1, 9])` 的 9 是层 9 的 `SPPF`。det 预设的跳连口径见 [ultralytics_model_loading.md](../ultralytics_model_loading.md) §4.1（其与本预设不同，属各自来源口径）。`test_pose_config` 逐条钉住 pose 的连接表。

**为什么 `flip_idx` 放在 JSON 顶层而不是 `pose_head.params`？**
`flip_idx` 属于数据增强/数据集协议键（来自 python `configs/dataset.yaml`），不是网络算子参数；`pose_head` 的参数 schema 收敛为 7 个必填键（见 [../v3/multitask.md](../v3/multitask.md)），因此 `flip_idx` 与顶层 `kpt_shape` 一样只做来源元数据，`ConfigParser` 忽略未知顶层键。关键点形状的算子契约以 `pose_head.params.kpt_shape` 为准，测试同时钉两处。

**为什么 `num_classes` 写 `auto` 而不是 `nc=4`（python）或 `nc=1`（上游）？**
见 §4.3：python 真源 `nc=4` 与 e2e 数据集 5 类不同，预设由 `read_nc_state` 从数据集派生类别数；写死任一值都会在换数据集时失配。结构键（`kpt_shape`/`flip_idx`/层结构）不受该豁免影响，仍与各自来源逐键一致。

**关键点通道 51 / 9 怎么来的？**
`pose_head` 的 cv4 分支结构为 Conv(3x3)-BN-SiLU -> Conv(3x3)-BN-SiLU -> Conv(1x1)，中间通道 `c4=max(ch[0]/4, nk)`，`nk=K*3`，`ch[0]=64`。标准 K=17：nk=51，c4=`max(16,51)=51`；魔改 K=3：nk=9，c4=`max(16,9)=16`，尾层通道 = nk = 9。故 `cbs_channels` 分别为 `[51,51,51] x 3` 与 `[16,16,9] x 3`。
