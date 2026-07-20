// tensor.h - 神经网络张量基础结构
// 提供通用的张量表示、维度管理和数据访问接口
//
// 功能：
// - 张量信息结构（维度、类型、存储）
// - 张量视图和切片
// - 张量操作（reshape、transpose 等）
// - 内存管理（CPU/GPU）

#pragma once

#include "quantization.h"
#include "error.h"
#include "gemm.h"  // 集成高性能GEMM算法
#include <vector>
#include <string>
#include <cstdint>
#include <memory>
#include <functional>
#include <algorithm>
#include <cassert>
#include <random>

namespace AI {
namespace network {
namespace core {

// ========== 张量维度信息 ==========

// 张量维度描述
struct tensor_shape {
    std::vector<size_t> dims;  // 各维度大小

    // 构造函数
    tensor_shape() = default;
    tensor_shape(std::initializer_list<size_t> init) : dims(init) {}
    tensor_shape(const std::vector<size_t>& d) : dims(d) {}

    // 维度数
    size_t ndim() const { return dims.size(); }

    // 元素总数
    size_t nelements() const {
        if (dims.empty()) return 0;
        size_t n = 1;
        for (auto d : dims) n *= d;
        return n;
    }

    // 字节大小（按元素类型）
    size_t nbytes(size_t element_size = sizeof(float)) const {
        return nelements() * element_size;
    }

    // 访问维度
    size_t operator[](size_t i) const {
        return i < dims.size() ? dims[i] : 0;
    }

    // 字符串表示
    std::string to_string() const {
        std::string s = "(";
        for (size_t i = 0; i < dims.size(); ++i) {
            if (i > 0) s += ", ";
            s += std::to_string(dims[i]);
        }
        s += ")";
        return s;
    }

    // 比较
    bool operator==(const tensor_shape& other) const {
        return dims == other.dims;
    }
    bool operator!=(const tensor_shape& other) const {
        return dims != other.dims;
    }
};

// ========== 张量信息结构 ==========

// 张量存储位置
enum class tensor_location {
    CPU,    // CPU 内存
    GPU,    // GPU 显存
    SHARED  // 共享内存（CPU/GPU 都可访问）
};

// 张量信息
struct tensor_info {
    std::string name;                    // 张量名称
    tensor_shape shape;                  // 形状
    quantization_type dtype = quantization_type::F32;  // 数据类型
    tensor_location location = tensor_location::CPU;   // 存储位置
    size_t offset = 0;                   // 数据偏移量（在文件或缓冲区中）

    // 计算元素总数
    size_t nelements() const { return shape.nelements(); }

    // 计算数据大小（字节）
    size_t data_size() const {
        return quantized_data_size(dtype, nelements());
    }

    // 字符串表示
    std::string to_string() const {
        return name + " " + shape.to_string() + " " +
               quantization_type_name(dtype);
    }
};

// ========== 张量数据容器 ==========

// 张量数据（CPU 内存）
class tensor_data {
public:
    tensor_data() = default;

    // 从大小构造
    explicit tensor_data(const tensor_shape& shape,
                        quantization_type dtype = quantization_type::F32)
        : m_shape(shape), m_dtype(dtype) {
        resize(shape, dtype);
    }

    // 从数据构造
    tensor_data(const tensor_shape& shape,
                const std::vector<float>& data)
        : m_shape(shape), m_dtype(quantization_type::F32), m_data(data) {
        if (data.size() != shape.nelements()) {
            // 构造函数无法返回 result，保留异常以提示致命错误
            throw std::runtime_error("数据大小与形状不匹配");
        }
    }

    // 调整大小
    void resize(const tensor_shape& shape,
                quantization_type dtype = quantization_type::F32) {
        m_shape = shape;
        m_dtype = dtype;
        m_data.resize(shape.nelements());
    }

    // 清空
    void clear() {
        m_data.clear();
        m_shape = tensor_shape();
    }

    // ========== 数据访问 ==========

    // 获取原始数据
    float* data() { return m_data.data(); }
    const float* data() const { return m_data.data(); }

