/// @file test_lingshu_model_search.cpp
/// @brief 灵枢 T5 模型搜索页与 README 双级缓存单元测试（debug::test 框架）
///
/// 覆盖 T5 质量门：
/// - 搜索页纯逻辑：版面切分（含过小退化）、结果解析（魔搭 / llama 双分支 /
///   损坏 JSON）、键位分发表（三面板 + Ctrl 码页交回外壳 + 数字键口径）
/// - README 双级缓存层级：持久命中 / 临时命中 / 网络回写两级 / 二次详情 0 fetch
/// - README 路径推导：临时键规则（斜杠归一）与持久两级 / 一级目录
/// - llama 分支无 readme：readme_supported 判否且不调 fetcher
/// - 搜索缓存口径：二次搜索命中 %TEMP% 缓存时 fetcher 调用 0 次
/// - 下载覆盖层：开合键位、10s 轮询节流判定（打开才轮、关闭即停）、
///   tasks（state/download/build）与 running_models 的解析渲染行
/// - markdown_renderer 中文渲染不按字节碎裂 + 段落按 bounds 裁剪（库侧修复回归）
///
/// 全部离线：网络经注入 fetcher 桩，不发真实请求。

#include <debug/test.hpp>

#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "UI/Terminal/canvas.h"
#include "UI/Terminal/control/markdown_renderer.h"
#include "UI/Terminal/control/text_input.h"
#include "UI/Terminal/text_utils.h"
#include "commands/readme_cache.h"
#include "commands/search_cache.h"
#include "config/path_text.h"
#include "roles/frontend_protocol.h"
#include "ui/lingshu_tui_pages.h"
#include "ui/search_page_logic.h"

namespace fs = std::filesystem;

namespace {

fs::path make_test_dir(const char* name) {
    const fs::path dir = fs::temp_directory_path() / lingshu::path_from_utf8(name);
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir, ec);
    return dir;
}

void write_raw(const fs::path& path, const std::string& text) {
    std::error_code ec;
    fs::create_directories(path.parent_path(), ec);
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(text.data(), static_cast<std::streamsize>(text.size()));
}

/// 计数 fetcher 桩：记录调用次数并返回固定正文
struct CountingFetcher {
    int calls = 0;
    std::string payload = "# 来自网络的 README";

    int operator()(std::string& out_content, std::string& out_error) {
        out_error.clear();
        ++calls;
        out_content = payload;
        return 0;
    }
};

/// 搜索结果 data JSON（魔搭分支，字段与 command_router 的 summary_to_json 同形）
const char* const kModelsData =
    "{\"query\":\"Qwen\",\"total_count\":2,\"models\":["
    "{\"id\":\"Qwen/Qwen2.5-0.5B\",\"path\":\"Qwen\","
    "\"name\":\"Qwen2.5-0.5B\",\"chinese_name\":\"通义千问\","
    "\"downloads\":1234,\"license\":\"apache-2.0\",\"size\":999604128},"
    "{\"id\":\"Qwen/Qwen2.5-7B\",\"path\":\"Qwen\","
    "\"name\":\"Qwen2.5-7B\",\"chinese_name\":\"\","
    "\"downloads\":99,\"license\":\"qwen\",\"size\":0}]}";

/// 搜索结果 data JSON（llama 分支，releases 形态）
const char* const kLlamaData =
    "{\"source\":\"github\",\"repo\":\"ggml-org/llama.cpp\","
    "\"rate_remaining\":60,\"releases\":["
    "{\"tag_name\":\"b4823\",\"name\":\"LLaMA\",\"draft\":false,"
    "\"prerelease\":false,\"published_at\":\"2026-12-20T00:00:00Z\","
    "\"assets\":[]}]}";

} // namespace

// ==================== 搜索页纯逻辑 ====================

// 版面切分：搜索行占满宽、结果列约三分之一、详情列吃剩余并隔 1 列
DEBUG_TEST(lingshu_model_search, layout_partitions) {
    const lingshu::SearchPageLayout layout =
        lingshu::search_page_layout(ui::terminal::rect{5, 2, 90, 30});
    DEBUG_EXPECT_TRUE(layout.valid);
    DEBUG_EXPECT_EQ(layout.query_.x, 5);
    DEBUG_EXPECT_EQ(layout.query_.y, 2);
    DEBUG_EXPECT_EQ(layout.query_.width, 90);
    DEBUG_EXPECT_EQ(layout.query_.height, lingshu::kSearchPageQueryHeight);
    DEBUG_EXPECT_EQ(layout.list_.y, 2 + lingshu::kSearchPageQueryHeight);
    DEBUG_EXPECT_EQ(layout.list_.height, 30 - lingshu::kSearchPageQueryHeight);
    DEBUG_EXPECT_EQ(layout.detail_.x, layout.list_.x + layout.list_.width + 1);
    DEBUG_EXPECT_EQ(layout.detail_.x + layout.detail_.width, 5 + 90);
    DEBUG_EXPECT_TRUE(layout.list_.width >= 14);
    DEBUG_EXPECT_TRUE(layout.detail_.width >= 10);
}

