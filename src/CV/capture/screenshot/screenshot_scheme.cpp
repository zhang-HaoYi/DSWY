/**
 * @file screenshot_scheme.cpp
 * @brief capture_scheme 字符串与注册表键映射实现
 *
 * 六值与字符串一一对应；注册表键统一加 screenshot. 前缀防冲突。
 * 平台无关，无 OpenCV 依赖。
 */

#include "CV/capture/screenshot/screenshot_scheme.h"

#include <cstring>

namespace CV::capture::screenshot {

namespace {

struct scheme_entry {
    capture_scheme scheme;
    const char* name;
    const char* key;
};

constexpr scheme_entry kSchemeEntries[] = {
    {capture_scheme::gdi,     "gdi",     "screenshot.gdi"},
    {capture_scheme::gdi_plus,"gdi_plus","screenshot.gdi_plus"},
    {capture_scheme::bitblt,  "bitblt",  "screenshot.bitblt"},
    {capture_scheme::dx12,    "dx12",    "screenshot.dx12"},
    {capture_scheme::opengl,  "opengl",  "screenshot.opengl"},
    {capture_scheme::vulkan,  "vulkan",  "screenshot.vulkan"},
};

}  // namespace

const char* to_string(capture_scheme scheme) noexcept {
    for (const auto& entry : kSchemeEntries) {
        if (entry.scheme == scheme) {
            return entry.name;
        }
    }
    return "unknown";
}

bool parse_scheme(const char* name, capture_scheme& out_scheme) noexcept {
    if (name == nullptr) {
        return false;
    }
    for (const auto& entry : kSchemeEntries) {
        if (std::strcmp(name, entry.name) == 0) {
            out_scheme = entry.scheme;
            return true;
        }
    }
    return false;
}

const char* registry_key(capture_scheme scheme) noexcept {
    for (const auto& entry : kSchemeEntries) {
        if (entry.scheme == scheme) {
            return entry.key;
        }
    }
    return "screenshot.unknown";
}

}  // namespace CV::capture::screenshot