    // 获取元素
    float& at(size_t i) { return m_data.at(i); }
    float at(size_t i) const { return m_data.at(i); }

    // 多维索引访问
    float& at(const std::vector<size_t>& indices) {
        return m_data.at(compute_linear_index(indices));
    }
    float at(const std::vector<size_t>& indices) const {
        return m_data.at(compute_linear_index(indices));
    }

    // 获取形状
    const tensor_shape& shape() const { return m_shape; }
    size_t ndim() const { return m_shape.ndim(); }
    size_t nelements() const { return m_shape.nelements(); }

    // 获取数据类型
    quantization_type dtype() const { return m_dtype; }

    // 获取大小
    size_t size() const { return m_data.size(); }
    size_t nbytes() const { return m_data.size() * sizeof(float); }

    // ========== 张量操作 ==========

    // 填充
    void fill(float value) {
        std::fill(m_data.begin(), m_data.end(), value);
    }

    // 零填充
    void zeros() { fill(0.0f); }

    // 随机填充
    template<typename RNG>
    void random(RNG& rng, float min_val = -1.0f, float max_val = 1.0f) {
        std::uniform_real_distribution<float> dist(min_val, max_val);
        for (auto& v : m_data) {
            v = dist(rng);
        }
    }

    // Reshape（不改变数据）
    result<tensor_data> reshape(const tensor_shape& new_shape) const {
        if (new_shape.nelements() != m_shape.nelements()) {
            return result<tensor_data>::failure(
                network_error::dimension_mismatch,
                "Reshape 大小不匹配");
        }
        tensor_data out;
        out.m_shape = new_shape;
        out.m_dtype = m_dtype;
        out.m_data = m_data;
        return result<tensor_data>::success(std::move(out));
    }

    // 切片（沿第 0 维）
    result<tensor_data> slice(size_t start, size_t end) const {
        if (m_shape.ndim() == 0) {
            return result<tensor_data>::failure(
                network_error::invalid_dimension,
                "无法对 0 维张量切片");
        }
        if (start >= end || end > m_shape[0]) {
            return result<tensor_data>::failure(
                network_error::out_of_range,
                "切片范围无效");
        }

        size_t slice_size = m_shape.nelements() / m_shape[0];
        size_t slice_count = end - start;

        tensor_shape new_shape = m_shape;
        new_shape.dims[0] = slice_count;

        tensor_data out;
        out.resize(new_shape, m_dtype);

        assert(out.m_data.size() == slice_count * slice_size &&
               "tensor slice: 输出大小不匹配");

        size_t src_offset = start * slice_size;
        std::copy(m_data.begin() + src_offset,
                 m_data.begin() + src_offset + slice_count * slice_size,
                 out.m_data.begin());

        return result<tensor_data>::success(std::move(out));
    }

    // 转置（仅支持 2D）
    result<tensor_data> transpose() const {
        if (m_shape.ndim() != 2) {
            return result<tensor_data>::failure(
                network_error::invalid_dimension,
                "转置仅支持 2D 张量");
        }

        size_t rows = m_shape[0];
        size_t cols = m_shape[1];

        tensor_shape new_shape({cols, rows});
        tensor_data out;
        out.resize(new_shape, m_dtype);

        for (size_t i = 0; i < rows; ++i) {
            for (size_t j = 0; j < cols; ++j) {
                out.at({j, i}) = this->at({i, j});
            }
        }

        return result<tensor_data>::success(std::move(out));
    }

    // ========== 数学运算 ==========

    // 逐元素加法
    result<tensor_data> operator+(const tensor_data& other) const {
        if (m_shape != other.m_shape) {
            return result<tensor_data>::failure(
                network_error::dimension_mismatch,
                "形状不匹配");
        }

        tensor_data out;
        out.resize(m_shape, m_dtype);
        for (size_t i = 0; i < m_data.size(); ++i) {
            out.m_data[i] = m_data[i] + other.m_data[i];
        }
        return result<tensor_data>::success(std::move(out));
    }

