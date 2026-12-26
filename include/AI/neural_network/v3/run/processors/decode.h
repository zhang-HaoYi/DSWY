// decode.h - V3 T6 无状态解码（第 1-3 步）：NMS / 类别条件 gather / 框滤关键点
//
// 语义真源（逐字对齐）：
//   E:\...\python\除草机-框选-关键点模型\src\postprocess.py（nms_per_class / 第 2 步 / 第 3 步）
//   docs\控制接口文档.md §3.1-§3.3（字段、一级作物结构性零关键点）、§5A.2（gather 在框滤之前）
//   docs\阈值表.md §1（nms.* / class_gate.* / keypoint_gate.*）
//   docs\数据集格式要求.md（nc=4；class 0 asparagus 只框无关键点；grass_a/b/c 各独占 1 slot）
//
// 关键口径：
// - NMS：conf 0.25 / iou 0.7 / max_det 100 / class_agnostic=false（按类独立抑制）；
//   同一 anchor 可以同时以不同类别存活（不是 bug：第 2 步类别门会判 class_ambiguous）。
// - 类别条件 gather：按检测类别取**本类那一个** slot 的 (x,y,vis)；作物类
//   class_kpt_channels == 0 ⇒ **结构上**永不产出 kp（不是阈值过滤）。
// - 框滤三布尔分开记（D3 修复语义）：kp_in_box / kp_in_other_box（其他草种候选框，
//   只降 priority 不 veto）/ kp_in_protected_box（保护区作物框，独立信号恒记录）。
// - low_kp_conf 只作用于**草种本 slot**，绝不用来挡作物。
//
// 确定性：全部 double 运算 + 固定循环序 + 固定 tie-break（同分取 anchor 下标升序），
// 无并行、无浮点顺序敏感项 ⇒ 同输入同输出（用例断言可复现）。

#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "AI/neural_network/v3/ir/multitask.h"
#include "AI/neural_network/v3/run/processors/postprocess_config.h"
#include "mylib/result.hpp"

namespace AI::neural_network::v3::run::processors {

// ── 类别 → 关键点绑定（由 HeadLayout 派生；改草种表零代码） ─────────────────
struct ClassKptBinding {
    std::int64_t class_id = -1;
    std::string name;              // 类别名（真源：草种表/数据集 schema）
    bool crop = false;             // true = 一级作物（保护区作物，只出框不出点）
    bool has_keypoints = false;    // = crop ? false : (kpt_channels > 0)
    // 本类占用的全局关键点 slot（= kpt_channel/3，稀疏槽位口径）；作物 = -1
    // （Python CLASS_KEYPOINT_SLOT[0] is None）
    std::int64_t slot = -1;
    // 本类主关键点（激光有效破坏点）在 kpt 段内的起始通道；作物 = -1
    std::int64_t kpt_channel = -1;
    std::int64_t kpt_channels = 0;  // 本类 kpt 通道数（作物 = 0，结构无通道）
    std::int64_t keypoints = 0;     // = kpt_channels / 3
};

struct HeadBinding {
    std::int64_t num_classes = 0;
    std::int64_t kpt_channels = 0;  // Σ 全部类别（作物恒 0）
    std::vector<ClassKptBinding> classes;  // index = class_id

