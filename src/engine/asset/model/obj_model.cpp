// ==============================================================================
// engine/asset/model/obj_model.cpp —— engine 自写最小 OBJ 解析器实现
// （engine 模型层 T3 前半）
//
// 落地 include/engine/asset/model/obj_model.h 的设计：
//   · 解析通路：UTF-8 路径经 file 模块宽路径读文本（UTF-8 内容、剥离 BOM）
//     → 逐行处理（去 CR、行内 '#' 注释截断）→ 按指令分派 → 产出 objDocument。
//   · 【r1 支持子集写死】`v` / `vn` / `vt` / `f`（多边形**扇形三角化** +
//     **负索引**按当前表长解析、1 基）+ `mtllib`（文件名列表）/ `usemtl`
//     （材质名去重登记）**名称引用**；**不解析 mtl 内容**（材质留扩展点）。
//     `o`/`g`/`s`/`l`/`p`/`vp` 等其余指令**跳过不报错**（OBJ 宽容惯例）；
//     行尾反斜杠（行续接）r1 不支持 → 明确失败（不静默截断几何）。
//   · 【错误语义】文件读取失败 → io_error（含 not_found 语义，详情进
//     message）；语法损坏（v/vn/vt 数值非法、f 角标为 0/越界、f 不足 3 角、
//     行续接）→ parse_error + **行号定位**。**公开接口不抛异常**（装配过程
//     中的异常在 parse_obj 内捕获转失败值）。T4 分发器按计划 §5.6 映射：
//     文件不存在 → not_found（T4 存在性预检），解析失败 → unavailable。
//   · 【禁止回调 modelDispatcher 公开接口】本 TU 的解析函数由分发器在单
//     mutex **锁内**调用（计划 D9），回调 acquire/release/unload/clear 等
//     公开接口 = 锁内重入死锁（计划 §5.2 第 4 条、§7.6，逐字写死）。
//   · byte_size() 严格按计划 §5.4：vertices 按 size()*sizeof(objVertex)
//     （32 字节 = 8 个 float 的无填充 POD）、indices 按 size()*sizeof(uint32_t)、两个
//     std::string 表按各元素 size() 求和（均非 capacity），不含对象自身
//     开销、指针与对齐填充。
//
// 线程口径：无全局态、无可变静态、无共享可变数据；parse_obj 每次调用独立
//   读文件独立产出，可并发；objModel 实例构造后只读，document()/byte_size()
//   可多线程并发；实例构造/析构由分发器锁内管理（T4）。
// ==============================================================================

#include "engine/asset/model/obj_model.h"

#include "file/file.hpp"

#include <charconv>
#include <cmath>
#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace engine::asset {

