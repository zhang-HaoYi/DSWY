/// @file test_lingshu_tui_server_chat.cpp
/// @brief T7：模型服务页与对话页的协议纯函数、布局与键位分派
///        （debug::test 框架）
///
/// 覆盖质量门：
/// - 协议交互纯逻辑：v1 请求体组装、SSE 载荷分类与正文增量抽取、模型清单解析、
///   历史裁剪、max_tokens 推导（对话页）；端点表数据（模型服务页）
/// - 页面布局纯函数：页头 / 消息流 / 输入框与状态 / 端点表 / 日志三段分配，
///   含退化高度与窄宽度（端点表放不下时空间并给日志）
/// - 键位分派：回车发送、编辑与翻页、Ctrl+P/N/R 页内快捷键；Esc / Tab /
///   Ctrl+C / 全局切页键 Ctrl+T/B/L/G/O/D 一律不消费（交全局兜底）；对话页
///   数字键按文本消费（写进输入框），切页需先 Esc 或 Tab 回导航
///   （tui.md 第 12.2 节已知限制）
/// - 折行与滚动窗口：中英文混排折行、显式换行、滚动起点钳制
/// - 离线不崩溃：port = 0 时两页 draw 可在内存画布上跑通，发送与操作按
///   既有探活口径给出人读原因，不产生任何网络请求与线程
///
/// 真实对话往返与启停操作归人工验收（需真实后端与控制台），见 tui.md 第 12.3 节（八行清单）。

#include <debug/test.hpp>

#include <map>
#include <string>
#include <utility>
#include <vector>

#include "UI/Terminal/canvas.h"
#include "UI/Terminal/terminal_ui.h"
#include "ui/lingshu_tui_pages.h"
#include "ui/tui_page_chat.h"
#include "ui/tui_page_common.h"
#include "ui/tui_page_model_server.h"

namespace {

namespace lsh = lingshu;
namespace uterm = ui::terminal;

using lsh::TuiChatKeyAction;
using lsh::TuiChatLineLevel;
using lsh::TuiChatPayloadKind;
using lsh::TuiPageId;
using lsh::TuiServerAction;

constexpr int kKeyUp = 0x0100;
constexpr int kKeyDown = 0x0101;
constexpr int kKeyPageUp = 0x0107;
constexpr int kKeyPageDown = 0x0108;
constexpr int kKeyDelete = 0x0104;
constexpr int kKeyLeft = 0x0102;
constexpr int kKeyRight = 0x0103;
constexpr int kEscapeKey = 27;
constexpr int kTabKey = 9;
constexpr int kEnterKey = '\r';
constexpr int kBackspaceKey = '\b';
constexpr int kMouseWheelUpKey = 0x0301;

int ctrl(char letter) {
    return uterm::terminal_ui_manager::ctrl_key(letter);
}

} // namespace

// ===== 共用纯函数：折行与滚动窗口 =====

DEBUG_TEST(lingshu_tui_server_chat, wrap_by_display_width) {
    const std::vector<std::string> ascii = lsh::tui_page_wrap("abcdef", 3);
    DEBUG_EXPECT_EQ(static_cast<int>(ascii.size()), 2);
    DEBUG_EXPECT_TRUE(ascii[0] == "abc");
    DEBUG_EXPECT_TRUE(ascii[1] == "def");

    // 中文按两格宽度折行
    const std::vector<std::string> wide = lsh::tui_page_wrap("中文测试", 4);
    DEBUG_EXPECT_EQ(static_cast<int>(wide.size()), 2);
    DEBUG_EXPECT_TRUE(wide[0] == "中文");
    DEBUG_EXPECT_TRUE(wide[1] == "测试");

    // 显式换行与空行保留
    const std::vector<std::string> multi = lsh::tui_page_wrap("a\n\nbb", 10);
    DEBUG_EXPECT_EQ(static_cast<int>(multi.size()), 3);
    DEBUG_EXPECT_TRUE(multi[0] == "a");
    DEBUG_EXPECT_TRUE(multi[1].empty());
    DEBUG_EXPECT_TRUE(multi[2] == "bb");

    // 空文本产出一行空串；宽度非正原样返回单行
    DEBUG_EXPECT_EQ(static_cast<int>(lsh::tui_page_wrap("", 5).size()), 1);
    const std::vector<std::string> raw = lsh::tui_page_wrap("abc", 0);
    DEBUG_EXPECT_EQ(static_cast<int>(raw.size()), 1);
    DEBUG_EXPECT_TRUE(raw[0] == "abc");
}

