// ============================================================================
// 声明式编译器实现 —— WindowUI 声明式重构 S1 阶段（声明式地基）
// ----------------------------------------------------------------------------
// 见 compiler.h 顶部说明。这里把 ui_node 声明树编译为现有控件树：
//   1. 类型映射：node_type → ui::control_type，经 factory_registry 创建控件。
//   2. 属性求值：先经 evaluate_value 处理 @{state} 绑定回填；
//     颜色属性再经 theme_tokens::resolve 解析 ${pal.xxx} 令牌。
//   3. 几何/文本/名称映射到 control_base 的对应 setter。
//   4. 递归编译子节点，向父容器（container/panel）add_child + adopt_child_model
//      建立父子关系并托管子 model 所有权。
// ============================================================================

#include "UI/declarative/compiler.h"

#include <cstdint>
#include <optional>
#include <set>
#include <string>

#include "UI/declarative/ui_node.h"
#include "UI/declarative/data_binding.h"
#include "UI/declarative/layout_solver.h"
#include "UI/declarative/theme_tokens.h"
#include "UI/Window/scene.h"               // register_builtin_controls / model / scene / container / panel
#include "UI/Window/theme.h"
#include "message/print.hpp"               // LOG_WARN 等

namespace ui {
namespace declarative {

    namespace {

        // 便捷：尝试把字符串解析为 int，失败/非法时回退到 defaultValue
        int to_int(const std::string& s, int fallback) {
            if (s.empty()) return fallback;
            try {
                // 记录偏移以跳过合法前缀（stoi 遇非数字会抛异常，走 fallback）
                std::size_t pos = 0;
                const int v = std::stoi(s, &pos);
                return (pos == s.size()) ? v : fallback;   // 必须整体为整数
            } catch (...) {
                return fallback;
            }
        }

        // 兜底：解析字面颜色值（#RRGGBB / #RRGGBBAA），非十六进制返回 nullopt。
        // 避免未命中主题令牌的 hex 颜色在绑定回填后被静默丢弃。
        std::optional<color> parse_hex_color(const std::string& s) {
            if ((s.size() != 7 && s.size() != 9) || s.front() != '#') return std::nullopt;
            // 单十六进制字符 → 数值（0~15）；非法返回 -1
            auto nibble = [](char c) -> int {
                if (c >= '0' && c <= '9') return c - '0';
                if (c >= 'a' && c <= 'f') return c - 'a' + 10;
                if (c >= 'A' && c <= 'F') return c - 'A' + 10;
                return -1;
            };
            const auto byte = [&](std::size_t i) -> std::optional<uint8_t> {
                const int hi = nibble(s[i]), lo = nibble(s[i + 1]);
                if (hi < 0 || lo < 0) return std::nullopt;
                return static_cast<uint8_t>((hi << 4) | lo);
            };
            const auto r = byte(1), g = byte(3), b = byte(5);
            if (!r || !g || !b) return std::nullopt;
            if (s.size() == 7) return color{ *r, *g, *b };
            const auto a = byte(7);
            if (!a) return std::nullopt;
            return color{ *r, *g, *b, *a };
        }

        // 解析颜色属性（绑定求值后的结果 v 已在此处传入）。
        // 优先级：
        //   1. ${pal.xxx} 主题令牌表达式 → S0 theme_tokens 解析；
        //   2. 裸令牌名（如 "primary"）→ 同样经 theme_tokens 解析；
        //   3. 其余字面量（如 #RRGGBB）→ 兜底 hex 解析，避免静默丢色。
        // 命中示例：${pal.primary}/primary → palette.primary；#ff0000 → 红色。
        color resolve_property_color(const std::string& value) {
            std::string token = value;
            // 去除 "${pal." 前缀与 "}" 后缀：${pal.primary} → primary
            if (value.rfind("${pal.", 0) == 0 && value.size() > 7 && value.back() == '}') {
                token = value.substr(6, value.size() - 7);
            }
            // 仅当确实是令牌（表达式或裸令牌名）时才走 theme_tokens，避免对
            // hex 等字面量产生误导性的『令牌未命中』告警。
            if (token_from_name(token).has_value()) {
                const auto res = resolve(token);
                if (res.hit) return res.value;
                return color::transparent();   // 令牌存在但当前 palette 未命中 → 透明
            }
            // 非令牌：追加字面颜色兜底
            if (auto c = parse_hex_color(value)) return *c;
            return color::transparent();
        }

