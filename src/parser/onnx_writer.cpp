// onnx_writer.cpp - 标准 ONNX protobuf 序列化实现
// 纯 C++ 手写 wire-format 编码，与 onnx_parser.cpp 配对。

#include "parser/onnx/onnx_writer.h"

#include <fstream>

namespace parser {
namespace onnx {

namespace {

// wire-format 编码缓冲
class wire_writer {
public:
    void varint(uint64_t v) {
        while (v >= 0x80) {
            buf_.push_back(static_cast<uint8_t>((v & 0x7F) | 0x80));
            v >>= 7;
        }
        buf_.push_back(static_cast<uint8_t>(v));
    }
    void key(uint32_t field, uint32_t wire) { varint(static_cast<uint64_t>((field << 3) | wire)); }
    void raw(const void* p, size_t len) {
        const uint8_t* b = static_cast<const uint8_t*>(p);
        buf_.insert(buf_.end(), b, b + len);
    }
    void bytes(uint32_t field, const void* p, size_t len) {
        key(field, 2); varint(len); raw(p, len);
    }
    void str(uint32_t field, const std::string& s) { bytes(field, s.data(), s.size()); }
    void fixed32(uint32_t v) {
        uint8_t b[4]; std::memcpy(b, &v, 4);
        for (int i = 0; i < 4; ++i) buf_.push_back(b[i]);
    }
    void fixed64(uint64_t v) {
        uint8_t b[8]; std::memcpy(b, &v, 8);
        for (int i = 0; i < 8; ++i) buf_.push_back(b[i]);
    }
    // 编码子 message
    void msg(uint32_t field, const wire_writer& sub) {
        bytes(field, sub.buf_.data(), sub.buf_.size());
    }
    const std::vector<uint8_t>& data() const { return buf_; }

private:
    std::vector<uint8_t> buf_;
};

// 嵌套深度保护
static constexpr int kMaxDepth = 64;

void write_shape_dim(wire_writer& w, const shape_dimension& d) {
    wire_writer sub;
    if (d.dim_value_set) { sub.key(1, 0); sub.varint(static_cast<uint64_t>(d.dim_value)); }
    if (!d.dim_param.empty()) sub.str(2, d.dim_param);
    w.msg(1, sub);
}

void write_tensor_shape(wire_writer& w, const tensor_shape& ts) {
    for (const auto& d : ts.dim) write_shape_dim(w, d);
}

void write_type_tensor(wire_writer& w, const type_tensor& tt) {
    if (tt.elem_type != 0) { w.key(1, 0); w.varint(static_cast<uint64_t>(tt.elem_type)); }
    // shape 是 TypeProto.Tensor 的 field 2（message），需嵌套一层
    wire_writer shape_sub;
    write_tensor_shape(shape_sub, tt.shape);
    w.msg(2, shape_sub);
}

void write_type_proto(wire_writer& w, const type_proto& tp) {
    if (tp.tensor) {
        wire_writer sub; write_type_tensor(sub, *tp.tensor);
        w.msg(1, sub);
    }
}

void write_value_info(wire_writer& w, const value_info& vi) {
    if (!vi.name.empty()) w.str(1, vi.name);
    if (vi.type) {
        wire_writer sub; write_type_proto(sub, *vi.type);
        w.msg(2, sub);
    }
    if (!vi.doc_string.empty()) w.str(3, vi.doc_string);
}

void write_tensor(wire_writer& w, const tensor& t) {
    for (int64_t d : t.dims) { w.key(1, 0); w.varint(static_cast<uint64_t>(d)); }
    w.key(2, 0); w.varint(static_cast<uint64_t>(t.data_type));
    if (t.segment) {
        wire_writer sub;
        if (t.segment->begin_set) { sub.key(1, 0); sub.varint(static_cast<uint64_t>(t.segment->begin)); }
        if (t.segment->end_set)   { sub.key(2, 0); sub.varint(static_cast<uint64_t>(t.segment->end)); }
        w.msg(3, sub);
    }
    // float_data → 以 packed fixed32（field 4）编码
    if (!t.float_data.empty()) {
        wire_writer packed;
        for (float f : t.float_data) { uint32_t v; std::memcpy(&v, &f, 4); packed.fixed32(v); }
        w.msg(4, packed);
    }
    if (!t.int32_data.empty()) {
        wire_writer packed;
        for (int32_t v : t.int32_data) packed.varint(static_cast<uint64_t>(static_cast<int32_t>(v)));
        w.msg(5, packed);
    }
    for (const auto& s : t.string_data) { w.key(6, 2); w.varint(s.size()); w.raw(s.data(), s.size()); }
    if (!t.int64_data.empty()) {
        wire_writer packed;
        for (int64_t v : t.int64_data) packed.varint(static_cast<uint64_t>(v));
        w.msg(7, packed);
    }
    if (!t.name.empty()) w.str(8, t.name);
    if (t.has_raw && !t.raw_data.empty()) w.bytes(9, t.raw_data.data(), t.raw_data.size());
    if (!t.double_data.empty()) {
        wire_writer packed;
        for (double d : t.double_data) { uint64_t v; std::memcpy(&v, &d, 8); packed.fixed64(v); }
        w.msg(10, packed);
    }
    if (!t.uint64_data.empty()) {
        wire_writer packed;
        for (uint64_t v : t.uint64_data) packed.varint(v);
        w.msg(11, packed);
    }
    // 若既无可编码数据又非 raw，将 float_data/raw 兜底：raw 已覆盖多数导出场景
}

void write_attribute(wire_writer& w, const attribute& a, int depth) {
    if (!a.name.empty()) w.str(1, a.name);
    if (!a.ref_attr_name.empty()) w.str(21, a.ref_attr_name);
    w.key(20, 0); w.varint(static_cast<uint64_t>(a.type));
    // 标量 f（field 2）只在 AttributeProto.type == FLOAT 时写出：
    // 旧实现用 attribute::has_f()（FLOAT 或 FLOATS 都为真）判定，导致 FLOATS 属性
    // 额外附带一个协议里不该存在的标量 f=0 字段。T1 起属性映射表会写出序列型
    // attribute（INTS/STRINGS 等），这类"类型字段与实际字段不匹配"的残留必须去掉。
    if (a.type == static_cast<int32_t>(attribute_type::float_)) {
        w.key(2, 5); uint32_t v; std::memcpy(&v, &a.f, 4); w.fixed32(v);
    }
    if (a.type == static_cast<int32_t>(attribute_type::int_)) { w.key(3, 0); w.varint(static_cast<uint64_t>(a.i)); }
    if (a.type == static_cast<int32_t>(attribute_type::string_)) w.str(4, a.s);
    if (a.t) { wire_writer sub; write_tensor(sub, *a.t); w.msg(5, sub); }
    if (a.g && depth < kMaxDepth) { wire_writer sub; /* 图类型属性：由 graph 写入器负责，此处忽略 */ (void)sub; }
    if (!a.floats.empty()) {
        wire_writer packed;
        for (float f : a.floats) { uint32_t v; std::memcpy(&v, &f, 4); packed.fixed32(v); }
        w.msg(7, packed);
    }
    if (!a.ints.empty()) {
        wire_writer packed;
        for (int64_t v : a.ints) packed.varint(static_cast<uint64_t>(v));
        w.msg(8, packed);
    }
    for (const auto& s : a.strings) { w.key(9, 2); w.varint(s.size()); w.raw(s.data(), s.size()); }
    for (const auto& t : a.tensors) { wire_writer sub; write_tensor(sub, *t); w.msg(10, sub); }
}

bool write_graph_rec(wire_writer& w, const graph& g, int depth);

void write_node(wire_writer& w, const node& n, int depth) {
    for (const auto& s : n.input) { w.key(1, 2); w.varint(s.size()); w.raw(s.data(), s.size()); }
    for (const auto& s : n.output) { w.key(2, 2); w.varint(s.size()); w.raw(s.data(), s.size()); }
    if (!n.name.empty()) w.str(3, n.name);
    if (!n.op_type.empty()) w.str(4, n.op_type);
    for (const auto& a : n.attribute) { wire_writer sub; write_attribute(sub, a, depth + 1); w.msg(5, sub); }
    if (!n.doc_string.empty()) w.str(6, n.doc_string);
    if (!n.domain.empty()) w.str(7, n.domain);
    for (int64_t v : n.overload) { w.key(23, 0); w.varint(static_cast<uint64_t>(v)); }
}

bool write_graph_rec(wire_writer& w, const graph& g, int depth) {
    if (depth > kMaxDepth) return false;
    for (const auto& nn : g.node) {
        if (!nn) continue;
        wire_writer sub; write_node(sub, *nn, depth); w.msg(1, sub);
    }
    if (!g.name.empty()) w.str(2, g.name);
    for (const auto& t : g.initializer) { wire_writer sub; write_tensor(sub, t); w.msg(5, sub); }
    for (const auto& d : g.doc_string) { w.key(10, 2); w.varint(d.size()); w.raw(d.data(), d.size()); }
    for (const auto& vi : g.input) { wire_writer sub; write_value_info(sub, vi); w.msg(11, sub); }
    for (const auto& vi : g.output) { wire_writer sub; write_value_info(sub, vi); w.msg(12, sub); }
    for (const auto& vi : g.value_info) { wire_writer sub; write_value_info(sub, vi); w.msg(13, sub); }
    return true;
}

} // namespace

parser_result<std::vector<uint8_t>> to_buffer(const model& m) {
    wire_writer root;
    if (m.ir_version_set) { root.key(1, 0); root.varint(static_cast<uint64_t>(m.ir_version)); }
    if (!m.producer_name.empty()) root.str(2, m.producer_name);
    if (!m.producer_version.empty()) root.str(3, m.producer_version);
    if (!m.domain.empty()) root.str(4, m.domain);
    if (m.model_version != 0) { root.key(5, 0); root.varint(static_cast<uint64_t>(m.model_version)); }
    if (!m.doc_string.empty()) root.str(6, m.doc_string);

    if (m.graph) {
        wire_writer sub;
        write_graph_rec(sub, *m.graph, 0);
        root.msg(7, sub);
    }
    for (const auto& os : m.opset_import) {
        wire_writer sub;
        if (!os.domain.empty()) sub.str(1, os.domain);
        if (os.version_set) { sub.key(2, 0); sub.varint(static_cast<uint64_t>(os.version)); }
        root.msg(8, sub);
    }
    for (const auto& kv : m.metadata_props) {
        wire_writer sub;
        sub.str(1, kv.first);
        sub.str(2, kv.second);
        root.msg(14, sub);
    }
    return parser_result<std::vector<uint8_t>>::success(std::vector<uint8_t>(root.data()));
}

parser_result<bool> to_file(const model& m, const std::string& path) {
    auto r = to_buffer(m);
    if (!r.ok()) {
        return parser_result<bool>::failure(r.error(), r.error_string());
    }
    std::ofstream ofs(path, std::ios::binary);
    if (!ofs.is_open())
        return parser_result<bool>::failure(error::io_error, "无法写入 ONNX 文件: " + path);
    const auto& bytes = r.value();
    ofs.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    if (!ofs)
        return parser_result<bool>::failure(error::io_error, "写入 ONNX 文件失败: " + path);
    return parser_result<bool>::success(true);
}

} // namespace onnx
} // namespace parser