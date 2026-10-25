// cqglw_taa_assigner.cpp - CQGLW_TAA 两阶段状态机目标分配器实现
//
// 分配流程（两阶段状态机）：
// 0. assign() 开头更新 negMax 的 EMA（用上一次的 last_neg_max_）→ phase_b 判定
// 1. 候选：anchor 网格中心 ∈ GT 且 IoU>0；对齐官方 select_candidates_in_gts
//    per-GT 记 best_align_gt（仅候选参与统计）
// 2. 选择：阶段A 按 score_ema 滑窗键降序（A2——键 stage_a_score_ema λ 缺省 0 时与
//    本轮 score 逐位等价位级保旧）、阶段B 按 q_align 滑窗对齐记忆降序（R6 特性 A——
//    q_align 在 align 算完后、选样前先更新（λ=align_ema 默认 0.9），选样键由历史主导），
//    两阶段选样键均可再乘尺寸因子 f = min(1, (gt_area/pred_area)^γ)（键
//    size_select_gamma，缺省 0=关闭早退位级保旧——只改排序，不动成员资格/兜底/记忆），
//    选样键可再乘 w_geo^γ（键 select_w_geo_gamma，默认 1.0=线性乘，0=关闭早退
//    位级保旧——只改排序，居中锚优先入选、偏心废框更难进 topk），
//    每 GT 取 topk（min_pos_iou>0 时 IoU<该阈值的候选不进选样集——order/iou 两
//    conflict 分支同；贪心兜底不过滤，饥饿 GT 照常补 1 锚防零正样本）；冲突归属按
//    conflict_rule（"order"=先到先得已占跳过缺省保旧、
//    "iou"=独立 topk+重叠锚归 iou_m 最大者）
// 3. soft 与权重：
//    阶段A soft = max((iou_i/iou_best_gt)^γ × iou_best_gt, floor × iou_i)
//    （相对质量分层 + 线性下限——压正样本总质量回落旧版量级、同时抬住可见锚不跌破
//    检测线；γ=soft_gamma 默认 6.0、floor=soft_floor 默认 0.5（0=关闭下限退化 R4）；
//    兜底在其后单独给 soft=iou（R3a，不经 soft 公式），w = w_geo
//    阶段B soft 双路径 = 路径1 q_ema_i≥gtmin → 1（per-anchor 持续质量 EMA）∨
//    路径2 w_geo_boost_enable 且 w_geo≥w_geo_boost_min 且 q_ema_i≥w_geo_boost_qmin → 1
//    （几何居中+有正样本历史，qmin 门槛防新面孔噪声；其余 min(1, q_ema_i/gtmin)），
//    w：路径1 且 boost_no_align_dilute → w_geo（去 align_ratio 折损，只受几何门控），
//    路径2/未达标 → w_geo × align/best_align_gt（保持双重折损防多锚满值）
//    w_geo = GT 对角线归一 clamp(1 − ρ²/gt_diag², 0, 1)（stop-gradient，反向当常量）
// 4. 贪心兜底（R3a 逐 GT）：正常选择后【该 GT 自身】零正样本（不再要求全局
//    num_pos==0）且有 GT 且开关开 → 为它单独取 IoU 最大未占用 anchor（soft=iou、w=1）
// 5. assign() 结尾：last_neg_max_ = 负样本 max_c sigmoid(logit)（无负样本 = 0）；
//    负样本 w = 1+(k−1)·q_ema 先填（R6 特性 C-soft，用更新前的 q_ema；R3b 开关
//    falloff_skip_starved_gt 可豁免饥饿 GT 中心区负样本），随后
//    q_ema_ 按 β 更新（正样本 += 本轮 iou、非正样本纯衰减——在 soft 计算之后）
//
// 诊断插桩（只读观测，不参与任何选择/权重/状态机计算）全部收敛在 CqglwTaaAssigner::DiagCtx
// ——定义见本文件「诊断插桩上下文」一节，assign() 内只留 begin/note_*/report 调用点。
// 输出文本、打印顺序、计数器语义与探针（test_cqglw_taa_churn_probe 等）的既有约定
// 逐字节不变；手册 docs/开发手册/ai/neural_network/training/cqglw_taa_assigner.md §5.8 为准。

#include "AI/neural_network/training/cqglw_taa_assigner.h"
#include "AI/neural_network/core/ciou_geometry.h"

#include "message/print.hpp"

#include <algorithm>
#include <cmath>
#include <iterator>

