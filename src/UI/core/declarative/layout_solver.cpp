// ============================================================================
// 两趟布局求解器 box_solver 实现 —— WindowUI 声明式重构 S2 阶段
// ----------------------------------------------------------------------------
// 递归的 measure + layout 两趟求解。纯函数、只读遍历 ui_node，
// 不触碰控件树/窗口，故可直接单测、可后台线程复用（S3）。
//
// 布局语义取自 ui_node::layout_slot：
//   * desc（layout_descriptor）—— 完整的声明式 flex 布局描述（推荐方式）；
//   * 旧便捷字段 stretch/margin/flex —— 作为『旧 stretch_mode 语义在约束层
//     的 sugar』并入求解（margin/flex 与 desc 对应字段取并集；stretch 在
//     无 desc.align_items 时视作次轴 stretch）。
// ============================================================================

#include "UI/declarative/layout_solver.h"

#include <algorithm>
#include <vector>

namespace ui {
namespace declarative {

    namespace {

        // 求解深度上限，防止异常构图导致无限递归（与容器 layout_children 一致）
        constexpr int kMaxDepth = 32;

        // 合并布局 slot：把旧便捷字段模糊进 desc，得到有效布局参数。
        // 返回对 slot 内 desc 的引用（desc 为值语义，此处仅作为派生来源）。
        struct eff_layout {
            const layout_descriptor& desc;     // 指向 node.layout.desc
            int  flex   = 0;                   // 合并后的 flex 权重
            layout_inset margin;               // 合并后的外边距

            eff_layout(const ui_node& n)
                : desc(n.layout.desc),
                  flex(n.layout.desc.flex != 0 ? n.layout.desc.flex : n.layout.flex),
                  margin(n.layout.desc.margin.has_any()
                             ? n.layout.desc.margin
                             : layout_inset(n.layout.margin)) {}
        };

        // 主轴方向上的取成员命名抽象（main/cross）
        inline bool is_column(const layout_descriptor& l) {
            return l.direction == flex_direction::column;
        }

        // 取 rect 的主轴/次轴定位与尺寸（vertical=true 时主轴为 y/height）
        inline int main_pos(const rect& r, bool vertical) { return vertical ? r.y : r.x; }
        inline int main_size(const rect& r, bool vertical) { return vertical ? r.height : r.width; }
        inline int cross_pos(const rect& r, bool vertical) { return vertical ? r.x : r.y; }
        inline int cross_size(const rect& r, bool vertical) { return vertical ? r.width : r.height; }

        // 由 rect 组合主轴/次轴的起点与长度生成新 rect
        inline rect compose_rect(int main_pos_, int main_sz, int cross_pos_, int cross_sz, bool vertical) {
            return vertical
                ? rect(cross_pos_, main_pos_, cross_sz, main_sz)
                : rect(main_pos_, cross_pos_, main_sz, cross_sz);
        }

        // margin 沿主轴（子项左右/上下）贡献的边距
        inline int margin_main(const eff_layout& l, bool vertical) {
            return vertical ? (l.margin.top + l.margin.bottom) : (l.margin.left + l.margin.right);
        }
        // margin 沿次轴贡献的边距
        inline int margin_cross(const eff_layout& l, bool vertical) {
            return vertical ? (l.margin.left + l.margin.right) : (l.margin.top + l.margin.bottom);
        }
        // margin 沿主轴前导一侧（起始侧）
        inline int margin_main_lead(const eff_layout& l, bool vertical) {
            return vertical ? l.margin.top : l.margin.left;
        }
        // margin 沿次轴前导一侧
        inline int margin_cross_lead(const eff_layout& l, bool vertical) {
            return vertical ? l.margin.left : l.margin.top;
        }
        // margin 沿次轴结束一侧
        inline int margin_cross_end(const eff_layout& l, bool vertical) {
            return vertical ? l.margin.right : l.margin.bottom;
        }

