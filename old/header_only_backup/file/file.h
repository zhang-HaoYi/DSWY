#pragma once



#include <iostream>
#include <filesystem>
#include <string>
#include <vector>
#include <cstdio>

#include "../message/print.h"

#ifdef _WIN32
#include <windows.h>
#elif __APPLE__
#include <mach-o/dyld.h>
#include <climits>
#else // Linux
#include <unistd.h>
#include <climits>
#endif

namespace file {

    namespace sf = std::filesystem;

    // 文件编码
    enum Encoding {
        GBK,
        UTF8,
        UTF16LE,      // 自动检测并跳过 UTF-16 LE BOM
        // UTF16LEBOM 已合并到 UTF16LE 中，无需单独枚举
    };

    class file {
    public:
        // 构造函数
        file() = default;
        file(sf::path path, Encoding enc = UTF8);

        // 返回内容
        std::wstring content() const { return context_; }
        // 返回文件大小（字节数）
        size_t size() const { return size_; }
        // 返回文件编码
        Encoding encoding() const { return enc_; }
        // 返回文件所在路径
        sf::path path() const { return path_; }
        // 返回文件名称
        std::string name() const { return path_.filename().string(); }
        // 返回文件后缀
        std::string suffix() const { return path_.extension().string(); }

    private:
        size_t size_ = 0;          // 文件大小（字节）
        Encoding enc_ = UTF8;      // 文件编码
        sf::path path_;            // 文件路径
        std::wstring context_;     // 文件内容（UTF-16 宽字符）
    };

    // 构造函数的实现（改进版）
    inline file::file(sf::path path, Encoding enc) : path_(path), enc_(enc) {
#ifdef _WIN32
        
        // 1. 以二进制模式打开文件（宽字符路径，支持中文）
        FILE* fp = _wfopen(path.c_str(), L"rb");
        if (!fp) {
            print(MES::_err, "<FILE> 打开文件失败");
            context_ = L"";
            return;
        }

        // 2. 获取文件大小（支持大于2GB的文件）
        _fseeki64(fp, 0, SEEK_END);
        int64_t fileSize = _ftelli64(fp);
        _fseeki64(fp, 0, SEEK_SET);

        if (fileSize <= 0) {
            print(MES::_err, "<FILE> 文件大小为0或获取失败");
            fclose(fp);
            context_ = L"";
            return;
        }

        // 检查文件大小是否超出 size_t 范围（通常不会，但防御性检查）
        if (static_cast<uint64_t>(fileSize) > static_cast<uint64_t>(SIZE_MAX)) {
            print(MES::_err, "<FILE> 文件过大，无法读入内存");
            fclose(fp);
            context_ = L"";
            return;
        }
        size_ = static_cast<size_t>(fileSize);

        // 3. 读取整个文件到字节缓冲区
        std::vector<char> buffer(size_);
        size_t bytesRead = fread(buffer.data(), 1, size_, fp);
        fclose(fp);

        if (bytesRead != size_) {
            print(MES::_err, "<FILE> 读取文件不完整（可能被截断或读取出错）");
            context_ = L"";
            return;
        }

        // 4. 根据编码进行转换
        switch (enc_) {
        case GBK:
        {
            // 显式使用简体中文 GBK 代码页 936，避免依赖系统区域设置
            const UINT codePage = 936;   // GBK
            int wideLen = MultiByteToWideChar(codePage, 0, buffer.data(),
                                              static_cast<int>(size_), nullptr, 0);
            if (wideLen == 0) {
                print(MES::_err, "<FILE> GBK 解码失败");
                context_ = L"";
                return;
            }
            std::wstring result(wideLen, L'\0');
            MultiByteToWideChar(codePage, 0, buffer.data(), static_cast<int>(size_),
                                &result[0], wideLen);
            context_ = std::move(result);
            return;
        }

        case UTF8:
        {
            // 跳过 UTF-8 BOM（EF BB BF）
            size_t offset = 0;
            if (size_ >= 3 &&
                static_cast<unsigned char>(buffer[0]) == 0xEF &&
                static_cast<unsigned char>(buffer[1]) == 0xBB &&
                static_cast<unsigned char>(buffer[2]) == 0xBF) {
                offset = 3;
            }
            int wideLen = MultiByteToWideChar(CP_UTF8, 0, buffer.data() + offset,
                                              static_cast<int>(size_ - offset), nullptr, 0);
            if (wideLen == 0) {
                print(MES::_err, "<FILE> UTF-8 解码失败");
                context_ = L"";
                return;
            }
            std::wstring result(wideLen, L'\0');
            MultiByteToWideChar(CP_UTF8, 0, buffer.data() + offset,
                                static_cast<int>(size_ - offset), &result[0], wideLen);
            context_ = std::move(result);
            return;
        }

        case UTF16LE:
        {
            // 自动检测并跳过 UTF-16 LE BOM（FF FE）
            size_t offset = 0;
            if (size_ >= 2 &&
                static_cast<unsigned char>(buffer[0]) == 0xFF &&
                static_cast<unsigned char>(buffer[1]) == 0xFE) {
                offset = 2;
            }
            size_t byteCount = size_ - offset;
            if (byteCount % 2 != 0) {
                print(MES::_err, "<FILE> UTF-16 文件大小不是偶数（可能截断或编码错误）");
                context_ = L"";
                return;
            }
            // 直接内存映射（假设内存对齐足够）
            const wchar_t* wdata = reinterpret_cast<const wchar_t*>(buffer.data() + offset);
            size_t wcharCount = byteCount / sizeof(wchar_t);
            context_.assign(wdata, wcharCount);
            return;
        }

        default:
            print(MES::_err, "<FILE> 不支持的编码类型");
            context_ = L"";
            return;
        }

#else
        // 非 Windows 平台：可以在此添加其他平台的实现，或者暂不支持
        print(MES::_err, "<FILE> 当前仅支持 Windows 平台");
        context_ = L"";
        return;
#endif
    }

} // namespace file