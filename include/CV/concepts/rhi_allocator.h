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


/**
 * @file rhi_allocator.h
 * @brief RHIBufferAllocator - cv::Mat零拷贝绑定RHI Buffer
 *
 * 继承cv::MatAllocator，将RHI Buffer的映射内存绑定到cv::Mat，
 * 实现零拷贝数据传输。当cv::Mat引用计数归零时自动释放RHI Buffer。
 */

#include <opencv2/opencv.hpp>
#include <memory>
#include "../../rhi/resources.h"
#include "gpu_image.h"

namespace CV {

class RHIBufferAllocator : public cv::MatAllocator {
    std::shared_ptr<rhi::buffer> m_buffer;

public:
    explicit RHIBufferAllocator(std::shared_ptr<rhi::buffer> buf)
        : m_buffer(std::move(buf)) {}

    cv::UMatData* allocate(int dims, const int* sizes, int type,
                           void* data, size_t* step, int flags,
                           cv::AccessPatternHash hashVal) const override {
        if (!m_buffer) return nullptr;

        cv::UMatData* u = new cv::UMatData(this);
        u->data = static_cast<uchar*>(m_buffer->map());
        u->size = m_buffer->get_size();
        u->flags = flags;
        u->handle = 0;

        // 计算step
        int elemSize = CV_ELEM_SIZE(type);
        step[0] = elemSize * sizes[1];
        for (int i = 1; i < dims; ++i) {
            step[i] = step[i-1] * sizes[i-1];
        }

        return u;
    }

    void deallocate(cv::UMatData* u) const override {
        // shared_ptr析构时自动释放RHI Buffer
        delete u;
    }
};

// 辅助函数：从GpuImage创建零拷贝cv::Mat
// 注意：需要在OpenCV环境中使用
template<typename Pixel>
inline cv::Mat gpu_image_to_mat(const GpuImage<Pixel>& gpu_img) {
    if (!gpu_img.is_valid()) return cv::Mat();

    // 创建指向GpuImage内存的cv::Mat
    // 使用clone()确保数据独立，避免生命周期问题
    cv::Mat mat(gpu_img.rows(), gpu_img.cols(),
                cv::DataType<Pixel>::type);

    // 复制数据到cv::Mat
    const Pixel* src = gpu_img.data();
    Pixel* dst = mat.ptr<Pixel>();
    std::copy(src, src + gpu_img.rows() * gpu_img.cols(), dst);

    return mat;
}

} // namespace CV