        // 解析声明尺寸：percent → 基于 avail 的比例；否则取 px。返回是否显式声明
        inline bool resolve_declared(bool is_set, bool is_percent, int value, int avail, int& out) {
            if (!is_set) return false;
            out = is_percent ? (avail * value / 100) : value;
            return true;
        }

        // 对最终主轴/次轴尺寸施加 min/max 约束
        inline int clamp_axis(int v, bool min_set, int min_v, bool max_set, int max_v) {
            if (min_set && v < min_v) v = min_v;
            if (max_set && v > max_v) v = max_v;
            if (v < 0) v = 0;
            return v;
        }

        // 求解某节点在其一般情况（由父级布局）下的自然尺寸。
        // avail 为父容器给出的可用空间（用于解析百分比与内容包裹）。
        ui::size natural_size(const ui_node& n, const ui::size& avail, int depth);

        // 容器内容包裹：在未显式声明主轴/次轴尺寸时，
        // 依据已测量子级内容推得容器期望尺寸。
        struct content_size {
            int main_max   = 0;   // 主轴累计内容（同向排列总和 / 存储子项主轴）
            int cross_max  = 0;   // 次轴最大内容
            int child_cnt  = 0;
        };
        content_size compute_content(const ui_node& n, const ui::size& avail, int depth) {
            content_size cs;
            const bool col   = is_column(n.layout.desc);
            const int  gap   = n.layout.desc.gap;
            const layout_inset& pad = n.layout.desc.padding;

            // W2：子级百分比基准统一为「内缩 padding 后的内容区」，
            // 与 layout 阶段（content = bound 内缩 padding）保持一致，
            // 避免 measure / layout 两趟百分比口径不一致。
            const int content_w = avail.width  - pad.left  - pad.right;
            const int content_h = avail.height - pad.top   - pad.bottom;
            const ui::size content_avail((std::max)(content_w, 0), (std::max)(content_h, 0));

            for (const auto& child : n.children) {
                const auto sz = natural_size(child, content_avail, depth + 1);
                cs.child_cnt++;
                const int c_main  = main_size({0, 0, sz.width, sz.height}, col);
                const int c_cross = cross_size({0, 0, sz.width, sz.height}, col);
                const eff_layout eff(child);
                const int m_main  = margin_main(eff, col);
                cs.main_max  += c_main + m_main;          // 主轴同向累计
                cs.cross_max  = (std::max)(cs.cross_max, c_cross);  // 次轴取最大
            }
            if (cs.child_cnt > 0) {
                cs.main_max += (cs.child_cnt - 1) * gap;  // 加上子级主轴间距
            }
            return cs;
        }

        // 求解某节点在一般情况下的自然期望尺寸
        ui::size natural_size(const ui_node& n, const ui::size& avail, int depth) {
            if (depth > kMaxDepth) return {0, 0};
            const auto& D = n.layout.desc;

            int w = 0, h = 0;
            const bool w_decl = resolve_declared(D.width_set, D.width_percent, D.width, avail.width, w);
            const bool h_decl = resolve_declared(D.height_set, D.height_percent, D.height, avail.height, h);

            // 声明了尺寸 → 直接用（并施加 min/max 约束）
            if (w_decl && h_decl) {
                return {
                    clamp_axis(w, D.min_w_set, D.min_w, D.max_w_set, D.max_w),
                    clamp_axis(h, D.min_h_set, D.min_h, D.max_h_set, D.max_h)
                };
            }

            // 需按子级内容包裹的容器
            if (D.is_flex_container) {
                content_size cs = compute_content(n, avail, depth);
                const bool vertical = is_column(D);
                // padding 计入内容尺寸贡献
                const int pad_main  = vertical ? (D.padding.top + D.padding.bottom)
                                               : (D.padding.left + D.padding.right);
                const int pad_cross = vertical ? (D.padding.left + D.padding.right)
                                               : (D.padding.top + D.padding.bottom);
                const int content_main = cs.main_max + pad_main;
                const int content_cross = cs.cross_max + pad_cross;

                if (!w_decl) w = (D.width_percent)
                                     ? (avail.width * D.width / 100)
                                     : (vertical ? content_cross : content_main);
                if (!h_decl) h = (D.height_percent)
                                     ? (avail.height * D.height / 100)
                                     : (vertical ? content_main : content_cross);
            }
            // 叶子未声明尺寸 → 尺寸为 0（无窗口依赖，无文本测量）

            return {
                clamp_axis(w, D.min_w_set, D.min_w, D.max_w_set, D.max_w),
                clamp_axis(h, D.min_h_set, D.min_h, D.max_h_set, D.max_h)
            };
        }

    } // namespace

