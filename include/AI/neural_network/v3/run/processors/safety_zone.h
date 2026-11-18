// safety_zone.h - V3 T6 安全区几何 / 最近保护区作物 / u 映射 / allowed_offset
//
// 本模块**只做几何与算术**，不做任何裁定（veto 由第 4/5/7 步处理器按这里的测量值判定）。
// 语义真源（逐字对齐）：
//   E:\...\python\除草机-框选-关键点模型\src\safety.py（唯一实现）
//   docs\控制接口文档.md §5.1（D1 修复后语义）/ §5.3（allowed_offset 下限不截断）
//   docs\阈值表.md §1（safety_zone / offset / priority 全部参数）
//
// ★ d 的语义（D1 修复后）：d = **所有**保护区作物框里最小的「到原始框的距离」
//   （min d_box），**不是**「某个框（例如 d_zone 最小那个框）的 d_box」。
//   in_zone = **任一**框的安全区距离为 0（min d_zone == 0）。
//   两个量各自取全局最小，**允许来自不同的框**；下标分开记（index / zone_index）。
//
// ★ 安全区不变量（D2 修复后，rect 与 ellipse 都必须满足）：
//   **任意落在作物原始框内（含边界）的点，zone_distance() 返回 0**。
//   落地两层：①框内短路；②椭圆横向半轴取 max(框半宽, (框半宽+margin)×ratio)。
//
// ★ allowed_offset = min(max_offset, d - r_spot - margin - u)：**下限不截断到 min_tol**
//   （负值有物理含义：光斑会压进安全区）；截断会让「allowed_offset < min_tol」永假。
//
// ★ mm_per_px = 0.1 是**占位值**（未经相机标定）⇒ 本模块输出的毫米量不得当安全结论（C7）。

#pragma once

#include <array>
#include <cstddef>
#include <optional>
#include <vector>

#include "AI/neural_network/v3/run/processors/postprocess_config.h"

namespace AI::neural_network::v3::run::processors {

// ── 点到几何体的距离（像素域） ──────────────────────────────────────────────
// 点到轴对齐矩形的欧氏距离；点在矩形内或边界上返回 0。
double rect_distance(double px, double py, const std::array<double, 4>& box) noexcept;

// 点到轴对齐椭圆的欧氏距离（半轴 a/b = x/y 向）；点在椭圆内或边界上返回 0。
// 椭圆外点无闭式解：角度粗扫（kEllipseScan 个样本）+ 三分细化（kEllipseRefine 次），
// 迭代次数固定 ⇒ 同输入同输出（位级可复现）。a 或 b 近 0 时退化为矩形距离。
double ellipse_distance(double px, double py, double cx, double cy, double a,
                        double b) noexcept;
inline constexpr int kEllipseScan = 360;
inline constexpr int kEllipseRefine = 60;

// 点到「保护区作物框（可外扩 margin）构成的安全区」的欧氏距离，像素。
// geometry == ellipse：半轴 = max(框半宽, (框半宽+margin)×axis_ratio) 与 框半高+margin；
// geometry == rect：框四边各外扩 margin。
double zone_distance(double px, double py, const std::array<double, 4>& box,
                     double margin_px, ZoneGeometry geometry,
                     double ellipse_axis_ratio) noexcept;

// 芦笋/保护区作物的**茎基点估计**（框底边中点）：芦笋不回归关键点，这只是估计，
// 只作交叉核对量记录，**不参与任何安全判定**。
std::array<double, 2> protected_stem_base(const std::array<double, 4>& box) noexcept;

// ── 最近保护区作物（一次算全部框；d 与 in_zone 各取全局最小） ──────────────
struct NearestProtected {
    // argmin(d_box)：喂 allowed_offset 的 d 来自哪个框；-1 = 本帧无保护区框
    int index = -1;
    // min(d_box)：到**任一**保护区作物原始框的最小距离（像素）；无框 ⇒ nullopt
    std::optional<double> d_box_px;
    // min(d_zone)：到**任一**安全区的最小距离（像素）；无框 ⇒ nullopt
    std::optional<double> d_zone_px;
    // 到 index 那个框的茎基点估计的距离（像素，仅交叉核对）
    std::optional<double> d_stem_px;
    // in_zone = min(d_zone) <= eps（任一框安全区被踩中）
    bool in_zone = false;
    // argmin(d_zone)：in_zone 判据来自哪个框；-1 = 无
    int zone_index = -1;
    // 全部框的 d_zone（与 boxes 同序；供 overlap 作物类别统计，确定性）
    std::vector<double> zone_distances;

    bool has_box() const noexcept { return index >= 0; }
    // argmin(d_box) 与 argmin(d_zone) 是否指向不同框（D1 的关键构造；>0 属正常）
    bool index_differs() const noexcept { return index != zone_index; }
};

// 求关键点到本帧全部保护区作物框的距离（boxes 为原图像素 x1,y1,x2,y2）。
NearestProtected nearest_protected(const std::array<double, 2>& kp_xy,
                                   const std::vector<std::array<double, 4>>& boxes,
                                   const PostprocessConfig& cfg);

// ── u：kp_conf → 定位不确定性（毫米，分段线性） ────────────────────────────
// 锚点之间分段线性；越界钳制到端点（**不外推**：外推会让 kp_conf→1 时 u 变负）；
// u 恒 > 0（配置校验强制，u=0 等于宣称关键点没有定位误差）。
double uncertainty_from_conf(double kp_conf, const std::vector<double>& anchors,
                             const std::vector<double>& u_values);

// ── allowed_offset ─────────────────────────────────────────────────────────
struct OffsetResult {
    std::optional<double> d_mm;     // d（毫米）；nullopt = 本帧无保护区作物框
    double r_spot_mm = 0.0;
    double margin_mm = 0.0;
    double u_mm = 0.0;
    double allowed_offset = 0.0;    // min(max_offset, d - r_spot - margin - u)，**下限不截断**
    double allowed_offset_clamped = 0.0;  // max(allowed_offset, min_tol)：只给需要可用值的下游
    bool below_min_tol = false;     // allowed_offset < min_tol
    BelowMinTolAction action = BelowMinTolAction::veto;
    bool unbounded = false;         // 因「本帧无保护区框」而取上限 max_offset
};

// 按 min(max_offset, d - r_spot - margin - u) 计算；d_mm == nullopt ⇒ 取 max_offset。
// ★ 这不等于「安全」：是否真的可以打仍由控制侧独立判定（C4）。
OffsetResult allowed_offset_from_distance(std::optional<double> d_mm, double kp_conf,
                                          const PostprocessConfig& cfg);

}  // namespace AI::neural_network::v3::run::processors
