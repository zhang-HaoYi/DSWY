#pragma once

// Mixin 组合入口（终端版，对齐 Window control/mixin/mixin_entry.h）
// 提供统一的 mixin 引用，便于终端控件组合使用。

#include "property_mixin.h"
#include "style_mixin.h"
#include "layout_mixin.h"
#include "event_handler.h"
#include "hierarchy_mixin.h"
#include "animation_mixin.h"

namespace ui {
namespace terminal {
namespace mixin {

// Mixin 组合说明（与 Window 职责对齐）：
// 1. property_mixin：所有控件都需要（基础属性）
// 2. style_mixin：需要样式的控件继承（颜色/边框）
// 3. layout_mixin：需要布局响应的控件继承（stretch/anchor）
// 4. event_handler：所有控件都需要（按键处理）
// 5. hierarchy_mixin：容器控件才需要（子控件管理）
// 6. animation_mixin：需要动画的控件继承（可选）

} // namespace mixin
} // namespace terminal
} // namespace ui
