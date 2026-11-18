// postprocess_types.h - V3 T6 后处理结构化候选输出（FrameDocument / Record / 六类 veto）
//
// 真源（逐字对齐，不许自创字段名或阈值）：
//   E:\文档\work_space\python\除草机-框选-关键点模型\docs\控制接口文档.md  §2 帧级字段 / §3.1-§3.2 记录级字段
//   同工程 docs\阈值表.md §1（后处理安全链路全部参数）
//   同工程 docs\安全需求文档.md（识别侧只做第一层门控，fire_allowed 归控制侧）
//   同工程 docs\数据集格式要求.md（nc=4；class 0 asparagus 只框无关键点；草种各独占 1 slot）
//
// 责任边界（C4，逐字理解）：
//   fire_allowed = vision_pass && control_safety_check && hardware_interlock
//   识别侧**只**产出 vision_pass / record 证据；fire_allowed / control_safety_check /
//   hardware_interlock 在 C++ 结构里**没有成员**（不给任何默认 true 的路径），
//   只在序列化时显式写 null + fire_allowed_owner="control_side" + 说明文字。
//
// 六类 veto 是**封闭枚举**（新增第七类属接口变更，禁止）：
//   class_ambiguous / kp_out_of_box / low_kp_conf / overlap_asparagus / too_close / temporal_unstable
//   其中「overlap_crop」是第 4 步 overlap 判据的**内部类别名**（携带作物类别），
//   对线上字符串渲染为 overlap_asparagus（兼容既有六类语义，见 veto_reason_wire_name）。
//
// 确定性（C12 口径）：本文件的全部字段都是值类型 + 有序容器（std::map / std::vector），
// JSON 序列化输出按键有序 ⇒ 同输入同字节，可直接落盘取证。

#pragma once

#include <array>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "mylib/result.hpp"

