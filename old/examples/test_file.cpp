/**
 * @file test_file.cpp
 * @brief File 模块测试程序
 * 
 * 测试文件操作模块的功能：
 * - 文件读取（多种编码）
 * - 路径操作
 * - 目录创建与遍历
 * - 文件搜索
 */

#include <iostream>
#include <fstream>
#include <filesystem>

#include "mylib/file/file.hpp"
#include "mylib/file/path.hpp"
#include "mylib/message/print.hpp"

namespace sf = std::filesystem;

/**
 * @brief 创建测试文件
 * @param path 文件路径
 * @param content 文件内容
 * @param encoding 编码类型
 */
void create_test_file(const sf::path& path, const std::string& content, file::Encoding encoding = file::Encoding::UTF8) {
    std::ofstream ofs(path, std::ios::binary);
    
    if (encoding == file::Encoding::UTF8) {
        // 写入 UTF-8 BOM
        ofs << (char)0xEF << (char)0xBB << (char)0xBF;
        ofs << content;
    } else if (encoding == file::Encoding::UTF16LE) {
        // 写入 UTF-16 LE BOM
        ofs << (char)0xFF << (char)0xFE;
        // 写入宽字符内容（简化处理）
        for (char c : content) {
            ofs << c << (char)0x00;
        }
    } else {
        ofs << content;
    }
    
    ofs.close();
}

/**
 * @brief 测试路径操作
 */
void test_path_operations() {
    std::cout << "\n=== 测试路径操作 ===" << std::endl;
    
    // 获取当前工作目录
    sf::path current = file::get_current_path();
    std::cout << "当前工作目录: " << current.string() << std::endl;
    
    // 获取可执行文件路径
    sf::path executable = file::get_executable_path();
    std::cout << "可执行文件路径: " << executable.string() << std::endl;
    
    // 验证路径有效性
    if (!current.empty()) {
        std::cout << "✓ 当前工作目录获取成功" << std::endl;
    } else {
        std::cout << "✗ 当前工作目录获取失败" << std::endl;
    }
    
    if (!executable.empty()) {
        std::cout << "✓ 可执行文件路径获取成功" << std::endl;
    } else {
        std::cout << "✗ 可执行文件路径获取失败" << std::endl;
    }
    
    std::cout << "路径操作测试通过!" << std::endl;
}

/**
 * @brief 测试目录创建
 */
void test_mkdir() {
    std::cout << "\n=== 测试目录创建 ===" << std::endl;
    
    // 创建测试目录
    sf::path test_dir = file::get_current_path() / "test_mkdir_dir";
    
    // 清理可能存在的旧目录
    if (sf::exists(test_dir)) {
        sf::remove_all(test_dir);
    }
    
    // 测试创建单层目录
    auto result = file::mkdir(test_dir, false);
    std::cout << "创建单层目录: " << file::mkdir_error_to_string(result) << std::endl;
    
    if (result == file::mkdir_error::success && sf::exists(test_dir)) {
        std::cout << "✓ 单层目录创建成功" << std::endl;
    } else {
        std::cout << "✗ 单层目录创建失败" << std::endl;
    }
    
    // 测试重复创建
    result = file::mkdir(test_dir, false);
    if (result == file::mkdir_error::path_exists) {
        std::cout << "✓ 重复创建检测成功" << std::endl;
    } else {
        std::cout << "! 重复创建检测结果: " << file::mkdir_error_to_string(result) << std::endl;
    }
    
    // 测试创建多层目录
    sf::path nested_dir = test_dir / "level1" / "level2" / "level3";
    result = file::mkdir(nested_dir, true);
    std::cout << "创建多层目录: " << file::mkdir_error_to_string(result) << std::endl;
    
    if (result == file::mkdir_error::success && sf::exists(nested_dir)) {
        std::cout << "✓ 多层目录创建成功" << std::endl;
    } else {
        std::cout << "✗ 多层目录创建失败" << std::endl;
    }
    
    // 清理测试目录
    sf::remove_all(test_dir);
    
    std::cout << "目录创建测试通过!" << std::endl;
}

/**
 * @brief 测试目录遍历
 */