// 版面过小：三块给零矩形且 valid = false（页面画「内容区过小」提示）
DEBUG_TEST(lingshu_model_search, layout_too_small_degenerates) {
    const lingshu::SearchPageLayout narrow =
        lingshu::search_page_layout(ui::terminal::rect{0, 0, 29, 30});
    DEBUG_EXPECT_FALSE(narrow.valid);
    const lingshu::SearchPageLayout short_area =
        lingshu::search_page_layout(ui::terminal::rect{0, 0, 90, 7});
    DEBUG_EXPECT_FALSE(short_area.valid);
    const lingshu::SearchPageLayout ok =
        lingshu::search_page_layout(ui::terminal::rect{0, 0, 30, 8});
    DEBUG_EXPECT_TRUE(ok.valid);
}

// 结果解析：魔搭分支读 models[]（含中文名与大小字段）
DEBUG_TEST(lingshu_model_search, parse_models_branch) {
    lingshu::SearchPageData data;
    DEBUG_EXPECT_TRUE(lingshu::parse_search_page_data(kModelsData, data));
    DEBUG_EXPECT_FALSE(data.is_llama);
    DEBUG_EXPECT_STREQ(data.query.c_str(), "Qwen");
    DEBUG_EXPECT_EQ(data.total_count, 2);
    DEBUG_EXPECT_EQ(data.entries.size(), 2);
    DEBUG_EXPECT_STREQ(data.entries[0].id.c_str(), "Qwen/Qwen2.5-0.5B");
    DEBUG_EXPECT_STREQ(data.entries[0].chinese_name.c_str(), "通义千问");
    DEBUG_EXPECT_EQ(data.entries[0].downloads, 1234);
    DEBUG_EXPECT_EQ(data.entries[0].size, 999604128);
    DEBUG_EXPECT_STREQ(data.entries[1].id.c_str(), "Qwen/Qwen2.5-7B");
}

// 结果解析：llama 分支读 releases[]，is_llama = true（详情无 readme 区）
DEBUG_TEST(lingshu_model_search, parse_llama_branch) {
    lingshu::SearchPageData data;
    DEBUG_EXPECT_TRUE(lingshu::parse_search_page_data(kLlamaData, data));
    DEBUG_EXPECT_TRUE(data.is_llama);
    DEBUG_EXPECT_EQ(data.entries.size(), 1);
    DEBUG_EXPECT_STREQ(data.entries[0].id.c_str(), "b4823");
    DEBUG_EXPECT_STREQ(data.entries[0].extra.c_str(), "2026-12-20T00:00:00Z");
    DEBUG_EXPECT_EQ(data.total_count, 1);
}

// 结果解析：损坏与缺分支 JSON 一律 false 且输出清空
DEBUG_TEST(lingshu_model_search, parse_corrupt_json_rejected) {
    lingshu::SearchPageData data;
    DEBUG_EXPECT_FALSE(lingshu::parse_search_page_data("{ broken", data));
    DEBUG_EXPECT_FALSE(lingshu::parse_search_page_data("\"[]\"", data));
    DEBUG_EXPECT_FALSE(
        lingshu::parse_search_page_data("{\"total_count\":1}", data));
    DEBUG_EXPECT_TRUE(data.entries.empty());
}

// 大小人读：0 / 字节 / KB / GB 三档口径
DEBUG_TEST(lingshu_model_search, human_size_units) {
    DEBUG_EXPECT_STREQ(lingshu::search_human_size(0).c_str(), "0 B");
    DEBUG_EXPECT_STREQ(lingshu::search_human_size(512).c_str(), "512 B");
    DEBUG_EXPECT_STREQ(lingshu::search_human_size(1536).c_str(), "1.5 KB");
    DEBUG_EXPECT_STREQ(lingshu::search_human_size(5LL * 1024 * 1024 * 1024).c_str(),
                       "5.0 GB");
}

// 键位分发：Esc/Ctrl 码页/鼠标折键交回外壳（含 Ctrl+H/I/J/M 不绑定）
DEBUG_TEST(lingshu_model_search, route_key_passes_shell_keys) {
    using lingshu::SearchPageAction;
    using lingshu::SearchPane;
    const int shell_keys[] = {
        27, 3,
        ui::terminal::terminal_ui_manager::ctrl_key('C'),
        ui::terminal::terminal_ui_manager::ctrl_key('D'),
        ui::terminal::terminal_ui_manager::ctrl_key('T'),
        ui::terminal::terminal_ui_manager::ctrl_key('H'),
        ui::terminal::terminal_ui_manager::ctrl_key('I'),
        ui::terminal::terminal_ui_manager::ctrl_key('J'),
        ui::terminal::terminal_ui_manager::ctrl_key('M'),
        ui::terminal::terminal_ui_manager::ctrl_key('V'),
        0x0300, 0x0305};
    const SearchPane panes[] = {SearchPane::query, SearchPane::results,
                                SearchPane::detail};
    for (SearchPane pane : panes) {
        for (int key : shell_keys) {
            const lingshu::SearchPageDecision decision =
                lingshu::search_page_route_key(key, pane, true);
            DEBUG_EXPECT_TRUE(decision.action_ == SearchPageAction::pass);
        }
        // Tab 由搜索页消费，在子面板间循环（与 tui.md §11 一致）
        DEBUG_EXPECT_TRUE(
            lingshu::search_page_route_key(lingshu::kSearchKeyTab, pane, true)
                .action_ == SearchPageAction::pane_next);
    }
}

