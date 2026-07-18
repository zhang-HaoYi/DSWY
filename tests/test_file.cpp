/**
 * @file test_file.cpp
 * @brief File 模块测试程序（debug::test 框架重构版）
 *
 * 覆盖新旧 API：
 * - 路径工具（path.hpp）
 * - 目录创建与遍历（path.hpp）
 * - 文件搜索（path.hpp）
 * - 兼容 file 类（file.hpp）
 * - 新读写自由函数 read_text / read_bytes / write_text / write_bytes
 * - 编码转换 convert_encoding
 * - BOM 自动检测
 * - 错误与边界条件
 */

#include <debug/test.hpp>

#include "file/file.hpp"
#include "file/path.hpp"
#include "message/print.hpp"

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>

namespace sf = std::filesystem;

// ============================================================
// 测试夹具辅助
// ============================================================

/**
 * @brief 获取用于测试的临时目录
 */
static sf::path test_temp_dir() {
    return sf::temp_directory_path() / "mylib_file_test";
}

/**
 * @brief 清理并创建测试目录
 */
static sf::path make_test_dir(const std::string& name) {
    sf::path dir = test_temp_dir() / name;
    if (sf::exists(dir)) {
        sf::remove_all(dir);
    }
    sf::create_directories(dir);
    return dir;
}

/**
 * @brief 使用旧 API 创建测试文件（便于兼容旧测试代码）
 */
static void create_test_file_raw(const sf::path& path, const std::string& content) {
    sf::create_directories(path.parent_path());
    std::ofstream ofs(path, std::ios::binary);
    ofs << content;
}

/**
 * @brief 创建带 BOM 的 UTF-8 测试文件
 */
static void create_utf8_bom_file(const sf::path& path, const std::string& content) {
    sf::create_directories(path.parent_path());
    std::ofstream ofs(path, std::ios::binary);
    ofs << char(0xEF) << char(0xBB) << char(0xBF) << content;
}

/**
 * @brief 创建 UTF-16 LE 测试文件
 */
static void create_utf16le_file(const sf::path& path, const std::string& utf8_content) {
    sf::create_directories(path.parent_path());
    auto conv = file::convert_encoding(utf8_content, file::encoding::utf8, file::encoding::utf16_le);
    DEBUG_ASSERT_TRUE(conv.ok());
    const auto& bytes = conv.value();

    std::ofstream ofs(path, std::ios::binary);
    // 写入 BOM
    ofs << char(0xFF) << char(0xFE);
    ofs.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
}

// ============================================================
// 路径工具测试
// ============================================================

DEBUG_TEST(file_path, current_and_executable) {
    auto cwd = file::get_current_path();
    DEBUG_EXPECT_FALSE(cwd.empty());

    auto exe = file::get_executable_path();
    DEBUG_EXPECT_FALSE(exe.empty());
}

// ============================================================
// 目录操作测试
// ============================================================

DEBUG_TEST(file_dir, mkdir_and_duplicate) {
    sf::path dir = make_test_dir("mkdir_test");
    sf::path sub = dir / "single";

    auto r1 = file::mkdir(sub, false);
    DEBUG_EXPECT_TRUE(r1.ok());
    DEBUG_EXPECT_TRUE(sf::exists(sub));

    auto r2 = file::mkdir(sub, false);
    DEBUG_EXPECT_TRUE(r2.error() == file::mkdir_error::path_exists);
}

DEBUG_TEST(file_dir, mkdir_nested_parents) {
    sf::path dir = make_test_dir("mkdir_nested");
    sf::path nested = dir / "a" / "b" / "c";

    auto r = file::mkdir(nested, true);
    DEBUG_EXPECT_TRUE(r.ok());
    DEBUG_EXPECT_TRUE(sf::exists(nested));
}

DEBUG_TEST(file_dir, dir_listing) {
    sf::path dir = make_test_dir("dir_listing");
    sf::create_directories(dir / "sub");
    create_test_file_raw(dir / "f1.txt", "one");
    create_test_file_raw(dir / "f2.txt", "two");
    create_test_file_raw(dir / "sub" / "f3.txt", "three");

    auto entries = file::dir(dir, false);
    DEBUG_EXPECT_EQ(entries.size(), 3u); // sub, f1.txt, f2.txt

    auto recursive = file::dir(dir, true);
    DEBUG_EXPECT_EQ(recursive.size(), 4u);

    bool has_sub = std::any_of(recursive.begin(), recursive.end(),
        [](const file::dir_entry& e) { return e.is_directory && e.name == "sub"; });
    DEBUG_EXPECT_TRUE(has_sub);
}

DEBUG_TEST(file_dir, dir_nonexistent_returns_empty) {
    sf::path dir = test_temp_dir() / "does_not_exist";
    auto entries = file::dir(dir, false);
    DEBUG_EXPECT_TRUE(entries.empty());
}

// ============================================================
// 文件搜索测试
// ============================================================

