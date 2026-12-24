/// @file test_lingshu_variants.cpp
/// @brief 灵枢 T10C 量化变体清单与下载收窄单元测试（debug::test 框架）
///
/// 覆盖：
/// - 量化标签解析与展示（Q4_K_M / Q4 / Q8 / F16 / 全量、大小写、长标签优先）
/// - 文件清单到变体清单筛选（仅 .gguf、体积排序、路径穿越、空与损坏响应）
/// - variants data JSON 解析与变体人读大小格式化
/// - install 第二参数校验与下载集合收窄（纯逻辑，不触网）
/// - 前端变体选择键位、键鼠命中几何、状态行优先级、低高度 README 保底与下载命令载荷组装
/// - 安装清单校验与 resolve 进度上报顺序（不存在变体不写 progress）
///
/// 全部离线：只测纯逻辑，不发真实网络请求。

#include <debug/test.hpp>

#include <algorithm>
#include <string>
#include <vector>

#include "model_scope/model_scope_client.h"
#include "model_scope/model_variants.h"
#include "task/task_registry.h"
#include "ui/search_page_logic.h"

namespace {

lingshu::RepoFile make_file(const std::string& path, long long size) {
    lingshu::RepoFile file;
    file.path = path;
    file.size = size;
    return file;
}

ui::terminal::terminal_mouse_event make_mouse(
    ui::terminal::terminal_mouse_event::kind type, int x, int y,
    int wheel_delta = 0) {
    ui::terminal::terminal_mouse_event m;
    m.type = type;
    m.x = x;
    m.y = y;
    m.button = 1;
    m.wheel_delta = wheel_delta;
    return m;
}

} // namespace

// ==================== 量化标签与展示 ====================

DEBUG_TEST(lingshu_variants, quant_tag_and_display_label) {
    using lingshu::quant_tag_from_path;
    using lingshu::variant_display_label;
    DEBUG_EXPECT_STREQ(quant_tag_from_path("m-Q4_K_M.gguf").c_str(), "Q4_K_M");
    DEBUG_EXPECT_STREQ(quant_tag_from_path("m-Q4_K_S.gguf").c_str(), "Q4_K_S");
    DEBUG_EXPECT_STREQ(quant_tag_from_path("m-Q4_0.GGUF").c_str(), "Q4_0");
    DEBUG_EXPECT_STREQ(quant_tag_from_path("m-Q4.gguf").c_str(), "Q4");
    DEBUG_EXPECT_STREQ(quant_tag_from_path("m-Q8_0.gguf").c_str(), "Q8_0");
    DEBUG_EXPECT_STREQ(quant_tag_from_path("m-F16.gguf").c_str(), "F16");
    DEBUG_EXPECT_STREQ(quant_tag_from_path("m-IQ4_XS.gguf").c_str(), "IQ4_XS");
    DEBUG_EXPECT_STREQ(quant_tag_from_path("m.gguf").c_str(), "全量");
    DEBUG_EXPECT_STREQ(quant_tag_from_path("m-全量.gguf").c_str(), "全量");
    DEBUG_EXPECT_STREQ(quant_tag_from_path("sub/dir/model-Q4_K_M.gguf").c_str(),
                       "Q4_K_M");

    DEBUG_EXPECT_STREQ(variant_display_label("Q4_K_M").c_str(), "Q4_K_M");
    DEBUG_EXPECT_STREQ(variant_display_label("F16").c_str(), "全量 F16");
    DEBUG_EXPECT_STREQ(variant_display_label("全量").c_str(), "全量");
    DEBUG_EXPECT_STREQ(variant_display_label("").c_str(), "全量");
    DEBUG_EXPECT_TRUE(lingshu::is_gguf_path("a/b/M.gGUF"));
    DEBUG_EXPECT_FALSE(lingshu::is_gguf_path("config.json"));
    DEBUG_EXPECT_FALSE(lingshu::is_gguf_path("gguf"));
}

// ==================== 文件清单到变体清单 ====================

