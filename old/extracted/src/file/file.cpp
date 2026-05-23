/**
 * @file file.cpp
 * @brief 文件操作模块实现
 * 
 * 提供文件读取、编码转换等功能
 */

#include "mylib/file/file.hpp"

#include <vector>
#include <cstdio>

#ifdef _WIN32
#include <windows.h>
#endif

namespace file {

namespace sf = std::filesystem;

/**
 * @brief file 类的 PIMPL 实现类
 */
class file::Impl {
public:
    size_t size_ = 0;
    Encoding enc_ = Encoding::UTF8;
    sf::path path_;
    std::wstring context_;
};

file::file() : impl_(std::make_unique<Impl>()) {}

file::file(sf::path path, Encoding enc) : impl_(std::make_unique<Impl>()) {
    impl_->path_ = path;
    impl_->enc_ = enc;

#ifdef _WIN32
    FILE* fp = _wfopen(path.c_str(), L"rb");
    if (!fp) {
        print(MES::_err, "<FILE> 打开文件失败");
        return;
    }

    _fseeki64(fp, 0, SEEK_END);
    int64_t fileSize = _ftelli64(fp);
    _fseeki64(fp, 0, SEEK_SET);

    if (fileSize <= 0) {
        print(MES::_err, "<FILE> 文件大小为0或获取失败");
        fclose(fp);
        return;
    }

    if (static_cast<uint64_t>(fileSize) > static_cast<uint64_t>(SIZE_MAX)) {
        print(MES::_err, "<FILE> 文件过大，无法读入内存");
        fclose(fp);
        return;
    }
    impl_->size_ = static_cast<size_t>(fileSize);

    std::vector<char> buffer(impl_->size_);
    size_t bytesRead = fread(buffer.data(), 1, impl_->size_, fp);
    fclose(fp);

    if (bytesRead != impl_->size_) {
        print(MES::_err, "<FILE> 读取文件不完整（可能被截断或读取出错）");
        return;
    }

    switch (impl_->enc_) {
    case Encoding::GBK: {
        const UINT codePage = 936;
        int wideLen = MultiByteToWideChar(codePage, 0, buffer.data(),
                                          static_cast<int>(impl_->size_), nullptr, 0);
        if (wideLen == 0) {
            print(MES::_err, "<FILE> GBK 解码失败");
            return;
        }
        std::wstring result(wideLen, L'\0');
        MultiByteToWideChar(codePage, 0, buffer.data(), static_cast<int>(impl_->size_),
                            &result[0], wideLen);
        impl_->context_ = std::move(result);
        break;
    }

    case Encoding::UTF8: {
        size_t offset = 0;
        if (impl_->size_ >= 3 &&
            static_cast<unsigned char>(buffer[0]) == 0xEF &&
            static_cast<unsigned char>(buffer[1]) == 0xBB &&
            static_cast<unsigned char>(buffer[2]) == 0xBF) {
            offset = 3;
        }
        int wideLen = MultiByteToWideChar(CP_UTF8, 0, buffer.data() + offset,
                                          static_cast<int>(impl_->size_ - offset), nullptr, 0);
        if (wideLen == 0) {
            print(MES::_err, "<FILE> UTF-8 解码失败");
            return;
        }
        std::wstring result(wideLen, L'\0');
        MultiByteToWideChar(CP_UTF8, 0, buffer.data() + offset,
                            static_cast<int>(impl_->size_ - offset), &result[0], wideLen);
        impl_->context_ = std::move(result);
        break;
    }

    case Encoding::UTF16LE: {
        size_t offset = 0;
        if (impl_->size_ >= 2 &&
            static_cast<unsigned char>(buffer[0]) == 0xFF &&
            static_cast<unsigned char>(buffer[1]) == 0xFE) {
            offset = 2;
        }
        size_t byteCount = impl_->size_ - offset;
        if (byteCount % 2 != 0) {
            print(MES::_err, "<FILE> UTF-16 文件大小不是偶数（可能截断或编码错误）");
            return;
        }
        const wchar_t* wdata = reinterpret_cast<const wchar_t*>(buffer.data() + offset);
        size_t wcharCount = byteCount / sizeof(wchar_t);
        impl_->context_.assign(wdata, wcharCount);
        break;
    }

    default:
        print(MES::_err, "<FILE> 不支持的编码类型");
        break;
    }

#else
    print(MES::_err, "<FILE> 当前仅支持 Windows 平台");
#endif
}

file::~file() = default;

file::file(file&& other) noexcept : impl_(std::move(other.impl_)) {}

file& file::operator=(file&& other) noexcept {
    if (this != &other) {
        impl_ = std::move(other.impl_);
    }
    return *this;
}

std::wstring file::content() const {
    return impl_ ? impl_->context_ : L"";
}

size_t file::size() const {
    return impl_ ? impl_->size_ : 0;
}

Encoding file::encoding() const {
    return impl_ ? impl_->enc_ : Encoding::UTF8;
}

sf::path file::path() const {
    return impl_ ? impl_->path_ : sf::path();
}

std::string file::name() const {
    return impl_ ? impl_->path_.filename().string() : "";
}

std::string file::suffix() const {
    return impl_ ? impl_->path_.extension().string() : "";
}

} // namespace file
