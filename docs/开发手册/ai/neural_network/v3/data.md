# V3 数据层（T8）—— 解析 schema、点级几何、类条件 mask、合成噪声生成器

> 范围：**只做数据层**。指标层（mAP / OKS / PCK / 混淆矩阵 / 时序稳定率 / 漏打率 / 否决率）
> **未实现**，属 T8 后半；本文件任何数字都不构成精度或安全结论（真源 §5.8 / C7）。

## 1. 模块定位与真源

- 唯一真源：`E:\文档\work_space\python\除草机-框选-关键点模型\src\keypoint_schema.py`
  （转写清单见同目录 `docs/数据集格式要求.md`；两者冲突以代码为准）。
- 本 C++ 侧**不硬编码**类别索引 / 草种数 / slot 数：`nc`、类别名、`class→slot` 映射、
  `KPT_SHAPE` 全部来自声明式配置（JSON 或 T5 `HeadSpec`）⇒ 改表零代码
  （`KptSchemaConfig` 见 include/AI/neural_network/v3/data/schema.h:77）。
- 数据层静态库 `ai_neural_network_v3_data`（src/AI/neural_network/CMakeLists.txt:296）
  只依赖 v3 IR / `multitask.h` 与 nlohmann_json；**不碰** `v3/train/**`、`v3/loss/**`（T7 冻结）、
  `v3/run/processors/**`（T6 冻结）与 v1/v2/runtime/rhi/examples。

## 2. 解析 schema（真源口径）

| 项 | 值 | 说明 |
|---|---|---|
| 行格式 | **14 字段/行** | `class_id cx cy w h` + 3×slot`(x, y, vis)`；`5 + NUM_KEYPOINTS*KEYPOINT_DIM` |
| `nc` | **4** | 0 `asparagus`（作物，只框、无关键点，slot=-1）；1/2/3 `grass_a/b/c`（各独占 slot 0/1/2） |
| `KPT_SHAPE` | **(3, 3)** | 3 个 slot × (x, y, vis)；`visibility` 本项目只用 **0 / 1** |
| 坐标 | 归一化 `[0,1]` | 落盘不写像素；像素换算见几何层 |
| `vis=0` | 坐标必须写字面量 `0.0` | `strict_zero_padding`（真源 §4.3 规则 A/B） |

内部表示：`Sample{image,width,height,instances[]}`，`Instance{class_id, box(cx,cy,w,h), kpts[slot]}`，
slot 为**全局下标**（`struct Sample` 见 include/AI/neural_network/v3/data/dataset.h:54）。

三种输入（同一 `KptSchemaConfig`、同一套校验、同一诊断结构）：

| 格式 | 入口 | 要点 |
|---|---|---|
| YOLO-Pose txt（真源落盘格式） | `parse_yolo_pose_txt`（include/AI/neural_network/v3/data/dataset.h:80） | 一行一目标；空行跳过；行号进诊断 |
| NDJSON | `parse_ndjson`（include/AI/neural_network/v3/data/dataset.h:76） | 一行一 `Sample`；字段 `image/width/height/instances[]` |
| COCO-Pose | `parse_coco_pose`（src/AI/neural_network/v3/data/dataset.cpp:385） | bbox/keypoints 像素 → 归一化；`category_id` 经 `coco_category_ids` 映射；**v=2 降级为 1**（真源 §7.3，不是降为 0） |

解析**不 fail-fast**：错误收集进 `Dataset::diagnostics`，每条带错误码 + 行号 + 实例索引 + 类别；
调用方按 `Dataset::ok()` 拒收。违规实例仍保留在内存样本里（不静默丢弃，避免「数据看起来干净」）。

## 3. 错误码（确定性前缀 V3D3）

| 码 | 含义 | 触发条件（真源对应） |
|---|---|---|
| V3D3001 | 行字段数不符 | `!= 5 + num_keypoints*3`（真源 §8.1-1） |
| V3D3002 | `class_id` 越界 | 不在 `[0, nc)` |
| V3D3003 | **跨种串通道** | 草种本类 slot 无点（漏点）/ 其余 slot 非 0；COCO `category_id` 未映射 |
| V3D3004 | `vis` 非法 | 非整数或不在 `{0,1}`（COCO 的 `v=2` 先降级则不报） |
| V3D3005 | 作物类带关键点 | 芦笋出点（红线，真源 §5.1）；COCO 作物 `v=2` 降级后同样触发 |
| V3D3006 | 关键点数 ≠ KPT_SHAPE | `kpts.size() != num_keypoints` |
| V3D3007 | 框非法 | `w/h <= 0`、框参数越界 `[0,1]` |
| V3D3008 | 坐标非法 | 越界 `[0,1]` / `vis=0` 但坐标非 0（真源 §8.2） |
| V3D3009 | 声明式配置非法 | `nc/kpt_shape/槽位/长度` 自洽失败；`HeadLayout` 不一致 |
| V3D3010 | JSON/IO 解析失败 | 非 JSON、缺 `images[]`/`instances`、文件打不开 |
| V3D3011 | slot 被多个类别占用 | 配置级跨种串通道（一个 slot 只能属一个类别） |
| V3D3012 | 几何参数非法 | src/dst ≤ 0、scale 非有限正数 |

