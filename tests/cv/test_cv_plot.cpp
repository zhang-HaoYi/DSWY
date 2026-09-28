// CV::plot 绘图模块单元测试
// 覆盖：折线图 / 混淆矩阵 / 标签分布柱状图 / 多图拼版 / save_image 落盘
// 断言使用 debug::test 框架（snake_case 宏），全程不依赖异常

#include "CV/plot/plot.h"
#include "CV/io/stb_image.h"
#include <opencv2/opencv.hpp>
#include <chrono>
#include <filesystem>
#include <string>
#include <system_error>
#include <utility>
#include <variant>
#include "debug/test.hpp"

using namespace CV::plot;
using CV::cv_error;  // 错误码枚举位于 CV 命名空间

// draw_charts 的输入元素类型
using plot_variant = std::variant<line_chart, confusion_matrix_chart, distribution_chart>;

// 可执行文件所在目录（main 中由 argv[0] 推得），用于可选产物输出
static std::filesystem::path g_exe_dir;

// =====================================================================
// 辅助函数
// =====================================================================

// 构造一条折线序列；x 为空表示交由绘图模块自动取 0..n-1
static line_series make_series(const std::string& name,
                               std::vector<double> y,
                               std::vector<double> x = {})
{
    line_series s;
    s.name = name;
    s.x = std::move(x);
    s.y = std::move(y);
    return s;
}

// 图像健全性断言：非空、尺寸与 config 一致、类型 CV_8UC3、
// 中心绘图区存在非白像素（网格/坐标轴/图形），排除全白空图
static void check_mat_sanity(const cv::Mat& img, const plot_config& config)
{
    DEBUG_ASSERT_TRUE(!img.empty());
    DEBUG_ASSERT_EQ(img.cols, config.width);
    DEBUG_ASSERT_EQ(img.rows, config.height);
    DEBUG_ASSERT_EQ(img.type(), static_cast<int>(CV_8UC3));

    cv::Mat roi = img(cv::Rect(config.width / 4, config.height / 4,
                               config.width / 2, config.height / 2));
    cv::Mat non_white;
    cv::inRange(roi, cv::Scalar(0, 0, 0), cv::Scalar(245, 245, 245), non_white);
    DEBUG_EXPECT_GT(cv::countNonZero(non_white), 0);
}

// 错误分支断言：结果失败且错误码与预期一致
static void expect_failure(const mylib::result<cv::Mat, cv_error>& r, cv_error expected)
{
    DEBUG_EXPECT_FALSE(r.ok());
    DEBUG_EXPECT_EQ(static_cast<int>(r.error()), static_cast<int>(expected));
}

// =====================================================================
// 折线图
// =====================================================================

// 多序列：含 name 进图例，其中一条 x 省略（自动 0..n-1）
DEBUG_TEST(plot, line_chart_multi_series) {
    line_chart chart;
    chart.title = "training curves";
    chart.x_label = "epoch";
    chart.y_label = "loss";
    chart.series.push_back(make_series("train", {1.0, 2.5, 2.0, 4.0, 3.5}, {0, 1, 2, 3, 4}));
    chart.series.push_back(make_series("valid", {0.8, 1.6, 2.4, 2.1, 3.0}));  // x 省略

    plot_config config;
    auto img = draw_line_chart(chart, config);
    DEBUG_ASSERT_TRUE(img.ok());
    check_mat_sanity(img.value(), config);
}

// 单序列 x 省略：自动取 0..n-1
DEBUG_TEST(plot, line_chart_auto_x) {
    line_chart chart;
    chart.series.push_back(make_series("", {1.0, 3.0, 2.0, 4.0}));

    auto img = draw_line_chart(chart);
    DEBUG_ASSERT_TRUE(img.ok());
    check_mat_sanity(img.value(), plot_config{});
}

// 单点退化：只有 1 个数据点也应成功渲染
DEBUG_TEST(plot, line_chart_single_point) {
    line_chart chart;
    chart.series.push_back(make_series("only", {3.0}));

    auto img = draw_line_chart(chart);
    DEBUG_ASSERT_TRUE(img.ok());
    check_mat_sanity(img.value(), plot_config{});
}

// 空 series 错误分支
DEBUG_TEST(plot, line_chart_empty_series) {
    line_chart chart;  // series 为空
    expect_failure(draw_line_chart(chart), cv_error::empty_input);
}

// x/y 数量不匹配错误分支
DEBUG_TEST(plot, line_chart_xy_mismatch) {
    line_chart chart;
    chart.series.push_back(make_series("bad", {1.0, 2.0}, {0, 1, 2}));
    expect_failure(draw_line_chart(chart), cv_error::invalid_param);
}

// =====================================================================
// 混淆矩阵
// =====================================================================

