// ============================================================================
// 声明式节点 IR（ui_node）—— WindowUI 声明式重构 S1 阶段（声明式地基）
// ----------------------------------------------------------------------------
// 声明式描述 → 现有控件树的最小可行闭环的数据底座。
//
// 设计约定：
//   * ui_node 为纯数据（可拷贝/深拷贝），无指针、无虚函数、无资源，便于
//     在 S2（布局）/S4（HTML 序列化与反序列化）中复用同一棵结构树。
//   * 布局字段与数据绑定标记本阶段仅「声明」不求解：
//       - 布局解析在 S2 实现（此处仅为预埋字段）；
//       - 数据绑定『同步求值』在 compiler 中完成，『异步响应式』留待 S3。
// ============================================================================

#pragma once

#include <map>
#include <string>
#include <vector>

#include "layout.h"   // S2：声明式布局描述 layout_descriptor

namespace ui {
namespace declarative {

    // ========================================================================
    // 声明式节点类型 —— 对应现有 ui::control_type / factory_registry 已注册控件
    // ========================================================================
    enum class node_type {
        undefined,      // 未识别类型（编译时按 type_name 兜底或报错）
        label,
        button,
        container,
        panel,
        text_input
    };

    // 由节点类型枚举取字符串名（"label"/"button"/...），供日志与 S4 HTML 输出
    const char* node_type_name(node_type t);

    // 由字符串类型名解析为枚举；不识别返回 node_type::undefined
    node_type node_type_from_name(const std::string& name);

    // ========================================================================
    // 声明式节点 IR —— 一棵可嵌套、可深拷贝的纯数据树
    // ========================================================================
    struct ui_node {
        node_type type = node_type::undefined;   // 节点类型
        std::string type_name;                   // 原始类型字符串（可能未被枚举覆盖，供 S4 兜底）
        std::string id;                          // 控件标识（编译期映射 set_name）
        std::string text;                        // 文本内容（编译期映射 set_text）

        // 属性表：属性名 → 值。值支持三类：
        //   * 普通字符串（如几何属性 x/y/w/h、文本等）
        //   * 主题令牌值  ${pal.primary}（编译期经 S0 theme_tokens resolve 解析为颜色）
        //   * 数据绑定标记 @{state_name}（编译期经 data_binding 求值回填）
        std::map<std::string, std::string> attrs;

        // ---- 布局声明（S2 布局引擎驱动：填充 layout_descriptor 后由 box_solver 求解）----
        // 为向后兼容保留旧便捷字段 stretch/margin/flex，它们作为
        // "旧 stretch_mode 语义在约束层的 sugar"，可被布局引擎额外识别。
        struct layout_slot {
            bool stretch = false;   // 是否参与父容器拉伸布局（旧语义 sugar）
            int  margin  = 0;       // 外边距（旧便捷语义）
            int  flex    = 0;       // flex 比例权重（旧便捷语义）

            // S2：完整声明式布局描述（推荐方式，见 layout.h）
            layout_descriptor desc;

            // 便捷：判断是否包含实际布局声明（新描述或旧便捷字段）
            bool has_declared() const {
                return desc.has_layout() || stretch || margin != 0 || flex != 0;
            }
        } layout;

        std::vector<ui_node> children;   // 子节点（递归；深拷贝随默认拷贝构造）

        ui_node() = default;
        ui_node(node_type t, std::string tid = {})
            : type(t), id(std::move(tid)), type_name(node_type_name(t)) {}
    };

    // ========================================================================
    // 类型名 ↔ 枚举 映射（inline 纯函数）
    // ========================================================================
    inline const char* node_type_name(node_type t) {
        switch (t) {
            case node_type::label:      return "label";
            case node_type::button:     return "button";
            case node_type::container:  return "container";
            case node_type::panel:      return "panel";
            case node_type::text_input: return "text_input";
            default:                    return "undefined";
        }
    }

    inline node_type node_type_from_name(const std::string& name) {
        if (name == "label")      return node_type::label;
        if (name == "button")     return node_type::button;
        if (name == "container")  return node_type::container;
        if (name == "panel")      return node_type::panel;
        if (name == "text_input" || name == "textbox" || name == "input")
            return node_type::text_input;
        return node_type::undefined;
    }

} // namespace declarative
} // namespace ui