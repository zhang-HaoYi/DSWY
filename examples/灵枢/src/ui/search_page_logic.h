/**
 * @file search_page_logic.h
 * @brief 模型搜索页纯逻辑（T5）：版面切分、键位分发、搜索结果解析
 *
 * 全部为无副作用纯函数或纯数据结构，直接由 DEBUG_TEST 钉住：
 *   - parse_search_page_data：/api/command search 的 data JSON -> 展示条目；
 *     魔搭分支读 models[]，字面量 llama 分支读 releases[]（无 readme 区）
 *   - search_page_layout：页内容区内区 -> 搜索行 / 结果列 / 详情列三块
 *   - search_page_route_key：当前面板 + 键码 -> 页面动作（分发表）
 *   - parse_variants_data / format_variant_line / install_command_args：
 *     量化变体清单解析、人读展示与下载命令载荷（T10C）
 *
 * 键位口径（与 tui.md 搜索页章节一致）：
 *   - Tab 在四子面板间循环（无变体时跳过 variants，不交回外壳）
 *   - Esc / Ctrl 组合键 / 鼠标折键一律交回外壳（Ctrl+C 恒退出、
 *     Ctrl+D 开下载覆盖层、Ctrl+T/B/L/G/O 切页）
 *   - query 面板：可打印字符（含数字 1-5）进输入框，Enter 搜索，
 *     上下与翻页键转去结果列，左右与 Home/End 归输入框光标
 *   - results 面板：上下翻页首末键移高亮，Enter 选中加载详情，
 *     左右切面板，有选中时 i 触发下载（install），未选中时 i（及其余
 *     可打印键）交回外壳（数字仍可全局切页）
 *   - detail 面板：上下翻页首末键滚动 README，Enter 或 i 下载安装，
 *     左右切面板，v 聚焦变体列、[ / ] 切换变体（有变体时），其余可打印键交回外壳
 *   - variants 面板：上下翻页首末键切换变体，Enter 或 i 按选中变体下载，
 *     左右切面板，其余可打印键交回外壳
 *   - 绑定面不含 Ctrl+H/I/J/M/V（terminal_ui.md 3.4.1 口径）
 */
#pragma once

#include <algorithm>
#include <cstdio>
#include <string>
#include <utility>
#include <vector>

#include "UI/Terminal/terminal_ui.h"
#include "model_scope/model_variants.h"
#include "parser/json/json_value.h"

