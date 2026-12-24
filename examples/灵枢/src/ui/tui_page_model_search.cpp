/**
 * @file tui_page_model_search.cpp
 * @brief 模型搜索页（T5）：搜索输入 + 结果列表 + 详情 README 双级缓存渲染
 *
 * 页面经 T4 静态自注册接入（tui_register_page），不改主循环：
 *   - 搜索：经后端 POST /api/command search（后端内 search_cached 命中
 *     %TEMP%/lingshu/search 缓存时 0 网络），data JSON 由 search_page_logic
 *     解析为展示条目；结果列计数进边框标题
 *   - 详情：README 双级缓存（config/model/<owner>/<name>/README.md 持久层 ->
 *     %TEMP%/lingshu/readme 临时层 -> 魔搭 fetch_body 抓取并回写两级），
 *     命中缓存 0 网络；llama 分支无 readme 区，只显示版本信息提示（其数据
 *     服务设置页的 llama 版本信息）
 *   - 变体（T10C）：选中魔搭模型后按 repo_id 经 /api/command variants 取
 *     同一仓库的 .gguf 量化变体清单（后端按 repo_id 缓存，页面状态亦缓存，
 *     二次打开 0 网络），在详情列信息行与 README 之间以纯终端列表呈现
 *     Download Options，标出当前选中变体；llama 分支无该区块
 *   - 下载：只发 install 指令并按响应回显「下载已开始（task_id）」，选中
 *     变体时发送 {target, variant_path}；本页不轮询 GET /api/task；进度查看
 *     走全局下载信息覆盖层（Ctrl+D），按方案 2026-12-23 用户裁定，
 *     搜索页无 /api/task 轮询
 *   - 键位：search_page_route_key 纯函数分发（query/results/variants/detail
 *     四面板），Tab 在子面板间循环，Esc/Ctrl 组合键与数字键交回外壳
 *
 * 约束 C1：不被 LINGSHU_BUILD_UI 包裹；约束 C7：只 include UI/Terminal 头、
 * 标准库与本例自有头；约束 C10：只依赖控制台 VT 输出与原始输入。
 */

#include "ui/lingshu_tui_pages.h"
#include "ui/search_page_logic.h"

#include <algorithm>
#include <map>
#include <memory>
#include <utility>

#include "UI/Terminal/control/list_view.h"
#include "UI/Terminal/control/markdown_renderer.h"
#include "UI/Terminal/control/text_input.h"
#include "UI/Terminal/primitives.h"
#include "UI/Terminal/text_utils.h"
#include "commands/readme_cache.h"
#include "model_scope/http_fetch.h"
#include "model_scope/model_scope_client.h"
#include "roles/frontend_protocol.h"
#include "server/ctl_file.h"