DEBUG_TEST(lingshu_tui_server_chat, window_start_clamps_scroll) {
    DEBUG_EXPECT_EQ(lsh::tui_page_window_start(10, 4, 0), 6);
    DEBUG_EXPECT_EQ(lsh::tui_page_window_start(10, 4, 3), 3);
    DEBUG_EXPECT_EQ(lsh::tui_page_window_start(10, 4, 99), 0);
    DEBUG_EXPECT_EQ(lsh::tui_page_window_start(10, 4, -5), 6);
    DEBUG_EXPECT_EQ(lsh::tui_page_window_start(3, 4, 0), 0);
    DEBUG_EXPECT_EQ(lsh::tui_page_window_start(0, 4, 0), 0);
    DEBUG_EXPECT_EQ(lsh::tui_page_window_start(10, 0, 2), 0);
}

DEBUG_TEST(lingshu_tui_server_chat, parse_model_names_from_command_data) {
    const std::vector<std::string> names = lsh::tui_page_parse_model_names(
        "{\"models\":[\"a/b\",\"c\"]}");
    DEBUG_EXPECT_EQ(static_cast<int>(names.size()), 2);
    DEBUG_EXPECT_TRUE(names[0] == "a/b");
    DEBUG_EXPECT_TRUE(names[1] == "c");

    // 缺键、类型不符、非法 JSON 一律回空清单
    DEBUG_EXPECT_TRUE(lsh::tui_page_parse_model_names("{}").empty());
    DEBUG_EXPECT_TRUE(lsh::tui_page_parse_model_names("[]").empty());
    DEBUG_EXPECT_TRUE(lsh::tui_page_parse_model_names("not json").empty());
    const std::vector<std::string> mixed =
        lsh::tui_page_parse_model_names("{\"models\":[1,\"x\",null]}");
    DEBUG_EXPECT_EQ(static_cast<int>(mixed.size()), 1);
    DEBUG_EXPECT_TRUE(mixed[0] == "x");
}

// ===== 对话页：协议纯函数 =====

DEBUG_TEST(lingshu_tui_server_chat, chat_build_body_matches_v1_contract) {
    std::vector<lsh::TuiChatMessage> messages;
    messages.push_back(lsh::TuiChatMessage{"user", "你好"});
    messages.push_back(lsh::TuiChatMessage{"assistant", "在"});
    messages.push_back(lsh::TuiChatMessage{"user", "再来一轮"});

    const std::string body = lsh::tui_chat_build_body("发布者/模型", messages, 512);
    const parser::json::json_value root = parser::json::json_value::parse(body);
    DEBUG_EXPECT_TRUE(root.is_object());
    DEBUG_EXPECT_TRUE(root["model"].is_string());
    DEBUG_EXPECT_TRUE(root["model"].as_string() == "发布者/模型");
    DEBUG_EXPECT_TRUE(root["stream"].is_boolean());
    DEBUG_EXPECT_TRUE(!root["stream"].is_number() || root["stream"].as_int() != 0);
    DEBUG_EXPECT_EQ(root["max_tokens"].as_int(), 512);
    DEBUG_EXPECT_TRUE(root["messages"].is_array());
    DEBUG_EXPECT_EQ(static_cast<int>(root["messages"].size()), 3);
    DEBUG_EXPECT_TRUE(root["messages"][static_cast<std::size_t>(0)]["role"].as_string() == "user");
    DEBUG_EXPECT_TRUE(root["messages"][static_cast<std::size_t>(1)]["role"].as_string() == "assistant");
    DEBUG_EXPECT_TRUE(root["messages"][static_cast<std::size_t>(2)]["content"].as_string() == "再来一轮");
    DEBUG_EXPECT_TRUE(
        root["chat_template_kwargs"]["enable_thinking"].is_boolean());
}

