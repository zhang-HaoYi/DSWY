/**
 * @file tui_page_common.h
 * @brief TUI 页面共用纯函数（T7：模型服务页与对话页）
 *
 * 两页共用的展示层纯函数：按显示宽度折行、滚动窗口起点计算。只依赖
 * ui::terminal 的文本工具与矩形类型，不含网络、线程与页面状态，可直接单测。
 *
 * 约束 C1：不被 LINGSHU_BUILD_UI 包裹；约束 C7：只 include UI/Terminal 头
 * 与本例自有头；约束 C10：不依赖任何 GUI / 显示服务器。
 */

#pragma once

#include <string>
#include <vector>

#include "UI/Terminal/text_utils.h"
#include "UI/Terminal/types.h"
#include "parser/json/json_value.h"

namespace lingshu {

/**
 * @brief 按显示宽度折行（纯函数）
 *
 * 先按换行符切段，段内再按 width 逐字符累加字符宽度折行；宽字符（中文等）
 * 占两格，超宽时另起一行。空文本产出一行空串（保留空行）。
 * @param text 原文（UTF-8）
 * @param width 每行可用显示宽度（列数）
 * @return 折行后的行序列；width <= 0 时原样返回单行（调用方自行裁剪）
 */
inline std::vector<std::string> tui_page_wrap(const std::string& text, int width) {
    std::vector<std::string> rows;
    if (width <= 0) {
        rows.push_back(text);
        return rows;
    }
    std::string segment;
    int used = 0;
    std::size_t i = 0;
    while (i < text.size()) {
        if (text[i] == '\n') {
            rows.push_back(segment);
            segment.clear();
            used = 0;
            ++i;
            continue;
        }
        const std::size_t begin = i;
        const char32_t code = ui::terminal::text_utils::decode_utf8(text, i);
        int char_width = ui::terminal::text_utils::char_width(code);
        if (char_width < 0) {
            char_width = 0;
        }
        if (used + char_width > width && !segment.empty()) {
            rows.push_back(segment);
            segment.clear();
            used = 0;
        }
        segment.append(text, begin, i - begin);
        used += char_width;
    }
    rows.push_back(segment);
    return rows;
}

/**
 * @brief 滚动窗口起点（纯函数）
 *
 * 视口固定显示 view_height 行，scroll_from_bottom 为距底部的行数（0 = 贴底）。
 * 起点钳在 [0, max(0, total_rows - view_height)]：内容不足一屏恒为 0，
 * 滚动越界自动夹回。
 * @return 首个可见行下标
 */
inline int tui_page_window_start(int total_rows, int view_height,
                                 int scroll_from_bottom) {
    if (view_height <= 0) {
        return 0;
    }
    int max_scroll = total_rows - view_height;
    if (max_scroll < 0) {
        max_scroll = 0;
    }
    int scroll = scroll_from_bottom;
    if (scroll < 0) {
        scroll = 0;
    }
    if (scroll > max_scroll) {
        scroll = max_scroll;
    }
    const int start = max_scroll - scroll;
    return start < 0 ? 0 : start;
}

/**
 * @brief 解析模型清单（纯函数）
 *
 * 入参是 POST /api/command cmd=list 响应的 data 字段 JSON 文本
 * （{"models":[...]}）；缺键、非对象、非字符串元素一律跳过，不抛出。
 * 对话页取可用模型、模型服务页统计已安装模型数共用同一口径。
 */
inline std::vector<std::string> tui_page_parse_model_names(const std::string& data) {
    std::vector<std::string> names;
    try {
        const parser::json::json_value root = parser::json::json_value::parse(data);
        if (!root.is_object()) {
            return names;
        }
        const parser::json::json_value& models = root["models"];
        if (!models.is_array()) {
            return names;
        }
        for (std::size_t i = 0; i < models.size(); ++i) {
            const parser::json::json_value& item = models[i];
            if (item.is_string()) {
                names.push_back(item.as_string());
            }
        }
    } catch (...) {
        // 解析失败按空清单处理
    }
    return names;
}

} // namespace lingshu
