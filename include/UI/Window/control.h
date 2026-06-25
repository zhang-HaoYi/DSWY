#pragma once

// WindowUI 控件系统统一入口
// 重构版本：使用核心层抽象接口

#include "core/ui_core.h"
#include "utils/geometry.h"
#include "utils/color.h"

namespace ui {

    // 注意：control_type 和 control_state 已在 core/ui_types.h 中定义
    // 这里仅作为兼容性别名保留

    // 控件类型别名（兼容旧代码）
    using ui_control_type = control_type;
    using ui_control_state = control_state;

}

#include "control/base.h"
#include "control/model.h"
#include "control/model/button.h"
#include "control/model/label.h"
#include "control/model/i18n_label.h"
#include "control/model/popup.h"
#include "control/model/toolbar.h"
#include "control/model/scroll_list.h"
#include "control/model/context_menu.h"
#include "control/model/panel.h"
#include "control/model/layout.h"
#include "control/model/checkbox.h"
#include "control/model/progress_bar.h"
#include "control/model/slider.h"
#include "control/model/image.h"
#include "control/model/dropdown.h"
#include "control/model/container.h"
#include "control/model/sidebar.h"
#include "control/model/markdown_renderer.h"
#include "control/model/code_renderer.h"