DEBUG_TEST(lingshu_tui_server_chat, chat_classify_sse_payload) {
    std::string error_text;
    DEBUG_EXPECT_TRUE(lsh::tui_chat_classify_payload(
        "{\"choices\":[{\"delta\":{\"content\":\"你\"}}]}", error_text) ==
                      TuiChatPayloadKind::delta);
    DEBUG_EXPECT_TRUE(error_text.empty());

    DEBUG_EXPECT_TRUE(lsh::tui_chat_classify_payload("\"未授权\"", error_text) ==
                      TuiChatPayloadKind::error);
    DEBUG_EXPECT_TRUE(error_text == "未授权");

    DEBUG_EXPECT_TRUE(lsh::tui_chat_classify_payload(
        "{\"error\":\"闸门拒绝\"}", error_text) == TuiChatPayloadKind::error);
    DEBUG_EXPECT_TRUE(error_text == "闸门拒绝");

    DEBUG_EXPECT_TRUE(lsh::tui_chat_classify_payload("裸文本错误", error_text) ==
                      TuiChatPayloadKind::error);
    DEBUG_EXPECT_TRUE(lsh::tui_chat_classify_payload("[DONE]", error_text) ==
                      TuiChatPayloadKind::ignore);
    DEBUG_EXPECT_TRUE(lsh::tui_chat_classify_payload("   ", error_text) ==
                      TuiChatPayloadKind::ignore);
    DEBUG_EXPECT_TRUE(lsh::tui_chat_classify_payload(
        "{\"usage\":{\"total_tokens\":3}}", error_text) ==
                      TuiChatPayloadKind::ignore);
}

DEBUG_TEST(lingshu_tui_server_chat, chat_extract_delta) {
    const lsh::TuiChatDelta delta = lsh::tui_chat_extract_delta(
        "{\"choices\":[{\"delta\":{\"content\":\"你\"},"
        "\"finish_reason\":null}]}");
    DEBUG_EXPECT_TRUE(delta.content == "你");
    DEBUG_EXPECT_TRUE(delta.reasoning.empty());
    DEBUG_EXPECT_TRUE(!delta.stop);

    const lsh::TuiChatDelta reasoning = lsh::tui_chat_extract_delta(
        "{\"choices\":[{\"delta\":{\"reasoning_content\":\"想\"},"
        "\"finish_reason\":\"stop\"}]}");
    DEBUG_EXPECT_TRUE(reasoning.content.empty());
    DEBUG_EXPECT_TRUE(reasoning.reasoning == "想");
    DEBUG_EXPECT_TRUE(reasoning.stop);

    // 结构不符一律回空值，不抛出
    DEBUG_EXPECT_TRUE(lsh::tui_chat_extract_delta("[]").content.empty());
    DEBUG_EXPECT_TRUE(lsh::tui_chat_extract_delta("nope").content.empty());
    DEBUG_EXPECT_TRUE(lsh::tui_chat_extract_delta("{\"choices\":[]").content.empty());
}

DEBUG_TEST(lingshu_tui_server_chat, chat_trim_history_by_turns_then_chars) {
    std::vector<std::pair<std::string, std::string>> history;
    for (int i = 0; i < 5; ++i) {
        history.push_back(std::make_pair("q" + std::to_string(i),
                                         "a" + std::to_string(i)));
    }
    lsh::tui_chat_trim_history(history, 3, 1000);
    DEBUG_EXPECT_EQ(static_cast<int>(history.size()), 3);
    DEBUG_EXPECT_TRUE(history[0].first == "q2");

    // 轮数已达标时按字符预算继续砍最旧轮
    lsh::tui_chat_trim_history(history, 3, 4);
    DEBUG_EXPECT_TRUE(static_cast<int>(history.size()) < 3);
    DEBUG_EXPECT_TRUE(history.empty() ||
                      history.back().first == "q4");

    std::vector<std::pair<std::string, std::string>> kept;
    kept.push_back(std::make_pair("q", "a"));
    lsh::tui_chat_trim_history(kept, 8, 100);
    DEBUG_EXPECT_EQ(static_cast<int>(kept.size()), 1);
}

DEBUG_TEST(lingshu_tui_server_chat, chat_max_tokens_follows_context_length) {
    DEBUG_EXPECT_EQ(lsh::tui_chat_max_tokens({}), 1024);
    DEBUG_EXPECT_EQ(lsh::tui_chat_max_tokens({{"context_length", "512"}}), 256);
    DEBUG_EXPECT_EQ(lsh::tui_chat_max_tokens({{"context_length", "1024"}}), 512);
    DEBUG_EXPECT_EQ(lsh::tui_chat_max_tokens({{"context_length", "400"}}), 1024);
    DEBUG_EXPECT_EQ(lsh::tui_chat_max_tokens({{"context_length", "abc"}}), 1024);
    DEBUG_EXPECT_EQ(lsh::tui_chat_max_tokens({{"context_length", "999999"}}), 1024);
}

