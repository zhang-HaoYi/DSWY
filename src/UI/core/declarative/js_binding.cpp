// ============================================================================
// JS 声明式绑定实现 —— WindowUI 声明式重构 S4 阶段
// ----------------------------------------------------------------------------
// 见 js_binding.h 顶部说明。implementation 要点：
//   * collect：对 ui_node 树做深度遍历，识别形如 "js:..." 的属性值；
//   * evaluate：用『全局变量桥』——先清空 __declarative_binding_value 全局残值，
//     再 evaluate_script 把表达式结果写入该全局，随后 get_global_string 读回字符串；
//   * bind：递归查找控件并接线（事件 → on_click 回调；值 → 求值写回）；
//   * bind_shared：按 shared_ptr 持有 js_context，回调保活，防悬垂。
// ============================================================================

#include "UI/declarative/js_binding.h"

#include <cstdint>
#include <string>

#include "UI/Window/scene.h"                     // scene / control::model
#include "UI/Window/control/model.h"
#include "UI/Window/control/base.h"
#include "UI/Window/control/model/button.h"
#include "UI/Window/control/model/container.h"
#include "UI/Window/control/model/panel.h"
#include "message/print.hpp"                     // LOG_WARN

namespace ui {
namespace declarative {
namespace js_binding {

    namespace {

        // 递归收集绑定：遍历节点属性表，识别 "js:" 前缀绑定
        void collect(const ui_node& n, std::vector<js_spec>& out) {
            for (const auto& [key, value] : n.attrs) {
                if (is_js_binding(value)) {
                    js_spec s;
                    s.node_id    = n.id;
                    s.property   = key;
                    s.expression = expression_of(value);
                    out.push_back(std::move(s));
                }
            }
            for (const auto& c : n.children) collect(c, out);
        }

        // 便捷：解析 int（失败回退 fallback）
        int to_int(const std::string& s, int fallback) {
            if (s.empty()) return fallback;
            try {
                std::size_t pos = 0;
                const int v = std::stoi(s, &pos);
                return (pos == s.size()) ? v : fallback;
            } catch (...) { return fallback; }
        }

        // 解析 "#RRGGBB" / "#RRGGBBAA" 颜色；失败返回透明色
        ui::color parse_hex_color(const std::string& s) {
            if ((s.size() != 7 && s.size() != 9) || s.front() != '#')
                return ui::color::transparent();
            auto nibble = [](char c) -> int {
                if (c >= '0' && c <= '9') return c - '0';
                if (c >= 'a' && c <= 'f') return c - 'a' + 10;
                if (c >= 'A' && c <= 'F') return c - 'A' + 10;
                return -1;
            };
            auto byte = [&](std::size_t i) -> std::optional<uint8_t> {
                const int hi = nibble(s[i]), lo = nibble(s[i + 1]);
                if (hi < 0 || lo < 0) return std::nullopt;
                return static_cast<uint8_t>((hi << 4) | lo);
            };
            const auto r = byte(1), g = byte(3), b = byte(5);
            if (!r || !g || !b) return ui::color::transparent();
            const auto a = (s.size() == 9) ? byte(7) : std::optional<uint8_t>(255);
            if (!a) return ui::color::transparent();
            return ui::color{ *r, *g, *b, *a };
        }

        // 值属性绑定：按目标属性把求值结果 v 写回控件。求值失败/结果为空时
        // 保留控件现值（回退 get_* 现值），避免抹掉 compiler 已写入的内容。
        void apply_value(control::control_base* ctrl,
                         const std::string& property, const std::string& v) {
            if (v.empty()) {
                LOG_WARN("js_binding: 值属性 '{}' 求值为空/失败，保留控件现值（避免抹掉已编译内容）",
                         property);
                return;
            }
            if (property == "text") {
                ctrl->set_text(v);
            } else if (property == "x") {
                ctrl->set_position(to_int(v, ctrl->get_x()), ctrl->get_y());
            } else if (property == "y") {
                ctrl->set_position(ctrl->get_x(), to_int(v, ctrl->get_y()));
            } else if (property == "w" || property == "width") {
                ctrl->set_size(to_int(v, ctrl->get_width()), ctrl->get_height());
            } else if (property == "h" || property == "height") {
                ctrl->set_size(ctrl->get_width(), to_int(v, ctrl->get_height()));
            } else if (property == "bg" || property == "background" ||
                       property == "background_color") {
                ctrl->set_background_color(parse_hex_color(v));
            } else if (property == "color" || property == "text_color" ||
                       property == "fg") {
                ctrl->set_text_color(parse_hex_color(v));
            } else {
                LOG_WARN("js_binding: 不支持的值属性绑定 '{}'（已忽略）", property);
            }
        }

