// ============================================================================
// HTML 语义声明实现 —— WindowUI 声明式重构 S4 阶段
// ----------------------------------------------------------------------------
// 经 ui::widget::parse_html（统一控件文本解析，底层 parser::html 宽容解析器）
// 得到独立于后端的 widget_node 树，再转换为 ui::declarative::ui_node 声明树。
// 转换规则：
//   * 标签 → 节点类型：column/row→container+方向；button/label/container/panel/
//     text-input(textbox/input)→对应 node_type；T1 扩展：checkbox(check)/
//     slider/progress_bar(progress)/scroll_list(list)/popup/toolbar/status_bar/
//     context_menu(menu)/split_panel/color_picker/image_popup/text_display/
//     text_editor(editor)/i18n_label/i18n_button/sidebar/
//     markdown_renderer(markdown)/code_renderer(code)/console_output/tree_view/
//     property_grid/canvas → 对应 node_type（别名经 node_type_from_name
//     规范化）；其余保留 undefined+原名。
//     范围裁定：image/dropdown 工厂注册被注释（scene.h:76-77）不纳入；
//     dock_system/dock_layout/custom/scroll_view 无工厂注册，不纳入。
//   * 属性分类：
//       - id / text → 结构化字段；
//       - 布局属性（gap/padding/margin/flex/justify/align/align-self/stretch/
//         像素与百分比尺寸/min-max 约束）→ layout.desc 或 layout 便捷槽；
//       - 其余（x/y/bg/color/text_color/onclick…）→ node.attrs 原样保留，
//         其中 ${pal.xxx} 主题令牌与 @{state} 数据绑定由 compiler 求值。
//   * 内联文本与其 text 属性合并：无 text 属性时取内联文本。
// ============================================================================

#include "UI/declarative/html_semantic.h"

#include <optional>
#include <string>
#include <vector>

#include "UI/declarative/compiler.h"
#include "UI/declarative/async.h"
#include "UI/declarative/layout.h"
#include "UI/Widget/widget_tree.h"
#include "UI/Window/control/model.h"        // ui::control::model（unique_ptr 完整删除）
#include "message/print.hpp"                // LOG_WARN

namespace ui {
namespace declarative {
namespace semantic {

    namespace {

        using ui::widget::widget_node;
        using ui::widget::widget_node_ptr;

        // ====================================================================
        // 布局属性解析辅助（纯函数）
        // ====================================================================

        // 按空白切分为若干令牌
        std::vector<std::string> split_ws(const std::string& s) {
            std::vector<std::string> out;
            std::string cur;
            for (char ch : s) {
                if (ch == ' ' || ch == '\t' || ch == ',' || ch == '\n' || ch == '\r') {
                    if (!cur.empty()) { out.push_back(cur); cur.clear(); }
                } else {
                    cur.push_back(ch);
                }
            }
            if (!cur.empty()) out.push_back(cur);
            return out;
        }

        // 解析 int；失败返回 nullopt（整体必须为合法整数）
        std::optional<int> parse_int(const std::string& s) {
            if (s.empty()) return std::nullopt;
            try {
                std::size_t pos = 0;
                const int v = std::stoi(s, &pos);
                if (pos != s.size()) return std::nullopt;
                return v;
            } catch (...) { return std::nullopt; }
        }

        // 解析「四边 / 水平垂直 / 单值」的 inset（padding/margin）
        std::optional<layout_inset> parse_inset(const std::string& s) {
            auto parts = split_ws(s);
            if (parts.size() == 1) {
                if (auto v = parse_int(parts[0])) return layout_inset(*v);
            } else if (parts.size() == 2) {
                auto h = parse_int(parts[0]); auto v = parse_int(parts[1]);
                if (h && v) return layout_inset(*h, *v);
            } else if (parts.size() == 4) {
                auto l = parse_int(parts[0]); auto t = parse_int(parts[1]);
                auto r = parse_int(parts[2]); auto b = parse_int(parts[3]);
                if (l && t && r && b) return layout_inset(*l, *t, *r, *b);
            }
            return std::nullopt;
        }