    // ========================================================================
    // 对外接口：求解整棵子树布局
    // ========================================================================
    void box_solver::solve(const ui_node& root, const ui::rect& viewport, bounds_map& out) {
        // ---- W3: 无显式尺寸的 flex 根, 逐轴回退到内容自然包裹尺寸 ----
        // 根若为 flex 容器且 viewport 某轴 ≤0（未声明固定尺寸），按内容自然尺寸
        // 包裹生成合理默认视口，避免 flex 子项被压到 0 而全部叠在左上角。
        ui::rect vp = viewport;
        if (root.layout.desc.is_flex_container) {
            if (vp.width <= 0 || vp.height <= 0) {
                const ui::size nat = natural_size(root, ui::size{}, 0);
                if (vp.width <= 0)  vp.width  = nat.width;
                if (vp.height <= 0) vp.height = nat.height;
            }
        }

        // ---- F1: 「根约束」与「根本身是否容器」解耦 ----
        // 无条件先把根自身的 bounds 写为 viewport（无论根是否 flex 容器，
        // 根坐标恒为 viewport；根非 flex 容器时同样要承载子级声明式容器），
        // 再按根是否 flex 容器决定如何向子级分发，避免根非 flex 容器时
        // 整棵子树被 layout() 首行判定静默跳过（与 compiler 承诺冲突）。
        out[&root] = vp;
        if (root.children.empty()) return;

        if (root.layout.desc.is_flex_container) {
            // 根为 flex 容器：走容器分配逻辑（layout 内为每个 child 分配 bounds 并递归其子孙）
            layout(root, vp, out, 0);
            return;
        }
        // 根非 flex 容器：无 flex 规则可为 direct children 精确定位，无法精确摆放，
        // 故以根内缩 padding 后的内容区作为各 child 的初始 bound 逐 child 递归
        // （child 自己的 is_flex_container 决定其是否继续向其子孙分发），从而
        // 让「根非 flex 但其子为声明式容器」的子树也能被布局。
        const layout_descriptor& L = root.layout.desc;
        const rect inner(vp.x + L.padding.left, vp.y + L.padding.top,
                         (std::max)(vp.width - L.padding.left - L.padding.right, 0),
                         (std::max)(vp.height - L.padding.top - L.padding.bottom, 0));
        for (const auto& child : root.children) {
            layout(child, inner, out, 1);
        }
    }

    // ========================================================================
    // measure：测量含约束的期望尺寸（纯函数，不写 out）
    // ========================================================================
    ui::size box_solver::measure(const ui_node& n, const ui::size& avail, int depth) {
        return natural_size(n, avail, depth);
    }