DEBUG_TEST(file_where, exact_and_wildcard) {
    sf::path dir = make_test_dir("where_test");
    create_test_file_raw(dir / "test.txt", "txt");
    create_test_file_raw(dir / "test.cpp", "cpp");
    create_test_file_raw(dir / "test.h", "h");
    create_test_file_raw(dir / "other.txt", "other");
    sf::create_directories(dir / "sub");
    create_test_file_raw(dir / "sub" / "nested.txt", "nested");

    // 第一个参数用于精确文件名匹配
    file::where_options opts;
    opts.recursive = true;
    auto exact = file::where("test.txt", dir, opts);
    DEBUG_EXPECT_TRUE(exact.ok());
    DEBUG_EXPECT_EQ(exact.value().size(), 1u);

    // 通配符匹配应写入 options.name_pattern，第一个参数置空
    file::where_options wildcard_opts;
    wildcard_opts.name_pattern = "test.*";
    wildcard_opts.recursive = true;
    auto wildcard = file::where("", dir, wildcard_opts);
    DEBUG_EXPECT_TRUE(wildcard.ok());
    DEBUG_EXPECT_EQ(wildcard.value().size(), 3u);

    // 按扩展名过滤：仅当 name_pattern 未匹配时才生效
    file::where_options ext_opts;
    ext_opts.name_pattern = "none.*"; // 不匹配任何文件，触发扩展名过滤
    ext_opts.extensions = {"txt"};
    ext_opts.recursive = false; // 仅当前目录，排除 sub/nested.txt
    auto by_ext = file::where("", dir, ext_opts);
    DEBUG_EXPECT_TRUE(by_ext.ok());
    DEBUG_EXPECT_EQ(by_ext.value().size(), 2u); // test.txt + other.txt
}

DEBUG_TEST(file_where, nonexistent_path_fails) {
    sf::path dir = test_temp_dir() / "where_missing";
    file::where_options opts;
    auto r = file::where("x.txt", dir, opts);
    DEBUG_EXPECT_TRUE(r.error() == file::where_error::not_found);
}

// ============================================================
// 兼容旧 API：file 类
// ============================================================

DEBUG_TEST(file_legacy, read_utf8_and_attributes) {
    sf::path dir = make_test_dir("legacy_utf8");
    sf::path p = dir / "data.txt";
    create_utf8_bom_file(p, "你好，世界！Hello");

    file::file f(p, file::Encoding::UTF8);
    DEBUG_EXPECT_TRUE(f.exists());
    DEBUG_EXPECT_FALSE(f.content().empty());
    DEBUG_EXPECT_EQ(f.name(), "data.txt");
    DEBUG_EXPECT_EQ(f.suffix(), ".txt");
}

DEBUG_TEST(file_legacy, read_utf16le) {
    sf::path dir = make_test_dir("legacy_utf16");
    sf::path p = dir / "data.txt";
    create_utf16le_file(p, "UTF16测试");

    file::file f(p, file::Encoding::UTF16LE);
    DEBUG_EXPECT_FALSE(f.content().empty());
}

DEBUG_TEST(file_legacy, missing_file) {
    sf::path p = test_temp_dir() / "missing" / "no_such_file.txt";
    file::file f(p, file::Encoding::UTF8);
    DEBUG_EXPECT_FALSE(f.exists());
    DEBUG_EXPECT_TRUE(f.content().empty());
}

// ============================================================
// 新 API：二进制读写
// ============================================================

DEBUG_TEST(file_bytes, roundtrip) {
    sf::path dir = make_test_dir("bytes_roundtrip");
    sf::path p = dir / "data.bin";

    std::vector<uint8_t> original = {0x00, 0x01, 0xFF, 0x42, 0xAB, 0xCD};
    auto w = file::write_bytes(p, std::span<const uint8_t>(original));
    DEBUG_EXPECT_TRUE(w.ok());

    auto r = file::read_bytes(p);
    DEBUG_EXPECT_TRUE(r.ok());
    DEBUG_EXPECT_TRUE(r.value() == original);
}

DEBUG_TEST(file_bytes, read_missing_fails) {
    sf::path p = test_temp_dir() / "missing_bytes.bin";
    auto r = file::read_bytes(p);
    DEBUG_EXPECT_TRUE(r.error() == file::io_error::not_found);
}

DEBUG_TEST(file_bytes, create_parents) {
    sf::path dir = make_test_dir("bytes_parents");
    sf::path p = dir / "a" / "b" / "c.bin";

    std::vector<uint8_t> data = {1, 2, 3};
    file::write_options opts;
    opts.create_parents = true;
    auto w = file::write_bytes(p, std::span<const uint8_t>(data), opts);
    DEBUG_EXPECT_TRUE(w.ok());
    DEBUG_EXPECT_TRUE(sf::exists(p));
}

// ============================================================
// 新 API：文本读写
// ============================================================

DEBUG_TEST(file_text, utf8_roundtrip) {
    sf::path dir = make_test_dir("text_utf8");
    sf::path p = dir / "data.txt";
    std::string content = "Hello 世界 \u4E16\u754C";

    auto w = file::write_text(p, content);
    DEBUG_EXPECT_TRUE(w.ok());

    auto r = file::read_text(p, file::encoding::utf8);
    DEBUG_EXPECT_TRUE(r.ok());
    DEBUG_EXPECT_EQ(r.value(), content);
}

