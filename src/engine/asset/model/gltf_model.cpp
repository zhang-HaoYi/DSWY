// ==============================================================================
// engine/asset/model/gltf_model.cpp —— engine 自有 glTF 2.0 / GLB 解析器实现
// （engine 模型层 T3 前半）
//
// 落地 include/engine/asset/model/gltf_model.h 的设计：
//   · 解析通路（.gltf 与 .glb **同一条**）：UTF-8 路径经 file 模块宽路径读
//     字节 → 按首 4 字节 magic 分流（'glTF' → GLB：12 字节头 + JSON chunk +
//     BIN chunk；否则整文件即 JSON 文本，剥离 BOM）→ 自研
//     parser::json::json_value 解析 → 依序装配 buffers / bufferViews /
//     images / textures / materials / meshes（primitive 摊平）/ nodes（场景树）
//     / scenes（默认场景根节点）→ gltfScene。
//   · 【r1 支持子集写死】场景 / mesh / accessor / bufferView + 外部 `.bin`
//     缓冲；**不含** Draco、压缩贴图、动画、骨骼/蒙皮、相机、稀疏 accessor、
//     base64 内嵌缓冲（data: URI）。处置口径：会破坏数据正确性的不支持项
//     → 明确失败（unsupported + 详情，如 extensionsRequired 非空、Draco、
//     sparse、非 TRIANGLES 模式）；纯附加内容（animations/skins/cameras…）
//     → 忽略不解析、不报错。
//   · 【JSON 只用自研 parser（D12）】仅 include <parser/json/json_value.h>，
//     **禁止 nlohmann 与任何 rhi 头**（D11）；json_value 的数字以 double
//     存储 ⇒ 所有索引/整数字段经 read_index/read_int 做**范围 + 整性**校验，
//     越界/非整数一律失败，不静默截断。
//   · 【错误语义】失败值自带错误码 + 定位信息（如
//     "meshes[0].primitives[1]：…"），供 T4 按计划 §5.6 映射——文件不存在
//     → not_found（由 T4 存在性预检处理），解析失败 → unavailable（本层
//     message 进详情）；**公开接口不抛异常**（json_value::parse 与装配过程
//     中可能抛出的异常在 parse_gltf 内捕获转失败值）。
//   · 【禁止回调 modelDispatcher 公开接口】本 TU 的解析函数由分发器在单
//     mutex **锁内**调用（计划 D9），回调 acquire/release/unload/clear 等
//     公开接口 = 锁内重入死锁（计划 §5.2 第 4 条、§7.6，逐字写死）。
//   · byte_size() 严格按计划 §5.4：容器 size()*sizeof（非 capacity）、
//     std::string 按 size()、结构体元素逐成员递归（不整块计 sizeof，避免把
//     string/vector 对象指针与对齐填充计入）、不含对象自身开销。
//
// 线程口径：无全局态、无可变静态、无共享可变数据；parse_gltf 每次调用独立
//   读文件独立产出，可并发；gltfModel 实例构造后只读，scene()/byte_size()
//   可多线程并发；实例构造/析构由分发器锁内管理（T4）。
// ==============================================================================

#include "engine/asset/model/gltf_model.h"

#include <parser/json/json_value.h>

#include "file/file.hpp"

#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace engine::asset {