DEBUG_TEST(lingshu_variants, variants_from_files_only_gguf_sorted) {
    std::vector<lingshu::RepoFile> files;
    files.push_back(make_file("config.json", 700));
    files.push_back(make_file("README.md", 4096));
    files.push_back(make_file("model-F16.gguf", 9LL * 1024 * 1024 * 1024));
    files.push_back(make_file("model-Q4_K_M.gguf", 3LL * 1024 * 1024 * 1024));
    files.push_back(make_file("model-Q8_0.gguf", 5LL * 1024 * 1024 * 1024));
    files.push_back(make_file("variants/model.gguf", 0));  // 体积未知排末尾
    files.push_back(make_file("../escape.gguf", 100));     // 路径穿越跳过
    files.push_back(make_file("C:\\abs.gguf", 100));      // 反斜杠跳过

    const std::vector<lingshu::ModelVariant> variants =
        lingshu::variants_from_files(files);
    DEBUG_EXPECT_EQ(variants.size(), std::size_t(4));
    DEBUG_EXPECT_STREQ(variants[0].path.c_str(), "model-Q4_K_M.gguf");
    DEBUG_EXPECT_EQ(variants[0].size, 3LL * 1024 * 1024 * 1024);
    DEBUG_EXPECT_STREQ(variants[0].quant.c_str(), "Q4_K_M");
    DEBUG_EXPECT_STREQ(variants[1].path.c_str(), "model-Q8_0.gguf");
    DEBUG_EXPECT_STREQ(variants[2].path.c_str(), "model-F16.gguf");
    DEBUG_EXPECT_STREQ(variants[3].path.c_str(), "variants/model.gguf");
    DEBUG_EXPECT_EQ(variants[3].size, 0LL);
    DEBUG_EXPECT_STREQ(variants[3].quant.c_str(), "全量");
}

DEBUG_TEST(lingshu_variants, variants_empty_and_corrupt_files_response) {
    std::vector<lingshu::RepoFile> files;
    std::vector<std::string> dirs;
    DEBUG_EXPECT_TRUE(lingshu::variants_from_files({}).empty());
    DEBUG_EXPECT_TRUE(lingshu::variants_from_files(files).empty());

    // 录制文件清单样例（无 .gguf）与空/损坏响应：不崩、无变体
    DEBUG_EXPECT_FALSE(lingshu::parse_files_response("", files, dirs));
    DEBUG_EXPECT_FALSE(lingshu::parse_files_response("{broken", files, dirs));
    DEBUG_EXPECT_FALSE(lingshu::parse_files_response("{\"Code\":404}", files, dirs));
    const char* const kNoGguf =
        "{\"Code\":200,\"Data\":{\"Files\":["
        "{\"Path\":\"config.json\",\"Size\":700,\"Type\":\"blob\"},"
        "{\"Path\":\"README.md\",\"Size\":4096,\"Type\":\"blob\"}]}}";
    DEBUG_EXPECT_TRUE(lingshu::parse_files_response(kNoGguf, files, dirs));
    DEBUG_EXPECT_EQ(files.size(), std::size_t(2));
    DEBUG_EXPECT_TRUE(lingshu::variants_from_files(files).empty());
}

// ==================== variants data JSON 与格式化 ====================

DEBUG_TEST(lingshu_variants, parse_variants_data_and_format_line) {
    const char* const kData =
        "{\"repo_id\":\"Qwen/Qwen2.5-0.5B-Instruct\",\"variants\":["
        "{\"path\":\"Qwen2.5-0.5B-Instruct-Q4_K_M.gguf\",\"size\":3221225472,"
        "\"quant\":\"Q4_K_M\"},"
        "{\"path\":\"Qwen2.5-0.5B-Instruct-F16.gguf\",\"size\":9663676416},"
        "{\"path\":\"sub/model.gguf\",\"size\":0}]}";
    lingshu::VariantListData data;
    DEBUG_EXPECT_TRUE(lingshu::parse_variants_data(kData, data));
    DEBUG_EXPECT_STREQ(data.repo_id.c_str(), "Qwen/Qwen2.5-0.5B-Instruct");
    DEBUG_EXPECT_EQ(data.variants.size(), std::size_t(3));
    DEBUG_EXPECT_STREQ(data.variants[0].path.c_str(),
                       "Qwen2.5-0.5B-Instruct-Q4_K_M.gguf");
    DEBUG_EXPECT_EQ(data.variants[0].size, 3221225472LL);
    DEBUG_EXPECT_STREQ(data.variants[0].quant.c_str(), "Q4_K_M");
    DEBUG_EXPECT_STREQ(data.variants[1].quant.c_str(), "F16");  // 缺 quant 由 path 推导
    DEBUG_EXPECT_STREQ(data.variants[2].quant.c_str(), "全量");

    DEBUG_EXPECT_STREQ(
        lingshu::format_variant_line(data.variants[0]).c_str(), "Q4_K_M  3.0 GB");
    DEBUG_EXPECT_STREQ(
        lingshu::format_variant_line(data.variants[1]).c_str(), "全量 F16  9.0 GB");
    DEBUG_EXPECT_STREQ(
        lingshu::format_variant_line(data.variants[2]).c_str(), "全量  0 B");
}