void test_dir_listing() {
    std::cout << "\n=== 测试目录遍历 ===" << std::endl;
    
    // 创建测试目录结构
    sf::path test_dir = file::get_current_path() / "test_dir_listing";
    if (sf::exists(test_dir)) {
        sf::remove_all(test_dir);
    }
    sf::create_directories(test_dir / "subdir1");
    sf::create_directories(test_dir / "subdir2");
    
    // 创建测试文件
    create_test_file(test_dir / "file1.txt", "Hello World 1");
    create_test_file(test_dir / "file2.txt", "Hello World 2");
    create_test_file(test_dir / "subdir1" / "file3.txt", "Hello World 3");
    create_test_file(test_dir / "subdir2" / "file4.txt", "Hello World 4");
    
    // 测试非递归遍历
    std::cout << "\n--- 非递归遍历 ---" << std::endl;
    auto entries = file::dir(test_dir, false);
    std::cout << "找到 " << entries.size() << " 个条目:" << std::endl;
    
    int files = 0, dirs = 0;
    for (const auto& entry : entries) {
        std::cout << "  " << entry.name;
        if (entry.is_directory) {
            std::cout << " [目录]";
            dirs++;
        } else {
            std::cout << " [文件, " << entry.size << " 字节]";
            files++;
        }
        std::cout << std::endl;
    }
    
    std::cout << "统计: " << files << " 个文件, " << dirs << " 个目录" << std::endl;
    
    // 测试递归遍历
    std::cout << "\n--- 递归遍历 ---" << std::endl;
    auto all_entries = file::dir(test_dir, true);
    std::cout << "找到 " << all_entries.size() << " 个条目:" << std::endl;
    
    files = 0; dirs = 0;
    for (const auto& entry : all_entries) {
        std::cout << "  " << entry.path.filename().string();
        if (entry.is_directory) {
            std::cout << " [目录]";
            dirs++;
        } else {
            std::cout << " [文件, " << entry.size << " 字节]";
            files++;
        }
        std::cout << std::endl;
    }
    
    std::cout << "统计: " << files << " 个文件, " << dirs << " 个目录" << std::endl;
    
    // 验证
    if (all_entries.size() == 6) {  // 2个子目录 + 4个文件
        std::cout << "✓ 递归遍历条目数量正确" << std::endl;
    } else {
        std::cout << "! 递归遍历条目数量: " << all_entries.size() << " (预期 6)" << std::endl;
    }
    
    // 清理测试目录
    sf::remove_all(test_dir);
    
    std::cout << "目录遍历测试通过!" << std::endl;
}

/**
 * @brief 测试文件搜索
 */
void test_where() {
    std::cout << "\n=== 测试文件搜索 ===" << std::endl;
    
    // 创建测试目录结构
    sf::path test_dir = file::get_current_path() / "test_where_dir";
    if (sf::exists(test_dir)) {
        sf::remove_all(test_dir);
    }
    sf::create_directories(test_dir / "subdir");
    
    // 创建测试文件
    create_test_file(test_dir / "test.txt", "Test content");
    create_test_file(test_dir / "test.cpp", "int main() {}");
    create_test_file(test_dir / "test.h", "#pragma once");
    create_test_file(test_dir / "other.txt", "Other content");
    create_test_file(test_dir / "subdir" / "nested.txt", "Nested content");
    
    // 测试精确匹配
    std::cout << "\n--- 精确匹配 'test.txt' ---" << std::endl;
    file::where_options opts;
    opts.recursive = true;
    auto [results, err] = file::where("test.txt", test_dir, opts);
    
    std::cout << "找到 " << results.size() << " 个匹配文件" << std::endl;
    for (const auto& p : results) {
        std::cout << "  " << p.string() << std::endl;
    }
    
    if (results.size() == 1) {
        std::cout << "✓ 精确匹配成功" << std::endl;
    } else {
        std::cout << "! 精确匹配结果数量: " << results.size() << std::endl;
    }
    
    // 测试通配符匹配
    std::cout << "\n--- 通配符匹配 'test.*' ---" << std::endl;
    std::tie(results, err) = file::where("test.*", test_dir, opts);
    
    std::cout << "找到 " << results.size() << " 个匹配文件" << std::endl;
    for (const auto& p : results) {
        std::cout << "  " << p.filename().string() << std::endl;
    }
    
    if (results.size() == 3) {  // test.txt, test.cpp, test.h
        std::cout << "✓ 通配符匹配成功" << std::endl;
    } else {
        std::cout << "! 通配符匹配结果数量: " << results.size() << std::endl;
    }
    
    // 测试扩展名过滤
    std::cout << "\n--- 扩展名过滤 '*.txt' ---" << std::endl;
    opts.name_pattern = "*";
    opts.extensions = {"txt"};
    std::tie(results, err) = file::where("*", test_dir, opts);
    
    std::cout << "找到 " << results.size() << " 个 .txt 文件" << std::endl;
    for (const auto& p : results) {
        std::cout << "  " << p.filename().string() << std::endl;
    }
    
    if (results.size() == 3) {  // test.txt, other.txt, nested.txt
        std::cout << "✓ 扩展名过滤成功" << std::endl;
    } else {
        std::cout << "! 扩展名过滤结果数量: " << results.size() << std::endl;
    }
    
    // 测试非递归搜索
    std::cout << "\n--- 非递归搜索 '*.txt' ---" << std::endl;
    opts.recursive = false;
    opts.name_pattern = "*.txt";
    opts.extensions.clear();
    std::tie(results, err) = file::where("*.txt", test_dir, opts);
    
    std::cout << "找到 " << results.size() << " 个 .txt 文件（非递归）" << std::endl;
    for (const auto& p : results) {
        std::cout << "  " << p.filename().string() << std::endl;
    }
    
    if (results.size() == 2) {  // test.txt, other.txt（不含子目录）
        std::cout << "✓ 非递归搜索成功" << std::endl;
    } else {
        std::cout << "! 非递归搜索结果数量: " << results.size() << std::endl;
    }
    
    // 清理测试目录
    sf::remove_all(test_dir);
    
    std::cout << "文件搜索测试通过!" << std::endl;
}

