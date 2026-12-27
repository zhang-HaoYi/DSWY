// depth_colormap.h
// 深度图伪彩渲染：百分位裁剪 + 固定量程钳制 + 近暖远冷色表（header-only，全部 inline）。
//
// 为什么需要本头（真机缺陷与根因）：
// 双目相机改为米制输出后，深度值 Z = fx * B / d = 60 / d（fx = 1000 px、基线 60 mm），
// 这是一条双曲线：视差 d 趋近 0 时深度趋于无穷。
//
//     d = 96   -> 0.625 m      d = 60  -> 1.0 m       d = 6  -> 10 m
//     d = 0.6  -> 100 m        d = 0.06 -> 1000 m
//
// 用全图 min/max 做线性归一化（历史做法）时，只要有一个噪声像素视差为 0.1，深度就是
// 600 m，max 被拉到 600，scale = 255 / (600 - 0.625) 约 0.42；真实场景 2 m 的像素算出
// (2 - 0.625) * 0.42 约 0.58，取整为 0，COLORMAP_JET(0) 是深蓝，于是整幅深度图看起来
// 全蓝、完全看不出深度结构。视差模式没有这个问题：视差有天然上界（num_disparities
// 通常 96），离群值拉不动量程。
//
// 修复三件事：
// 1. 百分位裁剪：取有效像素的 1% / 99% 分位数剔除离群值，再用固定量程钳制；
// 2. 色表方向：近处暖色（红）、远处冷色（蓝），符合深度图惯例；
// 3. 下沉到库：测试与 examples 共用同一份实现，不再各写一遍归一化。
//
// 复杂度：百分位用直方图法（两遍 O(n) 扫描 + 一遍渲染），不对整幅图排序。1280x720 共
// 92 万像素，每帧全排序是 O(n log n) 的毫秒级开销；直方图法只有线性扫描。实测数据见
// tests/cv/test_cv_depth_colormap.cpp 的计时打印。
//
// 落位理由：本头放在 camera/ 而不是 scaling/ 或 algo/。它只依赖 cv::Mat、不依赖任何
// 相机类，但它服务的唯一场景是深度相机的可视化（双目米制深度、RealSense 深度图），
// 与 scaling（尺寸变换）和 algo（特征/分割）的职责都不重叠；后续深度后处理（点云、
// 量程截断）也大概率长在 camera/ 下，同目录便于一起演进。
#pragma once

// ==============================================================================
// 头文件声明区（DSWY_* 规范宏；导出宏 DSWY_API 来自 include/config.hpp）
// ==============================================================================
#include "../../config.hpp"

// ==============================================================================
// 变量别名向后兼容区（MYLIB_* 旧名映射到 DSWY_* 规范名）
// ==============================================================================
#ifndef MYLIB_API
#  define MYLIB_API DSWY_API
#endif

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名与 dswy:: 命名空间）
// ==============================================================================


#include <opencv2/core.hpp>
#include <opencv2/imgproc.hpp>  // cv::applyColorMap（构建 JET 查表）

#include <algorithm>
#include <cstddef>
#include <limits>
#include <vector>

#include "CV/error.h"
#include "dswy/result.hpp"

namespace CV {

// ==============================================================================
// 类型定义
// ==============================================================================

// 百分位裁剪后的有效区间（与输入同单位：米或像素）。
//
// 独立成结构体而不是两个 double 出参：调用方要把它同时喂给 OSD 文字、点云截断与
// 告警阈值，成对传递才不会出现"只取了 lo 忘了 hi"的错配。
struct DepthRange {
    double lo_ = 0.0;  ///< 下界（invert_ 为 true 时映射到暖色端）
    double hi_ = 0.0;  ///< 上界（invert_ 为 true 时映射到冷色端）
};

// 深度伪彩渲染参数。
//
// 命名：类型名大驼峰（STANDARDS 1.1 对新建结构体的要求）；成员带尾下划线，同按该条
// 对新建类型的要求执行。与同目录存量 stereo_depth_params（蛇形、成员无尾下划线）不同，
// 本类型是新建代码，按现行规范命名，不沿用存量风格。
struct DepthColormapParams {
    // 下分位：剔除近处离群值。0 表示不裁下界
    double low_percentile_ = 0.01;
    // 上分位：剔除远处离群值（米制下这就是 600 m 噪声像素的挡板）。1 表示不裁上界
    double high_percentile_ = 0.99;