namespace AI::neural_network::v3::run::processors {

// ── 管线步号（顺序固定不可调换，C9；依据 控制接口文档.md §5A.2 采纳口径） ────
enum class PipelineStage : int {
    nms = 1,                     // 第 1 步 NMS
    class_conditioned_gather = 2,  // 第 2 步 类别条件 gather（含类别门 class_gate）
    keypoint_box_filter = 3,     // 第 3 步 框滤关键点（含 low_kp_conf）
    safety_zone = 4,             // 第 4 步 保护区作物安全区（d / in_zone）
    allowed_offset = 5,          // 第 5 步 allowed_offset（含 too_close）
    temporal_consistency = 6,    // 第 6 步 时序（T6 第二阶段实现，本阶段占位）
    risk_grading = 7,            // 第 7 步 风险分级（priority + vision_pass + veto）
};
const char* pipeline_stage_name(PipelineStage s) noexcept;
inline constexpr int kPipelineStageCount = 7;

// ── 六类 veto（封闭枚举） ───────────────────────────────────────────────────
// overlap_crop 是第 4 步 overlap 判据的类别名（携带作物类别）；线上字符串渲染为
// overlap_asparagus（六类封闭枚举里唯一的第 4 步成员）。
enum class VetoReason {
    class_ambiguous = 0,    // 第 2 步：本类置信度低 / 与次优类别概率差过小
    kp_out_of_box = 1,      // 第 3 步：关键点不在自己的检测框内（含 box_tolerance_px）
    low_kp_conf = 2,        // 第 3 步：草种**本 slot** 的 vis < min_kp_conf
    overlap_crop = 3,       // 第 4 步：关键点落入保护区作物安全区（任一框踩中）
    too_close = 4,          // 第 5 步：allowed_offset < min_tol 且处置为 veto
    temporal_unstable = 5,  // 第 6 步：连续被看到的帧数 < window_frames（本阶段未实现）
};
inline constexpr std::size_t kVetoReasonCount = 6;

// 内部类别名（overlap_crop 返回 "overlap_crop"；其余同名）
const char* veto_reason_category_name(VetoReason r) noexcept;
// 线上字符串（六类封闭枚举；overlap_crop → "overlap_asparagus"）
const char* veto_reason_wire_name(VetoReason r) noexcept;
// 主串渲染：第 4 步 overlap 且**唯一命中的作物类是 asparagus（class_id 0）**时
// 与 wire 名一致（overlap_asparagus）；其余情况仍渲染 overlap_asparagus（封闭枚举），
// 作物类别由 Record::overlap_crop_* 字段携带（多作物场景见 Record 字段说明）。
std::string render_veto_reason(VetoReason r, std::int64_t overlap_crop_class_id);
// 管线步骤号（用于「主因取管线最早、同步骤字典序稳定」的排序）
int veto_reason_step(VetoReason r) noexcept;
// 线上字符串 → 枚举（往返用；未知名返回 false）
bool veto_reason_from_wire_name(const std::string& name, VetoReason& out) noexcept;

// 六类主因选择：按（管线步号, 线上字符串字典序）取最小 —— 与 Python
// io_schema.VETO_STEP + min(key=(step, name)) 逐字等价。
std::optional<VetoReason> select_primary_veto(const std::vector<VetoReason>& reasons);

// ── 责任边界常量（C4） ─────────────────────────────────────────────────────
// fire_allowed 的责任方标识；序列化每帧都带，可被文本检索。
inline constexpr const char* kFireAllowedOwner = "control_side";
// fire_allowed 随行说明（不得改成「识别侧已保证安全」这类表述）。
extern const char* const kFireAllowedNote;
// 识别侧所属门槛层次（哲学文档第 66 行）。
extern const char* const kVisionLayerNote;
// 噪声数据声明（C7）：随每帧落盘，防止噪声结果被当成性能/安全结论。
extern const char* const kDataNote;
// allowed_offset < min_tol 走 high_risk 分支时的风险标记。
inline constexpr const char* kRiskFlagBelowMinTol = "high_risk_below_min_tol";
// 时序单帧豁免标记（第 6 步；本阶段只保证字段可表达，未参与时序时恒不出现）。
inline constexpr const char* kTemporalSingleFrameExempt = "temporal_single_frame_exempt";
// 保护区作物的类别号真源：数据集格式要求.md「class 0 = asparagus」（顺序即 class_id，
// 不得另立一套）。overlap_asparagus 渲染与「唯一命中作物是芦笋」判定用此常量。
inline constexpr std::int64_t kAsparagusClassId = 0;

// ── 单条记录（控制接口文档 §3.1 必需字段 + §3.2 可追溯性扩展 + T6 扩展） ──
struct Record {
    // ── §3.1 哲学文档第六节要求的字段（必须存在） ──
    std::string frame_id;                  // 帧标识（冗余，便于记录独立成行）
    double timestamp = 0.0;                // 采集时刻（秒）
    std::int64_t class_id = 0;             // 类别号（真源 keypoint_schema.CLASS_NAMES 顺序）
    double class_conf = 0.0;               // 该 anchor 上本类 sigmoid 概率
    std::array<double, 4> bbox{0.0, 0.0, 0.0, 0.0};  // [x1,y1,x2,y2] 原图像素
    std::optional<std::array<double, 2>> kp;  // 主茎基部 [x,y] 原图像素；作物恒 nullopt
    std::optional<double> kp_conf;            // 本类 slot 的 vis；作物恒 nullopt
    std::optional<double> kp_uncertainty;     // 定位不确定性 u（毫米）；作物恒 nullopt
    std::optional<double> d_to_asparagus;     // d（毫米，喂 allowed_offset）；无作物框 ⇒ nullopt
    std::optional<double> allowed_offset;     // min(max_offset, d - r_spot - margin - u)，不截断
    int priority = 0;                         // 风险分级（越小越危险；-2 veto / -1 作物证据）
    bool vision_pass = false;                 // 识别侧第一层门控（不是放火许可）
    std::optional<VetoReason> veto_reason;    // 主因（管线最早一条）；无 veto ⇒ nullopt

    // ── §3.2 可追溯性扩展（不替代上面任何一个） ──
    std::vector<VetoReason> veto_reasons;     // 全部触发（按管线顺序）
    std::string class_name;                   // 类别名（只作日志/人工核对）
    std::optional<int> kp_slot;               // 本类关键点 slot；作物恒 nullopt
    double class_margin = 0.0;                // 本类概率 − 次优类概率
    double class_runner_up_conf = 0.0;        // 次优类别概率
    std::optional<bool> kp_in_box;            // 落在自己框内（含 box_tolerance_px）；无 kp ⇒ nullopt
    std::optional<bool> kp_in_other_box;      // 落在**其他草种候选**框内（独立信号，只降 priority）
    std::optional<bool> kp_in_protected_box;  // 落在**保护区作物**框内（独立信号，恒记录）
    bool is_target = true;                    // 是否候选目标（保护区作物 = false）
    std::optional<std::string> risk_flag;     // high_risk_below_min_tol（below_min_tol_action=high_risk）
    std::optional<std::string> safety_geometry;  // 第 4 步几何（rect/ellipse）；无 kp ⇒ nullopt
    int temporal_frames_seen = 0;             // 0 = 未参与时序；>=1 = 该轨迹连续被看到帧数
    std::vector<std::string> temporal_exemptions;  // 时序显式豁免（单帧豁免标记）
    int nearest_asparagus_index = -1;         // argmin(d_box)；-1 = 无保护区框
    int nearest_asparagus_zone_index = -1;    // argmin(d_zone)；可与上一个不同（D1）
    int raw_index = -1;                       // 原始 anchor 下标（回张量逐值复核）

