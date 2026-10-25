// ==============================================================================
// src/engine/asset/model/pmx_texture.cpp —— PMX 主贴图：路径解析 + 图像解码（T9）
//
// 模块用途：
//   · 落地 include/engine/asset/model/pmx_model.h 的 T9 贴图契约：
//     `resolve_pmx_texture_path`（路径解析，不读文件）与 `load_pmx_texture`
//     （解析 + 读字节 + 解码，三合一）。
//   · 归属口径（E2）：路径解析与图像解码**归 engine 的 pmx 加载器**；
//     example 只负责上传/绑定/采样。**零 rhi 依赖**（本 TU 只 include
//     file / message / stb / 标准库）——不破「模型层零 rhi」口径。
//
// 关键设计（D7 / D8 / D10 / D11 / D12）：
//   · D7  **禁止** `stbi_load(filename)`：它内部 fopen，MSVC 下 UTF-8 窄串对
//     中文/日文路径**必然失败**（fixture 全是「茜特拉莉_夏日/tex/颜.png」这类）。
//     必须：`file::read_bytes`（宽路径）→ `stbi_load_from_memory`。
//   · D8  符号隔离用 `STB_IMAGE_STATIC`：本 TU 定义它 + `STB_IMAGE_IMPLEMENTATION`
//     ⇒ 全部符号 TU 内私有，与 src/ui_rhi/stb_impl.cpp、src/CV/io/stb_image.cpp
//     的既有实现**互不冲突**（规避手册记录的 LNK2005）。**不新增 mylib_CV 依赖**。
//   · D10 恒定 4 通道 RGBA8、**不翻转**（top-first）：DX12 Texture2D(0,0) 与
//     GL glTexImage2D 的首个 texel 都对应图像左上，而 PMX 的 v 向下
//     （v=0 = 图像顶）⇒ 两后端上传 top-first 即天然同向，零翻转。
//   · D11 路径解析：`\`→`/` 归一 + 与 model_path 父目录拼接 + UTF-8 合法性校验。
//   · D12 失败如实映射：越界=invalid_argument / 读取失败=io_error /
//     解码失败=parse_error；**不抛异常**（与 pmx 解析同口径）。
// ==============================================================================

// ===== stb 符号隔离（STB_IMAGE_STATIC ⇒ STBIDEF 退化为 static，符号 TU 内私有）=====
#define STB_IMAGE_STATIC
#define STB_IMAGE_IMPLEMENTATION
#include "stb_image.h"

#include "engine/asset/model/pmx_model.h"

#include "file/file.hpp"

#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace engine::asset {

namespace {

/// UTF-8 路径 → 宽路径（中文/日文安全；非法 UTF-8 → 转换抛异常，调用方捕获）
bool to_fs_path(const std::string& utf8, ::file::sf::path& out) {
    try {
        std::u8string u8(reinterpret_cast<const char8_t*>(utf8.data()), utf8.size());
        out = ::file::sf::path(u8);
    } catch (const std::exception&) {
        return false;
    }
    return true;
}

/// UTF-8 合法性校验（非法序列在 std::filesystem 转换时抛异常 ⇒ 预检给友好信息）
/// 采用「窄串 → u8string 往返」判定：无法构造即非法。
bool is_valid_utf8(const std::string& s) {
    try {
        std::u8string u8(reinterpret_cast<const char8_t*>(s.data()), s.size());
        return u8.size() == s.size();
    } catch (const std::exception&) {
        return false;
    }
}

/// `\` → `/` 归一（PMX 纹理路径常见反斜杠；统一正斜杠以便拼接）
std::string normalize_separators(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    for (char c : s) {
        out.push_back(c == '\\' ? '/' : c);
    }
    return out;
}

/// 取 model_path 的父目录（UTF-8 纯字符串运算，无文件系统访问）。
/// 无父目录（如 "a.pmx"）⇒ 返回空串（⇒ 贴图路径按相对当前目录处理）。
std::string parent_dir_of(const std::string& model_path) {
    const std::string norm = normalize_separators(model_path);
    const size_t pos = norm.find_last_of('/');
    if (pos == std::string::npos) return std::string();
    return norm.substr(0, pos);
}

/// 拼接基目录与相对路径（相对路径以 '/' 开头时直接取相对路径，
/// 绝对路径（盘符或前导 '/'）原样返回 —— 不做路径规范化，避免意外改写）
std::string join_base(const std::string& base, const std::string& rel) {
    if (base.empty()) return rel;
    if (rel.empty()) return base;
    // 绝对路径判定：Windows 盘符 "C:" 或前导 '/'
    if (rel.size() >= 2 && rel[1] == ':') return rel;
    if (rel.front() == '/') return rel;
    std::string out = base;
    if (out.back() != '/') out.push_back('/');
    out += rel;
    return out;
}

} // anonymous namespace