        // 解析节点类型到现有 control_type
        // T1：与 node_type 扩展同步——scroll_list 的静态类型为 list_view、
        //     popup 的静态类型为 popup_menu（控件类自带特例映射）。
        control_type resolve_control_type(node_type t) {
            switch (t) {
                case node_type::label:            return control::label::get_static_type();
                case node_type::button:           return control::button::get_static_type();
                case node_type::container:        return control::container::get_static_type();
                case node_type::panel:            return control::panel::get_static_type();
                case node_type::text_input:       return control::text_input::get_static_type();
                case node_type::checkbox:         return control::checkbox::get_static_type();
                case node_type::slider:           return control::slider::get_static_type();
                case node_type::progress_bar:     return control::progress_bar::get_static_type();
                case node_type::scroll_list:      return control::scroll_list::get_static_type();
                case node_type::popup:            return control::popup::get_static_type();
                case node_type::toolbar:          return control::toolbar::get_static_type();
                case node_type::status_bar:       return control::status_bar::get_static_type();
                case node_type::context_menu:     return control::context_menu::get_static_type();
                case node_type::split_panel:      return control::split_panel::get_static_type();
                case node_type::color_picker:     return control::color_picker::get_static_type();
                case node_type::image_popup:      return control::image_popup::get_static_type();
                case node_type::text_display:     return control::text_display::get_static_type();
                case node_type::text_editor:      return control::text_editor::get_static_type();
                case node_type::i18n_label:       return control::i18n_label::get_static_type();
                case node_type::i18n_button:      return control::i18n_button::get_static_type();
                case node_type::sidebar:          return control::sidebar::get_static_type();
                case node_type::markdown_renderer:return control::markdown_renderer::get_static_type();
                case node_type::code_renderer:    return control::code_renderer::get_static_type();
                case node_type::console_output:   return control::console_output::get_static_type();
                case node_type::tree_view:        return control::tree_view::get_static_type();
                case node_type::property_grid:    return control::property_grid::get_static_type();
                case node_type::tooltip:          return control::Tooltip::get_static_type();
                case node_type::canvas:           return control::canvas::get_static_type();
                default:                          return control_type::none;
            }
        }

        // 把节点属性映射到控件（先求值 @{state} 绑定）。
        // 说明：控件的【名称】一律经 model 层 set_name 写入——model 的 set_name
        //       会同步 name_ 与底层 control_base，从而保证 scene.get_control(name)
        //       （其按 model->get_name() 匹配）能查到声明式控件。
        void apply_properties(control::model* m, const ui_node& n, const state_env& env) {
            if (!m) return;
            auto* ctrl = m->get_control();
            if (!ctrl) return;

            // 结构化字段：id → set_name，text → set_text（同样支持绑定求值）
            if (!n.id.empty()) m->set_name(n.id);
            if (!n.text.empty()) ctrl->set_text(evaluate_value(n.text, env));

            int px = ctrl->get_x(), py = ctrl->get_y();
            int pw = ctrl->get_width(), ph = ctrl->get_height();

            static const std::set<std::string> k_bg = {
                "bg", "background", "background_color"
            };
            static const std::set<std::string> k_fg = {
                "color", "text_color", "fg"
            };

            for (const auto& [key, raw] : n.attrs) {
                const std::string v = evaluate_value(raw, env);   // @{state} 求值回填

                if (key == "x")      px = to_int(v, px);
                else if (key == "y") py = to_int(v, py);
                else if (key == "w" || key == "width")   pw = to_int(v, pw);
                else if (key == "h" || key == "height")  ph = to_int(v, ph);
                else if (key == "text") ctrl->set_text(v);
                else if (key == "id" || key == "name")   m->set_name(v);
                else if (k_bg.count(key)) ctrl->set_background_color(resolve_property_color(v));
                else if (k_fg.count(key)) ctrl->set_text_color(resolve_property_color(v));
                // 其他属性忽略（预留给 S2/S3/S4，如 layout/flex/事件回调等）
            }

            // T6: 双侧对称的省略号与悬浮气泡属性（与 Terminal HTML 同名同义）
            const auto parsed = ui::widget::parse_text_policy_attributes(n.attrs);
            ctrl->set_text_policy(parsed.policy);
            if (parsed.tooltip_text) ctrl->set_tooltip_text(*parsed.tooltip_text);

            ctrl->set_position(px, py);
            ctrl->set_size(pw, ph);
        }