        // 解析对齐枚举；识别失败返回 nullopt
        std::optional<flex_align> parse_align(const std::string& s) {
            if (s == "start")  return flex_align::start;
            if (s == "center") return flex_align::center;
            if (s == "end")    return flex_align::end;
            if (s == "stretch")return flex_align::stretch;
            return std::nullopt;
        }

        // 解析失败日志：带标签名与属性名（不再静默忽略非法布局值）
        void log_bad_value(const std::string& tag, const std::string& key,
                           const std::string& val) {
            LOG_WARN("html_semantic: 标签 '{}' 的属性 '{}'='{}' 解析失败，忽略该值",
                     tag, key, val);
        }

        // 把像素/百分比尺寸写入 desc：形如 "300" → 固定 px；"50%" → 百分比。
        // 负 px 尺寸拒绝并入 layout（保留现有正值/回退），解析失败同样记日志。
        void apply_size(layout_descriptor& d, const std::string& key,
                        bool& set_flag, bool& percent_flag, int& value,
                        const std::string& s, const std::string& tag) {
            if (s.size() >= 2 && s.back() == '%') {
                if (auto v = parse_int(s.substr(0, s.size() - 1))) {
                    set_flag = true; percent_flag = true;
                    value = std::min(100, std::max(0, *v));   // 钳制到 0~100
                } else {
                    log_bad_value(tag, key, s);
                }
            } else if (auto v = parse_int(s)) {
                if (*v < 0) {
                    // 负尺寸无意义：拒绝并入布局，保留正值/回退，日志提示
                    LOG_WARN("html_semantic: 标签 '{}' 的属性 '{}'='{}' 为负尺寸，"
                             "拒绝并入布局（保留现值）", tag, key, s);
                    return;
                }
                set_flag = true; percent_flag = false;
                value = *v;
            } else {
                log_bad_value(tag, key, s);
            }
        }

        // ====================================================================
        // widget_node → ui_node 转换
        // ====================================================================

        // 识别标签并把节点的基本类型/名称写入 ui_node
        void apply_tag(ui_node& n, const std::string& tag) {
            n.type_name = tag;
            if (tag == "column" || tag == "row") {
                // column/row 是语义化的 flex 容器：统一归为 container，
                // 方向信息由 layout.desc.direction 承载（由 apply_layout 设定）。
                n.type      = node_type::container;
                n.type_name = node_type_name(node_type::container);
            } else if (tag == "text-input") {
                // HTML 语法常见的连字符形式 text-input → text_input 类型
                n.type      = node_type::text_input;
                n.type_name = node_type_name(node_type::text_input);
            } else {
                n.type = node_type_from_name(tag);
                if (n.type != node_type::undefined) {
                    n.type_name = node_type_name(n.type);   // 规范名（textbox→text_input 等）
                }
                // undefined：保留原始 type_name，编译时按未知类型报错/返回 nullptr
            }
        }

        // 应用容器级方向属性（column/row）
        void apply_direction(ui_node& n, const std::string& tag,
                             layout_descriptor& d) {
            if (tag == "row") {
                d.is_flex_container = true;
                d.direction  = flex_direction::row;
            } else if (tag == "column") {
                d.is_flex_container = true;
                d.direction  = flex_direction::column;
            }
            (void)n;
        }

