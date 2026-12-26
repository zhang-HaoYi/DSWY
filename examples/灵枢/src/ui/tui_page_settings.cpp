/**
 * @file tui_page_settings.cpp
 * @brief T6 设置页实现：参数编辑（复用 T1 配置模块与 --set 校验链）、
 *        llama 版本信息区（--search llama 静态展示）与全局项只读展示
 *
 * 结构：页状态为进程级单例（new 出来永不析构，后台取数线程与主循环并发
 * 访问安全，退出靠进程收口）；三个展示分区（参数 / llama 版本 / 全局只读）
 * 用左右方向键循环切换；参数分区靠齐 LM Studio 分组样式（Context and Offload /
 * Advanced / Guardrails / Resource Budget），分组标题可折叠、展开组左侧强调条、
 * 左标签右对齐数值、0/1 开关显示 ON/OFF 并配复选框；焦点分模型名输入与参数列表
 * 两区（Tab 互切），Enter 在分组标题折叠/展开、在字段进入值编辑，Esc 编辑态取消、
 * 非编辑态交还全局（回导航）。
 *
 * 约束 C1：不被 LINGSHU_BUILD_UI 包裹；约束 C7：只 include UI/Terminal 头
 * 与本例自有头；约束 C10：只依赖控制台 VT 输出与原始输入。
 * 键位绑定避开 Ctrl+H/I/J/M/V；Ctrl+D 归下载信息覆盖层（T5），本页不消费。
 */

#include "ui/tui_page_settings.h"

#include <algorithm>
#include <atomic>
#include <mutex>
#include <optional>
#include <thread>
#include <utility>

#include "UI/Terminal/control/list_view.h"
#include "UI/Terminal/control/text_input.h"
#include "UI/Terminal/primitives.h"
#include "UI/Terminal/terminal_ui.h"
#include "commands/model_resolve.h"
#include "config/lingshu_config.h"
#include "config/model_config.h"
#include "config/path_text.h"
#include "parser/json/json_value.h"  // C10：仅此 JSON 头
#include "roles/frontend_protocol.h"
#include "server/ctl_file.h"
#include "ui/lingshu_tui_pages.h"

namespace lingshu {
namespace {

namespace oc = ui::terminal::colors::opencode;

using TuiRect = ui::terminal::rect;
using TuiTextInput = ui::terminal::text_input;

/// 特殊键键码（terminal_ui_manager::translate_key 口径，与五页框架同源）
constexpr int kKeyUp = 0x0100;
constexpr int kKeyDown = 0x0101;
constexpr int kKeyLeft = 0x0102;
constexpr int kKeyRight = 0x0103;
constexpr int kKeyHome = 0x0105;
constexpr int kKeyEnd = 0x0106;
constexpr int kKeyPageUp = 0x0107;
constexpr int kKeyPageDown = 0x0108;
constexpr int kTabKey = 9;
constexpr int kEscapeKey = 27;

/// 内容分区（由设置界面导航选中项决定）
enum class SettingsSection { params, llama, global_settings, info };

/// 设置页内焦点区（设置界面导航 / 模型名输入 / 参数列表）
enum class SettingsZone { settings_nav, model, list };

/// 导航选中下标 -> 内容分区（General=0 参数，Runtime=7 llama，Hardware=8 全局，其余只读）
SettingsSection settings_section_from_nav(int nav_index) {
    if (nav_index == 0) return SettingsSection::params;
    if (nav_index == 7) return SettingsSection::llama;
    if (nav_index == 8) return SettingsSection::global_settings;
    return SettingsSection::info;
}

/// 按行号取设置导航可选中下标（分组标题行返回 -1）
int settings_nav_index_at_row(int row) {
    const std::vector<SettingsNavItem>& items = settings_nav_items();
    if (row < 0 || row >= static_cast<int>(items.size())) {
        return -1;
    }
    int index = 0;
    for (int i = 0; i <= row; ++i) {
        if (!items[static_cast<std::size_t>(i)].header_) {
            if (i == row) return index;
            ++index;
        }
    }
    return -1;
}

/// 按 bounds（含边框）换算设置页内部布局
TuiSettingsLayout settings_layout_from_bounds(const TuiRect& bounds) {
    const TuiRect inner{bounds.x + 1, bounds.y + 1,
                        (std::max)(0, bounds.width - 2),
                        (std::max)(0, bounds.height - 2)};
    return tui_settings_layout(inner);
}

/// 页状态：进程级单例，new 出来永不析构（后台线程持引用安全，见文件头说明）
struct SettingsPageState {
    // ---- 参数分区 ----
    std::string model_;
    std::vector<SettingsParamRow> rows_;
    std::vector<SettingsDisplayLine> display_;
    std::vector<bool> group_collapsed_ = settings_default_collapsed();
    std::vector<std::string> read_warnings_;
    ui::terminal::list_view list_;
    SettingsZone zone_ = SettingsZone::settings_nav;  ///< 默认焦点在设置界面导航
    int nav_index_ = 0;                               ///< 设置导航选中下标（0=General）
    bool editing_ = false;
    std::optional<TuiTextInput> model_input_;
    std::optional<TuiTextInput> value_input_;
    TuiRect model_area_{};
    TuiRect value_area_{};
    bool rows_loaded_ = false;
    std::string status_;

    // ---- 展示分区状态 ----
    SettingsSection section_ = SettingsSection::params;
    int section_scroll_ = 0;

    // ---- llama 分区（后台取数，主循环只读快照）----
    std::mutex llama_mutex_;
    std::vector<LlamaReleaseRow> releases_;
    std::string llama_status_ = "未加载（进入本分区自动获取）";
    std::atomic<bool> llama_fetching_{false};
    bool llama_tried_ = false;