        // T1：按控件实际 setter 应用类型化属性（常用子集）。
        // 与 apply_properties 的通用映射（text/bg/color/x/y/w/h）正交：
        //   * 通用映射先跑（text/几何/颜色），本函数只补各控件特有属性；
        //   * 未覆盖的属性继续走通用 attr 兜底（保留在 attrs 中，不报错）；
        //   * 数值解析失败沿用 to_int 的 fallback（保持现值）。
        void apply_typed_properties(control::model* m, node_type t,
                                    const ui_node& n, const state_env& env) {
            if (!m) return;

            // --- checkbox：checked ---
            if (t == node_type::checkbox) {
                if (auto* c = m->get<control::checkbox>()) {
                    if (auto it = n.attrs.find("checked"); it != n.attrs.end()) {
                        const std::string v = evaluate_value(it->second, env);
                        c->set_checked(v == "true" || v == "1" || v == "yes");
                    }
                }
                return;
            }

            // --- slider / progress_bar：value + min/max（set_range）---
            if (t == node_type::slider || t == node_type::progress_bar) {
                // slider 派生自带样式的 control_base；progress_bar 独立类。
                // 两者接口同名（set_range/set_value）但无公共基类成员，分别取。
                if (t == node_type::slider) {
                    if (auto* s = m->get<control::slider>()) {
                        if (auto it = n.attrs.find("min"); it != n.attrs.end() ||
                            (it = n.attrs.find("max")) != n.attrs.end()) {
                            (void)it;   // min/max 任一存在即重建 range
                            const int mn = to_int(evaluate_value(n.attrs.count("min") ? n.attrs.at("min") : "", env),
                                                  s->get_min());
                            const int mx = to_int(evaluate_value(n.attrs.count("max") ? n.attrs.at("max") : "", env),
                                                  s->get_max());
                            if (mx >= mn) s->set_range(mn, mx);
                        }
                        if (auto it = n.attrs.find("value"); it != n.attrs.end())
                            s->set_value(to_int(evaluate_value(it->second, env), s->value()));
                    }
                } else {
                    if (auto* p = m->get<control::progress_bar>()) {
                        if (n.attrs.count("min") || n.attrs.count("max")) {
                            const int mn = to_int(evaluate_value(n.attrs.count("min") ? n.attrs.at("min") : "", env),
                                                  p->get_min());
                            const int mx = to_int(evaluate_value(n.attrs.count("max") ? n.attrs.at("max") : "", env),
                                                  p->get_max());
                            if (mx >= mn) p->set_range(mn, mx);
                        }
                        if (auto it = n.attrs.find("value"); it != n.attrs.end())
                            p->set_value(to_int(evaluate_value(it->second, env), p->value()));
                    }
                }
                return;
            }

            // --- dropdown 已排除（工厂未注册）；scroll_list：items（逗号分隔）---
            if (t == node_type::scroll_list) {
                if (auto* l = m->get<control::scroll_list>()) {
                    if (auto it = n.attrs.find("items"); it != n.attrs.end()) {
                        const std::string v = evaluate_value(it->second, env);
                        std::string cur;
                        for (char ch : v) {
                            if (ch == ',') { if (!cur.empty()) l->add_item({cur}); cur.clear(); }
                            else cur.push_back(ch);
                        }
                        if (!cur.empty()) l->add_item({cur});
                    }
                }
                return;
            }

            // --- toolbar：items（逗号分隔 → toolbar_item.text）---
            if (t == node_type::toolbar) {
                if (auto* tb = m->get<control::toolbar>()) {
                    if (auto it = n.attrs.find("items"); it != n.attrs.end()) {
                        const std::string v = evaluate_value(it->second, env);
                        std::string cur;
                        for (char ch : v) {
                            if (ch == ',') { if (!cur.empty()) tb->add_item({cur}); cur.clear(); }
                            else cur.push_back(ch);
                        }
                        if (!cur.empty()) tb->add_item({cur});
                    }
                }
                return;
            }

            // --- popup：text 已由通用映射 set_text → set_title，无额外特有属性 ---
            // --- status_bar：sections（逗号分隔 → add_section）---
            if (t == node_type::status_bar) {
                if (auto* sb = m->get<control::status_bar>()) {
                    if (auto it = n.attrs.find("sections"); it != n.attrs.end()) {
                        const std::string v = evaluate_value(it->second, env);
                        std::string cur;
                        for (char ch : v) {
                            if (ch == ',') { if (!cur.empty()) sb->add_section({cur}); cur.clear(); }
                            else cur.push_back(ch);
                        }
                        if (!cur.empty()) sb->add_section({cur});
                    }
                }
                return;
            }

            // --- context_menu：items（逗号分隔 → add_item(text, nullptr)）---
            if (t == node_type::context_menu) {
                if (auto* cm = m->get<control::context_menu>()) {
                    if (auto it = n.attrs.find("items"); it != n.attrs.end()) {
                        const std::string v = evaluate_value(it->second, env);
                        std::string cur;
                        for (char ch : v) {
                            if (ch == ',') { if (!cur.empty()) cm->add_item(cur, nullptr); cur.clear(); }
                            else cur.push_back(ch);
                        }
                        if (!cur.empty()) cm->add_item(cur, nullptr);
                    }
                }
                return;
            }

            // --- text_display / text_editor：text 由通用 set_text 覆盖 ---
            //     text_editor 无 readonly setter（见其头文件），不映射。

            // --- i18n_label / i18n_button：text → source_text（经 i18n 翻译）---
            if (t == node_type::i18n_label || t == node_type::i18n_button) {
                // set_text 走基类（绕过翻译）；声明式语义下 text 即源文本。
                if (!n.text.empty()) {
                    if (auto* il = m->get<control::i18n_label>())
                        il->set_source_text(evaluate_value(n.text, env));
                    else if (auto* ib = m->get<control::i18n_button>())
                        ib->set_source_text(evaluate_value(n.text, env));
                }
                return;
            }

            // --- markdown_renderer：markdown（或 text 兜底）---
            if (t == node_type::markdown_renderer) {
                if (auto* md = m->get<control::markdown_renderer>()) {
                    if (auto it = n.attrs.find("markdown"); it != n.attrs.end())
                        md->set_markdown(evaluate_value(it->second, env));
                    else if (!n.text.empty())
                        md->set_markdown(evaluate_value(n.text, env));
                }
                return;
            }

            // --- code_renderer：code + 可选 language ---
            if (t == node_type::code_renderer) {
                if (auto* cr = m->get<control::code_renderer>()) {
                    std::string code, lang;
                    if (auto it = n.attrs.find("code"); it != n.attrs.end())
                        code = evaluate_value(it->second, env);
                    if (!code.empty() || !n.text.empty()) {
                        if (auto it = n.attrs.find("language"); it != n.attrs.end())
                            lang = evaluate_value(it->second, env);
                        cr->set_code(code.empty() ? evaluate_value(n.text, env) : code, lang);
                    }
                }
                return;
            }

            // --- console_output：text 追加语义已由通用路径达成——控件重写了
            //     set_text(非空即 append)，apply_properties 的结构化 text 与
            //     text 属性都会经它追加；此处不再重复 append（避免双写）。---

            // --- image_popup：title（text 已由通用映射 set_text 走 control_base
            //     默认空实现，这里补 title）---
            if (t == node_type::image_popup) {
                if (auto* ip = m->get<control::image_popup>()) {
                    const std::string src = !n.text.empty() ? n.text
                                          : (n.attrs.count("title") ? n.attrs.at("title") : "");
                    if (!src.empty()) ip->set_title(evaluate_value(src, env));
                }
                return;
            }

            // 其余类型（container/panel/label/button/text_input/split_panel/
            // color_picker/sidebar/tree_view/property_grid/canvas/popup 等）：
            // 仅通用映射 + id/text，未尽属性走通用 attr 兜底（不报错）。
        }

