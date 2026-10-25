// yolov8_loss.h - YOLOv8 联合损失函数
// 组合 CIoU + BCE + DFL 三个子损失，通过权重系数加权求和
//
// 功能：
// - Yolov8Loss：YOLOv8 完整训练损失（box回归 + 类别分类 + 分布聚焦）
// - 通过 LossRegistry 注册为 "yolov8" 类型
// - setup() 从参数 map 读取权重配置和 detect head 元数据
// - compute() 解析 detect head 1D 输出，DFL 解码，GT 分配，计算损失
// - format_loss() 输出每个子损失的详细信息
//
// 设计约束：
// - 全程 mylib::result，不抛异常
// - 配置驱动：通过元数据理解 detect head 输出布局，不硬编码特定架构

#pragma once

#include "AI/neural_network/core/loss.h"
#include "AI/neural_network/training/assigner.h"
#include "AI/neural_network/training/cqglw_taa_assigner.h"
#include <vector>
#include <memory>
#include <utility>
#include <map>
#include <any>
#include <cstdint>

namespace AI::neural_network::loss {

// YOLOv8 联合损失：box_weight * CIoU + cls_weight * BCE + dfl_weight * DFL
class Yolov8Loss : public LossBase {
public:
    Yolov8Loss();

    // 从参数 map 读取：
    // - 权重: box_weight, cls_weight, dfl_weight
    // - detect head 元数据: num_classes, reg_max, scale_sizes (vector of {H,W})
    // - R1 解耦键: pos_cls_denom（正锚 cls 固定分母，0=不设=缺省÷num_pos 不随 neg 开关；白名单累积）
    // - neg_cls_denom: 负锚 cls 分母三态（缺省=-1=动态÷max(num_pos,1)，0=回退旧行为÷na，
    //   >0=固定值，显式负值拒收保缺省；白名单累积，与 pos_cls_denom 同款）
    // - denom_scope: 分母作用域（"sample" 缺省=每样本私有分母位级保旧，"batch"=批级
    //   共享分母须配两遍协议；非法值拒收保 sample；白名单累积，字符串键先例 block_order）
    // - size_weighted_loss: 尺寸加权损失（int，0=关缺省位级保旧 | 1=温和 sqrt |
    //   2=激进 area；枚举外 <0 或 >2 拒收保 0=关；白名单累积，白名单末键）
    mylib::result<void> setup(const std::map<std::string, std::any>& params) override;

    // 计算联合损失
    mylib::result<float> compute(const Tensor& pred, const Tensor& target) override;

    // 计算梯度（数值微分近似）
    mylib::result<Tensor> gradient(const Tensor& pred, const Tensor& target) override;

    std::string type() const override { return "yolov8"; }

    // 格式化最近一次损失值（含子损失详情）——「最后一个样本」语义，文本与数值一律不动
    std::string format_loss() const override;

    // ─── 批次日志显示窗口（仅显示口径；红线 = 零梯度影响）───
    // format_loss() 是末样本值，批次日志直接调用会把「元组=末样本」误读为批聚合；
    // 本 API 输出窗口内 Σ分子/Σ分母 的加权聚合（口径与 guard 见 .cpp 实现处注释）。
    // 入窗点 = detect compute-only 路径全部出口（含空 target 早退）；gradient
    //（两遍协议 pass2 / sample 口径每样本 compute+gradient 双调）与 eval 路径
    // 绝不入窗——否则重复计数或污染训练日志。消费方（DAGTrainer 打印后）调
    // reset_loss_report_window() 清窗。
    std::string format_loss_batch() const override;
    void reset_loss_report_window() override;
    // 窗口非空实况（打印回退判据）：批行「打印即清窗」后，同批 F3 行若再取
    // format_loss_batch 会拿到空窗全零文本 ⇒ 调用方据此回退 format_loss()。
    // 不改 format_loss_batch 空窗语义（全零文本断言锁定，属合理防御态 API 行为）。
    bool has_loss_report_window() const override;