namespace {

using json_value = parser::json::json_value;

// ---------------------------------------------------------------------------
// 错误辅助：失败值携带 错误码 + 定位信息（T4 按计划 §5.6 转 unavailable）
// ---------------------------------------------------------------------------

struct err_t {
    mylib::error_code code = mylib::error_code::parse_error;
    std::string msg;
};

bool fail(err_t& e, mylib::error_code code, std::string where, std::string what) {
    e.code = code;
    e.msg = std::move(where);
    e.msg += "：";
    e.msg += std::move(what);
    return false;
}

/// 定位串：meshes → "meshes[3]"
std::string at(const char* what, long long i) {
    return std::string(what) + "[" + std::to_string(i) + "]";
}

// ---------------------------------------------------------------------------
// json_value 读取辅助（全部先验类型，不依赖异常；缺失与类型错误区分对待）
// ---------------------------------------------------------------------------

/// 取对象成员；非对象或缺键 → nullptr（不抛异常）
const json_value* member(const json_value& obj, std::string_view key) {
    if (!obj.is_object()) {
        return nullptr;
    }
    const auto& table = obj.as_object();
    const auto it = table.find(std::string(key));
    return it == table.end() ? nullptr : &it->second;
}

/// 读整数成员：缺失 → def；存在必须是整数且在 [lo, hi] 内
bool read_int(const json_value& obj, const char* key, long long lo, long long hi,
              long long def, long long& out, err_t& e, const char* where) {
    const json_value* v = member(obj, key);
    if (!v) {
        out = def;
        return true;
    }
    const std::string loc = std::string(where) + "." + key;
    if (!v->is_number()) {
        return fail(e, mylib::error_code::parse_error, loc, "必须是数字");
    }
    const double d = v->as_number();
    if (!std::isfinite(d) || std::floor(d) != d) {
        return fail(e, mylib::error_code::parse_error, loc,
                    "必须是整数（得到 " + std::to_string(d) + "）");
    }
    if (d < static_cast<double>(lo) || d > static_cast<double>(hi)) {
        return fail(e, mylib::error_code::parse_error, loc,
                    "越界（得到 " + std::to_string(static_cast<long long>(d)) +
                        "，允许 " + std::to_string(lo) + ".." + std::to_string(hi) + "）");
    }
    out = static_cast<long long>(d);
    return true;
}

/// 读下标成员（指向 count 个元素的数组）：缺失 → def（required 时缺失即失败）；
/// 存在必须是 [0, count) 内的整数（count==0 时任何值都越界）
bool read_index(const json_value& holder, const char* key, long long count,
                long long def, bool required, long long& out, err_t& e,
                const char* where) {
    const json_value* v = member(holder, key);
    if (!v) {
        if (required) {
            return fail(e, mylib::error_code::parse_error,
                        std::string(where) + "." + key, "缺失");
        }
        out = def;
        return true;
    }
    const std::string loc = std::string(where) + "." + key;
    if (!v->is_number()) {
        return fail(e, mylib::error_code::parse_error, loc, "必须是数字");
    }
    const double d = v->as_number();
    if (!std::isfinite(d) || std::floor(d) != d) {
        return fail(e, mylib::error_code::parse_error, loc,
                    "必须是整数下标（得到 " + std::to_string(d) + "）");
    }
    if (d < 0.0 || d >= static_cast<double>(count)) {
        return fail(e, mylib::error_code::parse_error, loc,
                    "越界（得到 " + std::to_string(static_cast<long long>(d)) +
                        "，有效范围 0.." + std::to_string(count - 1) + "）");
    }
    out = static_cast<long long>(d);
    return true;
}

/// 读浮点成员：缺失 → def；存在必须是有限数字
bool read_num(const json_value& obj, const char* key, double def, double& out,
              err_t& e, const char* where) {
    const json_value* v = member(obj, key);
    if (!v) {
        out = def;
        return true;
    }
    const std::string loc = std::string(where) + "." + key;
    if (!v->is_number()) {
        return fail(e, mylib::error_code::parse_error, loc, "必须是数字");
    }
    const double d = v->as_number();
    if (!std::isfinite(d)) {
        return fail(e, mylib::error_code::parse_error, loc, "必须是有限数字");
    }
    out = d;
    return true;
}

/// 读字符串成员：缺失 → 不改动 out；存在必须是字符串
bool read_str(const json_value& obj, const char* key, std::string& out, err_t& e,
              const char* where) {
    const json_value* v = member(obj, key);
    if (!v) {
        return true;
    }
    const std::string loc = std::string(where) + "." + key;
    if (!v->is_string()) {
        return fail(e, mylib::error_code::parse_error, loc, "必须是字符串");
    }
    out = v->as_string();
    return true;
}

/// 读数组成员：缺失 → *out = nullptr（required 时缺失即失败）
bool read_arr(const json_value& obj, const char* key, const json_value** out,
              bool required, err_t& e, const char* where) {
    const json_value* v = member(obj, key);
    if (!v) {
        if (required) {
            return fail(e, mylib::error_code::parse_error,
                        std::string(where) + "." + key, "缺失");
        }
        *out = nullptr;
        return true;
    }
    const std::string loc = std::string(where) + "." + key;
    if (!v->is_array()) {
        return fail(e, mylib::error_code::parse_error, loc, "必须是数组");
    }
    *out = v;
    return true;
}

/// 读取纹理信息对象成员（如 baseColorTexture：{"index": n}）：
/// 缺失 → -1；存在必须是对象且 index ∈ [0, tex_count)
bool read_texture_info(const json_value& holder, const char* key, long long tex_count,
                       int32_t& out, err_t& e, const char* where) {
    const json_value* v = member(holder, key);
    if (!v) {
        out = -1;
        return true;
    }
    const std::string loc = std::string(where) + "." + key;
    if (!v->is_object()) {
        return fail(e, mylib::error_code::parse_error, loc, "必须是纹理信息对象");
    }
    long long idx = -1;
    if (!read_index(*v, "index", tex_count, -1, true, idx, e, loc.c_str())) {
        return false;
    }
    out = static_cast<int32_t>(idx);
    return true;
}

/// 读定长浮点数组成员（matrix/translation/rotation/scale/baseColorFactor）：
/// 缺失 → 不改动 dst；存在必须恰好 n 个有限数字
bool read_floats(const json_value& holder, const char* key, float* dst, size_t n,
                 err_t& e, const char* where) {
    const json_value* v = member(holder, key);
    if (!v) {
        return true;
    }
    const std::string loc = std::string(where) + "." + key;
    if (!v->is_array()) {
        return fail(e, mylib::error_code::parse_error, loc, "必须是数组");
    }
    const auto& arr = v->as_array();
    if (arr.size() != n) {
        return fail(e, mylib::error_code::parse_error, loc,
                    "长度必须为 " + std::to_string(n) +
                        "（得到 " + std::to_string(arr.size()) + "）");
    }
    for (size_t i = 0; i < arr.size(); ++i) {
        if (!arr[i].is_number()) {
            return fail(e, mylib::error_code::parse_error,
                        loc + "[" + std::to_string(i) + "]", "必须是数字");
        }
        const double d = arr[i].as_number();
        if (!std::isfinite(d)) {
            return fail(e, mylib::error_code::parse_error,
                        loc + "[" + std::to_string(i) + "]", "必须是有限数字");
        }
        dst[i] = static_cast<float>(d);
    }
    return true;
}

// ---------------------------------------------------------------------------
// 路径与字节读取（UTF-8 路径 → 宽路径，经 file 模块；中文路径安全）
// ---------------------------------------------------------------------------

bool to_fs_path(const std::string& utf8, ::file::sf::path& out, err_t& e,
                const char* where) {
    try {
        std::u8string u8(reinterpret_cast<const char8_t*>(utf8.data()), utf8.size());
        out = ::file::sf::path(u8);  // 非法 UTF-8 会抛 std::system_error
        return true;
    } catch (const std::exception& ex) {
        return fail(e, mylib::error_code::io_error, where,
                    std::string("路径不是合法 UTF-8：") + ex.what());
    }
}

/// URI 百分号解码（%XX → 字节）：r1 对外部缓冲/图像 URI 做一次解码
std::string percent_decode(std::string_view in) {
    auto hex = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    };
    std::string out;
    out.reserve(in.size());
    for (size_t i = 0; i < in.size(); ++i) {
        if (in[i] == '%' && i + 2 < in.size()) {
            const int hi = hex(in[i + 1]);
            const int lo = hex(in[i + 2]);
            if (hi >= 0 && lo >= 0) {
                out.push_back(static_cast<char>((hi << 4) | lo));
                i += 2;
                continue;
            }
        }
        out.push_back(in[i]);
    }
    return out;
}

// ---------------------------------------------------------------------------
// GLB 容器分流（12 字节头 + chunk 表；JSON chunk 与 BIN chunk）
// ---------------------------------------------------------------------------

bool split_glb(const std::vector<uint8_t>& b, std::string& json_out,
               std::vector<uint8_t>& bin_out, err_t& e) {
    auto rd32 = [&b](size_t off) -> uint32_t {
        return static_cast<uint32_t>(b[off]) |
               (static_cast<uint32_t>(b[off + 1]) << 8) |
               (static_cast<uint32_t>(b[off + 2]) << 16) |
               (static_cast<uint32_t>(b[off + 3]) << 24);
    };
    if (b.size() < 12) {
        return fail(e, mylib::error_code::parse_error, "GLB", "文件不足 12 字节头部");
    }
    if (rd32(0) != 0x46546C67u) {  // 'glTF'
        return fail(e, mylib::error_code::parse_error, "GLB", "magic 不是 'glTF'");
    }
    const uint32_t version = rd32(4);
    if (version != 2) {
        return fail(e, mylib::error_code::unsupported, "GLB",
                    "仅支持 glTF 2.0 容器（得到版本 " + std::to_string(version) + "）");
    }
    const uint32_t declared = rd32(8);
    if (declared > b.size()) {
        return fail(e, mylib::error_code::parse_error, "GLB",
                    "头部声明长度 " + std::to_string(declared) +
                        " 超过文件大小 " + std::to_string(b.size()));
    }
    const size_t bound = declared;
    size_t pos = 12;
    bool got_json = false;
    while (pos + 8 <= bound) {
        const uint32_t chunk_len = rd32(pos);
        const uint32_t chunk_type = rd32(pos + 4);
        pos += 8;
        if (static_cast<uint64_t>(pos) + chunk_len > bound) {
            return fail(e, mylib::error_code::parse_error, "GLB",
                        "chunk 数据越界（offset " + std::to_string(pos) +
                            "，长度 " + std::to_string(chunk_len) + "）");
        }
        if (chunk_type == 0x4E4F534Au) {  // 'JSON'
            json_out.assign(reinterpret_cast<const char*>(b.data() + pos), chunk_len);
            got_json = true;
        } else if (chunk_type == 0x004E4942u) {  // 'BIN\0'
            bin_out.assign(b.begin() + static_cast<std::ptrdiff_t>(pos),
                           b.begin() + static_cast<std::ptrdiff_t>(pos + chunk_len));
        }
        // 其余 chunk 类型按规范跳过
        pos += chunk_len;
    }
    if (!got_json) {
        return fail(e, mylib::error_code::parse_error, "GLB", "缺少 JSON chunk（0x4E4F534A）");
    }
    return true;
}

