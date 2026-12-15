#pragma once

/**
 * @file main_menu.h
 * @brief 顶层主菜单与 TUI 会话入口
 */

namespace app {

/// TUI 会话：顶层主菜单（1 训练 / 2 推理 / 命令行 / 0 退出）循环，直到退出
int run_tui_session();

}  // namespace app
