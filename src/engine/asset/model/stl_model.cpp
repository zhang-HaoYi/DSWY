// ==============================================================================
// engine/asset/model/stl_model.cpp —— STL 解析与 stlModel 实现（2 期 T1）
//
// 落地 include/engine/asset/model/stl_model.h 的设计（方案 D4）：
//   · 解析实现从原 header-only 头**整体搬入本 TU**（判定与逐面读取逻辑逐字
//     保留，只是产出从 `std::vector<stl_triangle>` 换成 SoA 的 `stlDocument`）：
//       ① 二进制判定：文件 ≥ 84 字节且 `84 + 50 × count == size`（count = 第
//          80..83 字节小端 uint32，且 count > 0）→ 二进制按 50 字节/面读；
//       ② 否则按 ASCII 逐行解析（`facet normal` / `vertex` 行，行内定位
//          "normal" 关键字取法线），每凑满 3 个 vertex 落一个面。
//     两种通路都按「每面 3 顶点展开、不去重」写入 stlDocument，法线复制到该面
//     3 个顶点上；indices 为顺序索引（0,1,2,…）。
//   · 【错误语义】空路径 → invalid_argument；读取失败（含文件不存在）→
//     io_error，message 带路径与 file 模块错误描述；内容损坏（二进制/ASCII
//     均 0 个三角形）→ parse_error。**公开接口不抛异常**（装配异常在
//     parse_stl 内捕获转失败值）。分发器再按 §5.6 映射为 not_found/unavailable。
//   · 兼容层 `stl_model::load()` 在本 TU 转调 parse_stl()，把 SoA 结果回填成
//     三角形表（每面 3 顶点，顺序不变）——1 期行为逐字保持（失败仍返回 false
//     + 可选 error 文案，成功回填 source_path）。
//   · 【key function / 析构归属】stlModel 的非内联虚函数（byte_size）落在本 TU，
//     其 vtable 与析构链在此发出（同 model.cpp 的 key function 处理思路）；
//     经基类 model* 删除依赖 model.cpp 的虚析构定义。
//   · byte_size() 按 model.h 的计量口径：position/normal 各按
//     `size() * sizeof(float)`、indices 按 `size() * sizeof(uint32_t)`，
//     **均非 capacity**，不含对象自身开销、指针与对齐填充。
//   · 【禁止回调 modelDispatcher 公开接口】本 TU 的 parse_stl 由分发器在单
//     mutex **锁内**调用（D9），回调 acquire/release/unload/clear = 锁内重入
//     死锁（§5.2 第 4 条、§7.6）。
//
// 线程口径：parse_stl 无全局态、无可变静态，每次调用独立读文件独立产出，可
//   并发；stlModel/stl_model 实例构造后内容只读，只读查询可多线程并发；
//   stlModel 实例构造/析构由分发器锁内管理（D9）。
// ==============================================================================

#include "engine/asset/model/stl_model.h"

#include "file/file.hpp"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <exception>
#include <filesystem>
#include <string>
#include <utility>
#include <vector>