// ---------------------------------------------------------------------------
// accessor 读取（componentType/type/count/bufferView/byteOffset 校验 +
// 范围检查 + 小端解码；r1：属性仅 float32、索引仅 u8/u16/u32、拒绝 sparse）
// ---------------------------------------------------------------------------

struct bv_t {
    long long buffer = 0;
    long long offset = 0;
    long long length = 0;
    long long stride = 0;  // 0 = 紧密排列
};

struct acc_t {
    long long component_type = 0;
    long long count = 0;
    std::string type;
    long long buffer_view = -1;
    long long byte_offset = 0;
};

using json_array = json_value::array_type;

bool load_accessor(const json_array& accessors, const std::vector<bv_t>& views,
                   long long idx, acc_t& out, err_t& e) {
    const std::string where = at("accessors", idx);
    const json_value& node = accessors[static_cast<size_t>(idx)];
    if (!node.is_object()) {
        return fail(e, mylib::error_code::parse_error, where, "必须是对象");
    }
    long long ct = -1;
    if (!read_int(node, "componentType", 0, 1LL << 30, -1, ct, e, where.c_str())) {
        return false;
    }
    if (ct < 0) {
        return fail(e, mylib::error_code::parse_error, where, "缺少 componentType");
    }
    out.component_type = ct;
    if (!read_int(node, "count", 0, 1LL << 30, -1, out.count, e, where.c_str())) {
        return false;
    }
    if (out.count < 0) {
        return fail(e, mylib::error_code::parse_error, where, "缺少 count");
    }
    if (!read_str(node, "type", out.type, e, where.c_str())) {
        return false;
    }
    if (out.type.empty()) {
        return fail(e, mylib::error_code::parse_error, where, "缺少 type");
    }
    if (out.type != "SCALAR" && out.type != "VEC2" && out.type != "VEC3" &&
        out.type != "VEC4" && out.type != "MAT2" && out.type != "MAT3" &&
        out.type != "MAT4") {
        return fail(e, mylib::error_code::parse_error, where,
                    "未知的 accessor type：" + out.type);
    }
    if (!read_index(node, "bufferView", static_cast<long long>(views.size()), -1,
                    false, out.buffer_view, e, where.c_str())) {
        return false;
    }
    if (!read_int(node, "byteOffset", 0, 1LL << 40, 0, out.byte_offset, e,
                  where.c_str())) {
        return false;
    }
    if (member(node, "sparse") != nullptr) {
        return fail(e, mylib::error_code::unsupported, where,
                    "r1 子集不支持稀疏 accessor（sparse）");
    }
    return true;
}

/// 组件字节数：5120/5121→1，5122/5123→2，5125/5126→4；其他 → 0（非法）
size_t component_bytes(long long ct) {
    switch (ct) {
        case 5120: case 5121: return 1;
        case 5122: case 5123: return 2;
        case 5125: case 5126: return 4;
        default: return 0;
    }
}

/// accessor 数据起点与步长的统一校验；成功时输出 stride 与元素字节数
bool accessor_window(const acc_t& a, const std::vector<bv_t>& views,
                     const std::vector<std::vector<uint8_t>>& buffers,
                     size_t elem_bytes, size_t& stride_out, const bv_t*& view_out,
                     const uint8_t*& base_out, err_t& e, const std::string& where) {
    if (a.buffer_view < 0) {
        return fail(e, mylib::error_code::parse_error, where,
                    "accessor 未引用 bufferView（r1 仅支持经 bufferView 取数）");
    }
    const bv_t& v = views[static_cast<size_t>(a.buffer_view)];
    if (v.buffer < 0 || static_cast<size_t>(v.buffer) >= buffers.size()) {
        return fail(e, mylib::error_code::parse_error, where,
                    "bufferView 的 buffer 下标越界");
    }
    const auto& buf = buffers[static_cast<size_t>(v.buffer)];
    if (v.offset < 0 || v.length < 0 ||
        static_cast<uint64_t>(v.offset) + static_cast<uint64_t>(v.length) > buf.size()) {
        return fail(e, mylib::error_code::parse_error, where,
                    "bufferView 越出缓冲区（offset " + std::to_string(v.offset) +
                        " + length " + std::to_string(v.length) +
                        " > 缓冲 " + std::to_string(buf.size()) + "）");
    }
    if (static_cast<uint64_t>(a.byte_offset) > static_cast<uint64_t>(v.length)) {
        return fail(e, mylib::error_code::parse_error, where,
                    "byteOffset 超出 bufferView 长度");
    }
    const size_t stride = v.stride > 0 ? static_cast<size_t>(v.stride) : elem_bytes;
    if (stride < elem_bytes) {
        return fail(e, mylib::error_code::parse_error, where,
                    "bufferView.byteStride 小于元素字节数");
    }
    if (a.count > 0) {
        const uint64_t need = static_cast<uint64_t>(a.byte_offset) +
                              static_cast<uint64_t>(a.count - 1) * stride + elem_bytes;
        if (need > static_cast<uint64_t>(v.length)) {
            return fail(e, mylib::error_code::parse_error, where,
                        "accessor 需要 " + std::to_string(need) +
                            " 字节，bufferView 只有 " + std::to_string(v.length) +
                            " 字节（数据越界）");
        }
    }
    stride_out = stride;
    view_out = &v;
    base_out = buf.data();
    return true;
}

/// 小端读 nbytes 字节（glTF 二进制恒为小端）
uint32_t read_le(const uint8_t* p, size_t nbytes) {
    uint32_t r = 0;
    for (size_t k = 0; k < nbytes; ++k) {
        r |= static_cast<uint32_t>(p[k]) << (8 * k);
    }
    return r;
}