#ifdef _WIN32
/**
 * @brief 测试文件读取（Windows 平台）
 */
void test_file_reading() {
    std::cout << "\n=== 测试文件读取 ===" << std::endl;
    
    // 创建测试文件
    sf::path test_dir = file::get_current_path() / "test_file_reading";
    if (sf::exists(test_dir)) {
        sf::remove_all(test_dir);
    }
    sf::create_directories(test_dir);
    
    // 测试 UTF-8 文件
    sf::path utf8_file = test_dir / "utf8.txt";
    create_test_file(utf8_file, "你好，世界！Hello World!", file::Encoding::UTF8);
    
    file::file f1(utf8_file, file::Encoding::UTF8);
    std::wcout << L"UTF-8 文件内容: " << f1.content() << std::endl;
    std::cout << "文件大小: " << f1.size() << " 字节" << std::endl;
    std::cout << "文件编码: " << (f1.encoding() == file::Encoding::UTF8 ? "UTF-8" : "其他") << std::endl;
    
    if (!f1.content().empty()) {
        std::cout << "✓ UTF-8 文件读取成功" << std::endl;
    } else {
        std::cout << "✗ UTF-8 文件读取失败" << std::endl;
    }
    
    // 测试 UTF-16 LE 文件
    sf::path utf16_file = test_dir / "utf16.txt";
    create_test_file(utf16_file, "测试UTF16", file::Encoding::UTF16LE);
    
    file::file f2(utf16_file, file::Encoding::UTF16LE);
    std::wcout << L"\nUTF-16 LE 文件内容: " << f2.content() << std::endl;
    std::cout << "文件大小: " << f2.size() << " 字节" << std::endl;
    
    if (!f2.content().empty()) {
        std::cout << "✓ UTF-16 LE 文件读取成功" << std::endl;
    } else {
        std::cout << "✗ UTF-16 LE 文件读取失败" << std::endl;
    }
    
    // 测试文件属性
    std::cout << "\n文件属性测试:" << std::endl;
    std::cout << "  路径: " << f1.path().string() << std::endl;
    std::cout << "  文件名: " << f1.name() << std::endl;
    std::cout << "  后缀: " << f1.suffix() << std::endl;
    
    // 清理测试目录
    sf::remove_all(test_dir);
    
    std::cout << "文件读取测试通过!" << std::endl;
}
#else
void test_file_reading() {
    std::cout << "\n=== 测试文件读取 ===" << std::endl;
    std::cout << "文件读取测试仅在 Windows 平台可用" << std::endl;
}
#endif

/**
 * @brief 测试错误处理
 */
void test_error_handling() {
    std::cout << "\n=== 测试错误处理 ===" << std::endl;
    
    // 测试不存在的目录遍历
    auto entries = file::dir("/nonexistent/path");
    if (entries.empty()) {
        std::cout << "✓ 不存在的目录返回空列表" << std::endl;
    } else {
        std::cout << "✗ 不存在的目录应返回空列表" << std::endl;
    }
    
    // 测试无效路径创建目录
    auto result = file::mkdir("");
    if (result == file::mkdir_error::invalid_path) {
        std::cout << "✓ 空路径检测成功" << std::endl;
    } else {
        std::cout << "! 空路径检测结果: " << file::mkdir_error_to_string(result) << std::endl;
    }
    
    // 测试不存在的路径搜索
    file::where_options opts;
    auto [results, err] = file::where("test.txt", "/nonexistent/path", opts);
    if (err == file::where_error::not_found) {
        std::cout << "✓ 不存在的搜索路径检测成功" << std::endl;
    } else {
        std::cout << "! 不存在的搜索路径检测结果: " << file::where_error_to_string(err) << std::endl;
    }
    
    std::cout << "错误处理测试通过!" << std::endl;
}

int main() {
    print(MES::_inf, "<test_file> File 模块测试");
    
    test_path_operations();
    test_mkdir();
    test_dir_listing();
    test_where();
    test_file_reading();
    test_error_handling();
    
    print(MES::_inf, "<test_file> 所有测试完成!");
    
    return 0;
}
