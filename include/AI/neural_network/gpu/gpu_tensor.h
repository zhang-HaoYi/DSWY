// gpu_tensor.h - 神经网络分支 GPU 张量（显存缓冲 + 主机镜像）
//
// 职责：
// - 承载算子 GPU 数据：shared_ptr<rhi::buffer>（可多算子共享，forward/backward 复用）
// - 携带布局标记 LayoutKind，供大小一致 dispatch 选择与布局一致的 buffer 排布与线程映射（见方案 1.1）
// - host_data 为可选 CPU 镜像：仅上传/读回时填充，GPU 常驻缓存时可为空以节约内存
//
// 设计约束：
// - 自建类型，不依赖旧框架 AI/network 类型（避免新分支被旧分支污染）
// - 上传/读回不内嵌：由 compute_context 统一执行（持有 device，见其 upload/download）
// - 全程 RAII，无裸 new 持有

#pragma once

#include <vector>
#include <cstddef>
#include <cstdint>
#include <memory>
#include "AI/neural_network/core/layout.h"

namespace rhi { class buffer; }

namespace AI::neural_network::gpu {

// GPU 张量：显存缓冲 + 元素计数 + 布局标记 + 可选主机镜像
class GpuTensor {
public:
    GpuTensor() = default;

    // 显式设置 GPU 缓冲（共享所有权；可传入 buffer_pool/manual 分配的缓冲）
    void set_buffer(std::shared_ptr<rhi::buffer> buf, size_t element_count,
                    LayoutKind layout = LayoutKind::image) {
        buffer_ = std::move(buf);
        element_count_ = element_count;
        layout_ = layout;
    }

    // 从主机数据接管（拷贝任意 float 容器，含 aligned_vector；见方案 1.1）
    template <typename Alloc>
    void set_host(const std::vector<float, Alloc>& data,
                  LayoutKind layout = LayoutKind::image) {
        host_data_.assign(data.begin(), data.end());
        element_count_ = host_data_.size();
        layout_ = layout;
    }

    // 形状信息（可选，供 BN 等需要 B/C/H/W 的算子使用）
    void set_shape(const std::vector<size_t>& shape) { shape_ = shape; }
    const std::vector<size_t>& shape() const { return shape_; }
    bool has_shape() const { return !shape_.empty(); }

    // 判断当前是否持有 GPU 缓冲
    bool has_gpu_buffer() const { return static_cast<bool>(buffer_); }
    bool has_host() const { return !host_data_.empty(); }

    // 访问
    std::shared_ptr<rhi::buffer>& buffer() { return buffer_; }
    const std::shared_ptr<rhi::buffer>& buffer() const { return buffer_; }
    rhi::buffer* buffer_ptr() const { return buffer_.get(); }

    const std::vector<float>& host_data() const { return host_data_; }
    std::vector<float>& host_data() { return host_data_; }

    size_t element_count() const { return element_count_; }
    size_t size_bytes() const { return element_count_ * sizeof(float); }

    LayoutKind layout() const { return layout_; }
    void set_layout(LayoutKind l) { layout_ = l; }

    // 共享同一 GPU 缓冲（不拷贝 host_data），用于多算子复用前层输出
    // 注意需一并复制 shape_，保证 GPU→GPU 链中后算子仍可据 shape 解析 B/C/H/W
    GpuTensor share_buffer() const {
        GpuTensor r;
        r.buffer_ = buffer_;
        r.element_count_ = element_count_;
        r.layout_ = layout_;
        r.shape_ = shape_;
        return r;
    }

    // 归还到调用方给回的池（release 语义由调用方处理）；此处仅清空缓冲
    void reset() { buffer_.reset(); }

private:
    std::shared_ptr<rhi::buffer> buffer_;  // GPU 显存缓冲
    std::vector<float> host_data_;         // 可选 CPU 镜像
    size_t element_count_ = 0;             // 元素计数
    LayoutKind layout_ = LayoutKind::image; // 布局标记（见 core/layout.h）
    std::vector<size_t> shape_;            // 可选形状信息（供 BN 等算子使用）
};

} // namespace AI::neural_network::gpu