// ===== 对话页：布局与键位 =====

DEBUG_TEST(lingshu_tui_server_chat, chat_layout_allocates_header_stream_input) {
    // 对话界面ui构型：导航栏 | 模型导航栏 | 右区（模型具体信息 / 对话框 / 输入框）
    const lsh::TuiChatLayout tall = lsh::tui_chat_layout({0, 0, 60, 20});
    DEBUG_EXPECT_EQ(tall.model_nav_.x, 0);
    DEBUG_EXPECT_EQ(tall.model_nav_.width, 13);
    DEBUG_EXPECT_EQ(tall.model_nav_.height, 20);
    DEBUG_EXPECT_EQ(tall.model_info_.x, 14);
    DEBUG_EXPECT_EQ(tall.model_info_.y, 0);
    DEBUG_EXPECT_EQ(tall.model_info_.height, 3);
    DEBUG_EXPECT_EQ(tall.header_.height, 1);
    DEBUG_EXPECT_EQ(tall.dialog_.x, 14);
    DEBUG_EXPECT_EQ(tall.dialog_.y, 3);
    DEBUG_EXPECT_EQ(tall.dialog_.height, 12);
    DEBUG_EXPECT_EQ(tall.transcript_.height, 10);
    DEBUG_EXPECT_EQ(tall.input_.x, 14);
    DEBUG_EXPECT_EQ(tall.input_.y, 15);
    DEBUG_EXPECT_EQ(tall.input_.height, 5);

    // 高度不够放输入框时整块让给对话框
    const lsh::TuiChatLayout short_view = lsh::tui_chat_layout({0, 0, 60, 7});
    DEBUG_EXPECT_EQ(short_view.model_info_.height, 3);
    DEBUG_EXPECT_EQ(short_view.dialog_.height, 4);
    DEBUG_EXPECT_EQ(short_view.transcript_.height, 2);
    DEBUG_EXPECT_TRUE(short_view.input_.is_empty());

    // 高度不足 5 行：不画三框，等 resize
    const lsh::TuiChatLayout tiny = lsh::tui_chat_layout({0, 0, 60, 1});
    DEBUG_EXPECT_TRUE(tiny.header_.is_empty());
    DEBUG_EXPECT_TRUE(tiny.transcript_.is_empty());
    DEBUG_EXPECT_TRUE(tiny.input_.is_empty());

    // 空 bounds 全空
    const lsh::TuiChatLayout none = lsh::tui_chat_layout({});
    DEBUG_EXPECT_TRUE(none.header_.is_empty());
    DEBUG_EXPECT_TRUE(none.transcript_.is_empty());
    DEBUG_EXPECT_TRUE(none.input_.is_empty());
}

