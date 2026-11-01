// onnx_parser.cpp - 标准 ONNX protobuf 解析器实现
// 纯 C++ 手写 protobuf wire-format 读取，无第三方依赖。
// 按官方 onnx.proto 字段编号解析 ModelProto 全量消息。

#include "parser/onnx/onnx_parser.h"

#include "file/file.hpp"

#include <cstring>

namespace parser {
namespace onnx {

namespace {

// ---------- wire-format 底层读取器 ----------
class wire_reader {
public:
    wire_reader() : data_(nullptr), size_(0), pos_(0) {}
    wire_reader(const uint8_t* data, size_t size)
        : data_(data), size_(size), pos_(0) {}

    bool at_end() const { return pos_ >= size_; }
    size_t remaining() const { return size_ - pos_; }
    size_t position() const { return pos_; }

    // 读取 varint（基 128）
    bool read_varint(uint64_t& out) {
        uint64_t result = 0;
        int shift = 0;
        for (int i = 0; i < 10; ++i) {
            if (pos_ >= size_) return false;
            uint8_t b = data_[pos_++];
            result |= static_cast<uint64_t>(b & 0x7F) << shift;
            if ((b & 0x80) == 0) { out = result; return true; }
            shift += 7;
        }
        return false;  // 超过 10 字节，非法 varint
    }

    // 读取带字段号的 tag → {field_no, wire_type}
    bool read_tag(int32_t& field_no, int32_t& wire_type) {
        uint64_t tag = 0;
        if (!read_varint(tag)) return false;
        field_no = static_cast<int32_t>(tag >> 3);
        wire_type = static_cast<int32_t>(tag & 7);
        return true;
    }

    // 读取固定 64 位
    bool read_fixed64(uint64_t& out) {
        if (remaining() < 8) return false;
        std::memcpy(&out, data_ + pos_, 8);
        pos_ += 8;
        return true;
    }

    // 读取固定 32 位
    bool read_fixed32(uint32_t& out) {
        if (remaining() < 4) return false;
        std::memcpy(&out, data_ + pos_, 4);
        pos_ += 4;
        return true;
    }

    // 读取 length-delimited：返回指向数据的指针与长度
    bool read_bytes(const uint8_t*& ptr, size_t& len) {
        uint64_t len64 = 0;
        if (!read_varint(len64)) return false;
        if (len64 > remaining()) return false;   // 越界保护
        len = static_cast<size_t>(len64);
        ptr = data_ + pos_;
        pos_ += len;
        return true;
    }

    // 读取子 message：切片出一个子读取器
    bool read_message(wire_reader& sub) {
        const uint8_t* ptr = nullptr; size_t len = 0;
        if (!read_bytes(ptr, len)) return false;
        sub = wire_reader(ptr, len);
        return true;
    }