    // ---- 全局分区（config.json 快照缓存）----
    bool global_loaded_ = false;
    LingshuConfig global_cfg_;
};

/// 页状态单例：故意泄漏（进程级生命周期），后台 detached 线程写入无退出竞态
SettingsPageState& state() {
    static SettingsPageState* instance = [] {
        SettingsPageState* p = new SettingsPageState();
        // 分组列表一行一项、无滚动条列：命中测试与绘制共用整宽
        p->list_.get_config().item_height = 1;
        p->list_.get_config().show_scrollbar = false;
        return p;
    }();
    return *instance;
}

/// 是否为交还全局路由的键（Ctrl+C 恒退出、Ctrl 语义键切页、Ctrl+D 下载覆盖层）
bool is_global_pass_key(int key) {
    if (key == 3) {
        return true;
    }
    using manager = ui::terminal::terminal_ui_manager;
    return key == manager::ctrl_key('C') || key == manager::ctrl_key('T') ||
           key == manager::ctrl_key('B') || key == manager::ctrl_key('L') ||
           key == manager::ctrl_key('G') || key == manager::ctrl_key('O') ||
           key == manager::ctrl_key('D');
}

/// Enter 判定（回车的两种字节形态都收，raw 模式平台差异）
bool is_enter_key(int key) {
    return key == static_cast<int>(TuiTextInput::KEY_ENTER) || key == '\n';
}

/// 键是否为方向 / 翻页 / 首末键
bool is_nav_arrow_key(int key) {
    return key == kKeyUp || key == kKeyDown || key == kKeyHome ||
           key == kKeyEnd || key == kKeyPageUp || key == kKeyPageDown;
}

/// JSON 标量展示串（config.json 历史值转文本：字符串去引号，数字整数化）
std::string json_scalar_text(const parser::json::json_value& value) {
    if (value.is_string()) {
        return value.as_string();
    }
    if (value.is_number()) {
        const double number = value.as_number();
        if (number == static_cast<double>(static_cast<long long>(number))) {
            return std::to_string(static_cast<long long>(number));
        }
        return value.serialize();
    }
    if (value.is_boolean()) {
        return value.as_bool() ? "1" : "0";
    }
    return value.serialize();
}

/// config.json 里的 11 键历史值（只读兜底展示，不参与写入）
std::map<std::string, std::string> load_config_legacy_params(const std::filesystem::path& exe_dir) {
    std::map<std::string, std::string> legacy;
    std::string text;
    std::string error;
    if (!read_text_file(config_file_path(exe_dir), text, error)) {
        return legacy;
    }
    try {
        const parser::json::json_value root = parser::json::json_value::parse(text);
        if (!root.is_object()) {
            return legacy;
        }
        for (const std::string& key : settings_param_key_order()) {
            const parser::json::json_value& value = root[key];
            if (value.is_number() || value.is_string() || value.is_boolean()) {
                legacy[key] = json_scalar_text(value);
            }
        }
    } catch (...) {
        // 损坏 JSON 按无历史值处理，不抛不崩
    }
    return legacy;
}

/// text_input 构造配置（无边框单行，随分区内区绝对定位）
ui::terminal::text_input_config make_input_config(const std::string& placeholder,
                                                  const std::string& initial) {
    ui::terminal::text_input_config config;
    config.show_border = false;
    config.placeholder = placeholder;
    config.initial_value = initial;
    config.max_length = 256;
    return config;
}

/// 区域变化时重建输入框并保留文本（text_input 无 set_area 接口）
void sync_input_area(std::optional<TuiTextInput>& input, const TuiRect& area,
                     TuiRect& last_area, const std::string& placeholder) {
    const bool same = input.has_value() && last_area.x == area.x && last_area.y == area.y &&
                      last_area.width == area.width && last_area.height == area.height;
    if (!same) {
        const std::string text = input.has_value() ? input->get_text() : std::string();
        input.emplace(area, make_input_config(placeholder, text));
    }
    last_area = area;
}

/// 按折叠态重建展示行与列表项（保留高亮下标并钳到新范围）
void reload_display(SettingsPageState& s) {
    const int highlight = s.list_.get_highlight();
    s.display_ = settings_display_lines(s.rows_, s.group_collapsed_);
    s.list_.clear_items();
    for (std::size_t i = 0; i < s.display_.size(); ++i) {
        s.list_.add_item(ui::terminal::list_view_item(static_cast<int>(i),
                                                      s.display_[i].label_));
    }
    if (!s.display_.empty()) {
        const int clamped = highlight >= 0 && highlight < static_cast<int>(s.display_.size())
                                ? highlight
                                : 0;
        s.list_.set_highlight(clamped);
    }
    s.list_.scroll_to(s.list_.get_scroll_offset());
}

/// 重读参数行并重建展示列表（保留高亮下标）
void reload_rows(SettingsPageState& s, const TuiContext& ctx) {
    s.read_warnings_.clear();
    s.rows_ = settings_param_rows(path_from_utf8(ctx.exe_dir_), s.model_, s.read_warnings_);
    reload_display(s);
    s.rows_loaded_ = true;
    if (!s.read_warnings_.empty()) {
        s.status_ = "读取告警: " + s.read_warnings_.front();
    }
}

/// 当前选中展示行（下标越界返回空指针）
const SettingsDisplayLine* selected_display(const SettingsPageState& s) {
    const int index = s.list_.get_highlight();
    if (index < 0 || index >= static_cast<int>(s.display_.size())) {
        return nullptr;
    }
    return &s.display_[static_cast<std::size_t>(index)];
}

/// 当前选中参数行（分组标题或提示行返回静态空行）
const SettingsParamRow& selected_row(const SettingsPageState& s) {
    static const SettingsParamRow kEmpty;
    const SettingsDisplayLine* line = selected_display(s);
    if (line == nullptr || line->kind_ != SettingsDisplayKind::param || line->row_ < 0 ||
        line->row_ >= static_cast<int>(s.rows_.size())) {
        return kEmpty;
    }
    return s.rows_[static_cast<std::size_t>(line->row_)];
}

/// 切换分组折叠态并同步展示行与滚动范围
void toggle_group(SettingsPageState& s, int group) {
    if (group < 0 || group >= static_cast<int>(s.group_collapsed_.size())) {
        return;
    }
    s.group_collapsed_[static_cast<std::size_t>(group)] =
        !s.group_collapsed_[static_cast<std::size_t>(group)];
    reload_display(s);
    s.status_ = std::string(s.group_collapsed_[static_cast<std::size_t>(group)] ? "已折叠 "
                                                                                : "已展开 ") +
                settings_param_groups()[static_cast<std::size_t>(group)].title_;
}

/// 键是否为可空格切换的 0/1 开关键（与 --set 口径一致的开关键子集）
bool is_toggle_key(const std::string& key) {
    return key == "mlock" || key == "offload_kv_to_gpu" || key == "flash_attn";
}

/// 读 lingshu.ctl 令牌（失败返回空串，/api/command 会回 401 由状态行展示）
std::string read_ctl_token(const TuiContext& ctx) {
    CtlInfo info;
    std::string error;
    if (!ctl_usable(path_from_utf8(ctx.exe_dir_), 0, info, error)) {
        return std::string();
    }
    return info.token;
}

/**
 * @brief 后台获取 llama 版本信息（经后端 /api/command search llama）
 *
 * 数据链路复用 --search 的 search_cached（后端侧，命中缓存 0 网络）；
 * detached 线程写入进程级单例状态，主循环每帧加锁读快照。
 */
void start_llama_fetch(const TuiContext& ctx, bool force) {
    SettingsPageState& s = state();
    if (s.llama_fetching_.exchange(true)) {
        return;
    }
    const std::string token = read_ctl_token(ctx);
    const std::uint16_t port = ctx.port_;
    {
        std::lock_guard<std::mutex> lock(s.llama_mutex_);
        s.llama_status_ = token.empty()
                              ? "取数中（未读到 lingshu.ctl 令牌，预计鉴权失败）..."
                              : "取数中（--search llama，后端 search_cached）...";
    }
    std::thread([token, port, force]() {
        SettingsPageState& s = state();
        std::vector<std::string> args{"llama"};
        if (force) {
            args.push_back("--force");
        }
        command_reply reply;
        int http_status = 0;
        std::string error;
        std::vector<LlamaReleaseRow> rows;
        std::string status;
        if (!forward_command(port, token, "search", args, reply, http_status, error)) {
            status = "取数失败: " + error;
        } else if (reply.code != 0) {
            status = "取数失败: " +
                     (reply.error.empty() ? std::string("后端业务错误") : reply.error);
        } else {
            rows = settings_parse_llama_releases(reply.data);
            status = rows.empty() ? std::string("返回无 releases 数据")
                                  : "已加载 " + std::to_string(rows.size()) +
                                        " 条版本（--search llama）";
        }
        std::lock_guard<std::mutex> lock(s.llama_mutex_);
        if (!rows.empty()) {
            s.releases_ = std::move(rows);
        }
        s.llama_status_ = status;
        s.llama_fetching_.store(false);
    }).detach();
}

/// llama 分区展示行（卡片格式由 settings_llama_card_lines 纯函数生成）
std::vector<std::string> llama_section_lines(SettingsPageState& s) {
    std::lock_guard<std::mutex> lock(s.llama_mutex_);
    return settings_llama_card_lines(s.releases_, s.llama_status_);
}

/// 全局分区展示行（卡片格式由 settings_global_card_lines 纯函数生成）
std::vector<std::string> global_section_lines(const SettingsPageState& s) {
    return settings_global_card_lines(s.global_cfg_);
}

/// 按行块绘制（卡片标题用强调色、告警用警示色，area 内从 scroll 起逐行截断）
void draw_line_block(ui::terminal::canvas& cvs, const TuiRect& area,
                     const std::vector<std::string>& lines, int scroll) {
    if (area.is_empty()) {
        return;
    }
    const int count = static_cast<int>(lines.size());
    for (int i = 0; i < area.height; ++i) {
        const int index = scroll + i;
        if (index >= count) {
            break;
        }
        const std::string& line = lines[index];
        const bool card_title = !line.empty() && line[0] != ' ' && line[0] != '（' &&
                                line.find("进度见") == std::string::npos;
        const ui::terminal::terminal_color& fg =
            card_title ? oc::accent
                       : (line.find("告警") != std::string::npos ? oc::warning : oc::fg);
        cvs.draw_text_bounded(area.x, area.y + i, area.width, line, fg, oc::bg);
    }
}

/// 单行绘制（截断到宽度）
void draw_single_line(ui::terminal::canvas& cvs, int x, int y, int width,
                      const std::string& text, const ui::terminal::terminal_color& fg) {
    if (width <= 0) {
        return;
    }
    cvs.draw_text_bounded(x, y, width, text, fg, oc::bg);
}

/// 参数分区绘制（LM Studio 分组层级：折叠箭头 / 展开强调条 / 左标签右对齐值）
void draw_params_section(ui::terminal::canvas& cvs, const TuiContext& ctx,
                         const TuiRect& inner, bool focused) {
    SettingsPageState& s = state();
    if (!s.rows_loaded_) {
        reload_rows(s, ctx);
    }
    if (inner.height < 1) {
        return;
    }

    // 第 0 行：模型名（焦点在模型区时渲染输入框，否则纯文本 + Customized 徽标）
    const bool model_focused = focused && s.zone_ == SettingsZone::model && !s.editing_;
    const int model_prefix = (model_focused && inner.width > 8) ? 5 : 0;  // "模型: " 5 列
    const TuiRect model_area{inner.x + model_prefix, inner.y,
                             std::max(0, inner.width - model_prefix), 1};
    sync_input_area(s.model_input_, model_area, s.model_area_,
                    "输入模型名（发布者/模型 或 裸名）后 Enter 确认");
    if (model_focused) {
        if (model_prefix > 0) {
            draw_single_line(cvs, inner.x, inner.y, model_prefix, "模型:", oc::title);
        }
        s.model_input_->render(cvs);
    } else {
        std::string text = "模型: " +
                           (s.model_.empty()
                                ? std::string("（未设置，无模型侧文件，参数按 config 兜底/"
                                              "内置默认标注来源）")
                                : s.model_);
        bool customized = false;
        for (const SettingsParamRow& row : s.rows_) {
            if (row.source_ == SettingsParamSource::model) {
                customized = true;
                break;
            }
        }
        if (customized && ui::terminal::text_utils::string_width(text) + 14 <= inner.width) {
            text += "  [Customized]";
        }
        draw_single_line(cvs, inner.x, inner.y, inner.width, text, focused ? oc::fg : oc::dim);
    }
    if (inner.height < 2) {
        return;
    }

    // 第 1 行：分区标题与键位提示
    draw_single_line(cvs, inner.x, inner.y + 1, inner.width,
                     "Load 参数（11 键 / LM Studio 分组）  ←→:切区 Tab:焦点 "
                     "Enter:折叠或编辑 空格:ON/OFF",
                     oc::accent);

    // 正文：分组展示行（倒数第 2 行是值行，最后 1 行是状态行）
    const int body_y = inner.y + 2;
    const int body_height = settings_param_visible_height(inner.height);
    if (body_height >= 1) {
        const bool list_focus = focused && s.zone_ == SettingsZone::list && !s.editing_;
        ui::terminal::list_view_config& config = s.list_.get_config();
        config.item_height = 1;
        config.show_scrollbar = false;
        config.selected_fg = oc::bg;
        config.selected_bg = list_focus ? oc::accent : oc::input_bg;
        config.highlight_fg = oc::accent;
        config.hover_fg = oc::accent;
        config.hover_bg = oc::input_bg;
        s.list_.set_item_renderer([&s, list_focus](ui::terminal::canvas& cvs,
                                                   const TuiRect& item_area,
                                                   const ui::terminal::list_view_item& item,
                                                   bool highlighted) {
            const int idx = item.id;
            if (idx < 0 || idx >= static_cast<int>(s.display_.size())) {
                return;
            }
            const SettingsDisplayLine& line =
                s.display_[static_cast<std::size_t>(idx)];
            const bool hovered =
                list_focus && s.list_.hovered_index() == idx && !highlighted;
            const bool active = highlighted && list_focus;
            ui::terminal::terminal_color bg = oc::bg;
            ui::terminal::terminal_color fg = oc::fg;
            if (active) {
                bg = oc::accent;
                fg = oc::bg;
            } else if (hovered || highlighted) {
                bg = oc::input_bg;
                fg = oc::accent;
            }
            cvs.draw_rect(item_area.x, item_area.y, item_area.width, 1, U' ', fg, bg,
                          ui::terminal::fill_mode::filled);
            if (item_area.width < 4) {
                return;
            }
            const int y = item_area.y;
            if (line.kind_ == SettingsDisplayKind::group_header) {
                // 分组标题：展开 ▾ / 折叠 ▸，右侧强调色
                const std::string text =
                    (line.expanded_ ? "▾ " : "▸ ") + line.label_;
                cvs.draw_text_bounded(item_area.x + 1, y, item_area.width - 2, text,
                                      active ? fg : oc::title, bg);
                return;
            }
            if (line.kind_ == SettingsDisplayKind::note) {
                cvs.draw_text_bounded(item_area.x + 1, y, item_area.width - 2, line.label_,
                                      active ? fg : oc::dim, bg);
                return;
            }
            // 展开组左侧强调条，靠齐参考图
            if (line.expanded_) {
                cvs.draw_vertical_line(item_area.x, y, 1, U'│', oc::accent, bg);
            }
            const int right_width = (std::min)(
                item_area.width - 4, (std::clamp)(item_area.width / 3, 10, 22));
            const int label_x = item_area.x + 2;
            const int label_width = (std::max)(0, item_area.width - right_width - 4);
            const std::string label =
                ui::terminal::text_utils::truncate_utf8(line.label_, label_width);
            cvs.draw_text_bounded(label_x, y, label_width, label, fg, bg);
            std::string right = line.value_;
            if (!line.note_.empty()) {
                right += " " + line.note_;
            }
            right = ui::terminal::text_utils::truncate_utf8(right, right_width);
            const int value_x = item_area.x + item_area.width - right_width - 1;
            const bool is_toggle = line.row_ >= 0 &&
                                   line.row_ < static_cast<int>(s.rows_.size()) &&
                                   is_toggle_key(s.rows_[static_cast<std::size_t>(line.row_)].key_);
            const bool on = line.value_ == "ON";
            if (is_toggle && right_width >= 8) {
                ui::terminal::primitives::draw_checkbox(
                    cvs, value_x - 2, y, on, active,
                    active ? fg : (on ? oc::success : oc::dim), bg);
            }
            cvs.draw_text_bounded(value_x, y, right_width, right,
                                  active ? fg : (is_toggle && on ? oc::success : oc::fg),
                                  bg);
        });
        s.list_.scroll_to(s.list_.get_scroll_offset());
        s.list_.render(cvs, TuiRect{inner.x, body_y, inner.width, body_height});
    }

    // 值行：编辑态渲染输入框，否则展示选中行现值
    const int value_y = inner.y + inner.height - 2;
    if (s.editing_ && focused) {
        const int value_prefix = inner.width > 8 ? 5 : 0;  // "新值: " 5 列
        const TuiRect value_area{inner.x + value_prefix, value_y,
                                 std::max(0, inner.width - value_prefix), 1};
        sync_input_area(s.value_input_, value_area, s.value_area_, "输入新值后 Enter 保存");
        if (value_prefix > 0) {
            draw_single_line(cvs, inner.x, value_y, value_prefix, "新值:", oc::accent);
        }
        s.value_input_->render(cvs);
    } else {
        const SettingsParamRow& row = selected_row(s);
        std::string text = "值: " + (row.key_.empty() ? std::string("-")
                                                     : settings_display_value(row));
        if (row.source_ == SettingsParamSource::config && !row.note_.empty()) {
            text += "  " + row.note_;
        }
        draw_single_line(cvs, inner.x, value_y, inner.width, text, oc::fg);
    }

    // 状态行
    const int status_y = inner.y + inner.height - 1;
    std::string status = s.status_;
    if (status.empty()) {
        status = s.model_.empty() ? "先在模型行输入模型名，Enter 确认后再编辑参数"
                                  : "Enter 折叠分组或编辑选中参数；写入与 --set 同源（gguf 越界拦截）";
    }
    draw_single_line(cvs, inner.x, status_y, inner.width, status,
                     s.status_.empty() ? oc::dim : oc::title);
}

/// 通用行块分区绘制（llama / 全局）：标题 + 行块 + 状态行
void draw_lines_section(ui::terminal::canvas& cvs, const TuiRect& inner, bool focused,
                        const std::string& title, const std::vector<std::string>& lines,
                        int scroll, const std::string& status) {
    if (inner.height < 1) {
        return;
    }
    draw_single_line(cvs, inner.x, inner.y, inner.width, title, oc::accent);
    const int body_height = inner.height - 2;
    if (body_height >= 1) {
        draw_line_block(cvs, TuiRect{inner.x, inner.y + 1, inner.width, body_height}, lines,
                        scroll);
    }
    if (inner.height >= 2) {
        draw_single_line(cvs, inner.x, inner.y + inner.height - 1, inner.width, status,
                         focused ? oc::title : oc::dim);
    }
}

/// 设置界面导航面板绘制（设置1-3 左侧 Settings 侧栏）
void draw_settings_nav_panel(ui::terminal::canvas& cvs, const TuiRect& nav,
                             const SettingsPageState& s, bool focused) {
    if (nav.width < 5 || nav.height < 4) {
        return;
    }
    ui::terminal::primitives::draw_titled_border(
        cvs, nav, "设置界面导航", ui::terminal::border_style::single, oc::border, oc::bg,
        focused ? oc::accent : oc::title, oc::bg);
    const TuiRect inner{nav.x + 1, nav.y + 1, nav.width - 2, nav.height - 2};
    const std::vector<SettingsNavItem>& items = settings_nav_items();
    int selectable = 0;
    for (int i = 0; i < inner.height && i < static_cast<int>(items.size()); ++i) {
        const SettingsNavItem& item = items[static_cast<std::size_t>(i)];
        const int index = item.header_ ? -1 : selectable++;
        const bool selected = index >= 0 && index == s.nav_index_;
        const ui::terminal::terminal_color fg =
            selected ? (focused ? oc::bg : oc::accent)
                     : (item.header_ ? oc::title : (focused ? oc::fg : oc::dim));
        const ui::terminal::terminal_color bg =
            selected ? (focused ? oc::accent : oc::input_bg) : oc::bg;
        cvs.draw_rect(inner.x, inner.y + i, inner.width, 1, U' ', fg, bg,
                      ui::terminal::fill_mode::filled);
        const std::string label = item.header_ ? item.label_ : ("  " + item.label_);
        cvs.draw_text_bounded(inner.x, inner.y + i, inner.width, label, fg, bg);
        if (!item.header_ && !item.shortcut_.empty()) {
            const int sw = ui::terminal::text_utils::string_width(item.shortcut_);
            const int x = inner.x + inner.width - sw - 1;
            if (x >= inner.x + static_cast<int>(ui::terminal::text_utils::string_width(label)) + 1) {
                cvs.draw_text_bounded(x, inner.y + i, sw, item.shortcut_, fg, bg);
            }
        }
    }
}

/// 设置页整帧绘制：导航栏 | 设置界面导航 | 具体设置内容
void draw_settings_page(ui::terminal::canvas& cvs, const TuiContext& ctx,
                        const TuiRect& inner, bool focused) {
    SettingsPageState& s = state();
    if (inner.is_empty()) {
        return;
    }
    if (!focused && s.editing_) {
        s.editing_ = false;  // 焦点离开页时收起编辑态，避免残留半截输入
    }
    const TuiSettingsLayout layout = tui_settings_layout(inner);
    if (layout.nav_.width < 5 || layout.content_.width < 8) {
        return;
    }
    draw_settings_nav_panel(cvs, layout.nav_, s, focused && s.zone_ == SettingsZone::settings_nav);
    for (int y = layout.content_.y; y < layout.content_.y + layout.content_.height; ++y) {
        cvs.draw_text(layout.nav_.x + layout.nav_.width, y, "│", oc::border, oc::bg);
    }
    const TuiRect content_inner{layout.content_.x + 1, layout.content_.y + 1,
                                layout.content_.width - 2, layout.content_.height - 2};
    ui::terminal::primitives::draw_titled_border(
        cvs, layout.content_, settings_nav_title(s.nav_index_),
        ui::terminal::border_style::single, oc::border, oc::bg,
        focused && s.zone_ != SettingsZone::settings_nav ? oc::accent : oc::title, oc::bg);

    const SettingsSection section = settings_section_from_nav(s.nav_index_);
    switch (section) {
        case SettingsSection::params:
            draw_params_section(cvs, ctx, content_inner, focused);
            break;
        case SettingsSection::llama: {
            if (!s.llama_tried_) {
                s.llama_tried_ = true;
                start_llama_fetch(ctx, false);  // 首次进入：经后端缓存取数
            }
            const std::vector<std::string> lines = llama_section_lines(s);
            s.section_scroll_ =
                std::clamp(s.section_scroll_, 0,
                           std::max(0, static_cast<int>(lines.size()) - 1));
            draw_lines_section(cvs, content_inner, focused,
                               "Runtime Selections / Engines & Frameworks  V:强制刷新",
                               lines, s.section_scroll_,
                               s.llama_fetching_.load() ? "取数中，请稍候..." : s.llama_status_);
            break;
        }
        case SettingsSection::global_settings: {
            if (!s.global_loaded_) {
                s.global_loaded_ = true;
                s.global_cfg_ = load_config(path_from_utf8(ctx.exe_dir_));
            }
            const std::vector<std::string> lines = global_section_lines(s);
            s.section_scroll_ =
                std::clamp(s.section_scroll_, 0,
                           std::max(0, static_cast<int>(lines.size()) - 1));
            draw_lines_section(cvs, content_inner, focused,
                               "CPU / Memory / GPUs / Resource Monitor / Guardrails  R:重读",
                               lines, s.section_scroll_, "只读展示，改动走 --set 全局键");
            break;
        }
        case SettingsSection::info:
        default: {
            const std::vector<std::string> lines = settings_info_section_lines(s.nav_index_);
            s.section_scroll_ =
                std::clamp(s.section_scroll_, 0,
                           std::max(0, static_cast<int>(lines.size()) - 1));
            draw_lines_section(cvs, content_inner, focused,
                               settings_nav_title(s.nav_index_) + "（只读展示）",
                               lines, s.section_scroll_, "← 返回设置界面导航");
            break;
        }
    }
}

/// 行块分区的滚动键（行数上限由调用方给出，返回是否消费）
bool handle_lines_scroll_key(int key, SettingsPageState& s, int line_count,
                             int visible_height) {
    const int max_scroll = settings_max_scroll(line_count, visible_height);
    if (key == kKeyUp || key == kKeyPageUp) {
        s.section_scroll_ = std::max(0, s.section_scroll_ - 1);
        return true;
    }
    if (key == kKeyDown || key == kKeyPageDown) {
        s.section_scroll_ = std::min(max_scroll, s.section_scroll_ + 1);
        return true;
    }
    if (key == kKeyHome) {
        s.section_scroll_ = 0;
        return true;
    }
    if (key == kKeyEnd) {
        s.section_scroll_ = max_scroll;
        return true;
    }
    return false;
}

/// 非参数分区按键（回设置导航 / 滚动 / V 刷新 / R 重读）
bool settings_lines_section_key(int key, const TuiContext& ctx, SettingsPageState& s,
                                int visible_height) {
    if (key == kKeyLeft) {
        s.zone_ = SettingsZone::settings_nav;
        return true;
    }
    if (key == kKeyRight) {
        return true;
    }
    const SettingsSection section = settings_section_from_nav(s.nav_index_);
    if (section == SettingsSection::llama && (key == 'v' || key == 'V')) {
        start_llama_fetch(ctx, true);  // 强制刷新（绕过后端缓存，联网）
        return true;
    }
    if (section == SettingsSection::global_settings && (key == 'r' || key == 'R')) {
        s.global_cfg_ = load_config(path_from_utf8(ctx.exe_dir_));
        s.section_scroll_ = 0;
        return true;
    }
    if (key == kEscapeKey) {
        return false;  // Esc 回导航
    }
    if (key == kTabKey) {
        s.zone_ = (s.zone_ == SettingsZone::list) ? SettingsZone::model : SettingsZone::list;
        return true;
    }
    if (key >= '1' && key <= '5') {
        return false;  // 数字键切页交全局
    }
    int line_count = 0;
    if (section == SettingsSection::llama) {
        line_count = static_cast<int>(llama_section_lines(s).size());
    } else if (section == SettingsSection::global_settings) {
        line_count = static_cast<int>(global_section_lines(s).size());
    } else {
        line_count = static_cast<int>(settings_info_section_lines(s.nav_index_).size());
    }
    return handle_lines_scroll_key(key, s, line_count, visible_height);
}

/// 参数分区对应的子矩形（与 draw_params_section 同一换算）
struct SettingsParamsRects {
    TuiRect model_{};
    TuiRect list_{};
    TuiRect value_{};
};

SettingsParamsRects settings_params_rects(const TuiRect& inner, bool model_focused) {
    SettingsParamsRects r;
    const int model_prefix = (model_focused && inner.width > 8) ? 5 : 0;
    r.model_ = TuiRect{inner.x + model_prefix, inner.y,
                       (std::max)(0, inner.width - model_prefix), 1};
    const int body_height = inner.height - 4;
    if (body_height >= 1) {
        r.list_ = TuiRect{inner.x, inner.y + 2, inner.width, body_height};
    }
    const int value_prefix = inner.width > 8 ? 5 : 0;
    r.value_ = TuiRect{inner.x + value_prefix, inner.y + inner.height - 2,
                       (std::max)(0, inner.width - value_prefix), 1};
    return r;
}

/// 进入参数值编辑态（Enter 与双击共用）
void begin_value_edit(SettingsPageState& s, const TuiContext& ctx,
                      const SettingsParamsRects& rects) {
    const SettingsParamRow& row = selected_row(s);
    if (row.key_.empty()) {
        s.status_ = "无选中参数";
        return;
    }
    s.editing_ = true;
    s.value_input_.emplace(rects.value_,
                           make_input_config("输入新值后 Enter 保存", row.value_));
    s.value_area_ = rects.value_;
    s.status_ = "编辑 " + row.key_ + "（Enter 保存 / Esc 取消）";
    (void)ctx;
}

/// 设置页鼠标：点击模型行/参数列表/值行与滚轮滚动、move 悬浮反馈
bool settings_page_mouse(const ui::terminal::terminal_mouse_event& mouse,
                         const TuiContext& ctx, const TuiRect& bounds, bool focused) {
    if (!focused || bounds.is_empty()) return false;
    SettingsPageState& s = state();
    const TuiSettingsLayout layout = settings_layout_from_bounds(bounds);
    const bool press = (mouse.type == ui::terminal::terminal_mouse_event::kind::press ||
                        mouse.type == ui::terminal::terminal_mouse_event::kind::double_click);
    const bool move = (mouse.type == ui::terminal::terminal_mouse_event::kind::move);
    const bool wheel = (mouse.type == ui::terminal::terminal_mouse_event::kind::wheel);
    const bool left = (mouse.button == 1);

    // 设置界面导航列：单击选中导航项并切换具体内容
    const TuiRect nav_inner{layout.nav_.x + 1, layout.nav_.y + 1,
                            (std::max)(0, layout.nav_.width - 2),
                            (std::max)(0, layout.nav_.height - 2)};
    if (nav_inner.contains(mouse.x, mouse.y)) {
        if (press && left) {
            const int index = settings_nav_index_at_row(mouse.y - nav_inner.y);
            if (index >= 0) {
                s.nav_index_ = index;
                s.zone_ = SettingsZone::settings_nav;
                s.section_scroll_ = 0;
                s.editing_ = false;
            }
        }
        return true;
    }

    const TuiRect content_inner{layout.content_.x + 1, layout.content_.y + 1,
                                (std::max)(0, layout.content_.width - 2),
                                (std::max)(0, layout.content_.height - 2)};
    const SettingsSection section = settings_section_from_nav(s.nav_index_);
    if (section != SettingsSection::params) {
        if (wheel) {
            int line_count = 0;
            if (section == SettingsSection::llama) {
                line_count = static_cast<int>(llama_section_lines(s).size());
            } else if (section == SettingsSection::global_settings) {
                line_count = static_cast<int>(global_section_lines(s).size());
            } else {
                line_count = static_cast<int>(settings_info_section_lines(s.nav_index_).size());
            }
            const int visible = settings_lines_visible_height(layout.content_.height);
            const int max_scroll = settings_max_scroll(line_count, visible);
            s.section_scroll_ = std::clamp(
                s.section_scroll_ + (mouse.wheel_delta >= 0 ? -3 : 3),
                0, max_scroll);
        }
        return press || move || wheel;
    }

    if (!s.rows_loaded_) reload_rows(s, ctx);
    const bool model_focused = s.zone_ == SettingsZone::model && !s.editing_;
    const SettingsParamsRects rects = settings_params_rects(content_inner, model_focused);
    const bool dbl = (mouse.type == ui::terminal::terminal_mouse_event::kind::double_click);

    if (!rects.model_.is_empty() && rects.model_.contains(mouse.x, mouse.y)) {
        if (press && left) {
            s.zone_ = SettingsZone::model;
            s.editing_ = false;
            sync_input_area(s.model_input_, rects.model_, s.model_area_,
                            "输入模型名（发布者/模型 或 裸名）后 Enter 确认");
            if (s.model_input_) s.model_input_->handle_mouse(mouse, 0, 0);
        }
        return true;
    }
    if (!rects.list_.is_empty() && rects.list_.contains(mouse.x, mouse.y)) {
        if (wheel) {
            s.list_.handle_key(mouse.wheel_delta >= 0
                                   ? ui::terminal::terminal_ui_manager::kMouseWheelUpKey
                                   : ui::terminal::terminal_ui_manager::kMouseWheelDownKey);
            return true;
        }
        if (move) {
            s.list_.handle_mouse(mouse, rects.list_);
            return true;
        }
        if (press && left) {
            const int idx = s.list_.item_index_at(mouse.x, mouse.y, rects.list_);
            if (idx < 0) {
                return false;
            }
            s.list_.set_highlight(idx);
            s.zone_ = SettingsZone::list;
            s.editing_ = false;
            const SettingsDisplayLine* line = selected_display(s);
            if (line != nullptr && line->kind_ == SettingsDisplayKind::group_header) {
                toggle_group(s, line->group_);
            } else if (dbl && line != nullptr &&
                       line->kind_ == SettingsDisplayKind::param) {
                begin_value_edit(s, ctx, rects);
            }
            return true;
        }
    }
    if (!rects.value_.is_empty() && rects.value_.contains(mouse.x, mouse.y)) {
        if (press && left) {
            if (s.editing_ && s.value_input_) {
                s.value_input_->handle_mouse(mouse, 0, 0);
            } else {
                begin_value_edit(s, ctx, rects);
            }
            return true;
        }
        return move;
    }
    if (wheel) {
        s.list_.handle_key(mouse.wheel_delta >= 0
                               ? ui::terminal::terminal_ui_manager::kMouseWheelUpKey
                               : ui::terminal::terminal_ui_manager::kMouseWheelDownKey);
        return true;
    }
    return press || move;
}

/// 设置页按键接缝
bool settings_page_key(int key, const TuiContext& ctx, const TuiRect& bounds, bool focused) {
    SettingsPageState& s = state();
    if (!focused) {
        return false;
    }
    // 全局键交还外壳：Ctrl+C 退出、Ctrl 语义键切页、Ctrl+D 下载覆盖层
    if (is_global_pass_key(key)) {
        return false;
    }

    const TuiSettingsLayout layout = settings_layout_from_bounds(bounds);
    const int visible_height = settings_lines_visible_height(layout.content_.height);
    const SettingsSection section = settings_section_from_nav(s.nav_index_);

    // 设置界面导航区：上下键切导航项，Enter / Tab / Right 进入具体内容
    if (s.zone_ == SettingsZone::settings_nav) {
        if (key == kEscapeKey || key == kKeyLeft) {
            return false;  // 交回全局导航栏
        }
        const int count = settings_nav_selectable_count();
        if (key == kKeyUp || key == kKeyPageUp) {
            s.nav_index_ = std::max(0, s.nav_index_ - 1);
            s.section_scroll_ = 0;
            return true;
        }
        if (key == kKeyDown || key == kKeyPageDown) {
            s.nav_index_ = (std::min)(count - 1, s.nav_index_ + 1);
            s.section_scroll_ = 0;
            return true;
        }
        if (key == kKeyHome) {
            s.nav_index_ = 0;
            s.section_scroll_ = 0;
            return true;
        }
        if (key == kKeyEnd) {
            s.nav_index_ = count - 1;
            s.section_scroll_ = 0;
            return true;
        }
        if (key == kTabKey || key == kKeyRight || is_enter_key(key)) {
            s.zone_ = (section == SettingsSection::params) ? SettingsZone::model
                                                           : SettingsZone::list;
            return true;
        }
        return true;  // 导航区吞掉其余键，避免误触发全局切页
    }

    // 非参数分区
    if (section != SettingsSection::params) {
        return settings_lines_section_key(key, ctx, s, visible_height);
    }

    // 参数分区：编辑态
    if (s.editing_) {
        if (key == kEscapeKey) {
            s.editing_ = false;
            s.status_ = "已取消编辑";
            return true;
        }
        if (is_enter_key(key)) {
            const SettingsParamRow& row = selected_row(s);
            if (row.key_.empty()) {
                s.status_ = "无选中参数";
                s.editing_ = false;
                return true;
            }
            const std::string value =
                s.value_input_.has_value() ? s.value_input_->get_text() : std::string();
            const std::string key = row.key_;  // reload_rows 会替换 rows_，先拷贝键名
            std::string error;
            if (settings_apply_edit(path_from_utf8(ctx.exe_dir_), s.model_, key, value,
                                    error)) {
                reload_rows(s, ctx);
                s.editing_ = false;
                s.status_ = "已写入 params.json: " + key + "=" + value;
            } else {
                s.status_ = "写入失败: " + error;  // 失败留在编辑态，可改后重试
            }
            return true;
        }
        if (key == kTabKey) {
            return true;  // 编辑态 Tab 不切焦点（避免丢输入；Esc 取消）
        }
        if (key == kKeyUp || key == kKeyDown) {
            return true;  // 编辑态上下键无语义（吞掉防列表跳动）
        }
        if (s.value_input_.has_value()) {
            s.value_input_->handle_key(key);
        }
        return true;
    }

    // 参数分区：模型名区
    if (s.zone_ == SettingsZone::model) {
        if (key == kEscapeKey) {
            return false;  // 交全局：焦点回导航
        }
        if (key == kTabKey || key == kKeyUp || key == kKeyDown) {
            s.zone_ = SettingsZone::list;
            return true;
        }
        if (is_enter_key(key)) {
            s.model_ = s.model_input_.has_value() ? s.model_input_->get_text() : std::string();
            reload_rows(s, ctx);
            s.status_ =
                s.model_.empty()
                    ? std::string("模型名已清空（无模型侧文件，参数按 config 兜底/内置默认"
                                  "标注来源；写参数需模型名）")
                    : "已切换模型: " + s.model_;
            return true;
        }
        if (s.model_input_.has_value()) {
            s.model_input_->handle_key(key);  // 字符 / 退格 / 光标 / 左右
        }
        return true;
    }

    // 参数分区：列表区
    if (key == kKeyLeft) {
        s.zone_ = SettingsZone::settings_nav;  // 回到设置界面导航列
        return true;
    }
    if (key == kKeyRight) {
        return true;
    }
    if (key == kTabKey) {
        s.zone_ = SettingsZone::model;
        return true;
    }
    if (key == kEscapeKey) {
        return false;  // 交全局：焦点回导航
    }
    if (key >= '1' && key <= '5') {
        return false;  // 数字键切页交全局
    }
    if (is_nav_arrow_key(key)) {
        s.list_.handle_key(key);
        return true;
    }
    if (is_enter_key(key)) {
        const SettingsDisplayLine* line = selected_display(s);
        if (line != nullptr && line->kind_ == SettingsDisplayKind::group_header) {
            toggle_group(s, line->group_);  // 分组标题上 Enter 展开/折叠
            return true;
        }
        const SettingsParamRow& row = selected_row(s);
        if (row.key_.empty()) {
            s.status_ = "无选中参数";
            return true;
        }
        s.editing_ = true;
        // 按当前内容面板预置值输入框区域（与绘制侧同一换算，避免首帧错位）
        const TuiRect content_inner{layout.content_.x + 1, layout.content_.y + 1,
                                    (std::max)(0, layout.content_.width - 2),
                                    (std::max)(0, layout.content_.height - 2)};
        const SettingsParamsRects rects = settings_params_rects(content_inner, false);
        const TuiRect value_area = rects.value_;
        s.value_input_.emplace(value_area,
                               make_input_config("输入新值后 Enter 保存", row.value_));
        s.value_area_ = value_area;
        s.status_ = "编辑 " + row.key_ + "（Enter 保存 / Esc 取消）";
        return true;
    }
    if (key == ' ') {
        const SettingsDisplayLine* line = selected_display(s);
        if (line != nullptr && line->kind_ == SettingsDisplayKind::group_header) {
            toggle_group(s, line->group_);  // 空格亦可折叠分组
            return true;
        }
        const SettingsParamRow& row = selected_row(s);
        if (!row.key_.empty() && is_toggle_key(row.key_)) {
            const std::string key = row.key_;  // reload_rows 会替换 rows_，先拷贝键名
            const std::string toggled = row.value_ == "1" ? "0" : "1";
            std::string error;
            if (settings_apply_edit(path_from_utf8(ctx.exe_dir_), s.model_, key, toggled,
                                    error)) {
                reload_rows(s, ctx);
                s.status_ = "已写入 params.json: " + key + "=" + toggled;
            } else {
                s.status_ = "写入失败: " + error;
            }
        }
        return true;  // 空格恒消费（开关键切换，其余忽略）
    }
    if (key == 'r' || key == 'R') {
        reload_rows(s, ctx);
        s.status_ = "已重读 params.json";
        return true;
    }
    return false;
}

/// 设置页自注册（静态初始化期完成，主循环零改动）
struct SettingsPageRegistrar {
    SettingsPageRegistrar() {
        TuiPageDef def = tui_default_page_def(TuiPageId::settings);
        def.draw_ = draw_settings_page;
        def.on_key_ = settings_page_key;
        def.on_mouse_ = settings_page_mouse;
        def.focusable_ = true;
        tui_register_page(def);
    }
} g_settings_page_registrar;

} // namespace

const std::vector<std::string>& settings_param_key_order() {
    static const std::vector<std::string> order = [] {
        std::vector<std::string> keys = {"context_length", "gpu_layers",     "thread_count",
                                         "n_batch",        "mlock",         "offload_kv_to_gpu",
                                         "flash_attn",     "kv_cache_type", "cil_max_history"};
        const std::vector<std::string> budgets = budget_config_keys();
        keys.insert(keys.end(), budgets.begin(), budgets.end());
        return keys;
    }();
    return order;
}

std::string settings_resolve_param_value(const std::string& key, bool params_file_exists,
                                         const std::map<std::string, std::string>& model_params,
                                         bool config_has_key, const std::string& config_value,
                                         SettingsParamSource& source, std::string& note) {
    note.clear();
    const auto model_it = model_params.find(key);
    // 模型侧优先（含 0：预算键 0 = 不设限也直接展示）
    if (params_file_exists && model_it != model_params.end()) {
        source = SettingsParamSource::model;
        return model_it->second;
    }
    // config.json 历史值兜底并出降级告警（只读展示，不再可写）
    if (config_has_key) {
        source = SettingsParamSource::config;
        note = "config.json 历史值（已降级为兜底，模型侧落盘后不再使用）";
        return config_value;
    }
    source = SettingsParamSource::builtin;
    return model_it != model_params.end() ? model_it->second : std::string();
}

std::vector<SettingsParamRow> settings_param_rows(const std::filesystem::path& exe_dir,
                                                  const std::string& model_name,
                                                  std::vector<std::string>& warnings) {
    std::vector<SettingsParamRow> rows;
    const std::map<std::string, std::string> model_params =
        load_model_params(exe_dir, model_name, warnings);

    bool params_exists = false;
    const std::filesystem::path params_path = model_params_file(exe_dir, model_name);
    if (!params_path.empty()) {
        std::error_code ec;
        params_exists = std::filesystem::is_regular_file(params_path, ec) && !ec;
    }
    const std::map<std::string, std::string> legacy = load_config_legacy_params(exe_dir);

    for (const std::string& key : settings_param_key_order()) {
        SettingsParamRow row;
        row.key_ = key;
        const auto legacy_it = legacy.find(key);
        const bool has_legacy = legacy_it != legacy.end();
        row.value_ = settings_resolve_param_value(
            key, params_exists, model_params, has_legacy,
            has_legacy ? legacy_it->second : std::string(), row.source_, row.note_);
        rows.push_back(std::move(row));
    }
    return rows;
}

bool settings_validate_edit(const std::string& key, const std::string& value,
                            const ModelFixedParams& fixed, std::string& error) {
    if (!is_model_param_key(key)) {
        error = key + " 不在模型参数键面内（运行参数 9 键 + 资源预算 2 键）";
        return false;
    }
    // 形态校验与 --set 同一实现（validate_config_value）
    if (!validate_config_value(key, value, error)) {
        return false;
    }
    // gguf 固定内参越界拦截与 --set 同一实现（缺上限键时对应项跳过）
    const std::vector<std::pair<std::string, std::string>> kvs{{key, value}};
    if (!validate_runtime_params(kvs, fixed, error)) {
        return false;
    }
    error.clear();
    return true;
}

bool settings_apply_edit(const std::filesystem::path& exe_dir, const std::string& model_name,
                         const std::string& key, const std::string& value,
                         std::string& error) {
    error.clear();
    // model= 口径：运行参数键必须带目标模型（与 --set 缺 model= 同一提示面）
    if (model_name.empty()) {
        error = "写运行参数键需要 model=<模型名>（" + key +
                " 按模型写入 config/model/<模型>/params.json）";
        return false;
    }
    if (!is_model_param_key(key)) {
        error = key + " 不在模型参数键面内（运行参数 9 键 + 资源预算 2 键）";
        return false;
    }
    // 固定内参：仅 ctx / gpu_layers 需要按 gguf 元数据取上限（--set 同口径）；
    // 缺 config.json / 缺模型目录 / 缺 gguf 时上限为 0，对应校验自动跳过
    ModelFixedParams fixed;
    fixed.model = model_name;
    fixed.source = "default";
    if (key == "context_length" || key == "gpu_layers") {
        const LingshuConfig cfg = load_config(exe_dir);
        const std::filesystem::path model_dir = resolve_model_dir(cfg.models_dir, model_name);
        fixed = inspect_model_fixed_params_in_dir(model_name, model_dir);
    }
    if (!settings_validate_edit(key, value, fixed, error)) {
        return false;
    }
    const std::vector<std::pair<std::string, std::string>> kvs{{key, value}};
    if (!write_model_params(exe_dir, model_name, kvs, error)) {
        return false;
    }
    return true;
}

std::vector<LlamaReleaseRow> settings_parse_llama_releases(const std::string& data_json) {
    std::vector<LlamaReleaseRow> rows;
    try {
        const parser::json::json_value root = parser::json::json_value::parse(data_json);
        if (!root.is_object()) {
            return rows;
        }
        const parser::json::json_value& releases = root["releases"];
        if (!releases.is_array()) {
            return rows;
        }
        for (const parser::json::json_value& item : releases.as_array()) {
            if (!item.is_object()) {
                continue;
            }
            LlamaReleaseRow row;
            const parser::json::json_value& tag = item["tag_name"];
            row.tag_name_ = tag.is_string() ? tag.as_string() : "-";
            const parser::json::json_value& published = item["published_at"];
            row.published_at_ = published.is_string() ? published.as_string() : "-";
            const parser::json::json_value& prerelease = item["prerelease"];
            row.prerelease_ = prerelease.is_boolean() && prerelease.as_bool();
            const parser::json::json_value& assets = item["assets"];
            row.asset_count_ =
                assets.is_array() ? static_cast<long long>(assets.size()) : 0;
            rows.push_back(std::move(row));
        }
    } catch (...) {
        // 非法 JSON / 结构异常一律回空表，不抛不崩（C10 口径）
        return std::vector<LlamaReleaseRow>();
    }
    return rows;
}

const std::vector<SettingsNavItem>& settings_nav_items() {
    static const std::vector<SettingsNavItem> items = {
        {"General", "", false},
        {"Appearance", "", false},
        {"Developer", "", false},
        {"Chat", "", false},
        {"Model Defaults", "", false},
        {"Integrations", "", false},
        {"LM Link", "", false},
        {"System", "", true},
        {"Runtime", "", false},
        {"Hardware", "", false},
    };
    return items;
}

int settings_nav_selectable_count() {
    int count = 0;
    for (const SettingsNavItem& item : settings_nav_items()) {
        if (!item.header_) {
            ++count;
        }
    }
    return count;
}

std::string settings_nav_title(int nav_index) {
    const std::vector<SettingsNavItem>& items = settings_nav_items();
    int index = 0;
    for (const SettingsNavItem& item : items) {
        if (item.header_) {
            continue;
        }
        if (index == nav_index) {
            return item.label_;
        }
        ++index;
    }
    return items.empty() ? std::string("Settings") : items.front().label_;
}

TuiSettingsLayout tui_settings_layout(const TuiRect& inner) {
    TuiSettingsLayout layout;
    if (inner.width < 8 || inner.height < 4) {
        return layout;
    }
    const ui::terminal::SplitBounds split =
        ui::terminal::split_bounds(inner, 0.24f, ui::terminal::split_axis::left_right);
    layout.nav_ = split.first_;
    layout.content_ = split.second_;
    return layout;
}

std::vector<std::string> settings_info_section_lines(int nav_index) {
    const std::string title = settings_nav_title(nav_index);
    std::vector<std::string> lines;
    lines.push_back(title);
    lines.push_back("  对应 LM Studio Settings 侧栏分区（只读展示，灵枢后端未开放配置项）");
    if (title == "Appearance") {
        lines.push_back("  语言: 简体中文（终端 TUI）");
        lines.push_back("  主题: opencode 终端配色（VT 256 色）");
    } else if (title == "Developer") {
        lines.push_back("  开发者模式: 关闭");
        lines.push_back("  运行参数编辑见 General 分区（按模型写 params.json）");
    } else if (title == "Chat") {
        lines.push_back("  系统提示: 由后端 /lingshu/v1/chat/completions 默认提供");
        lines.push_back("  采样（只读，未接入）: Top K 40 / 重复惩罚 1.1 / 存在惩罚 关闭");
    } else if (title == "Model Defaults") {
        lines.push_back("  默认拉起超参: 见 General 分区的 Context and Offload / Advanced 组");
        lines.push_back("  推理设置: 见模型库单模型详情的 Inference 页");
    } else if (title == "Integrations") {
        lines.push_back("  外部集成: 外部记忆钩子由 resource/external_memory_client 提供");
    } else if (title == "LM Link") {
        lines.push_back("  LM Link: 未启用（灵枢以本地后端 127.0.0.1 运行）");
    }
    lines.push_back("（按 ← 返回设置界面导航）");
    return lines;
}

const std::vector<SettingsParamGroupDef>& settings_param_groups() {
    static const std::vector<SettingsParamGroupDef> groups = {
        {"Context and Offload",
         {"context_length", "gpu_layers", "offload_kv_to_gpu", "kv_cache_type"}},
        {"Advanced",
         {"thread_count", "n_batch", "mlock", "flash_attn", "cil_max_history"}},
        {"Guardrails / Resource Budget",
         {"kv_cache_budget_bytes", "context_budget_tokens"}},
    };
    return groups;
}

std::string settings_param_label(const std::string& key) {
    static const std::map<std::string, std::string> labels = {
        {"context_length", "上下文长度"},
        {"gpu_layers", "GPU 卸载层数"},
        {"offload_kv_to_gpu", "将 KV 缓存卸载到 GPU 内存"},
        {"kv_cache_type", "KV 缓存类型"},
        {"thread_count", "CPU 线程池大小"},
        {"n_batch", "评估批处理大小"},
        {"mlock", "保持模型在内存中"},
        {"flash_attn", "Flash Attention"},
        {"cil_max_history", "cil 最大历史轮数"},
        {"kv_cache_budget_bytes", "KV 缓存字节预算"},
        {"context_budget_tokens", "上下文 token 预算"},
    };
    const auto it = labels.find(key);
    return it != labels.end() ? it->second : key;
}

std::vector<bool> settings_default_collapsed() {
    return std::vector<bool>(settings_param_groups().size(), false);
}

std::string settings_display_value(const SettingsParamRow& row) {
    if (is_toggle_key(row.key_)) {
        return row.value_ == "1" ? "ON" : "OFF";
    }
    return row.value_;
}

std::vector<SettingsDisplayLine> settings_display_lines(
    const std::vector<SettingsParamRow>& rows, const std::vector<bool>& collapsed) {
    std::vector<SettingsDisplayLine> out;
    const std::vector<SettingsParamGroupDef>& groups = settings_param_groups();
    for (std::size_t g = 0; g < groups.size(); ++g) {
        const bool folded = g < collapsed.size() && collapsed[g];
        SettingsDisplayLine header;
        header.kind_ = SettingsDisplayKind::group_header;
        header.group_ = static_cast<int>(g);
        header.label_ = groups[g].title_;
        header.expanded_ = !folded;
        out.push_back(std::move(header));
        if (folded) {
            continue;
        }
        for (const std::string& key : groups[g].keys_) {
            int row_index = -1;
            for (std::size_t i = 0; i < rows.size(); ++i) {
                if (rows[i].key_ == key) {
                    row_index = static_cast<int>(i);
                    break;
                }
            }
            if (row_index < 0) {
                continue;
            }
            const SettingsParamRow& row = rows[static_cast<std::size_t>(row_index)];
            SettingsDisplayLine line;
            line.kind_ = SettingsDisplayKind::param;
            line.group_ = static_cast<int>(g);
            line.row_ = row_index;
            line.label_ = settings_param_label(key) + " (" + key + ")";
            line.value_ = settings_display_value(row);
            if (row.source_ == SettingsParamSource::config) {
                line.note_ = "[config兜底]";
            } else if (row.source_ == SettingsParamSource::builtin) {
                line.note_ = "[默认]";
            }
            line.expanded_ = true;
            out.push_back(std::move(line));
        }
    }
    SettingsDisplayLine note;
    note.kind_ = SettingsDisplayKind::note;
    note.label_ = "采样（只读，未接入：Top K / 重复惩罚 / 存在惩罚由后端默认）";
    out.push_back(std::move(note));
    return out;
}

int settings_param_visible_height(int inner_height) {
    return std::max(1, inner_height - 4);
}

int settings_param_max_scroll(int line_count, int inner_height) {
    return settings_max_scroll(line_count, settings_param_visible_height(inner_height));
}

std::vector<std::string> settings_llama_card_lines(
    const std::vector<LlamaReleaseRow>& releases, const std::string& status) {
    std::vector<std::string> lines;
    lines.push_back("Runtime");
    lines.push_back("  运行环境: llama.cpp（--search llama，后端 search_cached）");
    lines.push_back("  更新渠道: GitHub releases（V 强制刷新，绕过缓存）");
    lines.push_back("  更新扩展包: 关闭（版本选择走 --install llama）");
    lines.push_back("  状态: " + status);
    lines.push_back("Engines & Frameworks");
    if (releases.empty()) {
        lines.push_back("  （无版本数据，按 V 获取/强制刷新）");
    } else {
        for (const LlamaReleaseRow& release : releases) {
            std::string line = "  " + release.tag_name_ + "  " + release.published_at_;
            if (release.prerelease_) {
                line += "  预发布";
            }
            line += "  附件 " + std::to_string(release.asset_count_);
            lines.push_back(std::move(line));
        }
    }
    lines.push_back("编译/下载进度见下载信息覆盖层（Ctrl+D）");
    return lines;
}

std::vector<std::string> settings_global_card_lines(const LingshuConfig& cfg) {
    std::vector<std::string> lines;
    lines.push_back("General");
    lines.push_back("  更新渠道: 稳定版（改动走 --set）");
    lines.push_back("  语言: 简体中文（终端 TUI）");
    lines.push_back("  服务端口 (port): " + std::to_string(cfg.port));
    lines.push_back("  模型根目录 (models_dir): " + cfg.models_dir);
    lines.push_back("  活动后端 (llama_backend): " + cfg.llama_backend);
    lines.push_back(std::string("  jit: ") + (cfg.jit ? "ON" : "OFF"));
    lines.push_back("  model_ttl: " + std::to_string(cfg.model_ttl));
    lines.push_back("  cache_ttl: " + std::to_string(cfg.cache_ttl));
    lines.push_back(std::string("  v1_auth: ") + (cfg.v1_auth ? "ON" : "OFF"));
    lines.push_back(std::string("  external_memory_control: ") +
                    (cfg.external_memory_control ? "ON" : "OFF"));
    lines.push_back("Hardware");
    lines.push_back("  GPU 卸载 / KV 缓存: 按模型 params.json 配置（见参数分区）");
    lines.push_back("Guardrails");
    lines.push_back("  kv_cache_budget_bytes(全局兜底): " +
                    std::to_string(cfg.kv_cache_budget_bytes));
    lines.push_back("  context_budget_tokens(全局兜底): " +
                    std::to_string(cfg.context_budget_tokens));
    for (const std::string& warning : cfg.warnings) {
        lines.push_back("  告警: " + warning);
    }
    lines.push_back("（只读；运行参数/预算键按模型写 params.json，全局键改动走 --set）");
    return lines;
}

int settings_lines_visible_height(int bounds_height) {
    return std::max(1, bounds_height - 4);
}

int settings_max_scroll(int line_count, int visible_height) {
    return std::max(0, line_count - std::max(1, visible_height));
}

} // namespace lingshu