DEBUG_TEST(lingshu_tui_server_chat, chat_key_action_dispatch) {
    DEBUG_EXPECT_TRUE(lsh::tui_chat_key_action(kEnterKey) == TuiChatKeyAction::send);
    DEBUG_EXPECT_TRUE(lsh::tui_chat_key_action(kBackspaceKey) == TuiChatKeyAction::edit);
    DEBUG_EXPECT_TRUE(lsh::tui_chat_key_action(kKeyDelete) == TuiChatKeyAction::edit);
    DEBUG_EXPECT_TRUE(lsh::tui_chat_key_action(kKeyLeft) == TuiChatKeyAction::edit);
    DEBUG_EXPECT_TRUE(lsh::tui_chat_key_action(kKeyRight) == TuiChatKeyAction::edit);
    DEBUG_EXPECT_TRUE(lsh::tui_chat_key_action('a') == TuiChatKeyAction::edit);
    DEBUG_EXPECT_TRUE(lsh::tui_chat_key_action(0x4E2D) == TuiChatKeyAction::edit);
    DEBUG_EXPECT_TRUE(lsh::tui_chat_key_action(
                          uterm::terminal_ui_manager::kPasteKey) ==
                      TuiChatKeyAction::edit);
    DEBUG_EXPECT_TRUE(lsh::tui_chat_key_action(kKeyPageUp) == TuiChatKeyAction::scroll_up);
    DEBUG_EXPECT_TRUE(lsh::tui_chat_key_action(kKeyUp) == TuiChatKeyAction::scroll_up);
    DEBUG_EXPECT_TRUE(lsh::tui_chat_key_action(kKeyPageDown) ==
                      TuiChatKeyAction::scroll_down);
    DEBUG_EXPECT_TRUE(lsh::tui_chat_key_action(kKeyDown) ==
                      TuiChatKeyAction::scroll_down);
    DEBUG_EXPECT_TRUE(lsh::tui_chat_key_action(ctrl('P')) == TuiChatKeyAction::model_prev);
    DEBUG_EXPECT_TRUE(lsh::tui_chat_key_action(ctrl('N')) == TuiChatKeyAction::model_next);
    DEBUG_EXPECT_TRUE(lsh::tui_chat_key_action(ctrl('R')) ==
                      TuiChatKeyAction::model_refresh);

    // 全局键与控制字节一律不消费（交 tui_route_key 兜底）
    DEBUG_EXPECT_TRUE(lsh::tui_chat_key_action(kEscapeKey) == TuiChatKeyAction::ignore);
    DEBUG_EXPECT_TRUE(lsh::tui_chat_key_action(kTabKey) == TuiChatKeyAction::ignore);
    DEBUG_EXPECT_TRUE(lsh::tui_chat_key_action(ctrl('C')) == TuiChatKeyAction::ignore);
    DEBUG_EXPECT_TRUE(lsh::tui_chat_key_action(ctrl('T')) == TuiChatKeyAction::ignore);
    DEBUG_EXPECT_TRUE(lsh::tui_chat_key_action(ctrl('B')) == TuiChatKeyAction::ignore);
    DEBUG_EXPECT_TRUE(lsh::tui_chat_key_action(ctrl('L')) == TuiChatKeyAction::ignore);
    DEBUG_EXPECT_TRUE(lsh::tui_chat_key_action(ctrl('G')) == TuiChatKeyAction::ignore);
    DEBUG_EXPECT_TRUE(lsh::tui_chat_key_action(ctrl('O')) == TuiChatKeyAction::ignore);
    DEBUG_EXPECT_TRUE(lsh::tui_chat_key_action(ctrl('D')) == TuiChatKeyAction::ignore);
    DEBUG_EXPECT_TRUE(lsh::tui_chat_key_action(ctrl('H')) == TuiChatKeyAction::ignore);
    DEBUG_EXPECT_TRUE(lsh::tui_chat_key_action(ctrl('I')) == TuiChatKeyAction::ignore);
    DEBUG_EXPECT_TRUE(lsh::tui_chat_key_action(ctrl('J')) == TuiChatKeyAction::ignore);
    DEBUG_EXPECT_TRUE(lsh::tui_chat_key_action(ctrl('M')) == TuiChatKeyAction::ignore);
    DEBUG_EXPECT_TRUE(lsh::tui_chat_key_action(kMouseWheelUpKey) ==
                      TuiChatKeyAction::ignore);
}

// ===== 模型服务页：端点、布局与键位 =====

DEBUG_TEST(lingshu_tui_server_chat, server_endpoint_rows_cover_core_surface) {
    const std::vector<lsh::TuiServerEndpointRow>& rows =
        lsh::tui_server_endpoint_rows();
    DEBUG_EXPECT_EQ(static_cast<int>(rows.size()), 6);

    bool has_health = false;
    bool has_command = false;
    bool has_task = false;
    bool has_shutdown = false;
    bool has_chat = false;
    for (const lsh::TuiServerEndpointRow& row : rows) {
        has_health = has_health || (row.method_ == "GET" && row.path_ == "/health");
        has_command = has_command || row.path_ == "/api/command";
        has_task = has_task || row.path_ == "/api/task";
        has_shutdown = has_shutdown || row.path_ == "/admin/shutdown";
        has_chat = has_chat || row.path_ == "/lingshu/v1/chat/completions";
    }
    DEBUG_EXPECT_TRUE(has_health);
    DEBUG_EXPECT_TRUE(has_command);
    DEBUG_EXPECT_TRUE(has_task);
    DEBUG_EXPECT_TRUE(has_shutdown);
    DEBUG_EXPECT_TRUE(has_chat);
}

DEBUG_TEST(lingshu_tui_server_chat, server_table_rows_follow_block_height) {
    DEBUG_EXPECT_EQ(lsh::tui_server_table_rows(9), 6);
    DEBUG_EXPECT_EQ(lsh::tui_server_table_rows(8), 5);
    DEBUG_EXPECT_EQ(lsh::tui_server_table_rows(4), 1);
    DEBUG_EXPECT_EQ(lsh::tui_server_table_rows(3), 0);
    DEBUG_EXPECT_EQ(lsh::tui_server_table_rows(0), 0);
    DEBUG_EXPECT_EQ(lsh::tui_server_table_rows(-4), 0);
}

