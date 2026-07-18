#pragma once

// 层级结构 Mixin
// 职责：管理子控件层级关系（子控件列表）
// 设计理念：容器控件才需要此 Mixin，叶节点控件无需继承

#include <vector>

namespace ui {
namespace control {

// 前向声明 control_base（用于 hierarchy_mixin）
class control_base;

namespace mixin {

// 层级结构 Mixin 类
// 仅提供 children() 接口，遍历和查找逻辑由 control_base 实现
template<typename Derived>
class hierarchy_mixin {
public:
    hierarchy_mixin() = default;
    virtual ~hierarchy_mixin() = default;

    // ===== 子控件列表 =====
    // 默认返回空列表（叶节点控件），容器控件重写返回实际子控件列表
    virtual const std::vector<control_base*>& children() const {
        static const std::vector<control_base*> empty;
        return empty;
    }

    virtual std::vector<control_base*>& children() {
        static std::vector<control_base*> empty;
        return empty;
    }

protected:
    Derived* derived() { return static_cast<Derived*>(this); }
    const Derived* derived() const { return static_cast<const Derived*>(this); }
};

} // namespace mixin
} // namespace control
} // namespace ui