namespace {

// ---------------------------------------------------------------------------
// 错误辅助：失败值携带 错误码 + 行号定位（T4 按计划 §5.6 转 unavailable）
// ---------------------------------------------------------------------------

struct err_t {
    mylib::error_code code = mylib::error_code::parse_error;
    std::string msg;
};

bool fail(err_t& e, mylib::error_code code, std::string msg) {
    e.code = code;
    e.msg = std::move(msg);
    return false;
}

// ---------------------------------------------------------------------------
// token 解析（from_chars，无 locale 依赖；前导 '+' 手工剥离）
// ---------------------------------------------------------------------------

bool parse_int_token(std::string_view tok, long long& out) {
    if (tok.empty()) return false;
    if (tok.front() == '+') tok.remove_prefix(1);
    if (tok.empty()) return false;
    long long v = 0;
    const char* const first = tok.data();
    const char* const last = tok.data() + tok.size();
    const auto r = std::from_chars(first, last, v, 10);
    if (r.ec != std::errc() || r.ptr != last) return false;
    out = v;
    return true;
}

bool parse_float_token(std::string_view tok, float& out) {
    if (tok.empty()) return false;
    if (tok.front() == '+') tok.remove_prefix(1);
    if (tok.empty()) return false;
    float v = 0.0f;
    const char* const first = tok.data();
    const char* const last = tok.data() + tok.size();
    const auto r = std::from_chars(first, last, v);
    if (r.ec != std::errc() || r.ptr != last) return false;
    if (!std::isfinite(v)) return false;  // 拒绝 nan/inf（损坏文件）
    out = v;
    return true;
}

/// 按空白切分（空格 / 切表）
std::vector<std::string_view> split_tokens(std::string_view s) {
    std::vector<std::string_view> out;
    size_t i = 0;
    while (i < s.size()) {
        while (i < s.size() && (s[i] == ' ' || s[i] == '\t')) ++i;
        if (i >= s.size()) break;
        const size_t start = i;
        while (i < s.size() && s[i] != ' ' && s[i] != '\t') ++i;
        out.push_back(s.substr(start, i - start));
    }
    return out;
}

std::string line_no_str(size_t line_no) {
    return "第" + std::to_string(line_no) + "行";
}

// ---------------------------------------------------------------------------
// f 角标：v/vt/vn 解析（1 基；负索引 = 相对当前表长；0 非法）
// ---------------------------------------------------------------------------

bool resolve_index(long long raw, size_t table_size, const char* what,
                   size_t line_no, long long& out, std::string& msg) {
    if (raw == 0) {
        msg = line_no_str(line_no) + "：f 的 " + what +
              " 索引为 0（OBJ 索引从 1 开始）";
        return false;
    }
    const long long idx =
        raw > 0 ? raw - 1 : static_cast<long long>(table_size) + raw;
    if (idx < 0 || idx >= static_cast<long long>(table_size)) {
        msg = line_no_str(line_no) + "：f 的 " + what + " 索引 " +
              std::to_string(raw) + " 越界（当前 " + what + " 表 " +
              std::to_string(table_size) + " 个）";
        return false;
    }
    out = idx;
    return true;
}

struct corner_key {
    long long v = -1;
    long long vt = -1;
    long long vn = -1;
    bool operator==(const corner_key& o) const noexcept {
        return v == o.v && vt == o.vt && vn == o.vn;
    }
};

struct corner_key_hash {
    size_t operator()(const corner_key& k) const noexcept {
        uint64_t h = static_cast<uint32_t>(k.v);
        h = h * 0x9E3779B97F4A7C15ull + static_cast<uint32_t>(k.vt + 1);
        h = h * 0x9E3779B97F4A7C15ull + static_cast<uint32_t>(k.vn + 1);
        return static_cast<size_t>(h);
    }
};

/// 解析单个 f 角标（v / v/vt / v//vn / v/vt/vn）
bool parse_corner(std::string_view corner, size_t v_count, size_t vt_count,
                  size_t vn_count, size_t line_no, corner_key& key,
                  std::string& msg) {
    const size_t slash1 = corner.find('/');
    const std::string_view seg0 =
        slash1 == std::string_view::npos ? corner : corner.substr(0, slash1);
    if (seg0.empty()) {
        msg = line_no_str(line_no) + "：f 角标缺少顶点索引（" +
              std::string(corner) + "）";
        return false;
    }
    long long raw = 0;
    if (!parse_int_token(seg0, raw)) {
        msg = line_no_str(line_no) + "：f 顶点索引非法（" + std::string(corner) +
              "）";
        return false;
    }
    if (!resolve_index(raw, v_count, "v", line_no, key.v, msg)) return false;

    if (slash1 == std::string_view::npos) {
        key.vt = -1;
        key.vn = -1;
        return true;
    }
    const size_t slash2 = corner.find('/', slash1 + 1);
    const std::string_view seg1 = slash2 == std::string_view::npos
                                      ? corner.substr(slash1 + 1)
                                      : corner.substr(slash1 + 1,
                                                      slash2 - slash1 - 1);
    key.vt = -1;
    key.vn = -1;
    if (!seg1.empty()) {
        if (!parse_int_token(seg1, raw)) {
            msg = line_no_str(line_no) + "：f UV 索引非法（" +
                  std::string(corner) + "）";
            return false;
        }
        if (!resolve_index(raw, vt_count, "vt", line_no, key.vt, msg)) return false;
    }
    if (slash2 != std::string_view::npos) {
        const std::string_view seg2 = corner.substr(slash2 + 1);
        if (!seg2.empty()) {
            if (!parse_int_token(seg2, raw)) {
                msg = line_no_str(line_no) + "：f 法线索引非法（" +
                      std::string(corner) + "）";
                return false;
            }
            if (!resolve_index(raw, vn_count, "vn", line_no, key.vn, msg))
                return false;
        }
    }
    return true;
}

// ---------------------------------------------------------------------------
// 行解析主体
// ---------------------------------------------------------------------------

bool parse_body(const std::string& text, objDocument& doc, err_t& e) {
    std::vector<std::array<float, 3>> raw_v;
    std::vector<std::array<float, 3>> raw_vn;
    std::vector<std::array<float, 2>> raw_vt;
    std::unordered_map<corner_key, uint32_t, corner_key_hash> dedup;

    size_t line_no = 0;
    size_t pos = 0;
    while (pos <= text.size()) {
        size_t nl = text.find('\n', pos);
        if (nl == std::string::npos) nl = text.size();
        ++line_no;
        std::string_view line(text.data() + pos, nl - pos);
        pos = nl + 1;
        if (!line.empty() && line.back() == '\r') line.remove_suffix(1);

        // 行内 '#' 起注释（截断）
        const size_t hash = line.find('#');
        if (hash != std::string_view::npos) line = line.substr(0, hash);

        // 跳过前导空白，空行直接过
        size_t b = 0;
        while (b < line.size() && (line[b] == ' ' || line[b] == '\t')) ++b;
        line = line.substr(b);
        if (line.empty()) {
            if (pos > text.size()) break;
            continue;
        }

        // 行尾反斜杠 = 行续接：r1 不支持（明确失败，不静默截断几何）
        if (line.back() == '\\') {
            return fail(e, mylib::error_code::parse_error,
                        line_no_str(line_no) +
                            "：r1 子集不支持行续接（行尾反斜杠）");
        }

        const size_t ws = line.find_first_of(" \t");
        const std::string_view directive =
            ws == std::string_view::npos ? line : line.substr(0, ws);
        const std::string_view rest =
            ws == std::string_view::npos ? std::string_view{}
                                         : line.substr(ws + 1);
        const auto args = split_tokens(rest);

        if (directive == "v") {
            if (args.size() < 3) {
                return fail(e, mylib::error_code::parse_error,
                            line_no_str(line_no) +
                                "：v 至少需要 3 个数值（x y z）");
            }
            std::array<float, 3> p{};
            for (size_t k = 0; k < 3; ++k) {
                if (!parse_float_token(args[k], p[k])) {
                    return fail(e, mylib::error_code::parse_error,
                                line_no_str(line_no) + "：v 数值非法（" +
                                    std::string(args[k]) + "）");
                }
            }
            // 第 4 列起（w / 顶点色）按 r1 子集忽略
            raw_v.push_back(p);
        } else if (directive == "vn") {
            if (args.size() < 3) {
                return fail(e, mylib::error_code::parse_error,
                            line_no_str(line_no) +
                                "：vn 至少需要 3 个数值（x y z）");
            }
            std::array<float, 3> n{};
            for (size_t k = 0; k < 3; ++k) {
                if (!parse_float_token(args[k], n[k])) {
                    return fail(e, mylib::error_code::parse_error,
                                line_no_str(line_no) + "：vn 数值非法（" +
                                    std::string(args[k]) + "）");
                }
            }
            raw_vn.push_back(n);
        } else if (directive == "vt") {
            if (args.empty()) {
                return fail(e, mylib::error_code::parse_error,
                            line_no_str(line_no) + "：vt 至少需要 1 个数值（u）");
            }
            std::array<float, 2> t{0.0f, 0.0f};
            if (!parse_float_token(args[0], t[0])) {
                return fail(e, mylib::error_code::parse_error,
                            line_no_str(line_no) + "：vt 数值非法（" +
                                std::string(args[0]) + "）");
            }
            if (args.size() >= 2 && !parse_float_token(args[1], t[1])) {
                return fail(e, mylib::error_code::parse_error,
                            line_no_str(line_no) + "：vt 数值非法（" +
                                std::string(args[1]) + "）");
            }
            // 第 3 列起（w）按 r1 子集忽略
            raw_vt.push_back(t);
        } else if (directive == "f") {
            if (args.size() < 3) {
                return fail(e, mylib::error_code::parse_error,
                            line_no_str(line_no) +
                                "：f 至少需要 3 个角标（多边形才可三角化）");
            }
            std::vector<uint32_t> face;
            face.reserve(args.size());
            std::string msg;
            for (const auto& corner_tok : args) {
                corner_key key;
                if (!parse_corner(corner_tok, raw_v.size(), raw_vt.size(),
                                  raw_vn.size(), line_no, key, msg)) {
                    return fail(e, mylib::error_code::parse_error, msg);
                }
                const auto it = dedup.find(key);
                if (it != dedup.end()) {
                    face.push_back(it->second);
                    continue;
                }
                objVertex v;
                v.position = raw_v[static_cast<size_t>(key.v)];
                if (key.vt >= 0) v.uv = raw_vt[static_cast<size_t>(key.vt)];
                if (key.vn >= 0) v.normal = raw_vn[static_cast<size_t>(key.vn)];
                // 无 vt/vn 的角保持零值（r1 口径：不做 has-flag，见头注）
                const auto idx = static_cast<uint32_t>(doc.vertices.size());
                dedup.emplace(key, idx);
                doc.vertices.push_back(v);
                face.push_back(idx);
            }
            // 扇形三角化：(0, i, i+1)，i = 1..n-2
            for (size_t i = 1; i + 1 < face.size(); ++i) {
                doc.indices.push_back(face[0]);
                doc.indices.push_back(face[i]);
                doc.indices.push_back(face[i + 1]);
            }
        } else if (directive == "mtllib") {
            // 一行可列多个 .mtl 文件名；只登记引用，不读取 mtl 内容
            for (const auto& name : args) {
                doc.material_libs.emplace_back(name);
            }
        } else if (directive == "usemtl") {
            // 材质名可含空格 → 取 rest 全文（去尾部空白）；按首次出现去重
            std::string name(rest);
            while (!name.empty() && (name.back() == ' ' || name.back() == '\t')) {
                name.pop_back();
            }
            if (!name.empty()) {
                bool seen = false;
                for (const auto& known : doc.material_names) {
                    if (known == name) {
                        seen = true;
                        break;
                    }
                }
                if (!seen) doc.material_names.push_back(name);
            }
        } else {
            // o / g / s / l / p / vp 等：r1 子集外指令静默跳过（OBJ 宽容惯例）
        }

        if (pos > text.size()) break;
    }
    return true;
}

} // anonymous namespace