    // 序列化配置 —— 定位 = 配置回环（checkpoint 恢复完整状态）：
    // 核心六键 + 非分母运行键（assigner_type/cls_loss_on_negatives/block_order）
    // + loss 侧 5 成员键（写当前生效值）+ 分配器键（按 assigner_->config_keys()
    // 权威表遍历，map_only 键从累积 map 有才写——键表归位 C1，本文件不持有键名清单）
    mylib::result<std::string> serialize_config() const override;

    // ─── 尺寸加权乘子（前向/梯度两路共同单一源；mode = size_weighted_loss 键值）───
    //公式（照抄勿改；两路各自从同一 res 重算，确定性同输入同输出）：
    //   mode==0 → 全 1.0f；n=len；n==0 → 空；
    //   否则 min==max 全等短路（见下）；
    //   raw_i = (a_i > 1.0f) ? powf(ref/a_i, mode==1 ? 0.5f : 1.0f) : 1.0f
    //     （ref = 16384.0f 固定参考面积 = 128²——均值归一化下 ref 绝对值抵消，
    //       取它仅令 raw 量级 O(1)；a_i ≤ 1 视作退化 GT，该锚不参与加权 raw=1）
    //   mean = Σraw / n；out_i = raw_i / mean（均值 1 归一化 ⇒ 总损失量级不变）
    // min==max 全等短路（关键）：全部面积浮点完全相等（==）时直接返回全 1.0f——
    // 保证 nGT=1 样本（全部正锚分到同一 GT、面积向量全等）开该键也逐位不变；
    // 若走除法，浮点「÷均值×均值」回除会引入 ulp 噪声，破坏单框位级不回退承诺。
    static std::vector<float> compute_size_weights(const std::vector<float>& gt_areas, int mode);

    // ─── 只读观测（测试/诊断用，不提供写入口）───
    // 累积后的请求分配器类型（配置驱动：只有显式传入 assigner_type 才改变）
    const std::string& assigner_type() const { return setup_assigner_type_; }
    // 当前生效的分配器实例（setup 每次按累积类型新建）
    const std::shared_ptr<training::AssignerBase>& assigner() const { return assigner_; }
    // 成员分配器 assign 实际调用次数（只计训练路径；只读评估的拷贝路径不计）。
    // R2a 单次分配的探针：一次 compute→gradient 配对应 +1（修复前为 +2）。
    size_t assign_invoke_count() const { return assign_invoke_count_; }
    // 最近一次训练路径 compute 写入的分配结果（R2a 缓存）；
    // 仅在 compute 之后、紧随其后的 gradient 消费之前有效，否则返回 nullptr。
    const training::AssignerResult* last_train_assign() const {
        return cache_valid_ ? &cached_assign_ : nullptr;
    }

    // ─── 分配链路可观测事件计数（累计不复位；纯观测，不改变任何分配/损失数值）───
    // 背景：分配链路存在静默降级——assigner 为空 / assign 失败时防御 resize 把全部
    // anchor 填成 -1（全负样本），该样本 cls 只剩单向打压，原先完全无告警；
    // 批次日志只显示最后一个样本的 pos，其余样本即使全负也不可见。
    // A. assigner 为空且 GT 非空（样本被静默降级为全负）
    size_t assigner_null_count() const { return assigner_null_count_; }
    // B. 训练路径 assign 返回失败（含错误信息的告警见 compute 内部）
    size_t assign_fail_count() const { return assign_fail_count_; }
    // B'. 只读评估路径（set_eval_mode(true) 的 assign_readonly）失败
    size_t eval_assign_fail_count() const { return eval_assign_fail_count_; }
    // C. GT 非空却 num_pos==0（assign 成功但零正样本 → 全负打压）。
    // 计数口径：每次观测（compute 与 gradient 各自的损失计算）计一次，
    // 即正常训练「compute→gradient」一步会对同一样本计 2 次（两条路径各自独立观测）。
    size_t zero_pos_with_gt_count() const { return zero_pos_count_; }
    // 三类事件合计（健康度探针；常态应为 0）
    size_t assign_anomaly_total() const {
        return assigner_null_count_ + assign_fail_count_ + eval_assign_fail_count_ +
               zero_pos_count_;
    }

