#pragma once
// ============================================================================
// @file paths.h
// @brief 运行期目录约定：
//   - 标注临时文件： <程序目录>/res/temp/<图片目录路径哈希>/annotations.json
//     （附 source_path.txt 记录原始图片目录，便于人工查找）
//   - 数据集输出：   <程序目录>/数据集/<数据集名称>/
// 路径获取/建目录/读写复用 My_lib 的 file::path 与 file::file 模块。
// ============================================================================

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <string>

#include <file/file.hpp>
#include <file/path.hpp>

namespace anno {
namespace paths {

namespace sf = std::filesystem;

// UTF-8 std::string ↔ std::filesystem::path（走 u8string，编码安全）
inline sf::path to_fs(const std::string& utf8) {
    return sf::path(std::u8string(utf8.begin(), utf8.end()));
}
inline std::string from_fs(const sf::path& p) {
    auto u8 = p.u8string();
    return std::string(u8.begin(), u8.end());
}

// 程序所在目录（可执行文件所在目录，UTF-8）
inline std::string exe_dir() {
    return from_fs(file::get_executable_path().parent_path());
}

// 路径指纹：FNV-1a 64 位，取 16 位十六进制。先把分隔符规整为小写反斜杠，
// 保证同一目录不同写法（斜杠方向/大小写）落到同一个临时子目录。
inline std::string path_hash(const std::string& utf8_path) {
    std::string norm = utf8_path;
    std::replace(norm.begin(), norm.end(), '/', '\\');
    std::transform(norm.begin(), norm.end(), norm.begin(),
                   [](unsigned char c) { return (char)std::tolower(c); });
    std::uint64_t h = 1469598103934665603ULL;
    for (unsigned char c : norm) {
        h ^= c;
        h *= 1099511628211ULL;
    }
    static const char* hex = "0123456789abcdef";
    std::string s(16, '0');
    for (int i = 15; i >= 0; --i) { s[i] = hex[h & 0xF]; h >>= 4; }
    return s;
}

// 图片目录对应的标注临时目录： <exe>/res/temp/<hash>/
inline sf::path temp_dir_for(const std::string& image_dir_utf8) {
    return to_fs(exe_dir()) / "res" / "temp" / to_fs(path_hash(image_dir_utf8));
}

// 数据集输出根目录： <exe>/数据集/<名称>/（名称已由调用方清洗）
inline sf::path dataset_dir_for(const std::string& dataset_name) {
    return to_fs(exe_dir()) / to_fs("数据集") / to_fs(dataset_name);
}

// 确保目录存在（幂等）。返回最终 is_directory 状态
inline bool ensure_dir(const sf::path& p) {
    if (p.empty()) return false;
    auto r = file::mkdir(p, true);
    (void)r;
    return sf::is_directory(p);
}

// 清洗数据集名称：去掉文件系统非法字符与首尾空白/点，空则返回空串
inline std::string sanitize_dataset_name(const std::string& name) {
    std::string s = name;
    auto not_blank = [](unsigned char c) { return !std::isspace(c); };
    s.erase(s.begin(), std::find_if(s.begin(), s.end(), not_blank));
    s.erase(std::find_if(s.rbegin(), s.rend(), not_blank).base(), s.end());
    for (char& c : s) {
        unsigned char u = (unsigned char)c;
        if (c == '/' || c == '\\' || c == ':' || c == '*' || c == '?' ||
            c == '"' || c == '<' || c == '>' || c == '|' || u < 0x20)
            c = '_';
    }
    while (!s.empty() && (s.back() == '.' || s.back() == ' ')) s.pop_back();
    return s;
}

} // namespace paths
} // namespace anno