DEBUG_TEST(lingshu_tui_server_chat, server_action_dispatch) {
    DEBUG_EXPECT_TRUE(lsh::tui_server_action('r') == TuiServerAction::refresh);
    DEBUG_EXPECT_TRUE(lsh::tui_server_action('R') == TuiServerAction::refresh);
    DEBUG_EXPECT_TRUE(lsh::tui_server_action('s') == TuiServerAction::start);
    DEBUG_EXPECT_TRUE(lsh::tui_server_action('S') == TuiServerAction::start);
    DEBUG_EXPECT_TRUE(lsh::tui_server_action('x') == TuiServerAction::stop);
    DEBUG_EXPECT_TRUE(lsh::tui_server_action('X') == TuiServerAction::stop);
    DEBUG_EXPECT_TRUE(lsh::tui_server_action('c') == TuiServerAction::command);
    DEBUG_EXPECT_TRUE(lsh::tui_server_action('C') == TuiServerAction::command);
    DEBUG_EXPECT_TRUE(lsh::tui_server_action(kKeyUp) == TuiServerAction::scroll_up);
    DEBUG_EXPECT_TRUE(lsh::tui_server_action(kKeyPageUp) == TuiServerAction::scroll_up);
    DEBUG_EXPECT_TRUE(lsh::tui_server_action(kKeyDown) == TuiServerAction::scroll_down);
    DEBUG_EXPECT_TRUE(lsh::tui_server_action(kKeyPageDown) ==
                      TuiServerAction::scroll_down);

    // 数字切页键、全局 Ctrl 切页键与控制字节一律不消费
    DEBUG_EXPECT_TRUE(lsh::tui_server_action('1') == TuiServerAction::none);
    DEBUG_EXPECT_TRUE(lsh::tui_server_action('5') == TuiServerAction::none);
    DEBUG_EXPECT_TRUE(lsh::tui_server_action(ctrl('T')) == TuiServerAction::none);
    DEBUG_EXPECT_TRUE(lsh::tui_server_action(ctrl('B')) == TuiServerAction::none);
    DEBUG_EXPECT_TRUE(lsh::tui_server_action(ctrl('D')) == TuiServerAction::none);
    DEBUG_EXPECT_TRUE(lsh::tui_server_action(ctrl('C')) == TuiServerAction::none);
    DEBUG_EXPECT_TRUE(lsh::tui_server_action(kEscapeKey) == TuiServerAction::none);
    DEBUG_EXPECT_TRUE(lsh::tui_server_action(kTabKey) == TuiServerAction::none);
    DEBUG_EXPECT_TRUE(lsh::tui_server_action('q') == TuiServerAction::none);
}

DEBUG_TEST(lingshu_tui_server_chat, server_layout_splits_status_table_logs) {
    const lsh::TuiServerLayout tall = lsh::tui_server_layout({0, 0, 60, 20});
    DEBUG_EXPECT_EQ(tall.status_.height, 2);
    DEBUG_EXPECT_EQ(tall.endpoints_.y, 2);
    DEBUG_EXPECT_EQ(tall.endpoints_.height, 9);
    DEBUG_EXPECT_EQ(lsh::tui_server_table_rows(tall.endpoints_.height), 6);
    DEBUG_EXPECT_EQ(tall.logs_.y, 11);
    DEBUG_EXPECT_EQ(tall.logs_.height, 9);

    // 中等高度：端点表让位，日志至少留 3 行
    const lsh::TuiServerLayout mid = lsh::tui_server_layout({0, 0, 60, 10});
    DEBUG_EXPECT_EQ(mid.endpoints_.height, 5);
    DEBUG_EXPECT_EQ(lsh::tui_server_table_rows(mid.endpoints_.height), 2);
    DEBUG_EXPECT_EQ(mid.logs_.height, 3);

    // 高度不足画不出数据行时整块给日志
    const lsh::TuiServerLayout low = lsh::tui_server_layout({0, 0, 60, 8});
    DEBUG_EXPECT_TRUE(low.endpoints_.is_empty());
    DEBUG_EXPECT_EQ(low.logs_.height, 6);

    // 窄宽度放不下端点表：空间并给日志
    const lsh::TuiServerLayout narrow = lsh::tui_server_layout({0, 0, 20, 20});
    DEBUG_EXPECT_TRUE(narrow.endpoints_.is_empty());
    DEBUG_EXPECT_EQ(narrow.logs_.height, 18);

    // 只有一行时只画状态行
    const lsh::TuiServerLayout tiny = lsh::tui_server_layout({0, 0, 60, 1});
    DEBUG_EXPECT_EQ(tiny.status_.height, 1);
    DEBUG_EXPECT_TRUE(tiny.endpoints_.is_empty());
    DEBUG_EXPECT_TRUE(tiny.logs_.is_empty());
}

