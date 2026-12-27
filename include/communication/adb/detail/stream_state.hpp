/**
 * @file stream_state.hpp
 * @brief adb 屏幕流状态机（实现细节）
 * @details 屏幕流生命周期用显式转移表管理，非法转移返回 adb_error::invalid_state：
 *
 *   idle       → starting / stopped
 *   starting   → streaming / degraded / stopping / failed
 *   streaming  → restarting / degraded / stopping / failed
 *   restarting → streaming / degraded / stopping / failed
 *   degraded   → streaming / restarting / stopping / failed
 *   stopping   → stopped / failed
 *   stopped    → starting
 *   failed     → starting / stopped
 *
 * 语义约定：
 * - starting 之后进入 streaming（h26x 常驻推流）或 degraded（PNG 兜底/降级采集，
 *   仍在出帧）；
 * - restarting 是「旧进程已停、新进程启动/切换中（argv 在 spawn 时构建）」的过渡态，
 *   成功后回到 streaming
 *   或 degraded；
 * - stopping 只能由调用方 stop() 触发，落到 stopped；
 * - failed 只能由 start()/stop() 离开（允许显式重启或收尾到 stopped）。
 *
 * 本头属于 detail 层：符号跨 TU（含单测）使用，以 DSWY_API 导出（非对外承诺 API）；
 * 不 include process_pipe/thread_pool/memory_token，
 * 非线程安全（由 screen_stream/stream_engine 在互斥锁内调用）。
 */

#pragma once
// ==============================================================================
// 头文件声明区（DSWY_* 规范宏；导出宏 DSWY_API 来自 include/config.hpp）
// ==============================================================================
#include "../../../config.hpp"

// ==============================================================================
// 变量别名向后兼容区（MYLIB_* 旧名映射到 DSWY_* 规范名）
// ==============================================================================
#ifndef MYLIB_API
#  define MYLIB_API DSWY_API
#endif

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================


#include "../adb_error.hpp"
#include "../screen_stream.hpp"

namespace comm::adb::detail {

/**
 * @brief 屏幕流状态机
 * @details 只保存当前状态；转移规则由静态转移表给出，供实现与测试共用。
 */
class DSWY_API state_machine {
public:
    /// 以 idle 为初始状态
    state_machine() = default;

    /// 以指定状态为初始状态（单测构造用；不校验可达性）
    explicit state_machine(stream_state initial) noexcept : state_(initial) {}

    /// 当前状态
    stream_state state() const noexcept { return state_; }

    /// 当前状态名（日志/断言用）
    const char* name() const noexcept { return stream_state_name(state_); }

    /**
     * @brief 查询一条转移是否合法（不改变状态）
     */
    static bool is_allowed(stream_state from, stream_state to) noexcept;

    /**
     * @brief 判断从当前状态能否转移到 to
     */
    bool can_transition(stream_state to) const noexcept { return is_allowed(state_, to); }

    /**
     * @brief 执行一次状态转移
     * @return 成功时状态已更新；非法转移返回 adb_error::invalid_state 且状态不变
     */
    adb_result<void> transition(stream_state to);

    /// 复位到指定状态（stop/重启清理时使用；不校验，调用方保证语义）
    void reset(stream_state to = stream_state::idle) noexcept { state_ = to; }

private:
    stream_state state_ = stream_state::idle;
};

} // namespace comm::adb::detail