        // 事件绑定：button 安装 on_click 回调并派发到 JS。
        // JsHolder 可为 `js_context*`（引用版，调用方需保证存活期不短于控件）
        // 或 `std::shared_ptr<js_context>`（共享版，回调自动保活防悬垂）；两者
        // 均支持 operator->，故同一份 lambda 体即可统一两种持有方式。
        template <typename JsHolder>
        void apply_event_impl(JsHolder&& holder, control::control_base* ctrl,
                              const std::string& expression) {
            if (auto* btn = dynamic_cast<control::button*>(ctrl)) {
                std::string expr = expression;
                // 匿名 lambda 以 holder 捕获（指针 / shared_ptr 均经 operator-> 调用）
                btn->on_click([js = std::forward<JsHolder>(holder),
                               expr = std::move(expr)]() mutable {
                    js->evaluate_script(expr);
                });
            } else {
                LOG_WARN("js_binding: 事件绑定目标非 button（type={}），跳过 onclick",
                         static_cast<int>(ctrl->get_type()));
            }
        }

    } // namespace

    // ========================================================================
    // 对外接口
    // ========================================================================

    bool is_js_binding(const std::string& value) {
        return value.rfind("js:", 0) == 0;
    }

    std::string expression_of(const std::string& value) {
        return is_js_binding(value) ? value.substr(3) : value;
    }

    std::vector<js_spec> extract(const ui_node& root) {
        std::vector<js_spec> out;
        collect(root, out);
        return out;
    }

    std::string evaluate(parser::html::js_context& js, const std::string& expression) {
        if (expression.empty()) return {};
        // 先清空全局桥残值：避免上一次求值留下的非字符串残值在本次求值失败时
        // 被误读（值绑定表达式须返回字符串，此清空保证失败路径干净地获得空串）。
        js.evaluate_script("__declarative_binding_value = undefined;");
        // 把表达式结果写入全局变量（保留表达式返回值的能力），再读回字符串。
        const std::string code = "__declarative_binding_value = (" + expression + ");";
        if (!js.evaluate_script(code)) return {};
        auto v = js.get_global_string("__declarative_binding_value");
        return v.value_or(std::string{});
    }

    control::control_base* find_control(scene& sc, const std::string& name) {
        // 递归：先查容器子级，再查同级；容器子级为深度优先
        auto find_in = [](const auto& self, control::control_base* ctrl,
                          const std::string& nm) -> control::control_base* {
            if (!ctrl) return nullptr;
            if (ctrl->get_name() == nm) return ctrl;
            if (auto* c = dynamic_cast<control::container*>(ctrl)) {
                for (auto* child : c->children())
                    if (auto* f = self(self, child, nm)) return f;
            }
            if (auto* p = dynamic_cast<control::panel*>(ctrl)) {
                for (auto* child : p->children())
                    if (auto* f = self(self, child, nm)) return f;
            }
            return nullptr;
        };
        for (auto& model : sc.get_controls()) {
            if (!model) continue;
            if (auto* f = find_in(find_in, model->get_control(), name)) return f;
        }
        return nullptr;
    }

    // ========================================================================
    // 内部共享接线：bind / bind_shared 共用。
    //   js_ref  值属性绑定的同步求值上下文（本次调用内有效）；
    //   holder  事件回调对 js 的持有方式：`js_context*`（引用版，原始指针不保活）
    //           或 `std::shared_ptr<js_context>`（共享版，自动保活防悬垂）。
    // ========================================================================
    namespace {
        template <typename JsHolder>
        void bind_impl(scene& sc, parser::html::js_context& js_ref,
                       JsHolder&& holder, const ui_node& root) {
            auto specs = extract(root);
            for (const auto& s : specs) {
                auto* ctrl = find_control(sc, s.node_id);
                if (!ctrl) {
                    LOG_WARN("js_binding: 未找到控件 '{}'，绑定 '{}' 已跳过",
                             s.node_id, s.property);
                    continue;
                }
                const bool is_event = (s.property == "onclick" || s.property == "on_click");
                if (is_event) {
                    apply_event_impl(std::forward<JsHolder>(holder), ctrl, s.expression);
                } else {
                    // 值属性绑定：凭表达式求值并立即写回（求值失败/空则保留现值）
                    apply_value(ctrl, s.property, evaluate(js_ref, s.expression));
                }
            }
        }
    } // namespace

    void bind(scene& sc, parser::html::js_context& js, const ui_node& root) {
        // 引用版：以原始指针捕获 js，不保活（头注释契约要求 js 存活期不短于控件）
        bind_impl(sc, js, &js, root);
    }

    void bind_shared(scene& sc, std::shared_ptr<parser::html::js_context> js,
                     const ui_node& root) {
        if (!js) return;   // 空上下文：不行使任何接线
        // 共享版：以 shared_ptr 持有 js，回调自动保活、无悬垂风险
        bind_impl(sc, *js, std::move(js), root);
    }

} // namespace js_binding
} // namespace declarative
} // namespace ui