namespace engine {
namespace asset {

namespace {

namespace fs = std::filesystem;

/// UTF-8 字节串 → 宽路径（中文路径安全，与 obj/gltf/pmx 解析 TU 同款口径）
fs::path to_fs_path(const std::string& utf8) {
    std::u8string u8(reinterpret_cast<const char8_t*>(utf8.data()), utf8.size());
    return fs::path(std::move(u8));
}

/// 落一个三角面进文档（SoA 展开：位置 9 分量、法线复制 3 份、顺序索引）
void append_face(stlDocument& doc, const float normal[3], const float vertex[3][3]) {
    const uint32_t base = static_cast<uint32_t>(doc.vertex_count());
    for (int v = 0; v < 3; ++v) {
        doc.position.push_back(vertex[v][0]);
        doc.position.push_back(vertex[v][1]);
        doc.position.push_back(vertex[v][2]);
        doc.normal.push_back(normal[0]);
        doc.normal.push_back(normal[1]);
        doc.normal.push_back(normal[2]);
    }
    doc.indices.push_back(base);
    doc.indices.push_back(base + 1u);
    doc.indices.push_back(base + 2u);
}

/// 二进制通路：84 + 50 × count == size 已由调用方判定
void parse_binary(const char* data, uint32_t count, stlDocument& doc) {
    doc.position.reserve(static_cast<size_t>(count) * 9u);
    doc.normal.reserve(static_cast<size_t>(count) * 9u);
    doc.indices.reserve(static_cast<size_t>(count) * 3u);
    const char* p = data + 84;
    for (uint32_t i = 0; i < count; ++i, p += 50) {
        float buf[12];
        std::memcpy(buf, p, 48);  // 12 float：法线 + 3 顶点
        const float normal[3] = {buf[0], buf[1], buf[2]};
        const float vertex[3][3] = {{buf[3], buf[4], buf[5]},
                                    {buf[6], buf[7], buf[8]},
                                    {buf[9], buf[10], buf[11]}};
        append_face(doc, normal, vertex);
    }
}

/// ASCII 通路：逐行 `facet normal x y z` + `vertex x y z`（每 3 个 vertex 一面）
void parse_ascii(const char* data, size_t size, stlDocument& doc) {
    const char* p = data;
    const char* end = data + size;
    float normal[3] = {0.0f, 0.0f, 0.0f};
    float vertex[3][3] = {{0.0f, 0.0f, 0.0f},
                          {0.0f, 0.0f, 0.0f},
                          {0.0f, 0.0f, 0.0f}};
    int vi = 0;
    while (p < end) {
        const char* nl = static_cast<const char*>(
            std::memchr(p, '\n', static_cast<size_t>(end - p)));
        const char* line_end = nl ? nl : end;
        // 行首跳空白
        while (p < line_end && (*p == ' ' || *p == '\t' || *p == '\r')) ++p;
        const size_t len = static_cast<size_t>(line_end - p);
        if (len >= 6 && std::memcmp(p, "vertex", 6) == 0 && vi < 3) {
            float x = 0, y = 0, z = 0;
            if (std::sscanf(p + 6, "%f %f %f", &x, &y, &z) == 3) {
                vertex[vi][0] = x;
                vertex[vi][1] = y;
                vertex[vi][2] = z;
                ++vi;
                if (vi == 3) {
                    append_face(doc, normal, vertex);
                    vi = 0;
                    normal[0] = normal[1] = normal[2] = 0.0f;
                }
            }
        } else if (len >= 6 && std::memcmp(p, "normal", 6) == 0) {
            float x = 0, y = 0, z = 0;
            if (std::sscanf(p + 6, "%f %f %f", &x, &y, &z) == 3) {
                normal[0] = x;
                normal[1] = y;
                normal[2] = z;
            }
        } else if (len >= 6 && std::memcmp(p, "facet", 5) == 0) {
            // "facet normal x y z"：在行内定位 "normal"
            const char* np = p;
            while (np + 6 <= line_end && std::memcmp(np, "normal", 6) != 0) ++np;
            if (np + 6 <= line_end) {
                float x = 0, y = 0, z = 0;
                if (std::sscanf(np + 6, "%f %f %f", &x, &y, &z) == 3) {
                    normal[0] = x;
                    normal[1] = y;
                    normal[2] = z;
                }
            }
        }
        p = nl ? nl + 1 : end;
    }
}

} // anonymous namespace

// ------------------------------------------------------------------------------
// 兼容层：stl_model::load（接口与行为不变，实现转调 parse_stl）
// ------------------------------------------------------------------------------
bool stl_model::load(const std::string& path, std::string* error) {
    triangles.clear();
    source_path.clear();

    auto doc = parse_stl(path);
    if (!doc) {
        if (error) *error = doc.message();
        return false;
    }
    const stlDocument& d = doc.value();
    const size_t faces = d.triangle_count();
    triangles.reserve(faces);
    for (size_t f = 0; f < faces; ++f) {
        stl_triangle t;
        const size_t vbase = f * 3u;
        const size_t pbase = vbase * 3u;
        // 法线：每面 3 个顶点复制同一面法线 ⇒ 取首个顶点即可
        for (int k = 0; k < 3; ++k) t.normal[k] = d.normal[pbase + static_cast<size_t>(k)];
        for (int v = 0; v < 3; ++v) {
            for (int k = 0; k < 3; ++k) {
                t.vertex[v][k] =
                    d.position[pbase + static_cast<size_t>(v) * 3u + static_cast<size_t>(k)];
            }
        }
        triangles.push_back(t);
    }
    source_path = path;
    return true;
}

// ------------------------------------------------------------------------------
// 正式层：stlModel
// ------------------------------------------------------------------------------
stlModel::stlModel(std::string normalized_path, stlDocument doc)
    : model(modelFormat::stl, std::move(normalized_path)), document_(std::move(doc)) {}

const stlDocument& stlModel::document() const noexcept { return document_; }

size_t stlModel::byte_size() const noexcept {
    // model.h §5.4 公式：容器 size()*sizeof（非 capacity）、string 按 size()、
    // 不含对象自身开销/指针/对齐填充。
    size_t total = 0;
    total += document_.position.size() * sizeof(float);
    total += document_.normal.size() * sizeof(float);
    total += document_.indices.size() * sizeof(uint32_t);
    return total;
}

// ------------------------------------------------------------------------------
// 正式层：parse_stl
// ------------------------------------------------------------------------------
mylib::result<stlDocument> parse_stl(const std::string& path) {
    using res = mylib::result<stlDocument>;
    if (path.empty()) {
        return res::failure(mylib::error_code::invalid_argument, "模型路径为空");
    }
    try {
        // ① UTF-8 路径 → 宽路径（中文路径安全），经 file 模块读全部字节
        ::file::sf::path fs_path;
        try {
            std::u8string u8(reinterpret_cast<const char8_t*>(path.data()),
                             path.size());
            fs_path = ::file::sf::path(u8);
        } catch (const std::exception& ex) {
            return res::failure(
                mylib::error_code::io_error,
                std::string("路径不是合法 UTF-8：") + path + "（" + ex.what() + "）");
        }
        auto bytes = ::file::read_bytes(fs_path);
        if (!bytes.ok()) {
            return res::failure(mylib::error_code::io_error,
                                "读取模型文件失败：" + path + "（" +
                                    ::file::error_message(bytes.error()) + "）");
        }
        const std::vector<uint8_t>& raw = bytes.value();
        if (raw.size() < 15) {
            return res::failure(mylib::error_code::parse_error,
                                "STL 文件过小（不足 15 字节）：" + path);
        }

        // ② 二进制判定：84 + 50 × count == size 且 count > 0；否则走 ASCII
        stlDocument doc;
        const char* data = reinterpret_cast<const char*>(raw.data());
        const size_t size = raw.size();
        bool binary = false;
        uint32_t count = 0;
        if (size >= 84) {
            std::memcpy(&count, data + 80, 4);
            const uint64_t expect = 84ull + 50ull * static_cast<uint64_t>(count);
            if (expect == static_cast<uint64_t>(size) && count > 0) {
                binary = true;
            }
        }
        if (binary) {
            parse_binary(data, count, doc);
        } else {
            parse_ascii(data, size, doc);
        }

        // ③ 0 个三角形视为损坏（1 期口径逐字保留）
        if (doc.triangle_count() == 0) {
            return res::failure(mylib::error_code::parse_error,
                                std::string(binary ? "二进制" : "ASCII") +
                                    " STL 解析得到 0 个三角形：" + path);
        }
        return res::success(std::move(doc));
    } catch (const std::exception& ex) {
        return res::failure(mylib::error_code::parse_error,
                            std::string("STL 解析发生异常：") + ex.what());
    } catch (...) {
        return res::failure(mylib::error_code::parse_error,
                            "STL 解析发生未知异常");
    }
}

} // namespace asset
} // namespace engine