DEBUG_TEST(lingshu_variants, parse_variants_data_rejects_corrupt) {
    lingshu::VariantListData data;
    DEBUG_EXPECT_FALSE(lingshu::parse_variants_data("", data));
    DEBUG_EXPECT_FALSE(lingshu::parse_variants_data("{broken", data));
    DEBUG_EXPECT_FALSE(lingshu::parse_variants_data("[]", data));
    DEBUG_EXPECT_FALSE(lingshu::parse_variants_data("{\"repo_id\":\"a/b\"}", data));
    DEBUG_EXPECT_FALSE(lingshu::parse_variants_data(
        "{\"variants\":[{\"size\":10}]}", data));
    DEBUG_EXPECT_TRUE(data.variants.empty());
    DEBUG_EXPECT_TRUE(
        lingshu::parse_variants_data("{\"repo_id\":\"a/b\",\"variants\":[]}", data));
    DEBUG_EXPECT_TRUE(data.variants.empty());
}

// ==================== install 第二参数与下载集合收窄 ====================

DEBUG_TEST(lingshu_variants, narrow_install_variant_keeps_metadata_only) {
    std::vector<lingshu::RepoFile> install_files;
    install_files.push_back(make_file("config.json", 700));
    install_files.push_back(make_file("README.md", 4096));
    install_files.push_back(make_file("model-Q4_K_M.gguf", 300));
    install_files.push_back(make_file("model-Q8_0.gguf", 500));
    install_files.push_back(make_file("model-F16.gguf", 900));

    std::vector<lingshu::RepoFile> out;
    std::vector<std::string> skipped;
    std::string error;

    // 不传第二参数：与既有行为完全一致
    DEBUG_EXPECT_TRUE(lingshu::narrow_install_variant(install_files, "", out, skipped,
                                                      error));
    DEBUG_EXPECT_EQ(out.size(), std::size_t(5));
    DEBUG_EXPECT_TRUE(skipped.empty());
    DEBUG_EXPECT_TRUE(error.empty());

    // 指定 Q8_0：保留该 gguf 与根级元数据，跳过另外两个 gguf
    DEBUG_EXPECT_TRUE(lingshu::narrow_install_variant(
        install_files, "model-Q8_0.gguf", out, skipped, error));
    DEBUG_EXPECT_EQ(out.size(), std::size_t(3));
    DEBUG_EXPECT_STREQ(out[0].path.c_str(), "config.json");
    DEBUG_EXPECT_STREQ(out[1].path.c_str(), "README.md");
    DEBUG_EXPECT_STREQ(out[2].path.c_str(), "model-Q8_0.gguf");
    DEBUG_EXPECT_EQ(out[2].size, 500LL);
    DEBUG_EXPECT_EQ(skipped.size(), std::size_t(2));
    DEBUG_EXPECT_TRUE(std::find(skipped.begin(), skipped.end(),
                                std::string("model-Q4_K_M.gguf")) != skipped.end());
    DEBUG_EXPECT_TRUE(std::find(skipped.begin(), skipped.end(),
                                std::string("model-F16.gguf")) != skipped.end());
}

DEBUG_TEST(lingshu_variants, narrow_install_variant_rejects_invalid_and_missing) {
    std::vector<lingshu::RepoFile> install_files;
    install_files.push_back(make_file("config.json", 700));
    install_files.push_back(make_file("model-Q4_K_M.gguf", 300));
    std::vector<lingshu::RepoFile> out;
    std::vector<std::string> skipped;
    std::string error;

    for (const char* bad : {"config.json", "../model.gguf", "/abs.gguf",
                            "model-Q8_0.gguf", ""}) {
        if (std::string(bad).empty()) continue;
        DEBUG_EXPECT_FALSE(lingshu::narrow_install_variant(
            install_files, bad, out, skipped, error));
        DEBUG_EXPECT_TRUE(!error.empty());
        DEBUG_EXPECT_TRUE(out.empty());
        DEBUG_EXPECT_TRUE(skipped.empty());
    }
}

