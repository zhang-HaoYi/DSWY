#pragma once

/**
 * @file file.hpp
 * @brief 文件操作模块
 *
 * 提供文件读取、写入、编码转换等功能。
 * 支持 UTF-8、UTF-16 LE/BE、GBK、系统 ANSI 等多种编码。
 * 遵循 C++20 规范，内部统一使用 UTF-8 std::string 作为文本表示。
 */

// ==============================================================================
// 头文件声明区（DSWY_* 规范宏、DSWY_API 与依赖引入）
// ==============================================================================

#include <cstdint>
#include <filesystem>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "../config.hpp"
#include "dswy/result.hpp"

// ==============================================================================
// 变量别名向后兼容区（MYLIB_API / MYLIB_EXPORTS 等旧名由 config.hpp 回写；
// mylib::result 旧名由 dswy/result.hpp 别名区提供，模块正文仅用 dswy::result）
// ==============================================================================

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名与 dswy:: 规范类型）
// ==============================================================================

namespace file {

namespace sf = std::filesystem;

// =============================================================================
// 新 API：C++20 现代化编码枚举（蛇形命名）
// =============================================================================

/**
 * @brief 文本编码类型
 */
enum class encoding {
    utf8,        ///< UTF-8 编码
    utf16_le,    ///< UTF-16 Little Endian
    utf16_be,    ///< UTF-16 Big Endian
    gbk,         ///< 简体中文 GBK 编码
    system_ansi, ///< 当前系统 ANSI 编码（Windows 为 CP_ACP，POSIX 为 UTF-8）
    auto_detect, ///< 自动检测 BOM（UTF-8/UTF-16 LE/BE），无 BOM 默认 UTF-8
};

/**
 * @brief 文件 I/O 错误类型
 */
enum class io_error {
    success,          ///< 成功
    not_found,        ///< 文件不存在
    permission_denied,///< 权限不足
    is_directory,     ///< 目标是目录而非文件
    encoding_failed,  ///< 编码转换失败
    disk_full,        ///< 磁盘空间不足
    system_error,     ///< 其他系统错误
};

/**
 * @brief 写入选项
 */
struct write_options {
    encoding enc = encoding::utf8;  ///< 目标文件编码
    bool create_parents = false;    ///< 父目录不存在时是否自动创建
    bool atomic = true;             ///< 是否使用原子写入（先写 .tmp 再 rename）
};

/**
 * @brief io_error 的 ADL 错误描述
 */
inline std::string error_message(io_error error) {
    switch (error) {
        case io_error::success: return "成功";
        case io_error::not_found: return "文件不存在";
        case io_error::permission_denied: return "权限不足";
        case io_error::is_directory: return "目标是目录";
        case io_error::encoding_failed: return "编码转换失败";
        case io_error::disk_full: return "磁盘空间不足";
        case io_error::system_error: return "系统错误";
        default: return "未知错误";
    }
}

// =============================================================================
// 兼容旧 API：大写 Encoding 枚举与 file 类
// =============================================================================

/**
 * @brief 旧版文件编码类型（保留兼容）
 * @deprecated 新代码请使用 file::encoding
 */
enum class Encoding {
    GBK,           ///< 简体中文 GBK 编码
    UTF8,          ///< UTF-8 编码
    UTF16LE,       ///< UTF-16 LE 编码（自动检测并跳过 BOM）
};

/**
 * @brief 将旧版 Encoding 转换为新版 encoding
 */
inline encoding to_new_encoding(Encoding enc) noexcept {
    switch (enc) {
        case Encoding::GBK: return encoding::gbk;
        case Encoding::UTF16LE: return encoding::utf16_le;
        case Encoding::UTF8:
        default: return encoding::utf8;
    }
}

/**
 * @brief 文件类
 *
 * 仅承接“文件主体”：保存文件元数据与路径。
 * 读取逻辑委托给 read_text；content() 保留旧 API 返回 std::wstring。
 *
 * @deprecated 新代码建议直接使用 file::read_text / file::read_bytes 自由函数
 */
class DSWY_API file {
public:
    /**
     * @brief 默认构造函数
     */
    file();

    /**
     * @brief 构造函数：打开并读取文件
     * @param path 文件路径
     * @param enc 文件编码（默认 UTF-8）
     */
    file(sf::path path, Encoding enc = Encoding::UTF8);

    /**
     * @brief 析构函数
     */
    ~file();

    /**
     * @brief 移动构造函数
     */
    file(file&& other) noexcept;

    /**
     * @brief 移动赋值运算符
     */
    file& operator=(file&& other) noexcept;