/// 读顶点属性（r1：componentType 必须为 5126 float32；type 必须匹配 want_comps）
bool read_attr_floats(const json_array& accessors, const std::vector<bv_t>& views,
                      const std::vector<std::vector<uint8_t>>& buffers,
                      long long acc_idx, long long want_comps,
                      std::vector<float>& out, err_t& e, const std::string& where) {
    acc_t a;
    if (!load_accessor(accessors, views, acc_idx, a, e)) {
        return false;
    }
    const size_t comps = static_cast<size_t>(want_comps);
    if (a.type != "SCALAR" && a.type != "VEC2" && a.type != "VEC3" &&
        a.type != "VEC4") {
        return fail(e, mylib::error_code::parse_error, where,
                    "顶点属性 type 应为向量类型（得到 " + a.type + "）");
    }
    const size_t got_comps = a.type == "SCALAR" ? 1u
                            : a.type == "VEC2" ? 2u
                            : a.type == "VEC3" ? 3u
                                               : 4u;
    if (got_comps != comps) {
        return fail(e, mylib::error_code::parse_error, where,
                    "属性分量数不匹配（accessor " + a.type + "，需要 " +
                        std::to_string(comps) + " 分量）");
    }
    if (a.component_type != 5126) {
        return fail(e, mylib::error_code::unsupported, where,
                    "r1 子集仅支持 float32 顶点属性（componentType=5126，得到 " +
                        std::to_string(a.component_type) + "）");
    }
    out.clear();
    out.resize(static_cast<size_t>(a.count) * comps);
    if (a.count == 0) {
        return true;
    }
    const size_t elem_bytes = 4 * comps;
    size_t stride = 0;
    const bv_t* view = nullptr;
    const uint8_t* base = nullptr;
    if (!accessor_window(a, views, buffers, elem_bytes, stride, view, base, e, where)) {
        return false;
    }
    for (long long i = 0; i < a.count; ++i) {
        const size_t elem_off =
            static_cast<size_t>(a.byte_offset) + static_cast<size_t>(i) * stride;
        for (size_t c = 0; c < comps; ++c) {
            const uint32_t raw = read_le(base + static_cast<size_t>(view->offset) +
                                             elem_off + c * 4,
                                         4);
            float f = 0.0f;
            std::memcpy(&f, &raw, sizeof(float));
            out[static_cast<size_t>(i) * comps + c] = f;
        }
    }
    return true;
}

/// 读索引（r1：componentType 5121/5123/5125 → uint32；type 必须 SCALAR）
bool read_indices(const json_array& accessors, const std::vector<bv_t>& views,
                  const std::vector<std::vector<uint8_t>>& buffers,
                  long long acc_idx, std::vector<uint32_t>& out, err_t& e,
                  const std::string& where) {
    acc_t a;
    if (!load_accessor(accessors, views, acc_idx, a, e)) {
        return false;
    }
    if (a.type != "SCALAR") {
        return fail(e, mylib::error_code::parse_error, where,
                    "索引 accessor type 必须是 SCALAR（得到 " + a.type + "）");
    }
    if (a.component_type != 5121 && a.component_type != 5123 &&
        a.component_type != 5125) {
        return fail(e, mylib::error_code::unsupported, where,
                    "r1 子集索引仅支持 u8/u16/u32（componentType 5121/5123/5125，得到 " +
                        std::to_string(a.component_type) + "）");
    }
    const size_t csz = component_bytes(a.component_type);
    out.clear();
    out.resize(static_cast<size_t>(a.count));
    if (a.count == 0) {
        return true;
    }
    size_t stride = 0;
    const bv_t* view = nullptr;
    const uint8_t* base = nullptr;
    if (!accessor_window(a, views, buffers, csz, stride, view, base, e, where)) {
        return false;
    }
    for (long long i = 0; i < a.count; ++i) {
        const size_t off = static_cast<size_t>(a.byte_offset) +
                           static_cast<size_t>(i) * stride +
                           static_cast<size_t>(view->offset);
        out[static_cast<size_t>(i)] = read_le(base + off, csz);
    }
    return true;
}

// ---------------------------------------------------------------------------
// 节点本地变换：TRS → 列主序 4×4（T·R·S；四元数按 (x,y,z,w)，归一化）
// ---------------------------------------------------------------------------

std::array<float, 16> compose_trs(const std::array<float, 3>& t,
                                  const std::array<float, 4>& q_in,
                                  const std::array<float, 3>& s) {
    float x = q_in[0], y = q_in[1], z = q_in[2], w = q_in[3];
    const float len = std::sqrt(x * x + y * y + z * z + w * w);
    if (len > 1e-12f) {
        x /= len; y /= len; z /= len; w /= len;
    } else {
        x = 0.0f; y = 0.0f; z = 0.0f; w = 1.0f;
    }
    const float r00 = 1.0f - 2.0f * (y * y + z * z);
    const float r01 = 2.0f * (x * y - z * w);
    const float r02 = 2.0f * (x * z + y * w);
    const float r10 = 2.0f * (x * y + z * w);
    const float r11 = 1.0f - 2.0f * (x * x + z * z);
    const float r12 = 2.0f * (y * z - x * w);
    const float r20 = 2.0f * (x * z - y * w);
    const float r21 = 2.0f * (y * z + x * w);
    const float r22 = 1.0f - 2.0f * (x * x + y * y);
    std::array<float, 16> m{};
    m[0] = r00 * s[0]; m[1] = r10 * s[0]; m[2] = r20 * s[0]; m[3] = 0.0f;
    m[4] = r01 * s[1]; m[5] = r11 * s[1]; m[6] = r21 * s[1]; m[7] = 0.0f;
    m[8] = r02 * s[2]; m[9] = r12 * s[2]; m[10] = r22 * s[2]; m[11] = 0.0f;
    m[12] = t[0]; m[13] = t[1]; m[14] = t[2]; m[15] = 1.0f;
    return m;
}

// ---------------------------------------------------------------------------
// 场景装配（buffers → bufferViews → images → textures → materials →
// meshes → nodes → scenes）
// ---------------------------------------------------------------------------