DEBUG_TEST(lingshu_variants, install_command_args_payload) {
    const std::vector<std::string> plain =
        lingshu::install_command_args("Qwen/Qwen2.5", "");
    DEBUG_EXPECT_EQ(plain.size(), std::size_t(1));
    DEBUG_EXPECT_STREQ(plain[0].c_str(), "Qwen/Qwen2.5");

    const std::vector<std::string> with_variant =
        lingshu::install_command_args("Qwen/Qwen2.5", "model-Q4_K_M.gguf");
    DEBUG_EXPECT_EQ(with_variant.size(), std::size_t(2));
    DEBUG_EXPECT_STREQ(with_variant[0].c_str(), "Qwen/Qwen2.5");
    DEBUG_EXPECT_STREQ(with_variant[1].c_str(), "model-Q4_K_M.gguf");
}

// ==================== 前端键位与键鼠命中 ====================

DEBUG_TEST(lingshu_variants, route_key_variant_keys_and_shell_keys) {
    using lingshu::SearchPageAction;
    using lingshu::SearchPane;
    // 无变体时 v / [ / ] 与既有三面板口径一致（交回外壳）
    DEBUG_EXPECT_TRUE(lingshu::search_page_route_key('v', SearchPane::detail, true)
                          .action_ == SearchPageAction::pass);
    DEBUG_EXPECT_TRUE(lingshu::search_page_route_key('[', SearchPane::detail, true)
                          .action_ == SearchPageAction::pass);
    DEBUG_EXPECT_TRUE(lingshu::search_page_route_key(']', SearchPane::detail, true)
                          .action_ == SearchPageAction::pass);
    DEBUG_EXPECT_TRUE(
        lingshu::search_page_route_key(0x0101, SearchPane::detail, true)
            .action_ == SearchPageAction::scroll_detail);

    // 有变体时：v 聚焦变体列，[ / ] 直接切换变体，导航键在变体列切选择
    DEBUG_EXPECT_TRUE(lingshu::search_page_route_key('v', SearchPane::detail, true, true)
                          .action_ == SearchPageAction::focus_variants);
    DEBUG_EXPECT_TRUE(lingshu::search_page_route_key('[', SearchPane::detail, true, true)
                          .action_ == SearchPageAction::prev_variant);
    DEBUG_EXPECT_TRUE(lingshu::search_page_route_key(']', SearchPane::detail, true, true)
                          .action_ == SearchPageAction::next_variant);
    const lingshu::SearchPageDecision move =
        lingshu::search_page_route_key(0x0108, SearchPane::variants, true, true);
    DEBUG_EXPECT_TRUE(move.action_ == SearchPageAction::move_variants);
    DEBUG_EXPECT_EQ(move.value_, 0x0108);
    DEBUG_EXPECT_TRUE(lingshu::search_page_route_key(13, SearchPane::variants, true, true)
                          .action_ == SearchPageAction::install);
    DEBUG_EXPECT_TRUE(lingshu::search_page_route_key('i', SearchPane::variants, true, true)
                          .action_ == SearchPageAction::install);

    // Tab 在四子面板间循环，与页面实际消费一致（不交回外壳）
    for (SearchPane pane : {SearchPane::query, SearchPane::results,
                            SearchPane::variants, SearchPane::detail}) {
        DEBUG_EXPECT_TRUE(
            lingshu::search_page_route_key(lingshu::kSearchKeyTab, pane, true, true)
                .action_ == SearchPageAction::pane_next);
    }
    // 全局键仍交回外壳：Esc / Ctrl 码页 / 鼠标折键 / 数字 1-5
    const int shell_keys[] = {27, 0x0204, 0x0301, '1', '5'};
    for (int key : shell_keys) {
        DEBUG_EXPECT_TRUE(
            lingshu::search_page_route_key(key, SearchPane::variants, true, true)
                .action_ == SearchPageAction::pass);
    }
}