    // ─── R2a-2：评估只读模式（DAGTrainer::evaluate_loss 用；非虚，LossBase 接口不动）───
    // 只读模式下 compute 的分配经**浅拷贝分配器**执行：分配结果照常返回，
    // 但成员分配器状态（ema_/last_neg_max_/q_ema_/q_align_）与分配缓存、
    // 样本身份判据一律不动 —— 验证/测试集不推进训练状态机。
    // eval 恒 sample 口径（denom_scope 不影响评估）：evaluate_loss 逐样本无批上下文，
    // 且 !eval_mode_ 是批分母消费门之一 —— train/val 分母口径差异已知、有意保留
    //（探针 val_loss 窗口基线因此不断）。
    void set_eval_mode(bool on) { eval_mode_ = on; }
    bool eval_mode() const { return eval_mode_; }

    // ─── 批级分母两遍协议（denom_scope="batch" 专用；非虚，先例 set_eval_mode）───
    // 【置顶硬约束（原文）】任何「只读预跑收集 Σ」方案都是错的——CQGLW 状态
    //（ema/last_neg_max_/q_ema）随 assign 顺序推进，浅拷贝预跑会让全批样本面对批前
    // 状态 ⇒ 魔改分配器语义被破坏。唯一合法路径 = 两遍真实 assign：pass1 compute
    // 收集 Σ + pass2 gradient 消费多槽缓存。
    // 时序（DAGTrainer detect 分支、denom_scope=="batch" 时调用）：
    //   begin_batch_denoms()（批前清零累积器与多槽）
    //   → pass1 逐样本 compute（真实 assign 恰 1 次/样本：写多槽 + 自动累加 Σ）
    //   → set_batch_denom_ready()（Σ 集齐，开消费门）
    //   → pass2 逐样本 gradient（按样本键一次性消费槽 + 消费批分母，不再 assign）。
    // 样本序两遍严格一致；「每样本每步恰好 1 次 assign」节拍由 assign_invoke_count /
    // R2a 探针监控。sample 口径（缺省）不进本协议，行为位级不变。
    // 批口径 =「同一分母量跨批求和」：box/dfl ÷ Σwsum_i；cls_pos 缺省 ÷ Σmax(num_pos_i,1)；
    //   cls_neg 缺省(动态) ÷ Σmax(num_pos_i,1)；既有非动态选项语义不变——neg_cls_denom=0
    //   （÷na，na 全批恒同已无剥夺）、>0 固定值、pos_cls_denom>0 固定值（scope=batch 只
    //   替换「动态的每样本分母」）。官方 target_scores_sum 口径（Σ soft×w）已由阶段③
    //   D_t 臂验证同样平坦，作为后续校准选项——此处注释备案、不实现。
    void begin_batch_denoms();
    void set_batch_denom_ready();
    // ─── 只读观测（测试/诊断用，不提供写入口）───
    // 当前分母口径（"sample" 缺省 | "batch"；setup 白名单键，非法值拒收保 sample）
    const std::string& denom_scope() const { return denom_scope_; }
    // 批累积器现值（pass1 之后可读；D 值对拍用：batch_wsum_sum=Σwsum、
    // batch_num_pos_sum=Σmax(num_pos_i,1)；sample 口径下恒 0）
    float batch_wsum_sum() const { return batch_wsum_sum_; }
    float batch_num_pos_sum() const { return batch_num_pos_sum_; }

