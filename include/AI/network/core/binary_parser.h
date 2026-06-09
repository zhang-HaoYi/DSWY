// binary_parser.h - 二进制文件解析工具
// 提供通用的二进制文件读取、对齐和填充处理
//
// 功能：
// - 二进制文件读取
// - 字节序处理
// - 对齐和填充
// - 错误处理

#pragma once

#include <fstream>
#include <string>
#include <vector>
#include <cstdint>
#include <cstring>
#include <stdexcept>

namespace AI {
namespace network {
namespace core {

// ========== 二进制读取器 ==========

// 二进制文件读取器
class binary_reader {
public:
    binary_reader() = default;

    // 打开文件
    bool open(const std::string& path) {
        close();
        m_file.open(path, std::ios::binary);
        if (!m_file.is_open()) {
            m_error = "无法打开文件: " + path;
            return false;
        }
        m_path = path;
        return true;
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
    bool read_exact(void* buf, size_t size) {
        if (!m_file.read(static_cast<char*>(buf), size)) {
            m_error = "读取失败: 期望 " + std::to_string(size) + " 字节";
            return false;
        }
        return true;
    }

    // 从指定偏移读取
    bool read_at(int64_t offset, void* buf, size_t size) {
        auto orig = m_file.tellg();
        m_file.seekg(offset, std::ios::beg);
        if (!m_file) {
            m_error = "定位失败: 偏移 " + std::to_string(offset);
            return false;
        }

        bool ok = read_exact(buf, size);
        m_file.seekg(orig);
        return ok;
    }

    // 读取整数类型
    template<typename T>
    bool read(T& value) {
        return read_exact(&value, sizeof(T));
    }

    // 读取数组
    template<typename T>
    bool read_array(std::vector<T>& arr, size_t count) {
        arr.resize(count);
        return read_exact(arr.data(), count * sizeof(T));
    }

    // 读取字符串（长度前缀）
    bool read_string(std::string& str, size_t length_prefix_size = sizeof(uint64_t)) {
        uint64_t len = 0;

        if (length_prefix_size == sizeof(uint32_t)) {
            uint32_t len32;
            if (!read(len32)) return false;
            len = len32;
        } else if (length_prefix_size == sizeof(uint64_t)) {
            if (!read(len)) return false;
        } else {
            m_error = "不支持的长度前缀大小";
            return false;
        }

        str.resize(len);
        if (len > 0 && !read_exact(&str[0], len)) {
            return false;
        }

        return true;
    }

    // ========== 定位操作 ==========

    // 获取当前位置
    int64_t tell() const {
        return m_file.tellg();
    }

    // 定位到偏移
    bool seek(int64_t offset) {
        m_file.seekg(offset, std::ios::beg);
        if (!m_file) {
            m_error = "定位失败: 偏移 " + std::to_string(offset);
            return false;
        }
        return true;
    }

    // 跳过字节
    bool skip(size_t size) {
        m_file.seekg(size, std::ios::cur);
        if (!m_file) {
            m_error = "跳过失败: " + std::to_string(size) + " 字节";
            return false;
        }
        return true;
    }

    // 对齐到指定边界
    bool align(size_t alignment) {
        int64_t pos = tell();
        size_t remainder = pos % alignment;
        if (remainder == 0) return true;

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
    bool open(const std::string& path) {
        close();
        m_file.open(path, std::ios::binary | std::ios::trunc);
        if (!m_file.is_open()) {
            m_error = "无法打开文件: " + path;
            return false;
        }
        m_path = path;
        return true;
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
    bool write_exact(const void* buf, size_t size) {
        if (!m_file.write(static_cast<const char*>(buf), size)) {
            m_error = "写入失败: " + std::to_string(size) + " 字节";
            return false;
        }
        return true;
    }

    // 写入整数类型
    template<typename T>
    bool write(const T& value) {
        return write_exact(&value, sizeof(T));
    }

    // 写入数组
    template<typename T>
    bool write_array(const std::vector<T>& arr) {
        return write_exact(arr.data(), arr.size() * sizeof(T));
    }

    // 写入字符串（长度前缀）
    bool write_string(const std::string& str, size_t length_prefix_size = sizeof(uint64_t)) {
        uint64_t len = str.size();

        if (length_prefix_size == sizeof(uint32_t)) {
            uint32_t len32 = static_cast<uint32_t>(len);
            if (!write(len32)) return false;
        } else if (length_prefix_size == sizeof(uint64_t)) {
            if (!write(len)) return false;
        } else {
            m_error = "不支持的长度前缀大小";
            return false;
        }

        if (len > 0 && !write_exact(str.data(), len)) {
            return false;
        }

        return true;
    }

    // ========== 定位操作 ==========

    // 获取当前位置
    int64_t tell() const {
        return m_file.tellp();
    }

    // 定位到偏移
    bool seek(int64_t offset) {
        m_file.seekp(offset, std::ios::beg);
        if (!m_file) {
            m_error = "定位失败: 偏移 " + std::to_string(offset);
            return false;
        }
        return true;
    }

    // 填充字节
    bool pad(size_t size, uint8_t value = 0) {
        for (size_t i = 0; i < size; ++i) {
            if (!write(value)) return false;
        }
        return true;
    }

    // 对齐到指定边界
    bool align(size_t alignment, uint8_t pad_value = 0) {
        int64_t pos = tell();
        size_t remainder = pos % alignment;
        if (remainder == 0) return true;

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
