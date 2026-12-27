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
#include <opencv2/features2d.hpp>   // cv::ORB
#include <opencv2/imgproc.hpp>      // cv::CLAHE
#include <vector>
#include "CV/error.h"
#include "dswy/result.hpp"

namespace CV::algo {

// ORB 配置：参数最大化穿透 OpenCV ORB 能力，默认值面向低纹理 + 均匀遍布场景
struct OrbConfig {
    int n_features = 500;        // 最大特征点数
    float scale_factor = 1.2f;   // 金字塔缩放系数
    int n_levels = 8;            // 金字塔层数
    int edge_threshold = 31;     // 边缘忽略宽度
    int first_level = 0;         // 起始金字塔层
    int wta_k = 2;               // 描述子 WTA 采样点数（2 或 3）
    int patch_size = 31;         // 描述子采样窗口
    int fast_threshold = 10;     // FAST 阈值（默认降低以适配低纹理）
    float nms_threshold = 4.0f;  // 网格内 NMS 距离阈值（像素），<=0 禁用
    cv::ORB::ScoreType score_type = cv::ORB::HARRIS_SCORE;  // 打分方式：HARRIS_SCORE / FAST_SCORE

    // 均匀网格筛选：按格配额取点，避免特征扎堆
    bool uniform_grid = true;    // 启用网格均匀筛选（推荐保持开启）
    int uniform_grid_cell = 32;  // 网格尺寸（像素）

    // CLAHE 预处理（配置了才启用，低纹理检出增益明显）
    float clahe_clip = 0.0f;     // >0 启用 CLAHE（如 2.0f），0 关闭
    int clahe_tile = 8;          // CLAHE 分块数（clahe_tile x clahe_tile）

    // LSD 线特征（配置了才启用，仅输出线段，不含描述子）
    bool enable_lsd = false;
};

struct OrbResult {
    std::vector<cv::KeyPoint> key_points;
    cv::Mat descriptors;
    int detected_count = 0;
    std::vector<cv::Vec4f> line_segments;  // LSD 启用时输出 (x1,y1,x2,y2)
};

// ORB 检测器：内部复用 ORB 实例与 Mat 缓冲，适合逐帧调用
class DSWY_API OrbDetector {
public:
    explicit OrbDetector(const OrbConfig& cfg = {});

    // 提取 ORB 特征 + 描述子；mask 为空即全图有效
    dswy::result<OrbResult, cv_error> detect_and_compute(
        const cv::Mat& image,
        const cv::Mat& mask = cv::Mat());

    // 仅检测关键点（不计算描述子）；mask 为空即全图有效
    dswy::result<std::vector<cv::KeyPoint>, cv_error> detect(
        const cv::Mat& image,
        const cv::Mat& mask = cv::Mat());

private:
    // 公共预处理：灰度转换（复用缓冲）+ 可选 CLAHE，返回结果为成员 gray_buf_
    cv_error prepare_gray(const cv::Mat& image);

    // 均匀网格筛选：网格分桶，桶内按 response 排序 + 贪心 NMS，跨桶互不抑制
    std::vector<int> grid_select(const std::vector<cv::KeyPoint>& kps) const;

    OrbConfig cfg_;
    cv::Ptr<cv::ORB> orb_;
    cv::Ptr<cv::CLAHE> clahe_;   // clahe_clip > 0 时创建
    cv::Mat gray_buf_;           // 复用的灰度缓冲
    int last_logged_count_ = -1; // 日志去重：仅检出数量变化时打印
};

// ── 便捷自由函数：内部转发 OrbDetector（每次调用独立实例） ──

// 提取 ORB 特征 + 描述子
DSWY_API dswy::result<OrbResult, cv_error> orb_detect_and_compute(
    const cv::Mat& image,
    const OrbConfig& cfg = {},
    const cv::Mat& mask = cv::Mat());

// 仅检测关键点（不计算描述子）
DSWY_API dswy::result<std::vector<cv::KeyPoint>, cv_error> orb_detect(
    const cv::Mat& image,
    const OrbConfig& cfg = {},
    const cv::Mat& mask = cv::Mat());

// 匹配两组描述子（BFMatcher，Hamming 距离，交叉检查）
DSWY_API dswy::result<std::vector<cv::DMatch>, cv_error> orb_match(
    const cv::Mat& desc1,
    const cv::Mat& desc2);

// 良好匹配筛选（KNN + Lowe's ratio test）
DSWY_API dswy::result<std::vector<cv::DMatch>, cv_error> orb_match_good(
    const cv::Mat& desc1,
    const cv::Mat& desc2,
    float ratio_thresh = 0.75f);

// 近似最近邻匹配（FLANN + LSH 索引，要求 CV_8U 描述子，大规模特征时优于 BF）
DSWY_API dswy::result<std::vector<cv::DMatch>, cv_error> orb_match_flann(
    const cv::Mat& desc1,
    const cv::Mat& desc2,
    float ratio_thresh = 0.75f);

} // namespace CV::algo