    // 固定量程钳制：大于 0 时把区间钳到该值，单位与输入一致（米或像素）。
    // 注意只钳制、不扩张：真实区间落在固定量程内时以百分位结果为准，
    // 所以 min_range_ = 0.3 不会把 0.5 m 的场景强行拉到 0.3 m 起。
    // 语义是"最多看到多远 / 最近看到多近"，不是"必须铺满这个量程"。
    // 与百分位区间无交集时（全场景都在量程之外）回退到百分位区间并仍返回成功，
    // 此时两个量程参数不生效——否则全场景超限会让整帧无区间可用。
    float min_range_ = 0.0f;   ///< > 0 时下界取 max(百分位下界, 本值)
    float max_range_ = 0.0f;   ///< > 0 时上界取 min(百分位上界, 本值)

    // 色表方向。true：输入值小的一端为暖色（米制深度即近处，深度图惯例）；
    // false：输入值大的一端为暖色。
    // 视差图输入时必须置 false：视差越大越近，与米制深度的大小方向相反，
    // 用 true 会把近处染成蓝色（历史缺陷修好后仍会踩的第二个坑）。
    bool invert_ = true;

    // 有效像素判据。true：值大于 0 才算有效（米制无效哨兵 0.0f、视差无效哨兵
    // -1000.0f 都被排除）；false：只要有限值就算有效（视差可为负的场景，
    // 例如 min_disparity 为负）。NaN 与无穷在任何取值下都判无效。
    bool valid_requires_positive_ = true;