    // ── T6 扩展：overlap_crop 携带作物类别（六类语义之外的**类别信息**） ──
    // veto 类别仍是六类封闭枚举（overlap_asparagus）；这里给出「命中的是哪个作物类」。
    std::int64_t overlap_crop_class_id = -1;     // argmin(d_zone) 那个作物框的类别；-1 = 无
    std::string overlap_crop_class_name;         // 同上类别名
    bool overlap_crop_is_asparagus = false;      // 唯一命中的作物类是否恰为 asparagus(class 0)
    std::vector<std::int64_t> overlap_crop_classes;  // 全部被踩中安全区的作物类别（去重升序）

    // 线上字符串视图（序列化与用例断言用；顺序 = veto_reasons 顺序）
    std::vector<std::string> veto_reason_strings() const;
    std::string veto_reason_string() const;  // 空串 = 无 veto
    std::vector<std::string> veto_category_strings() const;
};

// ── 记录不变量（运行期强制，违反 ⇒ 确定性错误 V3P1006）：
// - 作物记录（is_target=false）的 kp/kp_conf/kp_uncertainty/kp_slot 必须全空缺；
// - 作物记录 priority == -1（证据记录专用档），vision_pass == false；
//   **且不得携带时序状态**（temporal_frames_seen 必须 0、temporal_exemptions 必须为空）；
// - vision_pass=true ⇒ is_target && veto_reasons 为空；
// - class_id >= 0 且 bbox 四个分量有限。
mylib::result<void> validate_record(const Record& rec);

// ── 派生计数（序列化时按 records 现算，避免双真源） ─────────────────────────
struct FrameCounts {
    std::int64_t n_records = 0;
    std::int64_t n_targets = 0;      // is_target == true
    std::int64_t n_vision_pass = 0;  // vision_pass == true
    std::int64_t n_vetoed = 0;       // not vision_pass
    std::int64_t n_crop_records = 0; // is_target == false（保护区作物证据）
};
FrameCounts count_records(const std::vector<Record>& records);

// ── 一帧文档（控制接口文档 §2） ────────────────────────────────────────────
// ★ 注意：本结构**没有** fire_allowed / control_safety_check / hardware_interlock
//   成员 —— 这是「结构上不给这些字段任何默认 true 的路径」的落地方式（C4）。
//   序列化时显式写 null + owner + 说明，见 frame_document_to_json()。
struct FrameDocument {
    std::string frame_id;
    std::int64_t frame_index = 0;
    double timestamp = 0.0;
    std::array<std::int64_t, 2> image_hw{0, 0};  // 原图 (高, 宽)：坐标都在这个坐标系里
    std::int64_t imgsz = 0;                     // 网络输入边长
    // preprocess 的三个子字段（letterbox_ratio / letterbox_pad / coordinate_space）
    double letterbox_ratio = 1.0;
    std::array<double, 2> letterbox_pad{0.0, 0.0};
    std::map<std::string, std::string> diagnostics;  // 七步逐步计数 + 参数 + 责任说明
    std::vector<Record> records;                     // 本帧全部记录（草种候选 + 作物证据）
};

// deterministic JSON（按键有序；浮点以最短往返表示）：
// 帧级含派生计数 n_records / n_targets / n_vision_pass，且恒写
// fire_allowed=null / control_safety_check=null / hardware_interlock=null /
// fire_allowed_owner="control_side" / fire_allowed_note / vision_layer / data_note。
mylib::result<std::string> frame_document_to_json(const FrameDocument& doc);
// 单条记录的 JSON 文本（取证与用例断言用；同样确定性）
mylib::result<std::string> record_to_json(const Record& rec);

// 记录/帧文档中坐标空间的固定说明文本（preprocess.coordinate_space）
inline constexpr const char* kCoordinateSpaceNote =
    "bbox/kp 均已换回原图像素（x1,y1,x2,y2）";

}  // namespace AI::neural_network::v3::run::processors
