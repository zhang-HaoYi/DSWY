/**
 * @file lingshu_tui.h
 * @brief 灵枢终端 TUI 入口与整帧覆盖接缝（T3 骨架，T4 起主结构在五页框架）
 *
 * T3 交付最小骨架：初始化终端、全屏画布、事件循环统一 poll_event_nowait 轮询、
 * 退出经 RAII 恢复终端。T4 起默认画面与键位走五页框架（ui/lingshu_tui_pages.h：
 * 当前页 + 页面切换 + 焦点管理），本头文件的 tui_set_page_draw 保留为整帧覆盖
 * 逃生舱：注册后回到 T3 的整帧绘制与 Esc / Ctrl+C 直退键位。
 *
 * 约束 C1：本模块不被 LINGSHU_BUILD_UI 包裹（该宏只管无参启动器的占位接口）；
 * 约束 C10：只依赖控制台 VT 输出与原始输入，无 GUI / 显示服务器依赖。
 */

#pragma once

#include <cstdint>
#include <functional>
#include <string>

#include "UI/Terminal/canvas.h"

namespace lingshu {

/// TUI 运行上下文：exe 目录（UTF-8）与已就绪的后端端口，供页面读配置/访问后端
struct TuiContext {
    std::string exe_dir_;
    std::uint16_t port_ = 0;   ///< 后端端口（config 三档解析结果）
};

/// 整帧覆盖接缝（T3 兼容逃生舱）：主循环每帧调用一次，调用方保证画布已按终端
/// 尺寸建好；注册后接管全部画面与键位，优先于五页框架
using TuiPageDraw = std::function<void(ui::terminal::canvas& cvs,
                                        const TuiContext& ctx,
                                        int width, int height)>;

/// 注册整帧覆盖绘制器；传空函数即回到五页框架（T4 默认，见 ui/lingshu_tui_pages.h）
void tui_set_page_draw(TuiPageDraw draw);

/**
 * @brief TUI 主循环入口
 *
 * 初始化 terminal_ui_manager 并启用原始模式 -> 开 VT 鼠标跟踪（T9）-> 每帧画一帧
 * 并 render -> poll_event_nowait 统一轮询按键与鼠标（按键走五页框架路由，鼠标走
 * tui_handle_mouse 命中测试）-> Esc / Ctrl+C 退出 -> 析构恢复鼠标跟踪与终端。
 * @param exe_dir exe 所在目录（UTF-8）
 * @param port 后端端口（已由 role_tui 探活/拉起就绪）
 * @return 0 正常退出；stdin 为管道/重定向拿不到原始模式时打印提示并退 0
 */
int lingshu_tui_run(const std::string& exe_dir, std::uint16_t port);

} // namespace lingshu