    // 直方图桶数。桶数决定分位精度的粒度，也决定单帧的桶清零开销。
    // 精度口径：桶宽 = (max - min) / 桶数，取桶边界会把区间向外扩最多一个桶宽。
    // 常规量程（如 0.6~10 m，span 约 9.4 m）512 桶的桶宽约 18 mm，误差可忽略；
    // 量程被极端离群值撑到 600 m 时桶宽约 1.2 m，此时可上调到 4096（桶宽约 0.15 m）。
    int histogram_bins_ = 512;
};

// ==============================================================================
// 内部实现（CV::detail：STANDARDS 1.2 允许的第三级内部细分）
// ==============================================================================

namespace detail {

// 有效像素判据：requires_positive 时要求 v > 0，否则只要有限值即有效。
//
// 非有限值必须显式排除，两个方向都会毁掉整幅图：
// NaN 参与任何比较都是 false，所以 NaN 在 v > 0 判据下天然无效（无需额外分支）；
// 但 +inf 满足 v > 0，若放进来量程直接变无穷，hi 变 inf 后整幅图归一化全塌到 0，
// 又回到历史缺陷的"全蓝"。因此只对 inf 做一次上界比较，比调 std::isfinite 便宜
// （isfinite 在部分实现里是带位运算的非内联库函数，热循环里代价明显）。
inline bool depth_pixel_valid(float v, bool requires_positive) {
    if (requires_positive) {
        return v > 0.0f && v < std::numeric_limits<float>::infinity();
    }
    // 不限正负时 NaN 仍需排除（v == v 对 NaN 恒 false），inf 同样排除
    return v == v && v > -std::numeric_limits<float>::infinity() &&
           v < std::numeric_limits<float>::infinity();
}

// JET 色表查表：1x256 灰度斜坡经 applyColorMap 得到 256 个 BGR 值，逐像素只做一次
// 查表。逐像素调 applyColorMap 不可能（函数收整幅 Mat），而对整幅图 applyColorMap
// 再逐像素改写无效像素则要多两遍全图读写；查表法一遍循环同时完成归一化、钳制、
// 反色与无效置黑。
//
// 返回静态对象的引用：C++ 保证 inline 函数的静态局部只有一份，且首次调用时线程安全
// 初始化（Magic Statics）。调用方只读，不可修改（const 引用）。
inline const cv::Mat& jet_lut() {
    static const cv::Mat lut = []() {
        cv::Mat ramp(1, 256, CV_8UC1);
        for (int i = 0; i < 256; ++i) {
            ramp.at<uchar>(0, i) = static_cast<uchar>(i);
        }
        cv::Mat colored;
        cv::applyColorMap(ramp, colored, cv::COLORMAP_JET);
        return colored;
    }();
    return lut;
}

} // namespace detail

// ==============================================================================
// 公开接口
// ==============================================================================

// 仅计算归一化区间（供调用方复用于 OSD 显示、点云截断），不渲染。
//
// 流程：参数校验 -> 第一遍扫描求有效像素 min/max 与计数 -> 第二遍填直方图 ->
// 累计计数定位分位所在桶并取桶边界 -> 固定量程钳制（压空则回退）-> 检查 hi > lo。
//
// 取桶边界而非桶内插值：边界略向外扩（最多各扩一个桶宽），宁可多保留一点动态范围
// 也不把真实像素裁到端点色。
//
// 固定量程与百分位区间无交集时（例如场景 25~60 m、max_range_ 20 m），钳制会把区间
// 压空；此时回退到百分位原区间并仍然成功，而不是整帧拒绝。理由见钳制段的注释：
// "钳到固定量程端点"会让全场景超限的像素挤成同一端点色，深度结构同样看不出来，
// 只是把"整帧失败"换成了"整帧单色"。
//
// 返回：成功给出 [lo, hi]；失败返回 cv_error：
//   empty_input    深度图为空，或有效像素数为 0（整帧无效/全零）
//   invalid_param  类型不是 CV_32FC1、分位数非法、桶数越界、固定量程上下界倒置，
//                  或有效像素全为同一深度值（span 为 0，无可区分的深度结构）。
//                  注意固定量程钳制本身不再导致失败：钳制压空时回退到百分位区间
inline dswy::result<DepthRange, cv_error> depth_range_percentile(
    const cv::Mat& depth,
    const DepthColormapParams& params = {}) {
    using result_t = dswy::result<DepthRange, cv_error>;

    // ---- 参数校验：每条失败都带自己的描述，排错时不用猜是哪一项 ----
    if (depth.empty()) {
        return result_t::failure(cv_error::empty_input, "深度图为空");
    }
    if (depth.type() != CV_32FC1) {
        return result_t::failure(cv_error::invalid_param, "深度图类型须为 CV_32FC1");
    }
    const double low_pct = params.low_percentile_;
    const double high_pct = params.high_percentile_;
    if (!(low_pct >= 0.0 && low_pct <= 1.0) || !(high_pct >= 0.0 && high_pct <= 1.0) ||
        !(low_pct < high_pct)) {
        return result_t::failure(cv_error::invalid_param,
                                 "分位数须在 [0,1] 且下分位小于上分位");
    }
    if (params.histogram_bins_ < 16 || params.histogram_bins_ > 4096) {
        return result_t::failure(cv_error::invalid_param, "直方图桶数须在 [16,4096]");
    }
    if (params.min_range_ > 0.0f && params.max_range_ > 0.0f &&
        params.max_range_ < params.min_range_) {
        return result_t::failure(cv_error::invalid_param, "固定量程上界小于下界");
    }

    const bool requires_positive = params.valid_requires_positive_;
    const int rows = depth.rows;
    const int cols = depth.cols;

    // ---- 第一遍：有效像素的 min/max 与计数（直方图分桶必须先知道量程）----
    double value_min = 0.0;
    double value_max = 0.0;
    std::size_t valid_count = 0;
    bool first_valid = true;
    for (int y = 0; y < rows; ++y) {
        const float* row = depth.ptr<float>(y);
        for (int x = 0; x < cols; ++x) {
            const float v = row[x];
            if (!detail::depth_pixel_valid(v, requires_positive)) {
                continue;
            }
            if (first_valid) {
                value_min = v;
                value_max = v;
                first_valid = false;
            } else {
                if (v < value_min) value_min = v;
                if (v > value_max) value_max = v;
            }
            ++valid_count;
        }
    }
    if (valid_count == 0) {
        return result_t::failure(cv_error::empty_input, "深度图无有效像素");
    }

    double lo = value_min;
    double hi = value_max;
    const double span = value_max - value_min;

    // 量程非零才需要直方图；span 为 0（全帧同一深度）时 lo == hi，由末尾的 hi > lo
    // 检查统一拒绝——这种输入没有任何可区分的深度结构，渲染成单色没有意义。
    if (span > 0.0) {
        const int bins = params.histogram_bins_;
        std::vector<std::size_t> histogram(static_cast<std::size_t>(bins), 0);
        const double bin_scale = static_cast<double>(bins) / span;

        // ---- 第二遍：填直方图（O(n)，无除法：乘法按桶宽换算下标）----
        for (int y = 0; y < rows; ++y) {
            const float* row = depth.ptr<float>(y);
            for (int x = 0; x < cols; ++x) {
                const float v = row[x];
                if (!detail::depth_pixel_valid(v, requires_positive)) {
                    continue;
                }
                int bin = static_cast<int>((static_cast<double>(v) - value_min) * bin_scale);
                // 浮点误差可能让上界值算出 bins，钳到最后一桶
                if (bin < 0) {
                    bin = 0;
                } else if (bin >= bins) {
                    bin = bins - 1;
                }
                ++histogram[static_cast<std::size_t>(bin)];
            }
        }

        // ---- 累计计数定位分位所在桶 ----
        // 目标计数按有效像素总数折算；用 >= 比较，分位为 0 时落在第一个非空桶之前，
        // 下界取到 value_min，正好是"不裁下界"的语义。
        const std::size_t low_target = static_cast<std::size_t>(
            low_pct * static_cast<double>(valid_count));
        const std::size_t high_target = static_cast<std::size_t>(
            high_pct * static_cast<double>(valid_count));

        int low_bin = 0;
        int high_bin = bins - 1;
        bool low_found = false;
        bool high_found = false;
        std::size_t accumulated = 0;
        for (int b = 0; b < bins; ++b) {
            accumulated += histogram[static_cast<std::size_t>(b)];
            // 两个分位都要用 low_found/high_found 守住"首次命中"：累计计数一旦越过
            // 目标就永远保持越过，不加守卫会让 low_bin 一路被改写到 high_bin。
            if (!low_found && accumulated >= low_target) {
                low_bin = b;
                low_found = true;
            }
            if (!high_found && accumulated >= high_target) {
                high_bin = b;
                high_found = true;
                break;  // 上分位必然不早于下分位，命中即可停
            }
        }
        if (!high_found) {
            high_bin = bins - 1;
        }

        // 桶边界：下界取桶左沿、上界取桶右沿，略微向外扩（见函数头说明）
        const double bin_width = span / static_cast<double>(bins);
        lo = value_min + static_cast<double>(low_bin) * bin_width;
        hi = value_min + static_cast<double>(high_bin + 1) * bin_width;
        if (hi > value_max) {
            hi = value_max;
        }
    }

    // ---- 固定量程钳制：只收窄，不扩张 ----
    // 先记住百分位原区间：钳制不得把区间压空（全场景都在固定量程之外时会发生，
    // 例如场景 25~60 m、max_range_ 为 20 m）。压空时回退到该区间而不是整帧拒绝。
    //
    // 为什么不钳到 [0, max_range_] 这类"端点":那会让全场景超限时所有像素都被钳到
    // 远端颜色，整幅图变成单一颜色，仍然看不出深度结构，等于把问题换了个形式。
    // 回退到百分位区间能保留真实的深度层次，代价只是该场景下 max_range_ 不生效。
    const double percentile_lo = lo;
    const double percentile_hi = hi;
    if (params.min_range_ > 0.0f) {
        lo = std::max(lo, static_cast<double>(params.min_range_));
    }
    if (params.max_range_ > 0.0f) {
        hi = std::min(hi, static_cast<double>(params.max_range_));
    }
    if (!(hi > lo)) {
        lo = percentile_lo;
        hi = percentile_hi;
    }
    // 第二条检查兜住真正的退化输入：全帧同一深度（span 为 0）时 percentile_lo 与
    // percentile_hi 相等，回退也救不回来，这类输入没有可区分的深度结构，仍须拒绝。
    if (!(hi > lo)) {
        return result_t::failure(
            cv_error::invalid_param,
            "有效范围上界不大于下界（有效像素全为同一深度值，无可区分的深度结构）");
    }

    DepthRange out;
    out.lo_ = lo;
    out.hi_ = hi;
    return result_t::success(out);
}

// 深度图 -> 伪彩图（CV_8UC3 BGR），结果写入 output。
//
// 输入 CV_32FC1（米或视差，调用方自定，本函数不关心单位，只看数值方向）；无效像素
// （按 valid_requires_positive_ 判定）在输出里是纯黑 (0,0,0)，不是 JET(0) 的深蓝——
// 这样"没有深度"与"最近的深度"在图上能区分开，全无效的帧不会看起来像贴脸。
//
// 归一化：t = (v - lo) / (hi - lo)，钳到 [0,1]；invert 时取 1 - t（等价于把仿射系数
// 取反，而不是对图像做空间翻转）；再量化到 0..255 查 JET 表。
//
// 为什么用输出参数而不是返回 cv::Mat：逐帧调用时 output 走 cv::Mat::create，尺寸与
// 类型不变则复用已分配的缓冲区，不每帧重分配 1280x720x3 的 2.7 MB。返回值改为本次
// 渲染实际使用的区间，调用方的 OSD 直接用它，不必再扫一遍图（深度伪彩的显示范围与
// 文字读数天然同一口径）。
//
// 返回：成功给出实际使用的 [lo, hi]；失败时 output 保持原样不动（不会留下半成品），
// 错误码与描述沿用 depth_range_percentile。
inline dswy::result<DepthRange, cv_error> depth_to_colormap(
    const cv::Mat& depth,
    cv::Mat& output,
    const DepthColormapParams& params = {}) {
    using result_t = dswy::result<DepthRange, cv_error>;

    const auto range_result = depth_range_percentile(depth, params);
    if (!range_result.ok()) {
        return result_t::failure(range_result.error(), range_result.message());
    }
    const double lo = range_result.value().lo_;
    const double hi = range_result.value().hi_;

    const bool invert = params.invert_;
    const bool requires_positive = params.valid_requires_positive_;
    // 归一化用 float 而非 double：输入是 float，映射到 256 级查表后再量化，double
    // 多出的精度落在 1/256 的量化步长里完全体现不出来，而 float 的乘加吞吐是 double
    // 的两倍（x64 SSE2 起，float 向量化 4 路、double 2 路），热循环里差值可观。
    const float lo_f = static_cast<float>(lo);
    const float inv_span_f = static_cast<float>(1.0 / (hi - lo));
    const uchar* lut = detail::jet_lut().ptr<uchar>(0);  // 256 个 BGR 三元组

    // create 而非 release+create：尺寸与类型不变时零分配，直接覆盖旧内容
    output.create(depth.rows, depth.cols, CV_8UC3);
    for (int y = 0; y < depth.rows; ++y) {
        const float* row = depth.ptr<float>(y);
        uchar* dst = output.ptr<uchar>(y);
        for (int x = 0; x < depth.cols; ++x) {
            const float v = row[x];
            uchar* pixel = dst + static_cast<std::size_t>(x) * 3;
            if (!detail::depth_pixel_valid(v, requires_positive)) {
                // 无效像素置纯黑：与 JET 的深蓝端（B 约 128）在视觉上完全不同
                pixel[0] = 0;
                pixel[1] = 0;
                pixel[2] = 0;
                continue;
            }
            float t = (v - lo_f) * inv_span_f;
            if (t < 0.0f) {
                t = 0.0f;  // 超出下界（更近）钳到端点色
            } else if (t > 1.0f) {
                t = 1.0f;  // 超出上界（更远）钳到另一端点色
            }
            if (invert) {
                t = 1.0f - t;  // 近处暖色：把归一化值取反再查表
            }
            int index = static_cast<int>(t * 255.0f + 0.5f);
            if (index < 0) {
                index = 0;
            } else if (index > 255) {
                index = 255;
            }
            const uchar* entry = lut + static_cast<std::size_t>(index) * 3;
            pixel[0] = entry[0];  // B
            pixel[1] = entry[1];  // G
            pixel[2] = entry[2];  // R
        }
    }

    return result_t::success(range_result.value());
}

} // namespace CV
