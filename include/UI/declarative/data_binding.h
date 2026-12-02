// ============================================================================
// 数据绑定骨架 —— WindowUI 声明式重构 S1 阶段（声明式地基）
// ----------------------------------------------------------------------------
// 本阶段仅提供「声明 + 求值接口」的最小闭环：
//   * binding：声明「属性名 ← 状态名/表达式」的结构（表达式求值留待后续阶段）。
//   * state_env：状态源环境（键值集合），作为编译器求值回填的输入。
//   * evaluate_value：当节点属性值为绑定标记 `@{state_name}` 时，从当前
//     状态环境中取对应键值回填；未命中则原样返回。
//
// 说明：本阶段为『同步求值』（编译器一次性完成）。『响应式的失败/变更广播』
//      留待 S3 异步链路实现，故此处只暴露纯求值函数，不引入回调/信号。
//
// T2 增量（响应式绑定，不引入观察者框架）：
//   * binding_entry / binding_index：「属性 ← 状态」反向索引——状态名 → 该状态
//     绑定的 [(节点指针, 属性名, 原始属性值)] 列表，供 view::set_state 增量找出
//     受某次状态变更影响的节点（无需遍历整棵树）。
//   * build_binding_index：从 ui_node 树构建反向索引的纯函数（只读遍历，扫描
//     attrs 中值为 @{key} 的条目 + 节点结构化 text 字段），不改树、不求值。
//   * view::set_state：UI 线程同步执行——重算受影响节点的绑定属性并与旧值比对，
//     有变化才回填控件；单线程约束、mount 失败静默无操作（详见 view.h）。
//
// T3 增量（主题失效刷新，不引入观察者框架之外的任何机制）：
//   * token_binding_entry / token_binding_index：「属性 ← 令牌」反向索引——令牌名
//     → 以该令牌取色的 [(节点指针, 颜色属性名, 令牌原文)] 列表，供
//     view::refresh_theme 在主题切换（palette 已为最新）后增量重算并回填。
//   * build_token_binding_index：从 ui_node 树构建该索引的纯函数（只读遍历），
//     仅登记「颜色属性 + 值确为令牌」的条目；#RRGGBB 等字面量不登记，
//     保证硬编码颜色不随主题切换被动到。
//   * token_index_detail：颜色属性键集合（bg/fg 两组）的唯一定义处，view.cpp 与
//     本索引共用，避免字符串字面量在多处漂移（compiler.cpp 的 k_bg/k_fg 同源）。
// ============================================================================

#pragma once

#include <map>
#include <set>
#include <string>
#include <vector>

#include "ui_node.h"
#include "theme_tokens.h"   // T3：token_from_name（令牌分支判定）

namespace ui {
namespace declarative {

    // ========================================================================
    // 绑定声明 —— 描述「属性 ← 状态来源」的映射（本阶段仅存储，不求值表达式）
    // ========================================================================
    struct binding {
        std::string property;      // 绑定的目标属性名（如 "text"、"x"）
        std::string state_name;    // 状态来源名（对应 state_env 中的键）
        std::string expression;    // 表达式（预留：S3 异步链路解析求值时使用）
    };

    // 状态源环境：键值集合（状态名 → 当前值）。编译器据此对绑定标记求值回填。
    using state_env = std::map<std::string, std::string>;

    // ========================================================================
    // 绑定标记识别与求值（inline 纯函数）
    // ========================================================================

    // 判断给定值是否为绑定标记：以 "@{" 开头并以 "}" 结尾。
    inline bool is_binding_value(const std::string& value) {
        return value.size() >= 3 && value.front() == '@' && value[1] == '{' && value.back() == '}';
    }

    // 从绑定标记 `@{state_name}` 中提取状态名；非标记返回 false 且 out 不变。
    inline bool binding_state_name(const std::string& value, std::string& out) {
        if (!is_binding_value(value)) return false;
        out = value.substr(2, value.size() - 3);   // 去掉 '@{' 前缀与 '}' 后缀
        return true;
    }