namespace AI::neural_network::training {

namespace {

// ─── behavior_rev 展开表（T2）───
// V1 = 2026-10-19 R-Geo 定稿默认（冻结，逐值 = 成员内建默认）；作为"V1 到底等于什么"
// 的可读凭证。V2 = 占位未测试：**与 V1 完全同值**（E3：当前代码下 V1 与 V2 行为必须
// 逐位相同），等实验定型改值时必须同时改手册 §8.4 与预设置。
// t 类型标签与 configure 的读型一一对应：0=float（read_float 兼容 double/float）、
// 1=bool、2=int、3=std::string（conflict_rule 同款字符串读法）。
struct RevKV { const char* key; int t; double f; bool b; int i; const char* s; };
struct RevDefaults { const char* rev; const RevKV* kv; size_t count; };

constexpr RevKV kRevV1Entries[] = {
    // 顺序与 kKeySpecs 前 24 键一致（behavior_rev 自身不入展开表）
    {"topk", 2, 0.0, false, 13, nullptr},
    {"alpha", 0, 0.5, false, 0, nullptr},
    {"beta", 0, 6.0, false, 0, nullptr},
    {"eps", 0, 1e-9, false, 0, nullptr},
    {"top_boost_negmax", 0, 0.5, false, 0, nullptr},
    {"top_boost_ema", 0, 0.9, false, 0, nullptr},
    {"top_boost_gtmin", 0, 0.5, false, 0, nullptr},
    {"boost_ema", 0, 0.9, false, 0, nullptr},
    {"soft_gamma", 0, 6.0, false, 0, nullptr},
    {"soft_floor", 0, 0.5, false, 0, nullptr},
    {"align_ema", 0, 0.9, false, 0, nullptr},
    {"falloff_boost", 0, 5.0, false, 0, nullptr},
    {"greedy_fallback", 1, 0.0, true, 0, nullptr},
    {"falloff_skip_starved_gt", 1, 0.0, false, 0, nullptr},
    {"monitor_interval", 2, 0.0, false, 0, nullptr},
    {"stage_a_score_ema", 0, 0.0, false, 0, nullptr},
    {"conflict_rule", 3, 0.0, false, 0, "order"},
    {"min_pos_iou", 0, 0.0, false, 0, nullptr},
    {"size_select_gamma", 0, 0.0, false, 0, nullptr},
    {"select_w_geo_gamma", 0, 1.0, false, 0, nullptr},
    {"w_geo_boost_enable", 1, 0.0, true, 0, nullptr},
    {"w_geo_boost_min", 0, 0.8, false, 0, nullptr},
    {"w_geo_boost_qmin", 0, 0.1, false, 0, nullptr},
    {"boost_no_align_dilute", 1, 0.0, true, 0, nullptr},
};

// V2 占位记录：与 V1 逐值相同（未测试，不得引入任何行为改动）。改值时同步手册 §8.4。
constexpr RevKV kRevV2Entries[] = {
    {"topk", 2, 0.0, false, 13, nullptr},
    {"alpha", 0, 0.5, false, 0, nullptr},
    {"beta", 0, 6.0, false, 0, nullptr},
    {"eps", 0, 1e-9, false, 0, nullptr},
    {"top_boost_negmax", 0, 0.5, false, 0, nullptr},
    {"top_boost_ema", 0, 0.9, false, 0, nullptr},
    {"top_boost_gtmin", 0, 0.5, false, 0, nullptr},
    {"boost_ema", 0, 0.9, false, 0, nullptr},
    {"soft_gamma", 0, 6.0, false, 0, nullptr},
    {"soft_floor", 0, 0.5, false, 0, nullptr},
    {"align_ema", 0, 0.9, false, 0, nullptr},
    {"falloff_boost", 0, 5.0, false, 0, nullptr},
    {"greedy_fallback", 1, 0.0, true, 0, nullptr},
    {"falloff_skip_starved_gt", 1, 0.0, false, 0, nullptr},
    {"monitor_interval", 2, 0.0, false, 0, nullptr},
    {"stage_a_score_ema", 0, 0.0, false, 0, nullptr},
    {"conflict_rule", 3, 0.0, false, 0, "order"},
    {"min_pos_iou", 0, 0.0, false, 0, nullptr},
    {"size_select_gamma", 0, 0.0, false, 0, nullptr},
    {"select_w_geo_gamma", 0, 1.0, false, 0, nullptr},
    {"w_geo_boost_enable", 1, 0.0, true, 0, nullptr},
    {"w_geo_boost_min", 0, 0.8, false, 0, nullptr},
    {"w_geo_boost_qmin", 0, 0.1, false, 0, nullptr},
    {"boost_no_align_dilute", 1, 0.0, true, 0, nullptr},
};

constexpr RevDefaults kRevs[] = {
    {"V1", kRevV1Entries, std::size(kRevV1Entries)},
    {"V2", kRevV2Entries, std::size(kRevV2Entries)},
};

// rev → 展开 map（typed std::any，喂给 configure 既有 read_int/read_float/read_bool/
// conflict_rule 读型）。调用前 behavior_rev 已被拒收到 "V1"/"V2"，查不到返回空表兜底。
std::map<std::string, std::any> rev_defaults(const std::string& rev) {
    std::map<std::string, std::any> m;
    for (const auto& r : kRevs) {
        if (rev != r.rev) continue;
        for (size_t k = 0; k < r.count; ++k) {
            const RevKV& e = r.kv[k];
            switch (e.t) {
                case 0:  m[e.key] = static_cast<float>(e.f); break;
                case 1:  m[e.key] = e.b; break;
                case 2:  m[e.key] = e.i; break;
                default: m[e.key] = std::string(e.s ? e.s : ""); break;
            }
        }
        break;
    }
    return m;
}

} // namespace

// ─── configure：从参数 map 读取配置 ───
//
// 【可调常量审计（配置驱动完备性，逐项结论）】
// 用户可调参数（下列 25 键 = 24 分配器键 + behavior_rev）权威表已归位到类内
// kKeySpecs（T1 C1，2026-10-25）——loss 只按 config_keys() 透传/序列化，不再持有
// 键名清单；键名清单不再由 yolov8_loss.cpp 硬编码数组给出：
//   topk / alpha / beta / eps / top_boost_negmax / top_boost_ema / top_boost_gtmin / greedy_fallback / boost_ema / soft_gamma / soft_floor / align_ema / stage_a_score_ema / conflict_rule / falloff_boost / falloff_skip_starved_gt / monitor_interval / min_pos_iou / size_select_gamma / select_w_geo_gamma / w_geo_boost_enable / w_geo_boost_min / w_geo_boost_qmin / boost_no_align_dilute / behavior_rev
// 源码内其余字面量逐一判定为**不开放**（理由如下，勿改）：
//   • geo_weight 的 gt_diag² ≤ eps_ 退化判断 —— 复用可配置成员 eps_（非字面量）✓
//   • 阶段A soft 基准门 `!(best_gt > 0.0f)`（assign 内）—— 数学护栏·不开放：
//     候选 iou>0 ⇒ best 严格>0，该式仅防退化/NaN；**不复用可配置 eps_**（eps_ 会被
//     误调放大如 1e-3，把合法 best 误杀 → 全体 soft=0）；
//   • compute_iou 的 1e-9f（area/union 下限）—— 数学退化保护（零面积/零并集不除零），
//     与官方 IoU 实现同款护栏，开放会改变 IoU 语义本身；
//   • sigmoid_ 的 ±100 截断 —— 浮点指数溢出保护，非调参；
//   • 阶段A 心跳的 IoU<0.2 废框判定阈值与整百(%100)周期 —— 纯诊断性普查插桩（只打日志），
//     不参与任何选择/权重/状态机计算，开放无行为收益；
//   • 阶段B 心跳/兜底心跳的「整百」(%100) —— 诊断插桩日志节流周期，不参与任何
//     选择/权重/状态机计算，开放无行为收益；
//   • MONITOR 打印块 GT 尺度三桶边界 50/150（px 对角线，见 ⑤c 注释）—— 纯诊断性
//     分桶插桩（topk=13 假说的用户判据桶口径，只打日志、仅 mon_print 分配），
//     不参与任何选择/权重/状态机计算，开放无行为收益；
//   • soft_b == 1.0f 顶升判定 —— 诊断插桩的精确相等比较，非阈值；
//   • w_geo 的 clamp(0,1)、EMA 初值 1.0（门关语义）—— 数学/状态机定义本身。
void CqglwTaaAssigner::configure(const std::map<std::string, std::any>& params) {
    // ─── behavior_rev：默认值版本锚（T2；生效顺序 = E6 优先级链）───
    // ① 解析新键：缺键 = "V1"；值域只收 "V1"/"V2"，其余（含类型不符）拒收保 "V1"。
    // ② rev 播种**只在 behavior_rev 显式出现时**发生：把展开表里「params 未显式给出」
    //    的键播成该 rev 的默认值（显式键后由下方 read_* 覆盖 —— 显式键永远赢 rev）。
    //    缺键不播种 ⇒ 保持"缺键不动原值"的既有契约，等效 rev=V1（内建默认即 V1 展开
    //    值）——这是 V1 位级保旧的关键：无 rev 键路径与本键引入前逐位相同。
    //    非法 rev 按拒收后的 "V1" 播种（"拒收保 V1" 含播种语义）。
    const std::map<std::string, std::any>* src = &params;
    std::map<std::string, std::any> rev_seeded;
    {
        auto it = params.find("behavior_rev");
        std::string v;
        bool got = false;
        if (it != params.end()) {
            try { v = std::any_cast<std::string>(it->second); got = true; } catch (...) {
                try {
                    const char* s = std::any_cast<const char*>(it->second);
                    if (s) { v = s; got = true; }
                } catch (...) {}
            }
        }
        behavior_rev_ = (got && (v == "V1" || v == "V2")) ? v : std::string("V1");
        if (it != params.end()) {   // 显式出现（含非法值）才播种
            rev_seeded = rev_defaults(behavior_rev_);
            for (const auto& kv : params) rev_seeded[kv.first] = kv.second;   // 显式键覆盖 rev
            src = &rev_seeded;   // 下方全部 read_* 改从合并表读（显式值原样在内）
        }
    }
    auto read_int = [&](const std::string& key, int& out) {
        auto it = src->find(key);
        if (it != src->end()) {   // 边界必须与 find 同容器（rev 播种时 src=&rev_seeded，
                                  // 拿 params.end() 比较属跨容器迭代器比较 UB）
            try {
                if (auto p = std::any_cast<int>(&it->second)) out = *p;
                else if (auto p = std::any_cast<double>(&it->second)) out = (int)*p;  // JSON number
            } catch (...) {}
        }
    };
    auto read_float = [&](const std::string& key, float& out) {
        auto it = src->find(key);
        if (it != src->end()) {   // 同容器边界（见 read_int 处注释）
            // 兼容 double（config_parser 存 JSON number 为 double）与 float（代码路径）
            try { out = (float)std::any_cast<double>(it->second); } catch (...) {
                try { out = std::any_cast<float>(it->second); } catch (...) {}
            }
        }
    };
    auto read_bool = [&](const std::string& key, bool& out) {
        auto it = src->find(key);
        if (it != src->end()) {   // 同容器边界（见 read_int 处注释）
            try {
                if (auto p = std::any_cast<bool>(&it->second)) out = *p;
                else if (auto p = std::any_cast<int>(&it->second)) out = (*p != 0);
                else if (auto p = std::any_cast<double>(&it->second)) out = (*p != 0.0);
            } catch (...) {}
        }
    };
    read_int("topk", topk_);
    read_float("alpha", alpha_);
    read_float("beta", beta_);
    read_float("eps", eps_);
    read_float("top_boost_negmax", negmax_threshold_);
    read_float("top_boost_ema", ema_alpha_);
    read_float("top_boost_gtmin", gtmin_);
    read_float("boost_ema", boost_ema_);
    read_float("soft_gamma", soft_gamma_);   // 阶段A soft 质量分层幂次 γ（默认 6.0）
    // γ≤0 破坏 soft∈(0,1] 界（负 γ 使 pow(ratio,γ)>1，分层反转为奖励劣质样本），
    // 非法值拒收保默认 6.0。
    if (soft_gamma_ <= 0.0f) soft_gamma_ = 6.0f;
    read_float("soft_floor", soft_floor_);   // 阶段A soft 线性下限系数（默认 0.5）
    // floor 超出 [0,1] 值域非法：>1 使下限项 floor×iou > iou ≥ 幂律项，线性下限
    // 反客为主压垮分层；<0 产生负 soft 破坏 t∈[0,1] 界。**0 合法**（= 关闭下限，
    // 逐位退化 R4 纯幂律），不得拒收；非法值拒收保默认 0.5。
    if (soft_floor_ < 0.0f || soft_floor_ > 1.0f) soft_floor_ = 0.5f;
    read_float("align_ema", align_ema_);     // 阶段B 选样键滑窗惯性 λ（默认 0.9）
    // λ 值域：**0 合法** = 关闭时间滑窗（选样键回到本轮 align——准确说为本轮代表 align =
    // 该 anchor 对各候选 GT 的最大 align；单 GT 时即本轮 align，与 R4 逐位等价）；
    // λ>=1 非法（λ=1 记忆永不吸收新 align → 锁死为陈旧常量 → 平局；
    // >1 发散放大破坏记忆有界性）；<0 产生负键破坏排序语义。非法值拒收保默认 0.9。
    if (align_ema_ < 0.0f || align_ema_ >= 1.0f) align_ema_ = 0.9f;
    read_float("stage_a_score_ema", stage_a_score_ema_);   // 阶段A 选样键 score EMA 惯性 λ（默认 0.0=关闭）
    // λ 值域对齐 align_ema 先例：**0 合法** = 关闭滑窗（选样键回到本轮 score——
    // 0·旧 + 1·score 与本轮 score 逐位等价 ⇒ 缺省位级保旧）；
    // λ>=1 非法（λ=1 记忆永不吸收新 score → 锁死为陈旧常量 → 平局；>1 发散破坏
    // 记忆有界性）；<0 产生负键破坏排序语义。非法值拒收保默认 0.0。
    if (stage_a_score_ema_ < 0.0f || stage_a_score_ema_ >= 1.0f) stage_a_score_ema_ = 0.0f;
    {
        // conflict_rule：仅收 "order"/"iou"（std::string 与 C 字面量两型）；
        // 键缺失不动；非法值（含类型不符/拒收态）一律保 "order"。
        auto it = src->find("conflict_rule");
        if (it != src->end()) {   // 同容器边界（见 read_int 处注释）
            std::string v;
            bool got = false;
            try { v = std::any_cast<std::string>(it->second); got = true; } catch (...) {
                try {
                    const char* s = std::any_cast<const char*>(it->second);
                    if (s) { v = s; got = true; }
                } catch (...) {}
            }
            conflict_rule_ = (got && (v == "order" || v == "iou")) ? v : std::string("order");
        }
    }
    read_float("falloff_boost", falloff_boost_);   // 负样本 q_ema 加权系数 k（默认 5.0）
    // k 值域：**k=1 合法** = 完全关闭（w_neg 恒 1，逐位退化旧行为）；
    // k<1 非法（<0 产生负权重反转压制方向、0<k<1 使高 q_ema 锚被减压语义颠倒）。
    // 非法值拒收保默认 5.0。
    if (falloff_boost_ < 1.0f) falloff_boost_ = 5.0f;
    read_bool("greedy_fallback", greedy_fallback_);
    read_bool("falloff_skip_starved_gt", falloff_skip_starved_gt_);   // R3b：饥饿 GT 中心区负样本豁免 falloff 加权（默认 false = 现行为）
    read_int("monitor_interval", monitor_interval_);   // 分配聚合监控节流（默认 0=完全关闭，零新增日志零行为变化）
    // 值域：0 合法 = 关闭（默认）；<0 非法拒收保 0（负间隔无语义，留着会把 % 运算打成未定义行为边缘）。
    // 只读诊断——不参与任何选择/权重/状态机计算（与阶段切换/心跳/废框普查同款定位）。
    if (monitor_interval_ < 0) monitor_interval_ = 0;
    read_float("min_pos_iou", min_pos_iou_);   // 正样本 IoU 下限（默认 0=关闭）
    // 值域 [0,1]：>1 使全部候选被过滤（IoU≤1 恒 < 阈值）→ 全体 GT 饥饿，无意义；
    // <0 产生与 0 等价的空过滤但属输入错误；NaN 两比较皆假无法自愈。0 合法=关闭
    //（缺省位级保旧）。非法拒收保 0（NaN 经 !(a&&b) 模式一并拒收）。
    if (!(min_pos_iou_ >= 0.0f && min_pos_iou_ <= 1.0f)) min_pos_iou_ = 0.0f;
    read_float("size_select_gamma", size_select_gamma_);   // R1 选样键尺寸因子幂次 γ（默认 0=关闭）
    // 值域 [0,+∞)：**0 合法** = 关闭（缺省位级保旧，选样键不乘 f、调用点早退热路径
    // 零运算；实验臂 0/0.5/1.0）；<0 非法拒收保 0（负 γ 使 f=(gt/pred)^γ>1 反向放大
    // 超尺寸 pred 键值，排序语义颠倒）；NaN 经 !(a>=0) 模式一并拒收保 0；上限不设
    //（γ 越大对超尺寸 pred 压制越强，pow 下溢为 0 只是排序垫底，无越界风险）。
    if (!(size_select_gamma_ >= 0.0f)) size_select_gamma_ = 0.0f;
    read_float("select_w_geo_gamma", select_w_geo_gamma_);   // R-Geo 选样键 w_geo 幂次 γ（默认 1.0=线性乘）
    // 值域 [0,+∞)：0 合法=关闭（选样键不乘 w_geo，调用点早退位级保旧）；
    // <0 非法拒收保 0（负 γ 使 w_geo^γ>1 反向放大偏心锚，排序颠倒）；
    // NaN 经 !(a>=0) 一并拒收；默认 1.0=线性乘。
    if (!(select_w_geo_gamma_ >= 0.0f)) select_w_geo_gamma_ = 0.0f;
    read_bool("w_geo_boost_enable", w_geo_boost_enable_);   // 默认 true
    read_float("w_geo_boost_min", w_geo_boost_min_);        // R-Geo w_geo 顶升门槛（居中程度）
    // 值域 [0,1]：非法拒收保 0.8
    if (!(w_geo_boost_min_ >= 0.0f && w_geo_boost_min_ <= 1.0f)) w_geo_boost_min_ = 0.8f;
    read_float("w_geo_boost_qmin", w_geo_boost_qmin_);      // R-Geo w_geo 顶升最低 q_ema（须有正样本历史）
    // 值域 [0,1)：非法拒收保 0.1（>=1 使路径 2 永不命中，无意义）
    if (!(w_geo_boost_qmin_ >= 0.0f && w_geo_boost_qmin_ < 1.0f)) w_geo_boost_qmin_ = 0.1f;
    read_bool("boost_no_align_dilute", boost_no_align_dilute_);   // 默认 true（R2 消费）
}

// ─── 内部 sigmoid（数值稳定）───

float CqglwTaaAssigner::sigmoid_(float x) {
    x = std::min(std::max(x, -100.0f), 100.0f);
    return 1.0f / (1.0f + std::exp(-x));
}

// ─── 计算两个 ltrb 框的 IoU ───

float CqglwTaaAssigner::compute_iou(float al, float at, float ar, float ab,
                                    float bl, float bt, float br, float bb) {
    const float ix1 = std::max(al, bl), iy1 = std::max(at, bt);
    const float ix2 = std::min(ar, br), iy2 = std::min(ab, bb);
    const float inter = std::max(0.0f, ix2 - ix1) * std::max(0.0f, iy2 - iy1);
    const float area_a = std::max((ar - al) * (ab - at), 1e-9f);
    const float area_b = std::max((br - bl) * (bb - bt), 1e-9f);
    const float union_a = area_a + area_b - inter;
    return (union_a > 1e-9f) ? (inter / union_a) : 0.0f;
}

// ─── 几何门控 w_geo（GT 对角线归一；stop-gradient：反向当常量）───
// ρ² = (pred_cx−gt_cx)²+(pred_cy−gt_cy)²（pred 中心 = ltrb 中点；走 ciou_geometry.h
//     的 CIoU ρ² 单一事实源，与 loss 侧 ciou_forward/ciou_grad 同一纯函数）
// gt_diag² = (gt.r−gt.l)² + (gt.b−gt.t)²（**GT 自身**对角线，不是两框外接矩形）
// w = clamp(1 − ρ²/gt_diag², 0, 1)；gt_diag² ≤ eps（退化 GT）时 w = 1。
//
// 数学性质（改法2 的存在意义）：pred 中心在 GT 内 ⇒ ρ ≤ gt_diag/2 ⇒ w ≥ 0.75；
// pred 中心偏出 GT 可深压至 0 —— 大框边角重叠/偏心框正是要拦的废框。
// 旧式分母取两框最小外接矩形对角线 c²，导致 IoU>0 候选必 ρ²<c²/4 ⇒ w>0.75 恒成立，
// 「压废框」不可达，故弃用。

float CqglwTaaAssigner::geo_weight(const std::array<float, 4>& pb, const Target& gt) const {
    const float pl = pb[0], pt = pb[1], pr = pb[2], pbot = pb[3];
    const float pcx = (pl + pr) * 0.5f, pcy = (pt + pbot) * 0.5f;
    const float gcx = (gt.l + gt.r) * 0.5f, gcy = (gt.t + gt.b) * 0.5f;
    // ρ²：CIoU 中心距单一事实源（与 loss 共用，避免两处各写一份）
    const float rho2 = core::ciou_center_dist2(pcx, pcy, gcx, gcy);
    // 分母 = GT 自身对角线平方（与 pred 无关）
    const float gdx = gt.r - gt.l, gdy = gt.b - gt.t;
    const float gt_diag2 = gdx * gdx + gdy * gdy;
    if (gt_diag2 <= eps_) return 1.0f;         // 退化 GT（零尺寸）→ 不门控
    const float w = 1.0f - rho2 / gt_diag2;
    return std::min(1.0f, std::max(0.0f, w));
}

// ─── R1 选样键尺寸因子 f = min(1, (gt_area/pred_area)^γ) ───
// 只由选样循环在 size_select_gamma_>0 时调用（γ≤0 调用点早退 ⇒ 本函数与 pow
// 零发生，缺省热路径零运算位级保旧）。
// 面积取正：坐标可能越界/为负（如 y=-0.0、x+w>画布宽），各维先取差的绝对值
// 再乘，防负面积把比值方向翻转。
// 退化框（任一面积 ≤ eps，与 geo_weight 的退化判断同用可配置 eps_）f=1 不惩罚；
// gt_area ≥ pred_area（pred 不大于 GT）⇒ r ≥ 1 ⇒ f=1 提前返回，省一次 pow。
// 只进选样键（S4 排序），不改成员资格/兜底/记忆/权重。
float CqglwTaaAssigner::size_select_factor(const std::array<float, 4>& pb, const Target& gt) const {
    const float gw = std::abs(gt.r - gt.l), gh = std::abs(gt.b - gt.t);
    const float pw = std::abs(pb[2] - pb[0]), ph = std::abs(pb[3] - pb[1]);
    const float gt_area = gw * gh, pred_area = pw * ph;
    if (!(gt_area > eps_) || !(pred_area > eps_)) return 1.0f;   // 退化框不惩罚
    const float r = gt_area / pred_area;
    if (r >= 1.0f) return 1.0f;                                  // pred ≤ GT ⇒ f=1（含防 pow 上溢）
    return std::pow(r, size_select_gamma_);                      // r<1、γ>0 ⇒ f∈(0,1) 压键
}

// ─── 诊断插桩上下文 DiagCtx（2026-10-25 自 assign() 主体外提）───────────────
// 定位不变：只读观测面，不参与任何选择/权重/状态机计算。assign() 内只保留
// begin/note_pos/note_fallback/observe_boost/report 几个调用点；
// **输出文本、打印顺序、计数器与累加语义与拆分前逐字节/逐位一致**——
// 探针（test_cqglw_taa_churn_probe / test_yolov8_fp16_e2e / test_cqglw_taa_targeted
// 等）不修改即用。计数器是类成员（跨 assign 累计、测试经 getter 断言），
// 本结构只经 self 指针读写（成员均为 mutable，const assign 内合法）。
//
// 时间线（与拆分前 assign() 的执行序一一对应，勿调换）：
//   begin()          ① 阶段切换沿 / ② 阶段心跳计数 / ⑤ MONITOR 节流 + ⑤b 预分配
//   note_pos()       在第 3 步 soft 循环内逐正样本累计（②b 废框普查 + ⑤b 聚合）
//   note_fallback()  在第 4 步贪心兜底内逐补入锚累计（同上两个口径）
//   observe_boost()  第 3 步软标签循环之后：阶段B 顶升观察（首次打印）
//   report_fallback()第 4 步循环之后：③ 兜底触发日志 + 累计补入计数
//   report()         第 5 步正负统计之后、第 6 步 update_neg_max 之前：
//                    ②b 阶段A 整百心跳（读上一轮 last_neg_max_）+ ⑤c MONITOR 输出
struct CqglwTaaAssigner::DiagCtx {
    const CqglwTaaAssigner* self = nullptr;