// 3x3 正常：class_names 齐全
DEBUG_TEST(plot, confusion_matrix_ok) {
    confusion_matrix_chart chart;
    chart.title = "confusion matrix";
    chart.matrix = {{5, 1, 0}, {1, 7, 2}, {0, 1, 4}};
    chart.class_names = {"cat", "dog", "bird"};

    plot_config config;
    auto img = draw_confusion_matrix(chart, config);
    DEBUG_ASSERT_TRUE(img.ok());
    check_mat_sanity(img.value(), config);
}

// class_names 不齐：少于矩阵阶数时回退序号，仍应成功
DEBUG_TEST(plot, confusion_matrix_partial_names) {
    confusion_matrix_chart chart;
    chart.matrix = {{5, 1, 0}, {1, 7, 2}, {0, 1, 4}};
    chart.class_names = {"cat", "dog"};  // 缺第 3 个

    auto img = draw_confusion_matrix(chart);
    DEBUG_ASSERT_TRUE(img.ok());
    check_mat_sanity(img.value(), plot_config{});
}

// 非方阵错误分支：2 行 3 列
DEBUG_TEST(plot, confusion_matrix_nonsquare) {
    confusion_matrix_chart chart;
    chart.matrix = {{1, 2, 3}, {4, 5, 6}};
    expect_failure(draw_confusion_matrix(chart), cv_error::invalid_param);
}

// 负值错误分支
DEBUG_TEST(plot, confusion_matrix_negative) {
    confusion_matrix_chart chart;
    chart.matrix = {{5, -1, 0}, {1, 7, 2}, {0, 1, 4}};
    expect_failure(draw_confusion_matrix(chart), cv_error::invalid_param);
}

// 空矩阵错误分支
DEBUG_TEST(plot, confusion_matrix_empty) {
    confusion_matrix_chart chart;  // matrix 为空
    expect_failure(draw_confusion_matrix(chart), cv_error::empty_input);
}

// =====================================================================
// 数据集标签分布
// =====================================================================

// 正常多类：计数统计 + 类名刻度
DEBUG_TEST(plot, distribution_multi_class) {
    distribution_chart chart;
    chart.title = "dataset distribution";
    chart.x_label = "class";
    chart.y_label = "count";
    chart.labels = {0, 0, 1, 1, 1, 2, 2, 2, 2};
    chart.class_names = {"cat", "dog", "bird"};

    plot_config config;
    auto img = draw_dataset_distribution(chart, config);
    DEBUG_ASSERT_TRUE(img.ok());
    check_mat_sanity(img.value(), config);
}

// 单类退化：全部标签同一 id
DEBUG_TEST(plot, distribution_single_class) {
    distribution_chart chart;
    chart.labels = {5, 5, 5};

    auto img = draw_dataset_distribution(chart);
    DEBUG_ASSERT_TRUE(img.ok());
    check_mat_sanity(img.value(), plot_config{});
}

// 空 labels 错误分支
DEBUG_TEST(plot, distribution_empty) {
    distribution_chart chart;  // labels 为空
    expect_failure(draw_dataset_distribution(chart), cv_error::empty_input);
}

// =====================================================================
// 多图拼版
// =====================================================================

// 混合 3 种图表排入 2x2 网格（cols=2，留 1 空位）
DEBUG_TEST(plot, charts_grid_2x2) {
    line_chart line;
    line.title = "curve";
    line.series.push_back(make_series("s", {1.0, 3.0, 2.0, 4.0}));

    confusion_matrix_chart cm;
    cm.matrix = {{5, 1}, {1, 7}};

    distribution_chart dist;
    dist.labels = {0, 0, 1, 1, 2};

    std::vector<plot_variant> charts = {line, cm, dist};

    plot_config config;
    config.margin = 30;  // 拼版子区域较小，收窄边距
    auto img = draw_charts(charts, 2, config);
    DEBUG_ASSERT_TRUE(img.ok());
    check_mat_sanity(img.value(), config);
}

// cols=1 竖排：3 张图排 3 行
DEBUG_TEST(plot, charts_single_column) {
    line_chart line;
    line.series.push_back(make_series("s", {1.0, 3.0, 2.0}));

    confusion_matrix_chart cm;
    cm.matrix = {{5, 1}, {1, 7}};

    distribution_chart dist;
    dist.labels = {0, 0, 1};

    std::vector<plot_variant> charts = {line, cm, dist};

    plot_config config;
    config.margin = 30;
    auto img = draw_charts(charts, 1, config);
    DEBUG_ASSERT_TRUE(img.ok());
    check_mat_sanity(img.value(), config);
}

// cols<=0 自动布局：ceil(sqrt(3))=2 列
DEBUG_TEST(plot, charts_auto_layout) {
    line_chart line;
    line.series.push_back(make_series("s", {1.0, 3.0, 2.0}));

    confusion_matrix_chart cm;
    cm.matrix = {{5, 1}, {1, 7}};

    distribution_chart dist;
    dist.labels = {0, 0, 1};

    std::vector<plot_variant> charts = {line, cm, dist};

    plot_config config;
    config.margin = 30;
    auto img = draw_charts(charts, 0, config);  // cols=0 -> 自动
    DEBUG_ASSERT_TRUE(img.ok());
    check_mat_sanity(img.value(), config);
}