// 键位分发：三面板的 Enter 语义与导航键归属
DEBUG_TEST(lingshu_model_search, route_key_enter_and_navigation) {
    using lingshu::SearchPageAction;
    using lingshu::SearchPane;
    // Enter：query 搜索 / results 选中详情 / detail 下载
    DEBUG_EXPECT_TRUE(lingshu::search_page_route_key(13, SearchPane::query, false)
                          .action_ == SearchPageAction::start_search);
    DEBUG_EXPECT_TRUE(lingshu::search_page_route_key(13, SearchPane::results, true)
                          .action_ == SearchPageAction::activate_result);
    DEBUG_EXPECT_TRUE(lingshu::search_page_route_key(13, SearchPane::detail, true)
                          .action_ == SearchPageAction::install);
    // 无选中时 Enter 不触发动作（消费但不做事）
    DEBUG_EXPECT_TRUE(lingshu::search_page_route_key(13, SearchPane::detail, false)
                          .action_ == SearchPageAction::none);
    // query 的上下翻页转去结果列，Home/End 留给输入框光标
    const lingshu::SearchPageDecision down =
        lingshu::search_page_route_key(0x0101, SearchPane::query, false);
    DEBUG_EXPECT_TRUE(down.action_ == SearchPageAction::redirect_results);
    DEBUG_EXPECT_EQ(down.value_, 0x0101);
    DEBUG_EXPECT_TRUE(lingshu::search_page_route_key(0x0105, SearchPane::query, false)
                          .action_ == SearchPageAction::edit_query);
    // results 导航键移高亮；detail 同键滚动详情
    DEBUG_EXPECT_TRUE(
        lingshu::search_page_route_key(0x0101, SearchPane::results, true)
            .action_ == SearchPageAction::move_results);
    DEBUG_EXPECT_TRUE(
        lingshu::search_page_route_key(0x0101, SearchPane::detail, true)
            .action_ == SearchPageAction::scroll_detail);
    // 左右切面板（query 面板的左右归输入框光标）
    DEBUG_EXPECT_TRUE(
        lingshu::search_page_route_key(0x0103, SearchPane::results, true)
            .action_ == SearchPageAction::pane_next);
    DEBUG_EXPECT_TRUE(
        lingshu::search_page_route_key(0x0102, SearchPane::detail, true)
            .action_ == SearchPageAction::pane_prev);
    DEBUG_EXPECT_TRUE(
        lingshu::search_page_route_key(0x0103, SearchPane::query, false)
            .action_ == SearchPageAction::edit_query);
    // 数字键：query 进输入框（打字），results/detail 交回外壳（全局 1-5 切页）
    DEBUG_EXPECT_TRUE(
        lingshu::search_page_route_key('5', SearchPane::query, false)
            .action_ == SearchPageAction::edit_query);
    DEBUG_EXPECT_TRUE(
        lingshu::search_page_route_key('5', SearchPane::results, true)
            .action_ == SearchPageAction::pass);
    // 安装键 i：有选中时在 results/detail 都触发下载，query 面板归打字
    DEBUG_EXPECT_TRUE(
        lingshu::search_page_route_key('i', SearchPane::detail, true)
            .action_ == SearchPageAction::install);
    DEBUG_EXPECT_TRUE(
        lingshu::search_page_route_key('i', SearchPane::results, true)
            .action_ == SearchPageAction::install);
    DEBUG_EXPECT_TRUE(
        lingshu::search_page_route_key('i', SearchPane::results, false)
            .action_ == SearchPageAction::pass);
    DEBUG_EXPECT_TRUE(
        lingshu::search_page_route_key('i', SearchPane::query, false)
            .action_ == SearchPageAction::edit_query);
}

