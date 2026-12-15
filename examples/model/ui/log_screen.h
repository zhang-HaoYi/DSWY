#pragma once

/**
 * @file log_screen.h
 * @brief 全屏训练日志窗（terminal_panel + terminal_console_output）
 *
 * 模式对齐 examples/ai_cli 的全屏日志页：主线程渲染画布，任务在工作线程执行，
 * 日志经 log_sink 环形缓冲增量 append 到 terminal_console_output。
 */

#include <functional>
#include <string>

namespace app {

/// 在全屏日志窗内执行 job（工作线程），主线程渲染日志直到 job 结束后返回。
/// 期间日志承接层开启：LOG / printf / stderr 全部进 UI 日志窗，画布不被撕裂。
void run_with_log_screen(const std::string& title, const std::function<void()>& job);

}  // namespace app