    // 跳过特定 wire_type 的字段
    bool skip(int32_t wire_type) {
        switch (wire_type) {
            case 0: { uint64_t v; return read_varint(v); }
            case 1: { uint64_t v; return read_fixed64(v); }
            case 2: { const uint8_t* p; size_t l; return read_bytes(p, l); }
            case 3: { // start group
                int32_t f, w; return read_tag(f, w) && skip(w); }
            case 4: return true;  // end group
            case 5: { uint32_t v; return read_fixed32(v); }
            default: return false;
        }
    }

private:
    const uint8_t* data_;
    size_t size_;
    size_t pos_;
};

// ---------- 各消息解析 ----------
bool read_shape_dim(wire_reader& r, shape_dimension& d) {
    int32_t f, w;
    while (!r.at_end()) {
        if (!r.read_tag(f, w)) return false;
        if (f == 1 && w == 0) { uint64_t v; if (!r.read_varint(v)) return false; d.dim_value = static_cast<int64_t>(v); d.dim_value_set = true; }
        else if (f == 2 && w == 2) { const uint8_t* p; size_t l; if (!r.read_bytes(p, l)) return false; d.dim_param.assign(reinterpret_cast<const char*>(p), l); }
        else if (!r.skip(w)) return false;
    }
    return true;
}

bool read_tensor_shape(wire_reader& r, tensor_shape& ts) {
    int32_t f, w;
    while (!r.at_end()) {
        if (!r.read_tag(f, w)) return false;
        if (f == 1 && w == 2) {
            wire_reader sub; if (!r.read_message(sub)) return false;
            shape_dimension d; if (!read_shape_dim(sub, d)) return false;
            ts.dim.push_back(std::move(d));
        } else if (!r.skip(w)) return false;
    }
    return true;
}

bool read_type_tensor(wire_reader& r, type_tensor& tt) {
    int32_t f, w;
    while (!r.at_end()) {
        if (!r.read_tag(f, w)) return false;
        if (f == 1 && w == 0) { uint64_t v; if (!r.read_varint(v)) return false; tt.elem_type = static_cast<int32_t>(v); }
        else if (f == 2 && w == 2) { wire_reader sub; if (!r.read_message(sub)) return false; if (!read_tensor_shape(sub, tt.shape)) return false; }
        else if (!r.skip(w)) return false;
    }
    return true;
}

bool read_type_proto(wire_reader& r, type_proto& tp) {
    int32_t f, w;
    while (!r.at_end()) {
        if (!r.read_tag(f, w)) return false;
        if (f == 1 && w == 2) {
            wire_reader sub; if (!r.read_message(sub)) return false;
            auto tt = std::make_shared<type_tensor>();
            if (!read_type_tensor(sub, *tt)) return false;
            tp.tensor = tt;
        } else if (f == 2 && w == 2) {
            // sequence_type：仅建占位
            auto sq = std::make_shared<type_sequence>();
            wire_reader sub; if (!r.read_message(sub)) return false;
            tp.sequence = sq;  // elem_type 解析从简
            (void)sub;
        } else if (!r.skip(w)) return false;
    }
    return true;
}

bool read_value_info(wire_reader& r, value_info& vi) {
    int32_t f, w;
    while (!r.at_end()) {
        if (!r.read_tag(f, w)) return false;
        if (f == 1 && w == 2) { const uint8_t* p; size_t l; if (!r.read_bytes(p, l)) return false; vi.name.assign(reinterpret_cast<const char*>(p), l); }
        else if (f == 2 && w == 2) { wire_reader sub; if (!r.read_message(sub)) return false; auto tp = std::make_shared<type_proto>(); if (!read_type_proto(sub, *tp)) return false; vi.type = tp; }
        else if (f == 3 && w == 2) { const uint8_t* p; size_t l; if (!r.read_bytes(p, l)) return false; vi.doc_string.assign(reinterpret_cast<const char*>(p), l); }
        else if (!r.skip(w)) return false;
    }
    return true;
}

bool read_tensor(wire_reader& r, tensor& t) {
    int32_t f, w;
    while (!r.at_end()) {
        if (!r.read_tag(f, w)) return false;
        if (f == 1 && w == 0) { uint64_t v; if (!r.read_varint(v)) return false; t.dims.push_back(static_cast<int64_t>(v)); }
        else if (f == 2 && w == 0) { uint64_t v; if (!r.read_varint(v)) return false; t.data_type = static_cast<int32_t>(v); }
        else if (f == 3 && w == 2) {
            wire_reader sub; if (!r.read_message(sub)) return false;
            auto seg = std::make_shared<tensor_segment>();
            int32_t sf, sw;
            while (!sub.at_end()) {
                if (!sub.read_tag(sf, sw)) break;
                if (sf == 1 && sw == 0) { uint64_t v; if (sub.read_varint(v)) { seg->begin = static_cast<int64_t>(v); seg->begin_set = true; } }
                else if (sf == 2 && sw == 0) { uint64_t v; if (sub.read_varint(v)) { seg->end = static_cast<int64_t>(v); seg->end_set = true; } }
                else sub.skip(sw);
            }
            t.segment = seg;
        }
        else if (f == 4) { // float_data（unpacked w=1 或 packed w=2）
            if (w == 1) { uint32_t v; if (!r.read_fixed32(v)) return false; float fv; std::memcpy(&fv, &v, 4); t.float_data.push_back(fv); }
            else if (w == 2) { wire_reader sub; if (!r.read_message(sub)) return false; while (!sub.at_end()) { uint32_t v; if (!sub.read_fixed32(v)) return false; float fv; std::memcpy(&fv, &v, 4); t.float_data.push_back(fv); } }
            else { if (!r.skip(w)) return false; }
        }
        else if (f == 5 && w == 0) { uint64_t v; if (!r.read_varint(v)) return false; t.int32_data.push_back(static_cast<int32_t>(v)); }
        else if (f == 5 && w == 2) { wire_reader sub; if (!r.read_message(sub)) return false; while (!sub.at_end()) { uint64_t v; if (!sub.read_varint(v)) return false; t.int32_data.push_back(static_cast<int32_t>(v)); } }
        else if (f == 6 && w == 2) { const uint8_t* p; size_t l; if (!r.read_bytes(p, l)) return false; t.string_data.emplace_back(reinterpret_cast<const char*>(p), l); }
        else if (f == 7 && w == 0) { uint64_t v; if (!r.read_varint(v)) return false; t.int64_data.push_back(static_cast<int64_t>(v)); }
        else if (f == 7 && w == 2) { wire_reader sub; if (!r.read_message(sub)) return false; while (!sub.at_end()) { uint64_t v; if (!sub.read_varint(v)) return false; t.int64_data.push_back(static_cast<int64_t>(v)); } }
        else if (f == 8 && w == 2) { const uint8_t* p; size_t l; if (!r.read_bytes(p, l)) return false; t.name.assign(reinterpret_cast<const char*>(p), l); }
        else if (f == 9 && w == 2) { const uint8_t* p; size_t l; if (!r.read_bytes(p, l)) return false; t.raw_data.assign(p, p + l); t.has_raw = true; }
        else if (f == 10) { // double_data
            if (w == 1) { uint64_t v; if (!r.read_fixed64(v)) return false; double dv; std::memcpy(&dv, &v, 8); t.double_data.push_back(dv); }
            else if (w == 2) { wire_reader sub; if (!r.read_message(sub)) return false; while (!sub.at_end()) { uint64_t v; if (!sub.read_fixed64(v)) return false; double dv; std::memcpy(&dv, &v, 8); t.double_data.push_back(dv); } }
            else { if (!r.skip(w)) return false; }
        }
        else if (f == 11 && w == 0) { uint64_t v; if (!r.read_varint(v)) return false; t.uint64_data.push_back(v); }
        else if (f == 11 && w == 2) { wire_reader sub; if (!r.read_message(sub)) return false; while (!sub.at_end()) { uint64_t v; if (!sub.read_varint(v)) return false; t.uint64_data.push_back(v); } }
        else if (f == 12 && w == 2) { const uint8_t* p; size_t l; if (!r.read_bytes(p, l)) return false; t.doc_string.assign(reinterpret_cast<const char*>(p), l); }
        else if (!r.skip(w)) return false;
    }
    return true;
}

bool read_sparse_tensor(wire_reader& r, sparse_tensor& st) {
    int32_t f, w;
    while (!r.at_end()) {
        if (!r.read_tag(f, w)) return false;
        if (f == 1 && w == 0) { uint64_t v; if (!r.read_varint(v)) return false; st.dims.push_back(static_cast<int64_t>(v)); }
        else if (f == 2 && w == 2) { wire_reader sub; if (!r.read_message(sub)) return false; auto t = std::make_shared<tensor>(); if (!read_tensor(sub, *t)) return false; st.values = t; }
        else if (f == 3 && w == 2) { wire_reader sub; if (!r.read_message(sub)) return false; auto t = std::make_shared<tensor>(); if (!read_tensor(sub, *t)) return false; st.indices = t; }
        else if (!r.skip(w)) return false;
    }
    return true;
}

bool read_attribute(wire_reader& r, attribute& a) {
    int32_t f, w;
    while (!r.at_end()) {
        if (!r.read_tag(f, w)) return false;
        switch (f) {
            case 1: if (w != 2) { if (!r.skip(w)) return false; break; } { const uint8_t* p; size_t l; if (!r.read_bytes(p, l)) return false; a.name.assign(reinterpret_cast<const char*>(p), l); } break;
            // 标量 f（field 2）：官方 onnx.proto 里是 float，wire type = 5（fixed32）。
            // 旧实现误判为 w == 1（fixed64），故任何标准 FLOAT 属性都会被静默跳过
            // （T1 起属性映射表开始写 epsilon/momentum/scale，本分支才第一次被走到）。
            // 兼容历史误写：w == 1 时也按 fixed32 读前 4 字节（旧 writer 不会产生这种流）。
            case 2: if (w != 5 && w != 1) { if (!r.skip(w)) return false; break; } { uint32_t v; if (!r.read_fixed32(v)) return false; std::memcpy(&a.f, &v, 4); } break;
            case 3: if (w != 0) { if (!r.skip(w)) return false; break; } { uint64_t v; if (!r.read_varint(v)) return false; a.i = static_cast<int64_t>(v); } break;
            case 4: if (w != 2) { if (!r.skip(w)) return false; break; } { const uint8_t* p; size_t l; if (!r.read_bytes(p, l)) return false; a.s.assign(reinterpret_cast<const char*>(p), l); } break;
            case 5: if (w != 2) { if (!r.skip(w)) return false; break; } { wire_reader sub; if (!r.read_message(sub)) return false; auto t = std::make_shared<tensor>(); if (!read_tensor(sub, *t)) return false; a.t = t; } break;
            case 6: if (w != 2) { if (!r.skip(w)) return false; break; } { wire_reader sub; if (!r.read_message(sub)) return false; auto g = std::make_shared<graph>(); /* graph 解析延迟到外层图构造 */ a.g = g; (void)sub; } break;
            case 7: { // floats（支持 unpacked w=5 与 packed w=2）
                if (w == 5) { uint32_t v; if (!r.read_fixed32(v)) return false; float fv; std::memcpy(&fv, &v, 4); a.floats.push_back(fv); }
                else if (w == 2) { wire_reader sub; if (!r.read_message(sub)) return false; while (!sub.at_end()) { uint32_t v; if (!sub.read_fixed32(v)) return false; float fv; std::memcpy(&fv, &v, 4); a.floats.push_back(fv); } }
                else { if (!r.skip(w)) return false; }
            } break;
            case 8: { // ints（支持 unpacked w=0 与 packed w=2）
                if (w == 0) { uint64_t v; if (!r.read_varint(v)) return false; a.ints.push_back(static_cast<int64_t>(v)); }
                else if (w == 2) { wire_reader sub; if (!r.read_message(sub)) return false; while (!sub.at_end()) { uint64_t v; if (!sub.read_varint(v)) return false; a.ints.push_back(static_cast<int64_t>(v)); } }
                else { if (!r.skip(w)) return false; }
            } break;
            case 9: if (w != 2) { if (!r.skip(w)) return false; break; } { const uint8_t* p; size_t l; if (!r.read_bytes(p, l)) return false; a.strings.emplace_back(reinterpret_cast<const char*>(p), l); } break;
            case 10: if (w != 2) { if (!r.skip(w)) return false; break; } { wire_reader sub; if (!r.read_message(sub)) return false; auto t = std::make_shared<tensor>(); if (!read_tensor(sub, *t)) return false; a.tensors.push_back(t); } break;
            case 11: if (w != 2) { if (!r.skip(w)) return false; break; } { wire_reader sub; if (!r.read_message(sub)) return false; auto g = std::make_shared<graph>(); (void)sub; a.graphs.push_back(g); } break;
            case 13: if (w != 2) { if (!r.skip(w)) return false; break; } { const uint8_t* p; size_t l; if (!r.read_bytes(p, l)) return false; a.doc_string.assign(reinterpret_cast<const char*>(p), l); } break;
            case 20: if (w != 0) { if (!r.skip(w)) return false; break; } { uint64_t v; if (!r.read_varint(v)) return false; a.type = static_cast<int32_t>(v); } break;
            case 21: if (w != 2) { if (!r.skip(w)) return false; break; } { const uint8_t* p; size_t l; if (!r.read_bytes(p, l)) return false; a.ref_attr_name.assign(reinterpret_cast<const char*>(p), l); } break;
            case 22: if (w != 2) { if (!r.skip(w)) return false; break; } { wire_reader sub; if (!r.read_message(sub)) return false; auto st = std::make_shared<sparse_tensor>(); if (!read_sparse_tensor(sub, *st)) return false; a.st = st; } break;
            case 23: if (w != 2) { if (!r.skip(w)) return false; break; } { wire_reader sub; if (!r.read_message(sub)) return false; auto tp = std::make_shared<type_proto>(); if (!read_type_proto(sub, *tp)) return false; a.tp = tp; } break;
            default:
                if (!r.skip(w)) return false;
                break;
        }
    }
    return true;
}

// 前向声明：图需要递归解析子图（属性 g）
bool read_graph_into(wire_reader& r, graph& g);

bool read_node(wire_reader& r, node& n) {
    int32_t f, w;
    while (!r.at_end()) {
        if (!r.read_tag(f, w)) return false;
        switch (f) {
            case 1: if (w != 2) { if (!r.skip(w)) return false; break; } { const uint8_t* p; size_t l; if (!r.read_bytes(p, l)) return false; n.input.emplace_back(reinterpret_cast<const char*>(p), l); } break;
            case 2: if (w != 2) { if (!r.skip(w)) return false; break; } { const uint8_t* p; size_t l; if (!r.read_bytes(p, l)) return false; n.output.emplace_back(reinterpret_cast<const char*>(p), l); } break;
            case 3: if (w != 2) { if (!r.skip(w)) return false; break; } { const uint8_t* p; size_t l; if (!r.read_bytes(p, l)) return false; n.name.assign(reinterpret_cast<const char*>(p), l); } break;
            case 4: if (w != 2) { if (!r.skip(w)) return false; break; } { const uint8_t* p; size_t l; if (!r.read_bytes(p, l)) return false; n.op_type.assign(reinterpret_cast<const char*>(p), l); } break;
            case 5: if (w != 2) { if (!r.skip(w)) return false; break; } { wire_reader sub; if (!r.read_message(sub)) return false; attribute a; if (!read_attribute(sub, a)) return false; n.attribute.push_back(std::move(a)); } break;
            case 6: if (w != 2) { if (!r.skip(w)) return false; break; } { const uint8_t* p; size_t l; if (!r.read_bytes(p, l)) return false; n.doc_string.assign(reinterpret_cast<const char*>(p), l); } break;
            case 7: if (w != 2) { if (!r.skip(w)) return false; break; } { const uint8_t* p; size_t l; if (!r.read_bytes(p, l)) return false; n.domain.assign(reinterpret_cast<const char*>(p), l); } break;
            case 23: if (w == 0) { uint64_t v; if (!r.read_varint(v)) return false; n.overload.push_back(static_cast<int64_t>(v)); } else { if (!r.skip(w)) return false; } break;
            default:
                if (!r.skip(w)) return false;
                break;
        }
    }
    return true;
}

bool read_graph_into(wire_reader& r, graph& g) {
    int32_t f, w;
    while (!r.at_end()) {
        if (!r.read_tag(f, w)) return false;
        switch (f) {
            case 1: if (w != 2) { if (!r.skip(w)) return false; break; } { wire_reader sub; if (!r.read_message(sub)) return false; auto nn = std::make_shared<node>(); if (!read_node(sub, *nn)) return false; g.node.push_back(nn); } break;
            case 2: if (w != 2) { if (!r.skip(w)) return false; break; } { const uint8_t* p; size_t l; if (!r.read_bytes(p, l)) return false; g.name.assign(reinterpret_cast<const char*>(p), l); } break;
            case 5: if (w != 2) { if (!r.skip(w)) return false; break; } { wire_reader sub; if (!r.read_message(sub)) return false; tensor t; if (!read_tensor(sub, t)) return false; g.initializer.push_back(std::move(t)); } break;
            case 10: if (w != 2) { if (!r.skip(w)) return false; break; } { const uint8_t* p; size_t l; if (!r.read_bytes(p, l)) return false; g.doc_string.emplace_back(reinterpret_cast<const char*>(p), l); } break;
            case 11: if (w != 2) { if (!r.skip(w)) return false; break; } { wire_reader sub; if (!r.read_message(sub)) return false; value_info vi; if (!read_value_info(sub, vi)) return false; g.input.push_back(std::move(vi)); } break;
            case 12: if (w != 2) { if (!r.skip(w)) return false; break; } { wire_reader sub; if (!r.read_message(sub)) return false; value_info vi; if (!read_value_info(sub, vi)) return false; g.output.push_back(std::move(vi)); } break;
            case 13: if (w != 2) { if (!r.skip(w)) return false; break; } { wire_reader sub; if (!r.read_message(sub)) return false; value_info vi; if (!read_value_info(sub, vi)) return false; g.value_info.push_back(std::move(vi)); } break;
            case 15: if (w != 2) { if (!r.skip(w)) return false; break; } { wire_reader sub; if (!r.read_message(sub)) return false; sparse_tensor st; if (!read_sparse_tensor(sub, st)) return false; g.sparse_initializer.push_back(std::move(st)); } break;
            default:
                if (!r.skip(w)) return false;
                break;
        }
    }
    return true;
}

bool read_opset(wire_reader& r, operator_set_id& os) {
    int32_t f, w;
    while (!r.at_end()) {
        if (!r.read_tag(f, w)) return false;
        if (f == 1 && w == 2) { const uint8_t* p; size_t l; if (!r.read_bytes(p, l)) return false; os.domain.assign(reinterpret_cast<const char*>(p), l); }
        else if (f == 2 && w == 0) { uint64_t v; if (!r.read_varint(v)) return false; os.version = static_cast<int64_t>(v); os.version_set = true; }
        else if (!r.skip(w)) return false;
    }
    return true;
}

bool read_model(wire_reader& r, model& m) {
    int32_t f, w;
    while (!r.at_end()) {
        if (!r.read_tag(f, w)) return false;
        switch (f) {
            case 1: if (w != 0) { if (!r.skip(w)) return false; break; } { uint64_t v; if (!r.read_varint(v)) return false; m.ir_version = static_cast<int64_t>(v); m.ir_version_set = true; } break;
            case 2: if (w != 2) { if (!r.skip(w)) return false; break; } { const uint8_t* p; size_t l; if (!r.read_bytes(p, l)) return false; m.producer_name.assign(reinterpret_cast<const char*>(p), l); } break;
            case 3: if (w != 2) { if (!r.skip(w)) return false; break; } { const uint8_t* p; size_t l; if (!r.read_bytes(p, l)) return false; m.producer_version.assign(reinterpret_cast<const char*>(p), l); } break;
            case 4: if (w != 2) { if (!r.skip(w)) return false; break; } { const uint8_t* p; size_t l; if (!r.read_bytes(p, l)) return false; m.domain.assign(reinterpret_cast<const char*>(p), l); } break;
            case 5: if (w != 0) { if (!r.skip(w)) return false; break; } { uint64_t v; if (!r.read_varint(v)) return false; m.model_version = static_cast<int64_t>(v); } break;
            case 6: if (w != 2) { if (!r.skip(w)) return false; break; } { const uint8_t* p; size_t l; if (!r.read_bytes(p, l)) return false; m.doc_string.assign(reinterpret_cast<const char*>(p), l); } break;
            case 7: if (w != 2) { if (!r.skip(w)) return false; break; } { wire_reader sub; if (!r.read_message(sub)) return false; auto g = std::make_shared<graph>(); if (!read_graph_into(sub, *g)) return false; m.graph = g; } break;
            case 8: if (w != 2) { if (!r.skip(w)) return false; break; } { wire_reader sub; if (!r.read_message(sub)) return false; operator_set_id os; if (!read_opset(sub, os)) return false; m.opset_import.push_back(std::move(os)); } break;
            case 14: if (w != 2) { if (!r.skip(w)) return false; break; } { wire_reader sub; if (!r.read_message(sub)) return false; std::string k, v; int32_t sf, sw; while (!sub.at_end()) { if (!sub.read_tag(sf, sw)) break; if (sf == 1 && sw == 2) { const uint8_t* p; size_t l; if (sub.read_bytes(p, l)) k.assign(reinterpret_cast<const char*>(p), l); } else if (sf == 2 && sw == 2) { const uint8_t* p; size_t l; if (sub.read_bytes(p, l)) v.assign(reinterpret_cast<const char*>(p), l); } else sub.skip(sw); } m.metadata_props.emplace_back(k, v); } break;
            default:
                if (!r.skip(w)) return false;
                break;
        }
    }
    return true;
}

} // namespace

parser_result<model> parse_from_buffer(const std::vector<uint8_t>& bytes) {
    if (bytes.empty())
        return parser_result<model>::failure(error::invalid_argument, "ONNX 文件为空");
    wire_reader r(bytes.data(), bytes.size());
    model m;
    if (!read_model(r, m))
        return parser_result<model>::failure(error::parse_error, "ONNX 模型解析失败：非法的 protobuf 流");
    if (!m.graph)
        return parser_result<model>::failure(error::parse_error, "ONNX 模型缺少 GraphProto");
    return parser_result<model>::success(std::move(m));
}

parser_result<model> parse_from_file(const std::string& path) {
    // UTF-8 路径 → 宽路径：MSVC 窄字符流按 ANSI 代码页解释路径，
    // 无法打开含中文的 UTF-8 路径，故交给 file 模块以 fs::path（宽字符）读取
    ::file::sf::path p;
    try {
        std::u8string u8(reinterpret_cast<const char8_t*>(path.data()), path.size());
        p = ::file::sf::path(u8);  // 非法 UTF-8（如 GBK 路径）会抛 std::system_error
    } catch (const std::exception& e) {
        return parser_result<model>::failure(
            error::io_error,
            "无法打开 ONNX 文件: " + path + "（路径不是合法 UTF-8: " + e.what() + "）");
    }
    auto bytes = ::file::read_bytes(p);
    if (!bytes.ok())
        return parser_result<model>::failure(
            error::io_error,
            "无法打开 ONNX 文件: " + path + "（" + ::file::error_message(bytes.error()) + "）");
    return parse_from_buffer(bytes.value());
}

bool is_onnx_buffer(const std::vector<uint8_t>& bytes) {
    // 标准 ONNX 模型首字段通常为 ir_version（field 1, varint）→ 首字节 tag = 0x08
    // 宽松预筛：长度不足或首字段非 field1 varint 则直接排除
    if (bytes.empty()) return false;
    return bytes[0] == 0x08;
}

} // namespace onnx
} // namespace parser