    // ─── 只读观测（探针生效证据用，不提供写入口）───
    // cls 监控节流读回（cls_monitor_interval，0=关闭默认；白名单键累积语义）
    int cls_monitor_interval() const { return cls_monitor_interval_; }
    // 负样本 cls BCE 开关读回（cls_loss_on_negatives，默认 true）
    bool cls_loss_on_negatives() const { return cls_loss_on_negatives_; }
    // R1 正锚 cls 固定分母读回（pos_cls_denom；0=不设默认=缺省÷num_pos，不随 neg 开关
    //（2026-10-04 用户决策）；>0=正锚 cls 梯度与正值分项的固定分母。白名单键累积语义）
    float pos_cls_denom() const { return pos_cls_denom_; }
    // 负锚 cls 分母读回（neg_cls_denom，三态哨兵）：
    //   <0（缺省 -1）=未设置 → 消费时动态取 max(num_pos,1)（与 pos 同款对称，
    //     单 GT topk=13 场景恰好读出 13）；
    //   0           =回退旧行为 → 消费时取 na（cls_denom 局部变量原路径）；
    //   >0          =固定分母（如 13）。显式负值拒收保缺省（setup 读回处）。
    float neg_cls_denom() const { return neg_cls_denom_; }
    // 尺寸加权损失模式读回（size_weighted_loss，白名单键）：
    //   0=关（缺省，位级保旧）| 1=温和 sqrt | 2=激进 area（枚举外拒收保 0）
    int size_weighted_loss() const { return size_weighted_loss_; }

private:
    // 子损失
    std::shared_ptr<LossBase> ciou_loss_;
    std::shared_ptr<LossBase> bce_loss_;
    std::shared_ptr<LossBase> dfl_loss_;

    // 权重
    float box_weight_ = 7.5f;
    float cls_weight_ = 0.5f;
    float dfl_weight_ = 1.5f;

    // 负样本是否参与分类 BCE（target=0）。
    // 对齐 ultralytics v8DetectionLoss：分类损失在全部 anchor 上计算（负样本 target=0），
    // 只有 box/DFL 才限定在正样本（fg_mask）上。关掉会让冗余 anchor 的分类分数永不被压低，
    // 推理时凭随机分数越过 conf 阈值，输出其未训练 DFL 解出的大框。
    // 参与时负锚分母由 neg_cls_denom 三态控制（缺省÷max(num_pos,1)、0÷na 回退旧行为、
    // >0 固定；旧口径 ÷na 单图可收敛到完美框）；÷tss 会把 cls 梯度放大约 8400×
    // 导致验证零框（2026-09-22 实测回退）。box/DFL 仍 ÷ num_pos。
    bool cls_loss_on_negatives_ = true;

    // ─── R1：正锚 cls 独立分母（pos_cls_denom，白名单键，默认 0=不设）───
    // 拆分动机（双变量解耦）：cls_loss_on_negatives 一个开关携带两层语义——
    //   ① 负样本 cls BCE 项开/关；② 全体 cls 分母 neg?na:num_pos（正锚 d_cls=(p−t)/denom
    //      随之在 ÷na≈8400 与 ÷num_pos≈13 间切换，等价于 646× 正锚梯度增益）。
    // 两变量绑在同一键上导致归因混杂（T9 三臂消融：关负项臂 conf 冲高无法区分是
    // 「负项移除」还是「正锚梯度恢复」）。本键把正锚分母单独拆出：
    //   0（默认）→ 正锚÷max(num_pos,1)，不随 neg 开关（2026-10-04 用户决策：neg 关时
    //              与旧值同（原 neg 关→÷num_pos），neg 开时从 ÷na 改为 ÷num_pos）；
    //   >0       → 正锚 cls 解析梯度与正值分项固定分母（如 13）；
    //   <0       → 非法拒收保 0（setup 读回处）。
    // neg 项开关语义不动；负锚分母由下方 neg_cls_denom 键独立控制（缺省动态，
    // cls_denom 局部变量原历史计算保留供 0 态回退）。loss 报告值恒为分项归一化：
    // pos÷pos_cls_denom（缺省=num_pos）+ neg÷neg_cls_denom（与梯度同口径，R6 值/梯度同步约定）。
    float pos_cls_denom_ = 0.0f;