        // 分类处理属性：布局属性进 desc，解析失败记 LOG_WARN；其余进 attrs。
        // is_container_node：节点确为 column/row/container/panel（column/row 已
        // 归为 container），据此决定 gap/padding 是否可强制启用 flex 容器。
        void apply_attr(ui_node& n, const std::string& tag, const std::string& key,
                        const std::string& val, layout_descriptor& d,
                        bool is_container_node) {
            // ---- 布局属性 ----
            if (key == "gap") {
                if (auto v = parse_int(val)) {
                    d.gap = *v;
                    if (is_container_node) d.is_flex_container = true;  // 仅容器使能 flex
                } else { log_bad_value(tag, key, val); }
            } else if (key == "padding" || key == "pad") {
                if (auto v = parse_inset(val)) {
                    d.padding = *v;
                    if (is_container_node) d.is_flex_container = true;  // 仅容器使能 flex
                } else { log_bad_value(tag, key, val); }
            } else if (key == "padding-left") {
                if (auto v = parse_int(val)) d.padding.left = *v;
                else log_bad_value(tag, key, val);
            } else if (key == "padding-top") {
                if (auto v = parse_int(val)) d.padding.top = *v;
                else log_bad_value(tag, key, val);
            } else if (key == "padding-right") {
                if (auto v = parse_int(val)) d.padding.right = *v;
                else log_bad_value(tag, key, val);
            } else if (key == "padding-bottom") {
                if (auto v = parse_int(val)) d.padding.bottom = *v;
                else log_bad_value(tag, key, val);
            } else if (key == "margin") {
                if (auto v = parse_inset(val)) d.margin = *v;
                else log_bad_value(tag, key, val);
            } else if (key == "flex") {
                if (auto v = parse_int(val)) d.flex = *v;
                else log_bad_value(tag, key, val);
            } else if (key == "justify") {
                if (auto v = parse_align(val)) d.justify = *v;
                else log_bad_value(tag, key, val);
            } else if (key == "align-self") {
                if (auto v = parse_align(val)) { d.align_self = *v; d.align_self_set = true; }
                else log_bad_value(tag, key, val);
            } else if (key == "align") {
                // 容器用 align 表达子级次轴对齐；叶子用 align 表达自身次轴对齐
                if (auto v = parse_align(val)) {
                    if (is_container_node) d.align_items = *v;
                    else { d.align_self = *v; d.align_self_set = true; }
                } else { log_bad_value(tag, key, val); }
            } else if (key == "stretch") {
                n.layout.stretch = (val == "true" || val == "1" || val == "yes");
            } else if (key == "w" || key == "width") {
                if (!d.width_set) apply_size(d, key, d.width_set, d.width_percent, d.width, val, tag);
            } else if (key == "h" || key == "height") {
                if (!d.height_set) apply_size(d, key, d.height_set, d.height_percent, d.height, val, tag);
            } else if (key == "min-w" || key == "min-width") {
                if (auto v = parse_int(val)) { d.min_w_set = true; d.min_w = *v; }
                else log_bad_value(tag, key, val);
            } else if (key == "min-h" || key == "min-height") {
                if (auto v = parse_int(val)) { d.min_h_set = true; d.min_h = *v; }
                else log_bad_value(tag, key, val);
            } else if (key == "max-w" || key == "max-width") {
                if (auto v = parse_int(val)) { d.max_w_set = true; d.max_w = *v; }
                else log_bad_value(tag, key, val);
            } else if (key == "max-h" || key == "max-height") {
                if (auto v = parse_int(val)) { d.max_h_set = true; d.max_h = *v; }
                else log_bad_value(tag, key, val);
            } else {
                // ---- 普通属性：原样保留（含 x/y/bg/color/text_color/onclick/…）
                n.attrs[key] = val;
            }
        }

