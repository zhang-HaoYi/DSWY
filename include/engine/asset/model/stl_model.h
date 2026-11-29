#pragma once

// ==============================================================================
// engine/asset/model/stl_model.h —— STL 模型加载（反哺：方案 §4.3 归属表）
//
// 能力：读取 ASCII 与二进制两种 STL，产出三角形表（法线 + 三个顶点）与包围盒。
// 口径：
//   · 纯 CPU、header-only，不依赖 rhi/GL/ui；与既有 asset/model 层同层
//     （见 docs/开发手册/engine/asset/model/）。
//   · 单位与坐标系随文件（本示例的 robot.stl 为米、Z 向上底盘坐标系）。
//   · 失败一律返回 false 并可选写入 error 文案，不抛异常。
//   · 二进制判定：文件 ≥ 84 字节且 84 + 50*count 恰等于文件大小 → 二进制；
//     否则按 ASCII 解析（与常见解析器同口径）。
// ==============================================================================

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

namespace engine {
namespace asset {

/// 一个三角面（法线与顶点均为 float 三分量）
struct stl_triangle {
    float normal[3] = {0.0f, 0.0f, 0.0f};
    float vertex[3][3] = {{0.0f, 0.0f, 0.0f},
                          {0.0f, 0.0f, 0.0f},
                          {0.0f, 0.0f, 0.0f}};
};

/// STL 模型（三角形汤）
class stl_model {
public:
    std::vector<stl_triangle> triangles;
    std::string source_path;

    bool empty() const { return triangles.empty(); }
    size_t triangle_count() const { return triangles.size(); }
    size_t vertex_count() const { return triangles.size() * 3; }

    /// 加载文件（自动识别 ASCII / 二进制）
    bool load(const std::string& path, std::string* error = nullptr) {
        triangles.clear();
        source_path.clear();

        std::ifstream in(path, std::ios::binary);
        if (!in) {
            if (error) *error = "cannot open: " + path;
            return false;
        }
        std::vector<char> bytes((std::istreambuf_iterator<char>(in)),
                                std::istreambuf_iterator<char>());
        if (bytes.size() < 15) {
            if (error) *error = "file too small: " + path;
            return false;
        }

        const bool ok = parse(bytes.data(), bytes.size(), error);
        if (ok) source_path = path;
        return ok;
    }

    /// 包围盒（空模型返回全 0）
    void compute_bounds(float out_min[3], float out_max[3]) const {
        for (int i = 0; i < 3; ++i) { out_min[i] = 0.0f; out_max[i] = 0.0f; }
        if (triangles.empty()) return;
        for (int i = 0; i < 3; ++i) {
            out_min[i] = triangles[0].vertex[0][i];
            out_max[i] = triangles[0].vertex[0][i];
        }
        for (const auto& t : triangles) {
            for (int v = 0; v < 3; ++v) {
                for (int i = 0; i < 3; ++i) {
                    const float x = t.vertex[v][i];
                    if (x < out_min[i]) out_min[i] = x;
                    if (x > out_max[i]) out_max[i] = x;
                }
            }
        }
    }

private:
    bool parse(const char* data, size_t size, std::string* error) {
        // 二进制：84 + 50 * count == size
        if (size >= 84) {
            uint32_t count = 0;
            std::memcpy(&count, data + 80, 4);
            const uint64_t expect = 84ull + 50ull * static_cast<uint64_t>(count);
            if (expect == static_cast<uint64_t>(size) && count > 0) {
                return parse_binary(data, size, count, error);
            }
        }
        return parse_ascii(data, size, error);
    }

    bool parse_binary(const char* data, size_t size, uint32_t count,
                             std::string* error) {
        (void)size;
        triangles.clear();
        triangles.reserve(count);
        const char* p = data + 84;
        for (uint32_t i = 0; i < count; ++i, p += 50) {
            stl_triangle t;
            float buf[12];
            std::memcpy(buf, p, 48);           // 12 float：法线 + 3 顶点
            for (int k = 0; k < 3; ++k) t.normal[k] = buf[k];
            for (int v = 0; v < 3; ++v) {
                for (int k = 0; k < 3; ++k) t.vertex[v][k] = buf[3 + v * 3 + k];
            }
            triangles.push_back(t);
        }
        if (triangles.empty()) {
            if (error) *error = "binary STL has 0 triangles";
            return false;
        }
        return true;
    }

    bool parse_ascii(const char* data, size_t size, std::string* error) {
        triangles.clear();
        const char* p = data;
        const char* end = data + size;
        stl_triangle cur;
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
                    cur.vertex[vi][0] = x;
                    cur.vertex[vi][1] = y;
                    cur.vertex[vi][2] = z;
                    ++vi;
                    if (vi == 3) {
                        triangles.push_back(cur);
                        vi = 0;
                        cur = stl_triangle();
                    }
                }
            } else if (len >= 6 && std::memcmp(p, "normal", 6) == 0) {
                float x = 0, y = 0, z = 0;
                if (std::sscanf(p + 6, "%f %f %f", &x, &y, &z) == 3) {
                    cur.normal[0] = x;
                    cur.normal[1] = y;
                    cur.normal[2] = z;
                }
            } else if (len >= 6 && std::memcmp(p, "facet", 5) == 0) {
                // "facet normal x y z"：在行内定位 "normal"
                const char* np = p;
                while (np + 6 <= line_end && std::memcmp(np, "normal", 6) != 0) ++np;
                if (np + 6 <= line_end) {
                    float x = 0, y = 0, z = 0;
                    if (std::sscanf(np + 6, "%f %f %f", &x, &y, &z) == 3) {
                        cur.normal[0] = x;
                        cur.normal[1] = y;
                        cur.normal[2] = z;
                    }
                }
            }
            p = nl ? nl + 1 : end;
        }
        if (triangles.empty()) {
            if (error) *error = "ASCII STL parse produced 0 triangles";
            return false;
        }
        return true;
    }
};

} // namespace asset
} // namespace engine
