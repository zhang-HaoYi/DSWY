// ============================================================================
// 可重排声明式视图实现 —— WindowUI 声明式重构 T1 阶段（T2 增量：响应式绑定）
// ----------------------------------------------------------------------------
// 见 view.h 顶部说明。实现要点：
//   * mount() 借用 compiler::compile 的重载，编译的同时收集 node→控件 快照
//     （compiler.h 的 node_control_list），以便重排时仅依据同一棵 ui_node 树
//     重新求解并把新 bounds 写回现有控件，无需重建控件/树结构。
//   * relayout() 复用 box_solver::solve（纯函数、只读遍历）求解新视口下的
//     bounds，再经 apply_solved 按快照写回现存控件（仅回填声明布局的节点）。
//   * 标题栏抹除：content_viewport 以窗口画布尺寸扣除自绘标题栏高度，得到
//     「标题栏之下」的可用视口；relayout_in_window 基于它重排，顶层声明式内容
//     落在标题栏区之下。
//   * scene resize 挂接：mount 时以稳定的挂接控制块（view_registration，独立于
//     对象地址存活）注册钩子，视图移动后仍能正确定向到新地址并安全卸载。
//   * T2 响应式绑定：mount 时保存 state_env 副本并经 build_binding_index 构建
//     「属性 ← 状态」反向索引；set_state(key, value) 在 UI 线程同步重算受影响
//     节点的绑定属性，与旧值比对后有变化才回填控件（单线程、无观察者、无锁）。
// ============================================================================

#include "UI/declarative/view.h"

#include <algorithm>
#include <optional>
#include <set>
#include <vector>

#include "UI/declarative/compiler.h"
#include "UI/declarative/theme_tokens.h"   // resolve_property_color 语义复刻的解析来源
#include "UI/Window/scene.h"
#include "UI/Window/window_titlebar.h"
#include "message/print.hpp"   // LOG_WARN

namespace ui {
namespace declarative {

    // --------------------------------------------------------------------
    // T2：颜色解析辅助 —— resolve_property_color 的语义复刻（匿名命名空间
    // 实现细节，见 compiler.cpp 同名函数；此处静态复刻以避免 compiler.cpp
    // 暴露内部符号，保持 compiler 公开接口零改动）。
    // --------------------------------------------------------------------
    namespace {

        // 兜底：解析字面颜色值（#RRGGBB / #RRGGBBAA），非十六进制返回 nullopt
        std::optional<ui::color> parse_hex_color_local(const std::string& s) {
            if ((s.size() != 7 && s.size() != 9) || s.front() != '#') return std::nullopt;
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
            if (s.size() == 7) return ui::color{ *r, *g, *b };
            const auto a = byte(7);
            if (!a) return std::nullopt;
            return ui::color{ *r, *g, *b, *a };
        }

        // 与 compiler.cpp resolve_property_color 同语义：${pal.xxx} / 裸令牌名 →
        // theme_tokens 解析；#hex → 字面兜底；其余 → 透明。
        //
        // !!! 语义复刻警告（三处逐字符相同，任一处变更必须同步）!!!
        //   1. compiler.cpp:76-92  resolve_property_color（文件内 static）
        //   2. 本函数               view.cpp:77-89（匿名命名空间复刻）
        //   3. data_binding.h:178-186 token_index_detail::color_value_token_name
        //      （只复刻「值 → 令牌名」判定那一段，供令牌索引登记使用）
        // 三处的 ${pal. 前缀剥离条件（rfind(...)==0 && size()>7 && back()=='}'）
        // 与 substr(6, size-7) 完全一致。若任一处改判定规则，会出现「索引登记了却
        // 解析不到」或「该登记没登记」，症状是颜色静默不跟随主题（无日志）。
        // 本轮（T3 收尾）只补互指注释，未收敛为单一入口——收敛属行为变更，留待后续。
        ui::color resolve_property_color(const std::string& value) {
            std::string token = value;
            if (value.rfind("${pal.", 0) == 0 && value.size() > 7 && value.back() == '}') {
                token = value.substr(6, value.size() - 7);
            }
            if (token_from_name(token).has_value()) {
                const auto res = resolve(token);
                if (res.hit) return res.value;
                return ui::color::transparent();
            }
            if (auto c = parse_hex_color_local(value)) return *c;
            return ui::color::transparent();
        }

    } // namespace

