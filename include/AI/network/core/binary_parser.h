// binary_parser.h - 二进制文件解析工具
// 提供通用的二进制文件读取、对齐和填充处理
//
// 功能：
// - 二进制文件读取
// - 字节序处理
// - 对齐和填充
// - 错误处理

#pragma once

#include "error.h"
#include <fstream>
#include <string>
#include <vector>
#include <cstdint>
#include <cstring>

namespace AI {
namespace network {
namespace core {

// ========== 二进制读取器 ==========

// 二进制文件读取器
class binary_reader {
public:
    binary_reader() = default;

    // 打开文件
    result<void> open(const std::string& path) {
        close();
        m_file.open(path, std::ios::binary);
        if (!m_file.is_open()) {
            m_error = "无法打开文件: " + path;
            return result<void>::failure(
                network_error::file_not_found, m_error);
        }
        m_path = path;
        return result<void>::success();
    }

    // 关闭文件
    void close() {
        if (m_file.is_open()) {
            m_file.close();
        }
        m_path.clear();
        m_error.clear();
    }

    // ========== 读取操作 ==========

    // 读取精确字节数
    result<void> read_exact(void* buf, size_t size) {
        if (!m_file.read(static_cast<char*>(buf), size)) {
            m_error = "读取失败: 期望 " + std::to_string(size) + " 字节";
            return result<void>::failure(
                network_error::serialization_error, m_error);
        }
        return result<void>::success();
    }

    // 从指定偏移读取
    result<void> read_at(int64_t offset, void* buf, size_t size) {
        auto orig = m_file.tellg();
        m_file.seekg(offset, std::ios::beg);
        if (!m_file) {
            m_error = "定位失败: 偏移 " + std::to_string(offset);
            return result<void>::failure(
                network_error::serialization_error, m_error);
        }

        auto res = read_exact(buf, size);
        m_file.seekg(orig);
        return res;
    }

    // 读取整数类型
    template<typename T>
    result<void> read(T& value) {
        return read_exact(&value, sizeof(T));
    }

    // 读取数组
    template<typename T>
    result<void> read_array(std::vector<T>& arr, size_t count) {
        arr.resize(count);
        return read_exact(arr.data(), count * sizeof(T));
    }

    // 读取字符串（长度前缀）
    result<void> read_string(std::string& str, size_t length_prefix_size = sizeof(uint64_t)) {
        uint64_t len = 0;

        if (length_prefix_size == sizeof(uint32_t)) {
            uint32_t len32;
            if (auto r = read(len32); !r.ok()) return r;
            len = len32;
        } else if (length_prefix_size == sizeof(uint64_t)) {
            if (auto r = read(len); !r.ok()) return r;
        } else {
            m_error = "不支持的长度前缀大小";
            return result<void>::failure(
                network_error::invalid_argument, m_error);
        }

        str.resize(len);
        if (len > 0) {
            if (auto r = read_exact(&str[0], len); !r.ok()) return r;
        }

        return result<void>::success();
    }

    // ========== 定位操作 ==========

    // 获取当前位置
    int64_t tell() const {
        return m_file.tellg();
    }

    // 定位到偏移
    result<void> seek(int64_t offset) {
        m_file.seekg(offset, std::ios::beg);
        if (!m_file) {
            m_error = "定位失败: 偏移 " + std::to_string(offset);
            return result<void>::failure(
                network_error::serialization_error, m_error);
        }
        return result<void>::success();
    }

    // 跳过字节
    result<void> skip(size_t size) {
        m_file.seekg(size, std::ios::cur);
        if (!m_file) {
            m_error = "跳过失败: " + std::to_string(size) + " 字节";
            return result<void>::failure(
                network_error::serialization_error, m_error);
        }
        return result<void>::success();
    }

    // 对齐到指定边界
    result<void> align(size_t alignment) {
        int64_t pos = tell();
        size_t remainder = pos % alignment;
        if (remainder == 0) return result<void>::success();

        size_t padding = alignment - remainder;
        return skip(padding);
    }

    // ========== 状态查询 ==========

    bool is_open() const { return m_file.is_open(); }
    bool eof() const { return m_file.eof(); }
    bool good() const { return m_file.good(); }
    const std::string& error() const { return m_error; }
    const std::string& path() const { return m_path; }

