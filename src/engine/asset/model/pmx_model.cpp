// ==============================================================================
// engine/asset/model/pmx_model.cpp —— engine 自研 PMX 2.0/2.1 解析器实现
// （engine 模型层 T3 后半）
//
// 落地 include/engine/asset/model/pmx_model.h 的设计：
//   · 解析通路：UTF-8 路径经 file 模块宽路径读字节 → 头部校验（magic/
//     版本/globals）→ 依序解析 核心块：模型信息 4 文本 → 顶点（含追加 UV
//     与蒙皮 deform 入库）→ 面 → 纹理表 → 材质 → 产出 pmxDocument；
//     随后解析尾部块（骨骼/IK、morph、显示帧、刚体、关节，2.1 另有软体）
//     ——逐条目按规格读字段入库（P-T1：原「整体跳过只计数」改「解析入库」），
//     偏移推进与跳过版逐字节相同（D1 硬红线，块顺序与门控表达式不动）。
//   · 【布局依据】顶点 deform 之后才是 edge scale（felixjones PMX 2.1 规范
//     gist + 5 个真样本全量走到文件尾 EOF delta=0 双重实测，2026-10-24）；
//     尾部块布局同样经 5 真样本 EOF 验证；软体物理头的 25 字节步进与规范
//     24 字节的差额已按「读同样 n 字节」保留（见 pmxSoftBody 结构注）。
//   · 【宽松校验 + 错误恢复（2026-10-24 用户授权）】可恢复的不规范处打
//     `_war` 警告后**继续加载**：magic 首三字节 "PMX" 而第 4 字节异常、
//     2.x 未知小版本、globals>8、encoding 标志越界（回退 UTF-8）、追加 UV
//     数>4（按实际值推进偏移）、面索引越界（钳 0）、材质纹理引用越界（置
//     -1）、尾部块跳不过去（停走保已解析内容）、文件尾多余字节；
//     **只有完全错误才返回失败**：magic 不是 "PMX"、版本不在 [2,3)、
//     globals<8、索引宽度非 1/2/4、核心块截断/负计数、未知顶点 deform
//     类型（无法推进偏移）。错误详情带**块名 + 偏移定位**。
//   · 【D16 UTF-8】encoding=0（UTF-16LE）→ 手写解码统一转 UTF-8（代理对
//     处理，非法序列 → U+FFFD 计数）；encoding=1 → 原样接管（声明即 UTF-8，
//     不二次校验）；文本长度按字节、奇数长度丢尾字节（偏移仍按声明推进）。
//   · 【D14 目录组】parse_pmx_group 扫描目录**直接子项**（`*.pmx`，扩展名
//     ASCII 大小写不敏感）、按路径字节序升序逐个解析装配；无 .pmx →
//     unavailable；单成员失败 → `_war` 后抛弃继续；全失败 → unavailable。
//   · 【禁止回调 modelDispatcher 公开接口】本 TU 的解析/装配函数由分发器在
//     单 mutex **锁内**调用（计划 D9），回调 acquire/release/unload/clear 等
//     公开接口 = 锁内重入死锁（计划 §5.2 第 4 条、§7.6，逐字写死）。
//   · byte_size() 严格按计划 §5.4：容器 size()*sizeof（非 capacity）、
//     std::string 按 size()、行内标量不计；组 = 成员之和。
//
// 线程口径：无全局态、无可变静态；parse_pmx / parse_pmx_group 每次调用独立
//   读文件独立产出（目录扫描亦无缓存），可并发；pmxModel / pmxGroupModel
//   实例构造后只读，document()/member*()/byte_size() 可多线程并发；实例
//   构造/析构由分发器锁内管理（T4）。
// ==============================================================================

#include "engine/asset/model/pmx_model.h"

#include "file/file.hpp"
#include "message/print.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

namespace engine::asset {

namespace {

static_assert(sizeof(pmxVertex) == 36, "pmxVertex 应为 9 个 float 的无填充 POD（36 字节）");

// P-T1 入库结构的纯值布局钉死（byte_size 按 size()*sizeof 整块计的依据，
// 手册 §5.5 公式与测试金标手算式均引用这些数值——改布局必须同步三处）
static_assert(sizeof(pmxVertexDeform) == 72, "pmxVertexDeform = type1+pad3+bones16+weights16+sdef36");
static_assert(sizeof(pmxBoneIkLink) == 32, "pmxBoneIkLink = bone_index4+limit_flag1+pad3+limits24");
static_assert(sizeof(pmxMorphGroupOffset) == 8, "pmxMorphGroupOffset = index4+influence4");
static_assert(sizeof(pmxMorphVertexOffset) == 16, "pmxMorphVertexOffset = index4+offset12");
static_assert(sizeof(pmxMorphBoneOffset) == 32, "pmxMorphBoneOffset = index4+translation12+rotation16");
static_assert(sizeof(pmxMorphUvOffset) == 20, "pmxMorphUvOffset = index4+offset16");
static_assert(sizeof(pmxMorphMaterialOffset) == 120, "pmxMorphMaterialOffset = index4+op1+pad3+params112");
static_assert(sizeof(pmxMorphImpulseOffset) == 32, "pmxMorphImpulseOffset = index4+flag1+pad3+impulse24");
static_assert(sizeof(pmxDisplayElement) == 8, "pmxDisplayElement = type1+pad3+index4");
static_assert(sizeof(pmxSoftBodyAnchor) == 12, "pmxSoftBodyAnchor = rb4+vertex4+near1+pad3");

// ---------------------------------------------------------------------------
// 错误与警告：失败值携带 错误码 + 块名/偏移定位（T4 按计划 §5.6 转 unavailable）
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

/// 解析笔记：可恢复的不规范处聚合计数，末尾合成若干 `_war` 一次性输出
/// （防病态文件逐条刷屏；上限 16 条明细，超出折叠计数）
struct notes_t {
    std::vector<std::string> msgs;
    size_t suppressed = 0;
    size_t oob_face = 0;       ///< 面索引越界次数（已钳 0）
    size_t oob_tex = 0;        ///< 材质纹理引用越界次数（已置 -1）
    size_t bad_chars = 0;      ///< 字符串非法内容（U+FFFD 替换 / 奇数长度丢尾）
    bool surf_mismatch = false;
    long long surf_sum = 0;
    size_t index_count = 0;
    size_t vertex_count = 0;

    void add(std::string m) {
        if (msgs.size() < 16) {
            msgs.push_back(std::move(m));
        } else {
            ++suppressed;
        }
    }

