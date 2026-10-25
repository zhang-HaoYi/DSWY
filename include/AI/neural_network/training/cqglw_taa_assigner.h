// cqglw_taa_assigner.h - CQGLW_TAA 两阶段状态机目标分配器
// 在官方 Task-Aligned 候选/选择骨架上引入两阶段状态机：
//   阶段A（门关）：按 GT 类置信度选 topk（选样键不变，废框照样进得来），
//                  但 soft 改**相对质量分层 IoU**（(iou/best)^γ×best）——废框与次优
//                  样本被幂次压沉拿不到梯度，正样本总质量回落（自然退化）；
//   阶段B（门开）：negMax EMA 降下来后引入对齐得分 align 做 Top-K 选择与损失加权，
//                  并对**持续高质量**（per-anchor q_ema ≥ gtmin，路径1）或**几何居中且
//                  有正样本历史**（w_geo ≥ boost_min 且 q ≥ boost_qmin，路径2，R-Geo R2）
//                  的锚点做置信度顶升。
//
// ─── 状态机（assign() 为 const，mutable 成员沿用旧 top_boost 的一步滞后语义）───
//   成员：ema_ = 1.0、last_neg_max_ = 1.0（初值 1.0 = 门关，保护前期训练）。
//   assign() 开头：ema_ = α·ema_ + (1-α)·last_neg_max_（α = top_boost_ema）；
//                  phase_b = (ema_ < top_boost_negmax)。
//   assign() 结尾：last_neg_max_ = 所有未分配（负）anchor 的 max_c sigmoid(pred_logit)；
//                  无负样本时 = 0.0。
//
// ─── 候选（两阶段相同，对齐官方 select_candidates_in_gts）───
//   anchor 网格中心（anchor_centers[i]，缺省回退 pred_box 中心）∈ GT 且 IoU>0。
//   对每个候选：
//     score = sigmoid(pred_scores[i][gt_class])
//     align = (score+eps)^α · (iou+eps)^β        （α=0.5, β=6.0, eps=1e-9）
//   per-GT 统计 best_align_gt（候选中最大 align；仅 in_gt 候选参与统计）。
// ─── 选择（每 GT 按分降序取 topk；不加 tiebreak）───
//   选样键：
//   阶段A：score_ema_[i][j]（A2 滑窗记忆，键 stage_a_score_ema λ 缺省 0 = 关闭 →
//     与本轮 score 逐位等价，现行为位级保旧；**更新后读**——先算 score 矩阵、
//     进 EMA 再选样；soft/w/box 消费仍全部用本轮原始 score，只改排序键）。
//   阶段B：**q_align 滑窗对齐记忆** 降序（R6 特性 A——不再是本轮 align）。
//   尺寸因子（size_select_gamma，R1；缺省 0 = 关闭位级保旧）：两阶段选样键再乘
//     f = min(1, (gt_area/pred_area)^γ)——per-(anchor,GT) 对，在每 GT 的选样循环内
//     乘（阶段B 键 q_align 虽是 per-anchor，f 依赖 (pred_i, gt_j) 对故仍在 GT 循环内
//     乘）；**只改 S4 排序**，不动成员资格（S1-S3）、贪心兜底、记忆状态机、
//     w_geo/soft/t、min_pos_iou 过滤；γ≤0 调用点早退 ⇒ 热路径零运算。
//   选样键 w_geo 乘子（select_w_geo_gamma，R-Geo；默认 1.0 = 线性乘）：上述键
//     再 × w_geo^γ（w_geo 现场算，geo_weight 单源）——居中锚优先入选、偏心废框
//     更难进 topk；0 = 关闭（调用点早退，不调 geo_weight/pow 位级保旧）；
//     同样**只改 S4 排序**，soft/w 消费公式不动。
//   冲突归属（键 conflict_rule，缺省 "order"）：
//     "order"：已分配跳过（序号小的 GT 先到先得——现行为，位级保旧）；
//     "iou"：每 GT 独立按选样键取 topk（不做已占跳过，允许集合重叠），被 ≥2 个
//       GT 选中的锚归属 = iou_m[i][j] 最大者（严格 > 才换，平局保序号小者——
//       对齐官方 torch.max 首见语义）；仅 1 个 GT 选中的锚归属它；随后
//       target_gt_inds/classes/boxes 填充与 2b 步正负统计/软权重/兜底流程全部复用。
//   阶段B q_align 细则：
//     q_align 为 per-anchor 标量（与 q_ema 同款生命周期：size!=num_pred 整列重挂全 0），
//     在 align 矩阵算完后、选样循环前更新（两阶段都更新，阶段A 门关期先积累历史）：
//       候选（任一 j 为真）：q_align_i = λ·q_align_i + (1−λ)·本轮代表 align
//                            （代表 align = 该 anchor 对各候选 GT 的 align 最大者）
//       非候选：             q_align_i = λ·q_align_i（纯衰减，同 q_ema 非正样本款）
//     λ = align_ema（配置键，默认 0.9）；首帧全 0 ⇒ 更新后 key=(1−λ)·align
//     与本轮 align 单调等价（无平局），第二轮起历史占 1−(1−λ) 主导 = 滑窗本意：
//     单轮 IoU 抖动翻转本轮 align 排序时，选样键由历史主导不跟着翻（治换人产生率）。
//     λ=0 合法 = 关闭时间滑窗（选样键回到本轮 align；准确说为本轮代表 align =
//     该 anchor 对各候选 GT 的最大 align，单 GT 时即本轮 align，与 R4 逐位等价）。
//     注意：w/soft 消费仍用**本轮 align**（阶段B w = w_geo×align_i/best_align_gt），
//     只有选样键换成 q_align。
//
// ─── 阶段A 选样键 EMA score_ema（A2；配置键 stage_a_score_ema，λ 缺省 0 = 关闭）───
//   per-(anchor,GT) 矩阵 score_ema_（num_pred×num_gt），生命周期与 q_align 同款：
//   尺寸不匹配（行≠num_pred 或列≠num_gt）整列重挂全 0；switch_sample_memory 的
//   AnchorMemory 携带该字段随样本身份移动/拷回/新仓；reset_anchor_memory 一并清；
//   空 GT 提前返回路径同款处理（尺寸不符重挂 0，否则按 λ 衰减）。
//   更新时机与 q_align 块平行——score 矩阵算完后、选样循环前（两阶段都更新）：
//     候选（is_cand[i][j]）：score_ema_[i][j] = λ·旧 + (1−λ)·本轮 score[i][j]
//     非候选：                score_ema_[i][j] = λ·旧（纯衰减）
//   阶段A 选样键 = 更新后的 score_ema_[i][j]；soft/w/box 消费仍用本轮原始 score。
//   首帧候选 = (1−λ)·score（λ>0 时与本轮 score 单调等价、无平局）；
//   λ=0 ⇒ 候选键 = 0·旧 + 1·score = score（old 有限非负、乘 1/加 0 均无扰）逐位等价
//   ⇒ 排序/选择结果/FNV 指纹全不动（缺省位级保旧）；**不设 λ=0 早退分支**，
//   单一代码路径靠数值等价保旧。
//
// ─── 冲突归属 conflict_rule（B；缺省 "order" = 现行为位级保旧）───
//   "order"：现有选择代码原封——按 GT 序号升序处理、已分配跳过（先到先得）；
//   "iou"  ：两阶段替代路径（选样键/soft/w_geo/贪心兜底/状态机全部不动）：
//     ① 每 GT 独立按选样键（阶段A=score_ema 键、阶段B=q_align）降序取 topk，
//        不做已占跳过（允许选择集合跨 GT 重叠）；
//     ② 被 ≥2 个 GT 选中的锚：归属 = iou_m[i][j] 最大者（严格 > 才换——
//        平局保序号小者，对齐官方 torch.max 首见语义）；仅 1 个 GT 选中的锚归它；
//     ③ 随后 target_gt_inds/classes/boxes 填充，2b 步正负统计/软权重/贪心兜底
//        流程与既有代码完全复用（不改后续任何步骤）。
//
// ─── soft 与权重（写入 result.target_scores / result.target_weights）───
//   阶段A：soft_i = max( (iou_i / iou_best_gt)^γ × iou_best_gt , floor × iou_i )
//          （**相对质量分层 + 线性下限**：iou_best_gt = 该 GT 本轮【已选正样本】中的 max IoU，
//          贪心兜底不参与——兜底在 soft 循环之后，补入者按 R3a 单独取 soft=clamp(iou,0,1)；
//          γ = soft_gamma，配置键，默认 6.0 = 对齐旧版分层强度；
//          floor = soft_floor，配置键，默认 0.5 = 线性下限系数）
//          分层机理（R4 依据）：R3 曾用 soft=绝对 IoU，单图 1 GT 过拟合下 13 个
//          正样本心跳实测平均 t=0.879——高质量正样本把共享特征整体抬升，废框
//          ÷na 的负样本式 BCE 均衡点被顶住，废框塌陷从旧版 110 轮拖到 300+ 轮；
//          按 (iou/best)^γ 分层后次优样本 soft 大幅下沉（0.6/0.95、γ=6 → ≈0.06），
//          正样本总质量回落旧版量级 → 共享特征抬升回落 → 废框 ÷na 塌陷加速回
//          旧版 110-150 量级。
//          线性下限（R5 依据）：纯幂律把「conf 最佳锚」（其 iou 低于 per-GT iou-best）
//          的 t 一并压死——实测 (0.8/0.95)^6×0.95×0.9(conf) ≈ 0.304 跌破检测线 0.25
//          → 好框消失、坏框上位；max(floor×iou) 把**可见锚**的 t 下限抬到
//          0.5×iou×w（保框依据）；主导权交叉点 r* = floor^(1/(γ-1))（r = iou/best，
//          r > r* 幂律项占优、r < r* 线性下限占优；floor=0.5、γ=6 → r* ≈ 0.8706）；
//          floor=0 关闭下限，逐位退化为 R4 纯幂律（0 是**合法**值 = 关闭语义）；
//          floor 非法值域 = <0 或 >1，拒收保默认 0.5。
//          最佳锚：(ratio=1)^γ × best = **自己的 IoU** ≥ floor×iou（幂律恒占优，
//          与 R3 单锚时同值，性质保留）；
//          best ≤ 0（退化/NaN 数学护栏，`!(best>0)`，不复用可调 eps_）时 soft=0；
//          γ 可调（小 → 分层趋缓、总质量升高；≤0 非法拒收保默认 6.0）。
//          旧 conf 相对值（score 归一化到该 GT 候选最大置信度）与几何脱钩构成
//          「置信度泵」（回归指纹：negMax 0.9→0.4 后回升 0.9 卡死、negHi 4→22、
//          全程无 A→B 切换日志），已弃用；选样键（score）不变——废框进得来，
//          但进来拿不到梯度。
//          w_i    = w_geo
//   阶段B：soft_i = 双路径（R-Geo R2）：
//          路径1（原）：q_ema_i ≥ gtmin → soft = 1（per-anchor **持续质量 EMA**，跨步记忆：
//             先用截至上一轮的记忆算 soft，本轮 IoU 再进记忆供下轮用；
//             新面孔单轮 align 再高也顶不上去，两个持续好框换人时按当轮 align 平滑过渡）
//          路径2（新）：w_geo_boost_enable 且 w_geo ≥ w_geo_boost_min 且 q_ema_i ≥ w_geo_boost_qmin
//             → soft = 1（几何居中 + 有正样本历史；qmin 门槛防纯新面孔噪声顶升）；
//          未达标锚 soft_i = min(1, q_ema_i/gtmin)（gtmin ≤ eps 关闭时恒 1 走路径1）
//          w_i    = 路径1 且 boost_no_align_dilute → w_geo（去 align_ratio 折损，只受几何门控）；
//                   路径2 / 未达标 → w_geo · (align_i / best_align_gt)（保持双重折损，
//                   防多锚满值重新引入共享特征抬升→废框塌陷变慢）
//
// ─── 持续质量记忆 q_ema（mutable；assign() 为 const）───
//   每 anchor 一条：正样本 q_ema_i = β·q_ema_i + (1−β)·iou_i（贪心兜底补入的也算正样本），
//   非正样本 q_ema_i = β·q_ema_i（衰减向 0，掉出正样本集不锁死）；
//   size != num_pred 时整列重挂全 0（图尺寸/anchor 数变化）。
//   R4：记忆按样本身份持久化——换样本身份走 switch_sample_memory 切到该样本
//   自己的记忆（新样本新开仓），记忆跨步累积、样本间仍完全隔离；
//   reset_anchor_memory 为完全复位（含记忆仓）。
//
// ─── 几何门控 w_geo（GT 对角线归一，两阶段相同）───
//   ρ² = (pred_cx−gt_cx)² + (pred_cy−gt_cy)²（pred 中心取 pred_boxes[i] 的 ltrb 中点），
//        经 core/ciou_geometry.h::ciou_center_dist2 计算 —— CIoU ρ² 单一事实源，
//        与 loss 侧 ciou_forward/ciou_grad 同一纯函数（非运行时取回，考古定为同源纯函数方案：
//        assign() 先于 loss CIoU 执行，无反向通道）
//   gt_diag² = (gt.r−gt.l)² + (gt.b−gt.t)²（**GT 自身**对角线平方，与 pred 无关）
//   w_geo = clamp(1 − ρ²/gt_diag², 0, 1)；gt_diag² ≤ eps（退化 GT）时 w_geo = 1。
//
// ─── stop-gradient（必须）───
//   w_geo 依赖预测框，但反向传播时当常量：loss 公式里 w 就是标量系数，
//   现有解析梯度（t = soft×w、box/DFL×w 均按常量系数处理）天然如此，无需额外处理。
//
// ─── 数学后果（新公式：分母为 GT 对角线，非两框最小外接矩形）───
//   • pred 中心在 GT 内 ⇒ ρ ≤ gt_diag/2 ⇒ w_geo ≥ 0.75（下界）；
//   • pred 中心**偏出 GT 可深压至 0** —— 大框边角重叠 / 预测中心漂远的偏心框正是要拦的
//     废框（旧式分母含 pred 的外接矩形 ⇒ IoU>0 候选必 ρ² < c²/4 ⇒ w>0.75 恒成立，
//     「压废框」不可达，故改为 GT 归一）；
//   阶段A：soft = max((iou/best)^γ × best, floor × iou) 分层 + 线性下限 —— 最佳锚
//          soft = 自己的 IoU（IoU 0.9 → t ≈ 0.9×w_geo，上限随几何质量自动调度，
//          单锚时与 R3 同值）；次优锚按比值幂次压沉（0.6/0.95、γ=6 → 幂律 ≈0.06），
//          但可见锚（r < r*）被线性下限抬住（floor=0.5 → t 下限 = 0.5×iou×w_geo，
//          0.8/0.95 → soft = max(0.3388, 0.40) = 0.40 保框；r* = floor^(1/(γ-1))
//          ≈ 0.8706，floor=0 时下限关闭、退化 R4 纯幂律）→ 废框（低 iou）仍被压沉、
//          共享特征抬升回落，废框 ÷na 负样本式 BCE 加速塌陷；废框单独当选时
//          （该 GT 最佳）soft = 自己的 IoU（0.1 → t ≈ 0.1×w_geo ≈ 0.08），
//          仍拿不到顶格梯度；中心漂远的框另有 w_geo 下压（t = soft×w、box/DFL×w
//          同步衰减）。
//   阶段B：持续质量达标（q_ema≥gtmin）的 anchor → t = 1 × w_geo × align比（顶升；
//          恰好完美居中且 ρ=0 时 = 1；中心偏出时随 w_geo 同步封顶）；
//          路径1 且 boost_no_align_dilute 时 t = 1 × w_geo（去 align_ratio 折损——
//          多锚持续好框不再被 align 比稀释，只受几何门控）；路径2（w_geo≥boost_min
//          且 q≥boost_qmin，开关 w_geo_boost_enable）soft=1 但 w 保持 align_ratio
//          双重折损（居中新锚拿到 soft=1 又不引入多锚满值抬升）。
//
// ─── 贪心兜底（替代曾删掉的 loss 侧兜底；R3a 逐 GT 化）───
//   阶段选择后逐 GT 检查：该 GT 自己一个正样本都没有（正常选择里其候选全被序号
//   更小的 GT 抢走或本就无候选；旧「全局 num_pos==0 才触发」是本逻辑的子集），
//   且 greedy_fallback 开 → 为该 GT 在全部 anchor 里取 IoU 最大未占用者（需
//   IoU>0；该 GT 对全部 anchor IoU==0 时补不进，保持零正样本现状），
//   置 classes/boxes/gt_inds、target_scores=soft=clamp(iou,0,1)、target_weights=1.0，
//   之后重算正负样本。
//   soft 选型（R3a）：取 R3 绝对 IoU 语义——兜底锚 IoU 可能极低（实测 ≈0.0044
//   旧版仍 t=1 拿最大梯度），clamp(iou,0,1) 随 IoU 单调、低 IoU 拿不到顶格梯度、
//   高 IoU 相称给量；不套阶段A 幂律公式：饥饿 GT 无已选正样本 ⇒ iou_best 基准=0
//   公式整体退化，且唯一补入锚自己就是 best（幂律恒=iou、下限 floor×iou≤iou），
//   绕一圈等价于直接取 iou。w=1.0：兜底锚已按全局最大 IoU 选出，几何质量由
//   soft=iou 表达；再叠 w_geo（中心可在 GT 外、可压至 0）会把极低监督压到消失。
//
// ─── 负样本权重（R6 特性 C-soft：q_ema 加权负样本）───
//   w_neg_i = 1 + (k−1)·q_ema_i（k = falloff_boost，配置键，默认 5.0），
//   用**更新前**的 q_ema（截至上一轮的持续质量，与阶段B soft「先旧后新」同款时序）：
//     刚掉出正样本集的高 q_ema 锚 w≈k 全速压，随 q_ema 衰减 w 自动退到 1；
//     废框 q_ema≈0 → w=1；q_ema 未挂载（size!=num_pred）→ 全 1 零行为变化。
//   空 GT 提前返回路径**不填**（保持全 1 初始化值，行为最小化）。
//   正样本 w 一字不动；贪心兜底补入者 w=1 不动。
//   绝对红线：÷na 全局分母、cls_loss_on_negatives_、正样本 t=soft×w 全部不动——
//   本特性只是负样本逐项乘 w，全局除法照旧（wsum 仍只汇总正样本）。
//   k=1 合法 = 完全关闭（w 恒 1）；k<1 非法拒收保默认 5.0。
//   R3b 选择性豁免（falloff_skip_starved_gt，配置键，bool，默认 false = 现行为）：
//     开启时，负样本锚若 center-in-GT 落在**某个饥饿 GT**（正常选择后零正样本，
//     与 R3a 触发同用兜底前计数）内，则该锚 w 保持 1 不做 falloff 加权——
//     「本该属于该 GT 候选区但没被选上」的锚不该被双重压制。
//     判据取**纯 center-in-GT**（in_gt 掩码）而非 is_cand：饥饿 GT 的 is_cand 锚
//     在正常选择后必已被更早 GT 占用为正样本（或根本无候选），以 is_cand 判
//     负样本豁免永不命中（恒无效）；纯 center-in-GT 恰覆盖「中心在内、IoU=0
//     落选」的零监督区负样本（is_cand 额外要求 IoU>0 ⇒ 恰把目标负样本排除）。
//     只影响 6b 步负样本权重填充，正样本/兜底/状态机一律不动。
//
// 参数（configure 键，25 键全开：24 分配器键 + behavior_rev；权威表见类内 kKeySpecs）：
//   topk(13) alpha(0.5) beta(6.0) eps(1e-9)
//   top_boost_negmax(0.5) top_boost_ema(0.9) top_boost_gtmin(0.5) greedy_fallback(true)
//   boost_ema(0.9) soft_gamma(6.0)（阶段A soft 质量分层幂次 γ）
//   soft_floor(0.5)（阶段A soft 线性下限系数；0 = 关闭下限逐位退化 R4，<0 或 >1 拒收）
//   align_ema(0.9)（阶段B 选样键滑窗惯性 λ；0 = 关闭时间滑窗，选样键回本轮 align（多 GT 下为 per-anchor 代表值，单 GT 与 R4 逐位等价），<0 或 >=1 拒收）
//   stage_a_score_ema(0.0)（**阶段A 选样键 score EMA 滑窗惯性 λ**：候选键 =
//     λ·旧 score_ema + (1−λ)·本轮 score，更新后读；soft/w/box 消费仍用本轮原始
//     score，只改排序键；0 = 关闭（缺省，选样键=本轮 score 位级保旧）；
//     <0 或 >=1 拒收保 0——对齐 align_ema 先例）
//   conflict_rule("order")（**冲突归属规则**： "order" = 按 GT 序号先到先得 +
//     已占跳过（缺省 = 现行为位级保旧）；"iou" = 每 GT 独立 topk 允许重叠、
//     被 ≥2 GT 选中的锚归 iou_m 最大者（严格 > 才换，平局保序号小者）；
//     仅收 "order"/"iou"，非法拒收保 "order"）
//   falloff_boost(5.0)（负样本 q_ema 加权系数 k；1 = 关闭 w 恒 1，<1 拒收）
//   falloff_skip_starved_gt(false)（R3b：饥饿 GT 中心区负样本豁免 falloff 加权）
//   monitor_interval(0)（分配时刻聚合监控节流：每 N 次 assign 打一条 [CQGLW-TAA] MONITOR；
//     输出含 num_gt（样本 GT 数，供密集度分桶）与 wgeo<0.25 死锚计数（回拉梯度不足
//     满值四分之一的正样本）、gt_diag（该样本全部 GT 对角线 min/med/max px）与
//     gts/gtm/gtl（小<50/中50-150/大>150 三 GT 尺寸桶的 {GT数, 正样本, 废框, t和}
//     ——topk=13 固定值假说的分桶诊断）与 fbk（三桶贪心兜底补入 GT 数——兜底率=
//     Σfbk/Σgt数，识别「min_pos_iou 过滤后小 GT 全靠兜底补入」的判据要素）；
//     pgrs/pgrh[sml]（pred/GT 面积比——尺度失配假说证据：pgrs=三桶正样本锚
//     （预测框面积/GT 面积）之和（精确= Σ(pred_i/gt_i)），pgrh[sml]=各桶 6 箱直方，箱序
//     [<1,1-2,2-3,3-5,5-10,≥10]，退化 GT（面积≤0）跳过）；
//     0 = 完全关闭（默认，零新增日志、与未加插桩
//     逐位一致）；<0 拒收保 0；只读诊断——不参与任何选择/权重/状态机计算）
//   min_pos_iou(0)（正样本 IoU 下限：阶段A/B 选样时 IoU < 该值的候选不进正样本集
//     （order/iou 两 conflict 分支同样生效）；贪心兜底不受此键过滤（饥饿 GT 兜底
//     照常补 1 锚防零正样本）；0 = 关闭（缺省，与未加此键逐位一致）；
//     值域 [0,1]，非法（<0/>1/NaN）拒收保 0）
//   size_select_gamma(0.0)（R1 选样键尺寸因子幂次 γ：两阶段选样键（阶段A =
//     score_ema、阶段B = q_align）再乘 f = min(1, (gt_area/pred_area)^γ)，
//     gt_area/pred_area 各维先取差的绝对值再乘（防负面积/越界坐标）；
//     退化框（面积 ≤ eps）f = 1 不惩罚；**只改 S4 排序键**——不动候选成员资格
//     （S1-S3）、min_pos_iou 过滤、贪心兜底、w_geo/soft/t、记忆状态机；
//     0 = 关闭（缺省，调用点早退 ⇒ 热路径零运算位级保旧；实验臂 0/0.5/1.0）；
//     <0 或 NaN 拒收保 0（负 γ 使 f>1 反向放大超尺寸 pred，语义颠倒），上限不设）
//   select_w_geo_gamma(1.0)（R-Geo 选样键 w_geo 幂次 γ：两阶段选样键（阶段A =
//     score_ema、阶段B = q_align）在尺寸因子之后再乘 w_geo^γ（w_geo 现场算，
//     geo_weight 单源）——居中锚优先入选、偏心废框更难进 topk；**只改 S4 排序键**，
//     不动成员资格/兜底/记忆/soft/w 消费；0 = 关闭（调用点早退 ⇒ 不调 geo_weight
//     与 pow，热路径零运算位级保旧）；<0 或 NaN 拒收保 0（负 γ 使 w_geo^γ>1 反向
//     放大偏心锚，排序颠倒），上限不设；默认 1.0 = 线性乘）
//   w_geo_boost_enable(true)（R-Geo 阶段B soft=1 的 w_geo 门开关：false = 关闭走
//     原 q_ema 路径；**R2 消费，R1 仅接入配置**）
//   w_geo_boost_min(0.8)（R-Geo w_geo 顶升门槛——居中程度下限，值域 [0,1]，
//     非法拒收保 0.8；**R2 消费，R1 仅接入配置**）
//   w_geo_boost_qmin(0.1)（R-Geo w_geo 顶升最低 q_ema——风险规避：须有正样本历史，
//     值域 [0,1)（>=1 使路径 2 永不命中无意义），非法拒收保 0.1；
//     **R2 消费，R1 仅接入配置**）
//   boost_no_align_dilute(true)（R-Geo q_ema 达标锚去 align_ratio 折损：false =
//     保持折损；**R2 消费，R1 仅接入配置**）
//   behavior_rev("V1")（默认值版本锚：给"没说的地方用哪套默认"钉版本号，防稀疏
//     config + 库默认值漂移的静默行为变更。值域只收 "V1"/"V2"，缺键 = "V1"，
//     其余（含类型不符）拒收保 "V1"。生效顺序 = E6 优先级链：显式键 > rev 展开 >
//     内建默认——configure 先按 rev 展开表播种「params 未显式给出」的键，再走既有
//     read_*（显式键永远赢）。**缺键不播种**：保持"缺键不动原值"的既有契约，
//     等效 rev=V1（内建默认即 V1 展开值）。V1 = 2026-10-19 R-Geo 定稿默认（冻结）；
//     V2 = 占位未测试，当前与 V1 逐值相同（E3：当前代码下两 rev 行为逐位相同）。
//     serialize 必须回环写出（否则 V2 模型存盘后丢版本，读回退 V1）。详见手册 §5.9）
//
// 设计约束：
// - 全程 mylib::result，不抛异常
// - 跨平台，仅依赖 C++17/20 标准库