        // 把布局求解放到控件上：若节点声明了布局，用求解结果 set_bounds 写回。
        // 收到 nullopt（未求解/未声明布局）时保持 compile 路径的绝对坐标不变。
        void apply_layout_to_control(control::control_base* ctrl,
                                     const ui_node& n,
                                     const box_solver::bounds_map* solved) {
            if (!ctrl) return;
            // 仅当节点有布局声明且求解器给出了该节点的 bounds 时写回
            if (!n.layout.has_declared()) return;
            if (!solved) return;
            const auto it = solved->find(&n);
            if (it == solved->end()) return;
            ctrl->set_bounds(it->second);
        }

        // 向父控件挂载一个已编译的子 model，
        // 同时托管子 model 所有权（container/panel 的 child_models_）。
        void attach_child(control::control_base* parent, std::unique_ptr<control::model> child) {
            if (!parent || !child) return;
            // 优先按容器类型挂载。目前真正提供 add_child + adopt_child_model（即可承载
            // 任意子级并托管其 model 所有权）的容器仅 container / panel。
            // 已知限制（容器能力的完整抽象留待 S2）：
            //   * split_panel / scroll_list / sidebar 虽在 factory_registry 注册，但尚无
            //     通用子级承载接口，本阶段暂不纳入容器判定；
            //   * T1 已把 node_type 扩展到全部注册控件（见 ui_node.h），但可承载
            //     子级的容器判定仍仅 container / panel，复杂容器控件的子级挂载
            //     走非容器路径（日志明示 + 子树丢弃）。
            if (auto* c = dynamic_cast<control::container*>(parent)) {
                auto* ctrl = child->get_control();       // 先取子控件指针
                c->adopt_child_model(std::move(child));  // 再托管子 model 所有权
                c->add_child(ctrl);                      // 最后登记到 children_，避免悬垂窗口
                return;
            }
            if (auto* p = dynamic_cast<control::panel*>(parent)) {
                auto* ctrl = child->get_control();
                p->adopt_child_model(std::move(child));
                p->add_child(ctrl);
                return;
            }
            // 父节点不是容器（如 label/button 等）：其上声明的子节点无法挂载，
            // 未转移所有权的子 model 将随本函数调用方（compile_impl 的局部变量）
            // 在编译返回后一并释放，即该子树在此被丢弃——以日志明示，避免静默丢弃。
            LOG_WARN("声明式父节点非容器，其子节点无法挂载（父 type={}），子模型将被释放",
                     static_cast<int>(parent->get_type()));
        }

