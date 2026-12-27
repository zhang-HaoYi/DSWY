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
 * @file gpu_image.h
 * @brief GpuImage容器，持有RHI Buffer的shared_ptr实现零拷贝
 *
 * 提供模板化的GPU图像容器，支持ContiguousImage concept，
 * 可与RHI Buffer绑定实现零拷贝数据传输。
 */

#include <memory>
#include <vector>
#include "../../rhi/resources.h"
#include "image_concepts.h"

namespace CV {

template<typename Pixel>
class GpuImage {
    std::shared_ptr<rhi::buffer> m_buffer;
    int m_rows = 0;
    int m_cols = 0;
    int m_channels = 0;
    Pixel* m_mapped_ptr = nullptr;

public:
    using value_type = Pixel;

    GpuImage() = default;

    GpuImage(std::shared_ptr<rhi::buffer> buf, int rows, int cols, int channels)
        : m_buffer(std::move(buf)), m_rows(rows), m_cols(cols), m_channels(channels)
    {
        if (m_buffer) {
            m_mapped_ptr = static_cast<Pixel*>(m_buffer->map());
        }
    }

    ~GpuImage() {
        if (m_buffer && m_mapped_ptr) {
            m_buffer->unmap();
            m_mapped_ptr = nullptr;
        }
    }

    // 禁用拷贝，支持移动
    GpuImage(const GpuImage&) = delete;
    GpuImage& operator=(const GpuImage&) = delete;

    GpuImage(GpuImage&& other) noexcept
        : m_buffer(std::move(other.m_buffer)),
          m_rows(other.m_rows), m_cols(other.m_cols),
          m_channels(other.m_channels), m_mapped_ptr(other.m_mapped_ptr)
    {
        other.m_mapped_ptr = nullptr;
        other.m_rows = 0;
        other.m_cols = 0;
        other.m_channels = 0;
    }

    GpuImage& operator=(GpuImage&& other) noexcept {
        if (this != &other) {
            if (m_buffer && m_mapped_ptr) {
                m_buffer->unmap();
            }
            m_buffer = std::move(other.m_buffer);
            m_rows = other.m_rows;
            m_cols = other.m_cols;
            m_channels = other.m_channels;
            m_mapped_ptr = other.m_mapped_ptr;
            other.m_mapped_ptr = nullptr;
            other.m_rows = 0;
            other.m_cols = 0;
            other.m_channels = 0;
        }
        return *this;
    }

    int rows() const { return m_rows; }
    int cols() const { return m_cols; }
    int channels() const { return m_channels; }

    template<typename P>
    P at(int r, int c) const {
        if (!m_mapped_ptr) return P{};
        return m_mapped_ptr[r * m_cols + c];
    }

    const Pixel* data() const { return m_mapped_ptr; }
    Pixel* data() { return m_mapped_ptr; }

    size_t pitch() const {
        return m_cols * sizeof(Pixel);
    }

    bool is_continuous() const { return true; }

    bool is_valid() const { return m_buffer != nullptr && m_mapped_ptr != nullptr; }

    std::shared_ptr<rhi::buffer> get_buffer() const { return m_buffer; }

    // 转换为std::vector（CPU端副本）
    std::vector<Pixel> to_vector() const {
        if (!m_mapped_ptr) return {};
        return std::vector<Pixel>(m_mapped_ptr, m_mapped_ptr + m_rows * m_cols);
    }
};

} // namespace CV

// 注意：GpuImage的concept验证在包含OpenCV的上下文中进行
// static_assert(ContiguousImage<CV::GpuImage<cv::Vec3b>, cv::Vec3b>);