    // 挂接控制块：持有一个指向「当前实际视图对象」的指针。因 view 支持移动，
    // 对象地址会改变；把视图指针放在堆上并随移动重定向，scene 的钩子闭包捕获
    // 的始终是这一控制块，从而在视图移动后仍能定向到正确地址，销毁时也能以
    // 同一 key 移除钩子（key = 控制块地址，稳定）。
    struct view_registration {
        ui::declarative::view* live = nullptr;      // 指向当前实际视图对象
        ui::scene*             scene = nullptr;     // 挂接的 scene（仅 scene 存活期间有效）
        std::weak_ptr<void>    scene_token;         // scene 存续令牌：lock() 成功才可解引用 scene
    };

    // ========================================================================
    // 生命周期：移动语义 + 挂接控制块迁移
    // ========================================================================
    view::~view() {
        // 携控制块存活的场景内移除钩子，避免悬垂回调；scene 已先于 view 析构时
        // 经令牌检测跳过解引用（此时钩子表亦随 scene 销毁）。（整段逻辑见 detach）
        detach();
    }

    // 安全移除已登记的 resize 钩子：
    //   * 仅当 scene 存续令牌可 lock（scene 仍存活）时才解引用裸 scene* 移除钩子；
    //     scene 已析构时其钩子表也已销毁，无需也无法移除（避免对悬垂指针解引用）。
    //   * T3：同时退订主题切换监听器（m_theme_listener），退订后置 0。
    //   * 幂等：可被 unmount 与 ~view 叠加调用；scene 失效后亦不产生悬垂访问。
    void view::detach() {
        if (m_reg && m_reg->scene && m_reg->scene_token.lock()) {
            m_reg->scene->remove_declarative_relayout(m_reg.get());
        }
        // T3：退订主题监听器。先清 id 再调用（即使 remove 失败也不会重复退订）；
        // 回调只经 m_reg 弱引用触达 view，退订后不存在悬垂回调。
        if (m_theme_listener != 0) {
            const uint64_t id = m_theme_listener;
            m_theme_listener = 0;
            remove_theme_listener(id);
        }
        if (m_reg) m_reg->live = nullptr;
    }

    // 显式卸载：移除 resize 钩子 + 从 scene 摘除根模型（scene 托管其所有权）。
    // 幂等：可多次调用；与 ~view 的自动清理叠加安全。调用后 root_model()==nullptr，
    // view 与 scene 彻底解耦，可随后任意调整 scene 析构顺序。
    // T3：统一经 detach() 清理——同时退订主题切换监听器（卸载后不再收主题回调）。
    void view::unmount() {
        if (!m_scene) return;              // 未挂载或已卸载
        // 先用存续令牌判读 scene 是否仍存活：scene 已先于 view 析构时跳过一切
        // 解引用（此时钩子表与根模型均随 scene 销毁，无法也无需移除）。
        const bool alive = m_reg && m_reg->scene && m_reg->scene_token.lock();
        if (alive) {
            if (m_root_model) m_scene->remove_control(m_root_model);  // ① 摘除根模型
        }
        detach();                          // ② 移除 resize 钩子 + 退订主题监听器
        m_root_model = nullptr;            // ③ 清除引用，避免悬垂
        m_scene      = nullptr;            // ④ 解耦，之后的 scene 析构与本视图无关
    }

    view::view(view&& o) noexcept
        : m_root(std::move(o.m_root)),
          m_root_model(o.m_root_model),
          m_fixups(std::move(o.m_fixups)),
          m_scene(o.m_scene),
          m_reg(std::move(o.m_reg)),
          m_env(std::move(o.m_env)),
          m_bindings(std::move(o.m_bindings)),
          m_node_controls(std::move(o.m_node_controls)),
          m_token_bindings(std::move(o.m_token_bindings)),
          m_theme_listener(o.m_theme_listener) {
        // 移动后：重定向控制块 live 指针到新地址；旧对象不再持有登记
        if (m_reg) m_reg->live = this;
        o.m_root_model = nullptr;
        o.m_scene = nullptr;
        o.m_theme_listener = 0;   // T3：订阅 id 已随本次移动转移，旧对象不得再退订
        // T2：m_env/m_bindings/m_node_controls 随默认移动语义迁移——
        // binding_index 内的节点指针指向 m_root 持有的同一棵树，m_root 整体
        // 转移后指针仍有效，无需重定向。T3 的 m_token_bindings 同理。
    }