错误码表与文本在 `data_error_code`（src/AI/neural_network/v3/data/schema.cpp:44）与
`enum class DataError`（include/AI/neural_network/v3/data/schema.h:43）；
校验入口 `validate_instance`（src/AI/neural_network/v3/data/dataset.cpp:99）。

## 4. 类条件 mask 语义（P3）

数据层 mask 宽度 = **`keypoint_dim * num_keypoints` = 3×3 = 9**，形状 `[nc, 9]`（真 schema `[4,9]`）：

- 作物类（slot=-1）：**整行 0**（结构上无关键点通道，不是运行时过滤）；
- 草种：**只在本类 slot 的三元组上为 1**，其余 slot 全 0（跨种不共享通道）；
- 实例级：本类 slot 的 `vis=0`（无标注/遮挡成桩）⇒ **整行 0**；本类 slot `vis=1` ⇒ 该三元组为 1。

两个索引口径（**T11 复核项**，用例已钉住当前行为）：

| 口径 | 入口 | 真 schema 结果 |
|---|---|---|
| 数据层（全局 slot） | `class_kpt_mask(..., MaskIndex::global_slot)`（include/AI/neural_network/v3/data/schema.h:128） | class 1/2/3 分别在 slot 0/1/2 的三元组为 1 |
| T7 消费端（类内点序号 j） | `class_relative_index`（src/AI/neural_network/v3/data/schema.cpp:441）；T7 `LossSpec::kpt_class_mask` | 每草种类内只有 1 点 ⇒ j 恒 0，mask 落在第 0 个三元组 |

- 与 T7 的等价性断言（用例 `masks_match_head_layout_and_t7`，
  tests/ai/neural_network/v3/test_data_parse.cpp:366）：用**同一通道表**构造 `LossSpec`
  （nc=4、max_k=3、`class_kpt_offset={-1,0,3,6}`、`class_kpt_channels={0,3,3,3}`）后，
  `LossSpec::kpt_class_mask()` 与数据层 `MaskIndex::class_relative` **逐元素相等（差异 0）**，
  且 `LossSpec::kpt_mask_shape()` 与数据层同为 `[4,9]`。
- 与 T5 `HeadLayout` 的口径差异：`HeadLayout::loss_mask_shape = {nc, 3*max_species_keypoints}`
  ⇒ 真 schema（每草种 1 点）给 `[4,3]`；T7 夹具口径（每草种 K=3）给 `[4,9]`。
  数据层按 `KPT_SHAPE` 槽位数取 `[4,9]`，通道表（`kpt_channels=9` / `class_kpt_channels` /
  `class_kpt_offset`）与 T5 逐项相等（`assert_layout_consistent`，
  include/AI/neural_network/v3/data/schema.h:119）。⇒ **训练适配器必须把本类 slot 三元组压缩到
  j=0**，T7 loss 才消费到同一组点；否则 grass_b/c 的点会被 loss 读到 target 的第 0 点（零）。
  该结论需 T9（训练接入）与 T11 复核，本轮未改 T7 语义。
- 实例级 mask 入口 `instance_kpt_mask`（include/AI/neural_network/v3/data/dataset.h:100，
  实现 src/AI/neural_network/v3/data/dataset.cpp:548）。

### 4.1 slot → j=0 压缩适配器（T9 前置，已实现）

训练侧不能直接把数据层 `[4,9]` 目标喂给 T7（类内点序号口径），中间必须过一次适配器：
`slot_layout_from_head_spec` / `check_layout_against_head_layout` / `build_class_targets`
（include/AI/neural_network/v3/data/target_adapter.h）。

- **压缩规则（单一公式，无 K=1/K>1 分支）**：类 c 的本类 slot 区间 = `[class_slot_base[c],
  class_slot_base[c]+K_s)`，全局 slot `base+j` 的三元组 `(x,y,vis)` 写入第 c 行 **j** 的三元组
  ⇒ 真 schema（K_s=1）grass_a/b/c 的 slot 0/1/2 全部落到各自行 **j=0**；T7 夹具（K_s=3）
  落到 j=0/1/2。
- **行宽 = `HeadLayout::loss_mask_shape[1] = 3*maxK`**：真 schema `[4,3]`、T7 夹具 `[4,9]`；
  `check_layout_against_head_layout` 断言 nc / class_kpt_offset / class_kpt_channels /
  loss_mask_shape / kpt_channels 与 T5 逐项相等（同源，不另立口径）。
