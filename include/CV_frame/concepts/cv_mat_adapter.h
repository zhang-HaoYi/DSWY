#pragma once

/**
 * @file cv_mat_adapter.h
 * @brief cv::Mat适配器，满足ReadableImage/ContiguousImage concept
 *
 * 提供轻量级适配器包装cv::Mat，使其满足concept接口要求，
 * 同时保留cv::Mat直接满足concept的能力以保持向后兼容。
 */

#include <opencv2/opencv.hpp>
#include "image_concepts.h"

namespace CV {

// cv::Mat适配器 - 统一函数调用语义
struct CvMatAdapter {
    const cv::Mat& m;

    explicit CvMatAdapter(const cv::Mat& mat) : m(mat) {}

    int rows() const { return m.rows; }
    int cols() const { return m.cols; }
    int channels() const { return m.channels(); }

    template<typename P>
    P at(int r, int c) const { return m.at<P>(r, c); }

    const uchar* data() const { return m.data; }
    size_t pitch() const { return m.step[0]; }
    bool is_continuous() const { return m.isContinuous(); }
};

// cv::Mat直接满足concept（保留向后兼容）
static_assert(ReadableImage<cv::Mat, cv::Vec3b>);
static_assert(ReadableImage<cv::Mat, cv::Vec3f>);
static_assert(ReadableImage<cv::Mat, cv::Vec3i>);
static_assert(ContiguousImage<cv::Mat, cv::Vec3b>);
static_assert(ContiguousImage<cv::Mat, cv::Vec3f>);
static_assert(ContiguousImage<cv::Mat, cv::Vec3i>);

// CvMatAdapter满足concept
static_assert(ReadableImage<CvMatAdapter, cv::Vec3b>);

} // namespace CV