    /// 汇总计数类警告并全部以 `_war` 输出（宽松恢复授权：警告不阻断加载）
    void finalize() {
        if (oob_face > 0) {
            add("面索引越界 " + std::to_string(oob_face) + " 处（顶点表 " +
                std::to_string(vertex_count) + " 个），已钳制为 0");
        }
        if (oob_tex > 0) {
            add("材质纹理引用越界 " + std::to_string(oob_tex) +
                " 处，已置 -1（无纹理）");
        }
        if (bad_chars > 0) {
            add("字符串非法内容 " + std::to_string(bad_chars) +
                " 处已替换为 U+FFFD（UTF-16 解码）");
        }
        if (surf_mismatch) {
            add("材质面数合计 " + std::to_string(surf_sum) + " 与索引数 " +
                std::to_string(index_count) + " 不一致（元数据警告，不影响加载）");
        }
        for (const auto& m : msgs) {
            print(MES::_war, "<PMX> " + m);
        }
        if (suppressed > 0) {
            print(MES::_war, "<PMX> 另有 " + std::to_string(suppressed) +
                                 " 条警告被省略");
        }
    }
};

// ---------------------------------------------------------------------------
// UTF-16LE → UTF-8（D16：所有字符串统一转 UTF-8；非法序列 → U+FFFD 计数）
// ---------------------------------------------------------------------------

void append_utf8(uint32_t cp, std::string& out) {
    if (cp <= 0x7F) {
        out.push_back(static_cast<char>(cp));
    } else if (cp <= 0x7FF) {
        out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else if (cp <= 0xFFFF) {
        out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else {
        out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    }
}

void utf16le_to_utf8(const uint8_t* p, size_t byte_len, std::string& out,
                     notes_t& notes) {
    if ((byte_len & 1u) != 0) {
        ++notes.bad_chars;  // 奇数长度：丢尾字节（偏移仍按声明推进）
        byte_len &= ~size_t{1};
    }
    const size_t units = byte_len / 2;
    for (size_t i = 0; i < units; ++i) {
        const uint16_t u =
            static_cast<uint16_t>(p[2 * i] | (p[2 * i + 1] << 8));
        uint32_t cp;
        if (u >= 0xD800 && u <= 0xDBFF) {  // 高代理：尝试配对低代理
            if (i + 1 < units) {
                const uint16_t lo = static_cast<uint16_t>(
                    p[2 * (i + 1)] | (p[2 * (i + 1) + 1] << 8));
                if (lo >= 0xDC00 && lo <= 0xDFFF) {
                    cp = 0x10000u + ((static_cast<uint32_t>(u) - 0xD800u) << 10) +
                         (static_cast<uint32_t>(lo) - 0xDC00u);
                    ++i;
                } else {
                    cp = 0xFFFD;
                    ++notes.bad_chars;
                }
            } else {
                cp = 0xFFFD;
                ++notes.bad_chars;
            }
        } else if (u >= 0xDC00 && u <= 0xDFFF) {  // 孤立低代理
            cp = 0xFFFD;
            ++notes.bad_chars;
        } else {
            cp = u;
        }
        append_utf8(cp, out);
    }
}

// ---------------------------------------------------------------------------
// 游标读取：小端手写解码（PMX 恒小端），越界 → 记块名+偏移并置失败
// ---------------------------------------------------------------------------

struct cursor_t {
    const std::vector<uint8_t>& buf;
    notes_t& notes;
    size_t off = 0;
    std::string err;  // 非空 = 读取失败（首个错误保留）

    cursor_t(const std::vector<uint8_t>& b, notes_t& n) : buf(b), notes(n) {}

    bool fail(std::string msg) {
        if (err.empty()) {
            err = std::move(msg);
        }
        return false;
    }

    /// 保证剩余 n 字节（off 恒 ≤ size，故 size-off 不会下溢）
    bool ensure(size_t n, const char* block) {
        if (!err.empty()) return false;
        if (n > buf.size() - off) {
            return fail(std::string(block) + " @偏移 " + std::to_string(off) +
                        "：需要 " + std::to_string(n) + " 字节，仅剩 " +
                        std::to_string(buf.size() - off) +
                        " 字节（文件截断或损坏）");
        }
        return true;
    }

    bool skip(size_t n, const char* block) {
        if (!ensure(n, block)) return false;
        off += n;
        return true;
    }

    bool u8v(uint8_t& v, const char* block) {
        if (!ensure(1, block)) return false;
        v = buf[off++];
        return true;
    }

    bool u16v(uint16_t& v, const char* block) {
        if (!ensure(2, block)) return false;
        v = static_cast<uint16_t>(buf[off] | (buf[off + 1] << 8));
        off += 2;
        return true;
    }

    bool u32v(uint32_t& v, const char* block) {
        if (!ensure(4, block)) return false;
        v = static_cast<uint32_t>(buf[off]) |
            (static_cast<uint32_t>(buf[off + 1]) << 8) |
            (static_cast<uint32_t>(buf[off + 2]) << 16) |
            (static_cast<uint32_t>(buf[off + 3]) << 24);
        off += 4;
        return true;
    }

    bool i32v(int32_t& v, const char* block) {
        uint32_t u = 0;
        if (!u32v(u, block)) return false;
        v = static_cast<int32_t>(u);
        return true;
    }

    bool f32v(float& v, const char* block) {
        uint32_t u = 0;
        if (!u32v(u, block)) return false;
        v = std::bit_cast<float>(u);  // LE 字节 → 数值 u32 → 位型转 float（双端序安全）
        return true;
    }

    /// 读 width(1/2/4) 字节**有符号**索引（纹理/材质等引用，nil = -1；
    /// 面顶点索引无 nil 值、按无符号 idx() 读，负值表现为巨值走越界路径）
    bool sidx(size_t width, int32_t& out, const char* block) {
        switch (width) {
            case 1: {
                uint8_t t = 0;
                if (!u8v(t, block)) return false;
                out = static_cast<int8_t>(t);
                return true;
            }
            case 2: {
                uint16_t t = 0;
                if (!u16v(t, block)) return false;
                out = static_cast<int16_t>(t);
                return true;
            }
            case 4: {
                uint32_t t = 0;
                if (!u32v(t, block)) return false;
                out = static_cast<int32_t>(t);
                return true;
            }
            default: return fail(std::string(block) + "：非法索引宽度");
        }
    }

    /// 读 width(1/2/4) 字节无符号索引（面索引 4 字节按无符号读，负数会表现为
    /// 巨值 → 越界路径统一处理）
    bool idx(size_t width, uint32_t& out, const char* block) {
        switch (width) {
            case 1: {
                uint8_t t = 0;
                if (!u8v(t, block)) return false;
                out = t;
                return true;
            }
            case 2: {
                uint16_t t = 0;
                if (!u16v(t, block)) return false;
                out = t;
                return true;
            }
            case 4: return u32v(out, block);
            default: return fail(std::string(block) + "：非法索引宽度");
        }
    }

    /// 读文本块（int32 字节长 + 原始字节）→ UTF-8；utf16=按 encoding 标志解码
    bool text(bool utf16, std::string& out, const char* block) {
        int32_t len = 0;
        if (!i32v(len, block)) return false;
        if (len < 0) {
            return fail(std::string(block) + " @偏移 " + std::to_string(off) +
                        "：文本长度为负（" + std::to_string(len) + "）");
        }
        if (static_cast<size_t>(len) > buf.size() - off) {
            return fail(std::string(block) + " @偏移 " + std::to_string(off) +
                        "：文本需 " + std::to_string(len) + " 字节，仅剩 " +
                        std::to_string(buf.size() - off) + " 字节（截断）");
        }
        const uint8_t* p = buf.data() + off;
        off += static_cast<size_t>(len);
        out.clear();
        if (!utf16) {
            out.assign(reinterpret_cast<const char*>(p),
                       static_cast<size_t>(len));  // 声明即 UTF-8，原样接管
        } else {
            utf16le_to_utf8(p, static_cast<size_t>(len), out, notes);
        }
        return true;
    }
};

// ---------------------------------------------------------------------------
// 头部信息（核心块与尾部块共享）
// ---------------------------------------------------------------------------

struct hdr_t {
    float version = 2.0f;
    bool utf16 = false;   ///< encoding 标志：true=UTF-16LE，false=UTF-8
    int adduv = 0;        ///< 每顶点追加 vec4 组数（可 >4，按实际值推进偏移）
    size_t vidx = 1;      ///< 面索引宽度
    size_t tidx = 1;      ///< 纹理索引宽度
    size_t midx = 1;      ///< 材质索引宽度
    size_t bidx = 1;      ///< 骨骼索引宽度
    size_t moidx = 1;     ///< morph 索引宽度
    size_t rbidx = 1;     ///< 刚体索引宽度
};

bool valid_index_width(uint32_t w) { return w == 1 || w == 2 || w == 4; }

std::string hex4(const std::vector<uint8_t>& d) {
    static const char* digits = "0123456789ABCDEF";
    std::string s = "0x";
    for (size_t i = 0; i < 4 && i < d.size(); ++i) {
        if (i) s += ' ';
        s += digits[d[i] >> 4];
        s += digits[d[i] & 0xF];
    }
    return s;
}

// ---------------------------------------------------------------------------
// 核心块解析（头/模型信息/顶点/面/纹理/材质）——失败 = 完全错误
// ---------------------------------------------------------------------------

bool parse_core(const std::vector<uint8_t>& data, pmxDocument& doc,
                hdr_t& hi, cursor_t& c, notes_t& notes, err_t& e) {
    // ① magic：首三字节必须 "PMX"（否则不是 PMX 文件 = 完全错误）；
    //    第 4 字节非空格 → 宽松恢复（_war 继续）
    if (data.size() < 13) {
        return fail(e, mylib::error_code::parse_error,
                    "文件过小（" + std::to_string(data.size()) +
                        " 字节），不足 PMX 头部");
    }
    if (!(data[0] == 'P' && data[1] == 'M' && data[2] == 'X')) {
        return fail(e, mylib::error_code::parse_error,
                    "不是 PMX 文件：magic 不匹配（前 4 字节 " + hex4(data) + "）");
    }
    if (data[3] != ' ') {
        notes.add("magic 第 4 字节非空格（" + hex4(data) +
                  "），按 PMX 继续解析");
    }
    c.off = 4;

    // ② 版本：必须是 [2,3) 的 float；恰好 2.0/2.1 之外的小版本宽松继续
    if (!c.f32v(hi.version, "版本字段")) {
        return fail(e, mylib::error_code::parse_error, c.err);
    }
    if (!std::isfinite(hi.version)) {
        return fail(e, mylib::error_code::parse_error,
                    "版本字段损坏（非有限数）@偏移 4");
    }
    if (hi.version < 2.0f || hi.version >= 3.0f) {
        return fail(e, mylib::error_code::unsupported,
                    "不支持的 PMX 版本 " + std::to_string(hi.version) +
                        "（支持 2.0 / 2.1）");
    }
    if (!(hi.version == 2.0f || hi.version == 2.1f)) {
        notes.add("未知 PMX 小版本 " + std::to_string(hi.version) +
                  "，按 2.x 布局继续");
    }
    doc.version = hi.version;

    // ③ globals：≥8 才能确定索引宽度（<8 = 完全错误）；>8 宽松忽略多出部分
    uint8_t gcount = 0;
    if (!c.u8v(gcount, "globals 长度")) {
        return fail(e, mylib::error_code::parse_error, c.err);
    }
    if (gcount < 8) {
        return fail(e, mylib::error_code::parse_error,
                    "globals 仅 " + std::to_string(gcount) +
                        " 字节（需 ≥8，索引宽度未知）");
    }
    if (gcount > 8) {
        notes.add("globals 为 " + std::to_string(gcount) +
                  " 字节（标准 8），多出部分忽略");
    }
    uint8_t g[8] = {0};
    for (int i = 0; i < gcount; ++i) {
        uint8_t t = 0;
        if (!c.u8v(t, "globals")) {
            return fail(e, mylib::error_code::parse_error, c.err);
        }
        if (i < 8) g[i] = t;
    }
    // encoding：0=UTF-16LE、1=UTF-8；越界 → 宽松回退 UTF-8（仅影响字符串
    // 内容解码，文本长度按字节与编码无关，结构不受影响）
    if (g[0] != 0 && g[0] != 1) {
        notes.add("encoding 标志 " + std::to_string(g[0]) +
                  " 非法（0=UTF-16LE / 1=UTF-8），按 UTF-8 处理");
        g[0] = 1;
    }
    hi.utf16 = (g[0] == 0);
    hi.adduv = g[1];
    if (hi.adduv > 4) {
        notes.add("追加 UV 数 " + std::to_string(hi.adduv) +
                  " 超出规范 0..4，按实际值推进顶点偏移");
    }
    doc.add_uv_count = hi.adduv;  // 每顶点追加 vec4 组数（P-T1：随扁平 add_uv 一并入库）
    hi.vidx = g[2];
    hi.tidx = g[3];
    hi.midx = g[4];
    hi.bidx = g[5];
    hi.moidx = g[6];
    hi.rbidx = g[7];
    if (!valid_index_width(hi.vidx) || !valid_index_width(hi.tidx) ||
        !valid_index_width(hi.midx) || !valid_index_width(hi.bidx) ||
        !valid_index_width(hi.moidx) || !valid_index_width(hi.rbidx)) {
        return fail(e, mylib::error_code::parse_error,
                    "索引宽度非法（vertex=" + std::to_string(hi.vidx) +
                        " texture=" + std::to_string(hi.tidx) +
                        " material=" + std::to_string(hi.midx) +
                        " bone=" + std::to_string(hi.bidx) +
                        " morph=" + std::to_string(hi.moidx) +
                        " rigid=" + std::to_string(hi.rbidx) + "，需 1/2/4）");
    }

    // ④ 模型信息 4 文本（名 local/universal、注释 local/universal）
    if (!c.text(hi.utf16, doc.name, "模型名(local)") ||
        !c.text(hi.utf16, doc.name_en, "模型名(universal)") ||
        !c.text(hi.utf16, doc.comment, "注释(local)") ||
        !c.text(hi.utf16, doc.comment_en, "注释(universal)")) {
        return fail(e, mylib::error_code::parse_error, c.err);
    }

    // ⑤ 顶点块：先用最小步长预检截断（同时保证 reserve 有界），再逐条解析
    int32_t vcount = 0;
    if (!c.i32v(vcount, "顶点计数")) {
        return fail(e, mylib::error_code::parse_error, c.err);
    }
    if (vcount < 0) {
        return fail(e, mylib::error_code::parse_error,
                    "顶点计数为负（" + std::to_string(vcount) + "）");
    }
    const size_t min_stride = 38u + static_cast<size_t>(hi.adduv) * 16u;
    if (static_cast<size_t>(vcount) > (data.size() - c.off) / min_stride) {
        return fail(e, mylib::error_code::parse_error,
                    "顶点块截断：声明 " + std::to_string(vcount) +
                        " 个顶点，剩余空间不足 @偏移 " + std::to_string(c.off));
    }
    doc.vertices.reserve(static_cast<size_t>(vcount));
    doc.vertex_deforms.reserve(static_cast<size_t>(vcount));
    if (hi.adduv > 0) {
        // 最小步长预检已保证 vcount×adduv×16 ≤ 剩余字节 ⇒ reserve 有界
        doc.add_uv.reserve(static_cast<size_t>(vcount) *
                           static_cast<size_t>(hi.adduv) * 4u);
    }
    notes.vertex_count = static_cast<size_t>(vcount);
    for (int32_t i = 0; i < vcount; ++i) {
        const char* blk = "顶点";
        pmxVertex v;
        if (!c.f32v(v.position[0], blk) || !c.f32v(v.position[1], blk) ||
            !c.f32v(v.position[2], blk) || !c.f32v(v.normal[0], blk) ||
            !c.f32v(v.normal[1], blk) || !c.f32v(v.normal[2], blk) ||
            !c.f32v(v.uv[0], blk) || !c.f32v(v.uv[1], blk)) {
            return fail(e, mylib::error_code::parse_error, c.err);
        }
        // ① 追加 UV（每顶点 adduv 组 vec4 = adduv×16 字节）：P-T1 由 skip 改为
        //    逐 float 读入扁平容器（顶点序；步进字节数与原 skip 完全一致）
        for (int k = 0; k < hi.adduv; ++k) {
            for (int t = 0; t < 4; ++t) {
                float f = 0.0f;
                if (!c.f32v(f, blk)) {
                    return fail(e, mylib::error_code::parse_error, c.err);
                }
                doc.add_uv.push_back(f);
            }
        }
        uint8_t deform = 0;
        if (!c.u8v(deform, blk)) {
            return fail(e, mylib::error_code::parse_error, c.err);
        }
        // ② 蒙皮 deform（BDEF1/2/4、SDEF、QDEF）：P-T1 由按宽跳过改为读字段
        //    入平行数组 vertex_deforms（D2：pmxVertex 保持 36 字节不动）；
        //    各分支读取的字节数与原 skip 完全一致（D1 步进红线）。
        pmxVertexDeform vd;
        vd.type = deform;
        bool ok = true;
        switch (deform) {
            case 0:  // BDEF1：1 个骨骼索引；权重语义恒 1.0（文件不存权重）
                ok = c.sidx(hi.bidx, vd.bones[0], "deform(BDEF1)");
                vd.weights[0] = 1.0f;
                break;
            case 1:  // BDEF2：2 索引 + bone1 权重（bone2 = 1 - w 由消费方推）
                ok = c.sidx(hi.bidx, vd.bones[0], "deform(BDEF2)") &&
                     c.sidx(hi.bidx, vd.bones[1], "deform(BDEF2)") &&
                     c.f32v(vd.weights[0], "deform(BDEF2)");
                break;
            case 2:  // BDEF4：4 索引 + 4 权重
                ok = c.sidx(hi.bidx, vd.bones[0], "deform(BDEF4)") &&
                     c.sidx(hi.bidx, vd.bones[1], "deform(BDEF4)") &&
                     c.sidx(hi.bidx, vd.bones[2], "deform(BDEF4)") &&
                     c.sidx(hi.bidx, vd.bones[3], "deform(BDEF4)") &&
                     c.f32v(vd.weights[0], "deform(BDEF4)") &&
                     c.f32v(vd.weights[1], "deform(BDEF4)") &&
                     c.f32v(vd.weights[2], "deform(BDEF4)") &&
                     c.f32v(vd.weights[3], "deform(BDEF4)");
                break;
            case 3:  // SDEF：2 索引 + 权重 + C/R0/R1（3×vec3 = 9 float）
                ok = c.sidx(hi.bidx, vd.bones[0], "deform(SDEF)") &&
                     c.sidx(hi.bidx, vd.bones[1], "deform(SDEF)") &&
                     c.f32v(vd.weights[0], "deform(SDEF)") &&
                     c.f32v(vd.sdef_c[0], "deform(SDEF)") &&
                     c.f32v(vd.sdef_c[1], "deform(SDEF)") &&
                     c.f32v(vd.sdef_c[2], "deform(SDEF)") &&
                     c.f32v(vd.sdef_r0[0], "deform(SDEF)") &&
                     c.f32v(vd.sdef_r0[1], "deform(SDEF)") &&
                     c.f32v(vd.sdef_r0[2], "deform(SDEF)") &&
                     c.f32v(vd.sdef_r1[0], "deform(SDEF)") &&
                     c.f32v(vd.sdef_r1[1], "deform(SDEF)") &&
                     c.f32v(vd.sdef_r1[2], "deform(SDEF)");
                break;
            case 4:  // QDEF（2.1）：布局与 BDEF4 相同（双四元数混合）
                ok = c.sidx(hi.bidx, vd.bones[0], "deform(QDEF)") &&
                     c.sidx(hi.bidx, vd.bones[1], "deform(QDEF)") &&
                     c.sidx(hi.bidx, vd.bones[2], "deform(QDEF)") &&
                     c.sidx(hi.bidx, vd.bones[3], "deform(QDEF)") &&
                     c.f32v(vd.weights[0], "deform(QDEF)") &&
                     c.f32v(vd.weights[1], "deform(QDEF)") &&
                     c.f32v(vd.weights[2], "deform(QDEF)") &&
                     c.f32v(vd.weights[3], "deform(QDEF)");
                break;
            default:
                return fail(e, mylib::error_code::parse_error,
                            "顶点 " + std::to_string(i) + "：未知变形类型 " +
                                std::to_string(deform) +
                                "（无法推进偏移）@偏移 " +
                                std::to_string(c.off));
        }
        if (!ok) {
            return fail(e, mylib::error_code::parse_error, c.err);
        }
        if (!c.f32v(v.edge_scale, blk)) {  // edge scale 在 deform 之后（实测）
            return fail(e, mylib::error_code::parse_error, c.err);
        }
        doc.vertices.push_back(v);
        doc.vertex_deforms.push_back(vd);
    }

    // ⑥ 面块：vidx 宽度索引 → uint32；越界钳 0（宽松恢复，保索引流与材质
    //    面数分段一致）；非 3 倍数保留原样 + 警告
    int32_t fcount = 0;
    if (!c.i32v(fcount, "面计数")) {
        return fail(e, mylib::error_code::parse_error, c.err);
    }
    if (fcount < 0) {
        return fail(e, mylib::error_code::parse_error,
                    "面计数为负（" + std::to_string(fcount) + "）");
    }
    if (static_cast<size_t>(fcount) > (data.size() - c.off) / hi.vidx) {
        return fail(e, mylib::error_code::parse_error,
                    "面块截断：声明 " + std::to_string(fcount) +
                        " 个索引，剩余空间不足 @偏移 " + std::to_string(c.off));
    }
    doc.indices.reserve(static_cast<size_t>(fcount));
    notes.index_count = static_cast<size_t>(fcount);
    const uint32_t vlimit = static_cast<uint32_t>(vcount);
    for (int32_t i = 0; i < fcount; ++i) {
        uint32_t vi = 0;
        if (!c.idx(hi.vidx, vi, "面索引")) {
            return fail(e, mylib::error_code::parse_error, c.err);
        }
        if (vi >= vlimit) {
            ++notes.oob_face;
            vi = 0;
        }
        doc.indices.push_back(vi);
    }
    if ((static_cast<size_t>(fcount) % 3u) != 0u) {
        notes.add("面索引数 " + std::to_string(fcount) +
                  " 不是 3 的倍数，多余索引保留原样");
    }

    // ⑦ 纹理表（每项 ≥4 字节长度前缀，预检防巨值 reserve）
    int32_t tcount = 0;
    if (!c.i32v(tcount, "纹理计数")) {
        return fail(e, mylib::error_code::parse_error, c.err);
    }
    if (tcount < 0) {
        return fail(e, mylib::error_code::parse_error,
                    "纹理计数为负（" + std::to_string(tcount) + "）");
    }
    if (static_cast<size_t>(tcount) > (data.size() - c.off) / 4) {
        return fail(e, mylib::error_code::parse_error,
                    "纹理块截断：声明 " + std::to_string(tcount) +
                        " 条，剩余空间不足 @偏移 " + std::to_string(c.off));
    }
    doc.textures.reserve(static_cast<size_t>(tcount));
    for (int32_t i = 0; i < tcount; ++i) {
        std::string tex;
        if (!c.text(hi.utf16, tex, "纹理路径")) {
            return fail(e, mylib::error_code::parse_error, c.err);
        }
        doc.textures.push_back(std::move(tex));
    }

    // ⑧ 材质块（每项最小 86 字节，预检防巨值 reserve）
    int32_t mcount = 0;
    if (!c.i32v(mcount, "材质计数")) {
        return fail(e, mylib::error_code::parse_error, c.err);
    }
    if (mcount < 0) {
        return fail(e, mylib::error_code::parse_error,
                    "材质计数为负（" + std::to_string(mcount) + "）");
    }
    if (static_cast<size_t>(mcount) > (data.size() - c.off) / 86) {
        return fail(e, mylib::error_code::parse_error,
                    "材质块截断：声明 " + std::to_string(mcount) +
                        " 个，剩余空间不足 @偏移 " + std::to_string(c.off));
    }
    doc.materials.reserve(static_cast<size_t>(mcount));
    const auto tex_limit = static_cast<int32_t>(doc.textures.size());
    for (int32_t i = 0; i < mcount; ++i) {
        const std::string loc = "材质[" + std::to_string(i) + "]";
        pmxMaterial m;
        if (!c.text(hi.utf16, m.name, loc.c_str()) ||
            !c.text(hi.utf16, m.name_en, loc.c_str()) ||
            !c.f32v(m.diffuse[0], loc.c_str()) ||
            !c.f32v(m.diffuse[1], loc.c_str()) ||
            !c.f32v(m.diffuse[2], loc.c_str()) ||
            !c.f32v(m.diffuse[3], loc.c_str()) ||
            !c.f32v(m.specular[0], loc.c_str()) ||
            !c.f32v(m.specular[1], loc.c_str()) ||
            !c.f32v(m.specular[2], loc.c_str()) ||
            !c.f32v(m.specular_strength, loc.c_str()) ||
            !c.f32v(m.ambient[0], loc.c_str()) ||
            !c.f32v(m.ambient[1], loc.c_str()) ||
            !c.f32v(m.ambient[2], loc.c_str()) ||
            !c.u8v(m.flags, loc.c_str()) ||
            !c.f32v(m.edge_color[0], loc.c_str()) ||
            !c.f32v(m.edge_color[1], loc.c_str()) ||
            !c.f32v(m.edge_color[2], loc.c_str()) ||
            !c.f32v(m.edge_color[3], loc.c_str()) ||
            !c.f32v(m.edge_scale, loc.c_str())) {
            return fail(e, mylib::error_code::parse_error, c.err);
        }
        int32_t ref = 0;
        if (!c.sidx(hi.tidx, ref, loc.c_str())) {
            return fail(e, mylib::error_code::parse_error, c.err);
        }
        m.texture_index = ref;
        if (!c.sidx(hi.tidx, ref, loc.c_str())) {
            return fail(e, mylib::error_code::parse_error, c.err);
        }
        m.sphere_index = ref;
        if (!c.u8v(m.sphere_mode, loc.c_str())) {
            return fail(e, mylib::error_code::parse_error, c.err);
        }
        if (!c.u8v(m.toon_flag, loc.c_str())) {
            return fail(e, mylib::error_code::parse_error, c.err);
        }
        if (m.toon_flag == 0) {  // 引用纹理表
            if (!c.sidx(hi.tidx, ref, loc.c_str())) {
                return fail(e, mylib::error_code::parse_error, c.err);
            }
            m.toon_index = ref;
        } else {  // 内置卡通 0..9
            uint8_t tb = 0;
            if (!c.u8v(tb, loc.c_str())) {
                return fail(e, mylib::error_code::parse_error, c.err);
            }
            m.toon_index = tb;
        }
        if (!c.text(hi.utf16, m.meta, loc.c_str())) {
            return fail(e, mylib::error_code::parse_error, c.err);
        }
        if (!c.i32v(m.surface_count, loc.c_str())) {
            return fail(e, mylib::error_code::parse_error, c.err);
        }
        if (m.surface_count < 0) {
            notes.add(loc + "：面数为负（" +
                      std::to_string(m.surface_count) + "），按 0 处理");
            m.surface_count = 0;
        }
        // 引用越界 → 宽松恢复置 -1（不影响结构，仅元数据）
        auto sanitize = [&](int32_t& v) {
            if (v < -1 || v >= tex_limit) {
                ++notes.oob_tex;
                v = -1;
            }
        };
        sanitize(m.texture_index);
        sanitize(m.sphere_index);
        if (m.toon_flag == 0) sanitize(m.toon_index);
        notes.surf_sum += m.surface_count;
        doc.materials.push_back(std::move(m));
    }
    if (notes.surf_sum != static_cast<long long>(doc.indices.size())) {
        notes.surf_mismatch = true;
    }
    return true;
}

// ---------------------------------------------------------------------------
// 尾部块解析入库（骨骼/IK、morph、显示帧、刚体、关节[/软体]）：P-T1 由
// 「跳过只计数」改为「读字段入库」，块顺序、门控表达式与偏移推进逐字节
// 不变（D1 硬红线：只把 c.skip(n) 换成读同样 n 字节的字段）。布局经
// mmd-parser（three.js MMDLoader 引用的权威实现）仲裁 + 5 真样本全量走到
// EOF delta=0 双重验证；外部父 (bit13) 为 uint32 key 而非骨骼索引
// （mmd-parser key: getUint32() 仲裁，5 样本均无 bit13 覆盖）。任何失败
// → cursor.err 置位，由调用方转 _war 并停走（保已解析内容），不判
// 失败（D5 失败语义不变）；*_count 随入库同步更新，恒 == 容器 size()。
// ---------------------------------------------------------------------------

void parse_tail_blocks(cursor_t& c, pmxDocument& doc, const hdr_t& hi) {
    // ── 骨骼块（含 IK）──
    int32_t n = 0;
    if (!c.i32v(n, "骨骼计数")) return;
    if (n < 0) {
        c.fail("骨骼计数为负（" + std::to_string(n) + "）");
        return;
    }
    for (int32_t i = 0; i < n; ++i) {
        pmxBone b;
        if (!c.text(hi.utf16, b.name, "骨骼名(local)") ||
            !c.text(hi.utf16, b.name_en, "骨骼名(universal)") ||
            !c.f32v(b.position[0], "骨骼位置") ||
            !c.f32v(b.position[1], "骨骼位置") ||
            !c.f32v(b.position[2], "骨骼位置") ||
            !c.sidx(hi.bidx, b.parent_index, "骨骼父索引") ||
            !c.i32v(b.layer, "骨骼变形层级")) {
            return;
        }
        uint16_t fl = 0;
        if (!c.u16v(fl, "骨骼标志")) return;
        b.flags = fl;
        if (fl & 0x0001) {  // 尾接点为骨骼索引
            if (!c.sidx(hi.bidx, b.tail_bone_index, "骨骼尾索引")) return;
        } else {
            if (!c.f32v(b.tail_offset[0], "骨骼尾向量") ||
                !c.f32v(b.tail_offset[1], "骨骼尾向量") ||
                !c.f32v(b.tail_offset[2], "骨骼尾向量")) {
                return;
            }
        }
        if (fl & 0x0300) {  // 继承（回转/移动任一标志置位 → 单个继承块）
            if (!c.sidx(hi.bidx, b.inherit_parent_index, "骨骼继承父") ||
                !c.f32v(b.inherit_influence, "骨骼继承影响率")) {
                return;
            }
        }
        if ((fl & 0x0400) != 0 &&
            (!c.f32v(b.fixed_axis[0], "骨骼固定轴") ||
             !c.f32v(b.fixed_axis[1], "骨骼固定轴") ||
             !c.f32v(b.fixed_axis[2], "骨骼固定轴"))) {
            return;
        }
        if ((fl & 0x0800) != 0 &&
            (!c.f32v(b.local_axis_x[0], "骨骼局部坐标轴") ||
             !c.f32v(b.local_axis_x[1], "骨骼局部坐标轴") ||
             !c.f32v(b.local_axis_x[2], "骨骼局部坐标轴") ||
             !c.f32v(b.local_axis_z[0], "骨骼局部坐标轴") ||
             !c.f32v(b.local_axis_z[1], "骨骼局部坐标轴") ||
             !c.f32v(b.local_axis_z[2], "骨骼局部坐标轴"))) {
            return;
        }
        if ((fl & 0x2000) != 0 &&
            !c.u32v(b.external_parent_key,
                    "骨骼外部父key(uint32)")) {  // mmd-parser 仲裁：4 字节键
            return;
        }
        if (fl & 0x0020) {  // IK：目标 + 循环 + 角度 + 链表
            if (!c.sidx(hi.bidx, b.ik.target_index, "IK目标") ||
                !c.i32v(b.ik.loop_count, "IK循环次数") ||
                !c.f32v(b.ik.limit_radian, "IK限制角度")) {
                return;
            }
            int32_t lc = 0;
            if (!c.i32v(lc, "IK链数")) return;
            if (lc < 0) {
                c.fail("IK 链数为负（" + std::to_string(lc) + "）");
                return;
            }
            for (int32_t k = 0; k < lc; ++k) {
                pmxBoneIkLink lk;
                if (!c.sidx(hi.bidx, lk.bone_index, "IK链骨骼")) return;
                if (!c.u8v(lk.limit_flag, "IK链角度限制标志")) return;
                if (lk.limit_flag == 1) {
                    for (int m = 0; m < 6; ++m) {
                        if (!c.f32v(lk.limits[static_cast<size_t>(m)],
                                    "IK链角度上下限")) {
                            return;
                        }
                    }
                }
                b.ik.links.push_back(std::move(lk));
            }
        }
        const bool has_ik = (fl & 0x0020) != 0;
        doc.bones.push_back(std::move(b));
        doc.bone_count = static_cast<uint32_t>(doc.bones.size());
        if (has_ik) ++doc.ik_bone_count;
    }

    // ── morph 块（11 种类型按偏移表步进；偏移随类型入库，门控/步进不变）──
    if (!c.i32v(n, "morph计数")) return;
    if (n < 0) {
        c.fail("morph 计数为负（" + std::to_string(n) + "）");
        return;
    }
    for (int32_t i = 0; i < n; ++i) {
        pmxMorph m;
        if (!c.text(hi.utf16, m.name, "morph名(local)") ||
            !c.text(hi.utf16, m.name_en, "morph名(universal)")) {
            return;
        }
        if (!c.u8v(m.panel, "morph面板") || !c.u8v(m.type, "morph类型")) return;
        int32_t oc = 0;
        if (!c.i32v(oc, "morph偏移数")) return;
        if (oc < 0) {
            c.fail("morph 偏移数为负（" + std::to_string(oc) + "）");
            return;
        }
        // 门控与 r1 逐字对齐：偏移数为 0 时不进入类型分派（原版循环体不执行
        // ⇒ 未知类型 + 0 偏移同样静默通过，失败语义不变）
        bool ok = true;
        if (oc > 0) switch (m.type) {
            case 0:    // group
            case 9: {  // flip (2.1)
                for (int32_t k = 0; k < oc && ok; ++k) {
                    pmxMorphGroupOffset o;
                    ok = c.sidx(hi.moidx, o.morph_index, "morph引用") &&
                         c.f32v(o.influence, "morph权重");
                    if (ok) m.group_offsets.push_back(o);
                }
                break;
            }
            case 1: {  // vertex
                for (int32_t k = 0; k < oc && ok; ++k) {
                    pmxMorphVertexOffset o;
                    ok = c.idx(hi.vidx, o.vertex_index, "morph顶点索引") &&
                         c.f32v(o.offset[0], "morph顶点位移") &&
                         c.f32v(o.offset[1], "morph顶点位移") &&
                         c.f32v(o.offset[2], "morph顶点位移");
                    if (ok) m.vertex_offsets.push_back(o);
                }
                break;
            }
            case 2: {  // bone（平移 vec3 + 旋转 vec4 = 28 字节）
                for (int32_t k = 0; k < oc && ok; ++k) {
                    pmxMorphBoneOffset o;
                    ok = c.sidx(hi.bidx, o.bone_index, "morph骨骼索引") &&
                         c.f32v(o.translation[0], "morph骨骼变换") &&
                         c.f32v(o.translation[1], "morph骨骼变换") &&
                         c.f32v(o.translation[2], "morph骨骼变换") &&
                         c.f32v(o.rotation[0], "morph骨骼变换") &&
                         c.f32v(o.rotation[1], "morph骨骼变换") &&
                         c.f32v(o.rotation[2], "morph骨骼变换") &&
                         c.f32v(o.rotation[3], "morph骨骼变换");
                    if (ok) m.bone_offsets.push_back(o);
                }
                break;
            }
            case 3:
            case 4:
            case 5:
            case 6:
            case 7: {  // UV / UV ext 1..4（顶点下标 + vec4 = 20 字节）
                for (int32_t k = 0; k < oc && ok; ++k) {
                    pmxMorphUvOffset o;
                    ok = c.idx(hi.vidx, o.vertex_index, "morphUV顶点索引") &&
                         c.f32v(o.offset[0], "morphUV偏移") &&
                         c.f32v(o.offset[1], "morphUV偏移") &&
                         c.f32v(o.offset[2], "morphUV偏移") &&
                         c.f32v(o.offset[3], "morphUV偏移");
                    if (ok) m.uv_offsets.push_back(o);
                }
                break;
            }
            case 8: {  // material：索引 + op 字节 + 112 字节参数（D7 原样入库）
                for (int32_t k = 0; k < oc && ok; ++k) {
                    pmxMorphMaterialOffset o;
                    ok = c.sidx(hi.midx, o.material_index, "morph材质索引") &&
                         c.u8v(o.op, "morph材质参数");
                    for (int t = 0; t < 28 && ok; ++t) {
                        ok = c.f32v(o.params[static_cast<size_t>(t)],
                                    "morph材质参数");
                    }
                    if (ok) m.material_offsets.push_back(o);
                }
                break;
            }
            case 10: {  // impulse (2.1)：刚体索引 + 局部标志 + 2×vec3 = 25 字节
                for (int32_t k = 0; k < oc && ok; ++k) {
                    pmxMorphImpulseOffset o;
                    ok = c.sidx(hi.rbidx, o.rigid_body_index,
                                "morph冲量刚体索引") &&
                         c.u8v(o.local_flag, "morph冲量参数");
                    for (int t = 0; t < 6 && ok; ++t) {
                        ok = c.f32v(o.impulse[static_cast<size_t>(t)],
                                    "morph冲量参数");
                    }
                    if (ok) m.impulse_offsets.push_back(o);
                }
                break;
            }
            default:
                c.fail("morph " + std::to_string(i) + "：未知类型 " +
                       std::to_string(m.type) + "（无法推进偏移）@偏移 " +
                       std::to_string(c.off));
                return;
        }
        if (!ok) return;
        doc.morphs.push_back(std::move(m));
        doc.morph_count = static_cast<uint32_t>(doc.morphs.size());
    }

    // ── 显示帧块（元素类型 0=骨骼，其余按 morph 索引宽步进——宽松口径不变）──
    if (!c.i32v(n, "显示帧计数")) return;
    if (n < 0) {
        c.fail("显示帧计数为负（" + std::to_string(n) + "）");
        return;
    }
    for (int32_t i = 0; i < n; ++i) {
        pmxDisplayFrame f;
        if (!c.text(hi.utf16, f.name, "显示帧名(local)") ||
            !c.text(hi.utf16, f.name_en, "显示帧名(universal)") ||
            !c.u8v(f.special, "显示帧特殊标志")) {
            return;
        }
        int32_t fc = 0;
        if (!c.i32v(fc, "显示帧元素数")) return;
        if (fc < 0) {
            c.fail("显示帧元素数为负（" + std::to_string(fc) + "）");
            return;
        }
        for (int32_t k = 0; k < fc; ++k) {
            pmxDisplayElement el;
            if (!c.u8v(el.type, "显示帧元素类型")) return;
            if (!c.sidx(el.type == 0 ? hi.bidx : hi.moidx, el.index,
                        "显示帧元素索引")) {
                return;
            }
            f.elements.push_back(el);
        }
        doc.display_frames.push_back(std::move(f));
        doc.display_frame_count =
            static_cast<uint32_t>(doc.display_frames.size());
    }

    // ── 刚体块（名称 + 骨骼索引 + 61 字节物理参数；字段序按规范：
    //    bone → group → mask → shape → size/position/rotation → 5 标量 →
    //    physics mode，合计 1+2+1+12+12+12+4×5+1 = 61）──
    if (!c.i32v(n, "刚体计数")) return;
    if (n < 0) {
        c.fail("刚体计数为负（" + std::to_string(n) + "）");
        return;
    }
    for (int32_t i = 0; i < n; ++i) {
        pmxRigidBody r;
        if (!c.text(hi.utf16, r.name, "刚体名(local)") ||
            !c.text(hi.utf16, r.name_en, "刚体名(universal)") ||
            !c.sidx(hi.bidx, r.bone_index, "刚体骨骼索引") ||
            !c.u8v(r.group_id, "刚体物理参数") ||
            !c.u16v(r.no_collision_mask, "刚体物理参数") ||
            !c.u8v(r.shape, "刚体物理参数") ||
            !c.f32v(r.size[0], "刚体物理参数") ||
            !c.f32v(r.size[1], "刚体物理参数") ||
            !c.f32v(r.size[2], "刚体物理参数") ||
            !c.f32v(r.position[0], "刚体物理参数") ||
            !c.f32v(r.position[1], "刚体物理参数") ||
            !c.f32v(r.position[2], "刚体物理参数") ||
            !c.f32v(r.rotation[0], "刚体物理参数") ||
            !c.f32v(r.rotation[1], "刚体物理参数") ||
            !c.f32v(r.rotation[2], "刚体物理参数") ||
            !c.f32v(r.mass, "刚体物理参数") ||
            !c.f32v(r.move_attenuation, "刚体物理参数") ||
            !c.f32v(r.rotation_damping, "刚体物理参数") ||
            !c.f32v(r.repulsion, "刚体物理参数") ||
            !c.f32v(r.friction, "刚体物理参数") ||
            !c.u8v(r.physics_mode, "刚体物理参数")) {
            return;
        }
        doc.rigid_bodies.push_back(std::move(r));
        doc.rigid_body_count = static_cast<uint32_t>(doc.rigid_bodies.size());
    }

    // ── 关节块（名称 + 类型 1 字节 + 双刚体索引 + 96 字节 = 8 组 vec3）──
    if (!c.i32v(n, "关节计数")) return;
    if (n < 0) {
        c.fail("关节计数为负（" + std::to_string(n) + "）");
        return;
    }
    for (int32_t i = 0; i < n; ++i) {
        pmxJoint j;
        if (!c.text(hi.utf16, j.name, "关节名(local)") ||
            !c.text(hi.utf16, j.name_en, "关节名(universal)") ||
            !c.u8v(j.type, "关节类型") ||
            !c.sidx(hi.rbidx, j.rigid_body_a, "关节双刚体索引") ||
            !c.sidx(hi.rbidx, j.rigid_body_b, "关节双刚体索引")) {
            return;
        }
        // 96 字节 = 位姿 / 旋转 / 平移上下限 / 旋转上下限 / 平移弹簧 / 旋转弹簧
        auto rd3 = [&](std::array<float, 3>& a) {
            return c.f32v(a[0], "关节位姿与限位") &&
                   c.f32v(a[1], "关节位姿与限位") &&
                   c.f32v(a[2], "关节位姿与限位");
        };
        if (!rd3(j.position) || !rd3(j.rotation) || !rd3(j.position_min) ||
            !rd3(j.position_max) || !rd3(j.rotation_min) ||
            !rd3(j.rotation_max) || !rd3(j.position_spring) ||
            !rd3(j.rotation_spring)) {
            return;
        }
        doc.joints.push_back(std::move(j));
        doc.joint_count = static_cast<uint32_t>(doc.joints.size());
    }

    // ── 软体块（仅 PMX 2.1；2.0 文件无此块；version>=2.05f 门控不变）──
    if (hi.version >= 2.05f) {
        if (!c.i32v(n, "软体计数")) return;
        if (n < 0) {
            c.fail("软体计数为负（" + std::to_string(n) + "）");
            return;
        }
        for (int32_t i = 0; i < n; ++i) {
            pmxSoftBody sb;
            if (!c.text(hi.utf16, sb.name, "软体名(local)") ||
                !c.text(hi.utf16, sb.name_en, "软体名(universal)") ||
                !c.u8v(sb.shape, "软体形状") ||
                !c.sidx(hi.midx, sb.material_index, "软体材质索引")) {
                return;
            }
            // 物理头：规范字段合计 24 字节（group1 + mask2 + flag1 + b_link4 +
            // clusters4 + mass4 + margin4 + aero4）+ 重点 步进差额 1 字节 = 现行
            // 固定 25 字节（D1「读同样 n 字节」硬红线；2.1 真样本缺失、差额
            // 归属未裁定 —— 见 pmxSoftBody 结构注与手册 §5.2 风险登记）
            if (!c.u8v(sb.group_id, "软体物理头") ||
                !c.u16v(sb.no_collision_mask, "软体物理头") ||
                !c.u8v(sb.flags, "软体物理头") ||
                !c.i32v(sb.b_link_create_distance, "软体物理头") ||
                !c.i32v(sb.cluster_count, "软体物理头") ||
                !c.f32v(sb.total_mass, "软体物理头") ||
                !c.f32v(sb.collision_margin, "软体物理头") ||
                !c.i32v(sb.aero_model, "软体物理头") ||
                !c.u8v(sb.reserved, "软体物理头")) {
                return;
            }
            // 配置 100 字节 = 18 float + 7 int32（与原 skip(100) 等长等序）
            bool ok = true;
            for (int t = 0; t < 18 && ok; ++t) {
                ok = c.f32v(sb.config[static_cast<size_t>(t)], "软体配置参数");
            }
            for (int t = 0; t < 7 && ok; ++t) {
                ok = c.i32v(sb.iterations_stiffness[static_cast<size_t>(t)],
                            "软体配置参数");
            }
            if (!ok) return;
            int32_t ac = 0;
            if (!c.i32v(ac, "软体锚定数")) return;
            if (ac < 0) {
                c.fail("软体锚定数为负（" + std::to_string(ac) + "）");
                return;
            }
            for (int32_t k = 0; k < ac; ++k) {
                pmxSoftBodyAnchor an;
                if (!c.sidx(hi.rbidx, an.rigid_body_index, "软体锚定项") ||
                    !c.idx(hi.vidx, an.vertex_index, "软体锚定项") ||
                    !c.u8v(an.near_mode, "软体锚定项")) {
                    return;
                }
                sb.anchors.push_back(an);
            }
            int32_t pc = 0;
            if (!c.i32v(pc, "软体顶点针数")) return;
            if (pc < 0) {
                c.fail("软体顶点针数为负（" + std::to_string(pc) + "）");
                return;
            }
            for (int32_t k = 0; k < pc; ++k) {
                uint32_t vi = 0;
                if (!c.idx(hi.vidx, vi, "软体顶点针")) return;
                sb.vertex_pins.push_back(vi);
            }
            doc.soft_bodies.push_back(std::move(sb));
            doc.soft_body_count = static_cast<uint32_t>(doc.soft_bodies.size());
        }
    }
}

// ---------------------------------------------------------------------------
// UTF-8 路径 → 文件系统路径（宽路径口径，中文路径安全；同 gltf/obj 先例）
// ---------------------------------------------------------------------------

bool to_fs_path(const std::string& utf8, ::file::sf::path& out, err_t& e) {
    try {
        std::u8string u8(reinterpret_cast<const char8_t*>(utf8.data()),
                         utf8.size());
        out = ::file::sf::path(u8);  // 非法 UTF-8 转换可能抛异常
    } catch (const std::exception& ex) {
        return fail(e, mylib::error_code::io_error,
                    "路径不是合法 UTF-8：" + utf8 + "（" + ex.what() + "）");
    }
    return true;
}

std::string u8_to_string(const std::u8string& u8) {
    return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
}

} // anonymous namespace

// ---------------------------------------------------------------------------
// pmxModel / pmxGroupModel 实现
// ---------------------------------------------------------------------------

pmxModel::pmxModel(std::string path, pmxDocument doc)
    : model(modelFormat::pmx, std::move(path)), document_(std::move(doc)) {}

const pmxDocument& pmxModel::document() const noexcept { return document_; }

// ---------------------------------------------------------------------------
// T9：纹理基目录（纯路径运算，无 IO；不含尾分隔符）
// ---------------------------------------------------------------------------

std::string pmxModel::texture_base_dir() const noexcept {
    try {
        const std::string& p = path();
        const size_t pos = p.find_last_of("/\\");
        if (pos == std::string::npos) return std::string();
        return p.substr(0, pos);
    } catch (...) {
        return std::string();
    }
}

size_t pmxModel::byte_size() const noexcept {
    // 计划 §5.4 公式：容器 size()*sizeof（非 capacity）、string 按 size()、
    // 行内标量不计；pmxVertex 为 36 字节无填充 POD 可整块计（objVertex 先例），
    // pmxMaterial 含 string 故逐成员递归（gltf 先例：数组计 size()*4、标量不计）。
    // P-T1 起新入库容器同口径：纯值布局元素（无 string/vector）整块 sizeof、
    // 含 string 的结构逐成员（string→size()、std::array→sizeof、标量不计）。
    // 逐项公式与真样本手算式见手册 §5.5 与测试注释。
    size_t total = 0;
    total += document_.vertices.size() * sizeof(pmxVertex);
    total += document_.indices.size() * sizeof(uint32_t);
    for (const auto& tex : document_.textures) {
        total += tex.size();
    }
    for (const auto& m : document_.materials) {
        total += m.name.size() + m.name_en.size() + m.meta.size();
        total += m.diffuse.size() * sizeof(float);
        total += m.specular.size() * sizeof(float);
        total += m.ambient.size() * sizeof(float);
        total += m.edge_color.size() * sizeof(float);
        // 行内标量（specular_strength/edge_scale/flags/各下标/surface_count）不计
    }
    total += document_.name.size() + document_.name_en.size() +
             document_.comment.size() + document_.comment_en.size();

    // ── P-T1 新入库容器（2026-10-27 方案 T1）──
    total += document_.add_uv.size() * sizeof(float);  // 扁平追加 UV
    total +=
        document_.vertex_deforms.size() * sizeof(pmxVertexDeform);  // 72，POD 整块
    for (const auto& b : document_.bones) {
        total += b.name.size() + b.name_en.size();
        total += b.position.size() * sizeof(float) +
                 b.tail_offset.size() * sizeof(float) +
                 b.fixed_axis.size() * sizeof(float) +
                 b.local_axis_x.size() * sizeof(float) +
                 b.local_axis_z.size() * sizeof(float);  // 5×12 = 60
        total += b.ik.links.size() * sizeof(pmxBoneIkLink);  // 32，POD 整块
        // 行内标量（parent_index/layer/flags/继承/external_parent_key/IK 三标量）不计
    }
    for (const auto& mo : document_.morphs) {
        total += mo.name.size() + mo.name_en.size();
        total += mo.group_offsets.size() * sizeof(pmxMorphGroupOffset);
        total += mo.vertex_offsets.size() * sizeof(pmxMorphVertexOffset);
        total += mo.bone_offsets.size() * sizeof(pmxMorphBoneOffset);
        total += mo.uv_offsets.size() * sizeof(pmxMorphUvOffset);
        total += mo.material_offsets.size() * sizeof(pmxMorphMaterialOffset);
        total += mo.impulse_offsets.size() * sizeof(pmxMorphImpulseOffset);
    }
    for (const auto& f : document_.display_frames) {
        total += f.name.size() + f.name_en.size();
        total += f.elements.size() * sizeof(pmxDisplayElement);  // 8，POD 整块
    }
    for (const auto& r : document_.rigid_bodies) {
        total += r.name.size() + r.name_en.size();
        total += (r.size.size() + r.position.size() + r.rotation.size()) *
                 sizeof(float);  // 3×12 = 36
    }
    for (const auto& j : document_.joints) {
        total += j.name.size() + j.name_en.size();
        total += (j.position.size() + j.rotation.size() + j.position_min.size() +
                  j.position_max.size() + j.rotation_min.size() +
                  j.rotation_max.size() + j.position_spring.size() +
                  j.rotation_spring.size()) *
                 sizeof(float);  // 8×12 = 96
    }
    for (const auto& sb : document_.soft_bodies) {
        total += sb.name.size() + sb.name_en.size();
        total += sb.config.size() * sizeof(float) +
                 sb.iterations_stiffness.size() * sizeof(int32_t);  // 72+28 = 100
        total += sb.anchors.size() * sizeof(pmxSoftBodyAnchor);     // 12，POD 整块
        total += sb.vertex_pins.size() * sizeof(uint32_t);
    }
    // add_uv_count 与 *_count 条目数为行内标量，不计
    return total;
}

pmxGroupModel::pmxGroupModel(std::string path,
                             std::vector<std::unique_ptr<pmxModel>> members)
    : model(modelFormat::pmx, std::move(path)), members_(std::move(members)) {}

size_t pmxGroupModel::byte_size() const noexcept {
    // 计划 §5.4：组 = 各成员 byte_size() 之和（不含成员指针与容器开销）
    size_t total = 0;
    for (const auto& m : members_) {
        if (m) total += m->byte_size();
    }
    return total;
}

size_t pmxGroupModel::member_count() const noexcept { return members_.size(); }

const pmxModel* pmxGroupModel::member(size_t index) const noexcept {
    return index < members_.size() ? members_[index].get() : nullptr;
}

const std::vector<std::unique_ptr<pmxModel>>& pmxGroupModel::members()
    const noexcept {
    return members_;
}

// ---------------------------------------------------------------------------
// 公开解析入口
// ---------------------------------------------------------------------------

mylib::result<pmxDocument> parse_pmx(const std::string& path) {
    using res = mylib::result<pmxDocument>;
    if (path.empty()) {
        return res::failure(mylib::error_code::invalid_argument, "模型路径为空");
    }
    notes_t notes;
    try {
        // ① UTF-8 路径 → 宽路径（中文目录/文件名安全），经 file 模块读字节
        ::file::sf::path fs_path;
        {
            err_t e;
            if (!to_fs_path(path, fs_path, e)) {
                notes.finalize();
                return res::failure(e.code, e.msg);
            }
        }
        auto bytes = ::file::read_bytes(fs_path);
        if (!bytes.ok()) {
            notes.finalize();
            return res::failure(
                mylib::error_code::io_error,
                "读取 PMX 文件失败：" + path + "（" +
                    ::file::error_message(bytes.error()) + "）");
        }
        std::vector<uint8_t> data = std::move(bytes).value();
        if (data.empty()) {
            notes.finalize();
            return res::failure(mylib::error_code::parse_error,
                                "PMX 文件为空：" + path);
        }

        // ② 核心块（头/顶点/面/纹理/材质）——失败 = 完全错误
        pmxDocument doc;
        hdr_t hi;
        err_t e;
        cursor_t c(data, notes);
        if (!parse_core(data, doc, hi, c, notes, e)) {
            notes.finalize();
            return res::failure(e.code, e.msg);
        }

        // ③ 尾部块入库（P-T1）：失败/多余字节 → _war 保已解析内容继续
        //    （宽松恢复边界：核心块完整即可加载，见头注与手册；D5 失败语义不变）
        parse_tail_blocks(c, doc, hi);
        if (!c.err.empty()) {
            notes.add("尾部块（骨骼/morph/显示帧/刚体/关节）不完整：" + c.err +
                      "；核心内容已完整解析，继续加载");
        } else if (c.off < data.size()) {
            notes.add("文件尾多余 " + std::to_string(data.size() - c.off) +
                      " 字节已忽略");
        }
        notes.finalize();
        return res::success(std::move(doc));
    } catch (const std::exception& ex) {
        notes.finalize();
        return res::failure(mylib::error_code::parse_error,
                            std::string("PMX 解析发生异常：") + ex.what());
    } catch (...) {
        notes.finalize();
        return res::failure(mylib::error_code::parse_error,
                            "PMX 解析发生未知异常");
    }
}

mylib::result<std::unique_ptr<pmxGroupModel>> parse_pmx_group(
    const std::string& dir_path) {
    using res = mylib::result<std::unique_ptr<pmxGroupModel>>;
    if (dir_path.empty()) {
        return res::failure(mylib::error_code::invalid_argument,
                            "模型目录路径为空");
    }
    notes_t notes;
    try {
        // ① UTF-8 目录路径 → 宽路径
        ::file::sf::path fs_path;
        {
            err_t e;
            if (!to_fs_path(dir_path, fs_path, e)) {
                notes.finalize();
                return res::failure(e.code, e.msg);
            }
        }
        // ② 存在性与目录性（不存在/非目录 → io_error，T4 §5.6 预检 not_found）
        std::error_code ec;
        const bool exists = std::filesystem::exists(fs_path, ec);
        if (ec) {
            notes.finalize();
            return res::failure(mylib::error_code::io_error,
                                "检查模型目录失败：" + dir_path + "（" +
                                    ec.message() + "）");
        }
        if (!exists) {
            notes.finalize();
            return res::failure(mylib::error_code::io_error,
                                "模型目录不存在：" + dir_path);
        }
        if (!std::filesystem::is_directory(fs_path, ec) || ec) {
            notes.finalize();
            return res::failure(mylib::error_code::io_error,
                                "路径不是目录：" + dir_path +
                                    (ec ? "（" + ec.message() + "）" : ""));
        }

        // ③ 扫描直接子项：`.pmx` 扩展名 ASCII 大小写不敏感（.PMX 同收），
        //    忽略子目录；成员按 UTF-8 路径字节序升序（确定性装配）
        std::vector<std::string> members_to_parse;
        std::filesystem::directory_iterator it(fs_path, ec);
        if (ec) {
            notes.finalize();
            return res::failure(mylib::error_code::io_error,
                                "扫描模型目录失败：" + dir_path + "（" +
                                    ec.message() + "）");
        }
        // 目录基串：去掉尾部分隔符后统一以 '/' 拼接成员路径
        std::string base = dir_path;
        while (!base.empty() && (base.back() == '/' || base.back() == '\\')) {
            base.pop_back();
        }
        for (; !ec && it != std::filesystem::directory_iterator();
             it.increment(ec)) {
            const auto& entry = *it;
            std::error_code ec2;
            if (entry.is_directory(ec2)) continue;  // 仅普通文件参与装配
            std::string ext =
                u8_to_string(entry.path().extension().u8string());
            for (char& ch : ext) {  // ASCII 小写（仅 A–Z）
                if (ch >= 'A' && ch <= 'Z') ch = static_cast<char>(ch - 'A' + 'a');
            }
            if (ext != ".pmx") continue;
            members_to_parse.push_back(
                base + "/" + u8_to_string(entry.path().filename().u8string()));
        }
        if (ec) {
            notes.finalize();
            return res::failure(mylib::error_code::io_error,
                                "扫描模型目录失败：" + dir_path + "（" +
                                    ec.message() + "）");
        }
        std::sort(members_to_parse.begin(), members_to_parse.end());

        // ④ 无任何 .pmx → unavailable（D14 写死）
        if (members_to_parse.empty()) {
            notes.finalize();
            return res::failure(mylib::error_code::unavailable,
                                "目录存在但无任何 .pmx 文件：" + dir_path);
        }

        // ⑤ 逐个解析装配：单成员失败 → `_war` 抛弃继续（宽松恢复）
        std::vector<std::unique_ptr<pmxModel>> members;
        members.reserve(members_to_parse.size());
        for (const auto& mp : members_to_parse) {
            auto r = parse_pmx(mp);
            if (!r.ok()) {
                notes.add("成员解析失败已跳过：" + mp + "（" +
                          r.error_string() + "）");
                continue;
            }
            members.push_back(
                std::make_unique<pmxModel>(mp, std::move(r).value()));
        }
        if (members.empty()) {
            notes.finalize();
            return res::failure(
                mylib::error_code::unavailable,
                "目录下全部 " + std::to_string(members_to_parse.size()) +
                    " 个 .pmx 解析失败：" + dir_path);
        }

        // ⑥ 就地构造组（model 禁拷贝禁移动 → 经 unique_ptr 传递）
        auto group =
            std::make_unique<pmxGroupModel>(dir_path, std::move(members));
        notes.finalize();
        return res::success(std::move(group));
    } catch (const std::exception& ex) {
        notes.finalize();
        return res::failure(mylib::error_code::parse_error,
                            std::string("PMX 模型组装配发生异常：") + ex.what());
    } catch (...) {
        notes.finalize();
        return res::failure(mylib::error_code::parse_error,
                            "PMX 模型组装配发生未知异常");
    }
}

} // namespace engine::asset