    // ─── 负锚 cls 独立分母（neg_cls_denom，白名单键，三态哨兵，默认 -1=未设置）───
    // 拆分动机（2026-10-04 pos_cls_denom 缺省改动的负锚侧失衡修复）：
    // pos_cls_denom 缺省改 ÷max(num_pos,1) 后正锚梯度被放大约 na/num_pos≈646×，
    // 而负锚仍 ÷na ⇒ 正负不对称把负锚 conf 均衡点顶到 0.2~0.3、全域 negMax
    // 几乎必然 ≥0.5 ⇒ CQGLW_TAA 阶段B（ema<0.5 才开门）永不进入。
    // 本键把负锚分母独立出来（与 pos_cls_denom 同款白名单累积语义）三态：
    //   <0（缺省 -1）→ 消费时动态 max(num_pos,1)（与 pos 对称；单 GT topk=13 恰读 13）；
    //   0            → 消费时回退旧行为 ÷na（经 cls_denom 局部变量原路径，语义不动）；
    //   >0           → 固定分母（如 13）；
    //   <0 显式值    → 非法拒收回 -1（保缺省语义，setup 读回处）。
    // cls_loss_on_negatives 开关、cls_denom 局部变量历史计算（neg?na:num_pos）均不动；
    // loss 报告值与解析梯度同口径（R6 值/梯度同步约定）：报告的 neg 分项分母 =
    // 梯度的负锚分母。pos_cls_denom=0 回退路径完全不受本键影响。
    float neg_cls_denom_ = -1.0f;

    // ─── 尺寸加权赌注：正样本 box/cls 尺寸乘子（size_weighted_loss，白名单键，默认 0=关）───
    // 背景（已定案）：尺度失配坐实——小 GT pred/GT ≥10×、大 GT <1× ⇒ 本键给正样本
    // box/cls 项乘尺寸乘子（温和版），供 demo 长跑验证；**DFL 一字不动**（用户裁决）。
    //   0（默认）=关：缺省位级保旧——key==0 干脆不调 helper（热路径零额外浮点运算），
    //              消费点 ×1.0f 按 IEEE 逐位不变；
    //   1=温和 sqrt、2=激进 area（乘子公式、ref、min==max 短路理由见 compute_size_weights）。
    // 乘子按均值 1 归一化 ⇒ 只调样本间相对权重、总损失量级不变：
    // wsum / wsum_den / pos_cls_denom / neg_cls_denom 全部不动；负样本、t=soft×w、
    // w_geo、soft、分配器零接触。枚举外（<0 或 >2）setup 读回收 0（保关）。
    int size_weighted_loss_ = 0;

    // ─── 逐锚 cls 统计监控（cls_monitor_interval，白名单键，默认 0=完全关闭）───
    // 每 N 次**训练态** loss 计算（compute_loss_impl，eval 不计——与分配器
    // monitor_interval 的成员状态口径一致）打一条 [YOLO-CLS] MONITOR（_log 级）：
    // 健康正锚(IoU≥0.4)/低质正锚(IoU<0.4)/废负锚(高conf、低iou 两口径) 三组聚合
    // t/soft/pred conf/cls BCE + pos/neg cls 总量与 neg 生效分母（neg_cls_denom 三态，
    // 与报告/梯度同口径）。纯观测：不参与任何
    // 损失/梯度计算；0 时零日志零行为变化。
    int cls_monitor_interval_ = 0;
    mutable size_t cls_monitor_count_ = 0;   // 训练态 compute 累计次数（interval>0 才递增）

    mutable bool warned_cid_mismatch_ = false;  // GT 类别 id 越界告警只发一次（防刷屏；lambda 常量捕获内需 mutable）

    // detect head 元数据（配置驱动，从网络配置提取）
    int num_classes_ = 80;
    int reg_max_ = 16;
    // 配置驱动：raw 输出块顺序（与 detect_head 的 block_order 同读，单一事实源）
    std::string block_order_ = "cls_first";     // "reg_first"|"cls_first"：raw 块顺序
    // ─── denom_scope（setup 白名单键，字符串，读回先例 block_order；累积语义）───
    // "sample"（缺省，位级=现行为：每样本私有分母）| "batch"（两遍协议，批级共享分母，
    // 见 public 批级分母两遍协议注释）。非法值拒收保 sample。
    std::string denom_scope_ = "sample";
    mutable std::vector<std::pair<int,int>> scale_sizes_;  // {(H,W)} per scale（mutable 允许 compute/gradient 自动推断）

