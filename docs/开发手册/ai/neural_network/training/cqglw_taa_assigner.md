# cqglw_taa_assigner

> 模块文件：include/AI/neural_network/training/cqglw_taa_assigner.h（声明）+ src/AI/neural_network/training/cqglw_taa_assigner.cpp（实现）
> 职责：两阶段状态机目标分配器，在 Task-Aligned 候选骨架上叠加质量分层软标签、几何门控、持续质量记忆与贪心兜底。
> 交叉链接：[../README.md](../README.md)、[assigner.md](./assigner.md)、[task_aligned_assigner.md](./task_aligned_assigner.md)、[../loss/yolov8_loss.md](../loss/yolov8_loss.md)、[../registry/assigner_registry.md](../registry/assigner_registry.md)

## 目录

- [1. 模块定位](#1-模块定位)
- [2. 引入方式与依赖](#2-引入方式与依赖)
- [3. 类型定义](#3-类型定义)
- [4. API 参考](#4-api-参考)
- [5. 行为详解](#5-行为详解)
- [6. 完整示例](#6-完整示例)
- [7. 常见问题](#7-常见问题)
- [8. 基线固化（R-Geo）](#8-基线固化r-geo-2026-10-19)

## 1. 模块定位

CqglwTaaAssigner 派生自 [assigner.md](./assigner.md) 的 AssignerBase，类型名 `"cqglw_taa"`。它沿用官方 Task-Aligned 的候选与 top-k 选择骨架，再叠一套两阶段状态机：阶段A（门关）按置信度记忆选样、软标签做相对质量分层压制废框；阶段B（门开）按对齐度记忆选样、对持续高质量锚点顶升软标签。配套机制有几何门控 w_geo、负样本 falloff 权重、逐 GT 贪心兜底、按样本身份持久化的锚点记忆。

职责边界：

| 能力 | 归属 | 说明 |
|---|---|---|
| 分配算法与状态机 | 本模块 | assign 内一步完成 |
| 分配接口与结果结构 | [assigner.md](./assigner.md) | Target、AssignerResult |
| ρ² 计算 | core/ciou_geometry.h 的 ciou_center_dist2 | 与 loss 侧 CIoU 同一纯函数 |
| 记忆切仓触发 | [../loss/yolov8_loss.md](../loss/yolov8_loss.md) | 按 target 的 FNV-1a 指纹调 switch_sample_memory |
| 配置下发 | 本模块 `config_keys()` 权威键表（键表归位 C1，2026-10-25）；[../loss/yolov8_loss.md](../loss/yolov8_loss.md) 只按表透传/序列化，不再持有键名清单 | **25 键** = 24 分配器键 + behavior_rev |

⚠️ pred_boxes 的坐标口径与 [task_aligned_assigner.md](./task_aligned_assigner.md) 相同：四个值按 ltrb 边界使用（IoU、中心、面积都按角点解释），与 [assigner.md](./assigner.md) 注释的 xcycwh 口径冲突，以代码为准。

## 2. 引入方式与依赖

```cpp
#include "AI/neural_network/training/cqglw_taa_assigner.h"
```

头文件引入树：

```text
cqglw_taa_assigner.h
├── #include "AI/neural_network/training/assigner.h"   → AssignerBase / Target / AssignerResult
└── <vector> <array> <utility> <string> <map> <any> <unordered_map> <cstdint>
```

实现调用 core::ciou_center_dist2（core/ciou_geometry.h，CIoU 中心距单一事实源）与 print() 日志接口（message/print.hpp）。链接目标：静态库 `mylib_ai_neural_network`。

## 3. 类型定义

命名空间 `AI::neural_network::training`。

| 类型 | 定义位置 | 说明 |
|---|---|---|
| CqglwTaaAssigner | 本模块 | AssignerBase 派生类，默认构造 |
| AnchorMemory | 本模块私有 | 单样本记忆仓（q_ema、q_align、score_ema） |

状态成员分三组：

| 组 | 成员 | 可变性 |
|---|---|---|
| 超参 25 键 | topk_、alpha_、beta_、eps_、negmax_threshold_、ema_alpha_、gtmin_、boost_ema_、soft_gamma_、soft_floor_、align_ema_、stage_a_score_ema_、conflict_rule_、falloff_boost_、greedy_fallback_、falloff_skip_starved_gt_、monitor_interval_、min_pos_iou_、size_select_gamma_、select_w_geo_gamma_、w_geo_boost_enable_、w_geo_boost_min_、w_geo_boost_qmin_、boost_no_align_dilute_、behavior_rev_ | 经 configure 修改 |
| 状态机与记忆 | ema_、last_neg_max_、q_ema_、q_align_、score_ema_、mem_store_、current_sample_key_、has_current_key_ | mutable，assign() 为 const 也更新 |
| 诊断计数 | phase_switch_count_、phase_a_calls_、phase_b_calls_、fallback_calls_ 等 | mutable，只影响日志 |

## 4. API 参考

### 4.1 assign

```cpp
mylib::result<AssignerResult> assign(
    const std::vector<std::pair<float, float>>& anchor_centers,
    const std::vector<std::array<float, 4>>& pred_boxes,
    const std::vector<std::vector<float>>& pred_scores,
    const std::vector<Target>& gt_targets) const override;
```

参数语义与 [assigner.md](./assigner.md) §4.1 相同。输出长度 = pred_boxes.size()。本接口没有失败分支，恒返回 success。行为详见 §5。

### 4.2 configure

```cpp
void configure(const std::map<std::string, std::any>& params) override;
```

25 个键的取值与校验（非法值拒收保默认）。权威键表 = 类内 `kKeySpecs`（`config_keys()` 返回，供 loss 过滤透传与序列化回环，键序即 serialize 输出序）：

| 键 | 默认 | 值域与非法处理 |
|---|---|---|
| topk | 13 | int 或 double 截断，不校验 |
| alpha | 0.5 | float/double，不校验 |
| beta | 6.0 | 同上 |
| eps | 1e-9 | 同上 |
| top_boost_negmax | 0.5 | 开门阈值，不校验 |
| top_boost_ema | 0.9 | negMax EMA 惯性 α，不校验 |
| top_boost_gtmin | 0.5 | 阶段B 顶升门槛，不校验 |
| boost_ema | 0.9 | q_ema 惯性 β，不校验 |
| soft_gamma | 6.0 | <=0 拒收保 6.0 |
| soft_floor | 0.5 | [0,1]；0 合法（关闭下限），越界保 0.5 |
| align_ema | 0.9 | [0,1)；0 合法（关闭滑窗），越界保 0.9 |
| stage_a_score_ema | 0.0 | [0,1)；0 合法（关闭滑窗），越界保 0.0 |
| conflict_rule | "order" | 只收 "order"/"iou"（std::string 或 C 字面量），其余保 "order" |
| falloff_boost | 5.0 | >=1；1 合法（关闭），<1 保 5.0 |
| greedy_fallback | true | bool，兼容 int/double 非零即真 |
| falloff_skip_starved_gt | false | bool |
| monitor_interval | 0 | >=0；<0 保 0 |
| min_pos_iou | 0.0 | [0,1]；NaN 一并拒收保 0 |
| size_select_gamma | 0.0 | >=0；NaN 一并拒收保 0 |
| select_w_geo_gamma | 1.0 | >=0；NaN 一并拒收保 0；R-Geo 选样键 w_geo 幂次 γ；0 合法=关闭（选样键不乘 w_geo，调用点早退位级保旧）；默认 1.0=线性乘；<0 会使 w_geo^γ>1 反向放大偏心锚故拒收 |
| w_geo_boost_enable | true | bool；R-Geo 阶段B soft=1 的 w_geo 门开关，false=关闭走原 q_ema 路径（R2 消费，R1 仅接入配置） |
| w_geo_boost_min | 0.8 | [0,1]；越界拒收保 0.8；R-Geo w_geo 顶升门槛（居中程度）（R2 消费，R1 仅接入配置） |
| w_geo_boost_qmin | 0.1 | [0,1)；>=1 使路径 2 永不命中无意义，越界拒收保 0.1；R-Geo w_geo 顶升最低 q_ema（须有正样本历史）（R2 消费，R1 仅接入配置） |
| boost_no_align_dilute | true | bool；R-Geo q_ema 达标锚去 align_ratio 折损，false=保持折损（R2 消费，R1 仅接入配置） |
| behavior_rev | "V1" | 默认值版本锚（§5.9）。只收 "V1"/"V2"（std::string 或 C 字面量），缺键 = "V1"；其余值（含 "v1"/"V3"/空串/类型不符）一律拒收保 "V1"，不报错不 panic |

读取方式与 [task_aligned_assigner.md](./task_aligned_assigner.md) §4.3 相同：int/double、double/float、bool/int/double 三类 any_cast，类型不符静默忽略。缺键不动原值（唯一例外见 behavior_rev：它显式出现时按 §5.9 播种未显式键）。

### 4.3 type 与参数访问器

```cpp
std::string type() const override;   // "cqglw_taa"
```

访问器两组。超参组：topk、alpha、beta、eps、negmax_threshold、ema_alpha、gtmin、boost_ema、soft_gamma、soft_floor、align_ema、stage_a_score_ema、conflict_rule、falloff_boost、greedy_fallback、falloff_skip_starved_gt、monitor_interval、min_pos_iou、size_select_gamma、select_w_geo_gamma、w_geo_boost_enable、w_geo_boost_min、w_geo_boost_qmin、boost_no_align_dilute、behavior_rev（const std::string&，当前生效版本号）。诊断组：phase_switch_count、phase_a_calls、in_phase_b、ema_value、q_ema_at、q_align_at、score_ema_at（记忆读数，未挂载或越界返回 -1）。无失败分支。

### 4.4 switch_sample_memory

```cpp
void switch_sample_memory(uint64_t key);
```

| 参数 | 说明 |
|---|---|
| key | 样本身份，由 [../loss/yolov8_loss.md](../loss/yolov8_loss.md) 用 target 的 FNV-1a 指纹给出 |

切仓流程（与实现一致）：

1. 同 key 幂等返回，活跃记忆不动。
2. 有当前 key 时把活跃 q_ema_/q_align_/score_ema_ 移动存入 mem_store_[当前 key]，活跃向量显式清空。
3. 查 mem_store_[key]：命中则拷回活跃（该样本记忆恢复），未命中则新开仓、活跃清空（下一次 assign 因尺寸不符整列重挂全 0）。
4. 记下当前 key。条目数超过 kMaxStoredSamples（1024）时逐出 begin() 的任意条目，被逐样本下次从头积累。

### 4.5 reset_anchor_memory

```cpp
void reset_anchor_memory();
```

完全复位：清空三份活跃记忆、mem_store_ 与 key 标记。ema_/last_neg_max_（全局门，有意跨样本共享）与诊断计数不动。生产链路按样本走 switch_sample_memory，本接口留给测试与诊断。

## 5. 行为详解

### 5.1 错误码对照

| 接口 | 失败分支 |
|---|---|
| assign | 无，恒 success（含空输入） |
| configure / type / 访问器 / 记忆接口 | 无 |

### 5.2 两阶段状态机

开头（用上一轮信息）：`ema_ = ema_alpha_ * ema_ + (1-ema_alpha_) * last_neg_max_`，`phase_b = (ema_ < negmax_threshold_)`。结尾：`last_neg_max_ = 负锚点上 max_c sigmoid(logit)`，无负样本记 0.0。初值 ema_ = last_neg_max_ = 1.0，保证开局在阶段A。

| 阶段 | 选样键 | soft | 权重 w |
|---|---|---|---|
| A（门关） | score_ema_[i][j]（更新后读） | max((iou/best)^γ × best, floor×iou) | w_geo |
| B（门开） | q_align_[i]（更新后读） | 双路径：路径1 q_ema≥gtmin → 1；路径2 enable 且 w_geo≥boost_min 且 q≥boost_qmin → 1；否则 min(1, q_ema_i/gtmin) | 路径1 且 boost_no_align_dilute → w_geo（去 align_ratio 折损）；其余 w_geo × min(1, align_i/best_align_gt) |

一步滞后是刻意设计：本轮的 negMax 只影响下一轮的门状态。

### 5.3 候选与选样

候选口径（两阶段一致）：anchor 中心（anchor_centers 优先，缺失回退 pred 中点）落在 GT 内，且 IoU > 0。score = sigmoid(pred_scores[i][gt.class_id])，类别越界记 0；align = (score+eps)^α × (iou+eps)^β；best_align_gt 只由候选统计。

选样细节：

| 项 | 行为 |
|---|---|
| 每 GT 名额 | topk_ 个，按选样键降序（std::sort，不加 tiebreak） |
| min_pos_iou | 只过滤选样集成员资格（iou < 阈值的候选不进），不改 is_cand、不影响记忆更新与兜底 |
| 尺寸因子 | size_select_gamma > 0 时键乘 f = min(1, (gt_area/pred_area)^γ)，面积取绝对值，退化框 f=1；只改排序键 |
| w_geo 乘子 | select_w_geo_gamma > 0 时键再乘 w_geo^γ（geo_weight 现场算，居中锚优先入选、偏心废框更难进 topk）；0=关闭早退位级保旧；默认 1.0=线性乘；只改排序键，soft/w 消费公式不动 |
| conflict "order" | 按 GT 序号升序先到先得，已占跳过（缺省，位级保旧） |
| conflict "iou" | 每 GT 独立取 topk 允许重叠；被多 GT 选中的锚归 iou_m 最大者（严格 > 才换，平局保序号小者），随后填充结果与后续流程复用 |

### 5.4 soft 与权重

阶段A soft 的分层与下限：

```text
soft = max( (iou_i / iou_best_gt)^γ × iou_best_gt , floor × iou_i )
```

iou_best_gt 是该 GT 本轮已选正样本中的最大 IoU，兜底补入不参与基准。基准 `!(best_gt > 0)`（含 NaN）时 soft=0。最佳锚 soft = 自身 IoU，次优锚按比值幂次压沉，floor 项把可见锚的下限抬到 floor×iou，交叉点 r* = floor^(1/(γ-1))（floor=0.5、γ=6 时约 0.87）。floor=0 合法，关闭下限退化纯幂律。

阶段B soft 双路径（R-Geo R2）：

```text
路径1（原）：q_ema_i ≥ gtmin                                    → soft = 1，w = w_geo（boost_no_align_dilute 开时去 align_ratio 折损）
路径2（新）：w_geo_boost_enable 且 w_geo ≥ boost_min 且 q_ema_i ≥ boost_qmin → soft = 1，w 保持 w_geo × align_ratio
未达标：soft = min(1, q_ema_i/gtmin)，w = w_geo × align_ratio（双重折损）
```

路径1 是持续质量证明（gtmin 关闭即 gtmin ≤ eps 时恒顶，且同样享受折损豁免）；路径2 解锁「几何居中但 q_ema 差一口气」的 conf 天花板锚，qmin 门槛防纯新面孔噪声顶升。折损豁免只给路径1：路径2 虽 soft=1 但 w 保持 align_ratio 折损，防多锚满值重新引入共享特征抬升、废框塌陷变慢。

几何门控（两阶段相同）：

```text
w_geo = clamp(1 − ρ² / gt_diag², 0, 1)
```

ρ² 由 ciou_center_dist2 计算（pred 中点对 GT 中点），gt_diag² 是 GT 自身对角线平方，gt_diag² <= eps_ 时 w_geo=1。中心在 GT 内时 w_geo >= 0.75，偏出 GT 可压到 0。w_geo 依赖预测框但反向当常量（stop-gradient）。

负样本权重（第 6b 步，q_ema 更新前）：`w_neg = 1 + (k−1) × q_ema`，k=falloff_boost，用截至上一轮的 q_ema。falloff_skip_starved_gt=true 时，中心落在饥饿 GT（兜底前零正样本）内的负样本豁免，w 保持 1。正样本与兜底补入者的 w 不在此步改动。

### 5.5 贪心兜底（R3a）

正常选择后逐 GT 检查 gt_pos_count（兜底前口径）：该 GT 零正样本且 greedy_fallback 开，则在全部未占用锚点里取 IoU 最大者补入（要求 IoU > 0，全零则补不进）。补入锚 target_scores = clamp(iou,0,1)、target_weights = 1.0，min_pos_iou 不过滤兜底。每 GT 每次 assign 至多补 1 个，补完重算正负统计。

### 5.6 状态与记忆的时序（单步行为速查表）

认读这一张表就能推出单步行为，不必回溯 assign() 的语句顺序——"时间关系"列就是规格。

| 状态 | 作用域 | 写入点（assign 内） | 本次读取点 | 时间关系 |
|---|---|---|---|---|
| `ema_` | 模型全局 | 函数开头：α·ema + (1−α)·last_neg_max_ | 同一行判阶段 `phase_b = ema_ < negmax_threshold_` | 吞**上一步**的负样本收敛度 |
| `last_neg_max_` | 模型全局 | 函数结尾：负样本 max_c sigmoid（无负样本记 0） | 下一步开头的 ema_ 更新 | **滞后一步** |
| `in_phase_b_` | 诊断（阶段沿） | 阶段判定之后立即写入 | 下一步算沿 / 对外 getter | 滞后一步 |
| `q_align_` | 样本局部 | 候选矩阵算完、选样循环之前（两阶段都更新） | 同一步的阶段B 选样键 | **先写后读** |
| `score_ema_` | 样本局部 | 同上（与 q_align_ 平行，两阶段都更新） | 同一步的阶段A 选样键 | **先写后读** |
| `q_ema_`（soft） | 样本局部 | 函数结尾 | 第 3 步阶段B soft 计算 | **先读后写**：软标签用截至上一轮的记忆 |
| `q_ema_`（负样本 w） | 样本局部 | 函数结尾 | 第 6b 步负样本权重 | **先读后写**（与 soft 同款时序） |

三条硬性约定（改动前先核对）：

1. `q_ema_` 的更新必须在第 3 步 soft 与第 6b 步负样本权重**之后**。提前到 soft 之前会让"持续质量"退化成当轮质量，阶段B 顶升与 falloff 加权同时失真，而单步单测可能仍绿。
2. `q_align_`、`score_ema_` 的更新必须在选样循环**之前**；λ=0 时选样键与本轮值逐位等价（位级保旧靠数值等价实现，不靠早退分支）。
3. `ema_`、`last_neg_max_` 是**模型全局**（有意跨样本共享），`q_ema_`/`q_align_`/`score_ema_` 是**样本局部**（随 mem_store_ 切仓）；两套作用域不可混用。

公式与参数：候选 λ·旧+(1−λ)·本轮值、非候选 λ·旧（q_align_ 的"本轮值"为对各候选 GT 取最大 align）；q_ema_ 正样本（含兜底）β·旧+(1−β)·iou、非正样本 β·旧。λ=0 的滑窗关闭、β 等取值按 §4.2 的值域生效。三者尺寸不匹配（图尺寸、anchor 数或 GT 数变化）时整列重挂全 0。

### 5.7 空输入与退化路径

| 情况 | 行为 |
|---|---|
| num_gt、num_pred 或 num_classes 为 0 | 全负样本；negMax 照常更新（无负样本记 0）；q_ema/q_align/score_ema 按各自 λ 衰减或重挂；target_weights 保持全 1（不填 falloff） |
| topk_ <= 0 | 正常选择取不到人，饥饿 GT 走兜底 |
| 类别越界 | score=0，但 (0+eps)^α 非零，候选对齐度极小仍可能被选中 |
| q_ema 未挂载 | 阶段B soft 按 0 处理（路径1 拿不到顶升；路径2 还需 q≥boost_qmin，q=0 时仅 qmin=0 可命中），负样本 w 全 1 |
| 该 GT 对全部锚点 IoU=0 | 兜底补不进，保持零正样本 |

### 5.8 诊断插桩（只读）

全部日志以 `[CQGLW-TAA]` 为前缀，不参与任何选择、权重、状态机计算。

| 插桩 | 触发 | 级别 |
|---|---|---|
| 阶段切换 A→B | false→true 沿 | 首次 _log 详版，其后 _log 计数 |
| 阶段B 心跳 | 每 100 次阶段B assign | _log |
| 阶段A 废框普查 | 每 100 次阶段A assign（IoU<0.2 记废框） | _log |
| 贪心兜底 | 首次补入 _war 详版，累计跨整百再打 | _war / _log |
| 阶段B 顶升观察 | 首次出现 soft==1 的正样本 | _log 一次 |
| MONITOR 聚合 | 每 monitor_interval 次 assign 一条 | _log |

MONITOR 字段含 num_pos、IoU/soft/w_geo/t 均值、废框数、wgeo<0.25 死正样本数、GT 对角线 min/med/max、小/中/大三桶（对角线 <50、50-150、>150 像素）的 GT 数/正样本/废框/t 和、兜底补入数 fbk、pred/GT 面积比 pgrs 与六箱直方 pgrh、锚点前 5 指纹。monitor_interval=0（默认）时全部关闭，零日志零行为变化。

**实现位置（2026-10-25 外提）**：全部插桩收敛在 cpp 内的 `CqglwTaaAssigner::DiagCtx`（头文件只留前向声明），assign() 主体只保留 6 个调用点：

| 调用点 | 位置 | 职责 |
|---|---|---|
| `dg.begin()` | 函数开头（早退之前） | ① 阶段切换沿、② 阶段心跳计数、⑤ MONITOR 节流 + ⑤b 预分配 |
| `dg.note_pos()` | 第 3 步 soft 循环内 | ②b 废框普查累计 + ⑤b MONITOR 聚合（逐正样本） |
| `dg.note_fallback()` | 第 4 步兜底内 | 同两个口径（逐补入锚） |
| `dg.observe_boost()` | 第 3 步之后 | ④ 阶段B 顶升观察（首次打印） |
| `dg.report_fallback()` | 第 4 步之后 | ③ 兜底触发日志 + 累计补入计数 |
| `dg.report()` | 第 5 步之后、第 6 步之前 | ②b 整百心跳 + ⑤c MONITOR 输出 |

**对外契约（探针依赖，不得随口改动）**：

- 文本逐字节：`[CQGLW-TAA]` 各级日志的格式串、字段顺序、分隔符。
- 打印顺序：① → ② → （③ 在兜底段）④ → ②b → ⑤c 的相对次序。
- 计数器语义：`phase_switch_count()`（A→B 沿计数，B→A 不计）、`phase_a_calls()`（阶段A 每次 assign +1，reset_anchor_memory 不清）、`in_phase_b()`（上一次 assign 所处阶段）、`ema_value()`。
- 时序：②b 打的 `neg=` 是**上一轮**写下的 `last_neg_max_`（第 6 步尚未执行）。

**新增观测字段的落点**：只动 DiagCtx（成员 + note_* 内累加 + report 内格式串），assign() 主体不新增语句；既有探针需要读新字段时走 getter，不改日志格式。

### 5.9 behavior_rev：默认值版本锚

**动机（稀疏 config + 变化默认 = 静默漂移）**。一份模型 config 只记录「用户显式写的那几个键」，其余全靠库的当下默认值。外部官方模型（如 `examples/yolov8_demo/res/models/yolov8n-office-old/yolov8n-office-old_config.json`，离线脚本转换后的配对产物；官方直出的 `yolov8n-office/` 只有 `.onnx`、不带 config）的 `loss.params` 甚至整个为空；现网训练产物也只记 7 个稀疏键。库默认值一改，同一个模型文件跑出来的行为就**静默变了**，而没有任何字段记录「没说的地方用的是哪套默认」。behavior_rev 就是给这件事钉版本号。

**语义**：

| 规则 | 内容 |
|---|---|
| 缺省（E2） | `behavior_rev` 缺键 = `"V1"`；V1 = 2026-10-19 R-Geo 定稿默认（冻结）。**不得改成"缺省最新"**——那会让所有历史模型静默漂移 |
| 值域 | 只收 `"V1"`/`"V2"`（std::string 或 C 字面量）；其余（"v1"/"V3"/空串/类型不符）一律拒收保 `"V1"`，不报错不 panic |
| 优先级链（E6，高→低） | cfg.assigner_params > TrainConfig 显式 > JSON loss.params 显式键 > **behavior_rev 展开** > 模块内建默认。实现上：configure 先按 rev 展开表播种「params 未显式给出」的键，再走既有 read_* 逐键覆盖——**显式键永远赢 rev** |
| 播种时机 | **只在 behavior_rev 显式出现时播种**。缺键时不播种 ⇒ §4.2「缺键不动原值」的既有契约原样成立，且等效 rev=V1（成员内建默认即 V1 展开值）——这是 V1 位级保旧的关键：无 rev 键路径与本键引入前逐位相同 |
| 只对 cqglw_taa 生效（E7） | task_aligned 的键表无此键 ⇒ loss 键表过滤后根本不透传：静默忽略、不报错、不半生效（不进累积 map、不进序列化） |
| 选择哪个分配器不管（E8） | 默认 `assigner_type` 冻结，rev 管不到分配器选择；要动单独走显式变更，不许藏进 rev |
| 序列化回环 | behavior_rev 在 params 显式出现过才写出（map-only 有才写）；写出后 parse→setup→serialize 逐字节回环，**V2 模型存盘不丢版本**（丢版本 = 读回退 V1，最隐蔽的倒退）。缺省不写：不写即缺省 V1，回环后仍缺省 V1 |
| V2 现状（E3） | V2 为**占位未测试**：展开表与 V1 逐值相同，当前代码下 V1 与 V2 行为**逐位相同**（测试钉死）。等实验定型改值时必须同步改本节清单、§8.4 与预设置 |

**V1 展开清单**（= 成员内建默认，cpp 内 `kRevV1Entries` 一处事实源；V2 占位记录与此逐值相同）：

| 键 | V1 值 | 键 | V1 值 |
|---|---|---|---|
| topk | 13 | falloff_boost | 5.0 |
| alpha | 0.5 | greedy_fallback | true |
| beta | 6.0 | falloff_skip_starved_gt | false |
| eps | 1e-9 | monitor_interval | 0 |
| top_boost_negmax | 0.5 | stage_a_score_ema | 0.0 |
| top_boost_ema | 0.9 | conflict_rule | "order" |
| top_boost_gtmin | 0.5 | min_pos_iou | 0.0 |
| boost_ema | 0.9 | size_select_gamma | 0.0 |
| soft_gamma | 6.0 | select_w_geo_gamma | 1.0 |
| soft_floor | 0.5 | w_geo_boost_enable | true |
| align_ema | 0.9 | w_geo_boost_min / w_geo_boost_qmin / boost_no_align_dilute | 0.8 / 0.1 / true |

**rev 与 E5 键表归位的关系**：rev 需要一个"属于自己的键表"当落点——25 键权威表（`kKeySpecs`）因此归位本模块；[../loss/yolov8_loss.md](../loss/yolov8_loss.md) 只按 `config_keys()` 透传与序列化，不再持有键名清单。behavior_rev 随该表自动进白名单/回环，无需 loss 侧特判。

## 6. 完整示例

示例未在本环境编译，属源码推导。

### 6.1 配置并执行分配

```cpp
#include "AI/neural_network/training/cqglw_taa_assigner.h"

#include <any>
#include <array>
#include <map>
#include <string>
#include <utility>
#include <vector>

using AI::neural_network::training::AssignerResult;
using AI::neural_network::training::CqglwTaaAssigner;
using AI::neural_network::training::Target;

AssignerResult assign_once() {
    CqglwTaaAssigner assigner;

    std::map<std::string, std::any> cfg;
    cfg["topk"] = 10;
    cfg["soft_gamma"] = 6.0;
    cfg["soft_floor"] = 0.5;
    cfg["conflict_rule"] = std::string("iou");
    cfg["min_pos_iou"] = 0.1;
    assigner.configure(cfg);

    std::vector<std::pair<float, float>> centers = {{10.0f, 10.0f}, {30.0f, 30.0f}};
    std::vector<std::array<float, 4>> boxes = {
        {0.0f, 0.0f, 20.0f, 20.0f},   // ltrb
        {25.0f, 25.0f, 40.0f, 40.0f},
    };
    std::vector<std::vector<float>> scores = {{1.2f, -0.5f}, {0.3f, 0.8f}};
    std::vector<Target> gts = {Target{0, 0.0f, 0.0f, 22.0f, 22.0f}};

    auto result = assigner.assign(centers, boxes, scores, gts);
    return result.value();   // 恒 success
}
```

### 6.2 记忆切仓与状态观察

```cpp
#include "AI/neural_network/training/cqglw_taa_assigner.h"

#include <cstdint>

using AI::neural_network::training::CqglwTaaAssigner;

// Yolov8Loss 按 target 的 FNV-1a 指纹切换记忆仓
void on_new_sample(CqglwTaaAssigner& assigner, uint64_t target_fingerprint) {
    assigner.switch_sample_memory(target_fingerprint);
}

float observe_quality(const CqglwTaaAssigner& assigner, size_t anchor) {
    return assigner.q_ema_at(anchor);   // 未挂载/越界返回 -1
}
```

## 7. 常见问题

**Q：阶段A 和阶段B 到底差在哪？**

门由 negMax 的 EMA 决定：ema_ 降到 top_boost_negmax 以下进阶段B。阶段A 选样看置信度记忆（score_ema），软标签用相对 IoU 分层压制废框；阶段B 选样看对齐度记忆（q_align），持续质量 q_ema 达标（路径1）或几何居中且有正样本历史（路径2）的锚点软标签顶到 1。

**Q：assign 是 const，记忆怎么会变？**

状态机与记忆成员都是 mutable，const 只约束不改配置与不改输入。一步滞后语义要求调用间携带状态，这是刻意设计。

**Q：conflict_rule 用 "order" 还是 "iou"？**

"order" 是缺省且与旧版位级一致，序号小的 GT 先占锚点。"iou" 允许选择重叠、按 IoU 归属消解，重叠场景下归属更合理。两者的选择键、soft、兜底、记忆完全共用。

**Q：为什么最佳锚的 soft 不是 1？**

阶段A 的 soft 上限是该 GT 已选正样本的最大 IoU，公式表达的是"相对质量分层加线性下限"。想要 soft=1 的顶升语义要等阶段B 且 q_ema 达到 gtmin（路径1），或 w_geo 与 q_ema 同时过门槛（路径2，见 §5.4）。

**Q：记忆会跨样本串吗？**

不会。switch_sample_memory 按样本身份切仓，活跃记忆只属于当前 key，样本间隔离。容量 1024 满了逐出任意条目，被逐样本从头积累，只影响收敛速度不影响正确性。

**Q：monitor_interval 开多大合适？**

它只打诊断日志，不影响训练结果。想看聚合指标就设成几十或几百，看完设回 0 恢复零日志状态。

**Q：topk 是越大越好吗？**

不是。topk 决定每 GT 的正样本上限，过大时废框也会进正样本集，靠阶段A 的 soft 分层压梯度。配合 min_pos_iou 过滤低 IoU 候选、greedy_fallback 防饥饿 GT，三者要一起看。

## 8. 基线固化（R-Geo 2026-10-19）

> 本节固化 R-Geo 差分后的测试基线，供开发者对照与回归。R-Geo 缺省开启（`select_w_geo_gamma=1.0`、`w_geo_boost_enable=true`、`boost_no_align_dilute=true`），选样排序与阶段 B soft/w 行为相对 R-Geo 前**有意变更**。

### 8.1 测试用例数基线（2026-10-19 全量质量门实测）

| 测试 | 用例数 | 备注 |
|------|--------|------|
| `test_cqglw_taa_targeted` | **55** | A9 关路径2 专测路径1 三档 |
| `test_cqglw_taa_size_select_probe` | **9** | γ=0 臂位级保旧 |
| `test_cqglw_taa_cand_pool_probe` | **3** | 复刻已补 w_geo^γ |
| `test_assigner_multigt_dose` | **15** | |
| `test_yolov8_loss_targeted` | **38** | |
| `test_yolov8_loss_multigt_dose` | **11** | |
| `test_batch_grad_scale` | **4** | FNV 主金标 |
| `test_yolov8_soft_probe` | **2** | |
| `test_yolov8_assign_state` | **6** | |
| `test_yolov8_config` | **8** | |
| `test_assigner` | **40** | 5a/5c 关路径2 |
| `test_yolov8_loss` | **34** | hex 已重标 |
| `test_yolov8_ciou_probe` | **7** | |
| `test_cqglw_taa_churn_probe` | **10** | S2 关 R-Geo |
| `test_yolov8_e2e` | **6** | |
| **合计** | **248** | 全绿 |

### 8.2 FNV 金标（未漂移，原值有效）

| 键 | 值 | 测试 |
|----|-----|------|
| `test_batch_grad_scale` bs1_golden_checksum | **`0xf14b8c5450fc0b08`** | 检测臂 FNV（SMALL 绑定，2026-10-12 重采后 R-Geo 仍未漂） |
| `test_cqglw_taa_size_select_probe` T3 双臂互等 | 同上（γ=0 臂位级） | R-Geo 未触碰 size_select γ=0 语义 |

> 旁证：R-Geo 只改选样排序键（乘 w_geo^γ），不改分母语义、不改负锚 BCE、不改 FNV 采样路径上的梯度公式——故 FNV 主金标稳定。

### 8.3 hex 金标重标（test_yolov8_loss，选样序变更）

R-Geo 使部分锚入选序改变 → 依赖具体分配结果的 hex 基线漂移。以下为 2026-10-19 重标值：

| 用例 | 位置 | 旧值（R-Geo 前） | 新值（R-Geo 后） |
|------|------|------------------|------------------|
| `r6_neg_w1_bitwise_unchanged` | total | `41CB4D89` | **`41C81F2E`** |
| `r6_neg_w1_bitwise_unchanged` | gv[43] | `3CA0D257` | **`3C51A0B2`** |
| `neg_cls_denom_three_states` | t_zero | `41BE7475` | **`41BB3824`** |
| `neg_cls_denom_three_states` | g_zero[1] (g43) | `3B471CCE` | **`3C51A0B2`** |

**不变项（旁证「只动选样不动分母语义」）**：

| 项 | 值 | 含义 |
|----|-----|------|
| gv[0] 缺省态 | `3C9D89D9` | 不随分配锚变的采样点 |
| gv[0] neg_cls_denom=0 态 | `3B430C31` | 同上 |
| num_pos | **13** | topk=13 仍取满 |
| t_def ≠ t_zero | 区分力保持 | 三态语义未破坏 |

### 8.4 测试适配口径（开发者须知）

历史基线现在有了唯一入口：`behavior_rev=V1`（§5.9）——复现"验收时刻的默认语义"不再靠记忆罗列开关。但注意 **V1 内部仍需显式关路径 2**（E2/E3：V1 就是 R-Geo 默认开的那套，遮蔽效应是 V1 语义的一部分，下表原样保留）。

R-Geo 缺省开会对旧路径 1 金标产生遮蔽效应。新增/维护 soft 路径金标时：

| 场景 | 适配 |
|------|------|
| 专测路径 1（q_ema 三档公式） | 显式 `w_geo_boost_enable=false` |
| 专测冲突翻转 / 选样序敏感金标 | 显式 `select_w_geo_gamma=0` |
| 探针复刻 assign 选样 | 复刻键须同步乘 `pow(w_geo, select_w_geo_gamma)`（γ>0 时） |
| 回退 R-Geo 前行为 | `select_w_geo_gamma=0` + `w_geo_boost_enable=false` + `boost_no_align_dilute=false` |

### 8.5 键计数口径（防文档漂移）

| 口径 | 数值 | 说明 |
|------|------|------|
| 分配器键（本模块 `kKeySpecs` / `config_keys()`） | **25 键** | 19 键 R-Geo 前 + 5 键 R-Geo（select_w_geo_gamma / w_geo_boost_enable / w_geo_boost_min / w_geo_boost_qmin / boost_no_align_dilute）+ behavior_rev（2026-10-25 版本锚）。loss 侧透传白名单 = 分配器键表 + loss 5 键（cls_monitor_interval / pos_cls_denom / neg_cls_denom / denom_scope / size_weighted_loss），cqglw_taa 口径下即 **30 键**；task_aligned 自己的键表 = 4 键（topk/alpha/beta/eps） |
| loss 侧 5 键 | **5 键** | 不属任何分配器键表，由 yolov8_loss 显式处理（读回成员 + 序列化成员值） |
| 序列化分配器键 | 遍历 `assigner_->config_keys()` | 原硬编码 `k_map_only_keys`（24 键）已删；map_only 标志决定"由成员写"还是"从 map 取"（当前全部 map_only=true） |

> 键表归位（C1）后，键名清单的唯一事实源 = 各分配器类内 `kKeySpecs`；本节数字随表走，改表必须同步本节。

### 8.6 诊断外提（2026-10-25，零行为重构）验证基线

改动范围：assign() 内的 5 处诊断插桩（约 400 行，含 106 行 MONITOR 输出块）外提为 `DiagCtx`（§5.8）。**分配算法、配置键、状态机语句时序、日志文本一字未动**；头文件仅新增一行 `struct DiagCtx;` 前向声明。

| 项 | 结果 |
|---|---|
| 15 套件用例数 | **248 / 248 绿**，与 §8.1 逐项一致（40+55+15+10+9+3+6+38+34+4+2+11+8+7 + e2e 6） |
| FNV 主金标 | `0xf14b8c5450fc0b08` 未漂移 |
| hex 金标 | §8.3 四值原样通过（**未重标**） |
| 探针源码 | **零改动**——churn / size_select / cand_pool / soft_probe 等原文件直接编译运行 |
| MONITOR 格式串 | 外提前后逐行比对一致（唯一差异是参数表达式由 `ema_` 变 `self->ema_`） |

复跑清单（可执行文件在 `build/tests/<Config>/neural_network/`）：

```text
test_assigner test_cqglw_taa_targeted test_assigner_multigt_dose test_cqglw_taa_churn_probe
test_cqglw_taa_size_select_probe test_cqglw_taa_cand_pool_probe test_yolov8_assign_state
test_yolov8_loss_targeted test_yolov8_loss test_batch_grad_scale test_yolov8_soft_probe
test_yolov8_loss_multigt_dose test_yolov8_config test_yolov8_ciou_probe test_yolov8_e2e
```

> 已知环境噪声：进程退出阶段线程池与日志管理存在间歇竞态，`test_yolov8_e2e` 偶发**用例全绿之后**在退出时 AV（0xC0000005）。判定只看 `[  PASSED  ]` 计数与用例级结果，**退出码不作判据**。
>
> 该重构后，新增诊断字段/新探针的成本从"改 assign() 主体 4 处 + 追时序"降到"只改 DiagCtx"；同时 §5.6 的时序表替代了原来需要通读 assign() 才能复原的跨步推理。

### 8.7 behavior_rev + 键表归位（2026-10-25）验证基线

改动范围：① 键表归位（C1）——24+1 键权威表 `kKeySpecs` 归位本模块（loss 硬编码 `assigner_keys[]`/`k_map_only_keys[]` 两数组删除，`AssignerBase` 增 `config_keys()` 自述接口，TaskAlignedAssigner 同步 4 键表）；② behavior_rev 版本锚（B1，§5.9）；③ 预设显式钉 V1；④ **显式 V1 臂直建**（2026-10-25 补齐，见下「V1 位级守护口径」行）。**分配算法、日志文本、状态机语句时序一字未动**。

| 项 | 结果 |
|---|---|
| 15 套件用例数 | **263 / 263 绿** = §8.1 基线 248 + 键表归位轮 12 + 显式臂轮 3。本轮改动：`test_batch_grad_scale` 4→**5**（`bs1_golden_checksum_explicit_v1` FNV 同值）、`test_yolov8_loss` 34→**36**（`r6_neg_w1_bitwise_unchanged_explicit_v1` + `neg_cls_denom_three_states_explicit_v1` 四 hex 同值）。键表归位轮已改（不变）：`test_assigner` 48、`test_yolov8_config` 12。其余 11 套件与 §8.1 逐项一致（55/15/10/9/3/6/38/2/11/7/6） |
| FNV 主金标 | `0xf14b8c5450fc0b08` 未漂移（test_batch_grad_scale 缺省臂 + 显式 V1 臂双断言同值；mse_bs1 臂 `0x2d49d79615b0ae3d` 同绿 = 哈希机器旁证） |
| hex 金标 | §8.3 四值原样通过（**未重标**：`41C81F2E` / `3C51A0B2`×2 / `41BB3824`）——缺省臂 + 显式 V1 臂双断言同值 |
| 探针源码 | **零改动**——13 个非宿主套件原文件直接编译运行；新增用例只进 `test_assigner.cpp` / `test_yolov8_config.cpp` / `test_batch_grad_scale.cpp` / `test_yolov8_loss.cpp`（未新建测试目标、未动 CMake） |
| V1 位级守护口径 | **直接臂已建**（2026-10-25 补齐）：`test_batch_grad_scale` 显式 V1 臂 FNV 同值 + `test_yolov8_loss` 显式 V1 臂四 hex 同值 + `test_assigner` 三臂位级（缺省≡显式V1≡V2）。键表归位轮的「等价推断链」（FNV/hex 金标臂本身即缺省 rev=V1 臂）仍成立，本轮把推断升级为直接金标臂 |
| 预设行为 | `YOLOV8N_JSON`/`YOLOV8_SMALL_JSON` 共享尾加 `"behavior_rev":"V1"` 后零行为（V1 播种值 = 内建默认，位级等价已证）；e2e 6/6 绿 |

复跑清单与 §8.6 相同（可执行文件在 `build/tests/<Config>/neural_network/`）。