namespace lingshu {

// ==================== 搜索结果解析 ====================

/// 一条搜索展示条目（魔搭模型或 llama release）
struct SearchEntry {
    std::string id;            ///< 魔搭为 owner/name；llama 分支为 tag_name
    std::string name;          ///< 模型名 / release 名
    std::string chinese_name;  ///< 中文名（llama 分支为空）
    std::string license;       ///< 许可证（llama 分支为空）
    long long downloads = 0;   ///< 下载次数（llama 分支为 0）
    long long size = 0;        ///< 存储字节数（llama 分支为 0）
    std::string extra;         ///< llama 分支为 published_at；魔搭分支为空
};

/// 一次搜索的解析结果
struct SearchPageData {
    bool is_llama = false;     ///< true = GitHub releases 分支（详情无 readme 区）
    std::string query;         ///< 原关键字（data.query，缺省回空）
    long long total_count = 0; ///< 魔搭命中总数（llama 分支为条目数）
    std::vector<SearchEntry> entries;
};

/**
 * @brief 解析 /api/command search 返回的 data JSON（纯函数，不抛异常）
 *
 * 魔搭分支：models[] 逐条读 id/name/chinese_name/downloads/license/size；
 * llama 分支：releases[] 逐条读 tag_name/name/published_at（无 readme）。
 * 非对象、缺两分支数组、元素非对象一律返回 false 且 out 清空。
 */
inline bool parse_search_page_data(const std::string& data_json,
                                   SearchPageData& out) {
    out = SearchPageData{};
    try {
        const parser::json::json_value root =
            parser::json::json_value::parse(data_json);
        if (!root.is_object()) {
            return false;
        }
        const parser::json::json_value& query = root["query"];
        if (query.is_string()) {
            out.query = query.as_string();
        }
        const parser::json::json_value& total = root["total_count"];
        if (total.is_number()) {
            out.total_count = static_cast<long long>(total.as_number());
        }
        const parser::json::json_value& models = root["models"];
        if (models.is_array()) {
            for (std::size_t i = 0; i < models.size(); ++i) {
                const parser::json::json_value& item = models[i];
                if (!item.is_object()) {
                    continue;
                }
                SearchEntry entry;
                const parser::json::json_value& id = item["id"];
                if (id.is_string()) entry.id = id.as_string();
                const parser::json::json_value& name = item["name"];
                if (name.is_string()) entry.name = name.as_string();
                const parser::json::json_value& cn = item["chinese_name"];
                if (cn.is_string()) entry.chinese_name = cn.as_string();
                const parser::json::json_value& license = item["license"];
                if (license.is_string()) entry.license = license.as_string();
                const parser::json::json_value& downloads = item["downloads"];
                if (downloads.is_number()) {
                    entry.downloads = static_cast<long long>(downloads.as_number());
                }
                const parser::json::json_value& size = item["size"];
                if (size.is_number()) {
                    entry.size = static_cast<long long>(size.as_number());
                }
                out.entries.push_back(std::move(entry));
            }
            if (out.entries.empty()) {
                return false;
            }
            if (out.total_count <= 0) {
                out.total_count = static_cast<long long>(out.entries.size());
            }
            return true;
        }
        const parser::json::json_value& releases = root["releases"];
        if (releases.is_array()) {
            out.is_llama = true;
            for (std::size_t i = 0; i < releases.size(); ++i) {
                const parser::json::json_value& item = releases[i];
                if (!item.is_object()) {
                    continue;
                }
                SearchEntry entry;
                const parser::json::json_value& tag = item["tag_name"];
                if (tag.is_string()) entry.id = tag.as_string();
                const parser::json::json_value& name = item["name"];
                if (name.is_string()) entry.name = name.as_string();
                const parser::json::json_value& published = item["published_at"];
                if (published.is_string()) entry.extra = published.as_string();
                out.entries.push_back(std::move(entry));
            }
            if (out.entries.empty()) {
                return false;
            }
            out.total_count = static_cast<long long>(out.entries.size());
            return true;
        }
        return false;
    } catch (const std::exception&) {
        out = SearchPageData{};
        return false;
    }
}

/// 字节数 -> 人读大小（B / KB / MB / GB / TB，一位小数；0 与负数给 0 B）
inline std::string search_human_size(long long bytes) {
    if (bytes <= 0) {
        return "0 B";
    }
    static const char* const kUnits[] = {"B", "KB", "MB", "GB", "TB"};
    double value = static_cast<double>(bytes);
    int unit = 0;
    while (value >= 1024.0 && unit < 4) {
        value /= 1024.0;
        ++unit;
    }
    char buffer[48];
    std::snprintf(buffer, sizeof(buffer), (unit == 0 ? "%.0f %s" : "%.1f %s"), value,
                  kUnits[unit]);
    return std::string(buffer);
}

// ==================== 量化变体（Download Options） ====================

/// 一次 variants 命令的解析结果（原始 path/size 与量化标签）
struct VariantListData {
    std::string repo_id;               ///< 仓库 id
    std::vector<ModelVariant> variants;  ///< 变体清单（按体积升序）
};

/**
 * @brief 解析 /api/command variants 返回的 data JSON（纯函数，不抛异常）
 *
 * 读 repo_id 与 variants[]（path/size/quant）；quant 缺失时由 path 推导。
 * 非对象、缺数组、路径缺失或全元素非法返回 false 且 out 清空；空数组返回 true。
 */
inline bool parse_variants_data(const std::string& data_json, VariantListData& out) {
    out = VariantListData{};
    try {
        const parser::json::json_value root =
            parser::json::json_value::parse(data_json);
        if (!root.is_object()) {
            return false;
        }
        const parser::json::json_value& repo = root["repo_id"];
        if (repo.is_string()) {
            out.repo_id = repo.as_string();
        }
        const parser::json::json_value& items = root["variants"];
        if (!items.is_array()) {
            return false;
        }
        for (std::size_t i = 0; i < items.size(); ++i) {
            const parser::json::json_value& item = items[i];
            if (!item.is_object()) {
                continue;
            }
            const parser::json::json_value& path = item["path"];
            if (!path.is_string() || path.as_string().empty()) {
                continue;
            }
            ModelVariant variant;
            variant.path = path.as_string();
            const parser::json::json_value& size = item["size"];
            if (size.is_number() && size.as_number() >= 0) {
                variant.size = static_cast<long long>(size.as_number());
            }
            const parser::json::json_value& quant = item["quant"];
            variant.quant = (quant.is_string() && !quant.as_string().empty())
                                ? quant.as_string()
                                : quant_tag_from_path(variant.path);
            out.variants.push_back(std::move(variant));
        }
        if (items.size() > 0 && out.variants.empty()) {
            out = VariantListData{};
            return false;
        }
        return true;
    } catch (const std::exception&) {
        out = VariantListData{};
        return false;
    }
}

/// 变体一行的人读展示：量化标签 + 人读大小
inline std::string format_variant_line(const ModelVariant& variant) {
    return variant_display_label(variant) + "  " + search_human_size(variant.size);
}

/// 组装 install 命令参数：未选变体仅 {target}，选定变体给 {target, path}
inline std::vector<std::string> install_command_args(
    const std::string& target, const std::string& variant_path) {
    std::vector<std::string> args;
    args.push_back(target);
    if (!variant_path.empty()) {
        args.push_back(variant_path);
    }
    return args;
}

// ==================== 版面切分 ====================

/// 搜索页三块版面（页内容区内区的绝对坐标）
struct SearchPageLayout {
    ui::terminal::rect query_{};   ///< 顶部搜索输入行（含边框，高 3）
    ui::terminal::rect list_{};    ///< 左侧结果列（含边框）
    ui::terminal::rect detail_{};  ///< 右侧详情列（含边框，与结果列隔 1 列）
    bool valid = false;            ///< false = 内区过小，页面画过小提示
};

/// 版面最小尺寸（宽 / 高）：更小的内区只画提示等 resize
constexpr int kSearchPageMinWidth = 30;
constexpr int kSearchPageMinHeight = 8;
/// 搜索输入行高度（上下边框 + 1 行输入）
constexpr int kSearchPageQueryHeight = 3;

/**
 * @brief 页内容区内区 -> 三块版面（纯函数，resize 后随当帧内区重算）
 *
 * 结果列宽取内区宽的三分之一并钳到 [14, 宽-15]，详情列吃掉剩余宽度再隔
 * 1 列分隔列；宽度不足 30 或高度不足 8 时三块给零矩形且 valid = false。
 */
inline SearchPageLayout search_page_layout(const ui::terminal::rect& inner) {
    SearchPageLayout layout;
    if (inner.width < kSearchPageMinWidth || inner.height < kSearchPageMinHeight) {
        return layout;
    }
    layout.query_ = ui::terminal::rect{inner.x, inner.y, inner.width,
                                       kSearchPageQueryHeight};
    const int body_y = inner.y + kSearchPageQueryHeight;
    const int body_h = inner.height - kSearchPageQueryHeight;
    int list_w = inner.width / 3;
    if (list_w < 14) list_w = 14;
    if (list_w > inner.width - 15) list_w = inner.width - 15;
    layout.list_ = ui::terminal::rect{inner.x, body_y, list_w, body_h};
    layout.detail_ = ui::terminal::rect{inner.x + list_w + 1, body_y,
                                        inner.width - list_w - 1, body_h};
    layout.valid = layout.list_.width >= 10 && layout.detail_.width >= 10 &&
                   layout.detail_.height >= 4;
    return layout;
}

// ==================== 键位分发 ====================

/// 搜索页面板焦点（variants 为 Download Options 变体列表，仅在有变体时进入）
enum class SearchPane { query, results, variants, detail };

/// 搜索页按键动作（search_page_route_key 的输出）
enum class SearchPageAction {
    none,              ///< 页面消费但无动作（如空列表回车）
    pass,              ///< 交回外壳（切页 / 焦点 / 覆盖层 / 忽略）
    edit_query,        ///< 交输入框（value_ 为原键）
    start_search,      ///< Enter 在输入框：发起搜索
    redirect_results,  ///< 输入框的上下翻页键转去结果列（value_ 为原键）
    pane_prev,         ///< 左键：面板回退
    pane_next,         ///< 右键：面板前进
    move_results,      ///< 结果列导航键（value_ 为原键）
    scroll_detail,     ///< 详情列滚动键（value_ 为原键）
    activate_result,   ///< Enter 在结果列：选中并加载详情
    move_variants,     ///< 变体列导航键（value_ 为原键）
    focus_variants,    ///< v 键：焦点切到 Download Options 变体列
    prev_variant,      ///< [ 键：详情列向前切换变体
    next_variant,      ///< ] 键：详情列向后切换变体
    install            ///< Enter/i 在详情或变体列：发送下载指令
};

/// 键位决策
struct SearchPageDecision {
    SearchPageAction action_ = SearchPageAction::pass;
    int value_ = 0;  ///< 转发型动作携带的原键码
};

/// 特殊键码（terminal_ui_manager::translate_key 口径）
constexpr int kSearchKeyEnter = 13;
constexpr int kSearchKeyEsc = 27;
constexpr int kSearchKeyTab = 9;
constexpr int kSearchKeyUp = 0x0100;
constexpr int kSearchKeyDown = 0x0101;
constexpr int kSearchKeyLeft = 0x0102;
constexpr int kSearchKeyRight = 0x0103;
constexpr int kSearchKeyHome = 0x0105;
constexpr int kSearchKeyEnd = 0x0106;
constexpr int kSearchKeyPageUp = 0x0107;
constexpr int kSearchKeyPageDown = 0x0108;

/// 安装触发键（小写 i）与变体专用键（v / [ / ]）
constexpr int kSearchKeyBackspace = '\b';  // 8
constexpr int kSearchKeyDelete = 0x0104;
constexpr int kSearchKeyInstall = 'i';
constexpr int kSearchKeyVariants = 'v';
constexpr int kSearchKeyVariantPrev = '[';
constexpr int kSearchKeyVariantNext = ']';

/// 是否上下翻页首末类导航键
inline bool search_is_nav_key(int key) {
    return key == kSearchKeyUp || key == kSearchKeyDown ||
           key == kSearchKeyHome || key == kSearchKeyEnd ||
           key == kSearchKeyPageUp || key == kSearchKeyPageDown;
}

/// 是否可打印字符（ASCII 空格以上；非 ASCII 码点走同一分支）
/// 特殊键页 0x0100-0x0108（含 KEY_DELETE 0x0104）、Ctrl 页 0x0200-0x021F、
/// 鼠标语义码页 0x0300-0x03FF 都不是字符，统一排除，避免 Delete 被当字符插入
inline bool search_is_printable(int key) {
    if (key >= 0x0100 && key <= 0x03FF) {
        return false;
    }
    if (key >= 32 && key < 127) {
        return true;
    }
    return key >= 0x100 && key < 0x110000;
}

/**
 * @brief 搜索页键位分发表（纯函数，无副作用）
 *
 * 判定顺序：Ctrl/Ctrl+H/I/J/M 所在的 Ctrl 码页与鼠标折键恒 pass ->
 * Esc pass、Tab 为 pane_next（页内循环四子面板）-> 按面板分派（Enter 语义、
 * 左右切面板、导航键归属、安装键 i、可打印字符）。绑定面不含 Ctrl+H/I/J/M 与 Ctrl+V。
 * @param key 键码
 * @param pane 当前面板
 * @param has_selection 结果列是否有有效选中（决定 Enter/i 是否可下载）
 * @param has_variants 当前详情是否有量化变体（决定变体专用键是否生效）
 * @return 动作决策（转发型动作的 value_ 为原键码）
 */
inline SearchPageDecision search_page_route_key(int key, SearchPane pane,
                                                bool has_selection,
                                                bool has_variants = false) {
    SearchPageDecision decision;
    // Ctrl 码页（0x0200-0x021F，含 Ctrl+C/T/B/L/G/O/D/V）与鼠标折键（0x0300-）
    // 一律交回外壳：切页、覆盖层、退出与鼠标语义都在外壳
    if ((key >= 0x0200 && key <= 0x021F) || (key >= 0x0300 && key <= 0x03FF)) {
        decision.action_ = SearchPageAction::pass;
        return decision;
    }
    if (key == kSearchKeyEsc) {
        decision.action_ = SearchPageAction::pass;
        return decision;
    }
    if (key == kSearchKeyTab) {
        decision.action_ = SearchPageAction::pane_next;
        return decision;
    }

    if (key == kSearchKeyEnter) {
        if (pane == SearchPane::query) {
            decision.action_ = SearchPageAction::start_search;
        } else if (pane == SearchPane::results) {
            decision.action_ = has_selection ? SearchPageAction::activate_result
                                             : SearchPageAction::none;
        } else if (pane == SearchPane::variants) {
            decision.action_ = has_selection ? SearchPageAction::install
                                             : SearchPageAction::none;
        } else {
            decision.action_ = has_selection ? SearchPageAction::install
                                             : SearchPageAction::none;
        }
        return decision;
    }

    if (pane == SearchPane::query) {
        // 输入框面板：上下与翻页键转去结果列，其余导航键归输入框光标
        if (key == kSearchKeyUp || key == kSearchKeyDown ||
            key == kSearchKeyPageUp || key == kSearchKeyPageDown) {
            decision.action_ = SearchPageAction::redirect_results;
            decision.value_ = key;
            return decision;
        }
        if (search_is_nav_key(key) || key == kSearchKeyLeft ||
            key == kSearchKeyRight || key == kSearchKeyBackspace ||
            key == kSearchKeyDelete) {
            decision.action_ = SearchPageAction::edit_query;
            decision.value_ = key;
            return decision;
        }
        if (search_is_printable(key)) {
            decision.action_ = SearchPageAction::edit_query;
            decision.value_ = key;
            return decision;
        }
        decision.action_ = SearchPageAction::pass;
        return decision;
    }

    if (key == kSearchKeyLeft) {
        decision.action_ = SearchPageAction::pane_prev;
        return decision;
    }
    if (key == kSearchKeyRight) {
        decision.action_ = SearchPageAction::pane_next;
        return decision;
    }
    if (search_is_nav_key(key)) {
        if (pane == SearchPane::results) {
            decision.action_ = SearchPageAction::move_results;
        } else if (pane == SearchPane::variants) {
            decision.action_ = SearchPageAction::move_variants;
        } else {
            decision.action_ = SearchPageAction::scroll_detail;
        }
        decision.value_ = key;
        return decision;
    }
    if (has_variants && key == kSearchKeyVariants) {
        decision.action_ = SearchPageAction::focus_variants;
        return decision;
    }
    if (has_variants && pane == SearchPane::detail) {
        if (key == kSearchKeyVariantPrev) {
            decision.action_ = SearchPageAction::prev_variant;
            return decision;
        }
        if (key == kSearchKeyVariantNext) {
            decision.action_ = SearchPageAction::next_variant;
            return decision;
        }
    }
    if (key == kSearchKeyInstall && has_selection) {
        decision.action_ = SearchPageAction::install;
        return decision;
    }
    // results / detail 面板的其余可打印键（含数字 1-5 与未选中时的 i）交回外壳
    decision.action_ = SearchPageAction::pass;
    return decision;
}

// ==================== 鼠标命中（多分栏子界面直投） ====================

/// 搜索页鼠标动作（search_page_hit_test 的决策输出）
enum class SearchMouseAction {
    none,               ///< 未命中可交互区
    hover_query,        ///< 悬浮搜索输入框
    hover_results,      ///< 悬浮结果列（value_ 为行下标）
    hover_detail,       ///< 悬浮详情列
    click_query,        ///< 点击搜索输入框定位光标
    click_results,      ///< 点击结果列选中（value_ 为行下标）
    activate_results,   ///< 双击结果列：选中并重载详情
    wheel_results,      ///< 结果列滚轮（value_ = +1 上滚 / -1 下滚）
    click_detail,       ///< 点击详情列切面板
    wheel_detail,       ///< 详情列滚轮（value_ = +1 上滚 / -1 下滚）
    hover_variants,     ///< 悬浮变体行（value_ 为变体下标）
    click_variants,     ///< 点击变体行选中（value_ 为变体下标）
    wheel_variants      ///< 变体区滚轮（value_ = +1 上滚 / -1 下滚）
};

/// 搜索页鼠标命中结果
struct SearchMouseHit {
    SearchMouseAction action_ = SearchMouseAction::none;
    int value_ = 0;
};

/// 面板内区换算（含边框矩形 -> 内区矩形）
inline ui::terminal::rect search_inner_rect(const ui::terminal::rect& panel) {
    return ui::terminal::rect{panel.x + 1, panel.y + 1,
                              (std::max)(0, panel.width - 2),
                              (std::max)(0, panel.height - 2)};
}

/// 详情列 README 渲染区（详情内区扣除顶部信息行与状态行）
inline ui::terminal::rect detail_markdown_rect(const ui::terminal::rect& panel) {
    const ui::terminal::rect inner = search_inner_rect(panel);
    return ui::terminal::rect{inner.x, inner.y + 2, inner.width,
                              (std::max)(0, inner.height - 2)};
}

/// 变体区最多占用的行数（含标题行，避免挤压 README）
constexpr int kVariantMaxVisibleRows = 6;

/// 详情列状态行决策（页面绘制与应用层共用，供测试钉住优先级）
struct DetailStatusLine {
    std::string text;        ///< 实际展示文案
    bool transient = false;  ///< true = 搜索/下载临时状态（accent 着色）
};

/// 状态行优先级：搜索/下载临时状态 > 变体清单获取失败 > readme 层级/失败 > 键位提示
inline DetailStatusLine detail_status_line(const std::string& status,
                                           const std::string& readme_status,
                                           const std::string& variants_status) {
    DetailStatusLine out;
    if (!status.empty()) {
        out.text = status;
        out.transient = true;
    } else if (!variants_status.empty()) {
        out.text = variants_status;
    } else if (!readme_status.empty()) {
        out.text = readme_status;
    } else {
        out.text = "Enter 下载 · Ctrl+D 下载信息";
    }
    return out;
}

/// 有变体时详情列实际给 Download Options 的行数（0 = 不显示该区块）
/// avail >= 5 时最多占用 avail - 3 行，保证 README 至少留 3 行
inline int detail_variant_rows(int variant_count,
                               const ui::terminal::rect& panel) {
    if (variant_count <= 0) {
        return 0;
    }
    const int avail = detail_markdown_rect(panel).height;
    if (avail < 5) {
        return 0;
    }
    const int cap = (std::min)(kVariantMaxVisibleRows, avail - 3);
    return (std::min)(cap, variant_count + 1);
}

/// Download Options 区块矩形（README 区顶部扣除 variant_rows 行）
inline ui::terminal::rect detail_variants_rect(const ui::terminal::rect& panel,
                                               int variant_rows) {
    const ui::terminal::rect md = detail_markdown_rect(panel);
    const int h = (std::max)(0, (std::min)(variant_rows, md.height));
    return ui::terminal::rect{md.x, md.y, md.width, h};
}

/// README 正文矩形（扣除变体区；variant_rows=0 时与 detail_markdown_rect 等价）
inline ui::terminal::rect detail_readme_rect(const ui::terminal::rect& panel,
                                             int variant_rows) {
    const ui::terminal::rect md = detail_markdown_rect(panel);
    const int used = (std::max)(0, (std::min)(variant_rows, md.height));
    return ui::terminal::rect{md.x, md.y + used, md.width,
                              (std::max)(0, md.height - used)};
}

/// 变体列表最大滚动偏移（标题行不滚动）
inline int variant_max_scroll(int variant_count, int variant_rows) {
    const int visible = (std::max)(0, variant_rows - 1);
    return (std::max)(0, variant_count - visible);
}

/**
 * @brief 纯函数：搜索页三块子矩形的鼠标命中测试
 * @param mouse 鼠标事件（屏幕字符格坐标）
 * @param layout 三块版面（绝对坐标，含边框）
 * @param results_scroll 结果列当前滚动偏移
 * @param variant_rows 变体区占用行数（0 = 无变体区，保持三面板口径）
 * @param variant_scroll 变体列表当前滚动偏移
 * @return 命中动作与附带值（行下标 / 滚轮方向）
 */
inline SearchMouseHit search_page_hit_test(
    const ui::terminal::terminal_mouse_event& mouse,
    const SearchPageLayout& layout, int results_scroll = 0,
    int variant_rows = 0, int variant_scroll = 0) {
    SearchMouseHit hit;
    if (!layout.valid) return hit;

    using Kind = ui::terminal::terminal_mouse_event::kind;
    const bool press = (mouse.type == Kind::press || mouse.type == Kind::double_click);
    const bool move = (mouse.type == Kind::move);
    const bool wheel = (mouse.type == Kind::wheel);
    const bool left = (mouse.button == 1);

    if (layout.query_.contains(mouse.x, mouse.y)) {
        if (press && left) hit.action_ = SearchMouseAction::click_query;
        else if (move) hit.action_ = SearchMouseAction::hover_query;
        return hit;
    }

    const ui::terminal::rect list = search_inner_rect(layout.list_);
    if (list.contains(mouse.x, mouse.y)) {
        if (wheel) {
            hit.action_ = SearchMouseAction::wheel_results;
            hit.value_ = (mouse.wheel_delta >= 0) ? 1 : -1;
        } else if (move) {
            hit.action_ = SearchMouseAction::hover_results;
            hit.value_ = results_scroll + (mouse.y - list.y);
        } else if (press && left) {
            const int row = results_scroll + (mouse.y - list.y);
            hit.value_ = row;
            hit.action_ = (mouse.type == Kind::double_click)
                              ? SearchMouseAction::activate_results
                              : SearchMouseAction::click_results;
        }
        return hit;
    }

    if (layout.detail_.contains(mouse.x, mouse.y)) {
        const ui::terminal::rect var_rect =
            detail_variants_rect(layout.detail_, variant_rows);
        const ui::terminal::rect readme_rect =
            detail_readme_rect(layout.detail_, variant_rows);
        if (!var_rect.is_empty() && var_rect.contains(mouse.x, mouse.y)) {
            const int index = variant_scroll + (mouse.y - var_rect.y) - 1;
            if (wheel) {
                hit.action_ = SearchMouseAction::wheel_variants;
                hit.value_ = (mouse.wheel_delta >= 0) ? 1 : -1;
            } else if (move) {
                hit.action_ = SearchMouseAction::hover_variants;
                hit.value_ = index;
            } else if (press && left) {
                hit.action_ = SearchMouseAction::click_variants;
                hit.value_ = index;
            }
            return hit;
        }
        if (wheel) {
            // 仅 README 渲染区滚动；顶部信息行 / 状态行 / 变体标题行不消费滚轮
            if (readme_rect.contains(mouse.x, mouse.y)) {
                hit.action_ = SearchMouseAction::wheel_detail;
                hit.value_ = (mouse.wheel_delta >= 0) ? 1 : -1;
            }
        } else if (move) {
            hit.action_ = SearchMouseAction::hover_detail;
        } else if (press && left) {
            hit.action_ = SearchMouseAction::click_detail;
        }
    }
    return hit;
}

} // namespace lingshu