#pragma once

#include <vector>
#include <array>
#include <utility>
#include <string>
#include <map>
#include <any>
#include <unordered_map>
#include <cstdint>

#include "AI/neural_network/training/assigner.h"

namespace AI::neural_network::training {

class CqglwTaaAssigner : public AssignerBase {
public:
    // 构造函数（默认参数对齐规格：topk=13, α=0.5, β=6.0, negmax 门 0.5, EMA 0.9, gtmin 0.5）
    CqglwTaaAssigner() = default;

    // ─── AssignerBase 接口 ───
    // 注意：assign() 是 const，但通过 mutable 状态机（ema_/last_neg_max_）在调用间
    // 携带负样本收敛进度——沿用旧 top_boost 的一步滞后语义。
    mylib::result<AssignerResult> assign(
        const std::vector<std::pair<float, float>>& anchor_centers,
        const std::vector<std::array<float, 4>>& pred_boxes,
        const std::vector<std::vector<float>>& pred_scores,
        const std::vector<Target>& gt_targets) const override;

    void configure(const std::map<std::string, std::any>& params) override;

    std::string type() const override;

    // ─── 配置键权威表（键表归位 C1：25 键 = 24 分配器键 + behavior_rev）───
    // loss 只按此表透传/序列化，不再持有键名清单（E5：cqglw_taa 的配置只属于它自己）。
    // 顺序与历史 yolov8_loss.cpp 的 assigner_keys[] 白名单前 24 键逐字一致
    // （behavior_rev 追加在末尾），serialize 输出序由此决定（存量键逐字节兼容）。
    const std::vector<AssignerKeySpec>& config_keys() const override;

