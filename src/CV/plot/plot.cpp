// plot 绘图子模块实现
//
// 纯面向过程的轻量图表绘制：折线图 / 混淆矩阵 / 标签分布柱状图 / 多图拼版
// 所有辅助函数（nice 刻度、调色板、坐标映射、渲染核心）均位于匿名命名空间，不进头文件
// 单图公开函数与 draw_charts 复用同一套渲染核心，保证单图与拼版布局一致

#include "CV/plot/plot.h"

#include "message/print.hpp"

#include <opencv2/core.hpp>
#include <opencv2/imgproc.hpp>
#include <algorithm>
#include <cmath>
#include <iomanip>
#include <map>
#include <sstream>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

namespace CV::plot {

namespace {

// =====================================================================
// 常量与调色板
// =====================================================================

// 内置 10 色高区分度 BGR 调色板（蓝、红、绿、橙、紫、青、褐、粉、黄、灰蓝）
constexpr int k_palette_count = 10;
const cv::Scalar k_palette[k_palette_count] = {
    {220, 80, 60},    // 蓝（主色，单条序列固定用）
    {60, 60, 220},    // 红
    {80, 180, 60},    // 绿
    {0, 150, 255},    // 橙
    {160, 60, 180},   // 紫
    {200, 200, 60},   // 青
    {60, 90, 120},    // 褐
    {140, 100, 220},  // 粉
    {220, 220, 0},    // 黄
    {150, 130, 110},  // 灰蓝
};

const cv::Scalar k_grid_color(230, 230, 230);      // 浅灰网格线
const cv::Scalar k_axis_color(60, 60, 60);         // 深灰边框轴
const cv::Scalar k_text_color(40, 40, 40);         // 文字深灰
const cv::Scalar k_white(255, 255, 255);           // 白底
const cv::Scalar k_matrix_blue(200, 80, 20);       // 混淆矩阵渐变深端（蓝）
const cv::Scalar k_cell_border(200, 200, 200);     // 混淆矩阵格子浅灰边框

constexpr int k_font = cv::FONT_HERSHEY_SIMPLEX;   // 全部文字统一字体
constexpr double k_tick_font_scale = 0.4;          // 刻度标签
constexpr double k_label_font_scale = 0.5;         // 轴标签/图例
constexpr double k_title_font_scale = 0.6;         // 标题
constexpr int k_separator_gray = 150;              // 子图分隔线灰度

// 按子图内序列序号取调色板颜色（序号循环）；单条序列固定用主色
cv::Scalar palette_color(int index, int series_count)
{
    if (series_count <= 1) {
        return k_palette[0];
    }
    return k_palette[index % k_palette_count];
}

// =====================================================================
// 文本辅助
// =====================================================================

// 检测字符串是否包含非 ASCII 字符（中文等，Hershey 字体无法渲染）
bool has_non_ascii(const std::string& text)
{
    for (char ch : text) {
        if (static_cast<unsigned char>(ch) > 0x7F) {
            return true;
        }
    }
    return false;
}

// 文本清洗：含非 ASCII 字符时打印警告；
// fallback_index >= 0 时以序号代替（类名/图例名），否则置空（标题/轴标签）
std::string sanitize_text(const std::string& text, int fallback_index = -1)
{
    if (!has_non_ascii(text)) {
        return text;
    }
    std::string action = (fallback_index >= 0)
        ? "以序号 " + std::to_string(fallback_index) + " 代替"
        : "已忽略";
    print(MES::_war, "<CV_Plot> 文本 \"" + text
          + "\" 含非 ASCII 字符，Hershey 字体无法渲染，" + action);
    return fallback_index >= 0 ? std::to_string(fallback_index) : std::string();
}

// 绘制水平文本；center_x 为真时以 org.x 为中心水平居中
void draw_text(cv::Mat& dst, const std::string& text, cv::Point org,
               double font_scale, cv::Scalar color, bool center_x = false)
{
    if (text.empty()) {
        return;
    }
    if (center_x) {
        int base = 0;
        cv::Size size = cv::getTextSize(text, k_font, font_scale, 1, &base);
        org.x -= size.width / 2;
    }
    cv::putText(dst, text, org, k_font, font_scale, color, 1, cv::LINE_AA);
}

// 绘制旋转 90° 的竖排文本（用于 Y 轴标签），以 center 为中心
// 原理：先在白色底板上渲染文本，转置+翻转得到逆时针 90° 旋转，仅贴回非白色像素
void draw_text_rotated(cv::Mat& dst, const std::string& text, cv::Point center,
                       double font_scale, cv::Scalar color)
{
    if (text.empty()) {
        return;
    }
    int base = 0;
    cv::Size size = cv::getTextSize(text, k_font, font_scale, 1, &base);
    int w = size.width + 4;
    int h = size.height + base + 6;
    if (w <= 0 || h <= 0) {
        return;
    }
    cv::Mat board(h, w, CV_8UC3, k_white);
    cv::putText(board, text, cv::Point(2, h - base - 2),
                k_font, font_scale, color, 1, cv::LINE_AA);
    cv::Mat rotated;
    cv::transpose(board, rotated);
    cv::flip(rotated, rotated, 0);  // 逆时针 90°：自下而上阅读

    // 仅拷贝非白色像素，避免遮盖背景
    cv::Mat mask;
    cv::inRange(rotated, cv::Scalar(250, 250, 250), cv::Scalar(255, 255, 255), mask);
    cv::bitwise_not(mask, mask);

    // 目标放置区域以 center 为中心，与画布边界求交得到可见部分；
    // 交集平移到 rotated/mask 的局部坐标后再切片拷贝，防止越界断言
    cv::Rect dst_roi(center.x - rotated.cols / 2, center.y - rotated.rows / 2,
                     rotated.cols, rotated.rows);
    dst_roi &= cv::Rect(0, 0, dst.cols, dst.rows);  // 画布上的可见区域
    if (dst_roi.width <= 0 || dst_roi.height <= 0) {
        return;  // 文字完全落在画布外
    }
    // 交集在局部图上的对应切片（局部原点相对画布偏移取负即得）
    cv::Rect src_roi(dst_roi.x - (center.x - rotated.cols / 2),
                     dst_roi.y - (center.y - rotated.rows / 2),
                     dst_roi.width, dst_roi.height);
    rotated(src_roi).copyTo(dst(dst_roi), mask(src_roi));
}

// 截断过长文本以适配 max_px 像素宽度，截断后以 ".." 结尾（调用前需已清洗为 ASCII）
std::string truncate_text(const std::string& text, int max_px, double font_scale)
{
    if (text.empty() || max_px <= 0) {
        return text;
    }
    int base = 0;
    cv::Size size = cv::getTextSize(text, k_font, font_scale, 1, &base);
    if (size.width <= max_px) {
        return text;
    }
    std::string out = text;
    while (!out.empty()) {
        out.pop_back();
        std::string candidate = out + "..";
        cv::Size s2 = cv::getTextSize(candidate, k_font, font_scale, 1, &base);
        if (s2.width <= max_px) {
            return candidate;
        }
    }
    return "..";
}

// =====================================================================
// 轴范围与刻度
// =====================================================================

struct tick_axis {
    double start = 0.0;   // 第一根刻度值
    double step = 1.0;    // 刻度步长
    int count = 0;        // 刻度根数
};

// nice number 刻度算法：候选步长 {1,2,5}×10^n，选刻度数落在 4~8 的最小步长
tick_axis nice_ticks(double min_v, double max_v)
{
    double range = max_v - min_v;
    if (range <= 0.0) {
        range = 1.0;
    }

    // 从足够小的步长开始按 10 倍扫描；候选步长间比值 <= 2.5，
    // 故首个刻度数 <= 8 的落点必然 >= 4，无需额外判断下界
    static const double k_multipliers[] = {1.0, 2.0, 5.0};
    double step = std::pow(10.0, std::floor(std::log10(range)) - 2.0);
    for (int guard = 0; guard < 64; ++guard) {
        for (double m : k_multipliers) {
            double s = step * m;
            int count = static_cast<int>(std::floor(max_v / s))
                      - static_cast<int>(std::ceil(min_v / s)) + 1;
            if (count >= 4 && count <= 8) {
                return {std::ceil(min_v / s) * s, s, count};
            }
        }
        step *= 10.0;
    }
    // 兜底（理论上不可达）：均匀 4 等分
    return {min_v, range / 4.0, 5};
}

// 刻度值格式化：按步长确定小数位数，去除多余小数尾零
std::string format_tick(double value, double step)
{
    int decimals = 0;
    double s = std::fabs(step);
    while (decimals < 6 && std::fabs(s - std::round(s)) > 1e-9) {
        s *= 10.0;
        ++decimals;
    }
    std::ostringstream oss;
    oss << std::fixed << std::setprecision(decimals) << value;
    std::string out = oss.str();
    std::size_t dot = out.find('.');
    if (dot != std::string::npos) {
        std::size_t last = out.find_last_not_of('0');
        if (last == dot) {
            out = out.substr(0, dot);        // 小数部分全为 0，连小数点一起去掉
        } else {
            out = out.substr(0, last + 1);   // 去除尾零
        }
    }
    if (out == "-0") {
        out = "0";
    }
    return out;
}

// 数据范围向外扩 5% padding；min==max 时上下各扩 1
void pad_range(double& min_v, double& max_v)
{
    double range = max_v - min_v;
    if (range <= 0.0) {
        min_v -= 1.0;
        max_v += 1.0;
        return;
    }
    double pad = range * 0.05;
    min_v -= pad;
    max_v += pad;
}

// =====================================================================
// 坐标映射与布局
// =====================================================================

// 坐标映射器：数据坐标 -> area 内像素坐标（y 轴向上）
struct coord_mapper {
    double x_min = 0.0, x_max = 1.0;
    double y_min = 0.0, y_max = 1.0;
    cv::Rect area;   // 绘图区