    view& view::operator=(view&& o) noexcept {
        if (this != &o) {
            // 先安全移除当前对象已登记的钩子与主题订阅（含 scene 已先析构的防护）
            detach();

            m_root         = std::move(o.m_root);
            m_root_model   = o.m_root_model;
            m_fixups       = std::move(o.m_fixups);
            m_scene        = o.m_scene;
            m_reg          = std::move(o.m_reg);
            m_env          = std::move(o.m_env);
            m_bindings     = std::move(o.m_bindings);
            m_node_controls = std::move(o.m_node_controls);
            m_token_bindings = std::move(o.m_token_bindings);
            m_theme_listener = o.m_theme_listener;
            if (m_reg) m_reg->live = this;
            o.m_root_model = nullptr;
            o.m_scene = nullptr;
            o.m_theme_listener = 0;   // T3：订阅 id 已转移，旧对象不得再退订
        }
        return *this;
    }

    // ========================================================================
    // 编译挂载 + 注册 resize 重排钩子
    // ========================================================================
    view view::mount(scene& sc, const ui_node& root, const state_env& env) {
        view v;
        // 深拷贝声明式树：重排时对同一棵树反复求解，保证快照节点指针稳定
        v.m_root = std::make_unique<ui_node>(root);

        node_control_list snap;
        auto m = ui::declarative::compile(*v.m_root, env, &snap);
        if (!m) {
            LOG_WARN("declarative::view::mount 编译失败，返回空视图");
            return v;   // 空视图（root_model()==nullptr）
        }

        auto* model = sc.add_control_model_ptr(std::move(m));
        v.m_root_model = model;
        v.m_fixups     = std::move(snap);
        v.m_scene      = &sc;

        // T2：保存状态环境副本 + 构建「属性 ← 状态」反向索引 + node→控件查找表。
        // 索引节点指针指向 v.m_root 持有的深拷贝树（与 m_fixups 同源，指针稳定）。
        v.m_env = env;
        declarative::build_binding_index(*v.m_root, v.m_bindings);
        for (const auto& [node, ctrl] : v.m_fixups) {
            v.m_node_controls[node] = ctrl;
        }

        // T3：「属性 ← 令牌」反向索引（仅颜色属性 + 确为令牌的条目；hex 字面量
        // 不登记，故硬编码颜色不随主题切换变化）。
        declarative::build_token_binding_index(*v.m_root, v.m_token_bindings);

        // 注册稳定挂接控制块并绑定 scene resize 钩子：
        // 窗口尺寸变化 → 用「标题栏之下」视口重排。
        v.m_reg           = std::make_shared<view_registration>();
        v.m_reg->live     = &v;      // 挂载返回值移动后由移动构造重定向
        v.m_reg->scene    = &sc;
        v.m_reg->scene_token = sc.lifetime_token();   // 存续令牌：scene 先灭时安全移除钩子
        const void* key   = v.m_reg.get();
        auto      reg     = v.m_reg;
        sc.add_declarative_relayout(key, [reg](int w, int h) {
            if (!reg->live || !reg->scene) return;
            reg->live->relayout_in_window(*reg->scene, w, h);
        });

        // T3：订阅主题切换（palette 已为最新时回调）。回调经【弱引用】控制块
        // 定向到当前实际 view 对象：view 析构后 weak.lock() 失败，即使退订时序
        // 异常也不会访问悬垂对象（双保险，与 detach 的显式退订叠加）。
        {
            std::weak_ptr<view_registration> weak = v.m_reg;
            v.m_theme_listener = add_theme_listener([weak](const ui::theme&) {
                if (auto live_reg = weak.lock(); live_reg && live_reg->live) {
                    live_reg->live->refresh_theme();
                }
            });
        }

        // W2 首帧布局：scene 若已有尺寸，立即按「窗口内容区」视口布局一次，
        // 保证启用自绘标题栏时顶层内容首帧即落在标题栏之下，无需等首个 on_resize。
        if (sc.width() > 0 && sc.height() > 0) {
            v.relayout_in_window(sc, sc.width(), sc.height());
        }
        return v;
    }

    // ========================================================================
    // 访问器
    // ========================================================================
    control::model* view::root_model() { return m_root_model; }
    const control::model* view::root_model() const { return m_root_model; }
    ui_node* view::root_node() { return m_root.get(); }
    const ui_node* view::root_node() const { return m_root.get(); }

    // ========================================================================
    // 重排：复用 box_solver，仅重新求解并回填同一棵树上现有控件的 bounds
    // ========================================================================
    void view::relayout(const ui::rect& viewport) {
        if (!m_root || !m_root_model) return;
        box_solver::bounds_map solved;
        box_solver::solve(*m_root, viewport, solved);
        apply_solved(solved);
    }

