/**
 * @file file.cpp
 * @brief 文件操作模块实现
 *
 * 提供跨平台文件读写、编码转换等功能。
 */

#include "file/file.hpp"

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <fstream>
#include <limits>
#include <sstream>
#include <type_traits>
#include <utility>

#include "message/print.hpp"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <iconv.h>
#include <cstring>
#endif

namespace file {

namespace sf = std::filesystem;

// =============================================================================
// 错误辅助
// =============================================================================

namespace {

/**
 * @brief 将 std::filesystem 错误映射为 io_error
 */
io_error map_filesystem_error(const sf::filesystem_error& e) {
    const auto code = e.code().value();
#ifdef _WIN32
    if (code == ERROR_ACCESS_DENIED || code == ERROR_SHARING_VIOLATION) {
        return io_error::permission_denied;
    }
    if (code == ERROR_FILE_NOT_FOUND || code == ERROR_PATH_NOT_FOUND) {
        return io_error::not_found;
    }
#else
    if (code == EACCES || code == EPERM) {
        return io_error::permission_denied;
    }
    if (code == ENOENT) {
        return io_error::not_found;
    }
    if (code == EISDIR) {
        return io_error::is_directory;
    }
    if (code == ENOSPC) {
        return io_error::disk_full;
    }
#endif
    (void)code;
    return io_error::system_error;
}

/**
 * @brief 构造带详细信息的失败结果
 */
template<typename T>
mylib::result<T, io_error> make_failure(io_error err, std::string_view context, const sf::path& p) {
    std::string msg = std::string(context);
    msg += ": ";
    msg += p.string();
    return mylib::result<T, io_error>::failure(err, std::move(msg));
}

/**
 * @brief 判断路径是否为目录
 */
bool path_is_directory(const sf::path& p) {
    std::error_code ec;
    return sf::is_directory(p, ec);
}

} // anonymous namespace

// =============================================================================
// 二进制读写
// =============================================================================

mylib::result<std::vector<uint8_t>, io_error> read_bytes(const sf::path& p) {
    if (p.empty()) {
        return make_failure<std::vector<uint8_t>>(
            io_error::not_found, "路径为空", p);
    }

    if (path_is_directory(p)) {
        return make_failure<std::vector<uint8_t>>(
            io_error::is_directory, "无法读取目录", p);
    }

    std::ifstream file(p, std::ios::binary | std::ios::ate);
    if (!file.is_open()) {
        // 尝试区分不存在与权限问题
        std::error_code ec;
        if (!sf::exists(p, ec)) {
            return make_failure<std::vector<uint8_t>>(
                io_error::not_found, "文件不存在", p);
        }
        return make_failure<std::vector<uint8_t>>(
            io_error::permission_denied, "无法打开文件", p);
    }

    auto end = file.tellg();
    if (end < 0) {
        return make_failure<std::vector<uint8_t>>(
            io_error::system_error, "无法获取文件大小", p);
    }

    const auto file_size = static_cast<std::streamoff>(end);
    if (file_size == 0) {
        return mylib::result<std::vector<uint8_t>, io_error>::success(std::vector<uint8_t>{});
    }

    file.seekg(0, std::ios::beg);

    if (static_cast<uintmax_t>(file_size) > static_cast<uintmax_t>(std::numeric_limits<size_t>::max())) {
        return make_failure<std::vector<uint8_t>>(
            io_error::system_error, "文件过大，无法读入内存", p);
    }

    std::vector<uint8_t> buffer(static_cast<size_t>(file_size));
    if (!file.read(reinterpret_cast<char*>(buffer.data()), file_size)) {
        return make_failure<std::vector<uint8_t>>(
            io_error::system_error, "读取文件失败", p);
    }

    return mylib::result<std::vector<uint8_t>, io_error>::success(std::move(buffer));
}

mylib::result<void, io_error> write_bytes(
    const sf::path& p, std::span<const uint8_t> data, const write_options& opts) {
    if (p.empty()) {
        return make_failure<void>(io_error::not_found, "路径为空", p);
    }

    // 自动创建父目录
    if (opts.create_parents) {
        auto parent = p.parent_path();
        if (!parent.empty()) {
            std::error_code ec;
            sf::create_directories(parent, ec);
            if (ec) {
                return make_failure<void>(io_error::system_error, "创建父目录失败", parent);
            }
        }
    }

    // 非原子写入：直接覆盖
    if (!opts.atomic) {
        std::ofstream file(p, std::ios::binary | std::ios::trunc);
        if (!file.is_open()) {
            std::error_code ec;
            if (!sf::exists(p.parent_path(), ec) && !opts.create_parents) {
                return make_failure<void>(io_error::not_found, "父目录不存在", p);
            }
            return make_failure<void>(io_error::permission_denied, "无法打开文件写入", p);
        }

        if (data.size() > 0) {
            file.write(reinterpret_cast<const char*>(data.data()),
                       static_cast<std::streamsize>(data.size()));
        }
        if (!file.good()) {
            return make_failure<void>(io_error::system_error, "写入文件失败", p);
        }
        return mylib::result<void, io_error>::success();
    }

    // 原子写入：先写入临时文件，再通过 rename 覆盖
    sf::path temp_path = p;
    temp_path += ".tmp";

    {
        std::ofstream file(temp_path, std::ios::binary | std::ios::trunc);
        if (!file.is_open()) {
            return make_failure<void>(io_error::permission_denied, "无法创建临时文件", temp_path);
        }

        if (data.size() > 0) {
            file.write(reinterpret_cast<const char*>(data.data()),
                       static_cast<std::streamsize>(data.size()));
        }
        if (!file.good()) {
            std::error_code ignore_ec;
            sf::remove(temp_path, ignore_ec);
            return make_failure<void>(io_error::system_error, "写入临时文件失败", temp_path);
        }
    }

    // 同步元数据，确保数据落盘
    {
        std::error_code fsync_ec;
#ifdef _WIN32
        // Windows 下不强制 fsync，依赖系统缓存策略
        (void)fsync_ec;
#else
        // POSIX：尽量同步
        if (auto* fp = std::fopen(temp_path.c_str(), "rb")) {
            std::fflush(fp);
            std::fclose(fp);
        }
        (void)fsync_ec;
#endif
    }

    std::error_code ec;
    sf::rename(temp_path, p, ec);
    if (ec) {
        std::error_code ignore_ec;
        sf::remove(temp_path, ignore_ec);
        return make_failure<void>(io_error::system_error, "重命名临时文件失败", p);
    }

    return mylib::result<void, io_error>::success();
}

// =============================================================================
// 编码转换实现
// =============================================================================

namespace {

// -----------------------------------------------------------------------------
// UTF-8 / UTF-16 / UTF-32 手动转换（跨平台安全）
// -----------------------------------------------------------------------------

/**
 * @brief 解码一个 UTF-8 码点
 * @return 成功返回 true；失败返回 false 并将 out 置为替换字符 U+FFFD
 */
bool utf8_decode(const uint8_t* data, size_t size, size_t& pos, char32_t& out) {
    if (pos >= size) {
        out = 0;
        return false;
    }

    auto byte1 = data[pos];
    if ((byte1 & 0x80) == 0) {
        out = byte1;
        pos += 1;
        return true;
    }

    size_t len = 0;
    char32_t codepoint = 0;
    if ((byte1 & 0xE0) == 0xC0) {
        len = 2;
        codepoint = byte1 & 0x1F;
    } else if ((byte1 & 0xF0) == 0xE0) {
        len = 3;
        codepoint = byte1 & 0x0F;
    } else if ((byte1 & 0xF8) == 0xF0) {
        len = 4;
        codepoint = byte1 & 0x07;
    } else {
        out = U'\uFFFD';
        pos += 1;
        return false;
    }

    if (pos + len > size) {
        out = U'\uFFFD';
        pos = size;
        return false;
    }

    for (size_t i = 1; i < len; ++i) {
        auto b = data[pos + i];
        if ((b & 0xC0) != 0x80) {
            out = U'\uFFFD';
            pos += len;
            return false;
        }
        codepoint = (codepoint << 6) | (b & 0x3F);
    }

    // 检查非法码点
    if (codepoint > 0x10FFFF ||
        (codepoint >= 0xD800 && codepoint <= 0xDFFF) ||
        (len == 2 && codepoint < 0x80) ||
        (len == 3 && codepoint < 0x800) ||
        (len == 4 && codepoint < 0x10000)) {
        out = U'\uFFFD';
        pos += len;
        return false;
    }

    out = codepoint;
    pos += len;
    return true;
}

/**
 * @brief 将码点编码为 UTF-8 并追加到输出
 */
void utf8_encode(char32_t codepoint, std::string& out) {
    if (codepoint <= 0x7F) {
        out.push_back(static_cast<char>(codepoint));
    } else if (codepoint <= 0x7FF) {
        out.push_back(static_cast<char>(0xC0 | (codepoint >> 6)));
        out.push_back(static_cast<char>(0x80 | (codepoint & 0x3F)));
    } else if (codepoint <= 0xFFFF) {
        out.push_back(static_cast<char>(0xE0 | (codepoint >> 12)));
        out.push_back(static_cast<char>(0x80 | ((codepoint >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (codepoint & 0x3F)));
    } else {
        out.push_back(static_cast<char>(0xF0 | (codepoint >> 18)));
        out.push_back(static_cast<char>(0x80 | ((codepoint >> 12) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | ((codepoint >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (codepoint & 0x3F)));
    }
}

/**
 * @brief UTF-8 -> UTF-16 LE
 */
std::string utf8_to_utf16le(std::string_view input) {
    std::string output;
    output.reserve(input.size() * 2);
    size_t pos = 0;
    while (pos < input.size()) {
        char32_t cp = 0;
        if (!utf8_decode(reinterpret_cast<const uint8_t*>(input.data()), input.size(), pos, cp)) {
            // 遇到非法字节使用替换字符
            cp = U'\uFFFD';
        }
        if (cp == 0) break;

        if (cp <= 0xFFFF) {
            output.push_back(static_cast<char>(cp & 0xFF));
            output.push_back(static_cast<char>((cp >> 8) & 0xFF));
        } else {
            cp -= 0x10000;
            char32_t high = 0xD800 + (cp >> 10);
            char32_t low = 0xDC00 + (cp & 0x3FF);
            output.push_back(static_cast<char>(high & 0xFF));
            output.push_back(static_cast<char>((high >> 8) & 0xFF));
            output.push_back(static_cast<char>(low & 0xFF));
            output.push_back(static_cast<char>((low >> 8) & 0xFF));
        }
    }
    return output;
}

/**
 * @brief UTF-16 LE -> UTF-8
 */
std::string utf16le_to_utf8(std::string_view input) {
    std::string output;
    output.reserve(input.size() / 2);

    const auto* data = reinterpret_cast<const uint8_t*>(input.data());
    size_t size = input.size();
    size_t pos = 0;

    while (pos + 1 < size) {
        char32_t w1 = data[pos] | (static_cast<char32_t>(data[pos + 1]) << 8);
        pos += 2;

        char32_t codepoint = 0;
        if (w1 >= 0xD800 && w1 <= 0xDBFF) {
            // 代理对
            if (pos + 1 >= size) {
                utf8_encode(U'\uFFFD', output);
                break;
            }
            char32_t w2 = data[pos] | (static_cast<char32_t>(data[pos + 1]) << 8);
            pos += 2;
            if (w2 < 0xDC00 || w2 > 0xDFFF) {
                utf8_encode(U'\uFFFD', output);
                pos -= 2; // 回退尝试重新解析
                continue;
            }
            codepoint = 0x10000 + ((w1 & 0x3FF) << 10) + (w2 & 0x3FF);
        } else if (w1 >= 0xDC00 && w1 <= 0xDFFF) {
            // 非法低代理
            utf8_encode(U'\uFFFD', output);
            continue;
        } else {
            codepoint = w1;
        }

        utf8_encode(codepoint, output);
    }

    return output;
}

/**
 * @brief UTF-8 -> UTF-16 BE
 */
std::string utf8_to_utf16be(std::string_view input) {
    auto le = utf8_to_utf16le(input);
    for (size_t i = 0; i + 1 < le.size(); i += 2) {
        std::swap(le[i], le[i + 1]);
    }
    return le;
}

/**
 * @brief UTF-16 BE -> UTF-8
 */
std::string utf16be_to_utf8(std::string_view input) {
    std::string swapped(input);
    for (size_t i = 0; i + 1 < swapped.size(); i += 2) {
        std::swap(swapped[i], swapped[i + 1]);
    }
    return utf16le_to_utf8(swapped);
}

// -----------------------------------------------------------------------------
// 平台相关编码转换
// -----------------------------------------------------------------------------

#ifdef _WIN32

/**
 * @brief Windows：任意多字节编码 -> UTF-16
 */
std::wstring multi_byte_to_wide(std::string_view input, UINT code_page) {
    if (input.empty()) return {};

    int wide_len = MultiByteToWideChar(code_page, MB_ERR_INVALID_CHARS,
                                       input.data(), static_cast<int>(input.size()),
                                       nullptr, 0);
    if (wide_len == 0) {
        // 尝试不严格模式
        wide_len = MultiByteToWideChar(code_page, 0,
                                       input.data(), static_cast<int>(input.size()),
                                       nullptr, 0);
        if (wide_len == 0) return {};
    }

    std::wstring result(wide_len, L'\0');
    MultiByteToWideChar(code_page, 0,
                        input.data(), static_cast<int>(input.size()),
                        result.data(), wide_len);
    return result;
}

/**
 * @brief Windows：UTF-16 -> 任意多字节编码
 */
std::string wide_to_multi_byte(const std::wstring& input, UINT code_page) {
    if (input.empty()) return {};

    int multi_len = WideCharToMultiByte(code_page, WC_NO_BEST_FIT_CHARS,
                                        input.data(), static_cast<int>(input.size()),
                                        nullptr, 0, nullptr, nullptr);
    if (multi_len == 0) return {};

    std::string result(multi_len, '\0');
    WideCharToMultiByte(code_page, WC_NO_BEST_FIT_CHARS,
                        input.data(), static_cast<int>(input.size()),
                        result.data(), multi_len, nullptr, nullptr);
    return result;
}

/**
 * @brief Windows：获取编码对应的代码页
 */
UINT encoding_to_code_page(encoding enc) {
    switch (enc) {
        case encoding::gbk: return 936;
        case encoding::system_ansi: return CP_ACP;
        case encoding::utf8: return CP_UTF8;
        default: return CP_UTF8;
    }
}

/**
 * @brief Windows：任意多字节编码 <-> UTF-8
 */
std::string convert_multi_byte(std::string_view input, encoding from, encoding to) {
    if (from == to) return std::string(input);

    // 源编码 -> UTF-16
    UINT from_cp = encoding_to_code_page(from);
    std::wstring wide = multi_byte_to_wide(input, from_cp);
    if (wide.empty() && !input.empty()) return {};

    // UTF-16 -> 目标编码
    UINT to_cp = encoding_to_code_page(to);
    return wide_to_multi_byte(wide, to_cp);
}

/**
 * @brief Windows：UTF-16 与 UTF-8 互转
 */
std::string convert_utf16_utf8(std::string_view input, encoding from, encoding to) {
    if (from == to) return std::string(input);

    if (from == encoding::utf16_le || from == encoding::utf16_be) {
        std::string utf8;
        if (from == encoding::utf16_le) {
            utf8 = utf16le_to_utf8(input);
        } else {
            utf8 = utf16be_to_utf8(input);
        }
        return utf8;
    }

    // from == utf8 -> utf16_le/be
    if (to == encoding::utf16_le) {
        return utf8_to_utf16le(input);
    }
    return utf8_to_utf16be(input);
}

#else // POSIX

/**
 * @brief POSIX：使用 iconv 在 UTF-8 与 GBK/system_ansi 之间转换
 */
std::string iconv_convert(std::string_view input, const char* from_code, const char* to_code) {
    if (input.empty()) return {};

    iconv_t cd = iconv_open(to_code, from_code);
    if (cd == reinterpret_cast<iconv_t>(-1)) {
        return {};
    }

    std::string output;
    output.reserve(input.size() * 4);

    char* in_buf = const_cast<char*>(input.data());
    size_t in_left = input.size();

    char out_buf[4096];
    while (in_left > 0) {
        char* out_ptr = out_buf;
        size_t out_left = sizeof(out_buf);

        size_t ret = iconv(cd, &in_buf, &in_left, &out_ptr, &out_left);
        size_t converted = sizeof(out_buf) - out_left;
        if (converted > 0) {
            output.append(out_buf, converted);
        }

        if (ret == static_cast<size_t>(-1)) {
            if (errno == E2BIG) {
                continue; // 缓冲区不够，继续
            } else if (errno == EILSEQ || errno == EINVAL) {
                // 非法序列，跳过并插入替换字符
                output += "\xEF\xBF\xBD"; // UTF-8 U+FFFD
                if (in_left > 0) {
                    in_buf += 1;
                    in_left -= 1;
                }
            } else {
                iconv_close(cd);
                return {};
            }
        }
    }

    iconv_close(cd);
    return output;
}

/**
 * @brief POSIX：将内部编码名转为 iconv 编码名
 */
const char* encoding_to_iconv_name(encoding enc) {
    switch (enc) {
        case encoding::gbk: return "GBK";
        case encoding::system_ansi: return "UTF-8"; // POSIX 默认 UTF-8
        case encoding::utf8: return "UTF-8";
        default: return "UTF-8";
    }
}

/**
 * @brief POSIX：多字节编码 <-> UTF-8
 */
std::string convert_multi_byte_posix(std::string_view input, encoding from, encoding to) {
    if (from == to) return std::string(input);

    if (from == encoding::utf8) {
        return iconv_convert(input, "UTF-8", encoding_to_iconv_name(to));
    }
    if (to == encoding::utf8) {
        return iconv_convert(input, encoding_to_iconv_name(from), "UTF-8");
    }

    // from -> utf8 -> to
    auto utf8 = iconv_convert(input, encoding_to_iconv_name(from), "UTF-8");
    if (utf8.empty() && !input.empty()) return {};
    return iconv_convert(utf8, "UTF-8", encoding_to_iconv_name(to));
}

#endif

/**
 * @brief 去掉 BOM 前缀
 */
std::string_view strip_bom(std::string_view input, encoding enc) {
    if (enc == encoding::utf8 && input.size() >= 3 &&
        static_cast<unsigned char>(input[0]) == 0xEF &&
        static_cast<unsigned char>(input[1]) == 0xBB &&
        static_cast<unsigned char>(input[2]) == 0xBF) {
        return input.substr(3);
    }
    if ((enc == encoding::utf16_le || enc == encoding::utf16_be) && input.size() >= 2) {
        if ((static_cast<unsigned char>(input[0]) == 0xFF &&
             static_cast<unsigned char>(input[1]) == 0xFE) ||
            (static_cast<unsigned char>(input[0]) == 0xFE &&
             static_cast<unsigned char>(input[1]) == 0xFF)) {
            return input.substr(2);
        }
    }
    return input;
}

/**
 * @brief 判断编码是否为 UTF-16 变体
 */
bool is_utf16(encoding enc) noexcept {
    return enc == encoding::utf16_le || enc == encoding::utf16_be;
}

/**
 * @brief 判断编码是否为多字节编码（Windows 代码页 / POSIX iconv）
 */
bool is_multi_byte(encoding enc) noexcept {
    return enc == encoding::gbk || enc == encoding::system_ansi || enc == encoding::utf8;
}

} // anonymous namespace

// =============================================================================
// 对外编码转换
// =============================================================================

mylib::result<std::string, io_error> convert_encoding(
    std::string_view input, encoding from, encoding to) {
    if (from == to || input.empty()) {
        return mylib::result<std::string, io_error>::success(std::string(input));
    }

    std::string output;

    if (is_utf16(from) && is_utf16(to)) {
        // UTF-16 LE <-> UTF-16 BE
        output = (from == encoding::utf16_le) ? utf16le_to_utf8(input) : utf16be_to_utf8(input);
        if (to == encoding::utf16_le) {
            output = utf8_to_utf16le(output);
        } else {
            output = utf8_to_utf16be(output);
        }
    } else if (is_utf16(from) && to == encoding::utf8) {
        output = (from == encoding::utf16_le) ? utf16le_to_utf8(input) : utf16be_to_utf8(input);
    } else if (from == encoding::utf8 && is_utf16(to)) {
        output = (to == encoding::utf16_le) ? utf8_to_utf16le(input) : utf8_to_utf16be(input);
    } else {
#ifdef _WIN32
        output = convert_multi_byte(input, from, to);
#else
        output = convert_multi_byte_posix(input, from, to);
#endif
    }

    if (output.empty() && !input.empty()) {
        return mylib::result<std::string, io_error>::failure(
            io_error::encoding_failed, "编码转换失败");
    }

    return mylib::result<std::string, io_error>::success(std::move(output));
}

// =============================================================================
// 文本读写
// =============================================================================

mylib::result<std::string, io_error> read_text(const sf::path& p, encoding enc) {
    auto bytes_result = read_bytes(p);
    if (!bytes_result.ok()) {
        return mylib::result<std::string, io_error>::failure(
            bytes_result.error(), bytes_result.message());
    }

    const auto& bytes = bytes_result.value();
    if (bytes.empty()) {
        return mylib::result<std::string, io_error>::success(std::string{});
    }

    // 自动检测 BOM
    encoding actual_enc = enc;
    if (enc == encoding::auto_detect) {
        actual_enc = detect_bom(bytes);
    }

    std::string_view raw(reinterpret_cast<const char*>(bytes.data()), bytes.size());
    raw = strip_bom(raw, actual_enc);

    // 目标为 UTF-8，从 actual_enc 转换
    if (actual_enc == encoding::utf8) {
        return mylib::result<std::string, io_error>::success(std::string(raw));
    }

    return convert_encoding(raw, actual_enc, encoding::utf8);
}

mylib::result<void, io_error> write_text(
    const sf::path& p, std::string_view content, const write_options& opts) {
    std::string output;

    // 按目标编码转换
    if (opts.enc == encoding::utf8) {
        output = std::string(content);
    } else {
        auto conv = convert_encoding(content, encoding::utf8, opts.enc);
        if (!conv.ok()) {
            return mylib::result<void, io_error>::failure(
                conv.error(), conv.message());
        }
        output = std::move(conv.value());
    }

    // 非 UTF-8 多字节编码追加 BOM（可选：UTF-16 添加 BOM，UTF-8 不添加）
    bool prepend_bom = false;
    std::span<const uint8_t> bom;
    if (opts.enc == encoding::utf16_le || opts.enc == encoding::utf16_be) {
        prepend_bom = true;
        bom = (opts.enc == encoding::utf16_le) ? utf16_le_bom() : utf16_be_bom();
    }

    std::vector<uint8_t> data;
    if (prepend_bom && !bom.empty()) {
        data.reserve(bom.size() + output.size());
        data.insert(data.end(), bom.begin(), bom.end());
    }
    data.insert(data.end(),
                reinterpret_cast<const uint8_t*>(output.data()),
                reinterpret_cast<const uint8_t*>(output.data() + output.size()));

    return write_bytes(p, std::span<const uint8_t>(data), opts);
}

// =============================================================================
// 兼容旧 API 的 file 类实现
// =============================================================================

file::file() = default;

namespace {

/**
 * @brief 将 UTF-8 字符串转换为 std::wstring（平台相关）
 */
std::wstring utf8_to_wstring(std::string_view utf8) {
    if (utf8.empty()) return {};

#ifdef _WIN32
    // Windows: UTF-8 -> UTF-16
    int wide_len = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS,
                                       utf8.data(), static_cast<int>(utf8.size()),
                                       nullptr, 0);
    if (wide_len == 0) {
        wide_len = MultiByteToWideChar(CP_UTF8, 0,
                                       utf8.data(), static_cast<int>(utf8.size()),
                                       nullptr, 0);
        if (wide_len == 0) return {};
    }
    std::wstring result(wide_len, L'\0');
    MultiByteToWideChar(CP_UTF8, 0,
                        utf8.data(), static_cast<int>(utf8.size()),
                        result.data(), wide_len);
    return result;
#else
    // POSIX: UTF-8 -> UTF-32（wchar_t 通常为 4 字节）
    std::wstring result;
    result.reserve(utf8.size());
    size_t pos = 0;
    while (pos < utf8.size()) {
        char32_t cp = 0;
        if (!utf8_decode(reinterpret_cast<const uint8_t*>(utf8.data()), utf8.size(), pos, cp)) {
            cp = U'\uFFFD';
        }
        if (cp == 0) break;
        result.push_back(static_cast<wchar_t>(cp));
    }
    return result;
#endif
}

} // anonymous namespace

file::file(sf::path path, Encoding enc)
    : path_(std::move(path)), enc_(enc) {
    auto result = read_text(path_, to_new_encoding(enc_));
    if (!result.ok()) {
        print(MES::_err, "<FILE> " + result.error_string());
        return;
    }

    cached_content_ = utf8_to_wstring(result.value());
    size_ = result.value().size();
}

file::~file() = default;
file::file(file&& other) noexcept = default;
file& file::operator=(file&& other) noexcept = default;

std::wstring file::content() const {
    return cached_content_;
}

uintmax_t file::size() const {
    return size_;
}

Encoding file::encoding() const {
    return enc_;
}

sf::path file::path() const {
    return path_;
}

std::string file::name() const {
    return path_.filename().string();
}

std::string file::suffix() const {
    return path_.extension().string();
}

bool file::exists() const {
    std::error_code ec;
    return sf::exists(path_, ec) && sf::is_regular_file(path_, ec);
}

} // namespace file
