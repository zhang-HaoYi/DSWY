/**
 * @file tui_page_model_server.h
 * @brief 模型服务页（Server，T7）的状态、端点、启停与日志口径
 *
 * 页面本体在 tui_page_model_server.cpp（静态自注册，接入步骤见 tui.md 第 8 章）；
 * 本头只放可单测的纯函数与只读状态查询：端点表数据、键位分派、页面布局、
 * 探活标签与状态行文案。网络、线程与控件都不进本头。
 *
 * 端点面口径以 docs/开发手册/examples/灵枢/server.md 第 1 章为准；启停与
 * 命令转发走 frontend.md 的既有接缝（spawn_self_server / request_shutdown /
 * forward_command），不新增协议。
 *
 * 与 T5 全局下载覆盖层的边界：tasks 与 running_models 的轮询展示归 Ctrl+D
 * 覆盖层，本页不调 GET /api/task、不做任何轮询；一次性状态回读=首帧自动回读
 * 一次 + 按键触发（R/S/X），全程无轮询。
 */

#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "UI/Terminal/types.h"
#include "roles/frontend_protocol.h"

namespace lingshu {

/// 端点表一行（server.md 第 1 章端点面的展示子集）
struct TuiServerEndpointRow {
    std::string method_;  ///< GET / POST
    std::string path_;    ///< 挂载路径
    std::string auth_;    ///< 鉴权层：无 / ctl / v1_auth
};

/// 端点表数据（静态只读表，供绘制与单测共用）
const std::vector<TuiServerEndpointRow>& tui_server_endpoint_rows();

/// 模型服务页键位动作（on_key 判定表；none 表示不消费，交全局兜底）
enum class TuiServerAction {
    none,         ///< Esc / Tab / Ctrl+C / 全局切页键 / 数字键 / 鼠标折键
    refresh,      ///< R：一次性回读探活与 ctl 状态
    start,        ///< S：拉起自身 --server（后端已在跑时不重复拉起）
    stop,         ///< X：POST /admin/shutdown 停机
    command,      ///< C：forward_command cmd=list 自检命令通道
    scroll_up,    ///< PageUp / 上方向键：日志上翻
    scroll_down   ///< PageDown / 下方向键：日志下翻
};

/// 状态块按钮及其矩形（供绘制与鼠标命中共用同一几何）
struct TuiServerButton {
    ui::terminal::rect rect_{};   ///< 按钮矩形（绝对坐标）
    TuiServerAction action_ = TuiServerAction::none;
    std::string label_;           ///< 按钮文案
};

/// 状态块按钮几何（纯函数）：按与绘制侧一致的顺序与宽度排布
std::vector<TuiServerButton> tui_server_buttons(const ui::terminal::rect& status_area);

/// 页面布局（bounds 为页内容区内区，已扣边框）
struct TuiServerLayout {
    ui::terminal::rect status_{};      ///< 2 行：状态行 + 键位按钮行
    ui::terminal::rect endpoints_{};   ///< 端点表块（放不下时为零高）
    ui::terminal::rect logs_{};        ///< Server Logs 块
};

/// 只读状态快照（测试与状态展示用；内部加锁复制）
struct TuiServerViewState {
    bool busy_ = false;                 ///< 是否有在途操作
    bool initialized_ = false;          ///< 是否已做过首次回读
    health_probe_result probe_ = health_probe_result::unreachable;
    std::string probe_detail_;
    bool ctl_ok_ = false;
    std::string ctl_detail_;
    int log_count_ = 0;
    int log_scroll_ = 0;
    std::string last_hint_;             ///< 最近一次操作结果
};

/**
 * @brief 端点表在给定块高内能画的数据行数（纯函数）
 *
 * 几何按 primitives.md 第 4.4 节：外框高 = row_count + 1、内容行从 y+1 起，
 * 故内容行数 = 块高 - 2；扣除 1 行表头即数据行数 = 块高 - 3。
 * 不足 4 行（画不出表头加一条数据）返回 0。
 */
int tui_server_table_rows(int block_height);

/// 键位分派（纯函数，无副作用，直接单测）
TuiServerAction tui_server_action(int key);

/**
 * @brief 页面布局（纯函数）
 *
 * 顺序：状态 2 行 -> 端点表（最多 9 行，可画数据行不少于 1 才占位，且至少
 * 给日志留 3 行）-> 其余全给 Server Logs。端点表还需要宽度 >= kMinTableWidth，
 * 宽度不足时把空间并给日志。
 */
TuiServerLayout tui_server_layout(const ui::terminal::rect& bounds);

/// 端点表块最小可用宽度（列宽 4 + 路径 10 + 鉴权 7 + 边框与间隔 4）
constexpr int kMinServerTableWidth = 25;
/// 端点表块最大高度（表头 + 分隔空行 + 6 条端点 + 上下边框）
constexpr int kMaxServerTableHeight = 9;

/// 探活结论的人读标签（纯函数）
std::string tui_server_probe_label(health_probe_result result);

/// 状态行文案（纯函数）：后端地址 + 探活标签与原因 + ctl 读取结果
std::string tui_server_status_line(std::uint16_t port,
                                   const health_probe_report& probe, bool ctl_ok,
                                   const std::string& ctl_detail);

/// 只读状态快照（测试与展示用）
TuiServerViewState tui_server_view();

/// 日志行副本（测试断言用；带时间戳前缀）
std::vector<std::string> tui_server_logs();

/**
 * @brief 复位页面状态（测试专用）
 *
 * 清空日志、探活与 ctl 快照。仅在没有在途操作时调用（测试环境 port = 0，
 * 永不产生在途操作）。
 */
void tui_server_reset();

} // namespace lingshu