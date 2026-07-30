// debug_config.h - YOLOv8 兼容层全局调试输出开关
// 所有 [DIAG-*] 输出共享此标志，由 yolov8_network::set_show_all_debug() 控制

#pragma once

namespace AI {
namespace network {
namespace compatible {
namespace yolov8 {
namespace debug {

// 全局调试输出开关（默认关闭，减少 IO 开销）
// 通过 yolov8_network::set_show_all_debug(true) 开启
inline bool& show_all_debug() {
    static bool flag = false;
    return flag;
}

} // namespace debug
} // namespace yolov8
} // namespace compatible
} // namespace network
} // namespace AI
