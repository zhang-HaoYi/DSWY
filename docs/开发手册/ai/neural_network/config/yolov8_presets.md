# yolov8_presets

> 模块文件：声明 `include/AI/neural_network/config/yolov8_presets.h`（header-only，全部内容为内联常量字符串，无对应 `.cpp`）
> 职责：两份拓扑同构的 YOLOv8 预设网络配置 JSON 字面量（官方 yolov8n 参数版与库内窄通道快速版）。
> 交叉链接：[README.md](../README.md) ｜ 相邻模块：[config_parser.md](./config_parser.md)、[../operators/detect_head_operator.md](../operators/detect_head_operator.md)、[../loss/yolov8_loss.md](../loss/yolov8_loss.md)、pose 同族预设 [yolov8_pose_presets.md](./yolov8_pose_presets.md)

- [1. 模块定位](#1-模块定位)
- [2. 引入方式与依赖](#2-引入方式与依赖)
- [3. 类型定义](#3-类型定义)
- [4. 行为详解](#4-行为详解)
- [5. 完整示例](#5-完整示例)
- [6. 常见问题](#6-常见问题)

## 1. 模块定位

预设把 YOLOv8 的 backbone + PANet head 拓扑固化成可直接喂给 `ConfigParser::parse_json` 的 JSON 字面量，省去手写 37 个算子与 42 条连接。两份预设拓扑逐点对应，只有通道类参数不同。

| 与相邻模块的关系 | 说明 |
|---|---|
| [config_parser.md](./config_parser.md) | 预设字符串是 `parse_json` 的输入 |
| [../operators/detect_head_operator.md](../operators/detect_head_operator.md) | `detect_head` 算子参数（`in_channels_list`、`reg_max` 等）在此预设 |
| [../loss/yolov8_loss.md](../loss/yolov8_loss.md) | 共享尾的 `loss.params` 由 `Yolov8Loss::setup` 与分配器消费 |
| [../runtime/dag_builder.md](../runtime/dag_builder.md) | `connections` 构建 DAG；`conv→bn→silu` 叶子链可被融合 pass 折叠 |

设计要点：

1. 架构对齐 Ultralytics `cfg/models/v8/yolov8.yaml`：Backbone `Conv(down) → C2f × 4 → SPPF`，Head `Upsample→Concat→C2f × 2 + Conv(down)→Concat→C2f × 2 → Detect`。
2. 两版共享尾（`version` + `loss` + `connections`）用宏字面量加相邻字符串字面量在编译期拼接，物理只存一份；宏用完立即 `#undef`，不泄漏到包含方。
3. s/m/l/x 档自提交 `3af14c5a` 起不再提供，只保留注释里的历史通道参考。

## 2. 引入方式与依赖

```cpp
#include "AI/neural_network/config/yolov8_presets.h"
```

| 依赖项 | 类型 | 用途 |
|---|---|---|
| `<string>` | 标准库 | 字面量载体 |
| 无链接依赖 |  | `inline constexpr char[]`，任意翻译单元可用 |

## 3. 类型定义

命名空间 `AI::neural_network::yolov8::presets`。

### 3.1 `YOLOV8N_JSON`

```cpp
inline constexpr char YOLOV8N_JSON[];
```

官方 Ultralytics yolov8n 真实参数版（w=0.25、d=0.33）。拓扑 37 算子 / 42 连接。

| 项目 | 取值 |
|---|---|
| 通道 | `[16, 32, 64, 128, 256]`（base × 0.25） |
| backbone repeats | `[1, 2, 2, 1]` |
| head repeats | `[1, 1, 1, 1]` |
| `sppf` | `in=256, out=256, kernel_size=5, mid_channels=128`（官方 SPPF 中间通道 c/2） |
| `detect` | `in_channels_list=[64,128,256]`、`reg_max=16`、`branch_depth=3`、`reg_branch_channels=[64,64,64]`、`cls_branch_channels=[64,64,64]` |

通道与重复数已对照仓内 `tests/ai/demo/yolov8/res/models/models/yolov8n/yolov8n.onnx` 层表核实（c2f `n=[1,2,2,1]` 与 `[1,1,1,1]`，通道 16 到 256）。

### 3.2 `YOLOV8_SMALL_JSON`

```cpp
inline constexpr char YOLOV8_SMALL_JSON[];
```

库内窄通道快速版（原 `YOLOV8N_JSON` 内容原样保留，符号改名）。

| 项目 | 取值 |
|---|---|
| 通道 | `[4, 8, 16, 32, 64]`（base × 0.0625） |
| repeats | 全为 2（库内历史取值） |
| `sppf` | `in=64, out=64, kernel_size=5`（无 `mid_channels`，走算子默认） |
| `detect` | `in_channels_list=[16,32,64]`、`reg_max=16`（无 `branch_depth` 与分支通道覆盖，走默认） |

### 3.3 共享尾（两版一致）

| 段 | 内容 |
|---|---|
| `version` | `"1.0"` |
| `loss` | `{"type": "yolov8", "params": {"assigner_type": "cqglw_taa", "behavior_rev": "V1", "beta": 2, "stage_a_score_ema": 0.9, "conflict_rule": "order", "min_pos_iou": 0.2, "denom_scope": "sample", "size_weighted_loss": 1}}` |
| `connections` | 42 条连接，含 backbone 链 19 条与 head 23 条 |

loss 参数注释（预设校准结论）：

| 参数 | 预设值 | 说明 |
|---|---|---|
| `assigner_type` | `cqglw_taa` | 经 [../registry/assigner_registry.md](../registry/assigner_registry.md) 下发分配器 `configure` |
| `behavior_rev` | `"V1"` | **语义锚点**（2026-10-25）：钉"没说的地方用哪套默认"= 2026-10-19 R-Geo 定稿默认，见 [../training/cqglw_taa_assigner.md](../training/cqglw_taa_assigner.md) §5.9。改任何分配器默认值前先确认验收结论属于哪个 rev；V1 与库内建默认逐值相同，本键是零行为纯锚点 |
| `beta` | `2` | 分配器模块默认 6，预设校准为 2，减缓阶段 B 换人 |
| `stage_a_score_ema` | `0.9` | 缺省 0 = 关；阶段 A 选样键 EMA |
| `conflict_rule` | `"order"` | 缺省 `order`（序号先到先得）；`iou` 为诊断臂 |
| `min_pos_iou` | `0.2` | 缺省 0 = 关；阶段 B 质量门槛 |
| `denom_scope` | `"sample"` | 缺省 `sample`（位级保旧）；`batch` 为批级共享分母两遍协议 |
| `size_weighted_loss` | `1` | 缺省 0 = 关（位级保旧）；1 温和 sqrt 尺寸加权，2 激进 area |

未预置的键 `size_select_gamma`（缺省不配 = 0 关闭）可在 `loss.params` 中按需添加，经白名单透传分配器 `configure`。键名权威表（键表归位 C1，2026-10-25）= 各分配器类内 `kKeySpecs`：cqglw_taa **25 键**（24 分配器键 + `behavior_rev`）+ loss 侧 5 键（cls_monitor_interval / pos_cls_denom / neg_cls_denom / denom_scope / size_weighted_loss），cqglw 口径透传白名单即 30 键；`yolov8_loss.cpp` 只按 `config_keys()` 透传/序列化，不再持有键名清单。

> ⚠️ 预设三键 `stage_a_score_ema`、`min_pos_iou`、`size_weighted_loss` 是 demo 长跑验收口径，改任一值即离开该口径。

## 4. 行为详解

### 4.1 拓扑结构（两版同构）

| 段 | 节点（顺序） |
|---|---|
| backbone | `conv_1→bn_1→silu_1→conv_2→bn_2→silu_2→c2f_1→conv_3→bn_3→silu_3→c2f_2→conv_4→bn_4→silu_4→c2f_3→conv_5→bn_5→silu_5→c2f_4→sppf` |
| head 上采样支路 | `sppf→up_1→concat_1（与 c2f_3 拼接）→c2f_5→up_2→concat_2（与 c2f_2 拼接）→c2f_6` |
| head 下采样支路 | `c2f_6→conv_6→bn_6→silu_6→concat_3（与 c2f_3 拼接）→c2f_7→conv_7→bn_7→silu_7→concat_4（与 c2f_4 拼接）→c2f_8` |
| detect | `c2f_6`、`c2f_7`、`c2f_8` 三尺度汇入 `detect` |

`concat` 的 `dim=1`（通道维）。`upsample` 为 `scale_factor=2, mode=nearest`。`c2f` 的 `shortcut` 在 backbone 段为 `true`，head 段为 `false`。

### 4.2 字符串拼接机制

`MYLIB_YOLOV8_SHARED_TAIL` 是宏（相邻字符串字面量拼接只对字面量生效，故不用 `constexpr` 变量）。两份预设 `R"(...)" MYLIB_YOLOV8_SHARED_TAIL` 在编译期拼成完整 JSON，宏随后 `#undef`。包含方拿不到该宏。

### 4.3 与解析器的接口

预设字符串是完整 JSON 顶层对象，含 `name`（`yolov8n` / `small`）、`operators`、`version`、`loss`、`connections`，可直接传给 `ConfigParser::parse_json`。`num_classes` 预设为字符串 `"auto"`，由 [../operators/detect_head_operator.md](../operators/detect_head_operator.md) 解析语义。

## 5. 完整示例

```cpp
#include <iostream>
#include "AI/neural_network/config/yolov8_presets.h"
#include "AI/neural_network/config/config_parser.h"

using namespace AI::neural_network;

int main() {
    // ① 用官方 yolov8n 预设解析网络配置
    auto cfg = ConfigParser::parse_json(yolov8::presets::YOLOV8N_JSON);
    if (!cfg.ok()) {
        std::cout << cfg.message() << "\n";
        return 1;
    }

    // ② 查看规模
    std::cout << cfg.value().name << " ops=" << cfg.value().operators.size()
              << " conns=" << cfg.value().connections.size() << "\n";

    // ③ 校验（dense 等内置注册完成后）
    auto v = ConfigParser::validate(cfg.value());
    std::cout << (v.ok() ? "valid" : v.message()) << "\n";

    // ④ 窄通道快速版
    auto small = ConfigParser::parse_json(yolov8::presets::YOLOV8_SMALL_JSON);
    std::cout << small.value().name << " ops=" << small.value().operators.size() << "\n";
    return 0;
}
```

预期输出：

```text
yolov8n ops=37 conns=42
valid
small ops=37
```

> 示例未在本环境编译，属源码推导。

## 6. 常见问题

**为什么预设里每个 conv 后面还有独立的 `batch_norm`、`silu` 节点？**
预设描述的是原始算子链。`NetworkConfig::operator_fusion` 默认开启时，[../runtime/dag_builder.md](../runtime/dag_builder.md) 的融合 pass 会把 `conv2d→batch_norm→silu` 叶子链折叠成 `conv_bn_silu`，配置无需改动。

**s/m/l/x 预设去哪了？**
自提交 `3af14c5a` 起不再提供，头文件注释保留了历史通道参考（s: `[8,16,32,64,128]`，m: `[12,24,48,96,192]`，l: `[16,32,64,128,256]`，x: `[20,40,80,160,320]`）。需要时按同拓扑改通道参数自行构造。

**`YOLOV8_SMALL_JSON` 的 `sppf` 为什么没有 `mid_channels`？**
窄通道版沿用库内历史参数，中间通道走 [../operators/sppf_operator.md](../operators/sppf_operator.md) 的默认推导；官方版显式写 128（c/2）以对齐 Ultralytics。