DEBUG_TEST(lingshu_tui_server_chat, server_probe_label_and_status_line) {
    DEBUG_EXPECT_TRUE(lsh::tui_server_probe_label(
                          lsh::health_probe_result::healthy) == "健康");
    DEBUG_EXPECT_TRUE(lsh::tui_server_probe_label(lsh::health_probe_result::wrong) ==
                      "契约不符");
    DEBUG_EXPECT_TRUE(lsh::tui_server_probe_label(
                          lsh::health_probe_result::unreachable) == "不可达");

    lsh::health_probe_report probe;
    probe.result = lsh::health_probe_result::healthy;
    probe.detail = "200 + status=ok, service=lingshu";
    const std::string line =
        lsh::tui_server_status_line(8765, probe, true, "pid=42 port=8765");
    DEBUG_EXPECT_TRUE(line.find("127.0.0.1:8765") != std::string::npos);
    DEBUG_EXPECT_TRUE(line.find("探活:健康") != std::string::npos);
    DEBUG_EXPECT_TRUE(line.find("service=lingshu") != std::string::npos);
    DEBUG_EXPECT_TRUE(line.find("ctl:就绪") != std::string::npos);
    DEBUG_EXPECT_TRUE(line.find("pid=42") != std::string::npos);

    lsh::health_probe_report down;
    down.result = lsh::health_probe_result::unreachable;
    down.detail = "无响应（连接失败或被拒绝）";
    const std::string offline = lsh::tui_server_status_line(9000, down, false, "");
    DEBUG_EXPECT_TRUE(offline.find("探活:不可达") != std::string::npos);
    DEBUG_EXPECT_TRUE(offline.find("ctl:不可用") != std::string::npos);
}

// ===== 离线集成：注册表、绘制与按键（port = 0，零网络零线程） =====

DEBUG_TEST(lingshu_tui_server_chat, both_pages_registered_and_draw_offline) {
    lsh::tui_chat_reset();
    lsh::tui_server_reset();

    const lsh::TuiPageDef* chat = lsh::tui_get_page(TuiPageId::chat);
    const lsh::TuiPageDef* server = lsh::tui_get_page(TuiPageId::model_server);
    DEBUG_EXPECT_TRUE(chat != nullptr);
    DEBUG_EXPECT_TRUE(server != nullptr);
    DEBUG_EXPECT_TRUE(static_cast<bool>(chat->draw_));
    DEBUG_EXPECT_TRUE(static_cast<bool>(chat->on_key_));
    DEBUG_EXPECT_TRUE(static_cast<bool>(server->draw_));
    DEBUG_EXPECT_TRUE(static_cast<bool>(server->on_key_));
    DEBUG_EXPECT_TRUE(chat->focusable_);
    DEBUG_EXPECT_TRUE(server->focusable_);
    DEBUG_EXPECT_TRUE(chat->title_ == "对话");
    DEBUG_EXPECT_TRUE(server->title_ == "模型服务");

    lsh::TuiContext ctx;
    ctx.exe_dir_ = "";
    ctx.port_ = 0;
    uterm::canvas cvs(60, 20, uterm::colors::opencode::bg);
    chat->draw_(cvs, ctx, uterm::rect{0, 0, 60, 20}, true);
    server->draw_(cvs, ctx, uterm::rect{0, 0, 60, 20}, true);

    const lsh::TuiChatViewState chat_view = lsh::tui_chat_view();
    DEBUG_EXPECT_TRUE(!chat_view.busy_);
    DEBUG_EXPECT_TRUE(chat_view.model_note_.find("port=0") != std::string::npos);

    const lsh::TuiServerViewState server_view = lsh::tui_server_view();
    DEBUG_EXPECT_TRUE(server_view.initialized_);
    DEBUG_EXPECT_TRUE(!server_view.busy_);
    DEBUG_EXPECT_EQ(server_view.log_count_, 1);
}