    cv::Point to_pixel(double x, double y) const
    {
        double tx = (x_max > x_min) ? (x - x_min) / (x_max - x_min) : 0.5;
        double ty = (y_max > y_min) ? (y - y_min) / (y_max - y_min) : 0.5;
        int px = area.x + static_cast<int>(std::lround(tx * (area.width - 1)));
        int py = area.y + area.height - 1
               - static_cast<int>(std::lround(ty * (area.height - 1)));
        return {px, py};
    }
};

// 计算绘图区（去掉四周 margin 的内部矩形）；margin 过大时按区域尺寸收敛
cv::Rect plot_area_of(const cv::Rect& area, int margin)
{
    int m = std::min(margin, std::min(area.width, area.height) / 4);
    m = std::max(m, 8);
    return cv::Rect(area.x + m, area.y + m,
                    std::max(area.width - 2 * m, 1),
                    std::max(area.height - 2 * m, 1));
}

// 绘制网格线、刻度标签与深灰边框轴（折线图/分布图共用）
// xt.count 为 0 时跳过 X 向网格与刻度（分布图的 X 轴刻度为类名）
void draw_grid_and_ticks(cv::Mat& dst, const cv::Rect& area,
                         const tick_axis& xt, const tick_axis& yt,
                         const coord_mapper& mapper)
{
    // 纵向网格 + X 刻度标签
    for (int i = 0; i < xt.count; ++i) {
        double v = xt.start + i * xt.step;
        cv::Point p = mapper.to_pixel(v, 0.0);
        cv::line(dst, cv::Point(p.x, area.y),
                 cv::Point(p.x, area.y + area.height - 1), k_grid_color, 1, cv::LINE_AA);
        draw_text(dst, format_tick(v, xt.step),
                  cv::Point(p.x, area.y + area.height + 14),
                  k_tick_font_scale, k_text_color, true);
    }
    // 横向网格 + Y 刻度标签（右对齐于绘图区左侧）
    for (int i = 0; i < yt.count; ++i) {
        double v = yt.start + i * yt.step;
        cv::Point p = mapper.to_pixel(0.0, v);
        cv::line(dst, cv::Point(area.x, p.y),
                 cv::Point(area.x + area.width - 1, p.y), k_grid_color, 1, cv::LINE_AA);
        std::string label = format_tick(v, yt.step);
        int base = 0;
        cv::Size size = cv::getTextSize(label, k_font, k_tick_font_scale, 1, &base);
        draw_text(dst, label, cv::Point(area.x - 6 - size.width, p.y + 4),
                  k_tick_font_scale, k_text_color);
    }
    // 深灰边框轴
    cv::rectangle(dst, area, k_axis_color, 1, cv::LINE_AA);
}

// =====================================================================
// 参数校验（返回 result<void>，失败携带错误码与描述）
// =====================================================================

// config 校验：width/height <=0 或 < 2*margin+50、margin <= 0 均为非法
mylib::result<void, cv_error> validate_config(const plot_config& config)
{
    if (config.margin <= 0) {
        return mylib::result<void, cv_error>::failure(
            cv_error::invalid_param,
            "绘图配置非法: margin 必须为正数, 实际 " + std::to_string(config.margin));
    }
    if (config.width <= 0 || config.height <= 0) {
        return mylib::result<void, cv_error>::failure(
            cv_error::invalid_param,
            "绘图配置非法: width/height 必须为正数, 实际 "
            + std::to_string(config.width) + "x" + std::to_string(config.height));
    }
    int min_size = 2 * config.margin + 50;
    if (config.width < min_size || config.height < min_size) {
        return mylib::result<void, cv_error>::failure(
            cv_error::invalid_param,
            "绘图配置非法: width/height 不得小于 2*margin+50=" + std::to_string(min_size)
            + ", 实际 " + std::to_string(config.width) + "x" + std::to_string(config.height));
    }
    return mylib::result<void, cv_error>::success();
}

mylib::result<void, cv_error> validate_line_chart(const line_chart& chart)
{
    if (chart.series.empty()) {
        return mylib::result<void, cv_error>::failure(
            cv_error::empty_input, "绘制折线图失败: series 为空");
    }
    for (std::size_t i = 0; i < chart.series.size(); ++i) {
        const line_series& s = chart.series[i];
        if (s.y.empty()) {
            return mylib::result<void, cv_error>::failure(
                cv_error::empty_input,
                "绘制折线图失败: series[" + std::to_string(i) + "] 的 y 为空");
        }
        if (!s.x.empty() && s.x.size() != s.y.size()) {
            return mylib::result<void, cv_error>::failure(
                cv_error::invalid_param,
                "绘制折线图失败: series[" + std::to_string(i) + "] 的 x/y 数量不匹配 ("
                + std::to_string(s.x.size()) + " vs " + std::to_string(s.y.size()) + ")");
        }
    }
    return mylib::result<void, cv_error>::success();
}

mylib::result<void, cv_error> validate_confusion_matrix(const confusion_matrix_chart& chart)
{
    if (chart.matrix.empty()) {
        return mylib::result<void, cv_error>::failure(
            cv_error::empty_input, "绘制混淆矩阵失败: matrix 为空");
    }
    std::size_t n = chart.matrix.size();
    for (std::size_t i = 0; i < n; ++i) {
        if (chart.matrix[i].size() != n) {
            return mylib::result<void, cv_error>::failure(
                cv_error::invalid_param,
                "绘制混淆矩阵失败: matrix 不是方阵 (第 " + std::to_string(i)
                + " 行长度 " + std::to_string(chart.matrix[i].size())
                + " != " + std::to_string(n) + ")");
        }
        // 混淆矩阵计数值不得为负
        for (int v : chart.matrix[i]) {
            if (v < 0) {
                return mylib::result<void, cv_error>::failure(
                    cv_error::invalid_param,
                    "绘制混淆矩阵失败: matrix 含负值 (第 " + std::to_string(i)
                    + " 行出现 " + std::to_string(v) + ")");
            }
        }
    }
    return mylib::result<void, cv_error>::success();
}

mylib::result<void, cv_error> validate_distribution(const distribution_chart& chart)
{
    if (chart.labels.empty()) {
        return mylib::result<void, cv_error>::failure(
            cv_error::empty_input, "绘制分布图失败: labels 为空");
    }
    return mylib::result<void, cv_error>::success();
}

// =====================================================================
// 渲染核心（在 area 矩形内绘制整张子图，含标题/轴/图例）
// 单图公开函数与 draw_charts 均调用同一核心，保证布局一致
// =====================================================================

// 折线图渲染核心
void render_line_chart(cv::Mat& dst, const cv::Rect& area,
                       const line_chart& chart, const plot_config& config)
{
    cv::Rect area_plot = plot_area_of(area, config.margin);
    if (area_plot.width < 10 || area_plot.height < 10) {
        return;  // 子区域过小，无法绘制
    }

    // 汇总全部序列的数据范围；x 为空的序列自动取 0..n-1
    double x_min = 0.0, x_max = 0.0, y_min = 0.0, y_max = 0.0;
    bool first = true;
    for (const line_series& s : chart.series) {
        for (std::size_t i = 0; i < s.y.size(); ++i) {
            double x = s.x.empty() ? static_cast<double>(i) : s.x[i];
            double y = s.y[i];
            if (first) {
                x_min = x_max = x;
                y_min = y_max = y;
                first = false;
            } else {
                x_min = std::min(x_min, x);
                x_max = std::max(x_max, x);
                y_min = std::min(y_min, y);
                y_max = std::max(y_max, y);
            }
        }
    }
    pad_range(x_min, x_max);
    pad_range(y_min, y_max);

    tick_axis xt = nice_ticks(x_min, x_max);
    tick_axis yt = nice_ticks(y_min, y_max);
    coord_mapper mapper{x_min, x_max, y_min, y_max, area_plot};

    draw_grid_and_ticks(dst, area_plot, xt, yt, mapper);

    // 标题与轴标签（含非 ASCII 清洗，清洗后为空则跳过）
    std::string title = sanitize_text(chart.title);
    std::string x_label = sanitize_text(chart.x_label);
    std::string y_label = sanitize_text(chart.y_label);
    if (!title.empty()) {
        draw_text(dst, title, cv::Point(area.x + area.width / 2, area.y + 20),
                  k_title_font_scale, k_text_color, true);
    }
    if (!x_label.empty()) {
        draw_text(dst, x_label,
                  cv::Point(area.x + area.width / 2, area.y + area.height - 8),
                  k_label_font_scale, k_text_color, true);
    }
    if (!y_label.empty()) {
        draw_text_rotated(dst, y_label,
                          cv::Point(area.x + 12, area.y + area.height / 2),
                          k_label_font_scale, k_text_color);
    }

    // 折线与数据点（点数 <= 50 时叠加实心圆点 r=3）
    const int series_count = static_cast<int>(chart.series.size());
    for (int si = 0; si < series_count; ++si) {
        const line_series& s = chart.series[si];
        cv::Scalar color = palette_color(si, series_count);
        std::vector<cv::Point> points;
        points.reserve(s.y.size());
        for (std::size_t i = 0; i < s.y.size(); ++i) {
            double x = s.x.empty() ? static_cast<double>(i) : s.x[i];
            points.push_back(mapper.to_pixel(x, s.y[i]));
        }
        if (points.size() >= 2) {
            cv::polylines(dst, points, false, color, 2, cv::LINE_AA);
        }
        if (points.size() <= 50) {
            for (const cv::Point& p : points) {
                cv::circle(dst, p, 3, color, -1, cv::LINE_AA);
            }
        }
    }

    // 图例：>= 2 条序列时右上角（色块 + 名称）
    if (series_count >= 2) {
        int base = 0;
        int text_h = cv::getTextSize("Ag", k_font, k_label_font_scale, 1, &base).height;
        int row_h = text_h + 8;
        int patch = text_h + 2;
        // 图例框高度受子区域限制，序列过多时按框高截断，只画前 visible 条
        int box_h = std::min(series_count * row_h + 8, area_plot.height - 4);
        int visible = std::max((box_h - 8) / row_h, 0);
        int max_w = 0;
        std::vector<std::string> names;
        names.reserve(static_cast<std::size_t>(series_count));
        for (int si = 0; si < series_count; ++si) {
            // 图例名含非 ASCII 时以序列序号代替
            std::string name = sanitize_text(chart.series[si].name, si);
            names.push_back(name);
            if (si < visible && !name.empty()) {
                cv::Size size = cv::getTextSize(name, k_font, k_label_font_scale, 1, &base);
                max_w = std::max(max_w, size.width);
            }
        }
        if (max_w > 0) {
            int box_w = std::min(max_w + patch + 18, area_plot.width - 4);
            cv::Point tl(area_plot.x + area_plot.width - box_w - 6, area_plot.y + 6);
            cv::Rect box(tl, cv::Size(box_w, box_h));
            cv::rectangle(dst, box, k_white, -1, cv::LINE_AA);
            cv::rectangle(dst, box, k_axis_color, 1, cv::LINE_AA);
            for (int si = 0; si < series_count && si < visible; ++si) {
                if (names[si].empty()) {
                    continue;
                }
                cv::Point p_tl(tl.x + 6, tl.y + 4 + si * row_h);
                cv::rectangle(dst, cv::Rect(p_tl, cv::Size(patch, patch)),
                              palette_color(si, series_count), -1, cv::LINE_AA);
                draw_text(dst, names[si],
                          cv::Point(p_tl.x + patch + 6, p_tl.y + patch - 1),
                          k_label_font_scale, k_text_color);
            }
        }
    }
}

// 混淆矩阵渲染核心
void render_confusion_matrix(cv::Mat& dst, const cv::Rect& area,
                             const confusion_matrix_chart& chart,
                             const plot_config& config)
{
    cv::Rect area_plot = plot_area_of(area, config.margin);
    if (area_plot.width < 10 || area_plot.height < 10) {
        return;  // 子区域过小，无法绘制
    }

    const int n = static_cast<int>(chart.matrix.size());
    int max_v = 0;
    for (const std::vector<int>& row : chart.matrix) {
        for (int v : row) {
            max_v = std::max(max_v, v);
        }
    }
    double norm = max_v > 0 ? static_cast<double>(max_v) : 1.0;  // max==0 按 1 处理

    // 方形格子，在绘图区内居中放置
    int cell = std::max(std::min(area_plot.width, area_plot.height) / n, 2);
    int grid_w = cell * n;
    int ox = area_plot.x + (area_plot.width - grid_w) / 2;
    int oy = area_plot.y + (area_plot.height - grid_w) / 2;

    // 类名：空则用序号；含非 ASCII 时打印警告并以序号代替
    std::vector<std::string> names(static_cast<std::size_t>(n));
    for (int i = 0; i < n; ++i) {
        if (i < static_cast<int>(chart.class_names.size())
            && !chart.class_names[i].empty()) {
            names[static_cast<std::size_t>(i)] = sanitize_text(chart.class_names[i], i);
        } else {
            names[static_cast<std::size_t>(i)] = std::to_string(i);
        }
    }

    // 格子填充（蓝白单色渐变，值越大越深）+ 浅灰边框 + 数值居中
    for (int r = 0; r < n; ++r) {
        for (int c = 0; c < n; ++c) {
            double t = static_cast<double>(chart.matrix[r][c]) / norm;
            cv::Scalar color = k_white * (1.0 - t) + k_matrix_blue * t;
            cv::Rect cell_rect(ox + c * cell, oy + r * cell, cell, cell);
            cv::rectangle(dst, cell_rect, color, -1);
            cv::rectangle(dst, cell_rect, k_cell_border, 1);
            if (cell >= 18) {
                // 强度 > 0.5 用白字，否则深字
                cv::Scalar text_color = (t > 0.5) ? k_white : k_text_color;
                draw_text(dst, std::to_string(chart.matrix[r][c]),
                          cv::Point(cell_rect.x + cell / 2, cell_rect.y + cell / 2 + 4),
                          k_tick_font_scale, text_color, true);
            }
        }
    }

    // 类名：X 轴（预测）下方、Y 轴（真实）左侧；矩阵即坐标，省略数值刻度
    if (cell >= 24) {
        for (int c = 0; c < n; ++c) {
            std::string label = truncate_text(names[static_cast<std::size_t>(c)],
                                              cell + 10, k_tick_font_scale);
            draw_text(dst, label, cv::Point(ox + c * cell + cell / 2, oy + grid_w + 14),
                      k_tick_font_scale, k_text_color, true);
        }
        for (int r = 0; r < n; ++r) {
            std::string label = truncate_text(names[static_cast<std::size_t>(r)],
                                              40, k_tick_font_scale);
            int base = 0;
            cv::Size size = cv::getTextSize(label, k_font, k_tick_font_scale, 1, &base);
            draw_text(dst, label,
                      cv::Point(ox - 6 - size.width, oy + r * cell + cell / 2 + 4),
                      k_tick_font_scale, k_text_color);
        }
    }

    // 标题与轴说明
    std::string title = sanitize_text(chart.title);
    if (!title.empty()) {
        draw_text(dst, title, cv::Point(area.x + area.width / 2, area.y + 20),
                  k_title_font_scale, k_text_color, true);
    }
    draw_text(dst, "Predicted", cv::Point(ox + grid_w / 2, oy + grid_w + 30),
              k_label_font_scale, k_text_color, true);
    draw_text_rotated(dst, "True", cv::Point(ox - 40, oy + grid_w / 2),
                      k_label_font_scale, k_text_color);
}

// 数据集标签分布（柱状图）渲染核心
void render_distribution(cv::Mat& dst, const cv::Rect& area,
                         const distribution_chart& chart, const plot_config& config)
{
    cv::Rect area_plot = plot_area_of(area, config.margin);
    if (area_plot.width < 10 || area_plot.height < 10) {
        return;  // 子区域过小，无法绘制
    }

    // 统计各类别 id 计数，按 id 升序排列
    std::map<int, int> counts;
    for (int id : chart.labels) {
        ++counts[id];
    }
    const int k = static_cast<int>(counts.size());
    int max_count = 0;
    for (const auto& entry : counts) {
        max_count = std::max(max_count, entry.second);
    }

    // Y 轴范围：0 ~ max_count*1.05；X 轴按柱槽等分（无数值刻度，类名即刻度）
    double y_max = max_count > 0 ? max_count * 1.05 : 1.0;
    tick_axis yt = nice_ticks(0.0, y_max);
    tick_axis xt_empty;  // count=0：跳过 X 向数值刻度
    coord_mapper mapper{0.0, static_cast<double>(k), 0.0, y_max, area_plot};
    draw_grid_and_ticks(dst, area_plot, xt_empty, yt, mapper);

    // 柱体：调色板循环着色，柱顶标计数，X 轴刻度为类名
    double slot = static_cast<double>(area_plot.width) / k;
    int bar_w = std::max(static_cast<int>(slot * 0.7), 2);
    int idx = 0;
    for (const auto& entry : counts) {
        int id = entry.first;
        int cnt = entry.second;
        double ratio = static_cast<double>(cnt) / y_max;
        int bar_h = static_cast<int>(
            std::lround(ratio * static_cast<double>(area_plot.height - 1)));
        int x0 = area_plot.x + static_cast<int>(std::lround(idx * slot))
               + static_cast<int>((slot - bar_w) / 2);
        int y0 = area_plot.y + area_plot.height - 1 - bar_h;
        cv::rectangle(dst, cv::Rect(x0, y0, bar_w, bar_h + 1),
                      palette_color(idx, k), -1);
        draw_text(dst, std::to_string(cnt), cv::Point(x0 + bar_w / 2, y0 - 4),
                  k_tick_font_scale, k_text_color, true);

        // 类名：id 落在 class_names 范围内用名称，否则用 id 本身；非 ASCII 清洗
        std::string name;
        if (!chart.class_names.empty() && id >= 0
            && id < static_cast<int>(chart.class_names.size())) {
            name = sanitize_text(chart.class_names[static_cast<std::size_t>(id)], id);
        } else {
            name = std::to_string(id);
        }
        name = truncate_text(name, static_cast<int>(slot) + 8, k_tick_font_scale);
        draw_text(dst, name,
                  cv::Point(area_plot.x + static_cast<int>(std::lround((idx + 0.5) * slot)),
                            area_plot.y + area_plot.height + 14),
                  k_tick_font_scale, k_text_color, true);
        ++idx;
    }

    // 标题与轴标签
    std::string title = sanitize_text(chart.title);
    std::string x_label = sanitize_text(chart.x_label);
    std::string y_label = sanitize_text(chart.y_label);
    if (!title.empty()) {
        draw_text(dst, title, cv::Point(area.x + area.width / 2, area.y + 20),
                  k_title_font_scale, k_text_color, true);
    }
    if (!x_label.empty()) {
        draw_text(dst, x_label,
                  cv::Point(area.x + area.width / 2, area.y + area.height - 8),
                  k_label_font_scale, k_text_color, true);
    }
    if (!y_label.empty()) {
        draw_text_rotated(dst, y_label,
                          cv::Point(area.x + 12, area.y + area.height / 2),
                          k_label_font_scale, k_text_color);
    }
}

} // namespace

// =====================================================================
// 公开接口
// =====================================================================

mylib::result<cv::Mat, cv_error> draw_line_chart(
    const line_chart& chart, const plot_config& config)
{
    auto cfg = validate_config(config);
    if (!cfg.ok()) {
        return mylib::result<cv::Mat, cv_error>::failure(cfg.error(), cfg.message());
    }
    auto data = validate_line_chart(chart);
    if (!data.ok()) {
        return mylib::result<cv::Mat, cv_error>::failure(data.error(), data.message());
    }

    cv::Mat canvas(config.height, config.width, CV_8UC3, k_white);
    render_line_chart(canvas, cv::Rect(0, 0, config.width, config.height), chart, config);
    return mylib::result<cv::Mat, cv_error>::success(std::move(canvas));
}

mylib::result<cv::Mat, cv_error> draw_confusion_matrix(
    const confusion_matrix_chart& chart, const plot_config& config)
{
    auto cfg = validate_config(config);
    if (!cfg.ok()) {
        return mylib::result<cv::Mat, cv_error>::failure(cfg.error(), cfg.message());
    }
    auto data = validate_confusion_matrix(chart);
    if (!data.ok()) {
        return mylib::result<cv::Mat, cv_error>::failure(data.error(), data.message());
    }

    cv::Mat canvas(config.height, config.width, CV_8UC3, k_white);
    render_confusion_matrix(canvas, cv::Rect(0, 0, config.width, config.height),
                            chart, config);
    return mylib::result<cv::Mat, cv_error>::success(std::move(canvas));
}

mylib::result<cv::Mat, cv_error> draw_dataset_distribution(
    const distribution_chart& chart, const plot_config& config)
{
    auto cfg = validate_config(config);
    if (!cfg.ok()) {
        return mylib::result<cv::Mat, cv_error>::failure(cfg.error(), cfg.message());
    }
    auto data = validate_distribution(chart);
    if (!data.ok()) {
        return mylib::result<cv::Mat, cv_error>::failure(data.error(), data.message());
    }

    cv::Mat canvas(config.height, config.width, CV_8UC3, k_white);
    render_distribution(canvas, cv::Rect(0, 0, config.width, config.height),
                        chart, config);
    return mylib::result<cv::Mat, cv_error>::success(std::move(canvas));
}

mylib::result<cv::Mat, cv_error> draw_charts(
    const std::vector<std::variant<line_chart, confusion_matrix_chart, distribution_chart>>& charts,
    int cols, const plot_config& config)
{
    if (charts.empty()) {
        return mylib::result<cv::Mat, cv_error>::failure(
            cv_error::empty_input, "多图拼版失败: charts 为空");
    }
    auto cfg = validate_config(config);
    if (!cfg.ok()) {
        return mylib::result<cv::Mat, cv_error>::failure(cfg.error(), cfg.message());
    }

    const int n = static_cast<int>(charts.size());
    // cols<=0 时自动取 ceil(sqrt(n))，并夹取到 [1, n]
    int cols_eff = cols > 0
        ? cols
        : static_cast<int>(std::ceil(std::sqrt(static_cast<double>(n))));
    cols_eff = std::clamp(cols_eff, 1, n);
    int rows = (n + cols_eff - 1) / cols_eff;

    cv::Mat canvas(config.height, config.width, CV_8UC3, k_white);

    // 逐格校验并渲染：每个子区域交给与单图相同的渲染核心，配色按子图内序号独立取
    for (int i = 0; i < n; ++i) {
        int col = i % cols_eff;
        int row = i / cols_eff;
        int x0 = col * config.width / cols_eff;
        int x1 = (col == cols_eff - 1) ? config.width : (col + 1) * config.width / cols_eff;
        int y0 = row * config.height / rows;
        int y1 = (row == rows - 1) ? config.height : (row + 1) * config.height / rows;
        cv::Rect cell(x0, y0, x1 - x0, y1 - y0);

        cv_error err = cv_error::success;
        std::string err_msg;
        std::visit([&](const auto& chart) {
            using chart_t = std::decay_t<decltype(chart)>;
            mylib::result<void, cv_error> v = mylib::result<void, cv_error>::success();
            if constexpr (std::is_same_v<chart_t, line_chart>) {
                v = validate_line_chart(chart);
                if (v.ok()) {
                    render_line_chart(canvas, cell, chart, config);
                }
            } else if constexpr (std::is_same_v<chart_t, confusion_matrix_chart>) {
                v = validate_confusion_matrix(chart);
                if (v.ok()) {
                    render_confusion_matrix(canvas, cell, chart, config);
                }
            } else if constexpr (std::is_same_v<chart_t, distribution_chart>) {
                v = validate_distribution(chart);
                if (v.ok()) {
                    render_distribution(canvas, cell, chart, config);
                }
            }
            if (!v.ok()) {
                err = v.error();
                err_msg = "多图拼版失败: charts[" + std::to_string(i) + "] " + v.message();
            }
        }, charts[i]);

        if (err != cv_error::success) {
            return mylib::result<cv::Mat, cv_error>::failure(err, err_msg);
        }
    }

    // 子图间 1px 分隔线
    cv::Scalar sep(k_separator_gray, k_separator_gray, k_separator_gray);
    for (int c = 1; c < cols_eff; ++c) {
        int x = c * config.width / cols_eff;
        cv::line(canvas, cv::Point(x, 0), cv::Point(x, config.height - 1), sep, 1);
    }
    for (int r = 1; r < rows; ++r) {
        int y = r * config.height / rows;
        cv::line(canvas, cv::Point(0, y), cv::Point(config.width - 1, y), sep, 1);
    }

    return mylib::result<cv::Mat, cv_error>::success(std::move(canvas));
}

} // namespace CV::plot