// 搜索输入框退格与 Delete：路由送 edit_query，text_input 实际删除 ASCII 与 UTF-8 中文
DEBUG_TEST(lingshu_model_search, query_backspace_and_delete) {
    using lingshu::SearchPageAction;
    using lingshu::SearchPane;
    const int backspace = 8;
    const int delete_key = 0x0104;
    DEBUG_EXPECT_TRUE(lingshu::search_page_route_key(backspace, SearchPane::query, false)
                          .action_ == SearchPageAction::edit_query);
    DEBUG_EXPECT_TRUE(lingshu::search_page_route_key(delete_key, SearchPane::query, false)
                          .action_ == SearchPageAction::edit_query);
    DEBUG_EXPECT_FALSE(lingshu::search_is_printable(backspace));
    DEBUG_EXPECT_FALSE(lingshu::search_is_printable(delete_key));
    DEBUG_EXPECT_TRUE(lingshu::search_is_printable(static_cast<int>('a')));
    DEBUG_EXPECT_TRUE(lingshu::search_is_printable(0x4E2D));  // 中

    // 非空 ASCII 查询：退格删末字符、Delete 删光标处字符
    ui::terminal::text_input ti(ui::terminal::rect{0, 0, 30, 3});
    ti.set_text("abc");
    ti.handle_key(backspace);
    DEBUG_EXPECT_STREQ(ti.get_text().c_str(), "ab");
    ti.set_cursor_position(1);
    ti.handle_key(delete_key);
    DEBUG_EXPECT_STREQ(ti.get_text().c_str(), "a");

    // UTF-8 中文查询：退格按码点删整字，Delete 按码点删光标后整字
    ti.set_text("中文模型");
    ti.handle_key(backspace);
    DEBUG_EXPECT_STREQ(ti.get_text().c_str(), "中文模");
    ti.set_cursor_position(0);
    ti.handle_key(delete_key);
    DEBUG_EXPECT_STREQ(ti.get_text().c_str(), "文模");
}

// 搜索页三块子矩形鼠标命中：输入框定位、结果列点击/滚轮、详情列滚轮
DEBUG_TEST(lingshu_model_search, mouse_hit_test_three_panes) {
    using lingshu::SearchMouseAction;
    const lingshu::SearchPageLayout layout =
        lingshu::search_page_layout(ui::terminal::rect{0, 0, 50, 12});
    DEBUG_EXPECT_TRUE(layout.valid);
    auto make = [](ui::terminal::terminal_mouse_event::kind type, int x, int y,
                   int wheel = 0,
                   int button = 1) {
        ui::terminal::terminal_mouse_event m;
        m.type = type;
        m.x = x;
        m.y = y;
        m.button = static_cast<std::uint8_t>(button);
        m.wheel_delta = wheel;
        return m;
    };
    using Kind = ui::terminal::terminal_mouse_event::kind;

    // 输入框：点击定位 / 悬浮高亮
    DEBUG_EXPECT_TRUE(
        lingshu::search_page_hit_test(make(Kind::press, 5, 1), layout).action_ ==
        SearchMouseAction::click_query);
    DEBUG_EXPECT_TRUE(
        lingshu::search_page_hit_test(make(Kind::move, 5, 1), layout).action_ ==
        SearchMouseAction::hover_query);

    // 结果列：点击行下标叠加滚动偏移、双击激活、滚轮方向
    const int list_x = layout.list_.x + 2;
    const int list_y = layout.list_.y + 2;
    DEBUG_EXPECT_EQ(
        4, lingshu::search_page_hit_test(make(Kind::press, list_x, list_y),
                                         layout, 3).value_);
    DEBUG_EXPECT_TRUE(
        lingshu::search_page_hit_test(make(Kind::double_click, list_x, list_y),
                                      layout, 3).action_ ==
        SearchMouseAction::activate_results);
    DEBUG_EXPECT_TRUE(
        lingshu::search_page_hit_test(make(Kind::move, list_x, list_y),
                                      layout, 3).action_ ==
        SearchMouseAction::hover_results);
    const lingshu::SearchMouseHit wheel_res =
        lingshu::search_page_hit_test(make(Kind::wheel, list_x, list_y, -120), layout);
    DEBUG_EXPECT_TRUE(wheel_res.action_ == SearchMouseAction::wheel_results);
    DEBUG_EXPECT_EQ(-1, wheel_res.value_);

    // 详情列：仅 README 渲染区滚轮；顶部信息行 / 状态行不消费滚轮
    const int detail_x = layout.detail_.x + 2;
    const ui::terminal::rect md = lingshu::detail_markdown_rect(layout.detail_);
    DEBUG_EXPECT_TRUE(
        lingshu::search_page_hit_test(make(Kind::wheel, detail_x, md.y, 120),
                                      layout).action_ ==
        SearchMouseAction::wheel_detail);
    DEBUG_EXPECT_TRUE(
        lingshu::search_page_hit_test(make(Kind::wheel, detail_x, layout.detail_.y + 1, 120),
                                      layout).action_ ==
        SearchMouseAction::none);
    DEBUG_EXPECT_TRUE(
        lingshu::search_page_hit_test(make(Kind::wheel, detail_x, layout.detail_.y + 2, 120),
                                      layout).action_ ==
        SearchMouseAction::none);
    DEBUG_EXPECT_TRUE(
        lingshu::search_page_hit_test(make(Kind::move, detail_x, md.y),
                                      layout).action_ ==
        SearchMouseAction::hover_detail);
    DEBUG_EXPECT_TRUE(
        lingshu::search_page_hit_test(make(Kind::press, detail_x, md.y),
                                      layout).action_ ==
        SearchMouseAction::click_detail);
}