    // 逐元素减法
    result<tensor_data> operator-(const tensor_data& other) const {
        if (m_shape != other.m_shape) {
            return result<tensor_data>::failure(
                network_error::dimension_mismatch,
                "形状不匹配");
        }

        tensor_data out;
        out.resize(m_shape, m_dtype);
        for (size_t i = 0; i < m_data.size(); ++i) {
            out.m_data[i] = m_data[i] - other.m_data[i];
        }
        return result<tensor_data>::success(std::move(out));
    }

    // 标量乘法
    tensor_data operator*(float scalar) const {
        tensor_data result;
        result.resize(m_shape, m_dtype);
        for (size_t i = 0; i < m_data.size(); ++i) {
            result.m_data[i] = m_data[i] * scalar;
        }
        return result;
    }

    // 点积（1D 张量）
    result<float> dot(const tensor_data& other) const {
        if (m_shape.ndim() != 1 || other.m_shape.ndim() != 1) {
            return result<float>::failure(
                network_error::invalid_dimension,
                "点积仅支持 1D 张量");
        }
        if (m_shape != other.m_shape) {
            return result<float>::failure(
                network_error::dimension_mismatch,
                "形状不匹配");
        }

        float sum = 0.0f;
        for (size_t i = 0; i < m_data.size(); ++i) {
            sum += m_data[i] * other.m_data[i];
        }
        return result<float>::success(sum);
    }

    // 矩阵乘法（2D 张量）- 使用高性能GEMM算法
    result<tensor_data> matmul(const tensor_data& other) const {
        if (m_shape.ndim() != 2 || other.m_shape.ndim() != 2) {
            return result<tensor_data>::failure(
                network_error::invalid_dimension,
                "矩阵乘法仅支持 2D 张量");
        }
        if (m_shape[1] != other.m_shape[0]) {
            return result<tensor_data>::failure(
                network_error::dimension_mismatch,
                "矩阵维度不匹配");
        }

        size_t M = m_shape[0];
        size_t K = m_shape[1];
        size_t N = other.m_shape[1];

        tensor_shape result_shape({M, N});
        tensor_data out;
        out.resize(result_shape, m_dtype);

        // 使用高性能GEMM算法
        auto gemm_result = core::gemm(
            static_cast<int>(M), static_cast<int>(N), static_cast<int>(K),
            m_data.data(), static_cast<int>(K),
            other.m_data.data(), static_cast<int>(N),
            out.m_data.data(), static_cast<int>(N),
            1.0f, 0.0f
        );

        if (!gemm_result.success) {
            return result<tensor_data>::failure(
                network_error::invalid_operation,
                "GEMM运算失败: " + gemm_result.error_msg);
        }

        return result<tensor_data>::success(std::move(out));
    }

private:
    // 计算线性索引
    size_t compute_linear_index(const std::vector<size_t>& indices) const {
        if (indices.size() != m_shape.ndim()) {
            throw std::runtime_error("索引维度不匹配");
        }

        size_t idx = 0;
        size_t stride = 1;
        for (size_t i = m_shape.ndim(); i > 0; --i) {
            if (indices[i-1] >= m_shape[i-1]) {
                throw std::runtime_error("索引越界");
            }
            idx += indices[i-1] * stride;
            stride *= m_shape[i-1];
        }
        return idx;
    }

    tensor_shape m_shape;
    quantization_type m_dtype = quantization_type::F32;
    std::vector<float> m_data;
};

// ========== 张量工厂函数 ==========

// 创建零张量
inline tensor_data zeros(const tensor_shape& shape) {
    tensor_data t(shape);
    t.zeros();
    return t;
}

// 创建全 1 张量
inline tensor_data ones(const tensor_shape& shape) {
    tensor_data t(shape);
    t.fill(1.0f);
    return t;
}

// 创建单位矩阵（2D）
inline tensor_data eye(size_t n) {
    tensor_data t(tensor_shape({n, n}));
    t.zeros();
    for (size_t i = 0; i < n; ++i) {
        t.at({i, i}) = 1.0f;
    }
    return t;
}

} // namespace core
} // namespace network
} // namespace AI
