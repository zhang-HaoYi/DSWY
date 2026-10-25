# yolov8_loss

> **模块文件**：`include/AI/neural_network/loss/yolov8_loss.h` + `src/AI/neural_network/loss/yolov8_loss.cpp`
> **职责**：YOLOv8 联合损失（box_weight × CIoU + cls_weight × BCE + dfl_weight × DFL），负责解析 detect head 一维输出、GT 分配、损失与解析梯度计算，经 LossRegistry 注册为 "yolov8"。
> **相关手册**：[../training/assigner.md](../training/assigner.md)、[../training/cqglw_taa_assigner.md](../training/cqglw_taa_assigner.md)、[../training/dag_trainer.md](../training/dag_trainer.md)、[../operators/detect_head_operator.md](../operators/detect_head_operator.md)

## 目录

- [1. 模块定位](#1-模块定位)
- [2. 引入方式与依赖](#2-引入方式与依赖)
- [3. 类型与配置](#3-类型与配置)
- [4. API 参考](#4-api-参考)
- [5. 行为详解](#5-行为详解)
- [6. 完整示例](#6-完整示例)
- [7. 常见问题](#7-常见问题)

## 1. 模块定位

Yolov8Loss 是检测训练的损失端，输入是 detect head 拍平的一维输出和 `[N,5]` 目标张量（`[class_id, l, t, r, b]`，画布系归一化），输出联合损失标量和解析梯度。内部组合三个子损失：CIoU（框回归）、BCE（分类）、DFL（分布聚焦），再由目标分配器（[assigner.md](../training/assigner.md)）决定哪些 anchor 是正样本。

模块有几个贯穿性的设计约定：

- 配置驱动：detect head 布局元数据（num_classes、reg_max、scale_sizes、block_order）从 setup 参数读，不硬编码架构。
- 分配器可换：`assigner_type` 经 AssignerRegistry 创建，缺省累积值 "cqglw_taa"（[cqglw_taa_assigner.md](../training/cqglw_taa_assigner.md)）。
- 值与梯度同口径（R6 约定）：报告的损失分项与解析梯度用同一套分母解析，两处不得分叉。
- 全程 mylib::result，不抛异常；分配失败的静默降级路径全部挂观测计数与告警节拍。

## 2. 引入方式与依赖

```cpp
#include "AI/neural_network/loss/yolov8_loss.h"
```

命名空间：`AI::neural_network::loss`。

| 依赖 | 用途 |
|------|------|
| `core/loss.h` | LossBase 基类（setup/compute/gradient/format_loss/serialize_config） |
| `training/assigner.h`、`training/cqglw_taa_assigner.h` | AssignerBase、AssignerResult、CQGLW 状态机 |
| `operators/`（CiouLoss/BCE/DflLoss/DetectHeadOperator） | 子损失与 dfl_decode（cpp 内） |
| `registry/AssignerRegistry`、`registry/LossRegistry` | 分配器创建、"yolov8" 类型注册 |

## 3. 类型与配置

### 3.1 setup 直读键

| 键 | 类型兼容 | 默认 | 语义 |
|----|---------|------|------|
| box_weight | double/float/int | 7.5 | CIoU 权重 |
| cls_weight | double/float/int | 0.5 | BCE 权重 |
| dfl_weight | double/float/int | 1.5 | DFL 权重 |
| cls_loss_on_negatives | bool/int/double | true | 负锚是否参与分类 BCE |
| num_classes | int | 80 | 类别通道数 |
| reg_max | int | 16 | DFL 分布宽度 |
| scale_sizes | vector\<pair\<int,int\>\> | 空（自动推断） | 各尺度 (H,W) |
| block_order | string | "cls_first" | raw 块顺序，非法值回退 cls_first |
| assigner_type | string | "cqglw_taa"（累积） | 分配器类型名 |

类型不匹配的值被 try/catch 静默忽略，保留原值。

### 3.2 透传键（键表归位 C1：按分配器 `config_keys()` 权威表过滤，累积语义）

setup 可被多次调用（DAGTrainer build 期注入 JSON loss.params、run 期覆盖注入），透传键存入 `setup_assigner_params_`，同名新值覆盖旧值，缺键保留旧值。每次 setup 都用合并结果新建并 configure 分配器。

**键表归位（2026-10-25）**：键名清单不再是本文件的硬编码数组（原 `assigner_keys[]` 29 键与 `k_map_only_keys[]` 24 键已删）——setup 重排为「读 assigner_type → 经注册表创建分配器 → 按 `assigner_->config_keys()` 过滤累积 → loss 侧 5 键读回 → configure」；`serialize_config()` 同样遍历 `config_keys()`，用键规格的 `map_only` 标志决定「由成员写出」还是「从累积 map 取（有才写）」。权威表在各分配器类内 `kKeySpecs`（[../training/assigner.md](../training/assigner.md) §4.4 接口、[../training/cqglw_taa_assigner.md](../training/cqglw_taa_assigner.md) §4.2/§8.5），本文件只透传不持有键名清单（E5）。

| 分组 | 键 |
|------|-----|
| 分配器键（按当前分配器 `config_keys()` 动态） | **cqglw_taa 臂 25 键**：topk、alpha、beta、eps、top_boost_negmax、top_boost_ema、top_boost_gtmin、boost_ema、soft_gamma、soft_floor、align_ema、falloff_boost、greedy_fallback、falloff_skip_starved_gt、monitor_interval、stage_a_score_ema、conflict_rule、min_pos_iou、size_select_gamma、select_w_geo_gamma、w_geo_boost_enable、w_geo_boost_min、w_geo_boost_qmin、boost_no_align_dilute（以上 24 键，末 5 键 = R-Geo 2026-10-19）+ **behavior_rev**（默认值版本锚，末尾追加，缺省 "V1"）；**task_aligned 臂 4 键**：topk、alpha、beta、eps（behavior_rev 不在表内 ⇒ 静默忽略不透传，见 cqglw_taa_assigner.md §5.9） |
| loss 侧键（5，解析到成员） | cls_monitor_interval、pos_cls_denom、neg_cls_denom、denom_scope、size_weighted_loss |

cqglw_taa 口径下透传白名单合计 **30 键**（25 分配器 + 5 loss 侧；task_aligned 口径 9 键）。

> 键表归位的行为差异角落（分配行为均零差异）：①「从未创建过分配器 + assigner_type 非法」的错误配置场景不再累积分配器键；② task_aligned 臂的 serialize **回显面收窄**——混杂配置（task_aligned + cqglw 专用键）的回环 JSON 不再回显 cqglw 专用键（按其 4 键表过滤，更贴「配置只属于它自己」；configure 本就忽略未知键）。

R-Geo 5 分配器键的缺省（详见 [cqglw_taa_assigner.md](../training/cqglw_taa_assigner.md)）：`select_w_geo_gamma=1.0`（开）、`w_geo_boost_enable=true`、`w_geo_boost_min=0.8`、`w_geo_boost_qmin=0.1`、`boost_no_align_dilute=true`。

loss 侧五键的合法性规则（非法值一律拒收保缺省）：

| 键 | 缺省 | 合法值 | 非法处理 |
|----|------|--------|---------|
| cls_monitor_interval | 0（关） | >=0 整数 | <0 归 0 |
| pos_cls_denom | 0（=不设） | >=0 浮点 | <0 归 0 |
| neg_cls_denom | -1（动态） | 三态：<0 动态 / 0 回退 ÷na / >0 固定 | 显式负值归 -1 |
| denom_scope | "sample" | "sample" / "batch" | 其他归 "sample" |
| size_weighted_loss | 0（关） | 0 / 1（sqrt）/ 2（area） | <0 或 >2 归 0 |

### 3.3 关键内部结构

| 名称 | 说明 |
|------|------|
| LossReportRecord | 批次日志窗口记录：box/dfl/pos/neg 原始分子、样本私有分母、num_pos、negHi、negMax |
| BatchAssignSlot | 批协议多槽分配缓存：键 = pred/target 指针+尺寸，值 = AssignerResult |
| AnomalyCadence | 告警节拍：前 3 次详细 _war、首次 _log 落盘、此后每 200 次心跳 |

## 4. API 参考

### 4.1 LossBase 接口

```cpp
Yolov8Loss();
mylib::result<void> setup(const std::map<std::string, std::any>& params) override;
mylib::result<float> compute(const Tensor& pred, const Tensor& target) override;
mylib::result<Tensor> gradient(const Tensor& pred, const Tensor& target) override;
std::string type() const override { return "yolov8"; }
std::string format_loss() const override;
std::string format_loss_batch() const override;
void reset_loss_report_window() override;
bool has_loss_report_window() const override;
mylib::result<std::string> serialize_config() const override;
```

| 方法 | 行为摘要 |
|------|---------|
| 构造 | 组装 CiouLoss/BCE/DflLoss 子损失，默认分配器 TaskAlignedAssigner |
| setup | §3.1/§3.2 全部键，末尾失效分配缓存与批协议状态，恒 success |
| compute | 见 §5.2，返回加权联合损失 |
| gradient | 解析梯度，O(matched_anchors)，要求 target 为 [N,5] |
| format_loss | 末样本语义文本 |
| format_loss_batch | 显示窗口聚合（Σ分子/Σ分母） |
| serialize_config | 配置回环 JSON（恒 success） |

### 4.2 静态工具

```cpp
static std::vector<float> compute_size_weights(
    const std::vector<float>& gt_areas, int mode);
```

尺寸加权乘子的单一源，前向与梯度两路调同一函数。mode=0 返回全 1；否则 `raw_i = (a_i > 1) ? pow(16384/a_i, mode==1 ? 0.5 : 1) : 1`，按均值 1 归一化。面积全相等时短路返回全 1（保 nGT=1 场景位级不变）。

### 4.3 批级分母两遍协议

```cpp
void begin_batch_denoms();
void set_batch_denom_ready();
```

仅 denom_scope="batch" 时使用，时序固定：

```
begin_batch_denoms()          // 批前清零 Σ 与多槽
→ pass1 逐样本 compute()      // 真实 assign 恰 1 次/样本，写槽 + 累加 Σ
→ set_batch_denom_ready()     // 开消费门
→ pass2 逐样本 gradient()     // 键匹配一次性消费槽 + 批分母，不再 assign
```

⚠️ 只读预跑收集 Σ 的任何方案都是错的：CQGLW 状态（ema/last_neg_max_/q_ema）随 assign 顺序推进，浅拷贝预跑会破坏分配器语义。两遍必须用同样的样本序做真实 assign。

### 4.4 评估只读模式与观测接口

```cpp
void set_eval_mode(bool on);
bool eval_mode() const;
const std::string& assigner_type() const;
const std::shared_ptr<training::AssignerBase>& assigner() const;
size_t assign_invoke_count() const;
const training::AssignerResult* last_train_assign() const;
size_t assigner_null_count() const;
size_t assign_fail_count() const;
size_t eval_assign_fail_count() const;
size_t zero_pos_with_gt_count() const;
size_t assign_anomaly_total() const;
const std::string& denom_scope() const;
float batch_wsum_sum() const;
float batch_num_pos_sum() const;
int cls_monitor_interval() const;
bool cls_loss_on_negatives() const;
float pos_cls_denom() const;
float neg_cls_denom() const;
int size_weighted_loss() const;
```

| 接口 | 说明 |
|------|------|
| set_eval_mode | DAGTrainer::evaluate_loss 用；只读分配经浅拷贝执行，不推进状态机、不入显示窗口 |
| last_train_assign | R2a 缓存：仅 compute 之后、紧随其后的 gradient 消费之前有效 |
| assign_invoke_count | 只计训练路径；一次 compute→gradient 记 +1 |
| 四类异常计数 | A 分配器为空、B 训练 assign 失败、B' 只读分配失败、C GT 非空零正样本；累计不复位 |
| batch_wsum_sum / batch_num_pos_sum | pass1 后可读的 Σwsum 与 Σmax(num_pos,1)；sample 口径恒 0 |

## 5. 行为详解

### 5.1 错误码对照

| 出口 | error_code | message |
|------|-----------|---------|
| compute | invalid_argument | "Yolov8Loss::compute: 空输入"（pred.size()==0） |
| gradient | invalid_argument | "Yolov8Loss::gradient: 空输入" |
| gradient | invalid_argument | "Yolov8Loss::gradient: 无法推断 scale_sizes" |
| gradient | invalid_argument | "Yolov8Loss::gradient: 需要 [N,5] 格式 target" |
| setup / serialize_config | 无 | 恒 success |

### 5.2 compute 流程

1. 空 pred 报错；`[0,5]` 空目标直接 success(0) 并入全零报告行（无 GT 样本的真实贡献是零）。
2. scale_sizes 为空时自动推断：`per_anchor = num_classes + 4*reg_max`，`total = pred.size()/per_anchor`，`input_size = round(sqrt(total*1024/21))`（≤0 取 640），尺度为 S/8、S/16、S/32 的正方形。pred 不足一个锚点时同空目标处理。⚠️ 推断假设正方形输入，非方形网络请显式传 scale_sizes。
3. target 为 `[N,5]` 走 detect 路径（compute_loss_impl）；其他形状走 MSE 兜底（按元素均方差），不入显示窗口。
4. detect 路径返回 `box_weight*bl + cls_weight*cl + dfl_weight*dl`。

### 5.3 损失计算（compute_loss_impl）

**输出解析**：按 scale_sizes 逐尺度切 cls/reg 块（`cls_size = num_classes*H*W`、`reg_size = 4*reg_max*H*W`，放不下则 break）。anchor 中心 `(w+0.5)*stride`，stride = S_px/H，S_px 取最粗尺度 H×32。reg 分布经 `DetectHeadOperator::dfl_decode` 得格单位 ltrb，乘 stride 合成绝对像素框。

**目标解析**：`[cls,l,t,r,b]` 归一化坐标乘 S_px 转像素。class_id 越界（非有限、<0、>=num_classes）的 GT 跳过并只告警一次，避免越界索引与正类监督丢失。

**GT 分配**：训练走 `assigner_->assign`，eval 走浅拷贝 `assign_readonly`。失败或分配器为空时防御性填全 -1（全负样本）与权重 1.0，同时触发异常计数与告警（前 3 次详细、每 200 次心跳）。

**三个子损失**：

| 项 | 计算 | 归一化分母 |
|----|------|-----------|
| box | 正锚 CIoU（loss = 1-CIoU）× 权重 w 求和 | wsum = Σw（钳 1e-6），batch 口径换 Σwsum_i |
| cls | 全锚 BCE（sigmoid 数值钳 ±100），正/负分开累加 | 见下表 |
| dfl | 正锚 DFL 交叉熵（目标连续位置线性插值）× w 求和 | 同 box |

**cls 分母解析（值与梯度同口径）**：

| 项 | 分母 |
|----|------|
| 正锚 | pos_cls_denom>0 用固定值；否则 max(num_pos,1)，batch 口径换 Σmax(num_pos_i,1) |
| 负锚 | neg_cls_denom 三态：<0 动态（同正锚缺省）、0 回退 cls_denom_m（neg 开=na）、>0 固定值 |

`cls_denom_m = cls_loss_on_negatives ? na : max(num_pos,1)`。曾试过 ÷target_scores_sum，单图梯度放大约 8400 倍导致验证零框，已回退，不再尝试。

### 5.4 解析梯度（compute_loss_impl_with_grad）

梯度对匹配上的锚点解析计算，复杂度 O(matched_anchors)。关键实现事实：

- CIoU 梯度（ciou_grad）2026-10-05 经中央差分四路闭合取证修正过历史错误（交集活跃条件、∂p_area、shape 项 2× 系数、alpha-iou 耦合项）。源码里"移植自旧分支生产验证"的旧注释已被标注不可信，金标是数值差分与手算。
- ltrb 转 cxcywh 反向中 d_l/d_t 的 0.5 系数符号已修正。
- DFL 反向：`d_reg[j] = d_decoded * (j - decoded) * softmax_j`；DFL 真值梯度 = softmax − 目标插值分布。
- 所有梯度出口钳 ±100，非有限置 0。

**R2a 单次分配缓存**：compute 写入、紧随其后的 gradient 复用，键为 pred/target 的 data() 指针+元素数，一次性消费（命中即失效）。刻意不用内容哈希：pred 每步变、target 跨步恒定，内容哈希会拆散或冻结状态机。batch 口径走多槽 BatchAssignSlot，键匹配消费，容忍 pass1 空 target 早退不写槽的路径。

**R2b 样本身份**：target 全量 FNV-1a 指纹，指纹变化即换样本，调用 CQGLW 的 `switch_sample_memory` 切换持久化记忆仓（容量与逐出规则见 [cqglw_taa_assigner.md](../training/cqglw_taa_assigner.md)）。同指纹副本不切换。

### 5.5 显示窗口与格式化

`format_loss()` 是末样本语义：`loss X (box= cls= dfl= pos= negHi= negMax=)`，文本与数值固定不动。批次日志要用 `format_loss_batch()`：对窗口内记录做 Σ分子/Σ分母 聚合（box=Σbox_num/Σwsum、cls=pos 与 neg 两项各自归一化后相加、total=加权和），pos/negHi/negMax 取窗口算术均值。空窗口输出全零文本（防御态），调用方先用 `has_loss_report_window()` 判空回退 format_loss()，打印后调 `reset_loss_report_window()` 清窗。

入窗点是 detect compute-only 路径的全部出口（含空 target 全零行）；gradient 两遍协议的 pass2、sample 口径的重复 compute、eval 路径一律不入窗。eval（set_eval_mode）也不入窗。

### 5.6 监控与序列化

`cls_monitor_interval > 0` 时每 N 次训练态 loss 计算打一条 `[YOLO-CLS] MONITOR`（_log 级）：健康正锚（IoU≥0.4）/低质正锚（IoU<0.4）/废负锚（高 conf>0.5 与低 IoU<0.2 两口径）三组的 t、soft、conf、BCE 均值与 neg 占比。纯观测，不参与数值。

`serialize_config()` 输出 JSON：核心六键（type/box_weight/cls_weight/dfl_weight/num_classes/reg_max）+ 运行键（cls_loss_on_negatives/block_order/assigner_type）+ 五成员键（写当前生效值）+ 分配器键（键表归位后按 `assigner_->config_keys()` 遍历，`map_only` 键从累积 map「有才写」、未知类型整键跳过；cqglw_taa 臂 25 键含 behavior_rev，键序 = 键表序）。定位是 checkpoint 配置回环，恢复后行为等价。

## 6. 完整示例

示例未在本环境编译，属源码推导。

### 6.1 基本训练步（sample 口径）

```cpp
#include "AI/neural_network/loss/yolov8_loss.h"

using namespace AI::neural_network;
using namespace AI::neural_network::loss;

float train_step(Yolov8Loss& loss, const Tensor& pred, const Tensor& target) {
    std::map<std::string, std::any> params;
    params["num_classes"] = 80;
    params["reg_max"] = 16;
    params["assigner_type"] = std::string("cqglw_taa");
    params["denom_scope"] = std::string("sample");
    loss.setup(params);  // 恒 success

    auto lv = loss.compute(pred, target);
    if (!lv.ok()) return 0.0f;
    auto g = loss.gradient(pred, target);  // 复用 R2a 缓存，不再 assign
    (void)g;
    return lv.value();
}
```

### 6.2 批级分母两遍协议

```cpp
#include "AI/neural_network/loss/yolov8_loss.h"

#include <vector>

using namespace AI::neural_network;
using namespace AI::neural_network::loss;

void train_batch(Yolov8Loss& loss,
                 const std::vector<Tensor>& preds,
                 const std::vector<Tensor>& targets) {
    std::map<std::string, std::any> params;
    params["denom_scope"] = std::string("batch");
    loss.setup(params);

    loss.begin_batch_denoms();
    for (size_t i = 0; i < preds.size(); ++i) {
        loss.compute(preds[i], targets[i]);   // pass1：assign 1 次/样本 + 累加 Σ
    }
    loss.set_batch_denom_ready();
    for (size_t i = 0; i < preds.size(); ++i) {
        loss.gradient(preds[i], targets[i]);  // pass2：消费槽与批分母，不再 assign
    }
    // 批次日志：Σ分子/Σ分母 聚合
    if (loss.has_loss_report_window()) {
        std::string line = loss.format_loss_batch();
        (void)line;
        loss.reset_loss_report_window();
    }
}
```

## 7. 常见问题

**Q：conf 置信度阴跌到全灭，从损失端怎么查？**
A：先看三类异常计数（assigner_null_count / assign_fail_count / zero_pos_with_gt_count），再查 GT 类别 id 是否越界（越界 GT 被跳过，正样本失去正类监督，源码有一次性告警）。两类问题都会让 cls 只剩负向打压。

**Q：setup 传过的分配器参数为什么下次还在？**
A：透传键是累积语义，setup 可多次调用，缺键保留旧值。要换回缺省得显式传入缺省值。唯一例外：params 显式带 `behavior_rev` 时会按该 rev 展开表播种「未显式给出」的键（陈旧值被拨回 rev 默认；显式键仍最优先）——见 [../training/cqglw_taa_assigner.md](../training/cqglw_taa_assigner.md) §5.9。

**Q：format_loss 和 format_loss_batch 为什么值不一样？**
A：前者是最后一个样本的损失，后者是窗口内 Σ分子/Σ分母 的加权聚合。批日志用后者，单样本调试用前者，两者文本格式相同。

**Q：eval 模式会污染训练状态吗？**
A：不会。set_eval_mode(true) 时分配走浅拷贝，CQGLW 的 ema/last_neg_max_/q_ema 与分配缓存、样本身份判据一律不动，也不入显示窗口。已知代价是 eval 恒 sample 口径，train/val 分母口径差异是有意保留的。

**Q：为什么不能只跑一遍 compute 收集 Σ 再算梯度？**
A：CQGLW 分配器是有状态的（ema 等随 assign 顺序推进），只读预跑会让全批样本面对批前状态，语义被破坏。唯一合法路径是两遍真实 assign，样本序严格一致。

**Q：scale_sizes 不传会怎样？**
A：按锚点总数反推正方形输入边长（`sqrt(total*1024/21)`），再均分三尺度。只对正方形输入准确，非方形网络务必显式传入。

**Q：gradient 对非 [N,5] 的 target 支持吗？**
A：不支持，直接报 invalid_argument。compute 对非多框 target 有 MSE 兜底，但那是调试用途，检测生产链 target 恒为 [N,5]。