// ==================== README 双级缓存 ====================

// 路径推导：临时键斜杠归一；持久层两级 owner/name 与一级裸名
DEBUG_TEST(lingshu_model_search, readme_path_derivation) {
    const fs::path temp_root = make_test_dir("lingshu_readme_path_test");
    const fs::path root = lingshu::readme_cache_root(temp_root);
    DEBUG_EXPECT_TRUE(root == temp_root / "lingshu" / "readme");
    const fs::path cache = lingshu::readme_cache_file("Qwen/Qwen2.5", temp_root);
    DEBUG_EXPECT_TRUE(cache.parent_path() == root);
    DEBUG_EXPECT_STREQ(cache.filename().string().c_str(), "Qwen_Qwen2.5.md");

    const fs::path exe_dir = temp_root / "exe";
    const fs::path persistent =
        lingshu::readme_persistent_file(exe_dir, "Qwen/Qwen2.5");
    DEBUG_EXPECT_TRUE(
        persistent == exe_dir / "config" / "model" / "Qwen" / "Qwen2.5" /
                          "README.md");
    const fs::path bare = lingshu::readme_persistent_file(exe_dir, "tinyllama");
    DEBUG_EXPECT_TRUE(bare == exe_dir / "config" / "model" / "tinyllama" /
                                  "README.md");
    // 畸形名给空路径（不落盘）
    DEBUG_EXPECT_TRUE(lingshu::readme_persistent_file(exe_dir, "..").empty());
    std::error_code ec;
    fs::remove_all(temp_root, ec);
}

// 持久层命中：0 次 fetcher，内容与落盘一致
DEBUG_TEST(lingshu_model_search, readme_persistent_hit_zero_fetch) {
    const fs::path temp_root = make_test_dir("lingshu_readme_layer_p_test");
    const fs::path exe_dir = temp_root / "exe";
    const fs::path persistent =
        lingshu::readme_persistent_file(exe_dir, "Qwen/Qwen2.5");
    write_raw(persistent, "# 持久层 README");

    CountingFetcher fetcher;
    const lingshu::ReadmeResolveResult result = lingshu::readme_resolved(
        "Qwen/Qwen2.5", exe_dir, temp_root, fetcher);
    DEBUG_EXPECT_TRUE(result.ok);
    DEBUG_EXPECT_TRUE(result.layer == lingshu::ReadmeLayer::persistent);
    DEBUG_EXPECT_EQ(fetcher.calls, 0);
    DEBUG_EXPECT_STREQ(result.content.c_str(), "# 持久层 README");

    std::error_code ec;
    fs::remove_all(temp_root, ec);
}

// 临时层命中：0 次 fetcher（二次打开同一模型详情无网络请求的第一级）
DEBUG_TEST(lingshu_model_search, readme_temp_hit_zero_fetch) {
    const fs::path temp_root = make_test_dir("lingshu_readme_layer_t_test");
    const fs::path exe_dir = temp_root / "exe";
    write_raw(lingshu::readme_cache_file("Qwen/Qwen2.5", temp_root),
              "# 临时层 README");

    CountingFetcher fetcher;
    const lingshu::ReadmeResolveResult result = lingshu::readme_resolved(
        "Qwen/Qwen2.5", exe_dir, temp_root, fetcher);
    DEBUG_EXPECT_TRUE(result.ok);
    DEBUG_EXPECT_TRUE(result.layer == lingshu::ReadmeLayer::temp);
    DEBUG_EXPECT_EQ(fetcher.calls, 0);
    DEBUG_EXPECT_STREQ(result.content.c_str(), "# 临时层 README");

    std::error_code ec;
    fs::remove_all(temp_root, ec);
}