    // 本次 assign 的只读输入（不拥有）
    const std::vector<std::pair<float, float>>* anchor_centers = nullptr;
    const std::vector<std::array<float, 4>>* pred_boxes = nullptr;
    const std::vector<Target>* gt_targets = nullptr;
    size_t num_pred = 0;
    size_t num_gt = 0;
    bool phase_b = false;
    bool mon_print = false;   // 本次 assign 是否落在 MONITOR 打印节拍上（interval>0 且整除）

    // ③ 本次 assign 实际兜底补入的 GT 数（per-GT 口径）
    int fallback_added = 0;

    // ②b 阶段A 废框普查累加器（整百心跳消费；阶段B 不累计）
    float pa_sum_t = 0.0f;        // 全部正样本 t 之和
    int   pa_pos = 0;             // 正样本计数
    int   pa_waste = 0;           // IoU<0.2 正样本（废框）计数
    float pa_waste_sum_t = 0.0f;  // 废框 t 之和

    // ⑤b MONITOR 聚合累加器（窗口 = 本次 assign）
    float mon_iou_sum = 0.0f, mon_soft_sum = 0.0f;
    float mon_wgeo_sum = 0.0f, mon_t_sum = 0.0f;
    int mon_n = 0;         // 已聚合正样本数
    int mon_waste = 0;     // iou<0.2 废框计数（与阶段A 普查同口径 0.2）
    int mon_wgeo_low = 0;  // 死正样本：w_geo<0.25（回拉梯度不足满值四分之一）
    std::vector<int> mon_gt_pos, mon_gt_waste, mon_gt_fb;
    std::vector<float> mon_gt_tsum;
    std::vector<unsigned char> mon_gt_bk;   // 每 GT 桶下标 0小/1中/2大
    float mon_pgr_sum[3] = {0.0f, 0.0f, 0.0f};   // pred/GT 面积比和（按桶）
    int   mon_pgr_hist[18] = {0};                // [桶*6 + 箱]，箱界 [1,2,3,5,10)

    // GT 尺度桶界（单源；⑤b 预分桶与 ⑤c 打印块共用，防两处字面量漂移）
    static constexpr float kMonBkS = 50.0f;    // 小：对角线 < 50 px
    static constexpr float kMonBkM = 150.0f;   // 中：50 ≤ d ≤ 150 px（大：> 150）