DEBUG_TEST(file_text, auto_detect_bom) {
    sf::path dir = make_test_dir("text_autodetect");
    sf::path p = dir / "bom.txt";
    std::string content = "带 BOM 的 UTF-8";
    create_utf8_bom_file(p, content);

    auto r = file::read_text(p, file::encoding::auto_detect);
    DEBUG_EXPECT_TRUE(r.ok());
    DEBUG_EXPECT_EQ(r.value(), content);
}

DEBUG_TEST(file_text, utf16le_roundtrip) {
    sf::path dir = make_test_dir("text_utf16le");
    sf::path p = dir / "data.txt";
    std::string content = "UTF-16 LE 测试";

    file::write_options opts;
    opts.enc = file::encoding::utf16_le;
    auto w = file::write_text(p, content, opts);
    DEBUG_EXPECT_TRUE(w.ok());

    auto r = file::read_text(p, file::encoding::utf16_le);
    DEBUG_EXPECT_TRUE(r.ok());
    DEBUG_EXPECT_EQ(r.value(), content);
}

DEBUG_TEST(file_text, write_to_directory_fails) {
    sf::path dir = make_test_dir("text_dir_fail");
    auto w = file::write_text(dir, "should fail");
    DEBUG_EXPECT_TRUE(w.error() == file::io_error::system_error);
}

// ============================================================
// 编码转换测试
// ============================================================

DEBUG_TEST(file_encoding, utf8_utf16_roundtrip) {
    std::string original = "编码转换测试 \u4E16\u754C";

    auto to16 = file::convert_encoding(original, file::encoding::utf8, file::encoding::utf16_le);
    DEBUG_EXPECT_TRUE(to16.ok());

    auto back = file::convert_encoding(to16.value(), file::encoding::utf16_le, file::encoding::utf8);
    DEBUG_EXPECT_TRUE(back.ok());
    DEBUG_EXPECT_EQ(back.value(), original);
}

DEBUG_TEST(file_encoding, utf16_be_le_swap) {
    std::string original = "ABC";
    auto to_be = file::convert_encoding(original, file::encoding::utf8, file::encoding::utf16_be);
    DEBUG_EXPECT_TRUE(to_be.ok());

    auto to_le = file::convert_encoding(to_be.value(), file::encoding::utf16_be, file::encoding::utf16_le);
    DEBUG_EXPECT_TRUE(to_le.ok());

    auto back = file::convert_encoding(to_le.value(), file::encoding::utf16_le, file::encoding::utf8);
    DEBUG_EXPECT_TRUE(back.ok());
    DEBUG_EXPECT_EQ(back.value(), original);
}

DEBUG_TEST(file_encoding, bom_helpers) {
    std::vector<uint8_t> utf8_bom = {0xEF, 0xBB, 0xBF, 'A'};
    DEBUG_EXPECT_TRUE(file::detect_bom(utf8_bom) == file::encoding::utf8);

    std::vector<uint8_t> le_bom = {0xFF, 0xFE, 'A', 0};
    DEBUG_EXPECT_TRUE(file::detect_bom(le_bom) == file::encoding::utf16_le);

    std::vector<uint8_t> be_bom = {0xFE, 0xFF, 0, 'A'};
    DEBUG_EXPECT_TRUE(file::detect_bom(be_bom) == file::encoding::utf16_be);

    std::vector<uint8_t> none = {'A', 'B'};
    DEBUG_EXPECT_TRUE(file::detect_bom(none) == file::encoding::utf8);
}

// ============================================================
// 边界与异常测试
// ============================================================

DEBUG_TEST(file_edge, empty_path) {
    auto r = file::read_text(sf::path{});
    DEBUG_EXPECT_TRUE(r.error() == file::io_error::not_found);

    auto w = file::write_text(sf::path{}, "data");
    DEBUG_EXPECT_TRUE(w.error() == file::io_error::not_found);
}

DEBUG_TEST(file_edge, empty_file_read) {
    sf::path dir = make_test_dir("empty_file");
    sf::path p = dir / "empty.txt";
    create_test_file_raw(p, "");

    auto r = file::read_text(p);
    DEBUG_EXPECT_TRUE(r.ok());
    DEBUG_EXPECT_TRUE(r.value().empty());

    auto b = file::read_bytes(p);
    DEBUG_EXPECT_TRUE(b.ok());
    DEBUG_EXPECT_TRUE(b.value().empty());
}

// ============================================================
// 主函数
// ============================================================
int main(int argc, char** argv) {
    print(MES::_inf, "<test_file> File 模块测试启动");

    // 测试前清理临时根目录
    sf::path temp_root = test_temp_dir();
    if (sf::exists(temp_root)) {
        sf::remove_all(temp_root);
    }

    auto config = debug::test::init(&argc, argv);
    int result = debug::test::run_all_tests(config);

    // 测试后清理
    if (sf::exists(temp_root)) {
        sf::remove_all(temp_root);
    }

    print(MES::_inf, "<test_file> File 模块测试结束");
    return result;
}
