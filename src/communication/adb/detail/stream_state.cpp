/**
 * @file stream_state.cpp
 * @brief adb 屏幕流状态机实现（显式转移表）
 */

#include "communication/adb/detail/stream_state.hpp"

namespace comm::adb::detail {

bool state_machine::is_allowed(stream_state from, stream_state to) noexcept {
    switch (from) {
        case stream_state::idle:
            return to == stream_state::starting || to == stream_state::stopped;
        case stream_state::starting:
            return to == stream_state::streaming || to == stream_state::degraded ||
                   to == stream_state::stopping || to == stream_state::failed;
        case stream_state::streaming:
            return to == stream_state::restarting || to == stream_state::degraded ||
                   to == stream_state::stopping || to == stream_state::failed;
        case stream_state::restarting:
            return to == stream_state::streaming || to == stream_state::degraded ||
                   to == stream_state::stopping || to == stream_state::failed;
        case stream_state::degraded:
            return to == stream_state::streaming || to == stream_state::restarting ||
                   to == stream_state::stopping || to == stream_state::failed;
        case stream_state::stopping:
            return to == stream_state::stopped || to == stream_state::failed;
        case stream_state::stopped:
            return to == stream_state::starting;
        case stream_state::failed:
            return to == stream_state::starting || to == stream_state::stopped;
        default:
            return false;
    }
}

adb_result<void> state_machine::transition(stream_state to) {
    if (!is_allowed(state_, to)) {
        return adb_result<void>::failure(
            adb_error::invalid_state,
            std::string("非法状态转移: ") + stream_state_name(state_) + " -> " +
                stream_state_name(to));
    }
    state_ = to;
    return adb_result<void>::success();
}

} // namespace comm::adb::detail