    void begin();
    void note_pos(size_t i, size_t j, float iou, float soft, float w_geo, float t);
    void note_fallback(size_t j, size_t pred_i, float iou, float soft);
    void observe_boost(const std::vector<char>& is_pos,
                       const std::vector<int>& gt_inds,
                       const std::vector<std::vector<float>>& iou_m);
    void report_fallback(float ema);
    void report(int num_pos, const std::vector<char>& is_pos);
};

void CqglwTaaAssigner::DiagCtx::begin() {
    // ── ① 阶段切换 A→B：in_phase_b_ 的 false→true 沿；首次 _log 详版，其后 _log 计数 ──
    // （D3 修复：用户训练日志只留 _log 级，原 _inf 不落盘 = 观测盲）
    if (phase_b && !self->in_phase_b_) {
        ++self->phase_switch_count_;
        if (!self->logged_phase_b_) {
            self->logged_phase_b_ = true;
            print(MES::_log,
                  "[CQGLW-TAA] 阶段切换 A→B（首次）: ema={} 阈值={} num_gt={} num_pred={} 切换序号={}",
                  self->ema_, self->negmax_threshold_, num_gt, num_pred,
                  self->phase_switch_count_);
        } else {
            print(MES::_log,
                  "[CQGLW-TAA] 阶段切换 A→B: ema={} 阈值={} 切换序号={}",
                  self->ema_, self->negmax_threshold_, self->phase_switch_count_);
        }
    }
    self->in_phase_b_ = phase_b;   // 记录本次所处阶段，供下次沿检测（时序不变）

    // ── ② 阶段B 心跳（阶段A 不打，避免前期刷屏）；阶段A 计数另作废框普查 ──
    if (phase_b) {
        ++self->phase_b_calls_;
        if (self->phase_b_calls_ % 100 == 0) {   // 整百心跳
            print(MES::_log,
                  "[CQGLW-TAA] 阶段B 心跳: 第{}次 assign, ema={}, 切换序号={}",
                  self->phase_b_calls_, self->ema_, self->phase_switch_count_);
        }
    } else {
        ++self->phase_a_calls_;   // 阶段A 废框普查计数（心跳在兜底与正负统计后按整百打出）
    }

    // ── ⑤ MONITOR 聚合节流：monitor_interval>0 才递增；0 = 完全关闭零成本 ──
    // 聚合窗口 = 单次 assign 内；节拍不因空 GT 提前返回跳变（计数已在此递增）
    if (self->monitor_interval_ > 0) {
        ++self->monitor_assign_count_;
        mon_print = (self->monitor_assign_count_ % self->monitor_interval_) == 0;
    }

    // ── ⑤b 预分配（仅 mon_print 那次 assign；monitor_interval=0 时零分配零日志）──
    if (mon_print && num_gt > 0) {
        mon_gt_pos.assign(num_gt, 0);
        mon_gt_waste.assign(num_gt, 0);
        mon_gt_tsum.assign(num_gt, 0.0f);
        mon_gt_fb.assign(num_gt, 0);
        // 每 GT 预分桶（与 ⑤c b_gt 判定同值同常量，防面积比累计与打印桶错位）
        mon_gt_bk.assign(num_gt, 0);
        for (size_t j = 0; j < num_gt; ++j) {
            const Target& g = (*gt_targets)[j];
            const float dx = g.r - g.l, dy = g.b - g.t;
            const float d = std::sqrt(dx * dx + dy * dy);
            mon_gt_bk[j] = static_cast<unsigned char>(d < kMonBkS ? 0 : (d <= kMonBkM ? 1 : 2));
        }
    }
}

void CqglwTaaAssigner::DiagCtx::note_pos(
    size_t i, size_t j, float iou, float soft, float w_geo, float t) {

    // ── ②b 废框普查累计（只统计阶段A；t = soft×w 消费式现场值）──
    if (!phase_b) {
        pa_sum_t += t;
        ++pa_pos;
        if (iou < 0.2f) {   // IoU<0.2 废框判定阈值（诊断性，不开放）
            ++pa_waste;
            pa_waste_sum_t += t;
        }
    }

    if (!mon_print) return;
    // ── ⑤b MONITOR 聚合（只读诊断：iou/soft/w_geo/t 来自本次已算值，不重算任何选择/权重）──
    mon_iou_sum += iou;
    mon_soft_sum += soft;
    mon_wgeo_sum += w_geo;
    if (w_geo < 0.25f) ++mon_wgeo_low;   // 死正样本（w_geo<0.25 判据见 apply 侧注释）
    mon_t_sum += t;
    ++mon_n;
    if (iou < 0.2f) ++mon_waste;
    // topk 假说 GT 尺度分桶：记入所分配 GT
    if (j < num_gt) {
        ++mon_gt_pos[j];
        mon_gt_tsum[j] += t;
        if (iou < 0.2f) ++mon_gt_waste[j];
        // pred/GT 面积比（尺度失配）——与 mon_gt_pos 同守卫同刻累计
        if (j < mon_gt_bk.size()) {
            const auto& pb = (*pred_boxes)[i];
            const Target& g = (*gt_targets)[j];
            const float pga = std::max(0.0f, pb[2] - pb[0])
                            * std::max(0.0f, pb[3] - pb[1]);
            const float gta = std::max(0.0f, g.r - g.l)
                            * std::max(0.0f, g.b - g.t);
            if (gta > 0.0f) {
                const float pgr = pga / gta;
                const int bk = mon_gt_bk[j];
                mon_pgr_sum[bk] += pgr;
                const int hb = pgr < 1.0f ? 0 : pgr < 2.0f ? 1 : pgr < 3.0f ? 2
                             : pgr < 5.0f ? 3 : pgr < 10.0f ? 4 : 5;
                ++mon_pgr_hist[bk * 6 + hb];
            }
        }
    }
}

void CqglwTaaAssigner::DiagCtx::note_fallback(
    size_t j, size_t pred_i, float iou, float soft) {

    // ── ②b 同步补入（兜底不经 soft 循环，不补则已移到兜底后的心跳与最终正样本集不符）──
    // 仅阶段A 心跳消费（阶段B 不打印，累计无影响）；t = soft×w = soft（兜底 w=1）
    pa_sum_t += soft;
    ++pa_pos;
    if (iou < 0.2f) {
        ++pa_waste;
        pa_waste_sum_t += soft;
    }

    if (!mon_print) return;
    // ── ⑤b MONITOR 聚合同步补入：兜底不走 w_geo 门控，当次实际生效 w=1.0 ──
    mon_iou_sum += iou;
    mon_soft_sum += soft;
    mon_wgeo_sum += 1.0f;
    mon_t_sum += soft;
    ++mon_n;
    if (iou < 0.2f) ++mon_waste;
    if (j < num_gt) {
        ++mon_gt_pos[j];
        mon_gt_tsum[j] += soft;
        if (iou < 0.2f) ++mon_gt_waste[j];
        ++mon_gt_fb[j];   // fb：该 GT 本窗口被贪心兜底补入（每 GT 每次 assign 至多 1）
        if (j < mon_gt_bk.size()) {
            const auto& pb = (*pred_boxes)[pred_i];   // 兜底锚 pred 索引为 pred_i（非循环 i）
            const Target& g = (*gt_targets)[j];
            const float pga = std::max(0.0f, pb[2] - pb[0])
                            * std::max(0.0f, pb[3] - pb[1]);
            const float gta = std::max(0.0f, g.r - g.l)
                            * std::max(0.0f, g.b - g.t);
            if (gta > 0.0f) {
                const float pgr = pga / gta;
                const int bk = mon_gt_bk[j];
                mon_pgr_sum[bk] += pgr;
                const int hb = pgr < 1.0f ? 0 : pgr < 2.0f ? 1 : pgr < 3.0f ? 2
                             : pgr < 5.0f ? 3 : pgr < 10.0f ? 4 : 5;
                ++mon_pgr_hist[bk * 6 + hb];
            }
        }
    }
}

void CqglwTaaAssigner::DiagCtx::observe_boost(
    const std::vector<char>& is_pos,
    const std::vector<int>& gt_inds,
    const std::vector<std::vector<float>>& iou_m) {

    // ── 诊断插桩 ④：阶段B 顶升观察（任一正样本 soft_B==1.0 即顶升，与主路径同判据）──
    // 判据用新 per-anchor soft_B 双路径公式（读 q_ema_，与本轮 soft 计算同源同记忆时刻、
    // 同 w_geo 门槛——经下方 lambda 共享，防两处逻辑漂移）。只打一次。
    if (!phase_b || self->boost_logged_) return;
    const bool q_valid = (self->q_ema_.size() == num_pred);   // 首帧未挂载 → 全 0
    auto phase_b_soft = [&](size_t i) -> float {
        const float q = (q_valid ? self->q_ema_[i] : 0.0f);
        if (self->gtmin_ <= self->eps_) return 1.0f;   // gtmin 关闭 → 恒顶（现行为）
        const bool path_q = (q >= self->gtmin_);
        const size_t j = static_cast<size_t>(gt_inds[i]);
        const bool path_geo = self->w_geo_boost_enable_
                           && (j < num_gt)
                           && (self->geo_weight((*pred_boxes)[i], (*gt_targets)[j])
                               >= self->w_geo_boost_min_)
                           && (q >= self->w_geo_boost_qmin_);
        return (path_q || path_geo) ? 1.0f : std::min(1.0f, q / self->gtmin_);
    };
    bool any_boost = false;
    for (size_t i = 0; i < num_pred && !any_boost; ++i) {
        if (!is_pos[i]) continue;
        if (phase_b_soft(i) == 1.0f) any_boost = true;
    }
    if (!any_boost) return;

    // [P2-6] detail 字符串只在**将要打印**时才拼：未顶升的 phase-B 轮次（占绝大多数）
    // 只做标量判定就退出，避免每轮都白拼一次 detail。
    std::string detail;
    for (size_t i = 0; i < num_pred; ++i) {
        if (!is_pos[i]) continue;
        const float q = (q_valid ? self->q_ema_[i] : 0.0f);
        const float soft_b = phase_b_soft(i);   // 与主路径一致的双路径 soft
        // anchor 网格中心（与候选判定同口径：缺省回退 pred_box 中点）
        float cx, cy;
        if (i < anchor_centers->size()) {
            cx = (*anchor_centers)[i].first;
            cy = (*anchor_centers)[i].second;
        } else {
            cx = ((*pred_boxes)[i][0] + (*pred_boxes)[i][2]) * 0.5f;
            cy = ((*pred_boxes)[i][1] + (*pred_boxes)[i][3]) * 0.5f;
        }
        // 与所分配 GT 的 IoU（正样本恒有有效 gt_inds；防御越界写 0）
        float iou_i = 0.0f;
        {
            const size_t j = static_cast<size_t>(gt_inds[i]);
            if (j < num_gt) iou_i = iou_m[i][j];
        }
        detail += " anchor" + std::to_string(i) + "(gt=" +
                  std::to_string(gt_inds[i]) + " q_ema=" +
                  std::to_string(q) + " gtmin=" + std::to_string(self->gtmin_) +
                  " soft=" + std::to_string(soft_b) +
                  " cx=" + std::to_string(cx) +
                  " cy=" + std::to_string(cy) +
                  " iou=" + std::to_string(iou_i) + ")";
    }
    self->boost_logged_ = true;
    print(MES::_log, "[CQGLW-TAA] 阶段B 顶升观察（首次）: ema={}{}", self->ema_, detail);
}

void CqglwTaaAssigner::DiagCtx::report_fallback(float ema) {
    // ── 诊断插桩 ③：实际补了才打；fallback_calls_ = 累计补入 GT 次数（R3a per-GT 口径）；
    // 首次 _war 详版，其后跨过整百打 _log（补入数 ≥1/次，按「区间跨百」判定防跳节拍）──
    if (fallback_added <= 0) return;
    const int calls_before = self->fallback_calls_;   // 等价于循环前的值（本 assign 只在此处累加）
    self->fallback_calls_ += fallback_added;
    if (!self->fallback_logged_) {
        self->fallback_logged_ = true;
        print(MES::_war,
              "[CQGLW-TAA] 贪心兜底触发（首次）: per-GT 饥饿补入={} gt数={} ema={} 累计补入={}",
              fallback_added, num_gt, ema, self->fallback_calls_);
    } else if (self->fallback_calls_ / 100 > calls_before / 100) {
        print(MES::_log,
              "[CQGLW-TAA] 贪心兜底触发: 本轮补入={} gt数={} ema={} 累计补入={}",
              fallback_added, num_gt, ema, self->fallback_calls_);
    }
}

void CqglwTaaAssigner::DiagCtx::report(int num_pos, const std::vector<char>& is_pos) {
    // ── 诊断插桩 ②b：阶段A 废框普查心跳（整百周期与 IoU<0.2 阈值均诊断性，不开放）──
    // 位置：贪心兜底与正负统计之后、update_neg_max 之前 ⇒ 心跳反映本轮最终正样本集；
    // neg=上轮结尾写入值（update_neg_max 尚未执行），即本次开头 ema 更新的输入。
    if (!phase_b && self->phase_a_calls_ % 100 == 0) {
        const float avg_t = pa_pos > 0 ? pa_sum_t / static_cast<float>(pa_pos) : 0.0f;
        const float avg_waste_t =
            pa_waste > 0 ? pa_waste_sum_t / static_cast<float>(pa_waste) : 0.0f;
        print(MES::_log,
              "[CQGLW-TAA] 阶段A 废框普查心跳: 第{}次 assign, 正样本={}, 平均t={:.6f}, "
              "IoU<0.2 废框数={}, 废框平均t={:.6f}, ema={:.6f}, neg={:.6f}, thr={:.6f}",
              self->phase_a_calls_, pa_pos, avg_t, pa_waste, avg_waste_t, self->ema_,
              self->last_neg_max_, self->negmax_threshold_);
    }

    // ── 诊断插桩 ⑤c：MONITOR 分配时刻聚合输出（mon_print 那次 assign 打一条）──
    // 字段全部来自本窗口（该次 assign）内已算值：IoU=分配时刻 pred vs assigned GT 的
    // iou_m 现场值；soft=阶段公式后 target_scores；w_geo=CIoU 中心距门控现场值
    //（兜底补入者不走门控记实际生效 w=1.0）；t=最终有效目标 soft×w。
    // num_gt=该样本 GT 数（供密集度分桶诊断）；wgeo<0.25=死正样本计数/聚合正样本数。
    // gt_diag=该样本全部 GT 对角线（像素）的 min/med/max（med=排序后中间，
    // 偶数个取上中位 diags[size/2]）；gts/gtm/gtl=小/中/大 GT 尺寸桶的
    // {GT数, 正样本总数, 废框数(iou<0.2), t和}；桶不变式 Σ桶GT数==num_gt、Σ桶pos==mon_n。
    // fbk=小/中/大桶贪心兜底补入 GT 数（本窗口，per-GT 按桶聚合）；不变式
    // 0≤fbk[k]≤gt数[k]；判据用途：兜底率=Σfbk/Σgt数——识别「min_pos_iou 过滤后
    // 小 GT 全靠兜底补入」（13 垃圾换 1 垃圾），是三臂对照判据树的第三要素。
    // pgrs=每桶 pred/GT 面积比和（均值=pgrs/Σ箱，Σ箱≤该桶 pos 因退化GT跳过）；
    // pgrh[sml]=各桶 6 箱直方，箱序 [<1,1-2,2-3,3-5,5-10,≥10]（箱界 [1,2,3,5,10)
    // 覆盖判据阈值 2/3——中位箱落 [3,5) 即「预测框面积 ≥3 倍 GT」）。
    // 锚点指纹=正样本索引升序前 5 个 + 网格中心归一化 cx/cy（除以该次 assign 全体
    // anchor 中心的最大坐标，近似 [0,1]——assigner 不知图尺寸，用 anchor 最大中心做基准）。
    if (!mon_print) return;
    {
        const float inv_n = mon_n > 0 ? 1.0f / static_cast<float>(mon_n) : 0.0f;
        // 归一基准：全图 anchor 中心最大坐标（防 0 除）
        float max_cx = 0.0f, max_cy = 0.0f;
        for (const auto& ac : *anchor_centers) {
            if (ac.first > max_cx) max_cx = ac.first;
            if (ac.second > max_cy) max_cy = ac.second;
        }
        const float inv_cx = max_cx > 0.0f ? 1.0f / max_cx : 1.0f;
        const float inv_cy = max_cy > 0.0f ? 1.0f / max_cy : 1.0f;
        // topk 假说 GT 尺度三桶（桶界单源 kMonBkS/kMonBkM——与 ⑤b 预分桶同值）
        int b_gt[3] = {0, 0, 0}, b_pos[3] = {0, 0, 0}, b_waste[3] = {0, 0, 0};
        int b_fb[3] = {0, 0, 0};   // 各桶兜底补入 GT 数（fbk；与 gts/gtm/gtl 同桶序）
        float b_tsum[3] = {0.0f, 0.0f, 0.0f};
        std::vector<float> diags;
        diags.reserve(num_gt);
        for (size_t j = 0; j < num_gt; ++j) {
            const Target& g = (*gt_targets)[j];
            const float dx = g.r - g.l, dy = g.b - g.t;
            const float d = std::sqrt(dx * dx + dy * dy);
            diags.push_back(d);
            const int bk = d < kMonBkS ? 0 : (d <= kMonBkM ? 1 : 2);
            ++b_gt[bk];
            // mon_gt_fb 与 mon_gt_pos 同门同尺寸一起 assign，共用同一守卫
            if (j < mon_gt_pos.size()) {
                b_pos[bk] += mon_gt_pos[j];
                b_waste[bk] += mon_gt_waste[j];
                b_tsum[bk] += mon_gt_tsum[j];
                b_fb[bk] += mon_gt_fb[j];
            }
        }
        // min/med/max（med=排序后中间，偶数个取上中位 diags[size/2]）
        std::sort(diags.begin(), diags.end());
        const float d_min = diags.front(), d_max = diags.back();
        const float d_med = diags[diags.size() / 2];
        std::string anchors;   // 只在将要打印时才拼
        int shown = 0;
        for (size_t i = 0; i < num_pred && shown < 5; ++i) {
            if (!is_pos[i]) continue;
            float cx, cy;   // 网格中心（与候选判定同口径：缺省回退 pred_box 中点）
            if (i < anchor_centers->size()) {
                cx = (*anchor_centers)[i].first;
                cy = (*anchor_centers)[i].second;
            } else {
                cx = ((*pred_boxes)[i][0] + (*pred_boxes)[i][2]) * 0.5f;
                cy = ((*pred_boxes)[i][1] + (*pred_boxes)[i][3]) * 0.5f;
            }
            if (!anchors.empty()) anchors += " ";
            anchors += "#" + std::to_string(i) + "(" +
                       std::to_string(cx * inv_cx) + "," + std::to_string(cy * inv_cy) + ")";
            ++shown;
        }
        print(MES::_log,
              "[CQGLW-TAA] MONITOR: 第{}次 assign, phase={}, num_pos={}, iou均={:.6f}, "
              "soft均={:.6f}, w_geo均={:.6f}, t均={:.6f}, 废框数(iou<0.2)={}, "
              "num_gt={}, wgeo<0.25={}/{}, "
              "gt_diag={:.1f}/{:.1f}/{:.1f}, gts={}/{}/{}/{:.6f}, "
              "gtm={}/{}/{}/{:.6f}, gtl={}/{}/{}/{:.6f}, "
              "fbk={}/{}/{}, "
              "pgrs={:.3f}/{:.3f}/{:.3f}, "
              "pgrhs={}/{}/{}/{}/{}/{}, "
              "pgrhm={}/{}/{}/{}/{}/{}, "
              "pgrhl={}/{}/{}/{}/{}/{}, "
              "锚点前5=[{}]",
              self->monitor_assign_count_, phase_b ? "B" : "A", num_pos,
              mon_iou_sum * inv_n, mon_soft_sum * inv_n, mon_wgeo_sum * inv_n,
              mon_t_sum * inv_n, mon_waste, num_gt, mon_wgeo_low, mon_n,
              d_min, d_med, d_max,
              b_gt[0], b_pos[0], b_waste[0], b_tsum[0],
              b_gt[1], b_pos[1], b_waste[1], b_tsum[1],
              b_gt[2], b_pos[2], b_waste[2], b_tsum[2],
              b_fb[0], b_fb[1], b_fb[2],
              mon_pgr_sum[0], mon_pgr_sum[1], mon_pgr_sum[2],
              mon_pgr_hist[0], mon_pgr_hist[1], mon_pgr_hist[2],
              mon_pgr_hist[3], mon_pgr_hist[4], mon_pgr_hist[5],
              mon_pgr_hist[6], mon_pgr_hist[7], mon_pgr_hist[8],
              mon_pgr_hist[9], mon_pgr_hist[10], mon_pgr_hist[11],
              mon_pgr_hist[12], mon_pgr_hist[13], mon_pgr_hist[14],
              mon_pgr_hist[15], mon_pgr_hist[16], mon_pgr_hist[17],
              anchors);
    }
}

// ─── 分配主流程 ───

mylib::result<AssignerResult> CqglwTaaAssigner::assign(
    const std::vector<std::pair<float, float>>& anchor_centers,
    const std::vector<std::array<float, 4>>& pred_boxes,
    const std::vector<std::vector<float>>& pred_scores,
    const std::vector<Target>& gt_targets) const {

    // ── 0. 状态机开头：用上一次的 negMax 更新 EMA → 判定阶段 ──
    // （一步滞后语义，沿用旧 top_boost；初值 ema_=last_neg_max_=1.0 = 门关）
    ema_ = ema_alpha_ * ema_ + (1.0f - ema_alpha_) * last_neg_max_;
    const bool phase_b = (ema_ < negmax_threshold_);

    AssignerResult result;
    const size_t num_pred = pred_boxes.size();
    const size_t num_gt = gt_targets.size();
    const size_t num_classes = pred_scores.empty() || pred_scores[0].empty()
                               ? 0 : pred_scores[0].size();

    // ── 诊断插桩（① 阶段切换沿 / ② 阶段心跳计数 / ⑤ MONITOR 节流 + ⑤b 预分配）──
    // 外提至 DiagCtx（定义见上）：只读观测，不参与任何选择/权重/状态机计算。
    // 位置不变——仍在空 GT / 空预测提前返回之前（① ② ⑤ 计数不因早退跳变）。
    DiagCtx dg;
    dg.self = this;
    dg.anchor_centers = &anchor_centers;
    dg.pred_boxes = &pred_boxes;
    dg.gt_targets = &gt_targets;
    dg.num_pred = num_pred;
    dg.num_gt = num_gt;
    dg.phase_b = phase_b;
    dg.begin();

    result.target_gt_inds.assign(num_pred, -1);
    result.target_classes.assign(num_pred, -1);
    result.target_boxes.assign(num_pred, Target{-1, 0, 0, 0, 0});
    result.target_scores.assign(num_pred, 0.0f);
    // 权重数组从一开始就全 1.0：正样本在第 3 步按阶段公式覆盖；负样本先保持 1，
    // 第 6b 步（q_ema 更新前）按 C-soft 公式 1+(k−1)q_ema 覆盖；空 GT 提前返回则恒 1
    result.target_weights.assign(num_pred, 1.0f);

    // 计算「未分配（负）anchor 的 max_c sigmoid(logit)」并写回状态机结尾
    auto update_neg_max = [&](const std::vector<char>& is_pos) {
        float neg_max = 0.0f;   // 无负样本时保持 0.0
        for (size_t i = 0; i < num_pred; ++i) {
            if (is_pos[i]) continue;
            for (size_t c = 0; c < pred_scores[i].size(); ++c) {
                neg_max = std::max(neg_max, sigmoid_(pred_scores[i][c]));
            }
        }
        last_neg_max_ = neg_max;
    };

    // 空 GT 或空预测：全部为负样本（状态机结尾照常更新）
    if (num_gt == 0 || num_pred == 0 || num_classes == 0) {
        result.num_pos = 0;
        result.num_neg = static_cast<int>(num_pred);
        if (num_pred > 0 && num_classes > 0) {
            std::vector<char> none_pos(num_pred, 0);
            update_neg_max(none_pos);
        } else {
            last_neg_max_ = 0.0f;
        }
        // 持续质量记忆：本路径全为负样本 → 按 β 衰减向 0（size 不符则整列重挂 0，无记忆）
        if (q_ema_.size() != num_pred) {
            q_ema_.assign(num_pred, 0.0f);
        } else {
            for (float& q : q_ema_) q *= boost_ema_;
        }
        // 对齐记忆 q_align 同款处理（R6 特性 A）：size 不符整列重挂 0，否则按 λ 衰减
        if (q_align_.size() != num_pred) {
            q_align_.assign(num_pred, 0.0f);
        } else {
            for (float& q : q_align_) q *= align_ema_;
        }
        // 阶段A 选样键 EMA score_ema 同款处理（A2）：行/列尺寸不符整列重挂 0，
        // 否则本路径无候选 ⇒ 全体按非候选 λ·旧 衰减（与主路径非候选分支同式）。
        if (score_ema_.size() != num_pred) {
            score_ema_.assign(num_pred, std::vector<float>(num_gt, 0.0f));
        } else {
            for (auto& row : score_ema_) {
                if (row.size() != num_gt) row.assign(num_gt, 0.0f);
                else for (float& v : row) v *= stage_a_score_ema_;
            }
        }
        return mylib::result<AssignerResult>::success(std::move(result));
    }

    // ── 1. 对各 (anchor, GT) 计算 center-in-GT 掩码、IoU、score 与 align ──
    // best_align_gt 仅由候选（in_gt 且 IoU>0）参与统计
    // iou_m：per (i,j) IoU 存储（与 is_cand/score/align 同形 O(n_pred×n_gt) 矩阵）——
    // 阶段A soft、废框普查心跳、q_ema 更新都消费「与所分配 GT 的 IoU」，只算一次不重复公式
    std::vector<std::vector<char>> is_cand(num_pred, std::vector<char>(num_gt, 0));
    // in_gt：纯 center-in-GT 掩码（不含 IoU>0 条件）——R3b 饥饿豁免判据用：
    // 饥饿 GT 的 is_cand 锚在正常选择后必已被更早 GT 占用（正样本）或根本不存在，
    // 以 is_cand 判负样本豁免恒无命中；纯 center-in-GT 恰覆盖「中心在该 GT 内、
    // IoU=0 未被选上」的负样本。字节矩阵，量级同 is_cand（另加 O(n×m) 存储）。
    std::vector<std::vector<char>> in_gt(num_pred, std::vector<char>(num_gt, 0));
    std::vector<std::vector<float>> score(num_pred, std::vector<float>(num_gt, 0.0f));
    std::vector<std::vector<float>> align(num_pred, std::vector<float>(num_gt, 0.0f));
    std::vector<std::vector<float>> iou_m(num_pred, std::vector<float>(num_gt, 0.0f));
    std::vector<float> best_align_gt(num_gt, 0.0f);

    for (size_t j = 0; j < num_gt; ++j) {
        const Target& gt = gt_targets[j];
        for (size_t i = 0; i < num_pred; ++i) {
            // center-in-GT：优先 anchor 网格中心，缺省回退 pred_box 中心
            float cx, cy;
            if (i < anchor_centers.size()) {
                cx = anchor_centers[i].first;
                cy = anchor_centers[i].second;
            } else {
                cx = (pred_boxes[i][0] + pred_boxes[i][2]) * 0.5f;
                cy = (pred_boxes[i][1] + pred_boxes[i][3]) * 0.5f;
            }
            if (cx < gt.l || cx > gt.r || cy < gt.t || cy > gt.b) continue;  // 不在 GT 内
            in_gt[i][j] = 1;   // 纯 center-in-GT（R3b 豁免判据；IoU 检查之前登记）

            const float iou = compute_iou(pred_boxes[i][0], pred_boxes[i][1],
                                          pred_boxes[i][2], pred_boxes[i][3],
                                          gt.l, gt.t, gt.r, gt.b);
            if (iou <= 0.0f) continue;   // 无交叠不参与

            is_cand[i][j] = 1;
            iou_m[i][j] = iou;   // 存 IoU（阶段A soft / 心跳 / q_ema 共用，不重复算公式）

            // 分类得分（对该 GT 类别 sigmoid 后的概率）
            float s = 0.0f;
            if (gt.class_id >= 0 && static_cast<size_t>(gt.class_id) < pred_scores[i].size()) {
                s = sigmoid_(pred_scores[i][static_cast<size_t>(gt.class_id)]);
            }
            score[i][j] = s;

            // 对齐度 = (score+eps)^α × (iou+eps)^β（阶段B 选择与加权共用；阶段A 也算作
            // per-GT best_align 统计，两阶段候选口径一致）
            const float a = std::pow(s + eps_, alpha_) * std::pow(iou + eps_, beta_);
            align[i][j] = a;

            if (a > best_align_gt[j]) best_align_gt[j] = a;
        }
    }

    // ── 1b. 对齐记忆 q_align 更新（R6 特性 A：选样键滑窗；align 算完后、选样循环前）──
    // 两阶段都更新（阶段A 门关期先积累历史，开门瞬间选样键即有记忆可用）。
    // 候选（任一 j 为真 = 本轮有定义 align 的）：λ·旧 + (1−λ)·本轮代表 align
    //   （代表 align = 该 anchor 对各候选 GT 的 align 最大者——align 恒 >0，
    //    即 j 循环中 align[i][j]>0 的最大者，该 anchor 本轮的代表值）；
    // 非候选：λ·旧（纯衰减，与 q_ema 非正样本同款）。
    // 尺寸挂载：首帧全 0 → 更新后候选 key=(1−λ)·align 与本轮 align 单调等价
    // （无平局）；size!=num_pred（图尺寸/anchor 数变化）整列重挂全 0。
    if (q_align_.size() != num_pred) q_align_.assign(num_pred, 0.0f);
    for (size_t i = 0; i < num_pred; ++i) {
        bool any_cand = false;
        float rep_align = 0.0f;   // 本轮代表 align（对各候选 GT 的最大者）
        for (size_t j = 0; j < num_gt; ++j) {
            if (!is_cand[i][j]) continue;
            any_cand = true;
            if (align[i][j] > rep_align) rep_align = align[i][j];
        }
        if (any_cand) q_align_[i] = align_ema_ * q_align_[i] + (1.0f - align_ema_) * rep_align;
        else          q_align_[i] = align_ema_ * q_align_[i];
    }

    // ── 1c. 阶段A 选样键 EMA score_ema 更新（A2；score 矩阵算完后、选样循环前，
    //    与上方 q_align 块平行——两阶段都更新）──
    // 候选（is_cand[i][j]）：λ·旧 + (1−λ)·本轮 score[i][j]；非候选：λ·旧（纯衰减）。
    // 尺寸挂载：行≠num_pred 或列≠num_gt（图尺寸/anchor 数/GT 数变化）整列重挂全 0；
    // 首帧全 0 ⇒ 更新后候选键 = (1−λ)·score 与本轮 score 单调等价（无平局）。
    // 单一代码路径、不设 λ=0 早退分支：λ=0 时 0·旧 + 1·score = score（旧值有限非负，
    // 乘 1、加 0 均无扰）⇒ 选样键与现行 score 逐位同值 ⇒ 排序/结果/FNV 不动（位级保旧）。
    if (score_ema_.size() != num_pred) {
        score_ema_.assign(num_pred, std::vector<float>(num_gt, 0.0f));
    } else {
        for (auto& row : score_ema_) {
            if (row.size() != num_gt) row.assign(num_gt, 0.0f);
        }
    }
    for (size_t i = 0; i < num_pred; ++i) {
        for (size_t j = 0; j < num_gt; ++j) {
            if (is_cand[i][j]) {
                score_ema_[i][j] = stage_a_score_ema_ * score_ema_[i][j]
                                 + (1.0f - stage_a_score_ema_) * score[i][j];
            } else {
                score_ema_[i][j] = stage_a_score_ema_ * score_ema_[i][j];
            }
        }
    }

    // ── 2. 每 GT 按选择键降序取 topk（不加 tiebreak；冲突归属由 conflict_rule 分派）──
    // 选样键（两分支相同）：阶段A = score_ema_[i][j]（A2 更新后读；λ=0 与本轮 score
    // 逐位等价）、阶段B = q_align_[i]（对齐记忆滑窗——先更新后选样，λ=0.9 时本轮
    // 信号占 1−λ=10%、历史占 90%，排序由历史主导）。
    // R1 尺寸因子（size_select_gamma，缺省 0=关闭）：上述键再 × f(gt_j, pred_i) =
    // min(1, (gt_area/pred_area)^γ)——per-(anchor,GT) 对在本 GT 循环内乘（阶段B 键
    // 虽是 per-anchor，f 依赖 (pred_i, gt_j) 对故仍在 GT 循环内乘）；只改排序键，
    // γ≤0 调用点早退（乘法与 f 计算零发生 ⇒ 位级保旧），不动成员资格/兜底/记忆。
    // R-Geo w_geo 乘子（select_w_geo_gamma，默认 1.0=线性乘，0=关闭）：尺寸因子之后
    // 上述键再 × w_geo^γ（geo_weight 现场算，per-(anchor,GT) 对故同样在 GT 循环内乘）
    // ——居中锚优先入选、偏心废框更难进 topk；γ=0 调用点早退（geo_weight 与 pow 零
    // 发生 ⇒ 位级保旧）；**只改 S4 排序键**，soft/w 消费公式一字不动。
    // w/soft 消费仍用本轮 align（下方第 3 步），只有选样键换。
    // min_pos_iou 过滤（缺省 0 = 关闭，候选 iou>0 ⇒ `iou < 0` 恒假 = 空操作位级保旧）：
    // 只作用于下方两分支的**选样集成员资格**（cand 构建行），绝不改 is_cand——
    // is_cand 还喂对齐记忆（q_align/score_ema 更新）与 per-GT best_align 统计，
    // 在候选定义层过滤会连带动记忆与统计（超范围）；贪心兜底是零正样本安全网，
    // 在本步之后按 gt_pos_count 触发、不过本键过滤——否则饥饿 GT 会被过滤锁死。
    std::vector<char> is_pos(num_pred, 0);
    if (conflict_rule_ != "iou") {
        // ── "order" 分支（缺省）：序号先到先得 + 已占跳过——现有选择代码原封，
        //    λ=0 时键与现行 score 逐位同值 ⇒ 位级保旧 ──
        for (size_t j = 0; j < num_gt; ++j) {
            std::vector<std::pair<float, size_t>> cand;
            cand.reserve(num_pred);
            for (size_t i = 0; i < num_pred; ++i) {
                if (!is_cand[i][j]) continue;
                if (iou_m[i][j] < min_pos_iou_) continue;   // min_pos_iou：低 IoU 候选不进正样本集（0=关闭，候选 iou>0 恒不命中位级保旧）
                float key = phase_b ? q_align_[i] : score_ema_[i][j];
                // R1 尺寸因子：只乘排序键（γ≤0 早退 ⇒ 键与旧值逐位同 ⇒ 位级保旧）
                if (size_select_gamma_ > 0.0f)
                    key *= size_select_factor(pred_boxes[i], gt_targets[j]);
                // R-Geo 选样键 w_geo 乘子：居中锚优先入选、偏心废框更难进 topk；
                // γ=0 调用点早退（热路径零运算位级保旧）；w_geo 现场算（轻量：数次浮点运算）。
                if (select_w_geo_gamma_ > 0.0f) {
                    key *= std::pow(geo_weight(pred_boxes[i], gt_targets[j]), select_w_geo_gamma_);
                }
                cand.emplace_back(key, i);
            }
            std::sort(cand.begin(), cand.end(),
                      [](const auto& a, const auto& b) { return a.first > b.first; });

            int taken = 0;
            for (const auto& kv : cand) {   // kv.first = 阶段选择键，仅选择用；soft/权重按阶段公式重算
                const size_t i = kv.second;
                if (taken >= topk_) break;
                if (is_pos[i]) continue;   // 已分配给更优 GT
                is_pos[i] = 1;
                result.target_gt_inds[i] = static_cast<int>(j);
                result.target_classes[i] = gt_targets[j].class_id;
                result.target_boxes[i] = gt_targets[j];
                ++taken;
            }
        }
    } else {
        // ── "iou" 分支：① 每 GT 独立按选样键降序取 topk，不做已占跳过
        //    （允许选择集合跨 GT 重叠）；② 被 ≥2 个 GT 选中的锚归属 =
        //    iou_m[i][j] 最大者（严格 > 才换——平局保序号小者，对齐官方
        //    torch.max 首见语义；j 升序遍历先到者先占位），仅 1 个 GT 选中的
        //    锚归属它；③ 填充 target_gt_inds/classes/boxes，2b 步及之后全部复用 ──
        std::vector<std::vector<size_t>> picks(num_gt);   // picks[j] = GT j 的 topk 名单（键降序）
        for (size_t j = 0; j < num_gt; ++j) {
            std::vector<std::pair<float, size_t>> cand;
            cand.reserve(num_pred);
            for (size_t i = 0; i < num_pred; ++i) {
                if (!is_cand[i][j]) continue;
                if (iou_m[i][j] < min_pos_iou_) continue;   // min_pos_iou：低 IoU 候选不进正样本集（0=关闭，候选 iou>0 恒不命中位级保旧）
                float key = phase_b ? q_align_[i] : score_ema_[i][j];
                // R1 尺寸因子：只乘排序键（γ≤0 早退 ⇒ 键与旧值逐位同 ⇒ 位级保旧）
                if (size_select_gamma_ > 0.0f)
                    key *= size_select_factor(pred_boxes[i], gt_targets[j]);
                // R-Geo 选样键 w_geo 乘子：居中锚优先入选、偏心废框更难进 topk；
                // γ=0 调用点早退（热路径零运算位级保旧）；w_geo 现场算（轻量：数次浮点运算）。
                if (select_w_geo_gamma_ > 0.0f) {
                    key *= std::pow(geo_weight(pred_boxes[i], gt_targets[j]), select_w_geo_gamma_);
                }
                cand.emplace_back(key, i);
            }
            std::sort(cand.begin(), cand.end(),
                      [](const auto& a, const auto& b) { return a.first > b.first; });
            const size_t take_n = std::min(static_cast<size_t>(std::max(topk_, 0)),
                                           cand.size());
            picks[j].reserve(take_n);
            for (size_t t = 0; t < take_n; ++t) picks[j].push_back(cand[t].second);
        }
        std::vector<int> owner(num_pred, -1);          // 冲突消解后的归属 GT
        std::vector<float> owner_iou(num_pred, 0.0f);  // 归属 GT 的 iou_m（严格 > 才换）
        for (size_t j = 0; j < num_gt; ++j) {
            for (const size_t i : picks[j]) {
                if (owner[i] < 0 || iou_m[i][j] > owner_iou[i]) {   // 严格 >：平局保序号小者
                    owner[i] = static_cast<int>(j);
                    owner_iou[i] = iou_m[i][j];
                }
            }
        }
        for (size_t i = 0; i < num_pred; ++i) {
            if (owner[i] < 0) continue;
            is_pos[i] = 1;
            result.target_gt_inds[i] = owner[i];
            result.target_classes[i] = gt_targets[static_cast<size_t>(owner[i])].class_id;
            result.target_boxes[i] = gt_targets[static_cast<size_t>(owner[i])];
        }
    }

    // ── 2b. per-GT 正样本计数（正常选择后、兜底前口径——R3a 饥饿判定与 R3b 豁免共用）──
    // starved 定义 = 该 GT 在正常选择里一个正样本都没分到（其候选全被序号更小的
    // GT 抢走，或本就无候选）。兜底补入【不】回写本表：R3a 触发看的是它，R3b 的
    // 「饥饿」也沿用它（兜底只补 1 个锚，该 GT 其余网格仍是零监督区）。
    std::vector<int> gt_pos_count(num_gt, 0);
    for (size_t i = 0; i < num_pred; ++i) {
        if (!is_pos[i]) continue;
        const size_t j = static_cast<size_t>(result.target_gt_inds[i]);
        if (j < num_gt) ++gt_pos_count[j];
    }

    // ── 3. soft 与权重（w_geo 两阶段相同；stop-gradient 反向当常量）──
    // 诊断累加器（②b 废框普查 / ⑤b MONITOR 聚合）已外提至 DiagCtx；
    // 本节只留公式与 target 写入，逐正样本经 dg.note_pos() 上报观测值（只读）。

    // ── 阶段A soft 分层基准：per-GT【已选正样本】的 max IoU ──
    // （一轮预扫描；贪心兜底在下方 soft 循环之后才补入，不参与基准——
    //   兜底 soft=iou（R3a）不经 soft 公式；iou_best_gt 只被阶段A 消费，阶段B 不计算）
    std::vector<float> iou_best_gt(num_gt, 0.0f);
    if (!phase_b) {
        for (size_t i = 0; i < num_pred; ++i) {
            if (!is_pos[i]) continue;
            const size_t j = static_cast<size_t>(result.target_gt_inds[i]);
            if (j < num_gt && iou_m[i][j] > iou_best_gt[j]) iou_best_gt[j] = iou_m[i][j];
        }
    }

    for (size_t i = 0; i < num_pred; ++i) {
        if (!is_pos[i]) continue;
        const size_t j = static_cast<size_t>(result.target_gt_inds[i]);
        const float w_geo = geo_weight(pred_boxes[i], gt_targets[j]);   // CIoU 中心距门控

        if (!phase_b) {
            // 阶段A：soft = max((iou_i / iou_best_gt)^γ × iou_best_gt, floor × iou_i)
            // （**相对质量分层 + 线性下限**，iou_best_gt = 该 GT 本轮已选正样本的
            // max IoU，γ = soft_gamma 默认 6.0、floor = soft_floor 默认 0.5）。
            // 分层机理（R4 依据）：R3 的 soft=绝对 IoU 让单图 1 GT 过拟合下 13 个正
            // 样本心跳实测平均 t=0.879 —— 高质量正样本把共享特征整体抬升，废框 ÷na
            // 的负样本式 BCE 均衡点被顶住，废框塌陷从旧版 110 轮拖到 300+ 轮；
            // 按 (iou/best)^γ 分层后次优样本 soft 大幅下沉（0.6/0.95、γ=6 → ≈0.06），
            // 正样本总质量回落旧版量级 → 共享特征抬升回落 → 废框 ÷na 塌陷加速回
            // 旧版 110-150 量级。最佳锚 (ratio=1)^γ×best = 自己的 IoU（与 R3 单锚
            // 时同值，性质保留）；γ 可调（小 γ 分层趋缓、总质量升高）。
            // 线性下限（R5 依据）：纯幂律把「conf 最佳锚」（iou 低于 per-GT iou-best）
            // 的 t 一并压死——(0.8/0.95)^6×0.95×0.9(conf) ≈ 0.304 跌破检测线 0.25
            // → 好框消失；floor×iou 把可见锚 t 下限抬到 0.5×iou×w 保框。交叉点
            // r* = floor^(1/(γ-1))（r>r* 幂律项占优、r<r* 下限占优；floor=0.5、
            // γ=6 → r*≈0.8706）；floor=0 关闭下限逐位退化 R4（0 合法，非法
            // 值域 <0/>1 在 configure 拒收）。floor 不越门：门为假时 soft=0 整体维持。
            // 旧 conf 相对值（score 归一化到该 GT 候选最大置信度）与几何脱钩构成
            // 「置信度泵」已弃用——回归指纹：negMax 0.9→0.4 后回升 0.9 卡死、
            // negHi 4→22、全程无 A→B 切换日志。
            // 选样键（score）不变——废框进得来，但进来拿不到梯度。
            // q_ema 更新仍用原始 iou（持续质量记忆，见文件尾第 7 步，不受分层影响）。
            const float best_gt = iou_best_gt[j];
            // 数学护栏·不开放：用 !(best>0) 而非 best>eps_ —— eps_ 是用户可调键
            // （IoU/align 稳定项），调大（如 1e-3）会把合法 best 误杀 → 全体 soft=0；
            // 此门仅防退化/NaN（候选 iou>0 ⇒ best 严格>0，!(best>0) 连 NaN 一起挡）。
            const float soft_a = !(best_gt > 0.0f)
                ? 0.0f
                : std::max(std::pow(iou_m[i][j] / best_gt, soft_gamma_) * best_gt,
                           soft_floor_ * iou_m[i][j]);   // 退化基准 → soft=0；否则 分层∨线性下限 取大
            result.target_scores[i] = soft_a;
            result.target_weights[i] = w_geo;
            // 诊断（②b 废框普查 + ⑤b MONITOR 聚合；t = soft×w 消费式现场值）
            dg.note_pos(i, j, iou_m[i][j], soft_a, w_geo, soft_a * w_geo);
        } else {
            // 阶段B soft 双路径（R-Geo R2）：
            //   路径1（原）：q_ema ≥ gtmin → soft=1（持续质量证明——该 anchor 自己的
            //     历史质量 EMA 达标；新面孔单轮 align 再高也顶不上去，两个持续好框
            //     换人时双方 q_ema 都高，t 按当轮 align 平滑过渡）。
            //   路径2（新）：w_geo_boost_enable 且 w_geo ≥ boost_min 且 q ≥ boost_qmin
            //     → soft=1（几何居中 + 有正样本历史——qmin 门槛防纯新面孔噪声顶升；
            //     解锁「居中但 q_ema 尚差一口气」的 conf 天花板锚）。
            // 路径1 的 w 去 align_ratio 折损（boost_no_align_dilute 开时）：只受几何
            // 门控；路径2 / 未达标锚保持 w = w_geo × align_ratio 双重折损（防多锚满值
            // 重新引入共享特征抬升→废框塌陷变慢——折损豁免只给路径1 防多锚满值）。
            // q_ema_ 更新在本 assign 结尾（soft 之后）：本处用截至上一轮的记忆算 soft，
            // 本轮 IoU 进记忆供下轮用。首帧/记忆未挂载按 0（记忆未起 soft<1；
            // 例外：用户配 qmin=0 时路径2 仍可命中——见手册边界表）。
            const float q = (q_ema_.size() == num_pred) ? q_ema_[i] : 0.0f;
            float soft_b;
            bool path_q = false;   // 路径1：q_ema 达标（兼管 gtmin 关闭时的恒顶语义）
            if (gtmin_ <= eps_) {
                soft_b = 1.0f;     // gtmin 关闭 → 恒顶（现行为，位级保旧）
                path_q = true;
            } else {
                path_q = (q >= gtmin_);
                // 路径2 三门槛：开关开 且 几何居中达标 且 有正样本历史（防新面孔噪声）
                const bool path_geo = w_geo_boost_enable_
                                   && (w_geo >= w_geo_boost_min_)
                                   && (q >= w_geo_boost_qmin_);
                soft_b = (path_q || path_geo) ? 1.0f : std::min(1.0f, q / gtmin_);
            }
            result.target_scores[i] = soft_b;
            // w：路径1（含 gtmin 关闭恒顶）且 boost_no_align_dilute → 只受 w_geo 门控
            // （去 align_ratio 折损）；路径2 / 未达标锚保持 w_geo × align_ratio 双重折损。
            // w_geo 复用循环体开头已算值（CIoU 中心距门控单源），不重复计算。
            const float denom = std::max(best_align_gt[j], eps_);
            const float align_ratio = std::min(1.0f, align[i][j] / denom);
            if (boost_no_align_dilute_ && path_q) {
                result.target_weights[i] = w_geo;
            } else {
                result.target_weights[i] = w_geo * align_ratio;
            }
            // 诊断（⑤b MONITOR 聚合；w_geo 记 CIoU 门控现场值、t 记最终有效目标
            // soft×w 即 target_scores×target_weights——align 比不计入 w_geo）
            dg.note_pos(i, j, iou_m[i][j], soft_b, w_geo,
                        soft_b * result.target_weights[i]);
        }
    }

    // ── 诊断插桩 ④：阶段B 顶升观察（外提至 DiagCtx；只读，首次顶升打一条 _log）──
    // 与主路径同判据（q_ema≥gtmin 路径1 / w_geo≥boost_min 且 q≥boost_qmin 路径2）
    dg.observe_boost(is_pos, result.target_gt_inds, iou_m);

    // ── 4. 贪心兜底（R3a 逐 GT）：正常选择后【该 GT 自身】零正样本（gt_pos_count
    //    ==0，不再要求全局 num_pos==0——旧全局路径是本逻辑的子集）且开关开时，
    //    为该 GT 单独取 IoU 最大未占用 anchor ──
    // soft（R3a 选型）：clamp(iou, 0, 1) —— R3 绝对 IoU 语义。兜底锚 IoU 可能极低
    //   （实测 ≈0.0044 仍拿 t=1 = 最大梯度，正是要修的），该式随 IoU 单调、低 IoU
    //   拿不到顶格梯度、高 IoU 相称给量；不套阶段A 幂律公式是因其需要 per-GT
    //   iou_best 基准，而饥饿 GT 无已选正样本（基准=0 → 公式整体退化 0），
    //   重算基准成本高且分层对「唯一补入锚」无意义（自己就是 best ⇒ 幂律恒=iou，
    //   下限项 floor×iou ≤ iou —— 结果仍 ≈iou，绕一圈等价，故直接取 iou）。
    // w：保持 1.0 —— 兜底锚由全局最大 IoU 选出，几何质量已由 soft=iou 表达；
    //   再叠 w_geo（中心可在 GT 外 → 可深压至 0）会把本就极低的监督压到消失，
    //   与「补一个错监督锚」的初衷冲突；且不动 w 使行为面最小（改动只在 soft）。
    if (!gt_targets.empty() && greedy_fallback_) {
        for (size_t j = 0; j < num_gt; ++j) {
            if (gt_pos_count[j] > 0) continue;   // 该 GT 正常选择已有正样本（非饥饿）
            const Target& gt = gt_targets[j];
            size_t best_i = num_pred;
            float best_iou = 0.0f;
            for (size_t i = 0; i < num_pred; ++i) {
                if (is_pos[i]) continue;   // 已被前面的 GT 占用
                const float iou = compute_iou(pred_boxes[i][0], pred_boxes[i][1],
                                              pred_boxes[i][2], pred_boxes[i][3],
                                              gt.l, gt.t, gt.r, gt.b);
                if (iou > best_iou) {
                    best_iou = iou;
                    best_i = i;
                }
            }
            if (best_i == num_pred) continue;   // 该 GT 对全部 anchor IoU==0（完全不重叠）→ 补不进，保持现状
            const float soft_fb = std::min(1.0f, std::max(0.0f, best_iou));   // R3a：soft=iou，不恒 1
            is_pos[best_i] = 1;
            iou_m[best_i][j] = best_iou;   // 兜底补入的也算正样本 → 记 IoU 供 q_ema 更新
            result.target_gt_inds[best_i] = static_cast<int>(j);
            result.target_classes[best_i] = gt.class_id;
            result.target_boxes[best_i] = gt;
            result.target_scores[best_i] = soft_fb;   // R3a：随 IoU 单调（旧 soft=1 已废）
            result.target_weights[best_i] = 1.0f;     // 固定 w=1（理由见上方选型注释）
            ++dg.fallback_added;                      // 补入 1 个饥饿 GT
            // 心跳累计（②b）与 MONITOR 聚合（⑤b）同步补入——兜底不经 soft 循环，
            // 不补则已移到兜底后的心跳与最终正样本集不符。
            dg.note_fallback(j, best_i, best_iou, soft_fb);
            // 首次详版：逐 GT 记录补入 anchor 的 IoU 与 soft（量级 = GT 数，可接受）
            if (!fallback_logged_) {
                print(MES::_log,
                      "[CQGLW-TAA] 贪心兜底补入明细: gt={} anchor={} iou={:.6f} soft={:.6f}",
                      j, best_i, best_iou, soft_fb);
            }
        }
        // ── 诊断插桩 ③：兜底触发日志 + 累计补入计数（外提至 DiagCtx）──
        dg.report_fallback(ema_);
    }

    // ── 5. 统计正负样本 ──
    result.num_pos = 0;
    result.num_neg = 0;
    for (size_t i = 0; i < num_pred; ++i) {
        if (is_pos[i]) ++result.num_pos;
        else ++result.num_neg;
    }

    // ── 诊断插桩 ②b（阶段A 整百心跳）+ ⑤c（MONITOR 聚合输出）——已外提至 DiagCtx ──
    // 位置不变：兜底与正负统计之后、update_neg_max 之前（心跳的 neg= 读上一轮
    // last_neg_max_，即本次开头 ema 更新的输入）；空 GT/空分数提前返回路径不打。
    dg.report(result.num_pos, is_pos);

    // ── 6. 状态机结尾：负样本最高 sigmoid（无负样本 = 0.0）──
    update_neg_max(is_pos);

    // ── 6b. 负样本权重填充（R6 特性 C-soft：q_ema 加权负样本）──
    // 必须在第 7 步 q_ema 更新**之前**（用更新前、截至上一轮的持续质量，
    // 与阶段B soft「先旧后新」同款时序）。w_neg = 1 + (k−1)·q_ema：
    //   刚掉出的高 q_ema 锚 w≈k 全速压 → 随 q_ema 衰减 w 自动退到 1；
    //   废框 q_ema≈0 → w=1；q_ema 未挂载 → q_ema_i 视 0 → 全 1 零行为变化。
    // 正样本 w（第 3 步已写 w_geo/阶段B 加权）一字不动；贪心兜底补入者 w=1 不动。
    // R3b 豁免（falloff_skip_starved_gt，默认 false = 下方公式一字不动）：
    //   锚 center-in-GT 落在【某个饥饿 GT（兜底前 gt_pos_count==0，与 R3a 触发
    //   同口径）】内 → 该负样本 w 保持 1，不做 falloff 加权——「本该属于该 GT
    //   候选区但没被选上」的锚不该被双重压制。判据取纯 center-in-GT（in_gt）而
    //   非 is_cand：饥饿 GT 的 is_cand 锚在正常选择后必已被更早 GT 占用为正样本
    //   （或根本无候选），以 is_cand 判负样本豁免永不命中（恒无效）；纯
    //   center-in-GT 恰覆盖「中心在内、IoU=0 落选」的零监督区负样本。
    // ── 空 GT 提前返回路径**不填**（保持全 1 初始化值，行为最小化）。
    // 全局 ÷na 分母、cls_loss_on_negatives_ 不在本文件，绝不动。
    {
        const bool q_valid = (q_ema_.size() == num_pred);   // 未挂载 → 全 1
        for (size_t i = 0; i < num_pred; ++i) {
            if (is_pos[i]) continue;   // 正样本 w 不动
            if (falloff_skip_starved_gt_) {
                bool exempt = false;
                for (size_t j = 0; j < num_gt && !exempt; ++j) {
                    if (gt_pos_count[j] == 0 && in_gt[i][j]) exempt = true;
                }
                if (exempt) {
                    result.target_weights[i] = 1.0f;   // R3b：饥饿 GT 中心区豁免
                    continue;
                }
            }
            const float q = q_valid ? q_ema_[i] : 0.0f;
            result.target_weights[i] = 1.0f + (falloff_boost_ - 1.0f) * q;
        }
    }

    // ── 7. 持续质量记忆 q_ema 更新（必须在 soft 计算之后：soft 用截至上一轮的
    //    记忆反映「持续质量」，本轮 IoU 到此才进记忆供下轮用）──
    // 正样本（含贪心兜底补入的）q = β·q + (1−β)·iou（与所分配 GT 的 IoU）；
    // 非正样本 q = β·q（衰减向 0，掉出正样本集不锁死）。
    // size != num_pred（图尺寸/anchor 数变化）→ 整列重挂全 0。
    if (q_ema_.size() != num_pred) q_ema_.assign(num_pred, 0.0f);
    for (size_t i = 0; i < num_pred; ++i) {
        if (is_pos[i] && result.target_gt_inds[i] >= 0) {
            const size_t j = static_cast<size_t>(result.target_gt_inds[i]);
            const float iou_i = (j < num_gt) ? iou_m[i][j] : 0.0f;
            q_ema_[i] = boost_ema_ * q_ema_[i] + (1.0f - boost_ema_) * iou_i;
        } else {
            q_ema_[i] = boost_ema_ * q_ema_[i];
        }
    }

    return mylib::result<AssignerResult>::success(std::move(result));
}

// ─── 配置键权威表（T1 C1：config_keys() 由类内 kKeySpecs 一次性转换）───
// 调用侧（Yolov8Loss）用它做过滤累积与 serialize 回环，不再持有键名清单。

const std::vector<AssignerKeySpec>& CqglwTaaAssigner::config_keys() const {
    static const std::vector<AssignerKeySpec> v(std::begin(kKeySpecs), std::end(kKeySpecs));
    return v;
}

// ─── 类型标识 ───

std::string CqglwTaaAssigner::type() const {
    return "cqglw_taa";
}

} // namespace AI::neural_network::training