    const ClassKptBinding* class_of(std::int64_t class_id) const noexcept {
        if (class_id < 0 ||
            static_cast<std::size_t>(class_id) >= classes.size()) {
            return nullptr;
        }
        return &classes[static_cast<std::size_t>(class_id)];
    }
    std::int64_t crop_class_count() const noexcept;
};

// 由 HeadLayout（T5 派生结果）构造绑定：class_kpt_offset / class_kpt_channels 逐类取用。
// crop_flags[c] == true ⇒ 该类 kpt 通道必须为 0，否则 V3P1003（结构冲突）。
mylib::result<HeadBinding> make_head_binding(const HeadLayout& layout,
                                             const std::vector<std::string>& class_names,
                                             const std::vector<bool>& crop_flags);

// 由 HeadSpec 派生（内部调用 derive_head_layout；crop/名称取自草种表）。
// class_names 为空时用草种名；非空时必须与 num_classes 等长。
mylib::result<HeadBinding> make_head_binding(const HeadSpec& spec,
                                             const std::vector<std::string>& class_names = {});

// ── 原始预测（与 Python RawModelOutput 同构；两条后端共用这一层） ───────────
// 行布局：0:4 = box cx,cy,w,h（letterbox 像素）| 4:4+nc = 各类 sigmoid 概率 |
//         4+nc: = kpt 段，每 KEYPOINT_DIM=3 行一组 (x, y, vis)，按 class_kpt_channel 定位。
//
// ★★ kpt 解码约定（C7，逐条硬性；由 v3/run/raw_merge.h 的公共适配层填写）★★
// - **坐标域 = letterbox 像素**（640 画布），不是原图像素：任何消费方只能经
//   `to_origin_coord` / `to_origin_box` 做**一次**逆映射（除以 letterbox_ratio、
//   减 letterbox_pad、再夹到 image_hw），不得自己另做一套换算。
// - **vis 原样**：图内已完成 sigmoid（值域 (0,1)），`gather_keypoint` / 框滤 / 时序
//   一律直接使用该数值，**绝不再做 sigmoid**（再 sigmoid 是静默数值错，不是恒等）。
// - **decode_folded 语义**：true = 上游（pose 图的 pose_head / ONNX output0）已经完成
//   `dist2bbox × stride` 与 `sigmoid(vis)` 全部解码，本对象只是「按 anchor 列好的表」；
//   false = 旧口径（det 侧原始拼接 + 4D 空间 kpt 张量），由公共适配层解码/搬运。
//   声明 true 后，任何再次 dfl_decode / 再次 sigmoid(vis) 的路径都必须先过
//   `check_decode_op`（否则确定性拒绝），见下方注释。
struct RawPrediction {
    std::int64_t nc = 0;
    std::int64_t kpt_channels = 0;
    std::int64_t anchors = 0;
    // row-major：values[row * anchors + anchor]，rows = 4 + nc + kpt_channels
    std::vector<double> values;
    // letterbox 反算（坐标域与原图一致性由这里保证）
    double letterbox_ratio = 1.0;
    std::array<double, 2> letterbox_pad{0.0, 0.0};
    std::array<std::int64_t, 2> image_hw{0, 0};  // 原图 (高, 宽)
    // 上游是否已完成解码（坐标 = letterbox 像素、vis 已 sigmoid）。缺省 false 保持旧口径。
    bool decode_folded = false;