    // 目标分配器（配置驱动：assigner_type 经 AssignerRegistry 创建，累积成员默认 cqglw_taa）
    std::shared_ptr<training::AssignerBase> assigner_;
    // 累积的分配器类型（跨 setup 调用保留）：params 里有 assigner_type 键才更新，
    // 缺键保留旧值——与白名单键 setup_assigner_params_ 的累积语义一致。
    // 配置驱动：JSON build 期设的类型不会被后续不带该键的 setup 打回内建默认。
    std::string setup_assigner_type_ = "cqglw_taa";
    // 分配器参数的**累积**结果（跨 setup 调用保留，同名键新值覆盖旧值）。
    // setup 可被多次调用（DAGTrainer::build 注入 JSON loss.params → run() 再覆盖注入），
    // 而每次都新建分配器；不累积则二次调用不带的 JSON 键（alpha/topk/eps/greedy_fallback…）
    // 会被静默丢弃。每次创建分配器后用本成员（合并后）configure。
    // 过滤口径（键表归位 C1）：分配器键按当前生效分配器 config_keys() 权威表 +
    // loss 侧 5 键（cls_monitor_interval/pos_cls_denom/neg_cls_denom/denom_scope/
    // size_weighted_loss）累积，本文件不持有分配器键名清单。
    std::map<std::string, std::any> setup_assigner_params_;

    // ─── 分配链路可观测事件计数（累计不复位；对外只读 getter 见 public）───
    // 三类静默降级事件：A 分配器为空、B assign 失败（训练/只读评估分开计）、
    // C GT 非空却零正样本。均为纯观测，不影响分配与损失数值。
    mutable size_t assigner_null_count_ = 0;      // A：assigner_ 为空且 GT 非空
    mutable size_t assign_fail_count_ = 0;        // B：训练路径 assign 返回 failure
    mutable size_t eval_assign_fail_count_ = 0;   // B'：只读评估 assign_readonly 失败
    mutable size_t zero_pos_count_ = 0;           // C：GT 非空但 num_pos==0（全负打压）

    // 每类事件的告警节拍状态（防刷屏）：前 3 次打详细 _war（含错误明细/计数），
    // 此后每 200 次打一条带累计计数的 _war 心跳，中间静默但计数照加；
    // 首次发生时额外打一条 _log 副本（用户训练日志只收 _log 级，保证落盘，仅每类一次）。
    // 不用一次性布尔：用户需要知道事件是否仍在持续发生。
    struct AnomalyCadence {
        size_t detailed = 0;   // 已发详细 _war 次数（上限 3）
        bool logged = false;   // _log 落盘副本已发（每类仅首次）
    };
    mutable AnomalyCadence cad_null_;         // A 节拍
    mutable AnomalyCadence cad_fail_;         // B 节拍
    mutable AnomalyCadence cad_eval_fail_;    // B' 节拍
    mutable AnomalyCadence cad_zero_pos_;     // C 节拍

    // 统一告警节拍（调用前对应计数器已自增，total 传自增后的累计值）。
    // what=事件名，detail=本次明细（错误信息/样本情况），仅前 3 次详细告警携带。
    void note_assign_anomaly(AnomalyCadence& cad, size_t total,
                             const char* what, const std::string& detail) const;

    // 最近一次损失值（mutable 允许 const 方法中更新）
    mutable float last_box_ = 0.0f;
    mutable float last_cls_ = 0.0f;
    mutable float last_dfl_ = 0.0f;

    // 诊断（只读，不参与反传）：区分「高置信负样本」vs「中心偏出却仍是正样本」
    mutable int last_num_pos_ = 0;
    mutable int last_num_neg_high_ = 0;   // 负样本中 sigmoid(p)≥0.5 的个数
    mutable float last_neg_max_p_ = 1.0f; // 负样本最高 sigmoid(p)

