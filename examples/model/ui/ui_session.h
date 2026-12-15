#pragma once

/**
 * @file ui_session.h
 * @brief 终端会话桥：承接层安装与菜单/输入框包装（日志承接作用域）
 *
 * TUI 会话（raw 模式可用）启动时安装日志承接层：把 std::cout、C stdout/stderr
 * 与库侧 printf/fprintf 全部泵进内存日志环；画布活跃期（菜单 run / 输入框 /
 * 训练日志窗）日志不直写终端，作用域结束时恢复直出并把环内日志补写控制台。
 * raw 不可用（管道 stdin）的 fallback 文本菜单不安装承接层，全部直出。
 */

#include <string>

#include "UI/Terminal/control/interactive_menu.h"

namespace app {

/// 会话开始：探测 raw 模式并安装日志承接层（返回是否为全屏 TUI 模式）
bool ui_session_begin();
/// 会话结束：恢复 stdout/stderr 句柄与输出通道
void ui_session_end();

/// 菜单运行包装：运行期间开启日志承接，返回后收口并补写环内日志
ui::menu_result run_menu(ui::interactive_menu& menu);

/// 输入框包装：绘制与编辑期间开启日志承接（语义与 ui::terminal::input_text 一致）
std::string input_text(const std::string& prompt,
                       const std::string& default_value = "",
                       size_t max_length = 256);

/// 阻塞等待一次按键（命令行日志窗输出停留用）：raw 可用才等待并收口光标，
/// 管道/fallback 场景直接返回不消费输入
void ui_wait_key();

}  // namespace app
