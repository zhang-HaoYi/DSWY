#pragma once

/**
 * @file file.hpp
 * @brief 文件操作模块
 * 
 * 提供文件读取、编码转换等功能
 * 支持 GBK、UTF-8、UTF-16 LE 等多种编码
 */

#include <iostream>
#include <filesystem>
#include <string>
#include <vector>
#include <cstdio>
#include <memory>

#include "../config.hpp"
#include "../message/print.hpp"

#ifdef _WIN32
#include <windows.h>
#elif __APPLE__
#include <mach-o/dyld.h>
#include <climits>
#else
#include <unistd.h>
#include <climits>
#endif

namespace file {

namespace sf = std::filesystem;

/**
 * @brief 文件编码类型
 */
enum class Encoding {
    GBK,           ///< 简体中文 GBK 编码
    UTF8,          ///< UTF-8 编码
    UTF16LE,       ///< UTF-16 LE 编码（自动检测并跳过 BOM）
};

/**
 * @brief 文件类
 * 
 * 提供文件读取和编码转换功能
 * 
 * @example
 * ```cpp
 * file::file f("test.txt", file::UTF8);
 * std::wcout << f.content() << std::endl;
 * ```
 */
class MYLIB_API file {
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
     * @brief 获取文件内容
     * @return 文件内容（宽字符串）
     */
    std::wstring content() const;

    /**
     * @brief 获取文件大小
     * @return 文件大小（字节数）
     */
    size_t size() const;

    /**
     * @brief 获取文件编码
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

private:
    class Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace file