    std::int64_t rows() const noexcept { return 4 + nc + kpt_channels; }
    double at(std::int64_t row, std::int64_t anchor) const noexcept {
        return values[static_cast<std::size_t>(row * anchors + anchor)];
    }
};

// ── [T13-C] det 子集兜底：结构视图 / 结构条件 / 一次性提示门（纯结构化，无副作用）──
// 场景（C-2）：上游原始预测仍带 kpt 段（kpt_channels > 0），但本次要用的 head 侧
// **没有任何 kpt 通道**（kpt_channels == 0，例如 IR pose 事实不可用 ⇒ 通用 pose spec
// 构造不出来，只能按 det-only 解码）。这不是数据错误：kpt 段只是 det 段之后的结构
// 后缀（行布局「det 行在前」，见上文 RawPrediction 注释），det 解码只读 0:4+nc 行。
// 直接把带 kpt 段的 raw 交给 det-only head 会让 check_raw_prediction 报 V3P1001
// （通道数不一致），所以这里给一个**只解框**的结构子集视图。
//
// det_only_view：按既有行布局把 raw 截成 kpt_channels=0、values.size()==(4+nc)*anchors
// 的视图。**纯结构化**：不重排、不重算、不改任何数值，det 段逐位相同（逐行逐列可对拍），
// 入参不被修改；det 段之外的元信息（letterbox / image_hw / decode_folded）原样保留
// （反算口径不变，框坐标域仍是 letterbox 像素）。
// 越界不读：values 尺寸不足时按 min 截断（此时 rows×anchors 与尺寸不符，交给
// check_raw_prediction 报 V3P1001，不在这里猜）。
inline RawPrediction det_only_view(const RawPrediction& raw) {
    RawPrediction v;
    v.nc = raw.nc;
    v.kpt_channels = 0;   // ⇒ rows() == 4 + nc（kpt 段被结构性丢弃）
    v.anchors = raw.anchors;
    const std::int64_t det_rows = 4 + (raw.nc > 0 ? raw.nc : 0);
    const std::size_t want =
        (det_rows > 0 && raw.anchors > 0)
            ? static_cast<std::size_t>(det_rows) * static_cast<std::size_t>(raw.anchors)
            : 0;
    const std::size_t n = std::min(want, raw.values.size());
    v.values.assign(raw.values.begin(),
                    raw.values.begin() + static_cast<std::ptrdiff_t>(n));
    v.letterbox_ratio = raw.letterbox_ratio;
    v.letterbox_pad = raw.letterbox_pad;
    v.image_hw = raw.image_hw;
    v.decode_folded = raw.decode_folded;
    return v;
}

// 结构条件（纯判断）：raw 侧带 kpt 段、head 侧没有 kpt 通道 ⇒ 只能只解框。
// 负向边界很重要：正常 pose（head 有 kpt 通道）与 office（raw 无 kpt 段）都必须为
// false —— 兜底绝不能在正常路径上生效（C-2）。
inline bool needs_det_only_fallback(const RawPrediction& raw,
                                    const HeadBinding& head) noexcept {
    return raw.kpt_channels > 0 && head.kpt_channels == 0;
}

// 一次性提示门：调用方在首次触发时打一行日志，之后静默（C4：绝不逐帧刷同一行）。
// 线程安全（compare_exchange）：多线程下也只有一次返回 true。
struct OnceNotice {
    std::atomic<bool> fired{false};
    bool first() noexcept {
        bool expected = false;
        return fired.compare_exchange_strong(expected, true);
    }
    void reset() noexcept { fired.store(false, std::memory_order_relaxed); }
};

// ── 解码契约静态自检入口（C7：解码不重复执行） ─────────────────────────────
// 任何「二次解码」的实现（det 的 8 行 DFL、kpt vis 的 sigmoid）在动手前必须先过这里：
//   decode_folded == false ⇒ 放行（原始拼接/合成路径，本来就要解码）；
//   decode_folded == true  ⇒ 确定性拒绝（V3P1001），报文点名被禁止的操作。
// 负向自检见 test/probe：对同一份 decode_folded=true 的 RawPrediction 分别请求
// dfl_decode 与 sigmoid_vis，两次都必须失败（证明「禁止位」真的生效）。
enum class DecodeOp {
    dfl_decode = 0,   // det 原始拼接的 8 行 DFL → bbox（dist2bbox × stride）
    sigmoid_vis = 1,  // kpt 段 vis 的 sigmoid（图内已完成 ⇒ 禁止再做）
};

mylib::result<void> check_decode_op(const RawPrediction& raw, DecodeOp op);

// ── vis 不二次 sigmoid 的负向自检（可执行） ────────────────────────────────
// 前提：raw.decode_folded == true。断言两件事：
//   ① `gather_keypoint` 取出的 conf 与 raw 中存储的 vis **逐位相等**（没有任何变换）；
//   ② 该值若被误当作 logits 再做一次 sigmoid 会得到**不同**的数值
//      （⇒「二次 sigmoid」是可检测的变换，自检不是形式主义）。
// 任一不成立 ⇒ 确定性失败（V3P1001），自检失败即表示解码契约被破坏。
mylib::result<void> check_vis_not_resigmoided(const RawPrediction& raw,
                                              const HeadBinding& head,
                                              std::int64_t class_id,
                                              std::int64_t anchor);

// 形状/通道自检（确定性错误 V3P1001）：nc / kpt_channels 必须与 head 绑定一致
mylib::result<void> check_raw_prediction(const RawPrediction& raw,
                                         const HeadBinding& head);

// ── 帧元信息（与模型输出无关） ─────────────────────────────────────────────
struct FrameMeta {
    std::string frame_id;
    std::int64_t frame_index = 0;
    double timestamp = 0.0;
    std::int64_t imgsz = 0;
};

// ── 检测框（NMS 之后；坐标已换回原图像素） ─────────────────────────────────
struct Detection {
    std::int64_t anchor_index = -1;
    std::int64_t class_id = 0;
    double class_conf = 0.0;
    std::array<double, 4> bbox{0.0, 0.0, 0.0, 0.0};  // 原图像素 x1,y1,x2,y2
    std::vector<double> class_scores;  // 该 anchor 上全部类别概率（类别混淆判定用）
};

// 坐标换算（letterbox 像素 → 原图像素，并夹到图像范围内）
double to_origin_coord(const RawPrediction& raw, double v, std::int64_t axis,
                       std::int64_t limit) noexcept;
std::array<double, 4> to_origin_box(const RawPrediction& raw,
                                    const std::array<double, 4>& lb_box) noexcept;

std::array<double, 4> xyxy_from_cxcywh(double cx, double cy, double w, double h) noexcept;
double box_iou_xyxy(const std::array<double, 4>& a,
                    const std::array<double, 4>& b) noexcept;
// 点是否在框内（tol = 容差，允许超出 tol 像素仍算框内；负 tol 视为 0）
bool point_in_box(double x, double y, const std::array<double, 4>& box,
                  double tol = 0.0) noexcept;

// ── 第 1 步：按类 NMS ─────────────────────────────────────────────────────
struct Survivor {
    std::int64_t class_id = 0;
    std::int64_t anchor = -1;
    double class_conf = 0.0;
};

// 输出顺序（确定性，与 Python 一致）：类别升序；同类内按分数降序（同分 anchor 升序）。
std::vector<Survivor> nms_per_class(const RawPrediction& raw, const HeadBinding& head,
                                    const NmsConfig& cfg);

// 第 1 步完整产出：survivors → Detection（坐标换回原图像素 + 全类分数）
std::vector<Detection> decode_detections(const RawPrediction& raw,
                                         const HeadBinding& head, const NmsConfig& cfg);

// ── 第 2 步：类别条件 gather ──────────────────────────────────────────────
struct GatheredKeypoint {
    double x = 0.0;   // 原图像素
    double y = 0.0;
    double conf = 0.0;  // 本类 slot 的 vis（原样，不做阈值处理）
};

// 取**本类那一个** slot 的第一个关键点（激光有效破坏点 = 主茎基部）。
// 作物类（class_kpt_channels == 0）恒返回 nullopt —— 结构上没有通道，与阈值无关。
//
// ★ 已解码通道的取值口径（C7）：
//   - 只做「本类 slot 通道 → 行号」的**直接取值**（行 = 4 + nc + class_kpt_channel），
//     不做任何空间张量 gather（4D [1,C,H,W] 的逐像素搬运属于上游合并适配层，
//     不在这里做）；
//   - 坐标原样返回（letterbox 像素），由 `to_origin_coord` 只做**一次**逆映射；
//   - vis 原样返回（图内已 sigmoid），**不再做 sigmoid、不做阈值处理**
//     （low_kp_conf 是第 3 步的 veto 判据，不是本函数的解码动作）。
std::optional<GatheredKeypoint> gather_keypoint(const RawPrediction& raw,
                                                const HeadBinding& head,
                                                std::int64_t class_id,
                                                std::int64_t anchor);

}  // namespace AI::neural_network::v3::run::processors