    // ─── 批次日志显示窗口（紧凑 POD；单线程窗口，与 loss 其余状态一致不加锁）───
    // 字段 = 原始分子 + 样本私有分母（不预归一化——归一化推迟到 format_loss_batch
    // 聚合时做，Σ分子/Σ分母 才是与分子/分母口径自洽的加权平均）。
    // 分母取「样本私有」值：compute 路径（pass1 / 单遍）批分母消费门未开
    //（batch_denom_active() 在 pass1 恒 false），实际消费的就是样本私有分母；
    // 批口径 Σ分母 = 样本分母之和 ⇒ 该聚合在 sample/batch 两口径下数学一致。
    struct LossReportRecord {
        float box_num;    // box 分子（本样本正锚 CIoU×w 原始和）
        float dfl_num;    // dfl 分子（正锚 DFL CE×w 原始和）
        float wsum;       // box/dfl 样本私有分母（已钳 1e-6，与消费端/批累加器同款）
        float pos_num;    // 正锚 cls BCE 原始和
        float pos_den;    // 正锚样本私有分母（pos_cls_denom>0 固定 | max(num_pos,1)）
        float neg_num;    // 负锚 cls BCE 原始和
        float neg_den;    // 负锚样本私有分母（neg_cls_denom 三态解析后的样本值）
        int   num_pos;    // 诊断：正锚数（显示 = 窗口算术均值）
        int   neg_hi;     // 诊断：负锚 p≥0.5 计数（同上）
        float neg_max;    // 诊断：负锚最高 p（同上）
    };
    mutable std::vector<LossReportRecord> report_window_;
    // 入窗（eval_mode 跳过；只允许在样本全部显示量算完后调用——内部除 vector
    // 扩容外零计算，不碰任何数值运算路径）
    void push_loss_report(const LossReportRecord& rec) const;

    // ─── R2a 分配结果缓存（单次分配：compute 写入，紧随其后的 gradient 复用）───
    // 判据 = pred/target 的 data() 指针 + 元素数：compute→gradient 之间同一
    // Tensor 对象与缓冲不变（dag_trainer 样本循环先 copy 再 compute→gradient，
    // 中间无任何写入/重建；批内两个不同样本的 target 同时存活 ⇒ 地址必不同），
    // 且缓存**一次性消费**（gradient 命中即失效，下一次 compute 必重新 assign）
    // ⇒ 状态机节拍 = 每样本每步 1 次 assign，且无跨样本/跨步假命中。
    // 刻意不用内容哈希：同图跨步 pred 内容每步都变（权重更新）、target 内容
    // 恒定 ⇒ 内容哈希要么把 compute→gradient 拆散（pred 哈希）、要么跨步假命中
    // 把状态机冻结在首次 assign（target 哈希做缓存键），两者都不可接受。
    mutable training::AssignerResult cached_assign_;
    mutable const float* cache_pred_data_ = nullptr;
    mutable size_t cache_pred_size_ = 0;
    mutable const float* cache_target_data_ = nullptr;
    mutable size_t cache_target_size_ = 0;
    mutable bool cache_valid_ = false;

    // ─── 批级分母累积器 + 多槽分配缓存（denom_scope="batch" 专用；生命周期 = 一批）───
    // 多槽：单槽（上方 R2a cached_assign_）按样本索引扩为本批槽位——pass1 compute 写槽、
    // pass2 gradient 按样本键（pred/target 指针+尺寸）一次性消费槽 ⇒ 保 R2a 单次分配语义
    //（槽按键匹配而非纯游标：compute 有空 target 早退不写槽的路径，游标会错位；键匹配
    // 对「样本序与 pass1 严格一致」的正常流等价且防御乱序）。批尾由 begin_batch_denoms
    // 清空。sample 口径不写不读（本 vector 恒空 ⇒ 旧单槽路径逐位不变）。
    struct BatchAssignSlot {
        const float* pred_data = nullptr;
        size_t pred_size = 0;
        const float* target_data = nullptr;
        size_t target_size = 0;
        training::AssignerResult res;
    };
    mutable std::vector<BatchAssignSlot> batch_slots_;
    // Σwsum_i（box/dfl 批分母）；Σmax(num_pos_i,1)（cls 动态分母批扩展）。
    // mutable：compute_loss_impl/with_grad 为 const，pass1 窗口内经 const 路径累加。
    mutable float batch_wsum_sum_ = 0.0f;
    mutable float batch_num_pos_sum_ = 0.0f;
    // 协议状态机：begin_batch_denoms 置 accumulating（compute 才累加/写槽）、
    // set_batch_denom_ready 关 accumulating 开 ready（gradient 才消费批分母）。
    bool batch_accumulating_ = false;
    bool batch_denom_ready_ = false;