        // 递归：widget_node → ui_node
        ui_node convert_node(const widget_node& w) {
            ui_node n;
            apply_tag(n, w.tag);

            // 方向容器：先建立 flex 容器骨架
            layout_descriptor d;
            apply_direction(n, w.tag, d);
            const bool is_container = (n.type == node_type::container ||
                                       n.type == node_type::panel);

            // inline 文本：无 text 属性时作为文本内容兜底
            std::string inline_text;
            if (!w.text.empty()) inline_text = w.text;

            for (const auto& [k, v] : w.attrs) {
                if (k == "id") {
                    n.id = v;
                } else if (k == "text") {
                    // JS 绑定值属性（text="js:expr"）需交由 js_binding 接线，
                    // 故保留在 attrs 中而不进入结构化 text 字段。
                    if (v.rfind("js:", 0) == 0) n.attrs[k] = v;
                    else n.text = v;
                } else if (k == "name") {
                    // name 等价 id：未显式 id 时使用
                    n.attrs[k] = v;                  // 保留给 compiler（set_name）
                } else {
                    apply_attr(n, w.tag, k, v, d, is_container);
                }
            }
            if (n.text.empty()) n.text = inline_text;

            if (d.has_layout()) n.layout.desc = d;

            // 子节点递归
            for (const auto& child : w.children) {
                if (!child || child->tag.empty()) continue;
                n.children.push_back(convert_node(*child));
            }
            return n;
        }

        // 从解析结果中取首个「有效元素」根节点；<window> 包装时取其首个子元素。
        ui_node convert_tree(const ui::widget::widget_tree& tree, bool* ok) {
            *ok = false;
            auto get_first_element = [](const widget_node_ptr& node) -> widget_node_ptr {
                if (!node) return nullptr;
                if (!node->tag.empty()) return node;
                for (const auto& c : node->children)
                    if (c && !c->tag.empty()) return c;
                return nullptr;
            };

            widget_node_ptr root = (tree.roots.empty()) ? nullptr : tree.roots.front();
            root = get_first_element(root);
            if (!root) return ui_node{};

            // <window> 包装：语义 root 是其首个子元素
            if (root->tag == "window") {
                widget_node_ptr inner = nullptr;
                for (const auto& c : root->children) {
                    if (c && !c->tag.empty()) { inner = c; break; }
                }
                if (!inner) return ui_node{};
                auto out = convert_node(*inner);
                *ok = (out.type != node_type::undefined);
                return out;
            }
            auto out = convert_node(*root);
            *ok = (out.type != node_type::undefined);
            return out;
        }

    } // namespace

    // ========================================================================
    // 对外接口
    // ========================================================================

    ui_node load(std::string_view html, std::string* error) {
        // 复用统一控件文本解析（底层 parser::html 宽容解析器）
        auto parse_result = ui::widget::parse_html(html);
        if (!parse_result.ok()) {
            if (error) *error = parse_result.message().empty()
                                ? "HTML 解析失败" : parse_result.message();
            return ui_node{};      // type==undefined 空节点
        }
        const auto& tree = parse_result.value();
        if (tree.roots.empty()) {
            if (error) *error = "HTML 缺少根元素";
            return ui_node{};
        }
        bool ok = false;
        ui_node node = convert_tree(tree, &ok);
        if (!ok && error && !node.type_name.empty()) {
            *error = "未识别的根标签: '" + node.type_name + "'";
        }
        return node;
    }

    std::unique_ptr<control::model> build(std::string_view html, const state_env& env) {
        std::string err;
        ui_node node = load(html, &err);
        if (node.type == node_type::undefined) return nullptr;
        return compile(node, env);
    }

    control::model* mount(scene& sc, std::string_view html, const state_env& env) {
        std::string err;
        ui_node node = load(html, &err);
        if (node.type == node_type::undefined) return nullptr;
        return materialize(sc, node, env);
    }

    bool mount_async(const ui::window_id& wid, std::string_view html,
                     std::function<void(ui::control::model*)> on_mounted,
                     const ui::rect* viewport) {
        std::string err;
        ui_node node = load(html, &err);   // HTML→IR 为轻量解析，同步完成
        if (node.type == node_type::undefined) return false;
        // 编译+布局（纯函数、耗时）交由后台核，编译完成后回投 UI 线程交付
        return async::mount_view(wid, std::move(node), std::move(on_mounted), viewport);
    }

} // namespace semantic
} // namespace declarative
} // namespace ui