namespace lingshu {
namespace {

namespace oc = ui::terminal::colors::opencode;

using TuiRect = ui::terminal::rect;

/// readme 单次抓取上限（魔搭 README 常态百 KB 内，4MB 作保护性上限）
constexpr long long kReadmeMaxBytes = 4LL * 1024 * 1024;

/// 搜索页状态（函数内静态：绘制与按键回调共用）
struct SearchPageState {
    std::unique_ptr<ui::terminal::text_input> query_;
    TuiRect query_area_{};                        ///< 输入框当前内区（resize 时重建）
    ui::terminal::list_view results_;             ///< 结果列表（高亮即选中）
    ui::terminal::terminal_markdown_renderer detail_;  ///< 详情 README 渲染器
    SearchPageData data_;                         ///< 本次搜索的解析结果
    SearchPane pane_ = SearchPane::query;         ///< 当前面板
    std::string status_;                          ///< 搜索/下载临时状态行（优先展示）
    std::string readme_status_;                   ///< readme 层级 / 错误提示
    int loaded_index_ = -1;                       ///< 已加载详情的条目下标（-1 = 未加载）
    std::map<std::string, VariantListData> variants_cache_;  ///< repo_id -> 变体清单（防重复联网）
    VariantListData variants_;                    ///< 当前详情的量化变体清单
    std::string variants_status_;                 ///< 变体清单获取失败提示
    int selected_variant_ = 0;                    ///< 当前选中变体下标
    int variant_scroll_ = 0;                      ///< 变体列表滚动偏移
    int variant_hover_ = -1;                      ///< 变体行悬浮下标（-1 = 无）
    int variant_rows_ = 0;                        ///< 上一帧变体区实际行数（含标题行）
};

SearchPageState& state() {
    static SearchPageState s;
    return s;
}

/// 面板下标（query=0 results=1 variants=2 detail=3），切面板环绕
int pane_index(SearchPane pane) {
    return static_cast<int>(pane);
}

SearchPane pane_from_index(int index) {
    return static_cast<SearchPane>((index + 4) % 4);
}

/// 切面板：无变体时跳过 variants 面板，保持三面板手感
SearchPane advance_pane(SearchPane from, int delta) {
    for (int step = 1; step <= 4; ++step) {
        const SearchPane next =
            pane_from_index(pane_index(from) + delta * step);
        if (next != SearchPane::variants ||
            !state().variants_.variants.empty()) {
            return next;
        }
    }
    return from;
}

/// 结果列是否有有效选中（高亮在条目范围内）
bool has_selection() {
    SearchPageState& s = state();
    const int index = s.results_.get_highlight();
    return !s.data_.entries.empty() && index >= 0 &&
           index < static_cast<int>(s.data_.entries.size());
}

/// 确保输入框存在且内区与当前版面一致（resize 时按新内区重建并保留文本）
void ensure_query_input(const TuiRect& area) {
    SearchPageState& s = state();
    const bool area_same = s.query_ && s.query_area_.x == area.x &&
                           s.query_area_.y == area.y &&
                           s.query_area_.width == area.width &&
                           s.query_area_.height == area.height;
    if (area_same) {
        return;
    }
    const std::string text = s.query_ ? s.query_->get_text() : std::string();
    ui::terminal::text_input_config cfg;
    cfg.show_border = false;
    cfg.foreground = oc::fg;
    cfg.background = oc::bg;
    cfg.placeholder = "输入模型关键字，Enter 搜索（llama 走 releases 分支）";
    s.query_ = std::make_unique<ui::terminal::text_input>(area, cfg);
    if (!text.empty()) {
        s.query_->set_text(text);
    }
    s.query_area_ = area;
}

/// readme 层级 -> 人读标签
const char* readme_layer_label(ReadmeLayer layer) {
    switch (layer) {
        case ReadmeLayer::persistent:
            return "持久缓存";
        case ReadmeLayer::temp:
            return "临时缓存";
        case ReadmeLayer::network:
            return "网络抓取已回写";
        default:
            return "未知";
    }
}

/// 结果列条目重建（高亮归首条）
void rebuild_result_list() {
    SearchPageState& s = state();
    s.results_.clear_items();
    for (std::size_t i = 0; i < s.data_.entries.size(); ++i) {
        s.results_.add_item(ui::terminal::list_view_item(
            static_cast<int>(i), s.data_.entries[i].id));
    }
    if (!s.data_.entries.empty()) {
        s.results_.set_highlight(0);
    }
}

/// 清空详情侧状态（换搜索词时调用）
void reset_detail_state() {
    SearchPageState& s = state();
    s.loaded_index_ = -1;
    s.readme_status_.clear();
    s.variants_ = VariantListData{};
    s.variants_status_.clear();
    s.selected_variant_ = 0;
    s.variant_scroll_ = 0;
    s.variant_hover_ = -1;
    s.variant_rows_ = 0;
    s.detail_.set_markdown(std::string());
}

/// 读 exe 旁 lingshu.ctl 取转发令牌；失败把人读原因写入 status
bool resolve_token(const TuiContext& ctx, std::string& token) {
    CtlInfo ctl;
    std::string ctl_error;
    if (!ctl_usable(ctx.exe_dir_, ctx.port_, ctl, ctl_error)) {
        state().status_ = "lingshu.ctl 不可用：" + ctl_error;
        return false;
    }
    token = ctl.token;
    return true;
}

/// 前置声明：do_search 成功后自动加载首条详情（定义在 do_search 之后）
void load_detail(const TuiContext& ctx, int index, bool force);

/// 搜索：POST /api/command search（后端 search_cached 命中缓存时 0 网络）
void do_search(const TuiContext& ctx) {
    SearchPageState& s = state();
    const std::string keyword = s.query_ ? s.query_->get_text() : std::string();
    if (keyword.empty()) {
        s.status_ = "请输入搜索关键字";
        return;
    }
    std::string token;
    if (!resolve_token(ctx, token)) {
        return;
    }
    s.status_ = "搜索中……";
    command_reply reply;
    int http_status = 0;
    std::string error;
    if (!forward_command(ctx.port_, token, "search", {keyword}, reply, http_status,
                        error)) {
        s.status_ = "后端不可达：" + error;
        return;
    }
    if (reply.code != 0) {
        s.status_ = "搜索失败：" + reply.error;
        return;
    }
    SearchPageData parsed;
    if (!parse_search_page_data(reply.data, parsed)) {
        s.data_ = SearchPageData{};
        rebuild_result_list();
        reset_detail_state();
        s.status_ = "搜索结果解析失败（缓存数据损坏时可重启后端重搜）";
        return;
    }
    s.data_ = std::move(parsed);
    rebuild_result_list();
    reset_detail_state();
    s.status_.clear();  // 命中计数展示在结果列标题，成功不占状态行
    if (!s.data_.entries.empty()) {
        // 搜索成功后自动加载首条详情（readme 双级缓存，命中 0 网络）；
        // 不强制切面板：停留在输入框便于连续输入，详情在右侧同步展示
        load_detail(ctx, 0, true);
    }
}

/// 变体区当前可视行数（含标题行）
int variant_rows_for_state() {
    return state().variant_rows_;
}

/// 变体滚动偏移钳制
void clamp_variant_scroll() {
    SearchPageState& s = state();
    const int max_scroll = variant_max_scroll(
        static_cast<int>(s.variants_.variants.size()), variant_rows_for_state());
    s.variant_scroll_ = (std::max)(0, (std::min)(s.variant_scroll_, max_scroll));
}

/// 当前选中变体的仓库内 path（无变体时为空串）
std::string current_variant_path() {
    const SearchPageState& s = state();
    if (s.data_.is_llama || s.variants_.variants.empty()) {
        return std::string();
    }
    const int index = s.selected_variant_;
    if (index < 0 || index >= static_cast<int>(s.variants_.variants.size())) {
        return std::string();
    }
    return s.variants_.variants[static_cast<std::size_t>(index)].path;
}

/// 选中指定变体并让它落在可视区内
void select_variant(int index) {
    SearchPageState& s = state();
    const int count = static_cast<int>(s.variants_.variants.size());
    if (count <= 0) {
        return;
    }
    s.selected_variant_ = (std::max)(0, (std::min)(index, count - 1));
    const int rows = variant_rows_for_state();
    const int visible = (std::max)(0, rows - 1);
    if (visible > 0) {
        if (s.selected_variant_ < s.variant_scroll_) {
            s.variant_scroll_ = s.selected_variant_;
        } else if (s.selected_variant_ >= s.variant_scroll_ + visible) {
            s.variant_scroll_ = s.selected_variant_ - visible + 1;
        }
    }
    clamp_variant_scroll();
}

/// 按导航键移动变体选中（线性 Home/End/上下与翻页）
void move_variant_by_key(int key) {
    const SearchPageState& s = state();
    const int count = static_cast<int>(s.variants_.variants.size());
    if (count <= 0) {
        return;
    }
    int next = s.selected_variant_;
    if (key == kSearchKeyUp) next -= 1;
    else if (key == kSearchKeyDown) next += 1;
    else if (key == kSearchKeyPageUp) next -= 3;
    else if (key == kSearchKeyPageDown) next += 3;
    else if (key == kSearchKeyHome) next = 0;
    else if (key == kSearchKeyEnd) next = count - 1;
    select_variant(next);
}

/// 取量化变体清单：命中页面缓存或后端缓存均为 0 网络；llama 分支不调用
void load_variants(const TuiContext& ctx, const std::string& repo_id) {
    SearchPageState& s = state();
    s.variants_ = VariantListData{};
    s.variants_status_.clear();
    s.selected_variant_ = 0;
    s.variant_scroll_ = 0;
    s.variant_hover_ = -1;
    s.variant_rows_ = 0;
    const auto cached = s.variants_cache_.find(repo_id);
    if (cached != s.variants_cache_.end()) {
        s.variants_ = cached->second;
        return;
    }
    CtlInfo ctl;
    std::string ctl_error;
    if (!ctl_usable(ctx.exe_dir_, ctx.port_, ctl, ctl_error)) {
        s.variants_status_ = "变体清单不可用：" + ctl_error;
        return;
    }
    command_reply reply;
    int http_status = 0;
    std::string error;
    if (!forward_command(ctx.port_, ctl.token, "variants", {repo_id}, reply,
                         http_status, error)) {
        s.variants_status_ = "变体清单获取失败：" + error;
        return;
    }
    if (reply.code != 0) {
        s.variants_status_ = "变体清单获取失败：" + reply.error;
        return;
    }
    VariantListData parsed;
    if (!parse_variants_data(reply.data, parsed) || parsed.variants.empty()) {
        s.variants_status_ = "变体清单解析失败";
        return;
    }
    s.variants_cache_[repo_id] = parsed;
    s.variants_ = std::move(parsed);
    clamp_variant_scroll();
}

/// 加载条目详情：llama 分支无 readme；魔搭分支走 readme 双级缓存与变体清单
void load_detail(const TuiContext& ctx, int index, bool force) {
    SearchPageState& s = state();
    if (index < 0 || index >= static_cast<int>(s.data_.entries.size())) {
        return;
    }
    if (!force && index == s.loaded_index_) {
        return;
    }
    const SearchEntry entry = s.data_.entries[index];
    s.loaded_index_ = index;
    s.detail_.set_markdown(std::string());

    if (s.data_.is_llama) {
        // llama 分支详情不显示 readme 与量化变体（其数据服务设置页版本信息）
        s.readme_status_ = "llama 分支不显示 readme（版本信息见设置页）";
        s.variants_ = VariantListData{};
        s.variants_status_.clear();
        s.selected_variant_ = 0;
        s.variant_scroll_ = 0;
        s.variant_hover_ = -1;
        return;
    }

    const std::string repo_id = entry.id;
    load_variants(ctx, repo_id);
    s.readme_status_ = "readme 加载中……";
    auto fetcher = [&repo_id](std::string& out_content,
                              std::string& out_error) -> int {
        const std::string url =
            ModelScopeClient::download_file_url(repo_id, "README.md");
        FetchStats stats;
        if (!fetch_body(url, "GET", "", kReadmeMaxBytes, out_content, stats,
                        out_error)) {
            if (out_error.empty()) {
                out_error = "readme 下载失败";
            }
            return 1;
        }
        return 0;
    };
    const ReadmeResolveResult result =
        readme_resolved(entry.id, ctx.exe_dir_, std::filesystem::temp_directory_path(),
                        fetcher);
    if (!result.ok) {
        s.readme_status_ = "readme 不可用：" + result.error;
        return;
    }
    // 内容只在本函数变化时重装入，逐帧绘制不重复解析
    s.detail_.set_markdown(result.content);
    s.readme_status_ = std::string("readme：") + readme_layer_label(result.layer);
    if (!result.cache_error.empty()) {
        s.readme_status_ += "（回写告警：" + result.cache_error + "）";
    }
}

/// 下载：只发 install 指令并回显「下载已开始」，不轮询 GET /api/task
void do_install(const TuiContext& ctx) {
    SearchPageState& s = state();
    if (!has_selection()) {
        s.status_ = "无选中条目，先在结果列选中模型";
        return;
    }
    const std::string target = s.data_.entries[s.results_.get_highlight()].id;
    std::string token;
    if (!resolve_token(ctx, token)) {
        return;
    }
    s.status_ = "下载指令已发送……";
    command_reply reply;
    int http_status = 0;
    std::string error;
    const std::vector<std::string> args =
        install_command_args(target, current_variant_path());
    if (!forward_command(ctx.port_, token, "install", args, reply, http_status,
                         error)) {
        s.status_ = "后端不可达：" + error;
        return;
    }
    if (reply.code != 0) {
        s.status_ = "下载失败：" + reply.error;
        return;
    }
    // 方案 2026-12-23 裁定：本页只回显下载已开始；进度看全局覆盖层（Ctrl+D）
    const std::string task_id = install_task_id(reply.data);
    if (task_id.empty()) {
        s.status_ = "下载已开始（" + target + "，后端未返回 task_id）";
    } else {
        s.status_ = "下载已开始（" + target + "，task " + task_id +
                    "），Ctrl+D 查看进度";
    }
}

/// 详情信息行（魔搭条目 / llama 条目两种形态）
std::string build_info_line() {
    const SearchPageState& s = state();
    const int index = s.results_.get_highlight();
    if (index < 0 || index >= static_cast<int>(s.data_.entries.size())) {
        return "在结果列选择模型后展示详情";
    }
    const SearchEntry& entry = s.data_.entries[static_cast<std::size_t>(index)];
    if (s.data_.is_llama) {
        std::string line = entry.id;
        if (!entry.name.empty()) {
            line += "  " + entry.name;
        }
        if (!entry.extra.empty()) {
            line += "  " + entry.extra;
        }
        return line;
    }
    std::string line = entry.id;
    if (!entry.chinese_name.empty()) {
        line += "  " + entry.chinese_name;
    }
    line += "  " + search_human_size(entry.size);
    if (entry.downloads > 0) {
        line += "  下载 " + std::to_string(entry.downloads);
    }
    if (!entry.license.empty()) {
        line += "  " + entry.license;
    }
    return line;
}

/// 页绘制：搜索行 / 结果列 / 详情列（版面过小只画提示）
void draw_search_page(ui::terminal::canvas& cvs, const TuiContext& ctx,
                      const TuiRect& bounds, bool focused) {
    SearchPageState& s = state();
    const SearchPageLayout layout = search_page_layout(bounds);
    if (!layout.valid) {
        ui::terminal::primitives::draw_aligned_text(
            cvs, bounds, "内容区过小（最小 30x8），请调整窗口",
            ui::terminal::horizontal_align::center,
            ui::terminal::vertical_align::center, oc::dim, oc::bg);
        return;
    }

    // 焦点在页且当前面板是输入框时才闪输入光标
    ensure_query_input(TuiRect{layout.query_.x + 1, layout.query_.y + 1,
                               layout.query_.width - 2, layout.query_.height - 2});
    s.query_->set_cursor_visible(focused && s.pane_ == SearchPane::query);

    auto title_color = [&s, focused](SearchPane pane) {
        if (!focused) {
            return oc::dim;
        }
        return s.pane_ == pane ? oc::accent : oc::title;
    };

    // 顶部搜索行
    ui::terminal::primitives::draw_titled_border(
        cvs, layout.query_, "搜索", ui::terminal::border_style::single, oc::border,
        oc::bg, title_color(SearchPane::query), oc::bg);
    s.query_->render(cvs);

    // 左侧结果列（标题带命中计数）
    const std::string results_title =
        s.data_.entries.empty() ? std::string("结果")
                                : ("结果 " + std::to_string(s.data_.entries.size()));
    ui::terminal::primitives::draw_titled_border(
        cvs, layout.list_, results_title, ui::terminal::border_style::single,
        oc::border, oc::bg, title_color(SearchPane::results), oc::bg);
    {
        ui::terminal::list_view_config& cfg = s.results_.get_config();
        if (s.pane_ == SearchPane::results && focused) {
            cfg.selected_fg = oc::bg;
            cfg.selected_bg = oc::accent;
        } else {
            cfg.selected_fg = oc::fg;
            cfg.selected_bg = oc::dim;
        }
        s.results_.render(cvs, TuiRect{layout.list_.x + 1, layout.list_.y + 1,
                                       layout.list_.width - 2,
                                       layout.list_.height - 2});
    }

    // 右侧详情列：信息行 + 状态行 + Download Options 变体区 + README 渲染区
    ui::terminal::primitives::draw_titled_border(
        cvs, layout.detail_, "详情", ui::terminal::border_style::single, oc::border,
        oc::bg, title_color(SearchPane::detail), oc::bg);
    s.variant_rows_ = detail_variant_rows(
        static_cast<int>(s.variants_.variants.size()), layout.detail_);
    clamp_variant_scroll();
    const TuiRect inner{layout.detail_.x + 1, layout.detail_.y + 1,
                        layout.detail_.width - 2, layout.detail_.height - 2};
    if (inner.width > 0 && inner.height > 0) {
        cvs.draw_text_bounded(inner.x, inner.y, inner.width, build_info_line(),
                              oc::fg, oc::bg);
        if (inner.height >= 2) {
            const DetailStatusLine line = detail_status_line(
                s.status_, s.readme_status_, s.variants_status_);
            cvs.draw_text_bounded(inner.x, inner.y + 1, inner.width, line.text,
                                  line.transient ? oc::accent : oc::dim, oc::bg);
        }
        if (s.variant_rows_ > 0) {
            const TuiRect var_rect =
                detail_variants_rect(layout.detail_, s.variant_rows_);
            cvs.draw_rect(var_rect, U' ', oc::fg, oc::bg,
                          ui::terminal::fill_mode::filled);
            const std::string header =
                "Download Options  (" + std::to_string(s.variants_.variants.size()) +
                " 个量化变体, v 切换)";
            cvs.draw_text_bounded(var_rect.x, var_rect.y, var_rect.width, header,
                                  title_color(SearchPane::variants), oc::bg);
            const int visible = s.variant_rows_ - 1;
            for (int row = 0; row < visible; ++row) {
                const int index = s.variant_scroll_ + row;
                if (index < 0 ||
                    index >= static_cast<int>(s.variants_.variants.size())) {
                    break;
                }
                const ModelVariant& variant =
                    s.variants_.variants[static_cast<std::size_t>(index)];
                const bool selected = index == s.selected_variant_;
                const bool hovered = index == s.variant_hover_;
                const std::string line =
                    std::string(selected ? "> " : "  ") +
                    format_variant_line(variant) +
                    (selected ? "  [选中]" : std::string());
                const auto fg = selected ? ((s.pane_ == SearchPane::variants &&
                                             focused) ? oc::bg
                                                      : oc::accent)
                                         : (hovered ? oc::accent : oc::fg);
                const auto bg = (selected && s.pane_ == SearchPane::variants &&
                                 focused)
                                    ? oc::accent
                                    : oc::bg;
                cvs.draw_text_bounded(var_rect.x, var_rect.y + 1 + row,
                                      var_rect.width, line, fg, bg);
            }
        }
        if (inner.height >= 3) {
            const TuiRect md_area =
                detail_readme_rect(layout.detail_, s.variant_rows_);
            s.detail_.set_bounds(md_area);
            s.detail_.render(cvs);
        }
    }

    (void)ctx;
}

/// 结果列内区（与 draw_search_page 的 render 区域一致）
TuiRect results_inner_rect(const SearchPageLayout& layout) {
    return search_inner_rect(layout.list_);
}

/// 页鼠标：三块子矩形直接命中（多分栏下点击/滚轮无需先切焦点）
bool search_page_mouse(const ui::terminal::terminal_mouse_event& mouse,
                       const TuiContext& ctx, const TuiRect& bounds, bool focused) {
    if (!focused) return false;
    SearchPageState& s = state();
    const TuiRect inner{bounds.x + 1, bounds.y + 1,
                        (std::max)(0, bounds.width - 2),
                        (std::max)(0, bounds.height - 2)};
    const SearchPageLayout layout = search_page_layout(inner);
    if (!layout.valid) return false;

    const SearchMouseHit hit = search_page_hit_test(
        mouse, layout, s.results_.get_scroll_offset(), s.variant_rows_,
        s.variant_scroll_);
    const TuiRect list = results_inner_rect(layout);
    const TuiRect md = detail_readme_rect(layout.detail_, s.variant_rows_);
    auto clear_hover = [&]() {
        if (s.query_) s.query_->set_hovered(false);
        s.results_.set_hovered(false);
        s.detail_.set_hovered(false);
        s.variant_hover_ = -1;
    };

    switch (hit.action_) {
        case SearchMouseAction::hover_query:
            clear_hover();
            if (s.query_) s.query_->set_hovered(true);
            return true;
        case SearchMouseAction::hover_results:
            clear_hover();
            s.results_.handle_mouse(mouse, list);
            return true;
        case SearchMouseAction::hover_detail:
            clear_hover();
            s.detail_.set_hovered(true);
            return true;
        case SearchMouseAction::click_query:
            clear_hover();
            s.pane_ = SearchPane::query;
            ensure_query_input(s.query_area_);
            s.query_->handle_mouse(mouse, 0, 0);
            return true;
        case SearchMouseAction::click_results:
        case SearchMouseAction::activate_results:
            clear_hover();
            s.pane_ = SearchPane::results;
            s.results_.handle_mouse(mouse, list);
            load_detail(ctx, s.results_.get_highlight(),
                        hit.action_ == SearchMouseAction::activate_results);
            return true;
        case SearchMouseAction::wheel_results:
            s.pane_ = SearchPane::results;
            s.results_.handle_mouse(mouse, list);
            return true;
        case SearchMouseAction::click_detail:
            clear_hover();
            s.pane_ = SearchPane::detail;
            return true;
        case SearchMouseAction::wheel_detail:
            s.pane_ = SearchPane::detail;
            s.detail_.handle_mouse(mouse, md);
            return true;
        case SearchMouseAction::hover_variants:
            clear_hover();
            s.variant_hover_ = (hit.value_ >= 0 &&
                                hit.value_ < static_cast<int>(s.variants_.variants.size()))
                                   ? hit.value_
                                   : -1;
            return true;
        case SearchMouseAction::click_variants:
            clear_hover();
            s.pane_ = SearchPane::variants;
            if (hit.value_ >= 0 &&
                hit.value_ < static_cast<int>(s.variants_.variants.size())) {
                select_variant(hit.value_);
            }
            return true;
        case SearchMouseAction::wheel_variants:
            s.pane_ = SearchPane::variants;
            select_variant(s.selected_variant_ + (hit.value_ > 0 ? 3 : -3));
            return true;
        case SearchMouseAction::none:
        default:
            clear_hover();
            return false;
    }
}

/// 页按键：search_page_route_key 分发（返回 true = 页内消费）
bool search_page_key(int key, const TuiContext& ctx, const TuiRect& bounds,
                     bool focused) {
    if (!focused) {
        return false;
    }
    (void)bounds;
    SearchPageState& s = state();
    // Tab 由 search_page_route_key 分发为 pane_next（无变体时跳过 variants；
    // Esc 仍交全局回导航）
    const SearchPageDecision decision = search_page_route_key(
        key, s.pane_, has_selection(), !s.variants_.variants.empty());
    switch (decision.action_) {
        case SearchPageAction::pass:
            return false;
        case SearchPageAction::none:
            return true;
        case SearchPageAction::edit_query:
            ensure_query_input(s.query_area_);
            if (s.query_) {
                s.query_->handle_key(decision.value_);
            }
            return true;
        case SearchPageAction::start_search:
            do_search(ctx);
            return true;
        case SearchPageAction::redirect_results:
            s.pane_ = SearchPane::results;
            s.results_.handle_key(decision.value_);
            load_detail(ctx, s.results_.get_highlight(), false);
            return true;
        case SearchPageAction::pane_prev:
            s.pane_ = advance_pane(s.pane_, -1);
            return true;
        case SearchPageAction::pane_next:
            s.pane_ = advance_pane(s.pane_, 1);
            return true;
        case SearchPageAction::move_results:
            s.results_.handle_key(decision.value_);
            load_detail(ctx, s.results_.get_highlight(), false);
            return true;
        case SearchPageAction::scroll_detail:
            s.detail_.handle_key(decision.value_);
            return true;
        case SearchPageAction::activate_result:
            // Enter 在结果列：强制重载详情（readme 失败时可重试）
            load_detail(ctx, s.results_.get_highlight(), true);
            return true;
        case SearchPageAction::move_variants:
            move_variant_by_key(decision.value_);
            return true;
        case SearchPageAction::focus_variants:
            s.pane_ = SearchPane::variants;
            return true;
        case SearchPageAction::prev_variant:
            select_variant(s.selected_variant_ - 1);
            return true;
        case SearchPageAction::next_variant:
            select_variant(s.selected_variant_ + 1);
            return true;
        case SearchPageAction::install:
            do_install(ctx);
            return true;
    }
    return true;
}

/// 静态自注册：main 之前完成，主循环零改动（tui.md 第 8 章口径）
struct ModelSearchPageRegistrar {
    ModelSearchPageRegistrar() {
        TuiPageDef def = tui_default_page_def(TuiPageId::model_search);
        def.title_ = "模型搜索";
        def.draw_ = draw_search_page;
        def.on_key_ = search_page_key;
        def.on_mouse_ = search_page_mouse;
        def.focusable_ = true;
        tui_register_page(def);
    }
} g_model_search_page_registrar;

} // namespace
} // namespace lingshu