    // 禁止拷贝
    file(const file&) = delete;
    file& operator=(const file&) = delete;

    /**
     * @brief 获取文件内容（兼容旧 API）
     * @return 文件内容（宽字符串）
     */
    std::wstring content() const;

    /**
     * @brief 获取文件大小
     * @return 文件大小（字节数）
     */
    uintmax_t size() const;

    /**
     * @brief 获取文件编码（兼容旧 API）
     * @return 文件编码类型
     */
    Encoding encoding() const;

    /**
     * @brief 获取文件路径
     * @return 文件路径
     */
    sf::path path() const;

    /**
     * @brief 获取文件名称
     * @return 文件名（含扩展名）
     */
    std::string name() const;

    /**
     * @brief 获取文件扩展名
     * @return 文件扩展名（含点号）
     */
    std::string suffix() const;

    /**
     * @brief 判断文件是否存在
     * @return 是否存在
     */
    bool exists() const;

private:
    sf::path path_;                 ///< 文件路径
    uintmax_t size_ = 0;            ///< 文件大小
    Encoding enc_ = Encoding::UTF8; ///< 文件编码
    std::wstring cached_content_;   ///< 缓存的宽字符串内容（兼容 content()）
};

// =============================================================================
// 核心读写自由函数
// =============================================================================

/**
 * @brief 读取文本文件
 * @param p 文件路径
 * @param enc 文件编码（默认 UTF-8；auto_detect 会按 BOM 自动识别）
 * @return 成功返回 UTF-8 字符串，失败返回 io_error
 */
DSWY_API dswy::result<std::string, io_error> read_text(
    const sf::path& p, encoding enc = encoding::utf8);

/**
 * @brief 读取二进制文件
 * @param p 文件路径
 * @return 成功返回字节数组，失败返回 io_error
 */
DSWY_API dswy::result<std::vector<uint8_t>, io_error> read_bytes(
    const sf::path& p);

/**
 * @brief 写入文本文件
 * @param p 文件路径
 * @param content 内容（UTF-8）
 * @param opts 写入选项
 * @return 成功或 io_error
 */
DSWY_API dswy::result<void, io_error> write_text(
    const sf::path& p, std::string_view content, const write_options& opts = {});

/**
 * @brief 写入二进制文件
 * @param p 文件路径
 * @param data 二进制数据
 * @param opts 写入选项（仅 create_parents / atomic 生效，enc 被忽略）
 * @return 成功或 io_error
 */
DSWY_API dswy::result<void, io_error> write_bytes(
    const sf::path& p, std::span<const uint8_t> data, const write_options& opts = {});

// =============================================================================
// 编码转换接口
// =============================================================================

/**
 * @brief 编码转换
 *
 * 在多种文本编码之间转换。内部统一使用 UTF-8 作为中间表示。
 *
 * @param input 输入数据
 * @param from 源编码
 * @param to 目标编码
 * @return 成功返回转换后的字节串，失败返回 io_error
 */
DSWY_API dswy::result<std::string, io_error> convert_encoding(
    std::string_view input, encoding from, encoding to);

/**
 * @brief 检测字节流的 BOM 并返回对应编码
 * @param data 输入字节
 * @return 检测到的编码；无 BOM 返回 encoding::utf8
 */
inline encoding detect_bom(std::span<const uint8_t> data) noexcept {
    if (data.size() >= 3 &&
        data[0] == 0xEF && data[1] == 0xBB && data[2] == 0xBF) {
        return encoding::utf8;
    }
    if (data.size() >= 2 && data[0] == 0xFF && data[1] == 0xFE) {
        return encoding::utf16_le;
    }
    if (data.size() >= 2 && data[0] == 0xFE && data[1] == 0xFF) {
        return encoding::utf16_be;
    }
    return encoding::utf8;
}

/**
 * @brief 获取 UTF-8 BOM 字节序列
 */
inline std::span<const uint8_t> utf8_bom() noexcept {
    static constexpr uint8_t bom[] = {0xEF, 0xBB, 0xBF};
    return std::span<const uint8_t>(bom, 3);
}

/**
 * @brief 获取 UTF-16 LE BOM 字节序列
 */
inline std::span<const uint8_t> utf16_le_bom() noexcept {
    static constexpr uint8_t bom[] = {0xFF, 0xFE};
    return std::span<const uint8_t>(bom, 2);
}

/**
 * @brief 获取 UTF-16 BE BOM 字节序列
 */
inline std::span<const uint8_t> utf16_be_bom() noexcept {
    static constexpr uint8_t bom[] = {0xFE, 0xFF};
    return std::span<const uint8_t>(bom, 2);
}

} // namespace file
