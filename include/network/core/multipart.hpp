/**
 * @file multipart.hpp
 * @brief Multipart/form-data 编码器
 *
 * 构建 multipart/form-data 请求体，用于文件上传场景
 */

// ==============================================================================
// 头文件声明区（DSWY_* 规范名与依赖）
// ==============================================================================
#pragma once

#include <string>
#include <vector>
#include <cstdint>
#include <fstream>
#include <functional>
#include "../../config.hpp"
// ==============================================================================
// 变量别名向后兼容区（DSWY_API / MYLIB_* 旧名统一由 network_compat.hpp 回写）
// ==============================================================================
#include "../network_compat.hpp"

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================


namespace network::http {

/**
 * @brief Multipart 字段
 */
struct DSWY_API multipart_field {
    std::string name;               ///< 字段名
    std::string value;              ///< 字段值（文本字段）
    std::string filename;           ///< 文件名（文件字段，为空则为文本字段）
    std::string content_type;       ///< 内容类型
    std::vector<uint8_t> data;      ///< 文件数据（内存模式）
    std::string file_path;          ///< 文件路径（流式模式）

    /**
     * @brief 创建文本字段
     */
    static multipart_field text(const std::string& name, const std::string& value);

    /**
     * @brief 创建文件字段（从内存数据）
     */
    static multipart_field file(const std::string& name, const std::string& filename,
                               const uint8_t* data, size_t length,
                               const std::string& content_type = "application/octet-stream");

    /**
     * @brief 创建文件字段（从文件路径）
     */
    static multipart_field file(const std::string& name, const std::string& filename,
                               const std::string& file_path,
                               const std::string& content_type = "application/octet-stream");
};

/**
 * @brief Multipart 编码器
 */
class DSWY_API multipart_encoder {
public:
    /**
     * @brief 设置边界字符串
     */
    void set_boundary(const std::string& boundary);

    /**
     * @brief 获取当前边界字符串
     */
    const std::string& get_boundary() const;

    /**
     * @brief 添加字段
     */
    void add_field(multipart_field field);

    /**
     * @brief 构建完整的 multipart 请求体（内存模式）
     * @return 请求体二进制数据
     */
    std::vector<uint8_t> encode() const;

    /**
     * @brief 获取 Content-Type 头部值
     * @return 包含边界参数的 Content-Type
     */
    std::string content_type() const;

    /**
     * @brief 计算编码后的总大小
     * @return 字节数
     */
    size_t encoded_size() const;

    /**
     * @brief 流式写入到文件
     * @param out 输出流
     * @return 写入的字节数
     */
    size_t encode_to(std::ostream& out) const;

    /**
     * @brief 进度回调类型（已写入字节数, 总字节数）
     */
    using progress_callback = std::function<void(size_t written, size_t total)>;

    /**
     * @brief 流式写入并报告进度
     * @param out 输出流
     * @param progress 进度回调
     * @return 写入的字节数
     */
    size_t encode_to(std::ostream& out, progress_callback progress) const;

private:
    /**
     * @brief 生成随机边界字符串
     */
    static std::string generate_boundary();

    /**
     * @brief 写入单个字段的头部到流
     */
    static void write_field_header(std::ostream& out, const multipart_field& field, const std::string& boundary);

    mutable std::string boundary_;
    std::vector<multipart_field> fields_;
};

}