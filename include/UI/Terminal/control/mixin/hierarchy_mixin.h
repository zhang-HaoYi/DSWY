#pragma once

// 层级结构 Mixin（终端版，对齐 Window control/mixin/hierarchy_mixin.h）
// 职责：管理子控件层级关系（子控件列表）
// 设计理念：容器控件才需要此 Mixin，叶节点控件无需继承；
//           终端使用 shared_ptr 持有子控件（自管理生命周期，无 scene model 所有权机制）。

#include <vector>
#include <memory>

namespace ui {
namespace terminal {

class terminal_widget;
using terminal_widget_ptr = std::shared_ptr<terminal_widget>;

namespace mixin {

// 层级结构 Mixin 类
template<typename Derived>
class hierarchy_mixin {
public:
    hierarchy_mixin() = default;
    virtual ~hierarchy_mixin() = default;

    // ===== 子控件列表 =====
    // 默认返回空列表（叶节点控件），容器控件重写返回实际子控件列表
    virtual const std::vector<terminal_widget_ptr>& children() const {
        static const std::vector<terminal_widget_ptr> empty;
        return empty;
    }

    virtual std::vector<terminal_widget_ptr>& children() {
        static std::vector<terminal_widget_ptr> empty;
        return empty;
    }

protected:
    Derived* derived() { return static_cast<Derived*>(this); }
    const Derived* derived() const { return static_cast<const Derived*>(this); }
};

} // namespace mixin
} // namespace terminal
} // namespace ui