DEBUG_TEST(lingshu_variants, variant_geometry_and_mouse_hit) {
    using lingshu::SearchMouseAction;
    using Kind = ui::terminal::terminal_mouse_event::kind;
    const lingshu::SearchPageLayout layout =
        lingshu::search_page_layout(ui::terminal::rect{0, 0, 80, 20});
    DEBUG_EXPECT_TRUE(layout.valid);
    const int rows = lingshu::detail_variant_rows(3, layout.detail_);
    DEBUG_EXPECT_EQ(rows, 4);  // 1 标题 + 3 变体
    const ui::terminal::rect var_rect =
        lingshu::detail_variants_rect(layout.detail_, rows);
    const ui::terminal::rect readme_rect =
        lingshu::detail_readme_rect(layout.detail_, rows);
    DEBUG_EXPECT_EQ(var_rect.y, lingshu::detail_markdown_rect(layout.detail_).y);
    DEBUG_EXPECT_EQ(readme_rect.y, var_rect.y + rows);
    DEBUG_EXPECT_EQ(readme_rect.height,
                    lingshu::detail_markdown_rect(layout.detail_).height - rows);
    DEBUG_EXPECT_EQ(lingshu::variant_max_scroll(3, rows), 0);
    DEBUG_EXPECT_EQ(lingshu::variant_max_scroll(6, rows), 3);

    const int x = layout.detail_.x + 3;
    // 变体区：点击与悬浮行下标扣掉标题行并叠加滚动偏移，滚轮滚动变体
    const lingshu::SearchMouseHit click = lingshu::search_page_hit_test(
        make_mouse(Kind::press, x, var_rect.y + 2), layout, 0, rows, 1);
    DEBUG_EXPECT_TRUE(click.action_ == SearchMouseAction::click_variants);
    DEBUG_EXPECT_EQ(click.value_, 2);
    const lingshu::SearchMouseHit hover = lingshu::search_page_hit_test(
        make_mouse(Kind::move, x, var_rect.y + 1), layout, 0, rows, 1);
    DEBUG_EXPECT_TRUE(hover.action_ == SearchMouseAction::hover_variants);
    DEBUG_EXPECT_EQ(hover.value_, 1);
    DEBUG_EXPECT_TRUE(
        lingshu::search_page_hit_test(
            make_mouse(Kind::wheel, x, var_rect.y + 1, -120), layout, 0, rows, 0)
            .action_ == SearchMouseAction::wheel_variants);
    // 点击标题行不选中任何变体
    DEBUG_EXPECT_EQ(
        lingshu::search_page_hit_test(make_mouse(Kind::press, x, var_rect.y),
                                      layout, 0, rows, 0).value_, -1);

    // 详情列滚轮仍只命中 README 区：顶部信息行与变体标题行不滚动 README
    DEBUG_EXPECT_TRUE(
        lingshu::search_page_hit_test(
            make_mouse(Kind::wheel, x, readme_rect.y, 120), layout, 0, rows, 0)
            .action_ == SearchMouseAction::wheel_detail);
    DEBUG_EXPECT_TRUE(
        lingshu::search_page_hit_test(
            make_mouse(Kind::wheel, x, layout.detail_.y + 1, 120), layout, 0, rows, 0)
            .action_ == SearchMouseAction::none);
    DEBUG_EXPECT_TRUE(
        lingshu::search_page_hit_test(
            make_mouse(Kind::wheel, x, var_rect.y, 120), layout, 0, rows, 0)
            .action_ == SearchMouseAction::wheel_variants);

    // 无变体区时与 T10A 口径完全一致
    DEBUG_EXPECT_EQ(lingshu::detail_variant_rows(0, layout.detail_), 0);
    DEBUG_EXPECT_TRUE(
        lingshu::search_page_hit_test(
            make_mouse(Kind::wheel, x, lingshu::detail_markdown_rect(layout.detail_).y,
                       120),
            layout)
            .action_ == SearchMouseAction::wheel_detail);
    // 过小区间不显示变体区
    const lingshu::SearchPageLayout small =
        lingshu::search_page_layout(ui::terminal::rect{0, 0, 50, 10});
    DEBUG_EXPECT_EQ(lingshu::detail_variant_rows(3, small.detail_), 0);
}

DEBUG_TEST(lingshu_variants, detail_status_line_shows_variant_failure) {
    // 变体清单获取失败原因须真实出现在状态行，不被 readme 层级提示覆盖
    const lingshu::DetailStatusLine failure = lingshu::detail_status_line(
        "", "readme：持久缓存", "变体清单获取失败：网络不可达");
    DEBUG_EXPECT_STREQ(failure.text.c_str(), "变体清单获取失败：网络不可达");
    DEBUG_EXPECT_FALSE(failure.transient);
    // 搜索/下载临时状态优先，readme 层级与默认键位提示维持既定口径
    const lingshu::DetailStatusLine transient = lingshu::detail_status_line(
        "下载已开始（a/b，task t-1），Ctrl+D 查看进度", "readme：持久缓存",
        "变体清单获取失败：网络不可达");
    DEBUG_EXPECT_TRUE(transient.transient);
    DEBUG_EXPECT_STREQ(transient.text.c_str(),
                       "下载已开始（a/b，task t-1），Ctrl+D 查看进度");
    const lingshu::DetailStatusLine readme =
        lingshu::detail_status_line("", "readme：临时缓存", "");
    DEBUG_EXPECT_STREQ(readme.text.c_str(), "readme：临时缓存");
    const lingshu::DetailStatusLine hint =
        lingshu::detail_status_line("", "", "");
    DEBUG_EXPECT_STREQ(hint.text.c_str(), "Enter 下载 · Ctrl+D 下载信息");
}