bool build_scene(const std::string& json_text, bool has_bin,
                 const std::vector<uint8_t>& bin, const ::file::sf::path& base_dir,
                 gltfScene& out, err_t& e) {
    json_value root;
    try {
        root = json_value::parse(json_text);
    } catch (const std::exception& ex) {
        return fail(e, mylib::error_code::parse_error, "JSON",
                    std::string("语法错误（") + ex.what() + "）");
    }
    if (!root.is_object()) {
        return fail(e, mylib::error_code::parse_error, "JSON",
                    "根不是 JSON 对象（非 glTF 文档）");
    }

    // ── asset/version：确认是 glTF 2.0 文档 ──
    const json_value* asset = member(root, "asset");
    if (!asset || !asset->is_object()) {
        return fail(e, mylib::error_code::parse_error, "root",
                    "缺少 asset 对象（非 glTF 文档）");
    }
    const json_value* ver = member(*asset, "version");
    if (!ver || !ver->is_string()) {
        return fail(e, mylib::error_code::parse_error, "asset",
                    "缺少 version 字段");
    }
    const std::string& ver_str = ver->as_string();
    if (ver_str.size() < 2 || ver_str[0] != '2' || ver_str[1] != '.') {
        return fail(e, mylib::error_code::unsupported, "asset.version",
                    "仅支持 glTF 2.0（得到 " + ver_str + "）");
    }

    // ── extensionsRequired：必需扩展不支持 → 明确失败 ──
    const json_value* ext_req = member(root, "extensionsRequired");
    if (ext_req) {
        if (!ext_req->is_array()) {
            return fail(e, mylib::error_code::parse_error, "extensionsRequired",
                        "必须是数组");
        }
        const auto& ext_arr = ext_req->as_array();
        if (!ext_arr.empty()) {
            std::string names;
            for (size_t i = 0; i < ext_arr.size() && i < 4; ++i) {
                if (ext_arr[i].is_string()) {
                    if (!names.empty()) names += ", ";
                    names += ext_arr[i].as_string();
                }
            }
            return fail(e, mylib::error_code::unsupported, "extensionsRequired",
                        "r1 子集不支持 glTF 扩展：" + names);
        }
    }

    // ── buffers：外部 .bin（uri，百分号解码后按宽路径读取）或 GLB BIN chunk ──
    std::vector<std::vector<uint8_t>> buffers;
    const json_value* bufs = nullptr;
    if (!read_arr(root, "buffers", &bufs, false, e, "root")) {
        return false;
    }
    if (bufs) {
        const auto& buf_arr = bufs->as_array();
        for (size_t i = 0; i < buf_arr.size(); ++i) {
            const std::string where = at("buffers", i);
            const json_value& node = buf_arr[i];
            if (!node.is_object()) {
                return fail(e, mylib::error_code::parse_error, where, "必须是对象");
            }
            long long byte_len = -1;
            if (!read_int(node, "byteLength", 0, 1LL << 40, -1, byte_len, e,
                          where.c_str())) {
                return false;
            }
            if (byte_len < 0) {
                return fail(e, mylib::error_code::parse_error, where,
                            "缺少 byteLength");
            }
            std::vector<uint8_t> data;
            const json_value* uri_v = member(node, "uri");
            if (!uri_v) {
                if (i != 0 || !has_bin) {
                    return fail(e, mylib::error_code::parse_error, where,
                                "缺少 uri（r1 子集仅支持外部 .bin 缓冲与 GLB 内嵌 BIN chunk）");
                }
                data = bin;
            } else {
                if (!uri_v->is_string()) {
                    return fail(e, mylib::error_code::parse_error,
                                where + ".uri", "必须是字符串");
                }
                const std::string& uri = uri_v->as_string();
                if (uri.rfind("data:", 0) == 0) {
                    return fail(e, mylib::error_code::unsupported, where + ".uri",
                                "r1 子集不支持 base64 内嵌缓冲（data: URI）");
                }
                const std::string decoded = percent_decode(uri);
                if (decoded.empty()) {
                    return fail(e, mylib::error_code::parse_error, where + ".uri",
                                "uri 为空");
                }
                ::file::sf::path rel;
                if (!to_fs_path(decoded, rel, e, (where + ".uri").c_str())) {
                    return false;
                }
                auto rb = ::file::read_bytes(base_dir / rel);
                if (!rb.ok()) {
                    return fail(e, mylib::error_code::io_error, where + ".uri",
                                "读取缓冲文件失败：" + decoded + "（" +
                                    ::file::error_message(rb.error()) + "）");
                }
                data = std::move(rb).value();
            }
            if (static_cast<long long>(data.size()) < byte_len) {
                return fail(e, mylib::error_code::parse_error, where,
                            "声明 byteLength " + std::to_string(byte_len) +
                                "，实际文件仅 " + std::to_string(data.size()) + " 字节");
            }
            buffers.push_back(std::move(data));
        }
    }

    // ── bufferViews ──
    std::vector<bv_t> views;
    const json_value* bvs = nullptr;
    if (!read_arr(root, "bufferViews", &bvs, false, e, "root")) {
        return false;
    }
    if (bvs) {
        const auto& view_arr = bvs->as_array();
        for (size_t i = 0; i < view_arr.size(); ++i) {
            const std::string where = at("bufferViews", i);
            const json_value& node = view_arr[i];
            if (!node.is_object()) {
                return fail(e, mylib::error_code::parse_error, where, "必须是对象");
            }
            bv_t v;
            if (!read_index(node, "buffer", static_cast<long long>(buffers.size()),
                            -1, true, v.buffer, e, where.c_str())) {
                return false;
            }
            if (!read_int(node, "byteOffset", 0, 1LL << 40, 0, v.offset, e,
                          where.c_str())) {
                return false;
            }
            if (!read_int(node, "byteLength", 0, 1LL << 40, -1, v.length, e,
                          where.c_str())) {
                return false;
            }
            if (v.length < 0) {
                return fail(e, mylib::error_code::parse_error, where,
                            "缺少 byteLength");
            }
            if (!read_int(node, "byteStride", 1, 1LL << 24, 0, v.stride, e,
                          where.c_str())) {
                return false;
            }
            const auto& buf = buffers[static_cast<size_t>(v.buffer)];
            if (static_cast<uint64_t>(v.offset) + static_cast<uint64_t>(v.length) >
                buf.size()) {
                return fail(e, mylib::error_code::parse_error, where,
                            "bufferView 越出缓冲区（offset " + std::to_string(v.offset) +
                                " + length " + std::to_string(v.length) +
                                " > 缓冲 " + std::to_string(buf.size()) + "）");
            }
            views.push_back(v);
        }
    }

    // ── images（只记录 uri / bufferView 引用，不加载图像字节） ──
    const json_value* imgs = nullptr;
    if (!read_arr(root, "images", &imgs, false, e, "root")) {
        return false;
    }
    if (imgs) {
        const auto& img_arr = imgs->as_array();
        for (size_t i = 0; i < img_arr.size(); ++i) {
            const std::string where = at("images", i);
            const json_value& node = img_arr[i];
            if (!node.is_object()) {
                return fail(e, mylib::error_code::parse_error, where, "必须是对象");
            }
            gltfImage img;
            if (!read_str(node, "name", img.name, e, where.c_str())) {
                return false;
            }
            if (!read_str(node, "uri", img.uri, e, where.c_str())) {
                return false;
            }
            long long bv_idx = -1;
            if (!read_index(node, "bufferView", static_cast<long long>(views.size()),
                            -1, false, bv_idx, e, where.c_str())) {
                return false;
            }
            img.buffer_view = static_cast<int32_t>(bv_idx);
            if (img.uri.empty() && img.buffer_view < 0) {
                return fail(e, mylib::error_code::parse_error, where,
                            "图像既无 uri 也无 bufferView（无任何引用来源）");
            }
            out.images.push_back(std::move(img));
        }
    }

    // ── textures（引用 images） ──
    const json_value* texs = nullptr;
    if (!read_arr(root, "textures", &texs, false, e, "root")) {
        return false;
    }
    if (texs) {
        const auto& tex_arr = texs->as_array();
        for (size_t i = 0; i < tex_arr.size(); ++i) {
            const std::string where = at("textures", i);
            const json_value& node = tex_arr[i];
            if (!node.is_object()) {
                return fail(e, mylib::error_code::parse_error, where, "必须是对象");
            }
            gltfTexture tex;
            long long src = -1;
            if (!read_index(node, "source", static_cast<long long>(out.images.size()),
                            -1, false, src, e, where.c_str())) {
                return false;
            }
            tex.image_index = static_cast<int32_t>(src);
            if (!read_str(node, "name", tex.name, e, where.c_str())) {
                return false;
            }
            out.textures.push_back(std::move(tex));
        }
    }

    // ── materials（PBR metallic-roughness 参数 + 纹理引用） ──
    const json_value* mats = nullptr;
    if (!read_arr(root, "materials", &mats, false, e, "root")) {
        return false;
    }
    if (mats) {
        const auto& mat_arr = mats->as_array();
        for (size_t i = 0; i < mat_arr.size(); ++i) {
            const std::string where = at("materials", i);
            const json_value& node = mat_arr[i];
            if (!node.is_object()) {
                return fail(e, mylib::error_code::parse_error, where, "必须是对象");
            }
            gltfMaterial mat;
            if (!read_str(node, "name", mat.name, e, where.c_str())) {
                return false;
            }
            const json_value* pbr = member(node, "pbrMetallicRoughness");
            if (pbr && !pbr->is_object()) {
                return fail(e, mylib::error_code::parse_error,
                            where + ".pbrMetallicRoughness", "必须是对象");
            }
            if (pbr) {
                const std::string pbr_where = where + ".pbrMetallicRoughness";
                if (!read_floats(*pbr, "baseColorFactor", mat.base_color_factor.data(),
                                 4, e, pbr_where.c_str())) {
                    return false;
                }
                double num = 1.0;
                if (!read_num(*pbr, "metallicFactor", 1.0, num, e, pbr_where.c_str())) {
                    return false;
                }
                mat.metallic_factor = static_cast<float>(num);
                if (!read_num(*pbr, "roughnessFactor", 1.0, num, e, pbr_where.c_str())) {
                    return false;
                }
                mat.roughness_factor = static_cast<float>(num);
                if (!read_texture_info(*pbr, "baseColorTexture",
                                       static_cast<long long>(out.textures.size()),
                                       mat.base_color_texture_index, e,
                                       pbr_where.c_str())) {
                    return false;
                }
                if (!read_texture_info(*pbr, "metallicRoughnessTexture",
                                       static_cast<long long>(out.textures.size()),
                                       mat.metallic_roughness_texture_index, e,
                                       pbr_where.c_str())) {
                    return false;
                }
            }
            if (!read_texture_info(node, "normalTexture",
                                   static_cast<long long>(out.textures.size()),
                                   mat.normal_texture_index, e, where.c_str())) {
                return false;
            }
            out.materials.push_back(std::move(mat));
        }
    }

    // ── meshes：每个 primitive 摊平为一条 gltfMesh ──
    const json_value* accs = nullptr;
    if (!read_arr(root, "accessors", &accs, false, e, "root")) {
        return false;
    }
    const json_array empty_accs;
    const json_array& accessors = accs ? accs->as_array() : empty_accs;

    std::vector<long long> prim_start{0};  // glTF mesh i → [prim_start[i], prim_start[i+1])
    const json_value* marr = nullptr;
    if (!read_arr(root, "meshes", &marr, false, e, "root")) {
        return false;
    }
    if (marr) {
        const auto& mesh_arr = marr->as_array();
        for (size_t i = 0; i < mesh_arr.size(); ++i) {
            const std::string mesh_where = at("meshes", i);
            const json_value& node = mesh_arr[i];
            if (!node.is_object()) {
                return fail(e, mylib::error_code::parse_error, mesh_where,
                            "必须是对象");
            }
            std::string mesh_name;
            if (!read_str(node, "name", mesh_name, e, mesh_where.c_str())) {
                return false;
            }
            const json_value* prims = nullptr;
            if (!read_arr(node, "primitives", &prims, true, e, mesh_where.c_str())) {
                return false;
            }
            const auto& prim_arr = prims->as_array();
            if (prim_arr.empty()) {
                return fail(e, mylib::error_code::parse_error,
                            mesh_where + ".primitives", "为空（至少需要 1 个 primitive）");
            }
            for (size_t j = 0; j < prim_arr.size(); ++j) {
                const std::string where =
                    mesh_where + ".primitives[" + std::to_string(j) + "]";
                const json_value& prim = prim_arr[j];
                if (!prim.is_object()) {
                    return fail(e, mylib::error_code::parse_error, where,
                                "必须是对象");
                }
                // Draco：数据被压缩 → r1 无法解码，明确失败
                const json_value* prim_ext = member(prim, "extensions");
                if (prim_ext && prim_ext->is_object() &&
                    member(*prim_ext, "KHR_draco_mesh_compression") != nullptr) {
                    return fail(e, mylib::error_code::unsupported, where,
                                "r1 子集不支持 Draco 网格压缩（KHR_draco_mesh_compression）");
                }
                long long mode = 4;
                if (!read_int(prim, "mode", 0, 7, 4, mode, e, where.c_str())) {
                    return false;
                }
                if (mode != 4) {
                    return fail(e, mylib::error_code::unsupported, where,
                                "r1 子集仅支持 TRIANGLES（mode=4，得到 " +
                                    std::to_string(mode) + "）");
                }

                gltfMesh mesh;
                mesh.name = mesh_name;

                const json_value* attrs = member(prim, "attributes");
                if (!attrs) {
                    return fail(e, mylib::error_code::parse_error,
                                where + ".attributes", "缺失");
                }
                if (!attrs->is_object()) {
                    return fail(e, mylib::error_code::parse_error,
                                where + ".attributes", "必须是对象");
                }
                const long long acc_count = static_cast<long long>(accessors.size());
                long long acc_idx = -1;
                if (!read_index(*attrs, "POSITION", acc_count, -1, true, acc_idx, e,
                                (where + ".attributes").c_str())) {
                    return false;
                }
                if (!read_attr_floats(accessors, views, buffers, acc_idx, 3,
                                      mesh.positions, e,
                                      where + ".attributes.POSITION")) {
                    return false;
                }
                acc_idx = -1;
                if (!read_index(*attrs, "NORMAL", acc_count, -1, false, acc_idx, e,
                                (where + ".attributes").c_str())) {
                    return false;
                }
                const bool has_normals = acc_idx >= 0;
                if (has_normals &&
                    !read_attr_floats(accessors, views, buffers, acc_idx, 3,
                                      mesh.normals, e,
                                      where + ".attributes.NORMAL")) {
                    return false;
                }
                acc_idx = -1;
                if (!read_index(*attrs, "TEXCOORD_0", acc_count, -1, false, acc_idx, e,
                                (where + ".attributes").c_str())) {
                    return false;
                }
                const bool has_uvs = acc_idx >= 0;
                if (has_uvs &&
                    !read_attr_floats(accessors, views, buffers, acc_idx, 2, mesh.uvs,
                                      e, where + ".attributes.TEXCOORD_0")) {
                    return false;
                }

                const size_t vertex_count = mesh.positions.size() / 3;
                if (has_normals && mesh.normals.size() != mesh.positions.size()) {
                    return fail(e, mylib::error_code::parse_error, where,
                                "NORMAL 顶点数与 POSITION 不一致");
                }
                if (has_uvs && mesh.uvs.size() != vertex_count * 2) {
                    return fail(e, mylib::error_code::parse_error, where,
                                "TEXCOORD_0 顶点数与 POSITION 不一致");
                }

                acc_idx = -1;
                if (!read_index(prim, "indices", acc_count, -1, false, acc_idx, e,
                                where.c_str())) {
                    return false;
                }
                if (acc_idx >= 0) {
                    if (!read_indices(accessors, views, buffers, acc_idx, mesh.indices,
                                      e, where + ".indices")) {
                        return false;
                    }
                } else {
                    // 文件未给 indices：按顶点顺序生成 0..n-1（r1 统一索引口径）
                    mesh.indices.resize(vertex_count);
                    for (size_t k = 0; k < vertex_count; ++k) {
                        mesh.indices[k] = static_cast<uint32_t>(k);
                    }
                }
                for (const uint32_t idx : mesh.indices) {
                    if (idx >= vertex_count) {
                        return fail(e, mylib::error_code::parse_error,
                                    where + ".indices",
                                    "索引 " + std::to_string(idx) +
                                        " 越界（顶点数 " +
                                        std::to_string(vertex_count) + "）");
                    }
                }

                long long mat_idx = -1;
                if (!read_index(prim, "material",
                                static_cast<long long>(out.materials.size()), -1, false,
                                mat_idx, e, where.c_str())) {
                    return false;
                }
                mesh.material_index = static_cast<int32_t>(mat_idx);
                out.meshes.push_back(std::move(mesh));
            }
            prim_start.push_back(static_cast<long long>(out.meshes.size()));
        }
    }

    // ── nodes（场景树；矩阵原样或 TRS 合成） ──
    struct raw_node {
        std::string name;
        std::vector<long long> children;
        long long mesh = -1;
        std::array<float, 16> matrix{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    };
    std::vector<raw_node> raws;
    const json_value* narr = nullptr;
    if (!read_arr(root, "nodes", &narr, false, e, "root")) {
        return false;
    }
    if (narr) {
        const auto& node_arr = narr->as_array();
        for (size_t i = 0; i < node_arr.size(); ++i) {
            const std::string where = at("nodes", i);
            const json_value& node = node_arr[i];
            if (!node.is_object()) {
                return fail(e, mylib::error_code::parse_error, where, "必须是对象");
            }
            raw_node r;
            if (!read_str(node, "name", r.name, e, where.c_str())) {
                return false;
            }
            const json_value* kids = nullptr;
            if (!read_arr(node, "children", &kids, false, e, where.c_str())) {
                return false;
            }
            if (kids) {
                const auto& kid_arr = kids->as_array();
                r.children.reserve(kid_arr.size());
                for (size_t k = 0; k < kid_arr.size(); ++k) {
                    const json_value& c = kid_arr[k];
                    if (!c.is_number()) {
                        return fail(e, mylib::error_code::parse_error,
                                    where + ".children[" + std::to_string(k) + "]",
                                    "必须是数字");
                    }
                    const double d = c.as_number();
                    if (!std::isfinite(d) || std::floor(d) != d || d < 0.0) {
                        return fail(e, mylib::error_code::parse_error,
                                    where + ".children[" + std::to_string(k) + "]",
                                    "必须是非负整数");
                    }
                    r.children.push_back(static_cast<long long>(d));
                }
            }
            const json_value* mesh_v = member(node, "mesh");
            if (mesh_v) {
                if (!read_index(node, "mesh",
                                static_cast<long long>(prim_start.size() - 1), -1,
                                false, r.mesh, e, where.c_str())) {
                    return false;
                }
            }
            const json_value* matrix_v = member(node, "matrix");
            if (matrix_v) {
                if (!read_floats(node, "matrix", r.matrix.data(), 16, e,
                                 where.c_str())) {
                    return false;
                }
            } else {
                std::array<float, 3> t{0.0f, 0.0f, 0.0f};
                std::array<float, 4> q{0.0f, 0.0f, 0.0f, 1.0f};
                std::array<float, 3> s{1.0f, 1.0f, 1.0f};
                if (!read_floats(node, "translation", t.data(), 3, e, where.c_str())) {
                    return false;
                }
                if (!read_floats(node, "rotation", q.data(), 4, e, where.c_str())) {
                    return false;
                }
                if (!read_floats(node, "scale", s.data(), 3, e, where.c_str())) {
                    return false;
                }
                r.matrix = compose_trs(t, q, s);
            }
            raws.push_back(std::move(r));
        }
    }

    // 二次校验：children / mesh 下标并摊平 mesh 引用
    const long long node_count = static_cast<long long>(raws.size());
    const long long gltf_mesh_count = static_cast<long long>(prim_start.size()) - 1;
    out.nodes.reserve(raws.size());
    for (size_t i = 0; i < raws.size(); ++i) {
        const std::string where = at("nodes", i);
        gltfNode n;
        n.name = std::move(raws[i].name);
        n.matrix = raws[i].matrix;
        n.children.reserve(raws[i].children.size());
        for (const long long c : raws[i].children) {
            if (c < 0 || c >= node_count) {
                return fail(e, mylib::error_code::parse_error,
                            where + ".children",
                            "子节点下标 " + std::to_string(c) + " 越界（节点数 " +
                                std::to_string(node_count) + "）");
            }
            n.children.push_back(static_cast<int32_t>(c));
        }
        if (raws[i].mesh >= 0) {
            const long long m = raws[i].mesh;
            if (m >= gltf_mesh_count) {
                return fail(e, mylib::error_code::parse_error, where + ".mesh",
                            "mesh 下标 " + std::to_string(m) + " 越界（mesh 数 " +
                                std::to_string(gltf_mesh_count) + "）");
            }
            const long long first = prim_start[static_cast<size_t>(m)];
            const long long last = prim_start[static_cast<size_t>(m) + 1];
            n.meshes.reserve(static_cast<size_t>(last - first));
            for (long long k = first; k < last; ++k) {
                n.meshes.push_back(static_cast<int32_t>(k));
            }
        }
        out.nodes.push_back(std::move(n));
    }

    // ── scenes：默认场景根节点（场景树入口） ──
    const json_value* scenes = nullptr;
    if (!read_arr(root, "scenes", &scenes, false, e, "root")) {
        return false;
    }
    if (scenes) {
        const auto& scene_arr = scenes->as_array();
        if (!scene_arr.empty()) {
            long long sel = -1;
            if (!read_int(root, "scene", 0,
                          static_cast<long long>(scene_arr.size()) - 1, -1, sel, e,
                          "root")) {
                return false;
            }
            if (sel < 0) {
                sel = 0;  // 未显式指定 scene → 取第 0 个（r1 口径）
            }
            const std::string where = at("scenes", sel);
            const json_value& sc = scene_arr[static_cast<size_t>(sel)];
            if (!sc.is_object()) {
                return fail(e, mylib::error_code::parse_error, where, "必须是对象");
            }
            const json_value* roots = nullptr;
            if (!read_arr(sc, "nodes", &roots, false, e, where.c_str())) {
                return false;
            }
            if (roots) {
                const auto& root_arr = roots->as_array();
                out.root_nodes.reserve(root_arr.size());
                for (size_t k = 0; k < root_arr.size(); ++k) {
                    const json_value& c = root_arr[k];
                    if (!c.is_number()) {
                        return fail(e, mylib::error_code::parse_error,
                                    where + ".nodes[" + std::to_string(k) + "]",
                                    "必须是数字");
                    }
                    const double d = c.as_number();
                    if (!std::isfinite(d) || std::floor(d) != d || d < 0.0 ||
                        d >= static_cast<double>(node_count)) {
                        return fail(e, mylib::error_code::parse_error,
                                    where + ".nodes[" + std::to_string(k) + "]",
                                    "根节点下标越界（节点数 " +
                                        std::to_string(node_count) + "）");
                    }
                    out.root_nodes.push_back(static_cast<int32_t>(d));
                }
            }
        }
    }

    return true;
}

// ---------------------------------------------------------------------------
// path → format_ 推断（gltfModel 构造用；手扫扩展名，不经 filesystem/locale）
// ---------------------------------------------------------------------------

modelFormat format_from_path(const std::string& p) {
    const size_t slash = p.find_last_of("/\\");
    const size_t dot = p.find_last_of('.');
    if (dot == std::string::npos || (slash != std::string::npos && dot < slash)) {
        return modelFormat::gltf;  // 无扩展名 → gltf 兜底（本类即 glTF 派生类）
    }
    const std::string ext = p.substr(dot);  // ".glb" / ".gltf" / …
    return from_extension(ext) == modelFormat::glb ? modelFormat::glb
                                                   : modelFormat::gltf;
}

} // anonymous namespace