// ---------------------------------------------------------------------------
// 公开接口
// ---------------------------------------------------------------------------

objModel::objModel(std::string path, objDocument doc)
    : model(modelFormat::obj, std::move(path)), document_(std::move(doc)) {}

const objDocument& objModel::document() const noexcept { return document_; }

size_t objModel::byte_size() const noexcept {
    // 计划 §5.4 公式：容器 size()*sizeof（非 capacity）、string 按 size()、
    // 不含对象自身开销/指针/对齐填充。
    size_t total = 0;
    total += document_.vertices.size() * sizeof(objVertex);
    total += document_.indices.size() * sizeof(uint32_t);
    for (const auto& s : document_.material_libs) {
        total += s.size();
    }
    for (const auto& s : document_.material_names) {
        total += s.size();
    }
    return total;
}

mylib::result<objDocument> parse_obj(const std::string& path) {
    using res = mylib::result<objDocument>;
    if (path.empty()) {
        return res::failure(mylib::error_code::invalid_argument, "模型路径为空");
    }
    try {
        // ① UTF-8 路径 → 宽路径（中文路径安全），经 file 模块读 UTF-8 文本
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
        auto text = ::file::read_text(fs_path, ::file::encoding::utf8);
        if (!text.ok()) {
            return res::failure(mylib::error_code::io_error,
                                "读取模型文件失败：" + path + "（" +
                                    ::file::error_message(text.error()) + "）");
        }

        // ② 逐行解析（空文件/纯注释 = 成功的空文档）
        objDocument doc;
        err_t e;
        if (!parse_body(text.value(), doc, e)) {
            return res::failure(e.code, e.msg);
        }
        return res::success(std::move(doc));
    } catch (const std::exception& ex) {
        return res::failure(mylib::error_code::parse_error,
                            std::string("OBJ 解析发生异常：") + ex.what());
    } catch (...) {
        return res::failure(mylib::error_code::parse_error,
                            "OBJ 解析发生未知异常");
    }
}

} // namespace engine::asset