// 网络回写两级：miss 时 fetch 1 次并回写持久 + 临时；二次取用 0 次新增
DEBUG_TEST(lingshu_model_search, readme_network_writes_both_caches) {
    const fs::path temp_root = make_test_dir("lingshu_readme_layer_n_test");
    const fs::path exe_dir = temp_root / "exe";

    CountingFetcher fetcher;
    const lingshu::ReadmeResolveResult first = lingshu::readme_resolved(
        "Qwen/Qwen2.5", exe_dir, temp_root, fetcher);
    DEBUG_EXPECT_TRUE(first.ok);
    DEBUG_EXPECT_TRUE(first.layer == lingshu::ReadmeLayer::network);
    DEBUG_EXPECT_EQ(fetcher.calls, 1);
    DEBUG_EXPECT_TRUE(
        fs::exists(lingshu::readme_persistent_file(exe_dir, "Qwen/Qwen2.5")));
    DEBUG_EXPECT_TRUE(
        fs::exists(lingshu::readme_cache_file("Qwen/Qwen2.5", temp_root)));

    // 二次打开：命中持久层，0 次新增网络请求
    const lingshu::ReadmeResolveResult second = lingshu::readme_resolved(
        "Qwen/Qwen2.5", exe_dir, temp_root, fetcher);
    DEBUG_EXPECT_TRUE(second.ok);
    DEBUG_EXPECT_TRUE(second.layer == lingshu::ReadmeLayer::persistent);
    DEBUG_EXPECT_EQ(fetcher.calls, 1);
    DEBUG_EXPECT_STREQ(second.content.c_str(), first.content.c_str());

    std::error_code ec;
    fs::remove_all(temp_root, ec);
}

// llama 字面量分支无 readme：判否且不调 fetcher（数据服务设置页版本信息）
DEBUG_TEST(lingshu_model_search, readme_llama_branch_unsupported) {
    DEBUG_EXPECT_FALSE(lingshu::readme_supported("llama"));
    DEBUG_EXPECT_TRUE(lingshu::readme_supported("Qwen/Qwen2.5"));

    const fs::path temp_root = make_test_dir("lingshu_readme_llama_test");
    CountingFetcher fetcher;
    const lingshu::ReadmeResolveResult result =
        lingshu::readme_resolved("llama", temp_root / "exe", temp_root, fetcher);
    DEBUG_EXPECT_FALSE(result.ok);
    DEBUG_EXPECT_TRUE(result.layer == lingshu::ReadmeLayer::none);
    DEBUG_EXPECT_EQ(fetcher.calls, 0);
    std::error_code ec;
    fs::remove_all(temp_root, ec);
}

// 搜索缓存口径：二次搜索命中 %TEMP% 缓存时 fetcher 调用 0 次（页面经后端
// do_search 复用同一 search_cached，这里钉同一编排函数的 0 网络保证）
DEBUG_TEST(lingshu_model_search, search_cached_second_hit_zero_fetch) {
    const fs::path temp_root = make_test_dir("lingshu_search2nd_test");
    int calls = 0;
    auto fetcher = [&calls](std::string& out_data, std::string& out_error) {
        out_error.clear();
        ++calls;
        out_data = "{\"query\":\"Qwen\",\"models\":[]}";
        return 0;
    };
    (void)lingshu::search_cached("Qwen", false, temp_root, fetcher);
    DEBUG_EXPECT_EQ(calls, 1);
    (void)lingshu::search_cached("Qwen", false, temp_root, fetcher);
    DEBUG_EXPECT_EQ(calls, 1);  // 命中缓存：0 次新增网络请求
    std::error_code ec;
    fs::remove_all(temp_root, ec);
}

// ==================== 下载信息覆盖层 ====================

// 开合与滚动键位：Ctrl+D 开、Esc/Ctrl+D 关、方向翻页滚滚动、Ctrl+C 恒 ignore
DEBUG_TEST(lingshu_model_search, overlay_route_key_open_close_scroll) {
    using lingshu::TuiOverlayAction;
    const int ctrl_d = ui::terminal::terminal_ui_manager::ctrl_key('D');
    const int ctrl_c = ui::terminal::terminal_ui_manager::ctrl_key('C');
    DEBUG_EXPECT_TRUE(lingshu::tui_overlay_route_key(ctrl_d, false) ==
                      TuiOverlayAction::open);
    DEBUG_EXPECT_TRUE(lingshu::tui_overlay_route_key(ctrl_d, true) ==
                      TuiOverlayAction::close);
    DEBUG_EXPECT_TRUE(lingshu::tui_overlay_route_key(27, true) ==
                      TuiOverlayAction::close);
    DEBUG_EXPECT_TRUE(lingshu::tui_overlay_route_key(0x0100, true) ==
                      TuiOverlayAction::scroll_up);
    DEBUG_EXPECT_TRUE(lingshu::tui_overlay_route_key(0x0101, true) ==
                      TuiOverlayAction::scroll_down);
    DEBUG_EXPECT_TRUE(lingshu::tui_overlay_route_key(0x0107, true) ==
                      TuiOverlayAction::scroll_page_up);
    DEBUG_EXPECT_TRUE(lingshu::tui_overlay_route_key(0x0108, true) ==
                      TuiOverlayAction::scroll_page_down);
    DEBUG_EXPECT_TRUE(lingshu::tui_overlay_route_key(0x0105, true) ==
                      TuiOverlayAction::to_top);
    DEBUG_EXPECT_TRUE(lingshu::tui_overlay_route_key(0x0106, true) ==
                      TuiOverlayAction::to_bottom);
    DEBUG_EXPECT_TRUE(lingshu::tui_overlay_route_key('x', true) ==
                      TuiOverlayAction::consume);
    DEBUG_EXPECT_TRUE(lingshu::tui_overlay_route_key(27, false) ==
                      TuiOverlayAction::ignore);
    DEBUG_EXPECT_TRUE(lingshu::tui_overlay_route_key(ctrl_c, true) ==
                      TuiOverlayAction::ignore);
}