// ---------------------------------------------------------------------------
// 公开接口
// ---------------------------------------------------------------------------

gltfModel::gltfModel(std::string path, gltfScene scene)
    : model(modelFormat::gltf, std::move(path)), scene_(std::move(scene)) {
    // format_ 由已接管的 path_ 推断（.glb → glb，其余 → gltf）。
    // 注意：不得写成 model(format_from_path(path), std::move(path))——函数
    // 实参求值顺序未指定，先 move 会让推断拿到空串（冒烟实测踩中）。
    format_ = format_from_path(path_);
}

const gltfScene& gltfModel::scene() const noexcept { return scene_; }

size_t gltfModel::byte_size() const noexcept {
    // 计划 §5.4 公式：容器 size()*sizeof（非 capacity）、string 按 size()、
    // 结构体元素逐成员递归（不整块计 sizeof）、行内标量不计。
    size_t total = 0;
    for (const auto& m : scene_.meshes) {
        total += m.name.size();
        total += m.positions.size() * sizeof(float);
        total += m.normals.size() * sizeof(float);
        total += m.uvs.size() * sizeof(float);
        total += m.indices.size() * sizeof(uint32_t);
        // material_index 为行内标量，不计
    }
    for (const auto& m : scene_.materials) {
        total += m.name.size();
        total += m.base_color_factor.size() * sizeof(float);
        // metallic/roughness 因子与纹理下标为行内标量，不计
    }
    for (const auto& n : scene_.nodes) {
        total += n.name.size();
        total += n.children.size() * sizeof(int32_t);
        total += n.meshes.size() * sizeof(int32_t);
        total += n.matrix.size() * sizeof(float);
    }
    for (const auto& t : scene_.textures) {
        total += t.name.size();  // image_index 行内标量，不计
    }
    for (const auto& i : scene_.images) {
        total += i.name.size();
        total += i.uri.size();  // buffer_view 行内标量，不计
    }
    total += scene_.root_nodes.size() * sizeof(int32_t);
    return total;
}