// 空 vector 错误分支
DEBUG_TEST(plot, charts_empty) {
    std::vector<plot_variant> charts;
    expect_failure(draw_charts(charts, 2), cv_error::empty_input);
}

// =====================================================================
// save_image 落盘
// =====================================================================

// 折线图结果保存 png：返回 ok 且文件存在非空；不支持扩展名走错误分支
DEBUG_TEST(plot, save_image_roundtrip) {
    // 临时目录：系统 temp 下建唯一子目录
    std::error_code ec;
    std::filesystem::path base = std::filesystem::temp_directory_path(ec);
    DEBUG_ASSERT_TRUE(!ec);
    auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    std::filesystem::path dir = base / ("mylib_plot_test_" + std::to_string(stamp));
    std::filesystem::create_directories(dir, ec);
    DEBUG_ASSERT_TRUE(!ec);

    // 正常保存 png
    line_chart chart;
    chart.title = "save test";
    chart.series.push_back(make_series("s", {1.0, 3.0, 2.0, 4.0}));
    auto img = draw_line_chart(chart);
    DEBUG_ASSERT_TRUE(img.ok());

    std::filesystem::path png_path = dir / "line.png";
    auto saved = CV::io::save_image(img.value(), png_path);
    DEBUG_EXPECT_TRUE(saved.ok());
    DEBUG_ASSERT_TRUE(std::filesystem::exists(png_path, ec));
    auto size = std::filesystem::file_size(png_path, ec);
    DEBUG_EXPECT_TRUE(!ec && size > 0);

    // 不支持的扩展名 -> 错误分支
    auto bad = CV::io::save_image(img.value(), dir / "out.xyz");
    DEBUG_EXPECT_FALSE(bad.ok());

    // 清理临时目录
    std::filesystem::remove_all(dir, ec);
    DEBUG_EXPECT_TRUE(!ec);
}

// 可选产物：把 4 张代表图写到可执行目录 plot_test_output/ 下，便于人工查验
// 失败不致命（EXPECT 非致命断言；无法确定可执行目录时直接跳过）
DEBUG_TEST(plot, write_artifacts) {
    if (g_exe_dir.empty()) {
        return;  // 无法确定可执行目录，跳过产物输出
    }
    std::error_code ec;
    std::filesystem::path out_dir = g_exe_dir / "plot_test_output";
    std::filesystem::create_directories(out_dir, ec);
    DEBUG_EXPECT_TRUE(!ec);
    if (ec) {
        return;
    }

    // 1) 折线图（多序列 + 图例）
    line_chart line;
    line.title = "training curves";
    line.x_label = "epoch";
    line.y_label = "loss";
    line.series.push_back(make_series("train", {1.0, 2.5, 2.0, 4.0, 3.5}));
    line.series.push_back(make_series("valid", {0.8, 1.6, 2.4, 2.1, 3.0}));
    auto img_line = draw_line_chart(line);
    if (img_line.ok()) {
        DEBUG_EXPECT_TRUE(CV::io::save_image(img_line.value(), out_dir / "line.png").ok());
    }

    // 2) 混淆矩阵
    confusion_matrix_chart cm;
    cm.title = "confusion matrix";
    cm.matrix = {{5, 1, 0}, {1, 7, 2}, {0, 1, 4}};
    cm.class_names = {"cat", "dog", "bird"};
    auto img_cm = draw_confusion_matrix(cm);
    if (img_cm.ok()) {
        DEBUG_EXPECT_TRUE(CV::io::save_image(img_cm.value(), out_dir / "confusion.png").ok());
    }

    // 3) 标签分布
    distribution_chart dist;
    dist.title = "dataset distribution";
    dist.labels = {0, 0, 1, 1, 1, 2, 2, 2, 2};
    dist.class_names = {"cat", "dog", "bird"};
    auto img_dist = draw_dataset_distribution(dist);
    if (img_dist.ok()) {
        DEBUG_EXPECT_TRUE(CV::io::save_image(img_dist.value(), out_dir / "distribution.png").ok());
    }

    // 4) 多图拼版
    std::vector<plot_variant> charts = {line, cm, dist};
    auto img_grid = draw_charts(charts, 2);
    if (img_grid.ok()) {
        DEBUG_EXPECT_TRUE(CV::io::save_image(img_grid.value(), out_dir / "grid.png").ok());
    }
}

int main(int argc, char** argv) {
    // 记录可执行文件所在目录，供产物测试使用（全程不抛异常）
    std::error_code ec;
    if (argc > 0) {
        std::filesystem::path exe = std::filesystem::absolute(argv[0], ec);
        if (!ec) {
            g_exe_dir = exe.parent_path();
        }
    }
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}