    // ─── behavior_rev 访问（默认值版本锚；缺省 "V1"，见 §5.9）───
    const std::string& behavior_rev() const { return behavior_rev_; }

    // ─── 参数访问（供测试断言）───
    int topk() const { return topk_; }
    float alpha() const { return alpha_; }
    float beta() const { return beta_; }
    float eps() const { return eps_; }
    float negmax_threshold() const { return negmax_threshold_; }  // top_boost_negmax
    float ema_alpha() const { return ema_alpha_; }                // top_boost_ema
    float gtmin() const { return gtmin_; }                        // top_boost_gtmin
    float boost_ema() const { return boost_ema_; }                // q_ema 持续质量记忆惯性 β
    float soft_gamma() const { return soft_gamma_; }              // 阶段A soft 质量分层幂次 γ
    float soft_floor() const { return soft_floor_; }              // 阶段A soft 线性下限系数（0=关闭）
    float align_ema() const { return align_ema_; }                // 阶段B 选样键滑窗惯性 λ（0=关闭）
    float stage_a_score_ema() const { return stage_a_score_ema_; }   // 阶段A 选样键 score EMA 惯性 λ（0=关闭缺省）
    std::string conflict_rule() const { return conflict_rule_; }     // 冲突归属规则（"order" 缺省 / "iou"）
    float falloff_boost() const { return falloff_boost_; }        // 负样本 q_ema 加权系数 k（1=关闭）
    bool greedy_fallback() const { return greedy_fallback_; }
    bool falloff_skip_starved_gt() const { return falloff_skip_starved_gt_; }   // R3b 饥饿豁免开关（默认 false）
    int monitor_interval() const { return monitor_interval_; }                  // 分配聚合监控节流（0=关闭，默认）
    float min_pos_iou() const { return min_pos_iou_; }                          // 正样本 IoU 下限（0=关闭）
    float size_select_gamma() const { return size_select_gamma_; }              // R1 选样键尺寸因子幂次 γ（0=关闭缺省位级保旧）
    float select_w_geo_gamma() const { return select_w_geo_gamma_; }            // R-Geo 选样键 w_geo 幂次 γ（1.0=线性乘；0=关闭位级保旧）
    bool w_geo_boost_enable() const { return w_geo_boost_enable_; }             // R-Geo 阶段B soft=1 的 w_geo 门开关（R2 消费；默认 true）
    float w_geo_boost_min() const { return w_geo_boost_min_; }                  // R-Geo w_geo 顶升门槛（居中程度；默认 0.8）
    float w_geo_boost_qmin() const { return w_geo_boost_qmin_; }                // R-Geo w_geo 顶升最低 q_ema（须有正样本历史；默认 0.1）
    bool boost_no_align_dilute() const { return boost_no_align_dilute_; }       // R-Geo q_ema 达标锚去 align_ratio 折损（R2 消费；默认 true）
    // A→B 阶段切换累计次数（诊断插桩用；每次 ema_ 由「门关」跨到「门开」+1）
    int phase_switch_count() const { return phase_switch_count_; }
    // 阶段A 内 assign 累计次数（废框普查心跳计数；供测试断言计数增长）
    int phase_a_calls() const { return phase_a_calls_; }
    // 持续质量记忆读数（测试断言用；未挂载/越界返回 -1）
    float q_ema_at(size_t i) const {
        return (i < q_ema_.size()) ? q_ema_[i] : -1.0f;
    }
    // 对齐记忆读数（测试断言用；未挂载/越界返回 -1）
    float q_align_at(size_t i) const {
        return (i < q_align_.size()) ? q_align_[i] : -1.0f;
    }
    // 阶段A 选样键 EMA 矩阵读数（测试断言用；未挂载/越界返回 -1）
    float score_ema_at(size_t i, size_t j) const {
        if (i < score_ema_.size() && j < score_ema_[i].size()) return score_ema_[i][j];
        return -1.0f;
    }
    // 上一次 assign 所处阶段（false=阶段A 门关, true=阶段B 门开；诊断观测用）
    bool in_phase_b() const { return in_phase_b_; }
    // 上一次 assign 开头更新后的 negMax EMA 读数（门状态诊断用）
    float ema_value() const { return ema_; }