DEBUG_TEST(lingshu_variants, low_height_keeps_readme_minimum_three_rows) {
    for (int panel_height : {8, 9, 10, 11, 12, 13, 20}) {
        const ui::terminal::rect panel{0, 0, 30, panel_height};
        const int avail = lingshu::detail_markdown_rect(panel).height;
        const int rows = lingshu::detail_variant_rows(6, panel);
        const int readme = lingshu::detail_readme_rect(panel, rows).height;
        DEBUG_EXPECT_EQ(rows + readme, avail);
        if (avail < 5) {
            DEBUG_EXPECT_EQ(rows, 0);
            DEBUG_EXPECT_EQ(readme, avail);
        } else {
            DEBUG_EXPECT_GE(readme, 3);
            DEBUG_EXPECT_LE(rows, 6);
        }
    }
    // avail == 5 边界：标题 + 1 变体，README 恰留 3 行
    const ui::terminal::rect low{0, 0, 30, 9};
    DEBUG_EXPECT_EQ(lingshu::detail_markdown_rect(low).height, 5);
    DEBUG_EXPECT_EQ(lingshu::detail_variant_rows(6, low), 2);
    DEBUG_EXPECT_EQ(lingshu::detail_readme_rect(low, 2).height, 3);
}

DEBUG_TEST(lingshu_variants, prepare_install_files_no_progress_for_missing_variant) {
    std::vector<lingshu::RepoFile> repo_files;
    repo_files.push_back(make_file("config.json", 700));
    repo_files.push_back(make_file("model-Q4_K_M.gguf", 300));
    repo_files.push_back(make_file("model-Q8_0.gguf", 500));
    int progress_calls = 0;
    std::string last_phase;
    const lingshu::task::TaskProgressFn progress =
        [&progress_calls, &last_phase](const lingshu::task::TaskProgress& update) {
            ++progress_calls;
            DEBUG_EXPECT_TRUE(update.has_download);
            last_phase = update.download.phase;
        };

    // 仓库中不存在该变体：明确报错且不写 progress
    {
        std::vector<lingshu::RepoFile> files = repo_files;
        std::vector<std::string> skipped;
        std::string error;
        DEBUG_EXPECT_FALSE(lingshu::prepare_install_files(
            files, "org/model", "model-F16.gguf", progress, skipped, error));
        DEBUG_EXPECT_TRUE(!error.empty());
        DEBUG_EXPECT_EQ(progress_calls, 0);
    }
    // 非法形态同样不写 progress
    {
        std::vector<lingshu::RepoFile> files = repo_files;
        std::vector<std::string> skipped;
        std::string error;
        DEBUG_EXPECT_FALSE(lingshu::prepare_install_files(
            files, "org/model", "../escape.gguf", progress, skipped, error));
        DEBUG_EXPECT_EQ(progress_calls, 0);
    }
    // 合法变体：收窄成功且唯一一次 resolve 进度在校验之后发出
    {
        std::vector<lingshu::RepoFile> files = repo_files;
        std::vector<std::string> skipped;
        std::string error;
        DEBUG_EXPECT_TRUE(lingshu::prepare_install_files(
            files, "org/model", "model-Q8_0.gguf", progress, skipped, error));
        DEBUG_EXPECT_EQ(progress_calls, 1);
        DEBUG_EXPECT_STREQ(last_phase.c_str(), "resolve");
        DEBUG_EXPECT_EQ(files.size(), std::size_t(2));
        DEBUG_EXPECT_STREQ(files[1].path.c_str(), "model-Q8_0.gguf");
    }
}

int main(int argc, char** argv) {
    auto config = debug::test::init(&argc, argv);
    return debug::test::run_all_tests(config);
}
