/**
 * @file tui_page_chat.h
 * @brief 对话页（Chat，T7）的协议纯函数、布局与键位分派
 *
 * 页面本体在 tui_page_chat.cpp（静态自注册，接入步骤见 tui.md 第 8 章）；
 * 本头只放可单测的纯函数与只读状态查询：请求体组装、SSE 载荷分类与正文
 * 增量抽取、模型清单解析、历史裁剪、max_tokens 推导、页面布局、键位分派。
 * 网络、线程与控件都不进本头。
 *
 * 协议口径以 docs/开发手册/examples/灵枢/v1_api.md 为准（POST
 * /lingshu/v1/chat/completions、stream:true、SSE 事件映射）；载荷分类与
 * roles/run_chat.cpp 同口径，但那份实现是该文件内的静态函数，本页不跨模块
 * 引用它，避免 TUI 页依赖 --run 的交互循环。
 */

#pragma once

#include <cstddef>
#include <map>
#include <string>
#include <utility>
#include <vector>

#include "UI/Terminal/types.h"

namespace lingshu {

/// 对话消息（请求体 messages 元素）
struct TuiChatMessage {
    std::string role;     ///< user / assistant
    std::string content;
};

/// SSE data 载荷分类（v1_api.md 第 5 章事件映射的客户端侧判定）
enum class TuiChatPayloadKind {
    delta,   ///< 带 choices 数组：正文增量
    error,   ///< JSON 字符串 / 带 error 字段对象 / 裸文本：后端错误
    ignore   ///< [DONE]、空载荷与其它无害对象
};

/// 正文增量抽取结果（reasoning 折叠不显示，stop 只记录不作结束判定）
struct TuiChatDelta {
    std::string content;
    std::string reasoning;
    bool stop = false;
};

/// 消息流逻辑行级别（分级渲染的配色与前缀依据）
enum class TuiChatLineLevel {
    user,       ///< 用户消息
    assistant,  ///< 助手回复（流式追加）
    error,      ///< 错误与失败提示
    info        ///< 系统提示（探活、模型清单等）
};

/// 消息流逻辑行
struct TuiChatLine {
    std::string text;
    TuiChatLineLevel level = TuiChatLineLevel::info;
};

/// 页面布局（bounds 为页内容区内区，已扣边框；按对话界面ui构型三栏布置）
struct TuiChatLayout {
    ui::terminal::rect model_nav_{};    ///< 模型导航栏（含边框，第二列）
    ui::terminal::rect model_info_{};   ///< 模型具体信息（含边框，右区顶部）
    ui::terminal::rect dialog_{};       ///< 对话框（含边框，右区中部）
    ui::terminal::rect input_{};        ///< 输入框（含边框，右区底部）
    ui::terminal::rect header_{};       ///< 模型具体信息内区（1 行：模型与状态）
    ui::terminal::rect transcript_{};   ///< 对话框内区（消息流滚动区）
};

/// 键位分派（on_key 判定表；ignore 表示不消费，交 tui_route_key 全局兜底）
enum class TuiChatKeyAction {
    ignore,        ///< Esc / Tab / Ctrl+C / 全局切页键 / 鼠标折键
    edit,          ///< 交页内文本输入框（含 Ctrl+V 粘贴）
    send,          ///< 回车：发送草稿
    scroll_up,     ///< PageUp / 上方向键：消息流上翻
    scroll_down,   ///< PageDown / 下方向键：消息流下翻
    model_prev,    ///< Ctrl+P：上一个模型
    model_next,    ///< Ctrl+N：下一个模型
    model_refresh  ///< Ctrl+R：重新拉取模型清单
};

/// 只读状态快照（测试与状态展示用；内部加锁复制）
struct TuiChatViewState {
    bool busy_ = false;              ///< 是否有在途请求
    std::string draft_;              ///< 输入框当前文本
    std::string model_;              ///< 当前模型名（空串 = 尚无可用模型）
    int model_index_ = 0;            ///< 当前模型下标
    int model_count_ = 0;            ///< 模型清单条数
    int line_count_ = 0;             ///< 消息流行数
    int scroll_ = 0;                 ///< 距底部行数（0 = 贴底）
    std::string model_note_;         ///< 模型清单获取状态说明
};

/**
 * @brief 组装 POST /lingshu/v1/chat/completions 请求体（纯函数）
 *
 * 形如 {"model":...,"messages":[...],"stream":true,"max_tokens":N,
 * "chat_template_kwargs":{"enable_thinking":false}}，与 --run 同口径。
 */
std::string tui_chat_build_body(const std::string& model,
                                const std::vector<TuiChatMessage>& messages,
                                int max_tokens);

/// 分类一个 SSE data 载荷（纯函数；解析异常一律不抛，按裸文本错误报出）
TuiChatPayloadKind tui_chat_classify_payload(const std::string& raw,
                                             std::string& error_text);

/// 抽取正文增量（纯函数；字段缺失或结构不符一律回空值，不抛出）
TuiChatDelta tui_chat_extract_delta(const std::string& raw);

/// 历史裁剪（纯函数）：先按轮数砍最旧轮，再按字符预算砍最旧轮
void tui_chat_trim_history(std::vector<std::pair<std::string, std::string>>& history,
                           std::size_t max_turns, std::size_t budget_chars);

/// max_tokens 推导（纯函数，与 --run 同口径）：context_length / 2 钳到 [256, 1024]
int tui_chat_max_tokens(const std::map<std::string, std::string>& params);

/// 页面布局（纯函数）：1 行页头 + 输入框 3 行（放不下时省略）+ 其余给消息流
TuiChatLayout tui_chat_layout(const ui::terminal::rect& bounds);

/// 键位分派（纯函数，无副作用，直接单测）
TuiChatKeyAction tui_chat_key_action(int key);

/// 把指定模型设为对话页当前模型（供模型库「应用于对话」调用；已存在则直接选中）
void tui_chat_select_model(const std::string& model);

/// 只读状态快照（测试与展示用）
TuiChatViewState tui_chat_view();

/// 消息流逻辑行副本（测试断言用）
std::vector<TuiChatLine> tui_chat_lines();

/**
 * @brief 复位页面状态（测试专用）
 *
 * 清空消息流、历史、模型清单与滚动位，输入框文本一并清空。仅在没有在途
 * 请求时调用（测试环境 port = 0，永不产生在途请求）。
 */
void tui_chat_reset();

} // namespace lingshu