    // 获取文件大小
    size_t size() const {
        if (!m_file.is_open()) return 0;

        auto orig = m_file.tellg();
        m_file.seekg(0, std::ios::end);
        size_t sz = m_file.tellg();
        m_file.seekg(orig);
        return sz;
    }

private:
    std::ifstream m_file;
    std::string m_path;
    std::string m_error;
};

// ========== 二进制写入器 ==========

// 二进制文件写入器
class binary_writer {
public:
    binary_writer() = default;

    // 打开文件
    result<void> open(const std::string& path) {
        close();
        m_file.open(path, std::ios::binary | std::ios::trunc);
        if (!m_file.is_open()) {
            m_error = "无法打开文件: " + path;
            return result<void>::failure(
                network_error::file_write_error, m_error);
        }
        m_path = path;
        return result<void>::success();
    }

    // 关闭文件
    void close() {
        if (m_file.is_open()) {
            m_file.close();
        }
        m_path.clear();
        m_error.clear();
    }

    // ========== 写入操作 ==========

    // 写入精确字节数
    result<void> write_exact(const void* buf, size_t size) {
        if (!m_file.write(static_cast<const char*>(buf), size)) {
            m_error = "写入失败: " + std::to_string(size) + " 字节";
            return result<void>::failure(
                network_error::file_write_error, m_error);
        }
        return result<void>::success();
    }

    // 写入整数类型
    template<typename T>
    result<void> write(const T& value) {
        return write_exact(&value, sizeof(T));
    }

    // 写入数组
    template<typename T>
    result<void> write_array(const std::vector<T>& arr) {
        return write_exact(arr.data(), arr.size() * sizeof(T));
    }

    // 写入字符串（长度前缀）
    result<void> write_string(const std::string& str, size_t length_prefix_size = sizeof(uint64_t)) {
        uint64_t len = str.size();

        if (length_prefix_size == sizeof(uint32_t)) {
            uint32_t len32 = static_cast<uint32_t>(len);
            if (auto r = write(len32); !r.ok()) return r;
        } else if (length_prefix_size == sizeof(uint64_t)) {
            if (auto r = write(len); !r.ok()) return r;
        } else {
            m_error = "不支持的长度前缀大小";
            return result<void>::failure(
                network_error::invalid_argument, m_error);
        }

        if (len > 0) {
            if (auto r = write_exact(str.data(), len); !r.ok()) return r;
        }

        return result<void>::success();
    }

    // ========== 定位操作 ==========

    // 获取当前位置
    int64_t tell() const {
        return m_file.tellp();
    }

    // 定位到偏移
    result<void> seek(int64_t offset) {
        m_file.seekp(offset, std::ios::beg);
        if (!m_file) {
            m_error = "定位失败: 偏移 " + std::to_string(offset);
            return result<void>::failure(
                network_error::file_write_error, m_error);
        }
        return result<void>::success();
    }

    // 填充字节
    result<void> pad(size_t size, uint8_t value = 0) {
        for (size_t i = 0; i < size; ++i) {
            if (auto r = write(value); !r.ok()) return r;
        }
        return result<void>::success();
    }

    // 对齐到指定边界
    result<void> align(size_t alignment, uint8_t pad_value = 0) {
        int64_t pos = tell();
        size_t remainder = pos % alignment;
        if (remainder == 0) return result<void>::success();

        size_t padding = alignment - remainder;
        return pad(padding, pad_value);
    }

    // ========== 状态查询 ==========

    bool is_open() const { return m_file.is_open(); }
    bool good() const { return m_file.good(); }
    const std::string& error() const { return m_error; }
    const std::string& path() const { return m_path; }

private:
    std::ofstream m_file;
    std::string m_path;
    std::string m_error;
};

// ========== 对齐计算工具 ==========

// 计算对齐后的偏移
inline size_t aligned_offset(size_t offset, size_t alignment) {
    size_t remainder = offset % alignment;
    return remainder == 0 ? offset : offset + (alignment - remainder);
}

// 计算填充字节数
inline size_t padding_size(size_t offset, size_t alignment) {
    size_t remainder = offset % alignment;
    return remainder == 0 ? 0 : (alignment - remainder);
}

// 检查是否对齐
inline bool is_aligned(size_t offset, size_t alignment) {
    return offset % alignment == 0;
}

} // namespace core
} // namespace network
} // namespace AI