// 开/停轮询状态机：仅打开且距上次轮询超过 10s 才轮；关闭恒不轮
DEBUG_TEST(lingshu_model_search, overlay_poll_gate) {
    const long long base = 1'000'000;
    DEBUG_EXPECT_TRUE(lingshu::tui_overlay_should_poll(true, base + 10'000, base));
    DEBUG_EXPECT_FALSE(lingshu::tui_overlay_should_poll(true, base + 9'999, base));
    DEBUG_EXPECT_FALSE(lingshu::tui_overlay_should_poll(false, base + 999'999, base));
    // 从未轮询（-1）时打开立即放行一帧
    DEBUG_EXPECT_TRUE(lingshu::tui_overlay_should_poll(true, base, -1));

    // 句柄级开停：打开置过期时间戳（下一帧即轮），关闭后恒不轮
    lingshu::tui_shell_reset();
    DEBUG_EXPECT_FALSE(lingshu::tui_overlay_state().open_);
    const int ctrl_d = ui::terminal::terminal_ui_manager::ctrl_key('D');
    DEBUG_EXPECT_TRUE(lingshu::tui_overlay_handle_key(ctrl_d) ==
                      lingshu::TuiKeyResult::consumed);
    DEBUG_EXPECT_TRUE(lingshu::tui_overlay_state().open_);
    // 打开即置过期时间戳：到达间隔点后放行一帧，未到不放行
    const long long stamped = lingshu::tui_overlay_state().last_poll_ms_;
    DEBUG_EXPECT_TRUE(stamped >= 0);
    DEBUG_EXPECT_TRUE(lingshu::tui_overlay_should_poll(
        lingshu::tui_overlay_state().open_, stamped + lingshu::kTuiOverlayPollMs,
        stamped));
    DEBUG_EXPECT_FALSE(lingshu::tui_overlay_should_poll(
        lingshu::tui_overlay_state().open_, stamped + lingshu::kTuiOverlayPollMs - 1,
        stamped));
    DEBUG_EXPECT_TRUE(lingshu::tui_overlay_handle_key(27) ==
                      lingshu::TuiKeyResult::consumed);
    DEBUG_EXPECT_FALSE(lingshu::tui_overlay_state().open_);
    DEBUG_EXPECT_FALSE(lingshu::tui_overlay_should_poll(
        lingshu::tui_overlay_state().open_, 1LL << 40, 0));
    lingshu::tui_shell_reset();
}

// 覆盖层渲染行：tasks（state/download/build）与 running_models 都进展示行
DEBUG_TEST(lingshu_model_search, overlay_lines_render_tasks) {
    lingshu::task_reply reply;
    reply.valid = true;
    reply.generated_at = "2026-12-23T12:00:00Z";

    lingshu::live_model_view model;
    model.model = "Qwen/Qwen2.5-0.5B";
    model.state = "running";
    model.port = 8081;
    model.idle_seconds = 12;
    reply.running_models.push_back(model);

    lingshu::task_view running;
    running.task_id = "task-1";
    running.kind = "install";
    running.target = "Qwen/Qwen2.5-0.5B";
    running.state = "running";
    running.download.present = true;
    running.download.phase = "fetch";
    running.download.percent = 42;
    running.download.files_done = 3;
    running.download.files_total = 7;
    running.download.current_file = "model-00001-of-00002.gguf";
    reply.tasks.push_back(running);

    lingshu::task_view failed;
    failed.task_id = "task-2";
    failed.kind = "install";
    failed.target = "llama";
    failed.state = "failed";
    failed.error = "网络中断";
    failed.build.present = true;
    failed.build.phase = "build";
    failed.build.percent = 80;
    failed.build.step = 8;
    failed.build.step_total = 10;
    reply.tasks.push_back(failed);

    const std::vector<std::string> lines =
        lingshu::tui_overlay_lines(reply, 200, "已刷新 x");
    auto joined = [&lines]() {
        std::string all;
        for (const std::string& line : lines) {
            all += line;
            all += "\n";
        }
        return all;
    };
    const std::string all = joined();
    DEBUG_EXPECT_TRUE(all.find("运行中模型 1") != std::string::npos);
    DEBUG_EXPECT_TRUE(all.find("Qwen/Qwen2.5-0.5B") != std::string::npos);
    DEBUG_EXPECT_TRUE(all.find("port 8081") != std::string::npos);
    DEBUG_EXPECT_TRUE(all.find("任务 2") != std::string::npos);
    DEBUG_EXPECT_TRUE(all.find("[running] install") != std::string::npos);
    DEBUG_EXPECT_TRUE(all.find("fetch 42%") != std::string::npos);
    DEBUG_EXPECT_TRUE(all.find("3/7 files") != std::string::npos);
    DEBUG_EXPECT_TRUE(all.find("model-00001-of-00002.gguf") != std::string::npos);
    DEBUG_EXPECT_TRUE(all.find("[failed] install llama") != std::string::npos);
    DEBUG_EXPECT_TRUE(all.find("build 80%") != std::string::npos);
    DEBUG_EXPECT_TRUE(all.find("8/10") != std::string::npos);
    DEBUG_EXPECT_TRUE(all.find("错误：网络中断") != std::string::npos);
    DEBUG_EXPECT_TRUE(all.find("状态：已刷新 x") != std::string::npos);

    // 行宽截断（UTF-8 安全）：每个展示行的显示宽度不超过传入宽度
    const std::vector<std::string> clipped =
        lingshu::tui_overlay_lines(reply, 12, std::string());
    for (const std::string& line : clipped) {
        DEBUG_EXPECT_TRUE(ui::terminal::text_utils::string_width(line) <= 12);
    }

    // 空快照给占位行，不产空崩溃
    const std::vector<std::string> empty_lines =
        lingshu::tui_overlay_lines(lingshu::task_reply{}, 40, std::string());
    DEBUG_EXPECT_TRUE(!empty_lines.empty());
}

// ==================== markdown_renderer 中文与裁剪回归 ====================

// 中文正文 / 代码块按码点画格（不再按字节碎裂），H1 装饰线按显示宽度
DEBUG_TEST(lingshu_model_search, markdown_chinese_drawn_per_codepoint) {
    using namespace ui::terminal;
    canvas cvs(40, 12, colors::opencode::bg);
    cvs.clear();
    terminal_markdown_renderer renderer(rect{0, 0, 40, 10});
    renderer.set_markdown("# 中文标题\n\n中文正文测试。\n\n```\n代码块中文\n```\n");
    renderer.render(cvs);

    // 标题行：中(0) 文(1 宽字符占位) 标(2) 题(3)
    DEBUG_EXPECT_TRUE(cvs.get_cell(0, 0).character == U'中');
    DEBUG_EXPECT_TRUE(cvs.get_cell(2, 0).character == U'文');
    // 正文段（普通文本路径）：行 2 起，逐码点
    DEBUG_EXPECT_TRUE(cvs.get_cell(0, 2).character == U'中');
    DEBUG_EXPECT_TRUE(cvs.get_cell(2, 2).character == U'文');
    // 代码块路径：行 3 起，同样按码点
    DEBUG_EXPECT_TRUE(cvs.get_cell(0, 3).character == U'代');
    DEBUG_EXPECT_TRUE(cvs.get_cell(2, 3).character == U'码');
}

// 段落按 bounds 裁剪：代码块溢出下界、滚动后滚出上界的段落都不画到界外
DEBUG_TEST(lingshu_model_search, markdown_clipped_to_bounds) {
    using namespace ui::terminal;
    // 下界裁剪：bounds 高 10，20 行代码块只画到第 9 行，界外保持空白
    canvas cvs(40, 12, colors::opencode::bg);
    cvs.clear();
    terminal_markdown_renderer renderer(rect{0, 0, 40, 10});
    // 20 行代码块从第 3 行起：旧实现按 bounds 高度放行会画到第 12 行（界外）
    std::string md = "# T\n\n代码块\n";
    for (int i = 0; i < 20; ++i) {
        md += "行" + std::to_string(i) + "\n";
    }
    renderer.set_markdown(md);
    renderer.render(cvs);
    DEBUG_EXPECT_TRUE(cvs.get_cell(0, 11).character == U' ');
    DEBUG_EXPECT_TRUE(cvs.get_cell(0, 10).character == U' ');

    // 上界裁剪：滚动 2 行后，滚出上界的段落不画到 bounds 之上
    canvas cvs2(40, 12, colors::opencode::bg);
    cvs2.clear();
    terminal_markdown_renderer scrollable(rect{2, 3, 36, 3});
    scrollable.set_markdown("甲行\n乙行\n丙行\n丁行\n戊行");
    (void)scrollable.render(cvs2);   // 首次渲染累计总高
    (void)scrollable.handle_key(0x0101);  // Down 下滚 3 行，钳到上限 2
    scrollable.render(cvs2);
    DEBUG_EXPECT_TRUE(cvs2.get_cell(2, 1).character == U' ');
    DEBUG_EXPECT_TRUE(cvs2.get_cell(2, 2).character == U' ');
    DEBUG_EXPECT_TRUE(cvs2.get_cell(2, 3).character == U'丙');
    DEBUG_EXPECT_TRUE(cvs2.get_cell(2, 5).character == U'戊');
}

int main(int argc, char** argv) {
    auto config = debug::test::init(&argc, argv);
    return debug::test::run_all_tests(config);
}