DEBUG_TEST(lingshu_tui_server_chat, chat_page_offline_send_reports_probe_wording) {
    lsh::tui_chat_reset();
    const lsh::TuiContext ctx{};
    const uterm::rect bounds{0, 0, 60, 20};
    const lsh::TuiPageDef* page = lsh::tui_get_page(TuiPageId::chat);
    DEBUG_EXPECT_TRUE(page != nullptr);

    uterm::canvas cvs(60, 20, uterm::colors::opencode::bg);
    page->draw_(cvs, ctx, bounds, true);

    DEBUG_EXPECT_TRUE(page->on_key_('h', ctx, bounds, true));
    DEBUG_EXPECT_TRUE(page->on_key_('i', ctx, bounds, true));
    DEBUG_EXPECT_TRUE(lsh::tui_chat_view().draft_ == "hi");

    // 回车走输入框回车回调；port = 0 不起线程，按既有口径给人读原因
    DEBUG_EXPECT_TRUE(page->on_key_(kEnterKey, ctx, bounds, true));
    const std::vector<lsh::TuiChatLine> lines = lsh::tui_chat_lines();
    DEBUG_EXPECT_EQ(static_cast<int>(lines.size()), 2);
    DEBUG_EXPECT_TRUE(lines[0].level == TuiChatLineLevel::user);
    DEBUG_EXPECT_TRUE(lines[0].text == "hi");
    DEBUG_EXPECT_TRUE(lines[1].level == TuiChatLineLevel::error);
    DEBUG_EXPECT_TRUE(lines[1].text.find("端口未就绪") != std::string::npos);
    DEBUG_EXPECT_TRUE(!lsh::tui_chat_view().busy_);
    DEBUG_EXPECT_TRUE(lsh::tui_chat_view().draft_.empty());

    // Esc 与全局切页键不被页消费（切页需先 Esc / Tab 回导航）
    DEBUG_EXPECT_TRUE(!page->on_key_(kEscapeKey, ctx, bounds, true));
    DEBUG_EXPECT_TRUE(!page->on_key_(ctrl('T'), ctx, bounds, true));

    // 数字键在对话页按文本消费，写进输入框草稿
    DEBUG_EXPECT_TRUE(page->on_key_('1', ctx, bounds, true));
    DEBUG_EXPECT_TRUE(lsh::tui_chat_view().draft_ == "1");
}

DEBUG_TEST(lingshu_tui_server_chat, server_page_offline_action_logs_and_keeps_global_keys) {
    lsh::tui_server_reset();
    const lsh::TuiContext ctx{};
    const uterm::rect bounds{0, 0, 60, 20};
    const lsh::TuiPageDef* page = lsh::tui_get_page(TuiPageId::model_server);
    DEBUG_EXPECT_TRUE(page != nullptr);

    uterm::canvas cvs(60, 20, uterm::colors::opencode::bg);
    page->draw_(cvs, ctx, bounds, true);
    DEBUG_EXPECT_EQ(lsh::tui_server_view().log_count_, 1);

    // port = 0：操作同步记日志，不起线程、不发网络请求
    DEBUG_EXPECT_TRUE(page->on_key_('r', ctx, bounds, true));
    DEBUG_EXPECT_TRUE(page->on_key_('s', ctx, bounds, true));
    const std::vector<std::string> logs = lsh::tui_server_logs();
    DEBUG_EXPECT_TRUE(static_cast<int>(logs.size()) >= 3);
    bool offline_logged = false;
    for (const std::string& log : logs) {
        offline_logged = offline_logged ||
                         log.find("端口未就绪") != std::string::npos;
    }
    DEBUG_EXPECT_TRUE(offline_logged);
    DEBUG_EXPECT_TRUE(!lsh::tui_server_view().busy_);

    // 数字切页键、全局 Ctrl 键与 Esc 不被页消费
    DEBUG_EXPECT_TRUE(!page->on_key_('2', ctx, bounds, true));
    DEBUG_EXPECT_TRUE(!page->on_key_(ctrl('B'), ctx, bounds, true));
    DEBUG_EXPECT_TRUE(!page->on_key_(ctrl('D'), ctx, bounds, true));
    DEBUG_EXPECT_TRUE(!page->on_key_(kEscapeKey, ctx, bounds, true));
}

int main(int argc, char** argv) {
    auto config = debug::test::init(&argc, argv);
    return debug::test::run_all_tests(config);
}
