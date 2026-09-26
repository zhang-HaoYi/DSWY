// ciou_geometry.h - CIoU 中心距 ρ² 的单一事实源
//
// CIoU 中心距平方 ρ² 在三处出现：
//   1. loss 侧 ciou_forward（前向距离项 d2/c）
//   2. loss 侧 ciou_grad（距离项全导数里的 d2）
//   3. 分配器侧 CqglwTaaAssigner::geo_weight（几何门控 w_geo 的分子）
// 本头把该表达式收敛为一个 inline 纯函数，三处共用，避免同一数学量在
// 不同文件里各写一份、日后改一处漏两处。
//
// 位级一致约定：函数体与三处原内联表达式 (px-tx)*(px-tx)+(py-ty)*(py-ty)
// 逐运算相同（先各自相减、再各自平方、最后同序相加），IEEE-754 下结果位模式
// 完全一致 ⇒ 抽取动作本身不移动任何 loss 数值基线。
//
// 注：assign() 先于 loss 的 CIoU 执行，运行时无法取回 loss 已算的 ρ²，
// 也不存在历史反向通道 ⇒ 采用「同源纯函数」而非「复用运行时产出」。

#pragma once

namespace AI::neural_network::core {

// CIoU ρ² 单一事实源：ciou_forward / ciou_grad / 门控 geo_weight 共用。
// px,py = 预测框中心；tx,ty = GT 框中心；返回 (Δx² + Δy²)。
inline float ciou_center_dist2(float px, float py, float tx, float ty) {
    const float dx = px - tx;
    const float dy = py - ty;
    return dx * dx + dy * dy;
}

} // namespace AI::neural_network::core