mylib::result<gltfScene> parse_gltf(const std::string& path) {
    using res = mylib::result<gltfScene>;
    if (path.empty()) {
        return res::failure(mylib::error_code::invalid_argument, "模型路径为空");
    }
    try {
        // ① UTF-8 路径 → 宽路径（中文路径安全），经 file 模块读字节
        ::file::sf::path fs_path;
        {
            err_t e;
            if (!to_fs_path(path, fs_path, e, "path")) {
                return res::failure(e.code, e.msg);
            }
        }
        auto bytes = ::file::read_bytes(fs_path);
        if (!bytes.ok()) {
            return res::failure(
                mylib::error_code::io_error,
                "读取模型文件失败：" + path + "（" +
                    ::file::error_message(bytes.error()) + "）");
        }
        std::vector<uint8_t> data = std::move(bytes).value();
        if (data.empty()) {
            return res::failure(mylib::error_code::parse_error,
                                "模型文件为空：" + path);
        }

        // ② 容器分流：'glTF' magic → GLB（JSON/BIN chunk）；否则整文件即 JSON
        std::string json_text;
        std::vector<uint8_t> bin;
        const bool is_glb = data.size() >= 4 && data[0] == 'g' && data[1] == 'l' &&
                            data[2] == 'T' && data[3] == 'F';
        if (is_glb) {
            err_t e;
            if (!split_glb(data, json_text, bin, e)) {
                return res::failure(e.code, e.msg);
            }
        } else {
            size_t begin = 0;
            if (data.size() >= 3 && data[0] == 0xEF && data[1] == 0xBB &&
                data[2] == 0xBF) {
                begin = 3;  // 剥离 UTF-8 BOM
            }
            json_text.assign(reinterpret_cast<const char*>(data.data() + begin),
                             data.size() - begin);
        }

        // ③ JSON 空白裁剪（GLB chunk 按 4 字节补齐空格）
        const auto first = json_text.find_first_not_of(" \t\r\n");
        if (first == std::string::npos) {
            return res::failure(mylib::error_code::parse_error,
                                "JSON 内容为空：" + path);
        }
        const auto last = json_text.find_last_not_of(" \t\r\n");
        json_text = json_text.substr(first, last - first + 1);

        // ④ 装配场景（json_value 的异常在此捕获 → 公开接口不抛异常）
        gltfScene scene;
        err_t e;
        const ::file::sf::path base_dir = fs_path.parent_path();
        if (!build_scene(json_text, is_glb, bin, base_dir, scene, e)) {
            return res::failure(e.code, e.msg);
        }
        return res::success(std::move(scene));
    } catch (const std::exception& ex) {
        return res::failure(mylib::error_code::parse_error,
                            std::string("glTF 解析发生异常：") + ex.what());
    } catch (...) {
        return res::failure(mylib::error_code::parse_error,
                            "glTF 解析发生未知异常");
    }
}

} // namespace engine::asset