    // ========================================================================
    // T2 增量：响应式绑定 —— set_state（同步、UI 线程、无观察者/无锁）
    // ------------------------------------------------------------------------
    // 契约（详见 view.h 头部说明）：
    //   * 未挂载/挂载失败（root_model()==nullptr）→ 静默无操作（决策登记：不做
    //     「缓存 env 待挂载后生效」的延迟语义，避免 mount 失败路径产生隐式状态）；
    //   * 未注册状态（binding_index 无该 key）→ env 仍更新，无回填副作用；
    //   * 仅回填编译期已映射的属性；未映射属性（类型化通道如 slider.value）记在
    //     索引中但跳过回填（登记决策：类型化属性响应式留待后续阶段）；
    //   * 值无变化（新求值 == 旧求值）→ 不回填（幂等）。
    // ========================================================================
    void view::set_state(const std::string& key, const std::string& value) {
        // mount 失败/未挂载：静默无操作（含 env 不更新——避免半状态）
        if (!m_root_model || !m_root) return;

        // 未注册状态：index 无该 key → env 更新后直接返回（无副作用回填）
        if (m_bindings.find(key) == m_bindings.end()) {
            m_env[key] = value;
            return;
        }

        // 旧值快照：各绑定条目在【旧 env】下的求值结果（先存，再更新 env）
        struct pending {
            const ui_node* node;     // 绑定条目所属节点（用于按控件语义分流）
            control::control_base* ctrl;
            std::string property;    // "text" 或 attrs 键名
            std::string old_value;   // 旧 env 求值结果
            std::string new_value;   // 新 env 求值结果
        };
        const auto& entries = m_bindings.at(key);
        std::vector<pending> changed;
        changed.reserve(entries.size());

        for (const auto& e : entries) {
            if (!e.node) continue;
            auto it = m_node_controls.find(e.node);
            if (it == m_node_controls.end() || !it->second) continue;

            pending p;
            p.node      = e.node;
            p.ctrl      = it->second;
            p.property  = e.property;
            p.old_value = evaluate_value(e.raw_value, m_env);
            p.new_value = evaluate_value(e.raw_value, {{key, value}});
            if (p.new_value != p.old_value) {
                changed.push_back(std::move(p));
            }
        }

        // 提交 env：所有条目求值完毕后统一更新（保证一次 set_state 原子生效）
        m_env[key] = value;

        // 有变化才回填控件（UI 线程同步执行；text 等走 model setter 通道）
        for (const auto& p : changed) {
            // 仅回填编译期已映射的属性（与 compiler.cpp apply_properties 通用
            // 映射子集对齐）：text 结构化字段 / text 属性 → set_text；
            // bg/background/background_color → set_background_color；
            // color/text_color/fg → set_text_color。
            // 其余属性（x/y/w/h 几何、items/value/checked 等类型化属性）属于
            // 编译期未开放响应式的通道 → 跳过回填（决策登记，避免绕过
            // box_solver 直改几何或误触类型化 setter 语义）。
            // 颜色属性键集合复用 data_binding.h 的唯一定义（T3 抽出，避免字面量
            // 在 set_state / refresh_theme 两处漂移；语义与 compiler.cpp 的
            // k_bg/k_fg 一致）。
            const auto& k_bg = token_index_detail::bg_property_keys();
            const auto& k_fg = token_index_detail::fg_property_keys();

            // text 通道的控件语义分流（决策登记，见 view.md §3.2 回填范围表）：
            //   * console_output 重写了 set_text（非空即 append）——按「替换」语义
            //     回填会随每次状态变更重复累积日志，故 text 通道跳过回填（env 照常
            //     更新，索引照常登记）；
            //   * i18n_label / i18n_button 的 set_text 走 i18n 翻译通道（编译期写
            //     source_text），状态变更值再经翻译会与编译期语义不一致，同样跳过；
            //   * 其余控件（label/button/text_display/text_input 等）set_text 即
            //     替换语义，正常回填。
            const bool text_channel_skipped =
                p.node->type == node_type::console_output ||
                p.node->type == node_type::i18n_label ||
                p.node->type == node_type::i18n_button;

            if (p.property == "text") {
                if (!text_channel_skipped) {
                    p.ctrl->set_text(p.new_value);
                }
            } else if (k_bg.count(p.property)) {
                p.ctrl->set_background_color(resolve_property_color(p.new_value));
            } else if (k_fg.count(p.property)) {
                p.ctrl->set_text_color(resolve_property_color(p.new_value));
            }
            // 未映射属性：登记在 m_bindings 中但跳过回填（见上注释）
        }
    }