    // ─── R4：记忆按样本身份持久化（换样本身份时由 Yolov8Loss 自动调用）───
    // 换样本身份 → switch_sample_memory 切到该样本自己的记忆（新样本新开仓）；
    // 记忆按样本持久化跨步累积，样本间仍完全隔离；reset_anchor_memory 为完全
    // 复位（含记忆仓），回到全新实例的记忆状态。
    // key = Yolov8Loss 的 target FNV-1a 指纹。切仓流程：
    //   ① 同 key 幂等（活跃记忆不动）；
    //   ② 有当前 key → 当前活跃 q_ema_/q_align_/score_ema_ **移动存入** mem_store_[当前 key]；
    //   ③ 查 mem_store_[key]：命中 → 拷回活跃向量（该样本记忆恢复）；
    //      未命中 → 新样本首访开仓，活跃清空（下一次 assign 因 size!=num_pred
    //      整列重挂全 0，与旧「换样本清空」语义一致）；
    //   ④ 记下当前 key；新条目插入后若超过容量上限则逐出任意条目。
    // 样本间完全隔离（R2b 防跨样本污染不回归），每样本记忆跨步累积
    // （单图语义推广到多图：阶段B soft / 负样本 falloff w 不再恒 0 / 恒 1）。
    void switch_sample_memory(uint64_t key) {
        if (has_current_key_ && key == current_sample_key_)
            return;   // 同一样本幂等：活跃记忆不动
        if (has_current_key_) {
            // 当前活跃记忆移动存入其样本身份的记忆仓
            AnchorMemory m;
            m.q_ema = std::move(q_ema_);
            m.q_align = std::move(q_align_);
            m.score_ema = std::move(score_ema_);
            mem_store_[current_sample_key_] = std::move(m);
            q_ema_.clear();    // moved-from 向量显式置空（标准只保证可析构/可赋值）
            q_align_.clear();
            score_ema_.clear();
        }
        auto it = mem_store_.find(key);
        if (it != mem_store_.end()) {
            q_ema_ = it->second.q_ema;      // 命中：恢复该样本自己的记忆（拷回活跃）
            q_align_ = it->second.q_align;
            score_ema_ = it->second.score_ema;
        } else {
            // 新样本首访：活跃清空开仓，与旧重置语义一致
            q_ema_.clear();
            q_align_.clear();
            score_ema_.clear();
            mem_store_[key] = AnchorMemory{};
            // 容量保护：数据集 ≪ 容量时不可达；满则逐出任意条目（begin，顺序不指定）。
            // 被逐出样本下次访问从头积累，正确性不受影响。
            if (mem_store_.size() > kMaxStoredSamples)
                mem_store_.erase(mem_store_.begin());
        }
        current_sample_key_ = key;
        has_current_key_ = true;
    }