- **mask 与 target 同步**：作物类整行 0；只读本类 slot（跨类 slot 有点也忽略，与解析期
  V3D3003 双防线）；实例本类 slot 全 vis=0 ⇒ 整行 0；mask 只在本行 j 三元组 vis=1 处为 1。
- **实测**（tests/ai/neural_network/v3/test_target_adapter.cpp，6/6 PASSED，日志
  `t9pre_v3_logs/test_target_adapter.out`）：真 schema 形状 `[4,3]`、三点真值
  (0.31,0.32)/(0.51,0.61)/(0.71,0.72) 落在各自 j=0；K_s=3 夹具与既有 [4,9] 口径
  **xy 差异 0 / mask 差异 0 / 与 T7 kpt_class_mask 差异 0**；跨类污染与「不压缩」两条反证
  均使真值断言翻红。
- 本适配器**不改** T7 loss 语义、**不改**数据层解析语义；真实训练接入与 T9 parity 框架仍待做。

## 5. 点级几何变换（P2）

- **letterbox**：等比缩放 + 居中 padding，返回 `ratio / pad_x / pad_y / forward / inverse`
  （`struct Letterbox` 见 include/AI/neural_network/v3/data/geometry.h:60；
  构造 `make_letterbox` 见 include/AI/neural_network/v3/data/geometry.h:74）。1280×720 → 640×640：
  `ratio=0.5`、`new=640×360`、`pad=(0,140)`。
- **水平翻转**：像素域 `x' = (W-1) - x`，入口 `flip_point_h`（include/AI/neural_network/v3/data/geometry.h:80）。
- **槽位索引不变** —— 真源 `FLIP_IDX=(0,1,2)` 恒等（每 slot 只属一个类别、单点左右近似对称），
  实现不交换 slot、不改 vis。
- **框与点同源**：框的四个角都走 `map_point`（`apply_affine` 见
  src/AI/neural_network/v3/data/geometry.cpp:104），不使用「框中心/宽高」单独公式；
  样本级入口 `apply_letterbox` / `unletterbox` / `apply_flip_h`（include/AI/neural_network/v3/data/geometry.h:89）。
- **可逆性口径**（用例实测数字，tests/ai/neural_network/v3/test_data_geometry.cpp:132）：

| 域 | 断言 | 实测 |
|---|---|---|
| 像素域 letterbox 正逆（ratio=0.5，二进制精确） | 误差 **0**（位级） | `max|err| = 0` |
| 像素域 letterbox 正逆（ratio=0.64，非精确） | `≤ 1e-9`（乘除各一次 ⇒ ≤1 ulp） | `1.14e-13` |
| 归一化域样本往返 | `≤ 1e-12`（含除以 W 的两次 double 舍入，无法位级相等） | `kpt 0 / box 2.78e-17` |
| 翻转两次（像素域整数坐标） | **位级相等** | `4/4` |
| 翻转两次（样本级） | `≤ 1e-12` + 微网格相等 | `kpt 0 / box 8.33e-17` |

- `vis=0` 的 slot 坐标按 schema 保持字面量 `(0,0)`（不参与映射），正逆对称，故不影响可逆性。
  否则变换自身会造出「vis=0 但坐标非 0」的非法样本（真源 §4.3）。

## 6. 合成噪声数据集生成器（P4）

参数 `NoiseParams`（include/AI/neural_network/v3/data/synthetic.h:31）：`num_samples`、
`min/max_instances`、`occlusion_ratio`、`overlap_ratio`、`seed`；草种数与每实例关键点数由
schema 决定（每类 1 点，配置不是 1 点 ⇒ V3D3009），不硬编码。

- **确定性**：随机数用 splitmix64（纯 uint64 位运算，`Rng` 见
  src/AI/neural_network/v3/data/synthetic.cpp:19），**不用** `std::uniform_*`（各标准库分布实现
  不同会改字节）；所有坐标先量化到 1e-6 微像素（`quantize` 见
  src/AI/neural_network/v3/data/synthetic.cpp:41），落盘 6 位小数（真源 `f"{v:.6f}"` 口径）。
  ⇒ 同 schema/参数/种子 ⇒ **同字节**；实测同种子两次 `to_ndjson` 字节相同（1448 bytes / 6 样本 /
  8 实例，合成件 SHA256=`07D676052EFB12DA113CE61C334DC82204F687A7E6093D93D37C59C4EFC8BD09`），不同种子字节不同。
- **遮挡语义**：`occlusion_ratio` = 该比例的草种实例被「遮挡到看不清主茎」⇒ **整株不标**
  （真源 §5.3：留框乱点 = 红线），不是把 vis 置 0；作物无关键点不受影响。