    // ========================================================================
    // layout：把 bound 赋给 n 并递归分配子节点
    // ========================================================================
    void box_solver::layout(const ui_node& n, const ui::rect& bound,
                            bounds_map& out, int depth) {
        out[&n] = bound;
        if (depth > kMaxDepth) return;

        // 非 flex 容器或无子节点：不再分配子级
        if (!n.layout.desc.is_flex_container || n.children.empty()) return;

        const bool col = is_column(n.layout.desc);
        const layout_descriptor& L = n.layout.desc;

        // 内容区 = bounds 内缩 padding
        const int cx = bound.x + L.padding.left;
        const int cy = bound.y + L.padding.top;
        const int cw = bound.width  - L.padding.left - L.padding.right;
        const int ch = bound.height - L.padding.top  - L.padding.bottom;
        if (cw <= 0 || ch <= 0) return;
        const rect content(cx, cy, (std::max)(cw, 0), (std::max)(ch, 0));
        const int content_main = main_size(content, col);   // 主轴内容长
        const int content_cross = cross_size(content, col); // 次轴内容长

        // ---- 主轴 flex 分配 ----
        // 收集每个子项的（合并后）有效布局与 flex 权重
        std::vector<eff_layout> effs;
        effs.reserve(n.children.size());
        for (const auto& child : n.children) effs.emplace_back(child);

        // 固定消耗：非 flex 子项的自然主轴尺寸 + 全部子项主轴 margin
        int fixed_main = 0, flex_weight_sum = 0, child_count = 0;
        for (size_t i = 0; i < n.children.size(); ++i) {
            const auto& child = n.children[i];
            const auto& eff = effs[i];
            child_count++;
            fixed_main += margin_main(eff, col);   // margin 恒计入消耗
            if (eff.flex > 0) {
                flex_weight_sum += eff.flex;
            } else {
                const auto nat = natural_size(child, {content.width, content.height}, depth + 1);
                fixed_main += main_size({0, 0, nat.width, nat.height}, col);
            }
        }
        if (child_count > 0) fixed_main += (child_count - 1) * L.gap;

        // 剩余可分配给 flex 子项的空间
        const int free_main = content_main - fixed_main;
        // 记录每个子项的 flex 分配主轴长（非 flex 子为自然尺寸）
        std::vector<int> alloc_main(n.children.size(), 0);
        // 先收集参与弹性分配的 flex 子项索引（其余为固定子）
        std::vector<size_t> flex_idx;
        for (size_t i = 0; i < n.children.size(); ++i)
            if (effs[i].flex > 0) flex_idx.push_back(i);

        // 主轴 min/max 约束 —— 对 flex 分配结果施加该子项自身的约束
        auto clamp_mn = [&](const ui_node& c, int v) {
            const bool min_s = col ? c.layout.desc.min_h_set : c.layout.desc.min_w_set;
            const int  min_v = col ? c.layout.desc.min_h    : c.layout.desc.min_w;
            const bool max_s = col ? c.layout.desc.max_h_set : c.layout.desc.max_w_set;
            const int  max_v = col ? c.layout.desc.max_h    : c.layout.desc.max_w;
            if (min_s && v < min_v) v = min_v;
            if (max_s && v > max_v) v = max_v;
            return (v < 0) ? 0 : v;
        };

        // 固定子（flex<=0）沿主轴取自然尺寸（不参与剩余分配，始终填充）
        for (size_t i = 0; i < n.children.size(); ++i) {
            if (effs[i].flex > 0) continue;
            const auto nat = natural_size(n.children[i], {content.width, content.height}, depth + 1);
            alloc_main[i] = main_size({0, 0, nat.width, nat.height}, col);
        }

        if (flex_weight_sum > 0 && free_main > 0) {
            // flex 子项：按权重分配剩余空间。
            // W1：整数分配采用「逐项向下取整 + 余数补给靠前的 flex 子项」，
            // 保证 sum(alloc_main 的各 flex 子项) == free_main
            // （未触发该子项自身主轴的 min/max 约束时）。
            int used = 0;
            for (size_t fi : flex_idx) {
                const long long v = (long long)free_main * effs[fi].flex / flex_weight_sum;
                alloc_main[fi] = static_cast<int>(v);
                used += alloc_main[fi];
            }
            int remainder = free_main - used;   // 余数 ∈ [0, flex子项数-1]
            for (size_t fi : flex_idx) {
                if (remainder <= 0) break;
                ++alloc_main[fi];
                --remainder;
            }
            for (size_t fi : flex_idx) alloc_main[fi] = clamp_mn(n.children[fi], alloc_main[fi]);
        } else if (free_main < 0 && flex_weight_sum > 0) {
            // ---- T4: flex-shrink 加权收缩（对齐 CSS scaled flex shrink 语义）----
            // 主轴空间不足（fixed 消耗超出可用空间）时，固定/声明尺寸子项
            // （flex==0）优先保持自然尺寸；flex>0 子项按
            //   收缩权重 = flex 因子 × 主轴基准尺寸（自然主轴尺寸，不含 margin）
            // 加权分摊溢出量 overflow = -free_main（layout_descriptor 无独立
            // shrink 字段，复用 flex>0 作为可收缩标记 —— 决策已登记手册/检查点）。
            const int overflow = -free_main;

            // 收缩项收集：基准尺寸 / 加权 / min 下限（收缩后不得低于 min）
            struct shrink_item {
                size_t     idx;      // children 索引
                int        base;     // 主轴基准尺寸（自然尺寸，不含 margin）
                long long  weight;   // flex × base 加权
                int        floor_v;  // min 约束下限（≥0）
            };
            std::vector<shrink_item> items;
            for (size_t fi : flex_idx) {
                const auto nat = natural_size(n.children[fi],
                                              {content.width, content.height}, depth + 1);
                const int base = main_size({0, 0, nat.width, nat.height}, col);
                const auto& cd = n.children[fi].layout.desc;
                const bool min_s = col ? cd.min_h_set : cd.min_w_set;
                const int  min_v = col ? cd.min_h    : cd.min_w;
                const int floor_v = (std::max)(min_s ? min_v : 0, 0);
                items.push_back({fi, base,
                                 (long long)effs[fi].flex * (long long)base,
                                 floor_v});
            }

            // 逐项收缩量：整数取整 + 余数补给靠前项；收缩后目标值再过
            // clamp_mn 兜底（max 约束）。被 min 卡住的项冻结在 min，剩余
            // 收缩量按权重一轮重分摊给未触底者（不要求迭代收敛）。
            std::vector<int> shrink(items.size(), 0);
            long long weight_sum = 0;
            for (const auto& it : items) weight_sum += it.weight;
            if (weight_sum > 0) {
                std::vector<char> frozen(items.size(), 0);
                for (int round = 0; round < 2; ++round) {
                    // 本轮参与项：未冻结且仍有收缩余量（base→floor 之间）
                    std::vector<size_t> live;
                    long long live_weight = 0;
                    for (size_t k = 0; k < items.size(); ++k) {
                        const int cap = items[k].base - items[k].floor_v - shrink[k];
                        if (!frozen[k] && cap > 0) {
                            live.push_back(k);
                            live_weight += items[k].weight;
                        }
                    }
                    if (live.empty() || live_weight <= 0) break;
                    int absorbed = 0;
                    for (size_t k : live) {
                        long long s = (long long)overflow * items[k].weight / live_weight;
                        const int cap = items[k].base - items[k].floor_v - shrink[k];
                        if (s > cap) s = cap;   // 触底项本轮只收到 min 为止
                        shrink[k] += static_cast<int>(s);
                        absorbed += static_cast<int>(s);
                    }
                    // 整数余数补给靠前参与项（同样受 min 下限约束）
                    int remainder = overflow - absorbed;
                    for (size_t k : live) {
                        if (remainder <= 0) break;
                        const int cap = items[k].base - items[k].floor_v - shrink[k];
                        if (cap <= 0) continue;
                        const int add = (remainder < cap) ? remainder : cap;
                        shrink[k] += add;
                        absorbed += add;
                        remainder -= add;
                    }
                    // 触底（收缩量达 cap）项冻结，其未吸收部分进入下一轮重分摊
                    for (size_t k : live) {
                        if (shrink[k] >= items[k].base - items[k].floor_v) frozen[k] = 1;
                    }
                    if (absorbed >= overflow) break;   // 溢出量已全部吸收
                }
                // 未被吸收的剩余溢出量保留为总溢出（总占用可超出容器）——
                // 所有可收缩项均已触底或基准为 0，登记为已知行为。
            }
            // 基准尺寸减去收缩量得到最终主轴长，再过 clamp_mn（兜 max 等约束）
            for (size_t k = 0; k < items.size(); ++k)
                alloc_main[items[k].idx] = items[k].base - shrink[k];
            for (size_t fi : flex_idx) alloc_main[fi] = clamp_mn(n.children[fi], alloc_main[fi]);
        } else {
            // 无 flex 权重或主轴恰好用尽（free==0）：flex 子项分配 0
            // （free==0 路径与既有行为一致，像素级不变）。
            for (size_t fi : flex_idx) alloc_main[fi] = 0;
        }

        // ---- 主轴对齐（justify）：先算出总用宽，再决定起始游标偏移 ----
        // 总占宽 = 各子(main + margin_main) + gap
        int total_span = 0;
        for (size_t i = 0; i < n.children.size(); ++i) {
            total_span += alloc_main[i] + margin_main(effs[i], col);
        }
        if (child_count > 0) total_span += (child_count - 1) * L.gap;

        int main_start = main_pos(content, col);
        switch (L.justify) {
            case flex_align::center:
                main_start += (content_main - total_span) / 2;
                break;
            case flex_align::end:
                main_start += content_main - total_span;
                break;
            case flex_align::start:
            default:
                break;
        }

        // ---- 逐个摆放 ----
        int cursor = main_start;
        for (size_t i = 0; i < n.children.size(); ++i) {
            const auto& child = n.children[i];
            const auto& eff = effs[i];

            // 主轴起点：游标 + margin 前导
            const int child_main_pos = cursor + margin_main_lead(eff, col);
            const int child_main_sz  = alloc_main[i];

            // 次轴：stretch 填满；否则按自然尺寸 + align/align_self 定位
            // 有效的次轴对齐：子项显式 align_self 优先，否则父容器 align_items
            const flex_align eff_align = child.layout.desc.align_self_set
                                             ? child.layout.desc.align_self : L.align_items;
            // stretch 仅在「子项未显式声明次轴尺寸」时生效（符合 flex 语义：
            // 显式设置次轴尺寸的子项不被拉伸，尊重其声明尺寸）
            const bool cross_declared = col
                                            ? child.layout.desc.width_set
                                            : child.layout.desc.height_set;
            const bool stretch = (eff_align == flex_align::stretch) && !cross_declared;
            int cross_sz = 0, child_cross_pos = cross_pos(content, col);
            if (stretch) {
                cross_sz = (std::max)(0, content_cross - margin_cross(eff, col));
                child_cross_pos = cross_pos(content, col) + margin_cross_lead(eff, col);
            } else {
                const auto nat = natural_size(child, {content.width, content.height}, depth + 1);
                cross_sz = cross_size({0, 0, nat.width, nat.height}, col);
                const int avail_cross = content_cross - margin_cross(eff, col);
                switch (eff_align) {
                    case flex_align::center:
                        child_cross_pos = cross_pos(content, col) + margin_cross_lead(eff, col)
                                        + (avail_cross - cross_sz) / 2;
                        break;
                    case flex_align::end:
                        child_cross_pos = cross_pos(content, col) + content_cross
                                        - margin_cross_end(eff, col) - cross_sz;
                        break;
                    case flex_align::start:
                    default:
                        child_cross_pos = cross_pos(content, col) + margin_cross_lead(eff, col);
                        break;
                }
                if (cross_sz < 0) cross_sz = 0;
            }

            const rect child_bound = compose_rect(child_main_pos, child_main_sz,
                                                  child_cross_pos, cross_sz, col);
            // 递归布局该子项
            layout(child, child_bound, out, depth + 1);

            // 游标推进：子项主轴长 + margin + gap
            cursor += alloc_main[i] + margin_main(eff, col) + L.gap;
        }
    }

} // namespace declarative
} // namespace ui