    // 在当前状态环境中求值：若是绑定标记则返回环境对应键值；
    // 否则（普通值 / ${token} / 未命中的绑定）原样返回 value。
    // 注：${token} 交由 compiler 的 resolve_property_color 处理，此处不干预。
    inline std::string evaluate_value(const std::string& value, const state_env& env) {
        std::string state_name;
        if (binding_state_name(value, state_name)) {
            const auto it = env.find(state_name);
            if (it != env.end()) return it->second;   // 求值回填
        }
        return value;                                  // 未命中 → 保留原值
    }

    // ========================================================================
    // 「属性 ← 状态」反向索引（T2 增量）—— view::set_state 的查找底座
    // ========================================================================

    // 反向索引条目：某个节点的某个属性绑定了某个状态。
    //   * node 指向 view 持有的同一棵 ui_node 树内节点（深拷贝树，指针稳定）；
    //   * property 为属性来源："text" 表示节点结构化 text 字段，其余为 attrs 键；
    //   * raw_value 为绑定标记原文（如 "@{title}"），重算时经 evaluate_value
    //     对最新 env 求值，语义与编译期完全一致。
    struct binding_entry {
        const ui_node* node = nullptr;
        std::string    property;     // "text" 或 attrs 键名
        std::string    raw_value;    // 绑定标记原文（含 "@{" 与 "}"）
    };

    // 反向索引：状态名 → 绑定该状态的属性条目列表。
    using binding_index = std::map<std::string, std::vector<binding_entry>>;

    // 从 ui_node 树构建「属性 ← 状态」反向索引（纯函数，只读遍历）：
    //   * 扫描每个节点 attrs 中值为 @{key} 形态的条目（经 is_binding_value 识别）；
    //   * 节点结构化 text 字段为绑定标记时同样登记（property="text"）；
    //   * 同一节点同属性重复登记无副作用（后写覆盖语义由调用方比对旧值保证幂等）；
    //   * 不修改树、不求值、不改既有 evaluate_value/is_binding_value 签名。
    // index 传入即追加（不清空），便于调用方自行决定重建或累积策略。
    inline void build_binding_index(const ui_node& n, binding_index& index) {
        // 结构化 text 字段：值为绑定标记时登记（与编译期 apply_properties 的
        // evaluate_value(n.text, env) 通道一致）
        {
            std::string state;
            if (binding_state_name(n.text, state)) {
                index[state].push_back(binding_entry{ &n, "text", n.text });
            }
        }
        // attrs 条目：值为 @{key} 形态时登记
        for (const auto& [key, raw] : n.attrs) {
            std::string state;
            if (binding_state_name(raw, state)) {
                index[state].push_back(binding_entry{ &n, key, raw });
            }
        }
        for (const auto& child : n.children) {
            build_binding_index(child, index);
        }
    }

    // ========================================================================
    // 「属性 ← 令牌」反向索引（T3 增量）—— view::refresh_theme 的查找底座
    // ========================================================================

    // 颜色属性键集合的唯一定义处（T3）：与 compiler.cpp apply_properties 的
    // k_bg / k_fg 同源语义（那里是文件内 static，此处公开一份供索引与 view 共用，
    // 避免 "bg"/"color" 等字面量在多个 TU 里漂移）。
    namespace token_index_detail {

        // 背景色属性键：bg / background / background_color → set_background_color
        inline const std::set<std::string>& bg_property_keys() {
            static const std::set<std::string> keys = {
                "bg", "background", "background_color"
            };
            return keys;
        }

        // 前景（文字）色属性键：color / text_color / fg → set_text_color
        inline const std::set<std::string>& fg_property_keys() {
            static const std::set<std::string> keys = {
                "color", "text_color", "fg"
            };
            return keys;
        }