- **重叠语义**：`overlap_ratio` = 相邻框重叠概率；=1.0 时实测相邻框重叠 12/12。
- **落盘**：`write_noise_dataset`（include/AI/neural_network/v3/data/synthetic.h:67）写
  `<dir>/noise.ndjson` + `<dir>/metadata.json`（种子、参数、schema 版本 `V3D1`、类别表、槽位表、
  mask 形状、样本数；`noise_metadata_json` 见 src/AI/neural_network/v3/data/synthetic.cpp:159）。
- **往返一致**：写盘 → `parse_ndjson_file` 读回 ⇒ 诊断 0、样本数一致、逐样本微网格相等
  （比较用 `to_micro`/`same_on_grid`（src/AI/neural_network/v3/data/dataset.cpp:67），
  误差 0 而非容差比较）。

## 7. 测试与取证（数字）

| 目标 | 用例数 | 结果 | 日志 |
|---|---|---|---|
| `test_data_parse` | 7 | 7/7 PASSED | t8_v3_logs/test_data_parse.out |
| `test_data_geometry` | 5 | 5/5 PASSED | t8_v3_logs/test_data_geometry.out |
| ctest 回归（multitask_head_spec / train_plan / data_parse / data_geometry） | 4 | 4/4 passed | t8_v3_logs/ctest_data.txt |
| 重复运行确定性（两用例各跑 2 次） | 2×2 | exit 0 ×4；stdout **SHA256 逐字节一致**（parse `44426C1F…F17FC177` / geo `E0571BB2…2F99CE626`） | t8_v3_logs/run1_parse.out 等 |

用例覆盖：真 schema 与 T5 通道表同值（`[4,3]`/`[4,9]` 两个口径都钉住）、改表零代码（nc=3、
`kpt_shape=[2,3]`）、配置级重复 slot → V3D3011、YOLO-Pose 10 个反例逐个命中错误码（含跨种串通道
`grass_a→slot1` / `grass_b→slot0`）、多行定位（`diag.line=2 inst=1 class=2`）、NDJSON 往返、
COCO 像素→归一化 + v=2 降级后仍触发作物出点、mask 与 T7/T5 对齐、letterbox/翻转可逆性与槽位不变、
合成数据同种子同字节 + 落盘往返 + 遮挡/重叠语义。

目标追加位置：src/AI/neural_network/CMakeLists.txt:296（数据层库）、
tests/ai/neural_network/CMakeLists.txt:2681（`test_data_parse`）、
tests/ai/neural_network/CMakeLists.txt:2701（`test_data_geometry`），均为文件末尾纯追加。

### 7.1 真实 Python 数据联调（只读取证探针，非门禁）

用 C++ 解析器读取 Python 工程 `data/labels/{train,val}` 的**全部真实标注**（300 + 60 = 360 个 txt）：

| 项 | 实测 |
|---|---|
| 文件 | 360（bad=0）；诊断 **0** |
| 实例 | 904；class 0/1/2/3 = **222 / 222 / 239 / 221** |
| slot 非零 vis | slot0=222（owner grass_a 222）、slot1=239（owner grass_b 239）、slot2=221（owner grass_c 221）⇒ **跨种串通道 0** |
| 全零实例 | 222 == 作物实例 222（真源 §4.3 规则 A） |
| 结论 | `VERDICT=PASS`（exit 0） |

探针源码 `t8_v3_logs/qa_t8_real_data_probe.cpp`、输出 `t8_v3_logs/qa_real_probe.out`；
独立小工程 `t8_v3_logs/probe/CMakeLists.txt`（**不注册进 ctest**、不改仓库 CMake）。
仍未与 Python `scripts/verify_dataset_format.py` 的**诊断文本**逐条对拍（两者各自通过）。

## 8. 明确未实现 / 边界

- **指标层未实现**：mAP / OKS / PCK / 混淆矩阵 / 时序稳定率 / 漏打率 / 否决率 —— 属 T8 后半，
  本轮不做，也没有任何「精度」数字。
- **真实数据联调已做（§7.1）**：Python 工程 `data/labels` 的 360 个真实 txt 全部解析、0 诊断，
  类别计数与 slot 非零 vis 一一对应（跨种串通道 0）。残余：未与 Python `verify_dataset_format.py`
  的诊断文本逐条对拍；NDJSON 格式由本层自定（Python 工程无 `ndjson_converter` 实现可照抄）。
- **T5/T7 mask 宽度口径差异**（§4）未在 T5/T7 侧修复（T7 语义冻结），需 T9 适配器在目标构造时
  做「本类 slot → j=0」压缩，并由 T11 复核。
- 噪声数据只证明链路（真源 §5.8），不得表述为模型性能或安全结论。