    // ========================================================================
    // T3 增量：主题失效刷新 —— refresh_theme（同步、UI 线程）
    // ------------------------------------------------------------------------
    // 契约（详见 view.h 头部说明）：
    //   * 未挂载/已卸载/挂载失败（root_model()==nullptr）→ 静默无操作；
    //   * 只处理 token_binding_index 登记的条目：颜色属性键（bg/fg 两组）且值
    //     走令牌分支（${pal.xxx} 或裸令牌名）。#RRGGBB 等字面量不登记，
    //     因此硬编码颜色在主题切换后保持不变；
    //   * 每条重算 resolve_property_color(raw_value)——此时 palette 已是最新
    //     （主题监听回调在 set_active 的 notify 中触发）——与控件当前颜色比对，
    //     有变化才 setter 回填（幂等：无变化的主题切换不产生任何控件写）；
    //   * 不新建控件、不改树结构、不触碰 bounds/文本（与 relayout/set_state 正交）。
    // ========================================================================
    void view::refresh_theme() {
        // 未挂载/已卸载/挂载失败：静默无操作（不缓存待刷新标记）
        if (!m_root_model || !m_root) return;

        // scene 先于 view 析构（多窗口）时，m_root_model 已随 scene 的 controls_ 悬垂：
        // 用 scene 存续令牌判读，失效则跳过一切控件访问（与 detach/unmount 的防护同源）。
        // 此后仍可通过显式 unmount() 清空 m_root_model 恢复「已卸载」语义。
        //
        // !!! 请勿删除本行 !!!
        // 删除本行 Release 测试不会失败：scene 析构后释放块内容通常仍可读，访问悬垂
        // 控件指针属静默 UB（不会崩、也不会有断言），只有 ASan / Debug 堆（page-heap、
        // _CrtCheckMemory）才能暴露。对应的 test 30（theme_switch_after_scene_destroyed_safe）
        // 在 Release 下只是「无崩溃回归护栏」，不构成该防护必要性的证明——防护的正确性
        // 由代码审查确认（scene::lifetime_token() 弱引用 + 此处早退）。
        if (m_scene && m_reg && !m_reg->scene_token.lock()) return;

        for (const auto& [token, entries] : m_token_bindings) {
            (void)token;   // 令牌名仅作索引键；实际解析以条目原文为准（含 ${pal.} 包装）
            for (const auto& e : entries) {
                if (!e.node) continue;
                const auto it = m_node_controls.find(e.node);
                if (it == m_node_controls.end() || !it->second) continue;
                control::control_base* ctrl = it->second;

                // 对最新 palette 重算颜色（与编译期 resolve_property_color 同语义）
                const ui::color fresh = resolve_property_color(e.raw_value);

                if (token_index_detail::bg_property_keys().count(e.property)) {
                    if (ctrl->get_background_color() != fresh) {
                        ctrl->set_background_color(fresh);
                    }
                } else if (token_index_detail::fg_property_keys().count(e.property)) {
                    if (ctrl->get_text_color() != fresh) {
                        ctrl->set_text_color(fresh);
                    }
                }
                // 索引构建阶段已限定颜色属性，此处兜底忽略其它键（防御性）
            }
        }
    }

    // 便捷：以「窗口内容区」（已扣除标题栏）重排
    void view::relayout_in_window(const ui::scene& sc, int w, int h) {
        relayout(content_viewport(sc, w, h));
    }

    // 标题栏抹除：画布尺寸扣除自绘标题栏高度，得到标题栏之下的可用布局视口。
    // 未启用自绘标题栏（scene::get_titlebar()==nullptr）时不下移，从 (0,0) 开始。
    ui::rect view::content_viewport(const ui::scene& sc, int w, int h) {
        int top = 0;
        if (const auto* tb = sc.get_titlebar()) {
            top = tb->height();
        }
        return ui::rect(0, top, w, (std::max)(h - top, 0));
    }

    // 依据快照把求解结果写回控件：仅回填「声明了布局」的节点（与 compiler
    // apply_layout_to_control 一致），绝对坐标节点保持不变。
    void view::apply_solved(const box_solver::bounds_map& solved) {
        if (!m_root_model) return;
        for (const auto& [node, ctrl] : m_fixups) {
            if (!ctrl) continue;
            if (!node->layout.has_declared()) continue;   // 未声明布局 → 不覆盖
            const auto it = solved.find(node);
            if (it == solved.end()) continue;
            ctrl->set_bounds(it->second);
        }
    }

} // namespace declarative
} // namespace ui