        // 属性键是否属于颜色通道（bg 或 fg 任一集合）
        inline bool is_color_property(const std::string& property) {
            return bg_property_keys().count(property) > 0 ||
                   fg_property_keys().count(property) > 0;
        }

        // 判定一个颜色属性值是否走「令牌分支」（与 compiler.cpp resolve_property_color
        // 的令牌判定同语义）：
        //   * ${pal.xxx} 形态 → 取 xxx 后判 token_from_name；
        //   * 裸令牌名（如 "primary"）→ 直接判 token_from_name；
        //   * #RRGGBB/#RRGGBBAA/其它字面量 → false（不登记，硬编码颜色不受
        //     主题切换影响）。
        // 命中时 out_token 置为令牌名（去掉 ${pal. 前缀与 } 后缀）。
        //
        // !!! 语义复刻警告（三处逐字符相同，任一处变更必须同步）!!!
        //   1. compiler.cpp:76-92  resolve_property_color（文件内 static）
        //   2. view.cpp:77-89      resolve_property_color（匿名命名空间复刻）
        //   3. 本函数               data_binding.h:178-186（只复刻「值 → 令牌名」判定）
        // 三处的 ${pal. 前缀剥离条件（rfind(...)==0 && size()>7 && back()=='}'）
        // 与 substr(6, size-7) 完全一致。若任一处改判定规则，会出现「索引登记了却
        // 解析不到」或「该登记没登记」，症状是颜色静默不跟随主题（无日志）。
        // 本轮（T3 收尾）只补互指注释，未收敛为单一入口——收敛属行为变更，留待后续。
        inline bool color_value_token_name(const std::string& value, std::string& out_token) {
            std::string token = value;
            if (value.rfind("${pal.", 0) == 0 && value.size() > 7 && value.back() == '}') {
                token = value.substr(6, value.size() - 7);
            }
            if (!token_from_name(token).has_value()) return false;
            out_token = std::move(token);
            return true;
        }

    } // namespace token_index_detail

    // 反向索引条目：某个节点的某个颜色属性以某个主题令牌取色。
    //   * node 指向 view 持有的同一棵 ui_node 树内节点（深拷贝树，指针稳定）；
    //   * property 为 attrs 键名（bg/background/background_color/color/text_color/fg）；
    //   * raw_value 为令牌原文（${pal.xxx} 或裸令牌名），重算时经
    //     resolve_property_color 对最新 palette 解析，语义与编译期完全一致。
    struct token_binding_entry {
        const ui_node* node = nullptr;
        std::string    property;     // 颜色属性键名（attrs 键）
        std::string    raw_value;    // 令牌原文（含 "${pal." 与 "}"，或裸令牌名）
    };

    // 反向索引：令牌名 → 以该令牌取色的属性条目列表。
    using token_binding_index = std::map<std::string, std::vector<token_binding_entry>>;

    // 从 ui_node 树构建「属性 ← 令牌」反向索引（纯函数，只读遍历）：
    //   * 扫描每个节点 attrs 中「属性键属于 bg/fg 颜色通道」且「值确为令牌」的条目；
    //   * 令牌判定复用 compiler 的 resolve_property_color 令牌分支语义
    //     （${pal.xxx} 与裸令牌名两条路径，经 token_from_name 命中）；
    //   * #RRGGBB 等字面量不登记——保证「非令牌硬编码颜色不受主题切换影响」；
    //   * 不修改树、不求值、不触碰控件；index 传入即追加（不清空）。
    inline void build_token_binding_index(const ui_node& n, token_binding_index& index) {
        for (const auto& [key, raw] : n.attrs) {
            if (!token_index_detail::is_color_property(key)) continue;
            std::string token;
            if (!token_index_detail::color_value_token_name(raw, token)) continue;
            index[token].push_back(token_binding_entry{ &n, key, raw });
        }
        for (const auto& child : n.children) {
            build_token_binding_index(child, index);
        }
    }

} // namespace declarative
} // namespace ui