// ---------------------------------------------------------------------------
// resolve_pmx_texture_path —— 路径解析（不读文件、不解码）
// ---------------------------------------------------------------------------

mylib::result<std::string> resolve_pmx_texture_path(const pmxDocument& doc,
                                                     const std::string& model_path,
                                                     int32_t index) {
    using res = mylib::result<std::string>;
    if (index < 0 || static_cast<size_t>(index) >= doc.textures.size()) {
        return res::failure(mylib::error_code::invalid_argument,
                            "PMX 贴图下标越界：" + std::to_string(index) +
                            "（纹理表共 " + std::to_string(doc.textures.size()) + " 项）");
    }
    const std::string& raw = doc.textures[static_cast<size_t>(index)];
    if (raw.empty()) {
        return res::failure(mylib::error_code::invalid_argument,
                            "PMX 贴图路径为空（index=" + std::to_string(index) + "）");
    }
    if (!is_valid_utf8(raw)) {
        return res::failure(mylib::error_code::invalid_argument,
                            "PMX 贴图路径不是合法 UTF-8（index=" + std::to_string(index) + "）");
    }

    const std::string rel = normalize_separators(raw);
    const std::string base = parent_dir_of(model_path);
    const std::string full = join_base(base, rel);

    if (!is_valid_utf8(full)) {
        return res::failure(mylib::error_code::invalid_argument,
                            "拼接后的 PMX 贴图路径不是合法 UTF-8：" + full);
    }
    return res::success(full);
}

// ---------------------------------------------------------------------------
// load_pmx_texture —— 解析 + 读字节 + 解码
// ---------------------------------------------------------------------------

mylib::result<pmxImage> load_pmx_texture(const pmxDocument& doc,
                                          const std::string& model_path,
                                          int32_t index) {
    using res = mylib::result<pmxImage>;

    // ① 路径解析
    auto resolved = resolve_pmx_texture_path(doc, model_path, index);
    if (!resolved.ok()) {
        return res::failure(resolved.error(), resolved.message());
    }
    const std::string& full = resolved.value();

    // ② 宽路径读取（D7：stbi_load(filename) 禁用于中文路径）
    ::file::sf::path fs_path;
    if (!to_fs_path(full, fs_path)) {
        return res::failure(mylib::error_code::io_error,
                            "PMX 贴图路径不是合法 UTF-8（无法转宽路径）：" + full);
    }
    auto bytes = ::file::read_bytes(fs_path);
    if (!bytes.ok()) {
        return res::failure(mylib::error_code::io_error,
                            "读取 PMX 贴图失败：" + full + "（" +
                                ::file::error_message(bytes.error()) + "）");
    }
    std::vector<uint8_t> data = std::move(bytes).value();
    if (data.empty()) {
        return res::failure(mylib::error_code::parse_error,
                            "PMX 贴图文件为空：" + full);
    }

    // ③ 解码（D10：恒 4 通道 RGBA8；不翻转 ⇒ top-first）
    int w = 0;
    int h = 0;
    int comp = 0;
    stbi_uc* pixels = stbi_load_from_memory(data.data(),
                                             static_cast<int>(data.size()),
                                             &w, &h, &comp, 4);
    if (!pixels) {
        const char* why = stbi_failure_reason();
        return res::failure(mylib::error_code::parse_error,
                            "解码 PMX 贴图失败：" + full + "（" +
                                std::string(why ? why : "未知原因") + "）");
    }

    pmxImage img;
    img.width = static_cast<uint32_t>(w > 0 ? w : 0);
    img.height = static_cast<uint32_t>(h > 0 ? h : 0);
    const size_t byte_count = static_cast<size_t>(img.width) *
                              static_cast<size_t>(img.height) * 4u;
    img.rgba8.resize(byte_count);
    if (byte_count > 0) {
        std::memcpy(img.rgba8.data(), pixels, byte_count);
    }
    stbi_image_free(pixels);

    return res::success(std::move(img));
}

} // namespace engine::asset