    // ─── 完全记忆复位：回到全新实例的记忆状态（诊断计数/全局门照旧不动）───
    // 除活跃 q_ema_/q_align_/score_ema_ 外，同时清记忆仓 mem_store_ 与当前 key 标记。
    // ema_/last_neg_max_（negMax 全局门，网络全局属性有意跨样本共享）与诊断计数
    // （phase_*_calls_ 等）一律不动。
    // 注：R2b 原「换样本身份自动调用」已由 switch_sample_memory 取代（R4）；
    // 本方法保留为完全复位语义（测试/诊断用，生产链路不再按样本调用）。
    void reset_anchor_memory() {
        q_ema_.clear();
        q_align_.clear();
        score_ema_.clear();
        mem_store_.clear();
        has_current_key_ = false;
        current_sample_key_ = 0;
    }

private:
    // ─── 诊断插桩上下文（定义在 .cpp；只读观测面，不参与分配计算）───
    // 2026-10-25 自 assign() 主体外提：阶段切换/心跳/MONITOR/顶升观察/兜底日志的
    // 全部文本与计数逻辑收敛到此结构，assign() 只保留 begin/note_*/report 调用点。
    // 输出文本、打印顺序、计数器语义与拆分前逐字节一致（探针不改即用）。
    struct DiagCtx;

