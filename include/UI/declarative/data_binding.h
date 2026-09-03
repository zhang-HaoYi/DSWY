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
// ============================================================================

#pragma once

#include <map>
#include <string>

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

} // namespace declarative
} // namespace ui