        // 递归编译：根节点创建 model 并挂载其所有子节点
        std::unique_ptr<control::model> compile_impl(const ui_node& n, const state_env& env,
                                                     const box_solver::bounds_map* solved,
                                                     node_control_list* snapshot) {
            const control_type ctype = resolve_control_type(n.type);
            if (ctype == control_type::none) {
                LOG_WARN("声明式编译失败: 未识别的节点类型 '{}'", n.type_name.empty() ? node_type_name(n.type) : n.type_name);
                return nullptr;
            }

            auto m = std::make_unique<control::model>();
            m->load(ctype);
            auto* ctrl = m->get_control();
            if (!ctrl) {
                LOG_WARN("声明式编译失败: 控件类型无法通过 factory_registry 创建 (type={})",
                         static_cast<int>(ctype));
                return nullptr;
            }

            // T1：记录 node → 控件 快照（指针指向传入的同一棵 ui_node 树），
            // 供 view::relayout 依据节点指针重新求解布局并回填控件 bounds。
            if (snapshot) snapshot->emplace_back(&n, ctrl);

            apply_properties(m.get(), n, env);
            apply_typed_properties(m.get(), n.type, n, env);   // T1：类型化属性子集
            // S2：若有布局求解结果，用其覆盖硬编码坐标（仅当节点声明了布局）
            apply_layout_to_control(ctrl, n, solved);

            // 递归编译子节点并挂载
            for (const auto& child : n.children) {
                auto child_m = compile_impl(child, env, solved, snapshot);
                if (child_m) {
                    attach_child(ctrl, std::move(child_m));
                }
            }
            return m;
        }