    // ─── 配置键权威表（T1 C1；config_keys() 由此转换，供 loss 透传/序列化与手册核对）───
    // map_only 恒 true：Yolov8Loss 不持有这些键的成员，只经 setup_assigner_params_
    // 累积并由 serialize_config「有才写」回环。顺序 = 历史 assigner_keys[] 前 24 键
    // 逐字一致 + behavior_rev 末尾追加（保 serialize 逐字节兼容）。doc 列 = 手册 §4.2
    // 一处事实源；校验逻辑不在表内（仍留 configure 原有分支，避免"搬家变重构"）。
    static constexpr AssignerKeySpec kKeySpecs[] = {
        {"topk", true, "每 GT 正样本上限；int 或 double 截断，不校验"},
        {"alpha", true, "分类分数指数（align = score^α · iou^β）"},
        {"beta", true, "IoU 指数"},
        {"eps", true, "数值稳定常量（亦作 gt_diag² 退化阈值）"},
        {"top_boost_negmax", true, "阶段B 开门阈值（ema_ < 此值进阶段B）"},
        {"top_boost_ema", true, "negMax EMA 惯性 α"},
        {"top_boost_gtmin", true, "阶段B 顶升门槛 gtmin（soft = min(1, q/gtmin)）"},
        {"boost_ema", true, "q_ema 持续质量记忆惯性 β"},
        {"soft_gamma", true, "阶段A soft 质量分层幂次 γ（<=0 拒收保 6.0）"},
        {"soft_floor", true, "阶段A soft 线性下限系数（[0,1]；0=关闭下限）"},
        {"align_ema", true, "阶段B 选样键滑窗惯性 λ（[0,1)；0=关闭滑窗）"},
        {"falloff_boost", true, "负样本 q_ema 加权系数 k（>=1；1=关闭）"},
        {"greedy_fallback", true, "逐 GT 贪心兜底开关"},
        {"falloff_skip_starved_gt", true, "R3b 饥饿 GT 中心区负样本豁免 falloff 加权"},
        {"monitor_interval", true, "分配聚合监控节流（>=0；0=关闭零日志）"},
        {"stage_a_score_ema", true, "阶段A 选样键 score EMA 惯性 λ（[0,1)；0=关闭）"},
        {"conflict_rule", true, "冲突归属规则（只收 order/iou；非法拒收保 order）"},
        {"min_pos_iou", true, "正样本 IoU 下限（[0,1]；0=关闭）"},
        {"size_select_gamma", true, "R1 选样键尺寸因子幂次 γ（>=0；0=关闭）"},
        {"select_w_geo_gamma", true, "R-Geo 选样键 w_geo 幂次 γ（>=0；1.0=线性乘）"},
        {"w_geo_boost_enable", true, "R-Geo 阶段B soft=1 的 w_geo 门开关（路径2）"},
        {"w_geo_boost_min", true, "R-Geo w_geo 顶升门槛——居中程度（[0,1]）"},
        {"w_geo_boost_qmin", true, "R-Geo w_geo 顶升最低 q_ema（[0,1)）"},
        {"boost_no_align_dilute", true, "R-Geo 路径1 达标锚去 align_ratio 折损"},
        {"behavior_rev", true, "默认值版本锚：只收 V1/V2，缺省 V1，非法拒收保 V1"},
    };

