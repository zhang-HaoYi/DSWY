// RHI 全局事件管理器定义
// 定义全局事件管理器引用

#include "rhi/window/event_manager.h"

namespace win {
    // 定义全局事件管理器引用
    event_manager& g_event_manager = event_manager::get_instance();
}