        // 依据节点声明的尺寸/属性推断根节点可用的 viewport 矩形。
        // 逻辑：优先用节点显式声明的固定尺寸（desc.width/height 或 attrs["w"]/["h"]），
        // 否则以 0,0 为左上角、尺寸取缺省值（未声明时按 0）。
        // 注：对「无显式尺寸的 flex 根」，0 视口由求解器在 solve() 内按内容
        //     自然尺寸回退为合理默认（F1/W3 保证），故此处无需再额外推断。
        ui::rect infer_viewport(const ui_node& n) {
            int w = 0, h = 0;
            const auto& d = n.layout.desc;
            if (d.width_set && !d.width_percent) w = d.width;
            else if (auto it = n.attrs.find("w"); it != n.attrs.end()) w = to_int(it->second, w);
            if (d.height_set && !d.height_percent) h = d.height;
            else if (auto it = n.attrs.find("h"); it != n.attrs.end()) h = to_int(it->second, h);
            return ui::rect(0, 0, w, h);
        }

        // 入口封装：对整棵 ui_node 树求解布局（若任一节点声明了布局），
        // 返回 bounds 映射，供递归编译写回。求解器从根开始即可承载
        // 「根非 flex 容器、但其子级为声明式容器」的子树（F1 解耦）。
        box_solver::bounds_map solve_declared(const ui_node& root) {
            box_solver::bounds_map solved;
            const ui::rect vp = infer_viewport(root);
            // 无条件求解：即使根未声明，children 亦可携带布局声明；
            // 求解器对未声明布局的节点不做布局分配（保留绝对坐标），故向后兼容。
            if (root.layout.has_declared() || !root.children.empty()) {
                box_solver::solve(root, vp, solved);
            }
            return solved;
        }

    } // namespace

    // ========================================================================
    // 对外接口
    // ========================================================================

    std::unique_ptr<control::model> compile_node(const ui_node& n, const state_env& env) {
        // 确保内置控件工厂已注册
        control::register_builtin_controls();
        const auto solved = solve_declared(n);
        return compile_impl(n, env, &solved, nullptr);
    }

    std::unique_ptr<control::model> compile(const ui_node& root, const state_env& env,
                                            node_control_list* out_snapshot) {
        control::register_builtin_controls();
        const auto solved = solve_declared(root);
        return compile_impl(root, env, &solved, out_snapshot);
    }

    control::model* materialize(scene& sc, const ui_node& root, const state_env& env) {
        auto m = compile(root, env);
        if (!m) return nullptr;
        return sc.add_control_model_ptr(std::move(m));
    }

} // namespace declarative
} // namespace ui