    // ─── 选择阶段参数 ───
    int topk_ = 13;             // 每 GT 选取的 top-k 正样本数
    float alpha_ = 0.5f;        // 分类分数指数（align = score^α · iou^β）
    float beta_ = 6.0f;         // IoU 指数
    float eps_ = 1e-9f;         // 数值稳定常量（亦作 gt_diag² 退化阈值）

    // ─── 状态机参数 ───
    float negmax_threshold_ = 0.5f;  // 开门阈值：ema_ < 此值 → 阶段B
    float ema_alpha_ = 0.9f;         // EMA 惯性系数 α（防多图反弹/诈0误开门）
    float gtmin_ = 0.5f;             // 阶段B 匹配质量门槛（soft = min(1, q_ema/gtmin)）
    float boost_ema_ = 0.9f;         // 阶段B 持续质量记忆惯性 β（q_ema 跨步 EMA）
    float soft_gamma_ = 6.0f;        // 阶段A soft 质量分层幂次 γ（soft=(iou/best)^γ×best；6.0 对齐旧版分层强度）
    float soft_floor_ = 0.5f;        // 阶段A soft 线性下限系数（soft=max(幂律, floor×iou)；0=关闭下限退化 R4，0.5 抬住可见锚）
    float align_ema_ = 0.9f;         // 阶段B 选样键滑窗惯性 λ（q_align 跨步 EMA；0=关闭时间滑窗，选样键回本轮 align——多 GT 为 per-anchor 代表值，单 GT 与 R4 逐位等价）
    float stage_a_score_ema_ = 0.0f; // 阶段A 选样键 score EMA 惯性 λ（score_ema_ 跨步 EMA；0=关闭缺省=选样键回本轮 score 位级保旧；<0 或 >=1 拒收保 0）
    std::string conflict_rule_ = "order";  // 冲突归属："order"=序号先到先得+已占跳过（缺省位级保旧）；"iou"=每 GT 独立 topk+重叠锚归 iou_m 最大者；非法拒收保 "order"
    float falloff_boost_ = 5.0f;     // 负样本 q_ema 加权系数 k（w_neg=1+(k−1)q_ema；1=关闭 w 恒 1）
    bool greedy_fallback_ = true;    // 贪心兜底：逐 GT——正常选择后该 GT 零正样本时按最大 IoU 补入（R3a）
    bool falloff_skip_starved_gt_ = false;   // R3b：饥饿 GT 中心区负样本豁免 falloff 加权（false = 现行为）
    int monitor_interval_ = 0;       // 分配聚合监控节流：每 N 次 assign 打一条 MONITOR；0=完全关闭（默认，零日志零行为变化）
    float min_pos_iou_ = 0.0f;       // 正样本 IoU 下限：阶段A/B 选样时 IoU<该值的候选不进正样本集（order/iou 两分支同）；贪心兜底不受此键过滤；0=关闭（缺省位级保旧）；[0,1]，非法拒收保 0
    float size_select_gamma_ = 0.0f; // R1 选样键尺寸因子幂次 γ：两阶段选样键乘 f=min(1,(gt_area/pred_area)^γ)（只改 S4 排序，per-(anchor,GT) 在 GT 选样循环内乘）；0=关闭（缺省位级保旧，调用点早退热路径零运算）；<0/NaN 拒收保 0，上限不设
    float select_w_geo_gamma_ = 1.0f;   // R-Geo 选样键 w_geo 幂次 γ（默认 1.0=线性乘；0=关闭位级保旧）
    bool w_geo_boost_enable_ = true;    // R-Geo 阶段B soft=1 的 w_geo 门开关（默认 true；false=关闭走原 q_ema 路径）
    float w_geo_boost_min_ = 0.8f;      // R-Geo w_geo 顶升门槛（居中程度；默认 0.8）
    float w_geo_boost_qmin_ = 0.1f;     // R-Geo w_geo 顶升最低 q_ema（风险规避：须有正样本历史；默认 0.1）
    bool boost_no_align_dilute_ = true; // R-Geo q_ema 达标锚去 align_ratio 折损（默认 true；false=保持折损）
    // ─── behavior_rev：默认值版本锚（T2；E6 优先级链 cfg.assigner_params > TrainConfig
    // 显式 > JSON loss.params 显式键 > behavior_rev 展开 > 模块内建默认——显式键永远赢
    // rev）。"V1" = 2026-10-19 R-Geo 定稿默认（冻结，与本组内建默认逐值相同）；
    // "V2" = 占位未测试（当前与 V1 同值，E3 要求两 rev 行为逐位相同）。只对本分配器
    // 生效：键表过滤使 task_aligned 臂静默忽略该键（E7）。行为详解见手册 §5.9。
    std::string behavior_rev_ = "V1";