    // ─── R2b 样本身份判据（target 内容 FNV-1a 指纹）───
    // pred 不能作身份：每步权重更新都改变 pred 内容（同一样本跨步内容必变），
    // 且 nb>1 时 pred_slice 循环外分配、data() 跨样本恒定（指针判据失效）。
    // target（GT 标注）是样本身份的稳定载体：同一样本跨步不变、不同样本
    // （除同内容副本外）不同 ⇒ 指纹变化 = 换样本 ⇒ 切到该样本身份自己的记忆仓
    // （R4 记忆按样本身份持久化，样本间仍完全隔离）。
    mutable uint64_t last_target_hash_ = 0;
    mutable size_t last_target_size_ = 0;
    mutable bool has_last_target_ = false;

    // 评估只读模式（set_eval_mode 切换；非 const 接口）与 assign 调用计数探针
    bool eval_mode_ = false;
    mutable size_t assign_invoke_count_ = 0;

    // R4：训练路径 assign 前调用 —— target 指纹变化（换样本）时切到该样本身份的
    // 记忆（switch_sample_memory，持久化仓：命中恢复 / 新样本新开仓；门与诊断计数
    // 保留）；同指纹（同批同内容副本、单图跨步）不切换，单图记忆跨步累积的旧行为
    // 逐位保留（活跃记忆原样不动）。
    void note_sample_identity(const float* target_data, size_t target_size) const;
    // R2a 缓存：键匹配（指针+尺寸）且有效；store 只在训练路径 compute 中调用
    bool match_assign_cache(const float* pred_data, size_t pred_size,
                            const float* target_data, size_t target_size) const;
    void store_assign_cache(const float* pred_data, size_t pred_size,
                            const float* target_data, size_t target_size,
                            const training::AssignerResult& res) const;
    // 多槽消费（denom_scope="batch" 的 pass2）：键命中 → 拷出并移除该槽（一次性，
    // 不推进分配器状态机），返回是否命中；未命中 → 调用方回退旧单槽路径/独立 assign
    bool take_batch_assign_slot(const float* pred_data, size_t pred_size,
                                const float* target_data, size_t target_size,
                                training::AssignerResult& out) const;
    // 批分母消费门：scope=batch 且 Σ 已集齐且非 eval（eval 恒 sample，见 set_eval_mode）
    bool batch_denom_active() const {
        return denom_scope_ == "batch" && batch_denom_ready_ && !eval_mode_;
    }
    // 只读评估的分配（浅拷贝 cqglw / 无状态分配器直调），结果写入 res
    void assign_readonly(const std::vector<std::pair<float, float>>& anchor_centers,
                         const std::vector<std::array<float, 4>>& pred_boxes,
                         const std::vector<std::vector<float>>& pred_scores,
                         const std::vector<training::Target>& gt_targets,
                         training::AssignerResult& res) const;

    // 内部辅助：计算联合损失（供 compute 和 gradient 共用）
    float compute_loss_impl(const float* pred_data, size_t pred_size,
                           const float* target_data, size_t target_size) const;

    // 内部辅助：计算损失 + 解析梯度（供 gradient 使用）
    float compute_loss_impl_with_grad(const float* pred_data, size_t pred_size,
                                     const float* target_data, size_t target_size,
                                     float* grad_out) const;
};

} // namespace AI::neural_network::loss