    // ─── 状态机（mutable：assign() 为 const）───
    mutable float ema_ = 1.0f;           // negMax 的 EMA；初值 1.0 = 门关，保护前期
    mutable float last_neg_max_ = 1.0f;  // 上一次 assign 的负样本最高 sigmoid；初值 1.0 = 门关
    mutable std::vector<float> q_ema_;   // per-anchor 持续质量 EMA（初值空，首次 assign 结尾挂载全 0）
    mutable std::vector<float> q_align_; // per-anchor 对齐记忆（R6 特性 A：阶段B 选样键滑窗，align 算完后、选样前更新）
    mutable std::vector<std::vector<float>> score_ema_; // per-(anchor,GT) 阶段A 选样键 EMA（A2；score 算完后、选样前更新；生命周期同 q_align）

    // ─── R4：记忆按样本身份持久化（key = Yolov8Loss 的 target FNV-1a 指纹）───
    // 活跃 q_ema_/q_align_/score_ema_ 只属于 current_sample_key_；switch_sample_memory 换仓时
    // 移动存入/拷回，样本间完全隔离且各自记忆跨步累积。
    struct AnchorMemory {
        std::vector<float> q_ema;
        std::vector<float> q_align;
        std::vector<std::vector<float>> score_ema;   // A2 阶段A 选样键 EMA 矩阵随样本身份切仓
    };
    std::unordered_map<uint64_t, AnchorMemory> mem_store_;   // 各样本自己的记忆
    uint64_t current_sample_key_ = 0;                        // 当前活跃记忆所属样本身份
    bool has_current_key_ = false;                           // 是否已登记过样本身份
    static constexpr size_t kMaxStoredSamples = 1024;         // 容量保护：数据集≪容量时不可达；满则逐出（unordered_map begin，任意条目）

    // ─── 诊断插桩状态（仅日志用，不参与任何选择/权重/状态机计算）───
    // 前缀统一 [CQGLW-TAA]；首次阶段切换/顶升打 _log 详版、兜底触发首次打 _war 详版，
    // 其余（整百心跳、兜底明细、切换计数、兜底整百）一律 _log——D3 落盘要求，无 _inf。
    mutable bool logged_phase_b_ = false;      // A→B 首次详版日志是否已打
    mutable int phase_switch_count_ = 0;       // A→B 切换累计次数（含首次）
    mutable bool in_phase_b_ = false;          // 上一次 assign 所处阶段（检测 false→true 沿）
    mutable int phase_b_calls_ = 0;            // 阶段B 内 assign 累计次数（整百心跳）
    mutable int phase_a_calls_ = 0;            // 阶段A 内 assign 累计次数（废框普查整百心跳）
    mutable bool fallback_logged_ = false;     // 贪心兜底首次详版日志是否已打
    mutable int fallback_calls_ = 0;           // 贪心兜底累计【补入 GT 次数】（R3a per-GT 口径）
    mutable bool boost_logged_ = false;        // 阶段B 顶升观察详版日志是否已打（只打一次）
    mutable int monitor_assign_count_ = 0;     // MONITOR 聚合节流：assign 累计次数（monitor_interval>0 时递增；0=关闭不动）

    // 计算两个 ltrb 框的 IoU
    static float compute_iou(float al, float at, float ar, float ab,
                             float bl, float bt, float br, float bb);

    // 几何门控 w_geo = clamp(1 − ρ²/gt_diag², 0, 1)（ρ² 走 CIoU 单一事实源；
    // 分母为 GT 自身对角线，gt_diag² ≤ eps 时退化为 1）
    float geo_weight(const std::array<float, 4>& pred_ltrb, const Target& gt) const;

    // R1 选样键尺寸因子 f = min(1, (gt_area/pred_area)^γ)：只由调用点在
    // size_select_gamma_>0 时进入（γ≤0 调用点早退，热路径零运算）；
    // 面积各维取差的绝对值再乘（防负面积），退化框（面积 ≤ eps）f=1 不惩罚
    float size_select_factor(const std::array<float, 4>& pred_ltrb, const Target& gt) const;

    // 内部 sigmoid（数值稳定）
    static float sigmoid_(float x);
};

} // namespace AI::neural_network::training
